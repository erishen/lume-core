#!/usr/bin/env python3
"""Broad three-backend sweep: run every example and test through the
interpreter, the text emitter and the libLLVM emitter, and report the files
whose behaviour differs.

Why this exists
---------------
The per-feature gates in tests/*.sh each pin one construct they were written
for. This sweep is the net *under* them: it does not know what a file is
supposed to do, only that the three backends must agree on stdout and on
"did it fail at all". That is how the following were found (see CHANGELOG):

  * print() rejecting more than one argument on both native backends,
  * the libLLVM backend having no << / >> at all,
  * "str" + null silently becoming "" natively,
  * get() reading a float slot's bits as int64,
  * the native http_get dialling private addresses the interpreter refuses,
  * the compiled http_get handing out a body that pointed at freed heap.

Run it with `make sweep` (manual: it touches the network for http fixtures and
takes tens of minutes). It is deliberately *not* part of `make test`.

How divergence is judged
------------------------
stdout byte equality, and the "nonzero exit" class, across the legs that this
build has. stderr is not compared (systems word errno and resolver messages
differently) but it is shown for the first differing file to help triage.

What is allowed to diverge
--------------------------
tests/sweep-expected.txt lists the files known to diverge, each with a reason.
A file that diverges without being listed is a failure; a listed file that no
longer diverges is also a failure, so the list cannot rot.
"""

import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXPECT_DEFAULT = "tests/sweep-expected.txt"


def read_expected(path):
    """{relative path: reason}. Lines are '<path>  <reason>'; '#' comments."""
    want = {}
    if not os.path.exists(path):
        return want
    with open(path, encoding="utf-8") as fh:
        for raw in fh:
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split(None, 1)
            want[parts[0]] = parts[1] if len(parts) > 1 else ""
    return want


def run(cmd, timeout, cwd):
    try:
        p = subprocess.run(cmd, cwd=cwd, capture_output=True, timeout=timeout)
        return p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired:
        return 124, b"", b"<timed out after %ds>" % timeout


def have_llvm(bin_path, timeout, cwd):
    # The probe output goes to a private temp dir: writing it under the tree
    # left .sweep-probe/.sweep-probe.ll behind and `make privacycheck` then
    # flagged the machine path baked into them.
    with tempfile.TemporaryDirectory(prefix="lume-sweep-probe-") as probe:
        rc, out, err = run([bin_path, "--compile-llvm", "/dev/null", "-o",
                            os.path.join(probe, "probe")], timeout, cwd)
    if rc == 0:
        return True
    blob = (err + out).decode("utf-8", "replace")
    if "needs a build with libLLVM" in blob:
        return False
    # Any other refusal means the backend is there and rejected /dev/null.
    return "--compile-llvm" not in blob or "unknown option" not in blob


def legs_of(bin_path, timeout, cwd):
    legs = ["interp", "text"]
    if have_llvm(bin_path, timeout, cwd):
        legs.append("llvm")
    return legs


def leg_run(bin_path, leg, src, work, timeout, cwd):
    """(stdout, stderr, rc, compile_error) for one leg of one file."""
    if leg == "interp":
        rc, out, err = run([bin_path, src], timeout, cwd)
        return out, err, rc, ""
    exe = os.path.join(work, "bin-" + leg)
    rc, out, err = run([bin_path, "--compile-" + leg, "-o", exe, src],
                       timeout, cwd)
    if rc != 0:
        return b"", err, rc, (err or out).decode("utf-8", "replace")
    rc, out, err = run([exe], timeout, cwd)
    return out, err, rc, ""


def first_diff(expect, got):
    a = expect.decode("utf-8", "replace").split("\n")
    b = got.decode("utf-8", "replace").split("\n")
    for i, (x, y) in enumerate(zip(a, b), 1):
        if x != y:
            return "line %d: interp %r / leg %r" % (i, x[:100], y[:100])
    if len(a) != len(b):
        return "line count: interp %d / leg %d" % (len(a), len(b))
    return "identical stdout (only the exit class differs)"


def main():
    ap = argparse.ArgumentParser(description="three-backend broad sweep")
    ap.add_argument("--bin", default="bin/lume-core")
    ap.add_argument("--expect", default=EXPECT_DEFAULT)
    ap.add_argument("--timeout", type=int, default=90,
                    help="per leg, seconds (a compiled server fixture blocks)")
    ap.add_argument("--only", default=None,
                    help="regex: run only files whose path matches")
    ap.add_argument("--reset", action="append", default=[], metavar="DIR",
                    help="rm -rf DIR (relative to the tree) before every leg; "
                         "for fixtures that assume an empty fixed temp dir")
    ap.add_argument("--progress", action="store_true",
                    help="prefix every line with [i/N] so a long nohup run is "
                         "observable; results are always streamed as they are "
                         "decided, not buffered to the end")
    ap.add_argument("--jobs", type=int, default=1,
                    help="1 is the only safe value: some fixtures use a fixed "
                         "temp directory and clean it at start")
    args = ap.parse_args()

    bin_path = os.path.abspath(os.path.join(ROOT, args.bin))
    if not os.access(bin_path, os.X_OK):
        sys.exit("FAIL sweep: no binary at %s (run make all)" % bin_path)

    expected = read_expected(os.path.join(ROOT, args.expect))
    files = sorted(glob.glob(os.path.join(ROOT, "examples", "*.lume"))) + \
        sorted(glob.glob(os.path.join(ROOT, "tests", "*.lume")))
    files = [f for f in files if "bench" not in os.path.basename(f)]
    if args.only:
        pat = re.compile(args.only)
        files = [f for f in files if pat.search(os.path.relpath(f, ROOT))]
    if not files:
        sys.exit("FAIL sweep: no files to run")

    legs = legs_of(bin_path, args.timeout, ROOT)
    if "llvm" not in legs:
        print("note sweep: no libLLVM, llvm leg skipped")

    resets = [os.path.join(ROOT, d) for d in args.reset]

    def run_leg(which, path):
        # A fixture that writes into a fixed directory sees the leftovers of
        # the previous leg otherwise: fs-fileops prints `false` for its second
        # mkdir once the first leg created the tree. tests/fs_fileops_backends.sh
        # clears the directory between legs for exactly this reason; the sweep
        # has to do the same or it reports a divergence that is not one.
        for d in resets:
            shutil.rmtree(d, ignore_errors=True)
        return leg_run(bin_path, which, path, work, args.timeout, ROOT)

    work = tempfile.mkdtemp(prefix="lume-sweep-")
    divergent = []
    problems = []
    # Stream the verdict per file instead of collecting and printing at the
    # end: a full run is half an hour and `nohup ... > log` buffered the whole
    # thing, so a log with 0 bytes said nothing about whether it was alive,
    # stuck on a network fixture, or nearly done. stdout keeps the same lines
    # in the same order (files are sorted), only the moment changes.
    total = len(files)
    for idx, path in enumerate(files, 1):
        rel = os.path.relpath(path, ROOT)
        tag = "[%d/%d] " % (idx, total) if args.progress else ""
        base_out, base_err, base_rc, _ = run_leg("interp", path)
        bad = ""
        for leg in legs[1:]:
            out, err, rc, cerr = run_leg(leg, path)
            if cerr:
                bad = "%s refused to compile: %s" % (
                    leg, cerr.strip().split("\n")[-1][:160])
                break
            if out != base_out:
                bad = "%s: %s" % (leg, first_diff(base_out, out))
                break
            if (rc > 0) != (base_rc > 0):
                bad = "%s: exit class differs (interp rc=%d, %s rc=%d)" % (
                    leg, base_rc, leg, rc)
                break
        if bad:
            divergent.append((rel, bad))
            if rel in expected:
                print("%sexpected   %-38s %s" % (tag, rel, expected[rel]),
                      flush=True)
            else:
                print("%sDIVERGENT  %-38s %s" % (tag, rel, bad), flush=True)
                problems.append(rel)
        elif args.progress:
            print("%sok         %s" % (tag, rel), flush=True)

    found = {rel for rel, _ in divergent}
    # A filtered run cannot judge the list: the files it did not run are not
    # "stale", they are simply absent.
    if not args.only:
        for rel in sorted(set(expected) - found):
            print("STALE      %-38s listed in %s but the backends now agree"
                  % (rel, args.expect))
            problems.append(rel)

    print("==> sweep: %d file(s), %d divergent, %d expected, %d problem(s)"
          % (len(files), len(divergent), len(found & set(expected)),
             len(problems)))
    if problems:
        print("FAIL sweep: see the DIVERGENT/STALE lines above", file=sys.stderr)
        return 1
    print("==> sweep 通过（三腿在全部 %d 个文件上一致，或分叉已登记并注明原因）"
          % len(files))
    return 0


if __name__ == "__main__":
    sys.exit(main())