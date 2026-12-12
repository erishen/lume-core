#!/usr/bin/env bash
#
# Guard against the two native emitters drifting apart.
#
#   src/codegen*.c       text emitter   (LUME -> LLVM IR text -> cc -> binary)
#   src/llvm_codegen.c   libLLVM emitter (LUME -> LLVM IR -> libLLVM -> binary)
#                         (+ its .inc fragments, textually included)
#
# Both sides dispatch on the AST with `switch (n->type) { case N_...: }`.
# A node kind handled in only one emitter is a silent divergence: the other
# backend falls through to `default:` and emits either broken IR or a runtime
# trip. This script diffs the two sides' case labels so a new node type has to
# be implemented twice in the same change.
#
# Both sides are concatenated before the labels are collected, because both are
# now indexes over fragments: the text emitter is the ten codegen*.c files plus
# cgcall_*.inc (out of codegen_call.c), csig_*.inc (out of codegen_sig.c) and
# cgexpr_*.inc (out of codegen_expr.c); the LLVM emitter is llvm_codegen.c plus
# llvm_cg_*.inc. Missing a fragment set here is a silent hole in the guard --
# after the codegen_expr.c split, a glob of codegen*.c alone saw 34 of the 37
# node kinds and still exited 0, so the lists below are asserted non-empty.
#
# Nodes that are deliberately absent from one side go in KNOWN_DIFF below.

set -u
cd "$(dirname "$0")/.." || exit 1

LEFT='src/codegen*.c src/cgcall_*.inc src/csig_*.inc src/cgexpr_*.inc'
RIGHT='src/llvm_codegen.c src/llvm_cg_*.inc'

# Each glob must really expand: cat of a pattern that matches nothing reads
# stdin and blocks, so resolve the lists once, up front, and fail loudly.
LEFT_FILES=$(ls $LEFT 2>/dev/null) || LEFT_FILES=""
RIGHT_FILES=$(ls $RIGHT 2>/dev/null) || RIGHT_FILES=""
[ -n "$LEFT_FILES" ]  || { printf '%s\n' "FAIL backend parity: $LEFT matched no files" >&2; exit 1; }
[ -n "$RIGHT_FILES" ] || { printf '%s\n' "FAIL backend parity: $RIGHT matched no files" >&2; exit 1; }

LEFT_TEXT="$(cat $LEFT_FILES)"
RIGHT_TEXT="$(cat $RIGHT_FILES)"

# Lines that may legitimately differ (one emitter handles a node the other
# does not, or vice versa). Each entry keeps its comment.
KNOWN_DIFF=""

fail() {
    printf '%s\n' "FAIL backend parity: $*" >&2
    exit 1
}

# `node_kinds < stream>` -> sorted unique N_* labels handled by that stream.
node_kinds() {
    grep -oE 'case N_[A-Za-z_]+:' |
        sed -E 's/^case (N_[A-Za-z_]+):$/\1/' |
        sort -u
}

left=$(node_kinds <<<"$LEFT_TEXT")
right=$(node_kinds <<<"$RIGHT_TEXT")

[ -n "$left" ]  || fail "no AST case labels found in $LEFT (did the source layout change?)"
[ -n "$right" ] || fail "no AST case labels found in $RIGHT (did the source layout change?)"

# A silent regex that matches nothing is the failure mode this guard exists to
# catch, so make sure both sides really matched a whole dispatch table.
only_left=$(comm -23 <(printf '%s\n' "$left")  <(printf '%s\n' "$right"))
only_right=$(comm -13 <(printf '%s\n' "$left") <(printf '%s\n' "$right"))

left_n=$(printf '%s\n' "$left"  | grep -c .)
right_n=$(printf '%s\n' "$right" | grep -c .)

printf 'ok    %s (%s AST node kinds)\n' "$LEFT" "$left_n"
printf 'ok    %s (%s AST node kinds)\n' "$RIGHT" "$right_n"

if [ "$left_n" -eq 0 ] || [ "$right_n" -eq 0 ]; then
    fail "one emitter matched no cases - check the grep pattern above"
fi

while read -r kind; do
    [ -n "$kind" ] || continue
    case " $KNOWN_DIFF " in
        *" $kind "*) continue ;;
    esac
    fail "$kind handled by $LEFT but not $RIGHT"
done <<< "$only_left"

while read -r kind; do
    [ -n "$kind" ] || continue
    case " $KNOWN_DIFF " in
        *" $kind "*) continue ;;
    esac
    fail "$kind handled by $RIGHT but not $LEFT"
done <<< "$only_right"

printf 'ok    both emitters cover the same AST node kinds\n'
exit 0
