#!/bin/sh
# try() and divisor guards: the two lanes that used to answer differently from
# the interpreter, found on 2026-12-16 while auditing the remaining builtin
# gaps of the native backends.
#
#   * try(() => <builtin that fails>) captured the error in the interpreter but
#     the native lanes crashed or lied. The message was put into the { ok, err }
#     map as the raw static buffer lume_error_end() returns -- no lume string
#     header -- and the read typed the cell as a container, so str(r.err)
#     parsed the message bytes as a LumeMap header. --compile-text segfaulted
#     on EVERY captured error; the libLLVM lane survived but printed `null`
#     because its copy of the getter table read the err cell through the
#     tag-strict obj getter. The cell now reads as a boxed any (map_get_ty in
#     both emitters) and the message is copied into a real string
#     (lume_error_end_str).
#
#   * `/` and `%` never checked the divisor natively: `1 / 0` answered inf,
#     `n % 0` was undefined (SIGFPE on arm64), and docs/SPEC.md 6.3's own
#     example -- try(() => 1 / 0) -> {"ok":null,"err":"division by zero"} --
#     reported success. Both operators now go through lume_div_guard /
#     lume_mod_guard, which raise the interpreter's messages and answer 0 on
#     the error path.
#
# Every case runs on the interpreter and on both native backends and must agree
# byte for byte.

set -u
cd "$(dirname "$0")/.." || exit 1

BIN=${LUME_BIN:-./bin/lume-core}
if [ ! -x "$BIN" ]; then
    echo "FAIL try-parity: no binary at $BIN (run make all)" >&2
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
    echo "note try-parity: no libLLVM, llvm leg skipped"
fi

# agree NAME SRC EXPECTED -- stdout must match on all three backends byte for
# byte, and match EXPECTED.
agree() {
    name=$1
    src=$2
    want=$3
    printf '%s\n' "$src" > "$tmp/$name.lume"

    got=$("$BIN" "$tmp/$name.lume" 2>&1)
    if [ "$got" != "$want" ]; then
        echo "FAIL try-parity: $name interp printed '$got', want '$want'" >&2
        fail=1
        return
    fi
    for leg in text llvm; do
        [ "$leg" = llvm ] && [ "$have_llvm" = 0 ] && continue
        if ! "$BIN" --compile-$leg "$tmp/$name.lume" -o "$tmp/$name.$leg.bin" \
                > "$tmp/$name.$leg" 2>&1; then
            echo "FAIL try-parity: $name did not compile on $leg:" >&2
            sed 's/^/    /' "$tmp/$name.$leg" >&2
            fail=1
            continue
        fi
        out=$("$tmp/$name.$leg.bin" 2>&1)
        if [ "$out" != "$want" ]; then
            echo "FAIL try-parity: $name on $leg printed '$out', want '$want'" >&2
            fail=1
        fi
    done
    echo "ok   try-parity: $name agrees ($want)"
}

# dies NAME SRC NEEDLE -- all three backends must exit non-zero and mention
# NEEDLE. The native prefix is "lume(native): " and the interpreter's is
# "lume: ", so only the message itself is compared.
dies() {
    name=$1
    src=$2
    needle=$3
    printf '%s\n' "$src" > "$tmp/$name.lume"

    if "$BIN" "$tmp/$name.lume" > "$tmp/$name.i" 2>&1; then
        echo "FAIL try-parity: $name survived the interpreter" >&2
        fail=1
        return
    fi
    grep -q "$needle" "$tmp/$name.i" || {
        echo "FAIL try-parity: $name interpreter did not say '$needle':" >&2
        sed 's/^/    /' "$tmp/$name.i" >&2
        fail=1
    }
    for leg in text llvm; do
        [ "$leg" = llvm ] && [ "$have_llvm" = 0 ] && continue
        if ! "$BIN" --compile-$leg "$tmp/$name.lume" -o "$tmp/$name.$leg.bin" \
                > "$tmp/$name.$leg" 2>&1; then
            echo "FAIL try-parity: $name did not compile on $leg:" >&2
            sed 's/^/    /' "$tmp/$name.$leg" >&2
            fail=1
            continue
        fi
        "$tmp/$name.$leg.bin" > "$tmp/$name.$leg.out" 2>&1 && {
            echo "FAIL try-parity: $name survived on $leg (want a $needle death)" >&2
            fail=1
            continue
        }
        grep -q "$needle" "$tmp/$name.$leg.out" || {
            echo "FAIL try-parity: $name on $leg did not say '$needle':" >&2
            sed 's/^/    /' "$tmp/$name.$leg.out" >&2
            fail=1
        }
    done
    echo "ok   try-parity: $name dies with '$needle' on every backend"
}

# --- try() carrying a message ---------------------------------------------
agree try-err-base64   'let r = try(() => base64_decode("A")); print(str(r.err));' \
                       'base64_decode(): length must be a multiple of 4'
agree try-err-hex      'let r = try(() => hex_decode("6a6")); print(str(r.err));' \
                       'hex_decode(): odd-length hex string'
agree try-err-json     'let r = try(() => json("{")); print(str(r.err));' \
                       'json parse error (at offset 1)'
agree try-err-get      'let r = try(() => base64_decode("A")); print(str(get(r, "err", null)));' \
                       'base64_decode(): length must be a multiple of 4'
agree try-err-upper    'let r = try(() => base64_decode("A")); print(upper(str(r.err)));' \
                       'BASE64_DECODE(): LENGTH MUST BE A MULTIPLE OF 4'
agree try-err-len      'let r = try(() => hex_decode("6a6")); print(len(str(r.err)));' 35
agree try-ok-clean     'let r = try(() => upper("ab")); print(str(r.ok)); print(str(r.err));' \
                       'AB
null'
agree try-err-branch   'let r = try(() => base64_decode("A"));
if (r.err != null) { print("failed"); } else { print("clean"); }' failed

# --- the string builtins bridged in the same sweep ------------------------
# url_encode / hex_decode / strftime / num_str were interpreter-only: both
# native backends answered "call to unknown function", so a program that
# percent-encoded a slug, closed the SigV4 key chain, formatted a timestamp or
# needed a round-trip float spelling ran interpreted and would not compile.
agree url-encode       'print(url_encode("a b/中文?x=1"));' \
                       'a%20b/%E4%B8%AD%E6%96%87?x=1'
agree hex-decode       'print(hex_decode("6a6b"));'                        jk
agree hex-decode-nul   'print(len(hex_decode("6a00")));'                   2
agree strftime-epoch   'print(strftime("%Y-%m-%d", 0));'                   1970-01-01
agree strftime-year    'print(strftime("%Y", 1700000000));'                2023
agree num-str-int      'print(num_str(42)); print(num_str(-7));'           '42
-7'
agree num-str-round    'print(num_str(3.14159265358979));'                 3.14159265358979
agree num-str-display  'print(str(3.14159265358979));'                     3.14159

# --- divisor guards -------------------------------------------------------
agree try-div-int      'print(str(try(() => 1 / 0)));' \
                       '{"ok":null,"err":"division by zero"}'
agree try-div-var      'let z = 0;
print(str(try(() => 10 / z)));' '{"ok":null,"err":"division by zero"}'
agree try-div-float    'print(str(try(() => 1.0 / 0.0)));' \
                       '{"ok":null,"err":"division by zero"}'
agree try-mod-int      'print(str(try(() => 10 % 0)));' \
                       '{"ok":null,"err":"modulo by zero"}'
agree div-clean        'print(str(7 / 2)); print(str(1.0 / 4.0));' '3.5
0.25'
agree mod-clean        'print(str(10 % 3)); print(str(-7 % 2));' '1
-1'

# --- `string + null` is an error, not "". ---------------------------------
# env() of an unset name is null (SPEC 6.1); the interpreter's `+` rejects a
# null string operand, while the native lanes took lume_str_len(NULL) == 0 and
# concatenated to "" -- so a missing config value silently became empty when
# compiled. lume_bi_cat now raises the interpreter's message, line prefix and
# all (the line is passed in by the emitter, which is why the signature carries
# one), so try() captures the same text.
agree concat-null-env  'let r = try(() => "host=" + env("LUME_TRY_PARITY_UNSET"));
print(str(r.err));' 'line 1: operator needs numbers'
agree concat-null-var  'let s: string = null;
let r = try(() => "a" + s);
print(str(r));' '{"ok":null,"err":"line 2: operator needs numbers"}'
agree concat-clean     'print("a" + "b"); print(str(1) + "-" + str(2));' 'ab
1-2'

dies concat-null-fatal 'let s: string = null; print("a" + s);' 'operator needs numbers'

dies div-zero-fatal    'print(1 / 0);'      'division by zero'
dies mod-zero-fatal    'print(10 % 0);'     'modulo by zero'

if [ "$fail" != 0 ]; then
    echo "FAIL try-parity: see the messages above" >&2
    exit 1
fi
echo "ok   try-parity: all cases agree across the three backends"