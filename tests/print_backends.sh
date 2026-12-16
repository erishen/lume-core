#!/bin/bash
# print_backends.sh — print() 变参在三后端（解释器 / 文本 IR / LLVM）输出逐字节一致。
#
# 解释器的 print() 接受任意个实参（空格分隔、行尾一个换行），两个原生后端曾经
# 要求"恰好一个实参"。改造后助手里不再带换行，分隔符与结尾换行由发射端给出，
# 于是单参输出也必须与历史完全一致 —— 这个脚本就是那条纪律的门禁。
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${LUME_BIN:-$ROOT/bin/lume-core}"
case "$BIN" in /*) ;; *) BIN="$ROOT/${BIN#./}" ;; esac
SRC="$ROOT/tests/print-consistency.lume"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP" 2>/dev/null || true' EXIT

echo "print: interpreter"
"$BIN" "$SRC" 2>/dev/null | tr -d '\r' > "$TMP/interp.out"
echo "print: text backend"
"$BIN" --compile-text -o "$TMP/print.t.exe" "$SRC" >/dev/null 2>&1
"$TMP/print.t.exe" 2>/dev/null | tr -d '\r' > "$TMP/text.out"

if "$BIN" --compile-llvm -o "$TMP/print.l.exe" "$SRC" >/dev/null 2>&1; then
  echo "print: llvm backend"
  "$TMP/print.l.exe" 2>/dev/null | tr -d '\r' > "$TMP/llvm.out"
  if diff -q "$TMP/interp.out" "$TMP/text.out" >/dev/null && \
     diff -q "$TMP/interp.out" "$TMP/llvm.out" >/dev/null; then
    echo "ok   print: three-backend outputs identical"
    exit 0
  else
    echo "FAIL print: drift between backends"
    diff "$TMP/interp.out" "$TMP/text.out" || true
    diff "$TMP/interp.out" "$TMP/llvm.out" || true
    exit 1
  fi
else
  echo "skip print: LLVM backend unavailable (built without libLLVM)"
  if diff -q "$TMP/interp.out" "$TMP/text.out" >/dev/null; then
    echo "ok   print: interp/text identical (llvm skipped)"
    exit 0
  else
    echo "FAIL print: interp/text drift"; diff "$TMP/interp.out" "$TMP/text.out"; exit 1
  fi
fi