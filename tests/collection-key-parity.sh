#!/bin/sh
# Collection accessor parity: the key gate and the two container answers that
# used to disagree between the interpreter and the two native backends.
#
# Found on 2026-12-16 while auditing the get()/put() refusal paths (the same
# sweep that closed keys([1]), read_file(1) and lock_file's millisecond
# argument). Three separate defects, one theme -- the emitters trusted the
# operand's static type where the helper signature had already decided it:
#
#   * get(map, <non-string>) and put(map, <non-string>) emitted the operand's
#     own width into an i8* key slot. clang answered "Call parameter type does
#     not match" and the libLLVM lane died on verify with an IR fragment, so
#     the user never saw the interpreter's "expected string argument".
#   * put(list, "k", v) compiled cleanly -- lume_map_put_* take an i8*, so a
#     list pointer was accepted as a map and written through. The interpreter
#     refuses it ("put() key must be a map"); both backends now do too.
#   * len() answered 0 for every non-collection in the interpreter (SPEC
#     §6.2, documented) but refused to compile natively, and neither backend
#     counted a map literal's keys. A map literal is an anonymous struct, a
#     `type` struct is the same map interpreted, so both now answer their key
#     count; only pointer-shaped values (fn / namespace / enum) refuse.
#
# Every case below is run on the interpreter and on both native backends and
# must agree. Refusals must say "lume: line" -- a compiler diagnostic means the
# gate is missing again, which is the whole point of the check.

set -u
cd "$(dirname "$0")/.." || exit 1

BIN=${LUME_BIN:-./bin/lume-core}
if [ ! -x "$BIN" ]; then
    echo "FAIL collection-key-parity: no binary at $BIN (run make all)" >&2
    exit 1
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0
trap 'exit 1' 1 2 3 15

fail=0
have_llvm=1
if "$BIN" --compile-llvm /dev/null -o "$tmp/probe" >/dev/null 2>&1; then :
elif "$BIN" --compile-llvm /dev/null -o "$tmp/probe" 2>&1 | grep -q "needs a build with libLLVM"; then
    have_llvm=0
    echo "note collection-key-parity: no libLLVM, llvm leg skipped"
fi

# refuse NAME SRC -- the same wrong-typing must stop all three backends, and
# the native message must be a lume: diagnostic rather than a compiler's.
refuse() {
    name=$1
    src=$2
    printf '%s\n' "$src" > "$tmp/$name.lume"

    if ! "$BIN" --check "$tmp/$name.lume" > "$tmp/$name.chk" 2>&1; then
        echo "FAIL collection-key-parity: --check rejected $name (should be a runtime/codegen answer):" >&2
        sed 's/^/    /' "$tmp/$name.chk" >&2
        fail=1
        return
    fi

    if "$BIN" "$tmp/$name.lume" > "$tmp/$name.i" 2>&1; then
        echo "FAIL collection-key-parity: $name was accepted by the interpreter" >&2
        fail=1
        return
    fi

    for leg in text llvm; do
        [ "$leg" = llvm ] && [ "$have_llvm" = 0 ] && continue
        if "$BIN" --compile-$leg "$tmp/$name.lume" -o "$tmp/$name.$leg.bin" \
                > "$tmp/$name.$leg" 2>&1; then
            echo "FAIL collection-key-parity: $name compiled on the $leg backend" >&2
            fail=1
            continue
        fi
        if ! grep -q "lume: line" "$tmp/$name.$leg"; then
            echo "FAIL collection-key-parity: $name on $leg did not reach a lume refusal:" >&2
            sed 's/^/    /' "$tmp/$name.$leg" >&2
            fail=1
        fi
        if grep -qE "Call parameter type|command failed|invalid IR|ptr %" "$tmp/$name.$leg"; then
            echo "FAIL collection-key-parity: $name on $leg leaked a compiler/verifier diagnostic:" >&2
            sed 's/^/    /' "$tmp/$name.$leg" >&2
            fail=1
        fi
    done
    echo "ok   collection-key-parity: $name refuses on every backend"
}

# agree NAME SRC EXPECTED -- stdout must match on all three backends byte for
# byte, and match EXPECTED.
agree() {
    name=$1
    src=$2
    want=$3
    printf '%s\n' "$src" > "$tmp/$name.lume"

    got=$("$BIN" "$tmp/$name.lume" 2>&1)
    if [ "$got" != "$want" ]; then
        echo "FAIL collection-key-parity: $name interp printed '$got', want '$want'" >&2
        fail=1
        return
    fi
    for leg in text llvm; do
        [ "$leg" = llvm ] && [ "$have_llvm" = 0 ] && continue
        if ! "$BIN" --compile-$leg "$tmp/$name.lume" -o "$tmp/$name.$leg.bin" \
                > "$tmp/$name.$leg" 2>&1; then
            echo "FAIL collection-key-parity: $name did not compile on $leg:" >&2
            sed 's/^/    /' "$tmp/$name.$leg" >&2
            fail=1
            continue
        fi
        out=$("$tmp/$name.$leg.bin" 2>&1)
        if [ "$out" != "$want" ]; then
            echo "FAIL collection-key-parity: $name on $leg printed '$out', want '$want'" >&2
            fail=1
        fi
    done
    [ "$fail" = 0 ] && echo "ok   collection-key-parity: $name agrees ($want)"
}

# --- the key gate ---------------------------------------------------------
refuse get-map-int          'let m = {a: 1}; print(get(m, 2));'
refuse get-map-int-default  'let m = {a: 1}; print(get(m, 2, 0));'
refuse get-any-var-int      'let j = json("{\"a\":1}"); let i = 2; print(get(j, i));'
refuse get-list-str         'let xs = [1, 2]; print(get(xs, "a"));'
refuse put-map-int          'let m = {a: 1}; put(m, 2, 3);'
refuse put-list-str         'let xs = [1, 2]; put(xs, "a", 3);'
refuse put-any-var-int      'let j = json("{\"a\":1}"); let i = 2; put(j, i, 3);'

# --- the answers that must stay identical --------------------------------
agree get-map               'let m = {a: 7}; print(get(m, "a"));'                7
agree get-list-int          'let xs = [4, 5]; print(get(xs, 1));'                5
agree get-list-float-index  'let xs = [4, 5]; print(get(xs, 1.0));'              5
agree get-any-list-index    'let j = json("[1, 2]"); print(get(j, 0));'          1
agree put-map               'let m = {a: 1}; put(m, "b", 3); print(m);'          '{"a":1,"b":3}'
agree len-string            'print(len("abc"));'                                 3
agree len-list              'print(len([1, 2, 3]));'                             3
agree len-map-literal       'print(len({a: 1, b: 2}));'                          2
# bool reads answer bool, not 1/0: a slot stores 1/0 and the getters are the
# integer ones, so both native backends used to hand an i64 on (str() printed
# "1", the interpreter "true"). The list case did not even compile on the text
# backend -- it declared an i1 result over an i64 call.
agree get-map-bool          'let m = {b: true}; print(str(get(m, "b")));'          true
agree get-map-bool-default  'let m = {b: false}; print(str(get(m, "b", false)));'  false
agree get-list-bool         'let xs = [true, false]; print(str(get(xs, 1)));'      false
agree get-map-bool-json     'let m = {b: true}; print(json(get(m, "b")));'         true
agree len-int               'print(len(1));'                                     0
agree len-null              'print(len(null));'                                  0
agree len-named-struct      'type P = { x: int, y: int }; let p: P = { x: 1, y: 2 }; print(len(p));' 2
agree keys-named-struct     'type P = { x: int, y: int }; let p: P = { x: 1, y: 2 }; print(keys(p));' '["x","y"]'
agree keys-map-literal      'print(keys({a: 1}));'                               '["a"]'

# --- the typed getters read the LIVE tag ----------------------------------
# get() picks its getter from the *static* shape, and a map cell can hold a
# numeric kind the shape cannot see: `a / b` is always a float (SPEC 1.6), so a
# Result's ok is a float even when the arithmetic looks integral. The getters
# used to answer vals[i].num verbatim -- the double's bit pattern as an int64,
# 4613937818241073152 for 3.0 -- so `get(r, "ok", 0) == 3` was false natively
# and true interpreted. Numeric kinds now convert (float truncates, int widens).
agree get-result-ok-float   'func divide(a: int, b: int): Result {
  if (b == 0) { return { err: "division by zero" }; }
  return { ok: a / b };
}
func use(): Result { return { ok: divide(8, 2)? - 1 }; }
let r = use();
print(str(get(r, "ok", 0))); print(str(get(r, "ok", 0) == 3));' '3
true'
# A fractional ok read through an int default truncates (the typed read's
# int() coercion); a float default keeps it, which is the escape hatch for a
# receiver whose shape the emitter cannot know -- both answer the same on all
# three lanes.
agree get-ok-float-default  'func half(): Result { return { ok: 7 / 2 }; }
let r = half();
print(str(get(r, "ok", 0.0)));'             3.5

if [ "$fail" != 0 ]; then
    echo "==> collection-key-parity: FAILED" >&2
    exit 1
fi
echo "==> collection-key-parity: key types gated, container answers identical"