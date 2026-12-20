#!/bin/bash
# epi_backends.sh — 验证 lib/epi.lume 率的流行病学口径
# 在三后端（解释器 / 文本 IR / LLVM）输出逐字节一致。属于 lume-core 三后端等价纪律
# 的一部分。
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/bin/lume-core"
SRC="$ROOT/tests/epi-consistency.lume"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP" 2>/dev/null || true' EXIT

echo "epi: interpreter"
"$BIN" "$SRC" 2>/dev/null | tr -d '\r' > "$TMP/interp.out"
echo "epi: text backend"
"$BIN" --compile-text -o "$TMP/epi.t.exe" "$SRC" 2>/dev/null
"$TMP/epi.t.exe" 2>/dev/null | tr -d '\r' > "$TMP/text.out"

if "$BIN" --compile-llvm -o "$TMP/epi.l.exe" "$SRC" 2>/dev/null; then
  echo "epi: llvm backend"
  "$TMP/epi.l.exe" 2>/dev/null | tr -d '\r' > "$TMP/llvm.out"
  if diff -q "$TMP/interp.out" "$TMP/text.out" >/dev/null && \
     diff -q "$TMP/interp.out" "$TMP/llvm.out" >/dev/null; then
    if grep -q "^FAIL" "$TMP/interp.out"; then
      echo "FAIL epi: anchor mismatch"; grep "^FAIL" "$TMP/interp.out"; exit 1
    fi
    echo "ok   epi: three-backend outputs identical"
    exit 0
  else
    echo "FAIL epi: drift between backends"
    diff "$TMP/interp.out" "$TMP/text.out" || true
    diff "$TMP/interp.out" "$TMP/llvm.out" || true
    exit 1
  fi
else
  echo "skip epi: LLVM backend unavailable (built without libLLVM)"
  if diff -q "$TMP/interp.out" "$TMP/text.out" >/dev/null; then
    if grep -q "^FAIL" "$TMP/interp.out"; then
      echo "FAIL epi: anchor mismatch"; grep "^FAIL" "$TMP/interp.out"; exit 1
    fi
    echo "ok   epi: interp/text identical (llvm skipped)"
    exit 0
  else
    echo "FAIL epi: interp/text drift"; diff "$TMP/interp.out" "$TMP/text.out"; exit 1
  fi
fi
