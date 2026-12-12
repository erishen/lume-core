#!/bin/sh
# Drift tripwire for the stochastic builtins' duplicated numerical core.
#
# src/builtins_math_stochastic.inc says, in its own header, "keep the series /
# continued fractions byte-for-byte in step with rt.c or the three backends
# drift". That is a convention with nothing behind it: the interpreter links
# the builtins copy (it does not carry rt.c), every compiled binary links the
# rt copy, and no test compared them. A one-sided fix to the incomplete-gamma
# series would give the interpreter and the native backends different answers
# for the same chisq_p() call, which is exactly the class of bug
# tests/ai-bad/* fixtures cannot see (each side is internally consistent).
#
# This check extracts the shared functions from both copies and diffs them
# after normalising the differences that are allowed to exist:
#
#   * comments -- the rt copy carries an "exp underflow" note the builtins
#     copy does not; prose is not behaviour;
#   * the RNG entry point -- rt.c spells it rng_next(), the builtins copy
#     bi_rng_next(), because the two files link into different binaries and
#     the interpreter's name is prefixed. Folded to one name before diffing;
#   * whitespace and blank lines.
#
# Anything else is drift and fails. Mutation-tested by editing one constant on
# one side (see the commit that added this file).
#
# Both copies are split across fragments now, so extraction concatenates each
# side's fragments first: a function is contiguous again, and an unmatched
# glob is a hard error rather than an empty side that would compare equal.

set -u
cd "$(dirname "$0")/.." || exit 1

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0

fail=0

# The functions both copies carry. Named rather than discovered: a function
# that exists on one side only is drift, and it should be named here, not
# silently skipped by an intersection.
FNS="igamma_series igamma_cf ibeta_cf bi_gamma_sample"

# tu GLOB -- the concatenated fragments of one side.
tu() {
    if ! ls $1 > /dev/null 2>&1; then
        echo "FAIL special-fn-parity: no fragments match $1" >&2
        exit 1
    fi
    cat $(ls $1)
}

# body FILE NAME -- the function's source, definition line through its
# column-0 closing brace. An empty result is an error, not a parity pass.
body() {
    awk -v n="$2" '
        index($0, "static double " n "(") == 1 { on = 1 }
        on { print }
        on && $0 == "}" { exit }
    ' "$1"
}

# norm -- drop comments, fold the RNG alias, squeeze whitespace.
norm() {
    sed -e 's|/\*[^*]*\*/||g' \
        -e 's/[[:space:]][[:space:]]*/ /g' \
        -e 's/bi_rng_next/rng_next/g' \
        -e 's/^ //' -e 's/ $//' \
        | grep -v '^$'
}

tu 'src/builtins_math_stoch_*.inc' > "$tmp/interp.c"
tu 'src/rt_0*.inc' > "$tmp/rt.c"

for fn in $FNS; do
    left=$(body "$tmp/interp.c" "$fn" | norm)
    right=$(body "$tmp/rt.c" "$fn" | norm)
    if [ -z "$left" ] || [ -z "$right" ]; then
        echo "FAIL special-fn-parity $fn: one side is missing or unextractable"
        echo "    (left=$([ -z "$left" ] && echo empty || echo present)," \
             "right=$([ -z "$right" ] && echo empty || echo present))"
        fail=1
        continue
    fi
    printf '%s\n' "$left" > "$tmp/left"
    printf '%s\n' "$right" > "$tmp/right"
    d=$(diff "$tmp/left" "$tmp/right")
    if [ -n "$d" ]; then
        echo "FAIL special-fn-parity $fn: the builtins copy and rt.c disagree:"
        echo "$d" | sed 's/^/    /'
        echo "    (< interpreter: src/builtins_math_stoch_*.inc,"
        echo "     > native: src/rt_0*.inc)"
        fail=1
    else
        echo "ok   special-fn-parity $fn"
    fi
done

exit $fail