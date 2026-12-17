#!/bin/sh
# P emitter-gate regression — decision (a): peer_* is interpreter-only.
#
# lume-core deliberately has NO native peer surface. The front end registers
# peer_send/peer_verify/peer_node/peer_nonce (typecheck.c) and the interpreter
# implements them behind the --peer / LUME_PEER=1 gate, but the two native
# emitters and rt.c must stay free of them: a compiled binary has no VM policy
# to consult, so a helper there would be an ungated node-messaging primitive.
# See docs/LAN_AGENT_LANGUAGE.md §5-6 (peer is interpreter-only, like spawn).
#
# Wired into `make check` (Linux, macOS and Windows/mingw lanes). Three checks,
# any of which fails the gate:
#   1. static  — no peer registration token in the emitters / rt.c
#   2. dynamic — --check accepts the fixture (typecheck knows peer), while
#                --compile-text rejects it with "call to unknown function"
#   3. positive control (POSIX only) — the interpreter leg CAN still peer
#                when the gate is opened, so 1+2 were not achieved by
#                removing peer_* from the language entirely.
# A self-check feeds a known-bad sample through the same static matcher, so a
# pattern that has gone blind cannot turn this gate green.

set -eu

cd "$(dirname "$0")/.."

BIN=./bin/lume-core
if [ ! -x "${BIN}" ]; then BIN=./bin/lume-core.exe; fi
if [ ! -x "${BIN}" ]; then
    echo "FAIL peer-native-gate: build the binary first (make all)"
    exit 1
fi

. tests/gate-sources.sh
STATIC_FILES=$(gate_sources)
PEER_TOKEN_RE='"(peer_send|peer_verify|peer_node|peer_nonce)"|native_peer|b_peer|lume_peer'

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0
trap 'exit 1' 1 2 3 15

# --- 0. self-check: the matcher must actually detect a registered peer -----
printf '%s\n' 'static const Bi BUILTINS[] = { { "peer_send", "lume_bi_peer_send" } };' > "${tmp}/selfcheck.c"
if ! grep -Eq "${PEER_TOKEN_RE}" "${tmp}/selfcheck.c"; then
    echo "FAIL peer-native-gate: static matcher is blind (self-check)"
    exit 1
fi
echo "ok   peer-native-gate: static matcher self-check"

# --- 1. static: emitters + rt.c carry no peer registration -----------------
for f in ${STATIC_FILES}; do
    if [ ! -f "${f}" ]; then
        echo "FAIL peer-native-gate: missing ${f}"
        exit 1
    fi
    if grep -nE "${PEER_TOKEN_RE}" "${f}" > "${tmp}/hits" 2>/dev/null; then
        echo "FAIL peer-native-gate: ${f} registers a peer token:"
        cat "${tmp}/hits"
        echo "       decision (a) keeps peer interpreter-only; see docs/LAN_AGENT_LANGUAGE.md §5"
        exit 1
    fi
done
echo "ok   peer-native-gate: no peer token in emitters / rt.c"

# --- 2. dynamic: front end knows peer, the text emitter refuses it ---------
FIXTURE=tests/peer-native-denied.lume
if [ ! -f "${FIXTURE}" ]; then
    echo "FAIL peer-native-gate: missing ${FIXTURE}"
    exit 1
fi

if ! "${BIN}" --check "${FIXTURE}" > "${tmp}/check.out" 2>&1; then
    echo "FAIL peer-native-gate: --check rejected the fixture (typecheck lost peer):"
    cat "${tmp}/check.out"
    exit 1
fi
echo "ok   peer-native-gate: --check knows peer"

if "${BIN}" --compile-text "${FIXTURE}" -o "${tmp}/denied" > "${tmp}/compile.out" 2>&1; then
    echo "FAIL peer-native-gate: --compile-text ACCEPTED a peer call"
    cat "${tmp}/compile.out"
    exit 1
fi
if ! grep -q "unknown function" "${tmp}/compile.out"; then
    echo "FAIL peer-native-gate: native compile failed for the wrong reason:"
    cat "${tmp}/compile.out"
    exit 1
fi
if [ -e "${tmp}/denied" ] || [ -e "${tmp}/denied.exe" ]; then
    echo "FAIL peer-native-gate: a native binary was still produced"
    exit 1
fi
echo "ok   peer-native-gate: --compile-text refuses peer (call to unknown function)"

# --- 3. positive control (POSIX only): interpreter leg still peers ---------
case "$(uname -s 2>/dev/null || echo unknown)" in
    MINGW*|MSYS*|CYGWIN*|Windows_NT)
        echo "skip peer-native-gate: interpreter positive control (no POSIX peer on Windows)"
        ;;
    *)
        if ! env -u LUME_PEER PEER_SHARED=peer-ctrl-key PEER_NAME=peer-ctrl \
                "${BIN}" --peer tests/peer-native-gate.lume > "${tmp}/interp.out" 2>&1; then
            echo "FAIL peer-native-gate: interpreter positive control crashed:"
            cat "${tmp}/interp.out"
            exit 1
        fi
        if ! grep -q "PASS interpreter peer available" "${tmp}/interp.out" || \
           grep -q FAIL "${tmp}/interp.out"; then
            echo "FAIL peer-native-gate: interpreter positive control did not pass:"
            cat "${tmp}/interp.out"
            exit 1
        fi
        echo "ok   peer-native-gate: interpreter leg still peers (gated)"
        ;;
esac

echo "==> peer-native-gate: decision (a) holds — interpreter-only, native closed"
