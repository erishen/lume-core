#!/bin/sh
# vm_stats() 发射器回归 —— 三条腿都得编译、都得读出字段。
#
# 这个内置的两种失败都真实发生过：
#   1. 只注册在解释器里：--compile-text / --compile-llvm 报
#      "call to unknown function"，下游（cicdkit-lume 的 metrics.lume）
#      因此连 gate 都过不去；
#   2. 接上发射器但检查器不知道返回形状：m.pid 落到不透明的 map 读法，
#      拿回的 i8* 一比较就是 icmp ptr vs i64，clang/LLVM 直接拒绝。
# 所以这里不看静态文本，而是真的把夹具编译出来跑一遍，和解释器的输出比。
#
# 缺工具链的腿跳过而不是失败（和 tests/native_backends.sh 同一口径）：
# 没 clang 就没有文本后端，没编进 libLLVM 就没有 LLVM 后端。解释器那条腿
# 永远跑 —— 它是另外两条腿的参照，缺了就成了自己跟自己比。
#
# 挂进 `make check`（Linux / macOS / Windows-mingw 三条 lane）。

set -eu
cd "$(dirname "$0")/.."

# 二进制按套件惯例从 LUME_BIN 取（make asan 用它指到消毒版），默认是普通构建。
BIN=${LUME_BIN:-./bin/lume-core}
[ -x "$BIN" ] || BIN=./bin/lume-core.exe
if [ ! -x "$BIN" ]; then
    echo "FAIL vm-stats-native-gate: build the binary first (make all)"
    exit 1
fi

SCRIPT=tests/vm-stats.lume
EXPECTED=tests/vm-stats.expected
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0

fail() { echo "FAIL vm-stats-native-gate: $*" >&2; exit 1; }
pass() { echo "ok   vm-stats-native-gate: $*"; }

# $1 = 编译开关（空 = 解释器），$2 = 腿名
run_leg() {
    flag=$1
    label=$2
    if [ -z "$flag" ]; then
        "$BIN" "$SCRIPT" > "$tmp/$label.out" 2> "$tmp/$label.err" \
            || { cat "$tmp/$label.err"; fail "$label: interpreter run failed"; }
    else
        "$BIN" "$flag" "$SCRIPT" -o "$tmp/$label.bin" > "$tmp/$label.cout" 2>&1 \
            || { cat "$tmp/$label.cout"; fail "$label: compile failed"; }
        [ -x "$tmp/$label.bin" ] || fail "$label: compiler produced no binary"
        "$tmp/$label.bin" > "$tmp/$label.out" 2> "$tmp/$label.err" \
            || { cat "$tmp/$label.err"; fail "$label: compiled binary failed"; }
    fi
    # Windows 的 lane 走 mingw，行尾是 CRLF；期望文件是 LF。
    tr -d '\r' < "$tmp/$label.out" > "$tmp/$label.norm"
    if ! diff -u "$EXPECTED" "$tmp/$label.norm" > "$tmp/$label.diff"; then
        head -20 "$tmp/$label.diff"
        fail "$label: output differs from $EXPECTED"
    fi
    pass "$label matches $EXPECTED"
}

run_leg "" interp

if command -v clang >/dev/null 2>&1; then
    run_leg --compile-text text
else
    echo "ok   vm-stats-native-gate: text backend skipped (clang not on PATH)"
fi

# 有没有 libLLVM 要问二进制本身：没编进去时它必须明确拒绝 --compile-llvm，
# 那句拒绝就是跳过信号。拒绝文本里的 libLLVM 也会出现在 sanitizer 的报告里，
# 所以先把报告行剥掉，否则 `make asan` 下这条腿会被误判成跳过。
llvm_probe=$("$BIN" --compile-llvm "$SCRIPT" -o "$tmp/probe" 2>&1 >/dev/null) || true
llvm_probe=$(printf '%s\n' "$llvm_probe" | grep -v '^==[0-9]*==' || true)
case "$llvm_probe" in
    *"needs a build with libLLVM"*)
        echo "ok   vm-stats-native-gate: libLLVM backend skipped (built without libLLVM)" ;;
    *libLLVM*)
        echo "note vm-stats-native-gate: libLLVM refusal wording changed, skipping the libLLVM leg" ;;
    *)
        run_leg --compile-llvm llvm ;;
esac
