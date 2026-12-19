/* rt_parts.h — rt.c 的正文片段清单（顺序即 rt.c 里的 #include 顺序）。
 *
 * 为什么需要这份清单: rt.c 的正文搬进了 src/rt_*.inc，而 backend.c 在
 * --compile 时才用裸 `cc -O2 -c` 编 build/rt.o，它的陈旧判定原本只看
 * rt.c 自己的 mtime。正文搬走以后，"改了片段、没碰 rt.c"就会留下旧对象，
 * 现象是测试静默跑上一版运行时 —— 也就是 Makefile 里 LLVM_INCS 那段注释
 * 记过的同一个坑。backend_build_rt() 用下面的 X() 列表逐个 stat 片段，
 * 任一片段比 rt.o 新就重编。
 *
 * 两处清单必须一致: rt.c 的 #include 列表与这里的 X() 列表，由
 * tests/check-rt-parts.sh 守着（它挂在 make check 上）。
 */
#ifndef LUME_RT_PARTS_H
#define LUME_RT_PARTS_H

#define RT_PART_LIST(X)                   \
    X("rt_01_print_str_math.inc")         \
    X("rt_02_values_render.inc")          \
    X("rt_03_map_eq_json.inc")            \
    X("rt_04_builtins.inc")               \
    X("rt_04b_strftime.inc")              \
    X("rt_05_stats_tests.inc")            \
    X("rt_06_risk_metrics.inc")           \
    X("rt_07_perf_ratios.inc")            \
    X("rt_08_crypt.inc")                  \
    X("rt_09_sys.inc")

#endif /* LUME_RT_PARTS_H */