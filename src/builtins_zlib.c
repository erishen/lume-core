/* Native zlib builtins for Lume (2026-12-05).
 *
 * inflate_raw(s)      raw DEFLATE 流(zip 局部/中央目录 entry 的原样字节,
 *                     无 zlib/gzip 容器头)→ 解压结果。xlsx/zip 解包的核心。
 * inflate(s)         标准 zlib 流(2 字节头 + DEFLATE + adler32)。
 * inflate_gzip(s)    gzip 流(1f8b 魔数 + 可选名字段 + CRC32)。
 * deflate_raw(s,[lv])→ raw DEFLATE(无头)。⚠️ 只出压缩字节: zip 的 entry 还要
 *                     CRC-32(本树没有 crc32 内建)加 central directory, 所以
 *                     「反向打 zip」这句在补上 crc32 之前不成立。读 zip 不受影响。
 * deflate_gzip(s,[lv])→ gzip 容器。
 *
 * 限制(都有测试或文档记着, 别当 bug 报):
 *   - 解压输出有上限: 默认 64 MiB, 环境变量 LUME_ZLIB_MAX=<bytes> 可调, 超限
 *     报错且不返回半截结果(只闸 inflate —— deflate 侧输出受输入长度约束, 没有
 *     放大空间)。理由与取值见下面 zlib_max_out 的注释。
 *   - gzip 多成员(concatenated)流只解第一段, 后面的静默忽略。
 *   - raw DEFLATE 本身没有校验和: 坏字节只要仍是合法流就会静默出坏数据, 完整性
 *     得由调用方(或 zip 的 CRC)负责。
 *   - 解释器专属: 两个原生后端都不认这五个名字(--compile-text 报 call to
 *     unknown function), 与 spawn / http_stream_* / sse_* 同一口径。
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

/* 输出上限 —— 只闸 inflate。解压放大是这组内建唯一的攻击面: 几十字节的输入
 * 就能要求数 GB 输出(实测 64KB raw 流解出 64MB, 放大 ~1000x)。deflate 侧输出
 * 受输入长度约束(最坏 stored block 约 input+5), 没有放大, 所以不闸它。
 * 口径对齐本仓既有闸门: read_file 16 MiB 硬拒(builtins_fs.c:300)、http body
 * 1 MiB 上限且「超了报错不截断」(builtins_http.c:82)。默认 64 MiB 是让大 xlsx
 * 的单个 entry 还过得去; 应用侧用 LUME_ZLIB_MAX=<bytes> 抬高或压低(调用方管不
 * 了环境变量, 只有进程属主管得到 —— 这正是我们要的性质)。 */
#define ZLIB_MAX_OUT_DEFAULT ((size_t)64 << 20)

static size_t zlib_max_out(void) {
    const char *e = getenv("LUME_ZLIB_MAX");
    if (e && *e) {
        char *end = NULL;
        unsigned long long v = strtoull(e, &end, 10);
        if (end != e && *end == '\0' && v > 0) return (size_t)v;
    }
    return ZLIB_MAX_OUT_DEFAULT;
}

/* one_shot 的出口码。把 OOM 说成「流坏了」会把排查者带到完全相反的方向, 所以
 * 三种失败各有各的文本。 */
#define ZS_OK    0
#define ZS_BAD   1   /* 坏流 / 截断 / init 失败 / 输入超出单次可处理长度 */
#define ZS_LIMIT 2   /* 解压输出撞到 zlib_max_out() */
#define ZS_NOMEM 3   /* malloc/realloc 要不到内存 */

/* 一次性 inflate/deflate 共用: 输出缓冲随 total_out 翻倍扩容(inflate 侧受
 * zlib_max_out 约束)。wbits 语义(zlib 约定):
 *   raw   -15      裸 DEFLATE,无容器头
 *   zlib  +15      标准 zlib 流
 *   gzip  +31      gzip 容器(1f8b)
 * is_inflate=1 走 inflate,=0 走 deflate。返回 ZS_*; 成功时 *out / *outlen 是
 * 堆上结果, 由调用方 free。 */
static int one_shot(const unsigned char *in, size_t inlen, int wbits, int level,
                    int is_inflate, unsigned char **out, size_t *outlen) {
    /* zlib 的 avail_in/avail_out 是 32 位 uInt: 超过 4 GiB 的输入会被静默截断,
     * 那比报错危险得多, 所以直接拒。 */
    if (inlen > (size_t)0xFFFFFFFFu) return ZS_BAD;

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
    if (init_rc == Z_MEM_ERROR) return ZS_NOMEM;
    if (init_rc != Z_OK) return ZS_BAD;

    size_t maxout = is_inflate ? zlib_max_out() : (size_t)-1;
    size_t cap = inlen < 65536 ? 65536 : inlen * 2;
    if (cap > maxout) cap = maxout;
    unsigned char *buf = malloc(cap);
    if (!buf) {
        if (is_inflate) inflateEnd(&zs); else deflateEnd(&zs);
        return ZS_NOMEM;
    }
    int ret = Z_OK;
    int failed = 0;
    while (1) {
        zs.next_out = buf + zs.total_out;
        zs.avail_out = (uInt)(cap - zs.total_out);
        ret = is_inflate ? inflate(&zs, Z_NO_FLUSH) : deflate(&zs, Z_FINISH);
        if (ret == Z_STREAM_END) break;
        if (ret == Z_MEM_ERROR) { failed = ZS_NOMEM; break; }
        /* Z_DATA_ERROR / Z_BUF_ERROR / Z_STREAM_ERROR: 坏流或截断。 */
        if (ret != Z_OK) { failed = ZS_BAD; break; }
        if (zs.avail_out != 0) {
            /* 输出还有空间却只拿到 Z_OK。截断输入的实测(截掉一个 71B raw 流的
             * 末字节)是下一轮拿到 Z_BUF_ERROR, 由上面那行收尾, 所以再转一圈是
             * 安全的;「截断必须报错、不得静默出半截结果」由 tests/test-zlib.lume
             * 钉住。deflate 侧 Z_OK + 有余量是还没走到 FINISH 的正常状态。 */
            continue;
        }
        /* 输出缓冲满: 必须扩容, 否则 Z_OK 原样重入 → 死循环。 */
        if (cap >= maxout) { failed = is_inflate ? ZS_LIMIT : ZS_NOMEM; break; }
        size_t ncap = cap * 2;
        if (ncap > maxout) ncap = maxout;
        unsigned char *nb = realloc(buf, ncap);
        if (!nb) { failed = ZS_NOMEM; break; }
        buf = nb; cap = ncap;
    }
    if (is_inflate) inflateEnd(&zs); else deflateEnd(&zs);
    if (failed) {
        free(buf);
        return failed;
    }
    *out = buf;
    *outlen = zs.total_out;
    return ZS_OK;
}

/* 五个入口共用的失败出口。ZS_BAD 的文本由调用方给(压缩侧和解压侧的「失败」根本
 * 不是一回事, 不该共用一句话), 另外两种是这组内建共有的新失败模式。 */
static void one_shot_fail(VM *vm, const char *fname, const char *bad_msg, int rc) {
    if (rc == ZS_LIMIT) {
        vm_set_error(vm, "%s(): decompressed output exceeds LUME_ZLIB_MAX (%zu bytes)",
                     fname, zlib_max_out());
    } else if (rc == ZS_NOMEM) {
        vm_set_error(vm, "%s(): out of memory growing the output buffer", fname);
    } else {
        vm_set_error(vm, "%s", bad_msg);
    }
}

/* ---- inflate_raw(s) ---- */
static void native_inflate_raw(VM *vm, int argc, Value *args, Value *out) {
    if (argc != 1) { vm_set_error(vm, "inflate_raw(): expects 1 argument (raw DEFLATE bytes)"); return; }
    const char *s;
    if (!arg_string(vm, args[0], &s)) return;
    size_t n = obj_string_len(AS_OBJ(args[0]));
    unsigned char *buf = NULL;
    size_t outlen = 0;
    int rc = one_shot((const unsigned char *)s, n, -15, 0, 1, &buf, &outlen);
    if (rc != ZS_OK) {
        one_shot_fail(vm, "inflate_raw",
                      "inflate_raw(): bad or truncated DEFLATE stream", rc);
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
    int rc = one_shot((const unsigned char *)s, n, 15, 0, 1, &buf, &outlen);
    if (rc != ZS_OK) {
        one_shot_fail(vm, "inflate",
                      "inflate(): bad or truncated zlib stream", rc);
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
    int rc = one_shot((const unsigned char *)s, n, 31, 0, 1, &buf, &outlen);
    if (rc != ZS_OK) {
        one_shot_fail(vm, "inflate_gzip",
                      "inflate_gzip(): bad or truncated gzip stream", rc);
        *out = val_null();
        return;
    }
    *out = make_string(vm, (const char *)buf, outlen);
    free(buf);
}

/* 可选压缩级别第 2 参: 0-9 原样交给 zlib(0 = Z_NO_COMPRESSION, 出 stored block,
 * zip 里 stored entry 就是这一路), 缺省 / 非整数 / 越界回落
 * Z_DEFAULT_COMPRESSION(=6)。范围必须按 64 位判: 先前 `(int)AS_INT(v)` 再判,
 * 于是 4294967296 截成 0 被当成 store(实测 64B, 与默认 35B 不同)。 */
static int opt_level(VM *vm, int argc, Value *args) {
    (void)vm;
    if (argc < 2 || !IS_INT(args[1])) return Z_DEFAULT_COMPRESSION;
    long long lv = AS_INT(args[1]);
    if (lv < 0 || lv > 9) return Z_DEFAULT_COMPRESSION;
    return (int)lv;
}

/* ---- deflate_raw(s, [level]) ---- */
static void native_deflate_raw(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1 || argc > 2) { vm_set_error(vm, "deflate_raw(): expects 1-2 arguments"); return; }
    const char *s;
    if (!arg_string(vm, args[0], &s)) return;
    size_t n = obj_string_len(AS_OBJ(args[0]));
    unsigned char *buf = NULL;
    size_t outlen = 0;
    int rc = one_shot((const unsigned char *)s, n, -15, opt_level(vm, argc, args), 0, &buf, &outlen);
    if (rc != ZS_OK) {
        one_shot_fail(vm, "deflate_raw", "deflate_raw(): compression failed", rc);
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
    int rc = one_shot((const unsigned char *)s, n, 31, opt_level(vm, argc, args), 0, &buf, &outlen);
    if (rc != ZS_OK) {
        one_shot_fail(vm, "deflate_gzip", "deflate_gzip(): compression failed", rc);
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
