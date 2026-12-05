/* Native zlib builtins for Lume (2026-12-05).
 *
 * inflate_raw(s)      raw DEFLATE 流(zip 局部/中央目录 entry 的原样字节,
 *                     无 zlib/gzip 容器头)→ 解压结果。xlsx/zip 解包的核心。
 * inflate(s)         标准 zlib 流(2 字节头 + DEFLATE + adler32)。
 * inflate_gzip(s)    gzip 流(1f8b 魔数 + 可选名字段 + CRC32)。
 * deflate_raw(s,[lv])→ raw DEFLATE(无头),供反向打 zip。
 * deflate_gzip(s,[lv])→ gzip 容器。
 *
 * 动机:此前 xlsx 导入链只能借 Node 内置 zlib(Node 恰好零依赖自带),Lume
 * 纯语言端解不动 zip。补上这组内建后,zip 容器解析(CDE/本地头)可用
 * 纯 Lume DSL 完成,数据中台类项目可不再带 Node 旁路容器。
 *
 * 平台与开关(先例:LUME_HAS_HTTP / LUME_HAS_SPAWN,见 interp.c 的同名注释):
 *   - LUME_ZLIB=1(默认, 任何非 Windows 腿): 链接 -lz, 本文件出真实现。
 *   - LUME_ZLIB=0(Windows/mingw 强制): Makefile 把本文件整片从 SRCS 里滤掉,
 *     interp.c 改为注册自带的 b_zlib_unavailable stub。名字仍然进
 *     typecheck.c 的清单, 所以 --check 照旧绿, 调用时报清楚的 unavailable
 *     而不是 `undefined variable`(2026-11-09 Windows lane 的老坑)。
 *   - 输出缓冲按需翻倍扩容;一次性(one-shot)API,不做流式回调。
 */
#include "builtins_internal.h"

#include <stdlib.h>
#include <string.h>

/* 默认开: 下游 pin 本文件而不带 Makefile 的 -DLUME_ZLIB 时, 行为与本树一致。 */
#ifndef LUME_ZLIB
#define LUME_ZLIB 1
#endif

#if LUME_ZLIB
#include <zlib.h>

#include "builtins.h"

/* 一次性 inflate/deflate 共用: 输出缓冲随 total_out 翻倍扩容。
 * wbits 语义(zlib 约定):
 *   raw   -15      裸 DEFLATE,无容器头
 *   zlib  +15      标准 zlib 流
 *   gzip  +31      gzip 容器(1f8b)
 * is_inflate=1 走 inflate,=0 走 deflate。
 * 返回 0 成功（*out 与 *outlen 指向堆上结果），-1 失败。 */
static int one_shot(const unsigned char *in, size_t inlen, int wbits, int level,
                    int is_inflate, unsigned char **out, size_t *outlen) {
    z_stream zs;
    memset(&zs, 0, sizeof zs);
    int init_rc;
    if (is_inflate) {
        zs.next_in = (Bytef *)in;
        zs.avail_in = (uInt)inlen;
        init_rc = inflateInit2(&zs, wbits);
    } else {
        zs.next_in = (Bytef *)in;
        zs.avail_in = (uInt)inlen;
        init_rc = deflateInit2(&zs, level, Z_DEFLATED, wbits, 8, Z_DEFAULT_STRATEGY);
    }
    if (init_rc != Z_OK) return -1;

    size_t cap = inlen < 65536 ? 65536 : inlen * 2;
    unsigned char *buf = malloc(cap);
    if (!buf) {
        if (is_inflate) inflateEnd(&zs); else deflateEnd(&zs);
        return -1;
    }
    int ret;
    while (1) {
        zs.next_out = buf + zs.total_out;
        zs.avail_out = (uInt)(cap - zs.total_out);
        ret = is_inflate ? inflate(&zs, Z_NO_FLUSH) : deflate(&zs, Z_FINISH);
        if (is_inflate) {
            if (ret == Z_STREAM_END) break;
            if (ret == Z_OK) {
                /* 输出缓冲满: 翻倍后继续;否则 Z_OK 会原样重入 → 死循环。 */
                if (zs.avail_out == 0) {
                    size_t ncap = cap * 2;
                    unsigned char *nb = realloc(buf, ncap);
                    if (!nb) { inflateEnd(&zs); free(buf); return -1; }
                    buf = nb; cap = ncap;
                    continue;
                }
                /* 截断输入的 Z_OK 出口: 实测(截掉一个 71B raw 流的末字节)
                 * 下一轮拿到 Z_BUF_ERROR, 由下面的 break 收尾, 不会原地打转,
                 * 所以这里不加额外早退守卫。「截断必须报错、不得静默出半截
                 * 结果」由 tests/test-zlib.lume 钉住。 */
                continue;
            }
            break; /* Z_BUF_ERROR / Z_DATA_ERROR / Z_MEM_ERROR: 输入截断或坏流 */
        } else {
            if (ret == Z_STREAM_END) break;
            if (ret == Z_OK) {
                if (zs.avail_out == 0) {
                    size_t ncap = cap * 2;
                    unsigned char *nb = realloc(buf, ncap);
                    if (!nb) { deflateEnd(&zs); free(buf); return -1; }
                    buf = nb; cap = ncap;
                    continue;
                }
                /* Z_OK 且输出有空间: 再喂一点才到 FINISH,直接 continue */
                continue;
            }
            break; /* Z_BUF_ERROR / Z_MEM_ERROR */
        }
    }
    if (is_inflate && ret != Z_STREAM_END) {
        inflateEnd(&zs);
        free(buf);
        return -1;
    }
    if (!is_inflate && ret != Z_STREAM_END) {
        deflateEnd(&zs);
        free(buf);
        return -1;
    }
    if (is_inflate) inflateEnd(&zs); else deflateEnd(&zs);
    *out = buf;
    *outlen = zs.total_out;
    return 0;
}

/* ---- inflate_raw(s) ---- */
static void native_inflate_raw(VM *vm, int argc, Value *args, Value *out) {
    if (argc != 1) { vm_set_error(vm, "inflate_raw(): expects 1 argument (raw DEFLATE bytes)"); return; }
    const char *s;
    if (!arg_string(vm, args[0], &s)) return;
    size_t n = obj_string_len(AS_OBJ(args[0]));
    unsigned char *buf = NULL;
    size_t outlen = 0;
    if (one_shot((const unsigned char *)s, n, -15, 0, 1, &buf, &outlen) != 0) {
        vm_set_error(vm, "inflate_raw(): bad or truncated DEFLATE stream");
        *out = val_null();
        return;
    }
    *out = make_string(vm, (const char *)buf, outlen);
    free(buf);
}

/* ---- inflate(s): 标准 zlib 流 ---- */
static void native_inflate(VM *vm, int argc, Value *args, Value *out) {
    if (argc != 1) { vm_set_error(vm, "inflate(): expects 1 argument (zlib stream bytes)"); return; }
    const char *s;
    if (!arg_string(vm, args[0], &s)) return;
    size_t n = obj_string_len(AS_OBJ(args[0]));
    unsigned char *buf = NULL;
    size_t outlen = 0;
    if (one_shot((const unsigned char *)s, n, 15, 0, 1, &buf, &outlen) != 0) {
        vm_set_error(vm, "inflate(): bad or truncated zlib stream");
        *out = val_null();
        return;
    }
    *out = make_string(vm, (const char *)buf, outlen);
    free(buf);
}

/* ---- inflate_gzip(s) ---- */
static void native_inflate_gzip(VM *vm, int argc, Value *args, Value *out) {
    if (argc != 1) { vm_set_error(vm, "inflate_gzip(): expects 1 argument (gzip bytes)"); return; }
    const char *s;
    if (!arg_string(vm, args[0], &s)) return;
    size_t n = obj_string_len(AS_OBJ(args[0]));
    unsigned char *buf = NULL;
    size_t outlen = 0;
    if (one_shot((const unsigned char *)s, n, 31, 0, 1, &buf, &outlen) != 0) {
        vm_set_error(vm, "inflate_gzip(): bad or truncated gzip stream");
        *out = val_null();
        return;
    }
    *out = make_string(vm, (const char *)buf, outlen);
    free(buf);
}

/* 可选压缩级别第 2 参: 0-9 原样交给 zlib(0 = Z_NO_COMPRESSION, 出 stored block,
 * zip 里 stored entry 就是这一路), 缺省 / 非整数 / 越界回落
 * Z_DEFAULT_COMPRESSION(=6)。 */
static int opt_level(VM *vm, int argc, Value *args) {
    (void)vm;
    if (argc < 2 || !IS_INT(args[1])) return Z_DEFAULT_COMPRESSION;
    int lv = (int)AS_INT(args[1]);
    if (lv < 0 || lv > 9) return Z_DEFAULT_COMPRESSION;
    return lv;
}

/* ---- deflate_raw(s, [level]) ---- */
static void native_deflate_raw(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1 || argc > 2) { vm_set_error(vm, "deflate_raw(): expects 1-2 arguments"); return; }
    const char *s;
    if (!arg_string(vm, args[0], &s)) return;
    size_t n = obj_string_len(AS_OBJ(args[0]));
    unsigned char *buf = NULL;
    size_t outlen = 0;
    if (one_shot((const unsigned char *)s, n, -15, opt_level(vm, argc, args), 0, &buf, &outlen) != 0) {
        vm_set_error(vm, "deflate_raw(): compression failed");
        *out = val_null();
        return;
    }
    *out = make_string(vm, (const char *)buf, outlen);
    free(buf);
}

/* ---- deflate_gzip(s, [level]) ---- */
static void native_deflate_gzip(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1 || argc > 2) { vm_set_error(vm, "deflate_gzip(): expects 1-2 arguments"); return; }
    const char *s;
    if (!arg_string(vm, args[0], &s)) return;
    size_t n = obj_string_len(AS_OBJ(args[0]));
    unsigned char *buf = NULL;
    size_t outlen = 0;
    if (one_shot((const unsigned char *)s, n, 31, opt_level(vm, argc, args), 0, &buf, &outlen) != 0) {
        vm_set_error(vm, "deflate_gzip(): compression failed");
        *out = val_null();
        return;
    }
    *out = make_string(vm, (const char *)buf, outlen);
    free(buf);
}

/* 公开 b_* 入口(VM 字符串对象,二进制安全)。 */
Value b_inflate_raw(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_inflate_raw); }
Value b_inflate(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_inflate); }
Value b_inflate_gzip(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_inflate_gzip); }
Value b_deflate_raw(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_deflate_raw); }
Value b_deflate_gzip(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_deflate_gzip); }
#else
/* LUME_ZLIB=0: 本树由 Makefile 把本文件整片滤掉(与 builtins_http.c /
 * builtins_spawn.c 同一手法), 五个名字由 interp.c 自带的 stub 顶上。这里只
 * 留一个声明, 保证下游把 -DLUME_ZLIB=0 和本文件一起编进来时翻译单元非空。 */
typedef struct { int lume_zlib_disabled; } LumeZlibDisabled;
#endif /* LUME_ZLIB */
