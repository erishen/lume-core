#!/bin/bash
# files_backends.sh — files() 在三后端(解释器 / 文本 IR / libLLVM)的等价门禁。
#
# files() 一直只有解释器有, 两个原生后端报 "call to unknown function 'files'",
# 于是编译出来的目录遍历(kit/catalog 那类)完全跑不了。这条门禁把它的契约钉住:
# 单层列名排序、目录带尾 "/"、递归给相对路径、缺目录给空表、第二参数按解释器
# truthiness 判(空串为假 / 非零数为真)。
#
# 夹具用固定相对路径 out/files-tmp(与 fs_fileops_backends.sh 同理), 所以每一腿
# 之前都从仓库根重建它 —— 三腿必须从同一个初始状态出发。
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${LUME_BIN:-$ROOT/bin/lume-core}"
SRC="$ROOT/tests/files.lume"
WORK="$ROOT/out/files-tmp"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP" "$WORK" 2>/dev/null || true' EXIT

cd "$ROOT"

seed() {
  rm -rf "$WORK"
  mkdir -p "$WORK/sub/deep"
  : > "$WORK/a.txt"
  : > "$WORK/b.txt"
  : > "$WORK/sub/x.txt"
  : > "$WORK/sub/deep/y.txt"
}

echo "files: interpreter"
seed
"$BIN" "$SRC" 2>/dev/null | tr -d '\r' > "$TMP/interp.out"

echo "files: text backend"
seed
"$BIN" --compile-text -o "$TMP/files.t.exe" "$SRC" 2>/dev/null
seed
"$TMP/files.t.exe" 2>/dev/null | tr -d '\r' > "$TMP/text.out"

compare() {
  if diff -q "$TMP/interp.out" "$2" >/dev/null; then
    echo "ok   files: interpreter and $1 agree"
    return 0
  fi
  echo "FAIL files: drift between interpreter and $1"
  diff -u "$TMP/interp.out" "$2" || true
  return 1
}

# 解释器这一腿自己也必须真的列出东西: 空输出会让上面的 diff 变成"两边都空"
# 也能过, 于是 files() 悄悄退化成空表就没人发现了。
if ! grep -q '^top 3$' "$TMP/interp.out" || ! grep -q '^rec 6$' "$TMP/interp.out"; then
  echo "FAIL files: the interpreter leg did not list the seed tree"
  sed -n '1,20p' "$TMP/interp.out" || true
  exit 1
fi

compare "text backend" "$TMP/text.out" || exit 1

if "$BIN" --compile-llvm -o "$TMP/files.l.exe" "$SRC" 2>/dev/null; then
  echo "files: llvm backend"
  seed
  "$TMP/files.l.exe" 2>/dev/null | tr -d '\r' > "$TMP/llvm.out"
  compare "llvm backend" "$TMP/llvm.out" || exit 1
  echo "ok   files: three-backend outputs identical"
else
  # 没有 libLLVM 的机器上降到两腿(与 bitops_backends.sh 同一降级口径)
  echo "files: llvm backend unavailable, compared interp/text only"
fi
exit 0