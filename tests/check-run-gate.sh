#!/bin/sh
# P20-3 gate: `lume --check` must warn when the entry script declares a
# service entrypoint (route/server/tool/verbs) but never calls run() at top
# level — the exact shape that exits rc=0 with "parse OK" while the service
# never starts. Check mode stops before exec, so vm.run_called/route_count
# are always zero; main.c does a static scan of the entry module's top level.
#
# The warning is a warning, not an error: library-style files legitimately
# declare routes without run(), and rc must stay 0 for --check. A script that
# calls run() — or a plain compute script with no entrypoint — must be silent.
#
# The run path asks the same question, so the last two legs pin that down: a
# plain script must be silent on stderr when executed ("a script is just a
# file, no run()" is the language's headline), and a route-only script — the
# one shape that was meant to be a service — still gets its single note.

set -eu

cd "$(dirname "$0")/.."

BIN=./bin/lume-core
if [ ! -x "${BIN}" ]; then BIN=./bin/lume-core.exe; fi
if [ ! -x "${BIN}" ]; then
    echo "FAIL check-run-gate: build the binary first (make all)"
    exit 1
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0
trap 'exit 1' 1 2 3 15

WARN='never calls run() at top level'

# expect_warning <name> <source-file>
expect_warning() {
    name=$1; src=$2
    if ! "${BIN}" --check "${src}" > "${tmp}/${name}.out" 2>&1; then
        echo "FAIL check-run-gate: --check rejected ${name} (rc != 0):"
        cat "${tmp}/${name}.out"; exit 1
    fi
    if ! grep -q "$WARN" "${tmp}/${name}.out"; then
        echo "FAIL check-run-gate: ${name} should warn but did not:"
        cat "${tmp}/${name}.out"; exit 1
    fi
}

# expect_silent <name> <source-file>
expect_silent() {
    name=$1; src=$2
    if ! "${BIN}" --check "${src}" > "${tmp}/${name}.out" 2>&1; then
        echo "FAIL check-run-gate: --check rejected ${name} (rc != 0):"
        cat "${tmp}/${name}.out"; exit 1
    fi
    if grep -q "$WARN" "${tmp}/${name}.out"; then
        echo "FAIL check-run-gate: ${name} should be silent but warned:"
        cat "${tmp}/${name}.out"; exit 1
    fi
}

cat > "${tmp}/route-only.lume" <<'EOF'
get "/", (req) => { return "ok"; };
EOF

cat > "${tmp}/server-only.lume" <<'EOF'
server { host = "127.0.0.1"; port = 8891; }
EOF

cat > "${tmp}/route-with-run.lume" <<'EOF'
server { host = "127.0.0.1"; port = 8891; }
get "/", (req) => { return "ok"; };
run();
EOF

cat > "${tmp}/plain.lume" <<'EOF'
let x = 1 + 2;
print(str(x));
EOF

# A helper function that calls run() is NOT a top-level entrypoint — the
# scan must not descend into function bodies (nor should it be fooled into
# treating the declaration itself as a run() call).
cat > "${tmp}/run-in-func.lume" <<'EOF'
get "/", (req) => { return "ok"; };
func start() { run(); }
EOF

expect_warning route-only     "${tmp}/route-only.lume"
expect_warning server-only    "${tmp}/server-only.lume"
expect_warning run-in-func    "${tmp}/run-in-func.lume"
expect_silent  route-with-run "${tmp}/route-with-run.lume"
expect_silent  plain          "${tmp}/plain.lume"

# Run-time note: plain stays silent, route-only still says so once.
if ! "${BIN}" "${tmp}/plain.lume" > /dev/null 2> "${tmp}/plain.run.err"; then
    echo "FAIL check-run-gate: plain script failed to execute"; exit 1
fi
if [ -s "${tmp}/plain.run.err" ]; then
    echo "FAIL check-run-gate: plain script must be silent on stderr at run time:"
    cat "${tmp}/plain.run.err"; exit 1
fi

if ! "${BIN}" "${tmp}/route-only.lume" > /dev/null 2> "${tmp}/route.run.err"; then
    echo "FAIL check-run-gate: route-only script failed to execute"; exit 1
fi
if ! grep -q 'completed without run()' "${tmp}/route.run.err"; then
    echo "FAIL check-run-gate: route-only script should note the missing run():"
    cat "${tmp}/route.run.err"; exit 1
fi

echo "ok check-run-gate"
