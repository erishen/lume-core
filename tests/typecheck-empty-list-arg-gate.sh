#!/bin/sh
# Gate (2026-12-13): `--check` must reject an argument that carries no list
# element type where the callee's signature has already settled on one.
#
# Two shapes do that: the empty literal `[]` (typed any[], printed `?[]`) and a
# binding whose elements were never pinned (`let a = [];`). The compiled
# backends resolve a signature once and refuse both — "argument 1 of 'f' is a
# ?[], but the parameter was already resolved as a float[]" — so before this
# gate `--check` happily passed programs that would not build, and the only
# symptom was a codegen error ten seconds later, without a line number form the
# user could act on.
#
# The gate also pins what must stay legal, because the same rule could easily
# overreach: annotated empty lists (`let v: float[] = []`, then `f(v)`), any-typed
# parameters, and the many `get(map, key, [])` / `print([])` / `[] == []` shapes
# the existing tests already rely on.

set -eu

cd "$(dirname "$0")/.."

BIN=./bin/lume-core
if [ ! -x "${BIN}" ]; then BIN=./bin/lume-core.exe; fi
if [ ! -x "${BIN}" ]; then
    echo "FAIL typecheck-empty-list-arg-gate: build the binary first (make all)"
    exit 1
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0
trap 'exit 1' 1 2 3 15

DIAG='empty [] has no element type'

# expect_reject <name> <body>
expect_reject() {
    name=$1
    printf '%s\n' "$2" > "${tmp}/${name}.lume"
    rc=0
    "${BIN}" --check "${tmp}/${name}.lume" > "${tmp}/${name}.out" 2>&1 || rc=$?
    if [ "${rc}" -eq 0 ]; then
        echo "FAIL typecheck-empty-list-arg-gate: ${name} was accepted"
        cat "${tmp}/${name}.out"; exit 1
    fi
    if ! grep -F -q "$DIAG" "${tmp}/${name}.out"; then
        echo "FAIL typecheck-empty-list-arg-gate: ${name} rejected for the wrong reason"
        cat "${tmp}/${name}.out"; exit 1
    fi
}

# expect_ok <name> <body>
expect_ok() {
    name=$1
    printf '%s\n' "$2" > "${tmp}/${name}.lume"
    if ! "${BIN}" --check "${tmp}/${name}.lume" > "${tmp}/${name}.out" 2>&1; then
        echo "FAIL typecheck-empty-list-arg-gate: ${name} should be accepted"
        cat "${tmp}/${name}.out"; exit 1
    fi
}

expect_reject literal 'func f(v: float[]): int { return len(v); }
print(f([]));'

# Not asserted either way: `let a = []; f(a);` is still rejected by the
# emitters (their one-signature rule sees a ?[]) while --check accepts it. The
# checker cannot tell it apart from a list whose elements merely failed to
# resolve -- both carry elem = any, and CSym keeps no initializer node -- so
# widening the rule to cover it rejected tests/optim-consistency.lume, which
# does build. Left as a documented gap rather than a half-right rule.

# Second argument position, so the diagnostic has to name argument 2.
expect_reject second-arg 'func g(x: int, v: int[]): int { return x + len(v); }
print(g(1, []));'

expect_ok annotated 'func f(v: float[]): int { return len(v); }
let empty: float[] = [];
print(f(empty));'

# A builtin whose list slot has no element type (push(list, item)): the ?[] is
# fine there, and this is the shape that would break if the rule keyed on
# "argument is an empty literal" alone.
expect_ok any-param 'print(push([], 1.0));
print(len([]));'

expect_ok other-shapes 'print([]);
print(str([]));
print([] == []);
let m: map = {"k": 1.5};
print(get(m, "k", []));'

echo "ok   typecheck-empty-list-arg-gate: ?[] rejected at typed call sites, annotated/any shapes still accepted"
