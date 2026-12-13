/* builtins_math_quant_linalg.inc — 量化内建：矩阵乘法 matmul（解释器独有的二维乘）
 *
 *  builtins_math_quant.inc 的片段, 由它按顺序 #include (单 TU: static 与
 *  注册表不变)。改这里等同于改 builtins_math_quant.inc, build/builtins_math.o
 *  要重建 —— 见 Makefile 的 MATH_INCS。
 */

/* matmul (2026-11-11, wall 3): A(m×p)·B(p×n) -> float[][]. 与 rt.c
 * lume_bi_matmul 同一份严格 FP 契约(列主序转置 + 显式 mul-then-add·k 升序
 * 累加)——与 linalg.mat_mul 的纯 lume 三重循环逐位一致。非法输入
 * (空 / 非数字 / 行长不齐)一律 vm_set_error。 */
/* ---- 行级并行 matmul 助手 (2026-12-13) -----------------------------------
 * 与 src/rt_05_stats_tests.inc 的同名块逐字同义,但必须是本 TU 自己的一份:
 * builtins_math.c 与 rt.c 是两个目标文件,static 助手不跨 TU 共享。两份都
 * 只并行「整行」——每元素 k 升序 + 显式 mul-then-add + FP_CONTRACT OFF,
 * 于是位模式与线程数无关(逐位门禁 tests/blas_backends.sh 仍然有效)。
 * 只覆盖 POSIX:Windows 那条 lane 的链接行没有 pthread。
 */
#if !defined(_WIN32) && (defined(__APPLE__) || defined(__linux__) || defined(__unix__))
    #define LUME_ROWS_PTHREAD 1
    #include <pthread.h>
    #include <unistd.h>
#endif

#ifndef LUME_ROWS_MT_MIN_WORK
#define LUME_ROWS_MT_MIN_WORK 262144
#endif
#define LUME_ROWS_MT_MAX 8

typedef struct {
    void (*fn)(int64_t row, void *ctx);
    void *ctx;
    int64_t lo, hi;
} LumeRowChunk;

static void lume_rows_chunk_run(const LumeRowChunk *c) {
    for (int64_t i = c->lo; i < c->hi; i++) c->fn(i, c->ctx);
}

#ifdef LUME_ROWS_PTHREAD
static void *lume_rows_worker(void *arg) {
    lume_rows_chunk_run((const LumeRowChunk *)arg);
    return NULL;
}
#endif

/* [0, rows) 每行调一次 fn;工作量小 / 无线程 / 建线程失败时退化为串行
 * (建失败的那块就地跑,绝不丢行)。 */
static void lume_rows_run(int64_t rows, int64_t work_per_row,
                          void (*fn)(int64_t row, void *ctx), void *ctx) {
    if (rows <= 0) return;
#ifdef LUME_ROWS_PTHREAD
    static int mt_on = -1;
    if (mt_on < 0) {
        const char *env = getenv("LUME_MATMUL_MT");
        mt_on = (env && env[0] == '0' && env[1] == '\0') ? 0 : 1;
    }
    long ncpu = mt_on ? sysconf(_SC_NPROCESSORS_ONLN) : 1;
    if (rows > 1 && ncpu > 1 && rows * work_per_row >= LUME_ROWS_MT_MIN_WORK) {
        int64_t nchunk = ncpu > LUME_ROWS_MT_MAX ? LUME_ROWS_MT_MAX : (int64_t)ncpu;
        if (nchunk > rows) nchunk = rows;
        LumeRowChunk ch[LUME_ROWS_MT_MAX];
        pthread_t tid[LUME_ROWS_MT_MAX];
        int ncreated = 0;
        int64_t base = rows / nchunk, rem = rows % nchunk, lo = 0;
        for (int64_t t = 0; t < nchunk; t++) {
            int64_t hi = lo + base + (t < rem ? 1 : 0);
            ch[t].fn = fn; ch[t].ctx = ctx; ch[t].lo = lo; ch[t].hi = hi;
            if (pthread_create(&tid[ncreated], NULL, lume_rows_worker, &ch[t]) == 0) ncreated++;
            else lume_rows_chunk_run(&ch[t]);
            lo = hi;
        }
        for (int i = 0; i < ncreated; i++) pthread_join(tid[i], NULL);
        return;
    }
#endif
    for (int64_t i = 0; i < rows; i++) fn(i, ctx);
}

typedef struct {
    const double *a;
    const double *bt;
    double *vals;
    int64_t p, n;
} LumeMatmulCtx;

static void lume_matmul_row(int64_t i, void *vctx) {
    const LumeMatmulCtx *c = (const LumeMatmulCtx *)vctx;
    const double *arow = c->a + i * c->p;
    int64_t n = c->n, p = c->p, j = 0;
    /* Four columns at a time: four independent accumulator chains. Each chain
     * still walks k ascending with an explicit mul-then-add, so every element's
     * bits are exactly what the one-column loop produced -- only the dependency
     * chain per element is shortened (a single chain stalls on add latency).
     * Measured on an 8-core M, kernel only: 512^3 20.5ms -> 7.5ms, 1024^3
     * 296ms -> 142ms, memcmp-identical to the unrolled-free version. Eight
     * chains were no better than four, so four it is. */
    for (; j + 4 <= n; j += 4) {
        const double *b0 = c->bt + j * p;
        const double *b1 = b0 + p, *b2 = b1 + p, *b3 = b2 + p;
        double s0 = 0.0, s1 = 0.0, s2 = 0.0, s3 = 0.0;
        for (int64_t k = 0; k < p; k++) {
            double av = arow[k];
            double t0 = av * b0[k]; s0 += t0;
            double t1 = av * b1[k]; s1 += t1;
            double t2 = av * b2[k]; s2 += t2;
            double t3 = av * b3[k]; s3 += t3;
        }
        c->vals[i * n + j] = s0;
        c->vals[i * n + j + 1] = s1;
        c->vals[i * n + j + 2] = s2;
        c->vals[i * n + j + 3] = s3;
    }
    for (; j < n; j++) {
        double s = 0.0;
        for (int64_t k = 0; k < p; k++) {
            double t = arow[k] * c->bt[j * p + k];
            s += t;
        }
        c->vals[i * n + j] = s;
    }
}

static void native_matmul(VM *vm, int argc, Value *args, Value *out) {
    /* 同 rt.c lume_bi_matmul:gcc 不实现 FP_CONTRACT,会对这条 pragma 报
     * "ignoring" 警告(在 -Werror 的 make lint 下直接失败),所以只对 clang 生效。
     * 对 gcc 而言它本来就没生效过,护栏不改变任何现有行为。 */
#if defined(__clang__)
    #pragma STDC FP_CONTRACT OFF
#endif
    ObjList *A, *B;
    if (argc < 2 || !arg_list(vm, args[0], &A) || !arg_list(vm, args[1], &B)) return;
    int m = A->count, p = B->count;
    if (m == 0 || p == 0) { vm_set_error(vm, "matmul() needs non-empty matrices"); return; }
    ObjList *b0;
    if (!arg_list(vm, B->items[0], &b0)) return;
    int n = b0->count;
    if (n == 0) { vm_set_error(vm, "matmul() needs non-empty matrices"); return; }
    /* Three flat buffers: bt is B transposed (column-major, so the inner k
     * loop is contiguous), af is A flattened, vals catches the rows computed
     * in parallel. Everything is validated before any thread starts, so an
     * error path never leaves a half-built result behind. */
    double *bt = (double *)malloc((size_t)(p * n) * sizeof(double));
    double *af = (double *)malloc((size_t)m * (size_t)(p ? p : 1) * sizeof(double));
    double *vals = (double *)malloc((size_t)m * (size_t)n * sizeof(double));
    if (!bt || !af || !vals) { free(bt); free(af); free(vals); vm_set_error(vm, "out of memory"); return; }
    for (int k = 0; k < p; k++) {
        ObjList *row;
        if (!arg_list(vm, B->items[k], &row)) { free(bt); free(af); free(vals); return; }
        if (row->count != n) {
            free(bt); free(af); free(vals);
            vm_set_error(vm, "matmul() dimension mismatch (ragged B)");
            return;
        }
        for (int j = 0; j < n; j++)
            if (!list_num(vm, row, j, &bt[(size_t)j * p + k])) { free(bt); free(af); free(vals); return; }
    }
    for (int i = 0; i < m; i++) {
        ObjList *arow;
        if (!arg_list(vm, A->items[i], &arow)) { free(bt); free(af); free(vals); return; }
        if (arow->count != p) {
            free(bt); free(af); free(vals);
            vm_set_error(vm, "matmul() dimension mismatch (ragged A)");
            return;
        }
        for (int k = 0; k < p; k++)
            if (!list_num(vm, arow, k, &af[(size_t)i * p + k])) { free(bt); free(af); free(vals); return; }
    }
    LumeMatmulCtx ctx;
    ctx.a = af; ctx.bt = bt; ctx.vals = vals;
    ctx.p = p; ctx.n = n;
    lume_rows_run(m, (int64_t)p * n, lume_matmul_row, &ctx);
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    for (int i = 0; i < m; i++) {
        Obj *orow = AS_OBJ(make_list(vm));
        vm_push(vm, val_obj(orow));
        for (int j = 0; j < n; j++)
            list_push(vm, orow, val_num(vals[(size_t)i * n + j]));
        vm_pop(vm);
        list_push(vm, res, val_obj(orow));
    }
    vm_pop(vm);
    free(bt); free(af); free(vals);
    *out = val_obj(res);
}
