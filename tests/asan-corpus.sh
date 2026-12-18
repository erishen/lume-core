#!/bin/bash
# asan-corpus.sh — 把整个夹具语料在 ASan/LSan 下过一遍 --compile-text。
#
# 为什么需要它：`asan-compile` 只挑四个文件（native-fact / letexpr-top-capacity
# / letexpr-top-sparse），而 2026-12 的两处真泄漏都落在这四个之外——
#   - codegen_emit_ir() 的拒绝路径（16 KB 模块缓冲，fuzzer 从 tests/files.lume
#     的变异体撞到）；
#   - main.c 的签名推断失败路径（compile_mods 的 8+8+4 字节，ns-chain-b /
#     ns-lib / trailing-closure 三个夹具各报一次）。
# 两处都不改变退出码：进程"成功失败"了，泄漏只出现在 sanitizer 的 stderr 里，
# 所以判据不是 rc，而是 stderr 里有没有 sanitizer 的报错行。
#
# 与 fuzz 门禁（make fuzz-ci-text phase 1）的分工：那条腿走 fuzz 驱动
# （fuzz_target.c），永远不经过 main.c，所以 CLI 自己的收尾只有这里能覆盖。
#
# 只跑 --compile-text：它是唯一一条不依赖外部工具链的发射路径（--compile-llvm
# 需要 libLLVM，--compile 需要 clang 出可执行文件，两者在 CI 的 asan 腿里不一定有）。
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${LUME_ASAN_BIN:-$ROOT/bin/lume-core-asan}"

if [ ! -x "$BIN" ]; then
    echo "SKIP asan-corpus: $BIN not built (make asan builds it)"
    exit 0
fi

cd "$ROOT" || exit 1

# Linux 的 ASan 自带 LeakSanitizer；macOS（Apple clang）没有，硬开只会打印
# "detect_leaks is not supported on this platform"，反而把判据污染成每例失败。
SAN_OPTS="${ASAN_OPTIONS:-}"
if [ -z "$SAN_OPTS" ] && [ "$(uname -s)" = "Linux" ]; then
    SAN_OPTS="detect_leaks=1"
fi

files=$(find tests examples -name '*.lume' | sort)
[ -n "$files" ] || { echo "FAIL asan-corpus: no .lume fixtures found"; exit 1; }

bad=0
count=0
for f in $files; do
    count=$((count + 1))
    if [ -n "$SAN_OPTS" ]; then
        out=$(ASAN_OPTIONS="$SAN_OPTS" "$BIN" --compile-text "$f" 2>&1)
    else
        out=$("$BIN" --compile-text "$f" 2>&1)
    fi
    # 拒绝是对的（负例夹具本来就该被拒），泄漏不是。
    if printf '%s' "$out" | grep -qE 'AddressSanitizer|LeakSanitizer|runtime error:'; then
        echo "FAIL asan-corpus: $f"
        printf '%s\n' "$out" | grep -E 'ERROR|SUMMARY|Direct leak|runtime error' | head -5
        bad=$((bad + 1))
    fi
done

if [ "$bad" -ne 0 ]; then
    echo "FAIL asan-corpus: $bad of $count fixtures reported a sanitizer error"
    exit 1
fi
echo "ok asan-corpus: $count fixtures, no sanitizer error on --compile-text"