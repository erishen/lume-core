#!/bin/sh
# Every src/*.inc must be included by exactly one file, and every
# #include "....inc" must resolve.
#
# The fragment indexes in this tree are hand-maintained lists of #include
# lines: nothing generates them, so a fragment can come out of a bad split
# (an aborted script leaves its output behind) or an include can outlive the
# file it names. Both failures are silent:
#
#   * an orphan fragment is never compiled. It looks like live code in grep
#     results, editor symbol lists and code review, and the next person to
#     "fix" the behaviour edits a file that no build reads;
#   * a dangling include only fails when that translation unit is compiled --
#     and every variant directory that is not built in this run keeps its old
#     .o, so `make check` on the default backend happily passes.
#
# Exactly one includer, not "at least one": two indexes including the same
# fragment would define its statics twice (or once, and we would never know
# which). The nested bi_* fragments are included once each, from their own
# parent fragment, which is one includer like any other.

set -u
cd "$(dirname "$0")/.." || exit 1

fail=0

for inc in src/*.inc; do
    [ -e "$inc" ] || { echo "FAIL check-frag-refs: no src/*.inc at all"; exit 1; }
    name=$(basename "$inc")
    hits=$(grep -rl "#include \"$name\"" src/*.c src/*.inc 2>/dev/null | wc -l | tr -d ' ')
    if [ "$hits" -eq 0 ]; then
        echo "FAIL check-frag-refs: $name is not included by anything"
        echo "    (a leftover from a split, or the index lost its #include;"
        echo "     either way no build reads this file)"
        fail=1
    elif [ "$hits" -gt 1 ]; then
        echo "FAIL check-frag-refs: $name is included $hits times:"
        grep -rl "#include \"$name\"" src/*.c src/*.inc 2>/dev/null | sed 's/^/    /'
        fail=1
    fi
done

for name in $(grep -rho '#include "[A-Za-z0-9_.]*\.inc"' src/*.c src/*.inc \
              | sed 's/.*"\(.*\)"/\1/' | sort -u); do
    if [ ! -f "src/$name" ]; then
        echo "FAIL check-frag-refs: #include \"$name\" names a missing file"
        fail=1
    fi
done

if [ "$fail" -eq 0 ]; then
    echo "ok   check-frag-refs: every fragment is included exactly once"
fi

exit $fail