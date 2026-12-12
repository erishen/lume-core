/* bridge_native_parts.h — bridge_native.c 的正文片段清单（顺序即 include 顺序）。
 *
 * 为什么需要这份清单: bridge_native.c 的正文搬进了 src/bridge_native_*.inc,
 * 而 --compile-text / --compile-llvm 链接的 build/bridge_native_sql.o 是
 * backend_build_native() 在编译程序时用裸 `cc -O2 -c` 现编、按 mtime 缓存的。
 * 它的陈旧判定原本只看 bridge_native.c 自己的 mtime: 正文搬走以后，"改了片段、
 * 没碰索引文件"就不重编，程序静默链上旧的服务端运行时 —— 与 rt.c 同一个坑
 * （见 src/rt_parts.h）。
 *
 * backend_build_native() 用下面的 X() 列表逐个 stat 片段，任一片段比对象新就
 * 重编；列到不存在的片段算"缺失"，同样保守重编。
 *
 * 两处清单必须一致: bridge_native.c 的 #include 列表与这里的 X() 列表，由
 * tests/check-rt-parts.sh 守着（它挂在 make check 上）。
 */
#ifndef LUME_BRIDGE_NATIVE_PARTS_H
#define LUME_BRIDGE_NATIVE_PARTS_H

#define BNATIVE_PART_LIST(X)                        \
    X("bridge_native_a_lock.inc")                   \
    X("bridge_native_b_sock.inc")                   \
    X("bridge_native_c_url.inc")                    \
    X("bridge_native_d_file.inc")                   \
    X("bridge_native_e_json.inc")                   \
    X("bridge_native_f_http.inc")                   \
    X("bridge_native_g_sql_http.inc")

#endif /* LUME_BRIDGE_NATIVE_PARTS_H */