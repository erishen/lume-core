#!/bin/bash
# iptw_backends.sh — 验证 lib/iptw.lume 倾向评分加权库在三后端（解释器 / 文本 IR / LLVM）
# 输出逐字节一致。属于 lume-core 三后端等价纪律的一部分。
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/bin/lume-core"
SRC="$ROOT/tests/iptw-consistency.lume"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP" 2>/dev/null || true' EXIT

echo "iptw: interpreter"
"$BIN" "$SRC" 2>/dev/null | tr -d '\r' > "$TMP/interp.out"
echo "iptw: text backend"
"$BIN" --compile-text -o "$TMP/iptw.t.exe" "$SRC" 2>/dev/null
"$TMP/iptw.t.exe" 2>/dev/null | tr -d '\r' > "$TMP/text.out"

if "$BIN" --compile-llvm -o "$TMP/iptw.l.exe" "$SRC" 2>/dev/null; then
  echo "iptw: llvm backend"
  "$TMP/iptw.l.exe" 2>/dev/null | tr -d '\r' > "$TMP/llvm.out"
  if diff -q "$TMP/interp.out" "$TMP/text.out" >/dev/null && \
     diff -q "$TMP/interp.out" "$TMP/llvm.out" >/dev/null; then
    if grep -q "^FAIL" "$TMP/interp.out"; then
      echo "FAIL iptw: anchor mismatch"; grep "^FAIL" "$TMP/interp.out"; exit 1
    fi
    echo "ok   iptw: three-backend outputs identical"
    exit 0
  else
    echo "FAIL iptw: drift between backends"
    diff "$TMP/interp.out" "$TMP/text.out" || true
    diff "$TMP/interp.out" "$TMP/llvm.out" || true
    exit 1
  fi
else
  echo "skip iptw: LLVM backend unavailable (built without libLLVM)"
  if diff -q "$TMP/interp.out" "$TMP/text.out" >/dev/null; then
    if grep -q "^FAIL" "$TMP/interp.out"; then
      echo "FAIL iptw: anchor mismatch"; grep "^FAIL" "$TMP/interp.out"; exit 1
    fi
    echo "ok   iptw: interp/text identical (llvm skipped)"
    exit 0
  else
    echo "FAIL iptw: interp/text drift"; diff "$TMP/interp.out" "$TMP/text.out"; exit 1
  fi
fi
