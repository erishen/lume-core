#!/bin/sh
# SSRF gate parity: a compiled program must be refused a private/loopback/
# metadata target exactly the way the interpreter refuses it.
#
# Found on 2026-12-16 by the broad backend sweep (examples/http-get.lume,
# tests/builtins-http-noproxy.lume diverged): the interpreter answered
#
#     http_get(): refused — 127.0.0.1 resolves to a private/reserved address
#
# while both native backends answered ok=1, status=200 -- they had dialled it.
# Root cause: src/bridge_native_g_sql_http.inc read the `allow_private` option
# and then dropped it on the floor (`(void)allow_private;`), so the compiled
# http_get had no gate at all, not even on the cloud metadata address
# 169.254.169.254. The check itself now lives in src/http_ssrf.h, one copy used
# by both lanes (the interpreter via builtins_http_a_ssrf.inc).
#
# Every case here is offline by construction: the gate answers before a socket
# is opened, so a refusal needs no network and a test run cannot hang on DNS
# for a public name. The escape hatch is covered too -- allow_private: true
# must still reach a loopback server, which the last block starts itself.
#
# What a failure means:
#   * "was dialled" -> the gate is missing again on that backend;
#   * "wrong reason" -> the backend refused, but not for the private-address
#     reason (a DNS/connect error also reads ok=0, so the message is checked).

set -u
cd "$(dirname "$0")/.." || exit 1

BIN=${LUME_BIN:-./bin/lume-core}
case "$BIN" in
*/*) ;;
*) BIN="./$BIN" ;;
esac
if [ ! -x "$BIN" ]; then
    echo "FAIL ssrf-parity: no binary at $BIN (run make all)" >&2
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
    echo "note ssrf-parity: no libLLVM, llvm leg skipped"
fi

legs="text"
[ "$have_llvm" = 1 ] && legs="text llvm"

# refused NAME URL -- all three backends must report ok=false with the
# private/reserved reason. Nothing is dialled, so this is safe offline.
refused() {
    name=$1
    url=$2
    cat > "$tmp/$name.lume" <<EOF
let r = http_get("$url");
print(str(r.ok) + "|" + str(r.status) + "|" + r.err);
EOF

    want="false|0|http_get(): refused — $3 resolves to a private/reserved address"
    got=$("$BIN" "$tmp/$name.lume" 2>&1)
    if [ "$got" != "$want" ]; then
        echo "FAIL ssrf-parity: $name interp printed '$got', want '$want'" >&2
        fail=1
        return
    fi
    for leg in $legs; do
        if ! "$BIN" --compile-$leg "$tmp/$name.lume" -o "$tmp/$name.$leg" \
                > "$tmp/$name.$leg.log" 2>&1; then
            echo "FAIL ssrf-parity: $name did not compile on $leg:" >&2
            sed 's/^/    /' "$tmp/$name.$leg.log" >&2
            fail=1
            continue
        fi
        out=$("$tmp/$name.$leg" 2>&1)
        if [ "$out" != "$want" ]; then
            case "$out" in
            true*|1*) echo "FAIL ssrf-parity: $name was dialled on $leg ($out)" >&2 ;;
            *) echo "FAIL ssrf-parity: $name on $leg printed '$out', want '$want'" >&2 ;;
            esac
            fail=1
        fi
    done
    [ "$fail" = 0 ] && echo "ok   ssrf-parity: $name refuses on every backend"
}

refused loopback  http://127.0.0.1:9/ 127.0.0.1
refused metadata  http://169.254.169.254/latest/meta-data/ 169.254.169.254
refused anyaddr   http://0.0.0.0:9/ 0.0.0.0
refused rfc1918   http://10.1.2.3:9/ 10.1.2.3
refused cgnat     http://100.64.0.1:9/ 100.64.0.1
refused ipv6-loop http://[::1]:9/ ::1

# The escape hatch still works: allow_private: true reaches a loopback server.
# Skipped when nothing can listen (no python3) -- the refusals above are the
# gate's own guarantee, this block only proves the option is not a dead letter.
if command -v python3 >/dev/null 2>&1; then
    mkdir -p "$tmp/pub"
    printf 'gated' > "$tmp/pub/i.txt"
    port=8973
    ( cd "$tmp/pub" && exec python3 -m http.server "$port" >/dev/null 2>&1 ) &
    srv=$!
    # Wait for the listener rather than sleeping a fixed second: a busy machine
    # answered "connection refused" here once and looked like a gate failure.
    i=0
    while [ $i -lt 40 ]; do
        if python3 - "$port" <<'PY' >/dev/null 2>&1
import socket, sys
s = socket.socket()
s.settimeout(0.2)
sys.exit(0 if s.connect_ex(("127.0.0.1", int(sys.argv[1]))) == 0 else 1)
PY
        then break; fi
        i=$((i + 1))
    done
    cat > "$tmp/allow.lume" <<EOF
let r = http_get("http://127.0.0.1:$port/i.txt", { allow_private: true });
print(str(r.ok) + "|" + r.body);
EOF
    want="true|gated"
    got=$("$BIN" "$tmp/allow.lume" 2>&1)
    if [ "$got" != "$want" ]; then
        echo "FAIL ssrf-parity: allow_private interp printed '$got', want '$want'" >&2
        fail=1
    fi
    for leg in $legs; do
        if ! "$BIN" --compile-$leg "$tmp/allow.lume" -o "$tmp/allow.$leg" \
                > "$tmp/allow.$leg.log" 2>&1; then
            echo "FAIL ssrf-parity: allow_private did not compile on $leg:" >&2
            sed 's/^/    /' "$tmp/allow.$leg.log" >&2
            fail=1
            continue
        fi
        out=$("$tmp/allow.$leg" 2>&1)
        if [ "$out" != "$want" ]; then
            echo "FAIL ssrf-parity: allow_private on $leg printed '$out', want '$want'" >&2
            fail=1
        fi
    done
    kill "$srv" 2>/dev/null
    wait "$srv" 2>/dev/null
    [ "$fail" = 0 ] && echo "ok   ssrf-parity: allow_private still reaches a loopback server"
else
    echo "note ssrf-parity: no python3, allow_private leg skipped"
fi

if [ "$fail" -ne 0 ]; then
    echo "FAIL ssrf-parity" >&2
    exit 1
fi
echo "==> ssrf-parity 通过（私网/回环/元数据地址三腿同拒，allow_private 可放行）"