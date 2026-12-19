#!/bin/sh
# 量化内置的 interp ↔ rt 成对门禁。
#
# 同一个指标有三份实现：
#   1. src/builtins_math_quant*.inc  解释器 native_*
#   2. src/rt_*.inc                  编译后端 lume_bi_*
#   3. tests/quant-fuzz.py           独立 Python 参考
#
# 三份都要对，而改一份时另两份不会报错 —— 只能等 make native-consistency
# 才暴露（见 issue #3：ATR / skew / kurtosis / annualized_return 四起漂移）。
#
# 本门禁只抓最容易漏、且能静态判定的那一类：新增或改名了 native_*，却没在
# rt 侧加对应的 lume_bi_*。公式漂移由 quant-consistency / quant-fuzz 负责，
# 静态检查看不出来。
#
# 内部辅助函数（不是公开内置，两边各有一套私有实现）放进 INTERNAL 名单。

set -eu

cd "$(dirname "$0")/.."

# 内部辅助：native_bootstrap_ci ↔ rt_06 的 bi_bootstrap_ci（没有 lume_bi_ 前缀）
INTERNAL="bootstrap_ci"

native_list=$(grep -rhoE 'static void native_[a-z0-9_]+' src/builtins_math_quant*.inc \
    | sed 's/static void native_//' | sort -u)

missing=""
checked=0
for fn in $native_list; do
    case " $INTERNAL " in
        *" $fn "*) continue ;;
    esac
    checked=$((checked + 1))
    if ! grep -rqE "lume_bi_${fn}\(" src/rt_*.inc; then
        missing="$missing $fn"
    fi
done

if [ -n "$missing" ]; then
    echo "FAIL 这些量化内置只有解释器实现，rt 侧缺对应的 lume_bi_*："
    for fn in $missing; do echo "  native_$fn -> 缺 lume_bi_$fn"; done
    echo "  若它是内部辅助函数，把名字加进本脚本的 INTERNAL 名单。"
    exit 1
fi

echo "ok   quant pairs: $checked 个 native_* 均有对应的 lume_bi_*"
