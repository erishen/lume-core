#!/bin/sh
# Case-parity tripwire for the two native emitters' private infer_node_type
# copies (and their str() branches).
#
# The two emitters are separate translation units, each with its own CG
# struct, so each carries a private copy of infer_node_type. History shows
# what drift costs: the struct-update round had to add N_STRUCT_UPDATE to
# both copies (one backend refused what the other accepted), and str() needed
# TY_STRING in the LLVM copy only -- the text backend already had it. A node
# or type kind handled in one copy but not the other is exactly the "one
# backend refuses what the other accepts" failure, and nothing else in the
# suite catches it until some script trips over it at runtime.
#
# This check diffs the case-label SETS of the two copies and fails on any
# asymmetric label. It cannot catch semantic drift *within* a shared label --
# that is what tests/native-consistency.lume is for (runtime three-way
# parity); this catches the missing-case class statically.
#
# Both sides are split into per-section files, so the extraction paths below
# point at the file that holds each function: on the text side the builtin
# branches live in cgcall_d_collections.inc and the container helper tables in
# codegen_lit.c; on the LLVM side (llvm_codegen.c textually includes
# llvm_cg_expr/lit/call/stmt/scan.inc) they are llvm_cg_scan.inc,
# llvm_cg_call_bi_collections.inc and llvm_cg_lit.inc.
#
# infer_node_type is the exception: it is 676 lines of switch, so the text side
# spread it over codegen_scan_{b_infer,c_call,d_str,e_tail,f_infer}.inc and no
# single file holds it end to end. `body` needs a column-0 closing brace, so
# grepping the index or any one fragment extracts nothing -- and that reads as
# "one side extracted nothing" (see compare). The text side is therefore read
# through `tu`, which concatenates an index with its fragments in include order
# (wildcard order for every index in this tree) so a function that crosses a
# fragment boundary is contiguous again. Any future split of the LLVM copy gets
# the same treatment instead of pointing at whichever fragment looks likely.
#
# Fragments, not the indexes: codegen_call.c and rt.c are include-only indexes
# now, so a path naming them would extract nothing -- and an empty extraction
# used to compare equal to an empty extraction, i.e. report parity. `compare`
# therefore fails on an empty side instead of diffing it.

set -u
cd "$(dirname "$0")/.." || exit 1

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0

fail=0

# tu INDEX GLOB -- print a translation unit with its fragments spliced in.
# The glob must resolve to at least one file: `cat` with an unmatched pattern
# reads stdin and hangs the check, and an empty TU would extract nothing.
tu() {
    if ! ls $2 > /dev/null 2>&1; then
        echo "case-parity: no fragments match $2 (needed by $1)" >&2
        exit 1
    fi
    cat "$1" $(ls $2) > "$tmp/tu.c"
    printf '%s\n' "$tmp/tu.c"
}

# body FILE DEF-PATTERN -- print the function body from its definition line
# to the first column-0 closing brace.
body() {
    start=$(grep -n "$2" "$1" | head -1 | cut -d: -f1)
    if [ -z "$start" ]; then
        echo "case-parity: definition not found in $1: $2" >&2
        exit 1
    fi
    sed -n "${start},/^\}$/p" "$1"
}

# labels TEXT -- the node/literal/type kinds a function body knows about.
# OP_* is excluded on purpose: the copies dispatch operators differently
# (codegen_scan.c uses an inner `case OP_...` switch, llvm_cg_scan.inc an if
# chain), and that is style, not missing-case drift.
labels() {
    printf '%s\n' "$1" | grep -oE 'case (N_|TY_|LIT_)[A-Z_0-9]+' | sort -u
}

# compare NAME LEFT RIGHT -- symmetric difference of two label sets.
#
# Sides go through temp files rather than process substitution: `<(...)` is a
# syntax error under a plain /bin/sh, and the failed substitution left $d empty,
# which read as "no difference" -- five green lines from a script that had
# not compared anything. An empty side is its own failure for the same reason:
# extraction that matches nothing is what a moved function looks like here.
compare() {
    name=$1
    if [ -z "$2" ] || [ -z "$3" ]; then
        echo "FAIL case-parity $name: one side extracted nothing"
        echo "    (empty label set == the path in this script no longer holds"
        echo "     that branch; fix the path, do not read it as parity)"
        fail=1
        return
    fi
    printf '%s\n' "$2" > "$tmp/left"
    printf '%s\n' "$3" > "$tmp/right"
    d=$(diff "$tmp/left" "$tmp/right")
    if [ -n "$d" ]; then
        echo "FAIL case-parity $name: the two emitters' copies disagree:"
        echo "$d" | sed 's/^/    /'
        echo "    (< is codegen_scan.c / cgcall_d_collections.inc / codegen_lit.c,"
        echo "     > is llvm_cg_scan.inc / llvm_cg_call_bi_collections.inc / llvm_cg_lit.inc)"
        echo "    a label known to one copy but not the other is the"
        echo "    missing-case drift this tripwire exists for -- add the"
        echo "    case to both or document why they must differ."
        fail=1
    else
        echo "ok   case-parity $name"
    fi
}

# ---- infer_node_type: both emitters' private copies -----------------------
# The `$` anchor skips the forward declaration (`...Node *n);`), which would
# otherwise be picked first and slice out the wrong region.
scan_infer=$(body "$(tu src/codegen_scan.c 'src/codegen_scan_*.inc')" \
                  'infer_node_type(CG \*g, Node \*n)$')
llvm_infer=$(body src/llvm_cg_scan.inc 'static Type \*infer_node_type(CG \*g, Node \*n)$')
compare "infer_node_type case labels" \
        "$(labels "$scan_infer")" "$(labels "$llvm_infer")"

# ---- str() operand switch: both emitters' builtin-call branches -----------
# The conversion group starts at `if (strcmp(bname, "str") == 0 ||` -- str,
# string, int, float, stringify and json all share one block, dispatched by the
# `is_str` test inside it -- and runs to the next builtin branch at the same
# indentation. (It used to anchor on `== 0) {` plus a `} else if (... "int")`
# terminator; the chain has never contained either, so this section compared
# two empty extractions from the day it was written.)
str_branch() {
    awk '/^    if \(strcmp\(bname, "str"\)/ && !inb { inb = 1; start = NR }
         inb && NR > start && /^    if \(strcmp\(bname, / { exit }
         inb { print }' "$1"
}
compare "str() branch TY labels" \
        "$(labels "$(str_branch src/cgcall_d_collections.inc)")" \
        "$(labels "$(str_branch src/llvm_cg_call_bi_collections.inc)")"

# ---- container helper tables: list_push_fn / map_put_fn / map_get_fn ------
# Same dual-copy class as infer_node_type: each emitter picks the runtime
# helper by static type from its own private table. History: TY_BOOL used to
# share TY_INT's INT-tagged helper, which rendered container bools as 1/0;
# giving BOOL its own tag meant editing all four tables in lockstep -- exactly
# the drift this section now guards. The str() TY_BOOL note applies here too:
# map_get_fn still routes BOOL to get_i on purpose (reads come back as 0/1
# i64; the tag lives on the write side only), so a get-side split must happen
# in both copies at once or the tripwire fires.
for tbl in list_push_fn map_put_fn map_get_fn; do
    compare "$tbl TY labels" \
            "$(labels "$(body src/codegen_lit.c "$tbl(Type \\*ty)\$")")" \
            "$(labels "$(body src/llvm_cg_lit.inc "$tbl(Type \\*ty)\$")")"
done

exit $fail
