#!/bin/bash
# fs_fileops_backends.sh — 文件操作家族(mkdir/write_file/unlink/rename/
# lock_file/unlock_file)在三后端(解释器 / 文本 IR / libLLVM)的返回值与副作用
# 都要逐字节一致。属于 lume-core 三后端等价纪律的一部分。
#
# 夹具用相对路径 out/fs-fileops-tmp, 所以每一腿之前都 cd 到仓库根并清掉它 —— 三
# 腿必须从同一个初始状态出发, 否则 unlink/rename 的 false 分支跑不到。
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${LUME_BIN:-$ROOT/bin/lume-core}"
SRC="$ROOT/tests/fs-fileops.lume"
WORK="$ROOT/out/fs-fileops-tmp"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP" "$WORK" 2>/dev/null || true' EXIT

cd "$ROOT"

echo "fs-fileops: interpreter"
rm -rf "$WORK"
"$BIN" "$SRC" 2>/dev/null | tr -d '\r' > "$TMP/interp.out"

echo "fs-fileops: text backend"
rm -rf "$WORK"
"$BIN" --compile-text -o "$TMP/fs.t.exe" "$SRC" 2>/dev/null
rm -rf "$WORK"
"$TMP/fs.t.exe" 2>/dev/null | tr -d '\r' > "$TMP/text.out"

if "$BIN" --compile-llvm -o "$TMP/fs.l.exe" "$SRC" 2>/dev/null; then
  echo "fs-fileops: llvm backend"
  rm -rf "$WORK"
  "$TMP/fs.l.exe" 2>/dev/null | tr -d '\r' > "$TMP/llvm.out"
  if diff -q "$TMP/interp.out" "$TMP/text.out" >/dev/null && \
     diff -q "$TMP/interp.out" "$TMP/llvm.out" >/dev/null; then
    echo "ok   fs-fileops: three-backend outputs identical"
    exit 0
  else
    echo "FAIL fs-fileops: drift between backends"
    diff -u "$TMP/interp.out" "$TMP/text.out" || true
    diff -u "$TMP/interp.out" "$TMP/llvm.out" || true
    exit 1
  fi
else
  # 没有 libLLVM 的机器上降到两腿(与 bitops_backends.sh 同一降级口径)
  echo "fs-fileops: llvm backend unavailable, comparing interp/text"
  if diff -q "$TMP/interp.out" "$TMP/text.out" >/dev/null; then
    echo "ok   fs-fileops: interpreter and text backend agree"
    exit 0
  else
    echo "FAIL fs-fileops: drift between interpreter and text backend"
    diff -u "$TMP/interp.out" "$TMP/text.out" || true
    exit 1
  fi
fi