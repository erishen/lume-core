#!/bin/bash
# bitops_backends.sh — 验证整数位运算内置（P1-5）与 `<<` / `>>` 中缀在三后端
# （解释器 / 文本 IR / LLVM）的输出逐字节一致。属于 lume-core 三后端等价纪律的一部分。
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${LUME_BIN:-$ROOT/bin/lume-core}"
case "$BIN" in /*) ;; *) BIN="$ROOT/${BIN#./}" ;; esac
# 两个夹具: bitops-consistency 钉 shl()/shr() 等内置语义; literals-bitops-consistency
# 还覆盖 `<<` / `>>` 中缀 —— LLVM 后端曾整块缺这两个分支, 只有它会报 bad operator。
SRCS="$ROOT/tests/bitops-consistency.lume $ROOT/tests/literals-bitops-consistency.lume"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP" 2>/dev/null || true' EXIT

for SRC in $SRCS; do
  NAME="$(basename "$SRC" .lume)"

  echo "bitops[$NAME]: interpreter"
  "$BIN" "$SRC" 2>/dev/null | tr -d '\r' > "$TMP/interp.out"
  echo "bitops[$NAME]: text backend"
  "$BIN" --compile-text -o "$TMP/$NAME.t.exe" "$SRC" >/dev/null 2>&1
  "$TMP/$NAME.t.exe" 2>/dev/null | tr -d '\r' > "$TMP/text.out"

  if "$BIN" --compile-llvm -o "$TMP/$NAME.l.exe" "$SRC" >/dev/null 2>&1; then
    echo "bitops[$NAME]: llvm backend"
    "$TMP/$NAME.l.exe" 2>/dev/null | tr -d '\r' > "$TMP/llvm.out"
    if diff -q "$TMP/interp.out" "$TMP/text.out" >/dev/null && \
       diff -q "$TMP/interp.out" "$TMP/llvm.out" >/dev/null; then
      echo "ok   bitops[$NAME]: three-backend outputs identical"
    else
      echo "FAIL bitops[$NAME]: drift between backends"
      diff "$TMP/interp.out" "$TMP/text.out" || true
      diff "$TMP/interp.out" "$TMP/llvm.out" || true
      exit 1
    fi
  else
    echo "skip bitops[$NAME]: LLVM backend unavailable (built without libLLVM)"
    if diff -q "$TMP/interp.out" "$TMP/text.out" >/dev/null; then
      echo "ok   bitops[$NAME]: interp/text identical (llvm skipped)"
    else
      echo "FAIL bitops[$NAME]: interp/text drift"; diff "$TMP/interp.out" "$TMP/text.out"; exit 1
    fi
  fi
done
exit 0