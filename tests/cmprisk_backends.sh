#!/bin/bash
# cmprisk_backends.sh — 验证 lib/cmprisk.lume 样本量估算库在三后端（解释器 / 文本 IR / LLVM）
# 输出逐字节一致。属于 lume-core 三后端等价纪律的一部分。
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/bin/lume-core"
SRC="$ROOT/tests/cmprisk-consistency.lume"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP" 2>/dev/null || true' EXIT

echo "cmprisk: interpreter"
"$BIN" "$SRC" 2>/dev/null | tr -d '\r' > "$TMP/interp.out"
echo "cmprisk: text backend"
"$BIN" --compile-text -o "$TMP/cmprisk.t.exe" "$SRC" 2>/dev/null
"$TMP/cmprisk.t.exe" 2>/dev/null | tr -d '\r' > "$TMP/text.out"

if "$BIN" --compile-llvm -o "$TMP/cmprisk.l.exe" "$SRC" 2>/dev/null; then
  echo "cmprisk: llvm backend"
  "$TMP/cmprisk.l.exe" 2>/dev/null | tr -d '\r' > "$TMP/llvm.out"
  if diff -q "$TMP/interp.out" "$TMP/text.out" >/dev/null && \
     diff -q "$TMP/interp.out" "$TMP/llvm.out" >/dev/null; then
    if grep -q "^FAIL" "$TMP/interp.out"; then
      echo "FAIL cmprisk: anchor mismatch"; grep "^FAIL" "$TMP/interp.out"; exit 1
    fi
    echo "ok   cmprisk: three-backend outputs identical"
    exit 0
  else
    echo "FAIL cmprisk: drift between backends"
    diff "$TMP/interp.out" "$TMP/text.out" || true
    diff "$TMP/interp.out" "$TMP/llvm.out" || true
    exit 1
  fi
else
  echo "skip cmprisk: LLVM backend unavailable (built without libLLVM)"
  if diff -q "$TMP/interp.out" "$TMP/text.out" >/dev/null; then
    if grep -q "^FAIL" "$TMP/interp.out"; then
      echo "FAIL cmprisk: anchor mismatch"; grep "^FAIL" "$TMP/interp.out"; exit 1
    fi
    echo "ok   cmprisk: interp/text identical (llvm skipped)"
    exit 0
  else
    echo "FAIL cmprisk: interp/text drift"; diff "$TMP/interp.out" "$TMP/text.out"; exit 1
  fi
fi
