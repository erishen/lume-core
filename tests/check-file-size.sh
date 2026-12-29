#!/bin/sh
# No source file over 1000 lines.
#
# The whole point of the fragment splits in this tree is that no single file is
# too big to read in one sitting; a limit that only lives in a convention drifts
# back the moment a feature lands in the biggest file it can find. This check
# makes the limit a build failure instead.
#
# It counts src/*.c and src/*.inc -- the indexes and the fragments alike --
# because "the file is only an include list now" is exactly the state this is
# meant to preserve: an index that grows past 1000 lines of prose and forward
# declarations is a file that wants another split, not another paragraph.
#
# Since 2026-12-29 the build's own rule files count too: the Makefile and
# make/*.mk. The Makefile had grown to 2,559 lines of targets while the
# ceiling looked only at src/, so the largest file in the tree was the one
# nothing measured. Keeping it in the loop is what keeps the split from
# regressing -- `include make/foo.mk` is the same "index" shape, and an
# index that has crept back to 1000 lines wants another split.
#
# The number is a ceiling, not a target. When a file genuinely has to pass it
# (a generated table, a data blob), raise LIMIT here in the same commit and say
# why -- the raise is then visible in review, which is the whole point.

set -u
cd "$(dirname "$0")/.." || exit 1

LIMIT=1000
fail=0

for f in src/*.c src/*.inc; do
    [ -e "$f" ] || { echo "FAIL check-file-size: no sources found"; exit 1; }
    n=$(wc -l < "$f" | tr -d ' ')
    if [ "$n" -gt "$LIMIT" ]; then
        echo "FAIL check-file-size: $f has $n lines (limit $LIMIT)"
        fail=1
    fi
done

for f in Makefile make/*.mk; do
    [ -e "$f" ] || { echo "FAIL check-file-size: no make rule files found"; exit 1; }
    n=$(wc -l < "$f" | tr -d ' ')
    if [ "$n" -gt "$LIMIT" ]; then
        echo "FAIL check-file-size: $f has $n lines (limit $LIMIT)"
        fail=1
    fi
done

if [ "$fail" -eq 0 ]; then
    biggest=$(wc -l src/*.c src/*.inc Makefile make/*.mk | grep -v ' total$' |
              sort -rn | head -1 | sed 's/^ *//; s/  */ /')
    echo "ok   check-file-size: biggest source file is $biggest"
fi

exit $fail
