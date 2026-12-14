#!/usr/bin/env python3
"""Gate: a value that is already evaluated must be released before ERRV.

The shape this catches, and why it exists:

    Val a = cg_expr(g, n->as.call.args[0]);      /* owns a %tN name */
    if (!a.v || !a.ty || a.ty->kind != TY_STRING) {
        ERRV(g, "line %zu: %s() needs a string", ...);   /* leaks a.v */
    }

`cg_expr` hands back a heap name (val_make/emit_instrf both xstrdup), so a
type gate that fires on an *already evaluated* value has to free it. The
`!a.v` half is different: there is nothing to free then, and free(NULL) is
fine anyway, which is why this gate only reports the `!x.v || ...` shape --
the one where a real value can exist at the rejection point.

The mirror image is also a bug: in the libLLVM emitter `Val.v` is an
LLVMValueRef, so `free(a.v)` there is an *invalid* free -- ASan reports it as a
double free as soon as two arguments intern to one constant (`bs_call(...,
1 > 0)` in a fuzz run, 2026-12-14). Those files are skipped by the leak rule
above and checked by the opposite one: no `free(<val>.v)` at all.

Three fuzz rounds found this class by hand (cg_binary's six refusal points,
cg_map_lit's map name, then ~20 builtin gates across cgcall_d_*, 2026-12-13).
Rewriting it as a gate is the point: the next builtin gate should fail
`make check` instead of a CI fuzz run.

Usage:
    python3 tests/check-errv-frees.py [--root .] [--self-test]
"""

import argparse
import os
import re
import sys

# `if (!x.v || ...)` on one line. Anything with the bare `!x.v` *without* a
# `||` is left alone: that is the "evaluation failed, nothing owned" case.
GATE = re.compile(r'if\s*\([^)]*!\s*(\w+)\.v\s*\|\|[^)]*\)')
# The same refusal, gated on the *type* instead of the name: a Val that was
# evaluated (its `v` is a heap name) can still be rejected for having the
# wrong type, e.g. `-f()` where f returns nothing leaves `v = "null"` and
# `ty = TY_NULL`. Added after a fuzz run found exactly that in cg_unary.
GATE_TY = re.compile(r'if\s*\([^)]*!\s*(\w+)\.ty\s*\|\|[^)]*\)')
ERR = re.compile(r'\b(ERRV|ERRX)\(')
# Refusal bodies that legitimately release through a helper instead of a bare
# free (cgcall_b_declares.inc's drop_vals covers m/k/d at once).
HELPER = re.compile(r'\bdrop_vals\s*\(')
SOURCES = ('src/*.inc', 'src/*.c')
# The libLLVM emitter's Val.v is an LLVMValueRef (owned by the module, and
# freed by LLVMContextDispose), not malloc memory: `free(v.v)` there would be
# a bug, and the leak shape cannot occur.
SKIP_PREFIX = 'llvm_'
# The inverse rule, applied to exactly those skipped files.
BAD_LLVM_FREE = re.compile(r'\bfree\s*\(\s*(\w+)\.v\s*\)')


def scan_file(path):
    """Yield (line, var, snippet) for every gate that refuses without a free."""
    try:
        text = open(path, encoding='utf-8', errors='replace').read()
    except OSError:
        return
    lines = text.split('\n')
    for i, line in enumerate(lines):
        m = GATE.search(line) or GATE_TY.search(line)
        if not m:
            continue
        var = m.group(1)
        # The refusal statement may wrap onto a second line (the message is
        # long); three lines is enough for the shapes in this tree.
        body = '\n'.join(lines[i:i + 4])
        if not ERR.search(body) or HELPER.search(body):
            continue
        if f'free({var}.v)' in body:
            continue
        # Only the `if` body matters, but the 4-line window is a superset and
        # the parameter is always the same in practice (`g`).
        yield i + 1, var, line.strip()


def scan(root):
    import glob
    findings = []
    for pattern in SOURCES:
        for path in sorted(glob.glob(os.path.join(root, pattern))):
            if os.path.basename(path).startswith(SKIP_PREFIX):
                continue
            for line, var, snippet in scan_file(path):
                findings.append((os.path.relpath(path, root), line, var, snippet))
    return findings


def scan_llvm(root):
    """Yield (path, line, var, snippet) for free(<val>.v) in the LLVM emitter."""
    import glob
    findings = []
    for pattern in SOURCES:
        for path in sorted(glob.glob(os.path.join(root, pattern))):
            if not os.path.basename(path).startswith(SKIP_PREFIX):
                continue
            try:
                lines = open(path, encoding='utf-8', errors='replace').read().split('\n')
            except OSError:
                continue
            for i, line in enumerate(lines):
                for m in BAD_LLVM_FREE.finditer(line):
                    findings.append((os.path.relpath(path, root), i + 1,
                                     m.group(1), line.strip()))
    return findings


SELF_TEST_VIOLATION = """\
static Val bad(CG *g, Node *n)
{
    Val a = cg_expr(g, n->as.call.args[0]);
    if (!a.v || !a.ty || a.ty->kind != TY_STRING)
        ERRV(g, "line %zu: needs a string", n->line);
    return a;
}
"""

SELF_TEST_CLEAN = """\
static Val good(CG *g, Node *n)
{
    Val a = cg_expr(g, n->as.call.args[0]);
    if (!a.v || !a.ty || a.ty->kind != TY_STRING) {
        free(a.v);
        ERRV(g, "line %zu: needs a string", n->line);
    }
    return a;
}

static Val helper(CG *g, Node *mnode, Node *knode)
{
    Val m = cg_expr(g, mnode);
    Val k = cg_expr(g, knode);
    if (!m.v || !k.v) {
        drop_vals(&m, &k, NULL);
        ERRV(g, "line %zu: accessor needs a map and a key", mnode->line);
    }
    return m;
}

static Val failed(CG *g, Node *n)
{
    Val a = cg_expr(g, n->as.call.args[0]);
    if (!a.v) ERRV(g, "line %zu: evaluation failed", n->line);
    return a;
}
"""


def self_test():
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        os.makedirs(os.path.join(d, 'src'))
        with open(os.path.join(d, 'src', 'bad.inc'), 'w', encoding='utf-8') as fh:
            fh.write(SELF_TEST_VIOLATION)
        with open(os.path.join(d, 'src', 'good.inc'), 'w', encoding='utf-8') as fh:
            fh.write(SELF_TEST_CLEAN)
        with open(os.path.join(d, 'src', 'llvm_bad.inc'), 'w', encoding='utf-8') as fh:
            fh.write('static Val f(CG *g) { Val a = cg_expr(g, n);\n'
                     '    free(a.v); return a; }\n')
        bad = scan(d)
        names = [f[0] for f in bad]
        if names != [os.path.join('src', 'bad.inc')]:
            print(f'FAIL self-test: expected the violating snippet only, got {names}')
            return 1
        llvm = scan_llvm(d)
        if [f[0] for f in llvm] != [os.path.join('src', 'llvm_bad.inc')]:
            print(f'FAIL self-test: expected the llvm free(Val.v) only, got {llvm}')
            return 1
        print('ok   self-test: refuses the unfreed gate and free(Val.v) in llvm_*, '
              'accepts free/drop_vals/evaluation-failure shapes')
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--root', default=os.path.dirname(os.path.dirname(
        os.path.abspath(__file__))))
    ap.add_argument('--self-test', action='store_true')
    args = ap.parse_args()

    if args.self_test:
        return self_test()

    findings = scan(args.root)
    bad_llvm = scan_llvm(args.root)
    if bad_llvm:
        print(f'==> {len(bad_llvm)} invalid free(s) in the libLLVM emitter '
              f'(Val.v is an LLVMValueRef there):')
        for path, line, var, snippet in bad_llvm:
            print(f'    {path}:{line}: free({var}.v) -- drop it, the module owns it')
            print(f'        {snippet}')
        findings = findings + bad_llvm
    if not findings:
        print('ok     errv-frees: every type gate frees the value it already '
              'evaluated, and no LLVM-emitter value is freed by hand')
        return 0
    print(f'==> {len(findings)} type gate(s) refuse an already-evaluated value '
          f'without freeing it:')
    for path, line, var, snippet in findings:
        print(f'    {path}:{line}: {var}.v leaks -- add free({var}.v) or '
              f'drop_vals(...)')
        print(f'        {snippet}')
    return 1


if __name__ == '__main__':
    sys.exit(main())