#!/bin/sh
# 请求边界回收门禁（LUME_GC_REQUEST_BYTES）
#
# 宿主的 lang/bridge.c 早就有这条：请求结束时，如果这次攒下的堆超过
# LUME_GC_REQUEST_BYTES（默认 2MB，0 = 关）就立刻回收一次，把峰值压在
# 「一个请求的开销」而不是「积到 gc_threshold 的开销」。core 之前只把
# vm_stats().gc_request_bytes 报成 0，机制并不存在 —— issue #4 里单独列出的那一项。
#
# 这是一对正负对照，缺一不可：
#   阈值 = 1 字节 → 每个请求边界都收一次，计数必须涨；
#   阈值 = 0     → 两个小请求到不了 gc_threshold（2MB），计数必须还是 0。
# 只测「涨」的话，gc_threshold 顺手收一次也能让它绿；只测「0」的话，
# 什么都没接上也绿。
#
# 客户端用 lume 自己（http_get），不依赖 curl：这条门禁在 Linux / macOS /
# Windows-mingw 三条 lane 上都要跑，多一个外部命令就多一处环境假设。
#
# 挂进 `make check`。

set -eu
cd "$(dirname "$0")/.."

BIN=${LUME_BIN:-./bin/lume-core}
[ -x "$BIN" ] || BIN=./bin/lume-core.exe
if [ ! -x "$BIN" ]; then
    echo "FAIL gc-request-boundary-gate: build the binary first (make all)"
    exit 1
fi

tmp=$(mktemp -d)
# shellcheck disable=SC2046
trap 'kill $(cat "$tmp"/*.pid 2>/dev/null) 2>/dev/null || true; rm -rf "$tmp"' 0

fail() { echo "FAIL gc-request-boundary-gate: $*" >&2; exit 1; }
pass() { echo "ok   gc-request-boundary-gate: $*"; }

# 客户端用 lume 自己的 http_get，所以这条门禁要求构建里有 HTTP 客户端。
# Windows/mingw 的构建没开 LUME_HAS_HTTP（那边 serve 走另一套），http_* 直接
# 报 "unavailable" —— 跳过而不是失败，和缺 clang / 缺 libLLVM 同一口径。
# 探针打一个必然没人监听的端口：有 HTTP 时是连接被拒（快），没有时是能力报错。
probe=$("$BIN" tests/gc-request-boundary-client.lume 1 2>&1 || true)
case "$probe" in
    *"without LUME_HAS_HTTP"*)
        echo "ok   gc-request-boundary-gate: skipped (this build has no HTTP client)"
        exit 0 ;;
esac

# $1 = 端口, $2 = 阈值, $3 = 标签。就绪 = 服务端打出 listening 那行（它先 bind 再打印）。
start_server() {
    LUME_GC_REQUEST_BYTES=$2 "$BIN" tests/gc-request-boundary.lume "$1" \
        > "$tmp/$3.log" 2>&1 &
    echo $! > "$tmp/$3.pid"
    i=0
    while [ $i -lt 20 ]; do
        if grep -q "serving http://127.0.0.1:$1" "$tmp/$3.log" 2>/dev/null; then
            return 0
        fi
        if ! kill -0 "$(cat "$tmp/$3.pid")" 2>/dev/null; then
            # 端口被占是常态（CI 上别的 lane），交给调用方换一个再试。
            return 1
        fi
        i=$((i + 1))
        sleep 1
    done
    cat "$tmp/$3.log" >&2
    return 1
}

# 端口从高位往上一段里挑：CI 上可能有别的 lane 占着固定端口。
pick_and_start() {  # $1 = 阈值, $2 = 标签 -> 打印端口
    for p in 18961 18962 18963 18964 18971 18972 18973 18974; do
        if start_server "$p" "$1" "$2"; then
            echo "$p"
            return 0
        fi
    done
    cat "$tmp/$2.log" >&2
    fail "$2: no free port in 18961-18974 (last error above)"
}

check_numeric() {  # $1 = 值, $2 = 标签
    case "$1" in
        '' | *[!0-9]*) fail "$2: expected a counter, got '$1'" ;;
    esac
}

# ---- 正对照：阈值 1 字节，每个请求边界都收 ----
port=$(pick_and_start 1 on)
two=$("$BIN" tests/gc-request-boundary-client.lume "$port" 2>"$tmp/on.client.err") || {
    cat "$tmp/on.client.err" >&2
    fail "on: client failed"
}
first=$(printf '%s\n' "$two" | sed -n 1p)
second=$(printf '%s\n' "$two" | sed -n 2p)
check_numeric "$first" on
check_numeric "$second" on
[ "$first" -ge 1 ] ||
    fail "on: the first request should already have collected at the boundary (got $first)"
[ "$second" -gt "$first" ] ||
    fail "on: the counter did not grow across requests ($first -> $second)"
pass "LUME_GC_REQUEST_BYTES=1: collections $first -> $second across two requests"

# ---- 负对照：阈值 0 = 关，同一个服务不该因为请求而回收 ----
port2=$(pick_and_start 0 off)
two2=$("$BIN" tests/gc-request-boundary-client.lume "$port2" 2>"$tmp/off.client.err") || {
    cat "$tmp/off.client.err" >&2
    fail "off: client failed"
}
first2=$(printf '%s\n' "$two2" | sed -n 1p)
second2=$(printf '%s\n' "$two2" | sed -n 2p)
check_numeric "$first2" off
check_numeric "$second2" off
[ "$first2" -eq 0 ] && [ "$second2" -eq 0 ] ||
    fail "off: collections should stay 0 with the knob off ($first2 -> $second2)"
pass "LUME_GC_REQUEST_BYTES=0: collections stay 0 across two requests"
