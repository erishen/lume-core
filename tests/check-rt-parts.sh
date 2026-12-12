#!/bin/sh
# rt.c 片段清单一致性门禁。
#
# rt.c 的正文拆在 src/rt_*.inc 里（单 TU，include 顺序即原文件顺序）。两处
# 清单必须同时更新：
#
#   1. src/rt.c          的 #include "rt_NN_*.inc" 列表 —— 决定编进 TU 的内容
#   2. src/rt_parts.h    的 RT_PART_LIST(X) —— 决定 backend.c 用哪些 mtime 判
#                        build/rt.o 是否陈旧
#
# 只改一处的后果不对称：改 (1) 不改 (2) 时，新片段不在陈旧判定里，改了片段
# 却不会重建 rt.o，测试静默跑旧运行时；改 (2) 不改 (1) 时，backend.c 会去
# stat 一个不存在（或不存在内容）的片段，要么报错，要么永不重建。
#
# 这条门禁只做静态比对，不需要构建产物，所以它能在 make check 的最前面挂着。

set -eu

cd "$(dirname "$0")/.."

inc_list=$(sed -n 's/^#include "\(rt_[0-9][0-9]_[a-z_]*\.inc\)"$/\1/p' src/rt.c | sort)
part_list=$(sed -n 's/^ *X("\(rt_[0-9][0-9]_[a-z_]*\.inc\)").*$/\1/p' src/rt_parts.h | sort)

if [ -z "${inc_list}" ]; then
    echo "FAIL check-rt-parts: src/rt.c has no #include \"rt_NN_*.inc\" lines"
    exit 1
fi
if [ -z "${part_list}" ]; then
    echo "FAIL check-rt-parts: src/rt_parts.h has no X(\"rt_NN_*.inc\") lines"
    exit 1
fi

if [ "${inc_list}" != "${part_list}" ]; then
    echo "FAIL check-rt-parts: the fragment lists disagree"
    a=$(mktemp); b=$(mktemp)
    printf '%s\n' "${inc_list}" > "$a"
    printf '%s\n' "${part_list}" > "$b"
    echo "--- only in src/rt.c (#include) ---"
    comm -23 "$a" "$b"
    echo "--- only in src/rt_parts.h (RT_PART_LIST) ---"
    comm -13 "$a" "$b"
    rm -f "$a" "$b"
    exit 1
fi

# Every fragment must exist and carry real content: an empty .inc would make
# the split look tidy while silently dropping a whole section of the runtime.
for f in ${inc_list}; do
    if [ ! -s "src/${f}" ]; then
        echo "FAIL check-rt-parts: src/${f} is missing or empty"
        exit 1
    fi
done

count=$(printf '%s\n' "${inc_list}" | wc -l | tr -d ' ')
echo "ok check-rt-parts: ${count} fragment(s), lists agree"