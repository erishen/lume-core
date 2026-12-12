#!/bin/sh
# rt.c / bridge_native.c 片段清单一致性门禁。
#
# 这两个文件的正文都拆进了 src/*.inc（单 TU，include 顺序即原文件顺序），而
# 每处清单都要同时更新两个地方：
#
#   1. 索引文件的 #include "*.inc" 列表 —— 决定编进 TU 的内容
#   2. 对应的 *_parts.h 里的 X() 列表 —— 决定 backend.c 用哪些 mtime 判
#      现编对象（build/rt.o、build/bridge_native_sql.o）是否陈旧
#
# 只改一处的后果不对称：改 (1) 不改 (2) 时，新片段不在陈旧判定里，改了片段
# 却不会重建对象，测试静默跑旧运行时；改 (2) 不改 (1) 时，backend.c 会去
# stat 一个不存在（或不存在内容）的片段，要么报错，要么永不重建。
#
# 这条门禁只做静态比对，不需要构建产物，所以它能在 make check 的最前面挂着。

set -eu

cd "$(dirname "$0")/.."

# check_one <索引文件> <parts.h> <include 的片段名正则> <X() 的片段名正则> <标签>
check_one() {
    idx=$1
    hdr=$2
    inc_re=$3
    x_re=$4
    label=$5

    inc_list=$(sed -n "s/^#include \"\(${inc_re}\)\"\$/\\1/p" "$idx" | sort)
    part_list=$(sed -n "s/^ *X(\"\(${x_re}\)\").*\$/\\1/p" "$hdr" | sort)

    if [ -z "${inc_list}" ]; then
        echo "FAIL check-rt-parts: ${idx} has no #include \"${inc_re}\" lines"
        exit 1
    fi
    if [ -z "${part_list}" ]; then
        echo "FAIL check-rt-parts: ${hdr} has no X(\"${x_re}\") lines"
        exit 1
    fi

    if [ "${inc_list}" != "${part_list}" ]; then
        echo "FAIL check-rt-parts: ${label} fragment lists disagree"
        a=$(mktemp)
        b=$(mktemp)
        printf '%s\n' "${inc_list}" >"$a"
        printf '%s\n' "${part_list}" >"$b"
        echo "--- only in ${idx} (#include) ---"
        comm -23 "$a" "$b"
        echo "--- only in ${hdr} (X() list) ---"
        comm -13 "$a" "$b"
        rm -f "$a" "$b"
        exit 1
    fi

    # Every fragment must exist and carry real content: an empty .inc would make
    # the split look tidy while silently dropping a whole section.
    for f in ${inc_list}; do
        if [ ! -s "src/${f}" ]; then
            echo "FAIL check-rt-parts: src/${f} is missing or empty"
            exit 1
        fi
    done

    count=$(printf '%s\n' "${inc_list}" | wc -l | tr -d ' ')
    echo "ok check-rt-parts: ${label} ${count} fragment(s), lists agree"
}

check_one src/rt.c src/rt_parts.h \
    'rt_[0-9][0-9]_[a-z_]*\.inc' 'rt_[0-9][0-9]_[a-z_]*\.inc' 'rt.c'

check_one src/bridge_native.c src/bridge_native_parts.h \
    'bridge_native_[a-z_]*\.inc' 'bridge_native_[a-z_]*\.inc' 'bridge_native.c'