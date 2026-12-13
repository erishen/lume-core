#!/bin/sh
# Gate (2026-12-13): `--check` must reject a bare `[]` literal where the
# callee's signature has already settled on a list element type.
#
# The shape is real: `f([])` for `func f(v: float[])` passed `--check` and ran
# fine under the interpreter, while both compiled backends refused it -- the
# one-signature-per-name rule reports "argument 1 of 'f' is a ?[], but the
# parameter was already resolved as a float[]" -- with no line the writer could
# act on. The checker now gives the same verdict one step earlier and names
# the fix (`let v: float[] = []`).
#
# The gate also pins what must stay legal, because the same rule could easily
# overreach: annotated empty lists (`let v: float[] = []`, then `f(v)`),
# any-typed parameters, and the many `get(map, key, [])` / `print([])` /
# `[] == []` shapes the existing tests already rely on.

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

# Both messages have to name the literal; the rest of the wording differs
# because only one of them can point at a binding by name.
DIAG='empty []'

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

# The same verdict has to reach the binding shape. `let a = [];` carries no
# element type either, and the emitters refuse it for the same reason; the type
# alone cannot say so (both shapes are list(any)), which is why the symbol
# records the initializer shape instead.
expect_reject binding 'func f(v: float[]): int { return len(v); }
let a = [];
print(f(a));'

# ...but only until something pins the elements: this one is well typed, and
# the mark must not outlive the assignment.
expect_ok assigned 'func f(v: float[]): int { return len(v); }
let a = [];
a = [1.0];
print(f(a));'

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
