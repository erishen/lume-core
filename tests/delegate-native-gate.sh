#!/bin/sh
# C emitter-gate regression — decision (a): delegate_* is interpreter-only.
#
# lume-core deliberately has NO native delegate surface. The front end registers
# delegate_submit/delegate_observe/delegate_status (typecheck.c) and the
# interpreter implements them behind the --delegate / LUME_DELEGATE=1 gate, but
# the two native emitters and rt.c must stay free of them: a compiled binary
# has no VM policy to consult, so a helper there would be an ungated
# task-delegation primitive. See docs/LAN_AGENT_LANGUAGE.md §9 (delegate is
# interpreter-only, like peer/spawn).
#
# Wired into `make check` (Linux, macOS and Windows/mingw lanes). Three checks,
# any of which fails the gate:
#   1. static  — no delegate registration token in the emitters / rt.c
#   2. dynamic — --check accepts the fixture (typecheck knows delegate), while
#                --compile-text rejects it with "call to unknown function"
#   3. positive control (POSIX only) — the interpreter leg CAN still delegate
#                when the gate is opened, so 1+2 were not achieved by
#                removing delegate_* from the language entirely.
# A self-check feeds a known-bad sample through the same static matcher, so a
# pattern that has gone blind cannot turn this gate green.

set -eu

cd "$(dirname "$0")/.."

BIN=./bin/lume-core
if [ ! -x "${BIN}" ]; then BIN=./bin/lume-core.exe; fi
if [ ! -x "${BIN}" ]; then
    echo "FAIL delegate-native-gate: build the binary first (make all)"
    exit 1
fi

. tests/gate-sources.sh
STATIC_FILES=$(gate_sources)
DELEGATE_TOKEN_RE='"(delegate_submit|delegate_observe|delegate_status)"|native_delegate|b_delegate|lume_delegate'

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0
trap 'exit 1' 1 2 3 15

# --- 0. self-check: the matcher must actually detect a registered delegate ---
printf '%s\n' 'static const Bi BUILTINS[] = { { "delegate_submit", "lume_bi_delegate_submit" } };' > "${tmp}/selfcheck.c"
if ! grep -Eq "${DELEGATE_TOKEN_RE}" "${tmp}/selfcheck.c"; then
    echo "FAIL delegate-native-gate: static matcher is blind (self-check)"
    exit 1
fi
echo "ok   delegate-native-gate: static matcher self-check"

# --- 1. static: emitters + rt.c carry no delegate registration --------------
for f in ${STATIC_FILES}; do
    if [ ! -f "${f}" ]; then
        echo "FAIL delegate-native-gate: missing ${f}"
        exit 1
    fi
    if grep -nE "${DELEGATE_TOKEN_RE}" "${f}" > "${tmp}/hits" 2>/dev/null; then
        echo "FAIL delegate-native-gate: ${f} registers a delegate token:"
        cat "${tmp}/hits"
        echo "       decision (a) keeps delegate interpreter-only; see docs/LAN_AGENT_LANGUAGE.md §9"
        exit 1
    fi
done
echo "ok   delegate-native-gate: no delegate token in emitters / rt.c"

# --- 2. dynamic: front end knows delegate, the text emitter refuses it ------
FIXTURE=tests/delegate-native-denied.lume
if [ ! -f "${FIXTURE}" ]; then
    echo "FAIL delegate-native-gate: missing ${FIXTURE}"
    exit 1
fi

if ! "${BIN}" --check "${FIXTURE}" > "${tmp}/check.out" 2>&1; then
    echo "FAIL delegate-native-gate: --check rejected the fixture (typecheck lost delegate):"
    cat "${tmp}/check.out"
    exit 1
fi
echo "ok   delegate-native-gate: --check knows delegate"

if "${BIN}" --compile-text "${FIXTURE}" -o "${tmp}/denied" > "${tmp}/compile.out" 2>&1; then
    echo "FAIL delegate-native-gate: --compile-text ACCEPTED a delegate call"
    cat "${tmp}/compile.out"
    exit 1
fi
if ! grep -q "unknown function" "${tmp}/compile.out"; then
    echo "FAIL delegate-native-gate: native compile failed for the wrong reason:"
    cat "${tmp}/compile.out"
    exit 1
fi
if [ -e "${tmp}/denied" ] || [ -e "${tmp}/denied.exe" ]; then
    echo "FAIL delegate-native-gate: a native binary was still produced"
    exit 1
fi
echo "ok   delegate-native-gate: --compile-text refuses delegate (call to unknown function)"

# --- 3. positive control (POSIX only): interpreter leg still delegates ------
case "$(uname -s 2>/dev/null || echo unknown)" in
    MINGW*|MSYS*|CYGWIN*|Windows_NT)
        echo "skip delegate-native-gate: interpreter positive control (no POSIX delegate on Windows)"
        ;;
    *)
        if ! env -u LUME_DELEGATE DELEGATE_TASK_DIR="${tmp}/empty" \
                "${BIN}" --delegate tests/delegate-native-gate.lume > "${tmp}/interp.out" 2>&1; then
            echo "FAIL delegate-native-gate: interpreter positive control crashed:"
            cat "${tmp}/interp.out"
            exit 1
        fi
        if ! grep -q "PASS interpreter delegate available" "${tmp}/interp.out" || \
           grep -q FAIL "${tmp}/interp.out"; then
            echo "FAIL delegate-native-gate: interpreter positive control did not pass:"
            cat "${tmp}/interp.out"
            exit 1
        fi
        echo "ok   delegate-native-gate: interpreter leg still delegates (gated)"
        ;;
esac

echo "==> delegate-native-gate: decision (a) holds — interpreter-only, native closed"
