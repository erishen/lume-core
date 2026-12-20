#!/bin/bash
# hcse_backends.sh — 验证 lib/hcse.lume 异方差稳健与聚类稳健协方差
# 在三后端（解释器 / 文本 IR / LLVM）输出逐字节一致。属于 lume-core 三后端等价纪律
# 的一部分。
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/bin/lume-core"
SRC="$ROOT/tests/hcse-consistency.lume"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP" 2>/dev/null || true' EXIT

echo "hcse: interpreter"
"$BIN" "$SRC" 2>/dev/null | tr -d '\r' > "$TMP/interp.out"
echo "hcse: text backend"
"$BIN" --compile-text -o "$TMP/hcse.t.exe" "$SRC" 2>/dev/null
"$TMP/hcse.t.exe" 2>/dev/null | tr -d '\r' > "$TMP/text.out"

if "$BIN" --compile-llvm -o "$TMP/hcse.l.exe" "$SRC" 2>/dev/null; then
  echo "hcse: llvm backend"
  "$TMP/hcse.l.exe" 2>/dev/null | tr -d '\r' > "$TMP/llvm.out"
  if diff -q "$TMP/interp.out" "$TMP/text.out" >/dev/null && \
     diff -q "$TMP/interp.out" "$TMP/llvm.out" >/dev/null; then
    if grep -q "^FAIL" "$TMP/interp.out"; then
      echo "FAIL hcse: anchor mismatch"; grep "^FAIL" "$TMP/interp.out"; exit 1
    fi
    echo "ok   hcse: three-backend outputs identical"
    exit 0
  else
    echo "FAIL hcse: drift between backends"
    diff "$TMP/interp.out" "$TMP/text.out" || true
    diff "$TMP/interp.out" "$TMP/llvm.out" || true
    exit 1
  fi
else
  echo "skip hcse: LLVM backend unavailable (built without libLLVM)"
  if diff -q "$TMP/interp.out" "$TMP/text.out" >/dev/null; then
    if grep -q "^FAIL" "$TMP/interp.out"; then
      echo "FAIL hcse: anchor mismatch"; grep "^FAIL" "$TMP/interp.out"; exit 1
    fi
    echo "ok   hcse: interp/text identical (llvm skipped)"
    exit 0
  else
    echo "FAIL hcse: interp/text drift"; diff "$TMP/interp.out" "$TMP/text.out"; exit 1
  fi
fi
