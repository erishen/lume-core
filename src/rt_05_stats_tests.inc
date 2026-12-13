/* rt_05_stats_tests.inc — §16a descriptive stats, Black-Scholes, z/t/chi-square tests
 *
 *  rt.c 的正文片段, 由 rt.c 按顺序 #include (单 TU: static 符号与
 *  include 顺序不变)。改这里等同于改 rt.c, build/rt.o 要重建 —— 见
 *  src/rt_parts.h 与 backend.c 的 backend_build_rt()。
 */

/* ============ 16. Slot accessors: get / accumulate / length ============ */
int64_t lume_slot_get_i(const LumeSlot *s, const char *k, int64_t d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_get_i(m, k, d);
}

double lume_slot_get_f(const LumeSlot *s, const char *k, double d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_get_f(m, k, d);
}

const char *lume_slot_get_s(const LumeSlot *s, const char *k, const char *d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_get_s(m, k, d);
}

void *lume_slot_get_obj(const LumeSlot *s, const char *k, void *d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_get_obj(m, k, d);
}

/* The cast accessors (int/float/str/bool) on a tagged-any receiver — a
 * json() parse, a for-in value. The interpreter's value_from_map
 * accepts any runtime map, so an any holding one behaves exactly like
 * a struct receiver: unpack the slot like the getters above, then run
 * the same lume_map_acc_* table (found string whole-string-parses or
 * falls back, found bool/container falls back for int/float, absent
 * falls back). A non-map slot reads the default; the interpreter would
 * cast the receiver itself there — the corner get()'s any path already
 * documents, unchanged. */
int64_t lume_slot_acc_i(const LumeSlot *s, const char *k, int64_t d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_acc_i(m, k, d);
}

double lume_slot_acc_f(const LumeSlot *s, const char *k, double d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_acc_f(m, k, d);
}

const char *lume_slot_acc_s(const LumeSlot *s, const char *k, const char *d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_acc_s(m, k, d);
}

int64_t lume_slot_acc_b(const LumeSlot *s, const char *k, int64_t d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_acc_b(m, k, d);
}

/* get(m, k) with no default on an any value: the key reads back as its own
 * boxed slot, whatever the cell holds — the interpreter's dynamic read.
 * An absent key (or a non-map receiver) reads as the null slot, the boxed
 * shape the literal null already travels in. The third parameter exists so
 * every getter shares one three-operand call shape in the emitters; it is
 * ignored here. */
LumeSlot *lume_slot_get_any(const LumeSlot *s, const char *k, LumeSlot *dflt)
{
    (void)dflt;
    if (!s || s->tag != LUME_SLOT_OBJ) return null_slot_box();
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return null_slot_box();
    int64_t i = map_find(m, k);
    if (i >= 0) {
        LumeSlot *box = rt_alloc(sizeof(LumeSlot));
        *box = m->vals[i];
        return box;
    }
    return null_slot_box();
}

/* len() on an any value: a container slot answers with its length, a
 * scalar or a null slot with 0 (the interpreter's len(map)/len(list)
 * only sees containers; asking anything else reads 0 there too). */
int64_t lume_slot_len(const LumeSlot *s)
{
    if (!s) return 0;
    /* get() off a dynamic map yields an any-typed string slot; P13's header
     * gives its true byte length, including embedded NULs. */
    if (s->tag == LUME_SLOT_STR) return lume_str_len(s->str);
    if (s->tag != LUME_SLOT_OBJ) return 0;
    const LumeList *c = (const LumeList *)(intptr_t)s->num;
    if (!c) return 0;
    return c->kind == LUME_CTR_MAP ? lume_map_len((const LumeMap *)c)
                                   : lume_list_len(c);
}

/* Element read off an any list slot (for-in / indexing): returns a
 * boxed LumeSlot copy so every element kind survives; NULL for a
 * non-list slot or an out-of-range index. */
LumeSlot *lume_slot_at(const LumeSlot *s, int64_t i)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return NULL;
    const LumeList *l = (const LumeList *)(intptr_t)s->num;
    if (!l || l->kind != LUME_CTR_LIST) return NULL;
    if (i < 0 || i >= l->len) return NULL;
    LumeSlot *box = rt_alloc(sizeof(LumeSlot));
    *box = l->items[i];
    return box;
}

/* Keyed element read off an any map slot (j["k"]): returns a pointer
 * into the map's own value array so every element kind survives; NULL
 * for a non-map slot or a missing key. The caller reports the failure
 * through lume_index_error (SPEC 6.2) when it sees NULL. */
LumeSlot *lume_slot_at_key(const LumeSlot *s, const char *k)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return NULL;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return NULL;
    int64_t i = map_find(m, k);
    if (i < 0) return NULL;
    return &m->vals[i];
}

/* ------------------------------------------------------------------ *
 * Quant builtins (2026-10-24): descriptive statistics, correlation /
 * linear regression, and the time-series helpers a quant workflow
 * needs. The native side mirrors the interpreter's native_* contracts
 * in builtins_math.c; element reads go through lume_list_at_f so int
 * and float slots both widen, exactly like the interpreter's list
 * reads. Return values: double helpers answer NAN on a degenerate
 * input; pct_change() builds a fresh list (length n-1, empty for n<2);
 * linreg() builds a fresh {slope, intercept, r2} map.
 * ------------------------------------------------------------------ */

static int bi_quant_cmp_d(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* Extract the list as a plain double array (int slots widen). NULL with
 * n=0 when the list is null/empty. */
static double *bi_num_copy(const LumeList *l, int64_t *n)
{
    *n = l ? l->len : 0;
    if (*n == 0) return NULL;
    double *buf = (double *)calloc((size_t)*n, sizeof(double));
    if (!buf) return NULL;
    for (int64_t i = 0; i < *n; i++) buf[i] = lume_list_at_f(l, i);
    return buf;
}

double lume_bi_mean(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n == 0) { free(xs); return NAN; }
    double s = 0.0;
    for (int64_t i = 0; i < n; i++) s += xs[i];
    free(xs);
    return s / (double)n;
}

/* ---- parallel row loop for matmul (2026-12-13) --------------------------
 * matmul() hands whole OUTPUT ROWS to worker threads, never a partial row.
 * That is what keeps the three-backend parity gate meaningful: a row's sum
 * still walks k ascending with an explicit mul-then-add (FP_CONTRACT off), so
 * its bits cannot depend on the thread count or on which thread computed it.
 * Only the scheduling changes -- `tests/blas_backends.sh` compares bit
 * patterns, and it keeps doing that.
 *
 * POSIX only: the Windows lane is a compatibility gate whose link line carries
 * no pthread, and its runtime throughput is not a target.
 */
#if !defined(_WIN32) && (defined(__APPLE__) || defined(__linux__) || defined(__unix__))
    #define LUME_ROWS_PTHREAD 1
    #include <pthread.h>
    #include <unistd.h>
#endif

/* Below this many FMAs (rows * p * n) the threads cost more than they save.
 * 64^3 = 262144 is the measured crossover; 128^3 = 2.1M is well above it.
 * -DLUME_ROWS_MT_MIN_WORK=... overrides it, which is how the serial path is
 * benchmarked without touching the source. */
#ifndef LUME_ROWS_MT_MIN_WORK
#define LUME_ROWS_MT_MIN_WORK 262144
#endif
#define LUME_ROWS_MT_MAX 8   /* chunks past this are too small to pay off */

typedef struct {
    void (*fn)(int64_t row, void *ctx);
    void *ctx;
    int64_t lo, hi;
} LumeRowChunk;

static void lume_rows_chunk_run(const LumeRowChunk *c)
{
    for (int64_t i = c->lo; i < c->hi; i++) c->fn(i, c->ctx);
}

#ifdef LUME_ROWS_PTHREAD
static void *lume_rows_worker(void *arg)
{
    lume_rows_chunk_run((const LumeRowChunk *)arg);
    return NULL;
}
#endif

/* Run fn(row, ctx) for every row in [0, rows). Stays serial when the work is
 * small, when pthread is unavailable, and when a thread cannot be created --
 * that chunk then runs inline, so a failed create never drops a row. */
static void lume_rows_run(int64_t rows, int64_t work_per_row,
                          void (*fn)(int64_t row, void *ctx), void *ctx)
{
    if (rows <= 0) return;
#ifdef LUME_ROWS_PTHREAD
    /* LUME_MATMUL_MT=0 forces the serial path. Not a performance knob -- it is
     * how the suite proves the threaded and serial routes produce the same
     * bits from one binary (tests/blas_backends.sh). Read once: matmul is
     * called from the interpreter thread only, before any worker exists. */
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
            if (pthread_create(&tid[ncreated], NULL, lume_rows_worker, &ch[t]) == 0)
                ncreated++;
            else
                lume_rows_chunk_run(&ch[t]);
            lo = hi;
        }
        for (int i = 0; i < ncreated; i++) pthread_join(tid[i], NULL);
        return;
    }
#endif
    for (int64_t i = 0; i < rows; i++) fn(i, ctx);
}

typedef struct {
    const double *a;    /* m*p, row-major: a[i*p+k] = A[i][k] */
    const double *bt;   /* n*p:          bt[j*p+k] = B[k][j] */
    double *out;        /* m*n, row-major */
    int64_t p, n;
} LumeMatmulCtx;

static void lume_matmul_row(int64_t i, void *vctx)
{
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
        c->out[i * n + j] = s0;
        c->out[i * n + j + 1] = s1;
        c->out[i * n + j + 2] = s2;
        c->out[i * n + j + 3] = s3;
    }
    for (; j < n; j++) {
        double s = 0.0;
        for (int64_t k = 0; k < p; k++) {
            double t = arow[k] * c->bt[j * p + k];
            s += t;
        }
        c->out[i * n + j] = s;
    }
}

/* matmul (2026-11-11, wall 3 — C-kernel backed dense linear algebra):
 * A(m×p)·B(p×n) -> float[][], laid out row-major like linalg.mat_mul.
 * Bit-identical to the pure-lume triple loop: the inner sum still walks k
 * ascending per output element, and the mul goes through a temp so clang
 * cannot contract it into an FMA and change the rounding (FP_CONTRACT off —
 * the interpreter native and this kernel share the same strict-FP contract
 * as linalg.mat_mul). Layout never changes accumulation order: B is copied
 * column-major (bt[j*p+k] = B[k][j]) so the inner k loop reads contiguous
 * doubles; results are the same values in the same order.
 * Since 2026-12-13 the rows are computed in parallel (see lume_rows_run
 * above): the per-element order is untouched, only whole rows travel.
 * Invalid input (null/empty/ragged) answers an empty list; the interpreter
 * native reports a proper error, mirroring the quant-builtin convention. */
LumeList *lume_bi_matmul(const LumeList *A, const LumeList *B)
{
    /* gcc has no FP_CONTRACT support and warns "ignoring #pragma" for it —
     * a warning that -Werror turns into a build failure under `make lint`.
     * Guarded rather than silenced tree-wide (-Wno-unknown-pragmas would
     * also hide a genuine typo'd pragma): on gcc the pragma was already a
     * no-op, so this changes nothing it does today. */
#if defined(__clang__)
    #pragma STDC FP_CONTRACT OFF
#endif
    if (!A || !B) return lume_list_new();
    int64_t m = lume_list_len(A), p = lume_list_len(B);
    LumeList *result = lume_list_new();
    if (m == 0 || p == 0) return result;
    const LumeList *b0 = lume_list_at_obj(B, 0);
    int64_t n = b0 ? lume_list_len(b0) : 0;
    if (n == 0) return result;
    double *bt = (double *)malloc((size_t)(p * n) * sizeof(double));
    double *af = (double *)malloc((size_t)(m * p) * sizeof(double));
    double *out = (double *)malloc((size_t)(m * n) * sizeof(double));
    if (!bt || !af || !out) { free(bt); free(af); free(out); return result; }
    /* Validate both operands before any thread starts: a ragged row has to
     * answer the same empty list it always did, and a half-computed output
     * must never reach the caller. */
    for (int64_t k = 0; k < p; k++) {
        const LumeList *row = lume_list_at_obj(B, k);
        if (!row || lume_list_len(row) != n) { free(bt); free(af); free(out); return result; }
        for (int64_t j = 0; j < n; j++) bt[j * p + k] = lume_list_at_f(row, j);
    }
    for (int64_t i = 0; i < m; i++) {
        const LumeList *row = lume_list_at_obj(A, i);
        if (!row || lume_list_len(row) != p) { free(bt); free(af); free(out); return result; }
        for (int64_t k = 0; k < p; k++) af[i * p + k] = lume_list_at_f(row, k);
    }
    LumeMatmulCtx ctx = { af, bt, out, p, n };
    lume_rows_run(m, p * n, lume_matmul_row, &ctx);
    for (int64_t i = 0; i < m; i++) {
        LumeList *outrow = lume_list_new();
        for (int64_t j = 0; j < n; j++) lume_list_push_f(outrow, out[i * n + j]);
        lume_list_push_obj(result, outrow);
    }
    free(bt); free(af); free(out);
    return result;
}

/* Fisher-Yates shuffle of a fresh list (the input is left untouched): for
 * i = n-1 down to 1, swap i with rand_int(0, i). rand_int consumes two
 * PCG32 draws per step, and the fixed stream makes the permutation
 * deterministic across backends and runs. */
/* Financial path simulators + Black-Scholes pricing (2026-10-28): every
 * path is driven by the deterministic PCG32 stream through
 * lume_bi_rand_normal (two draws per point) and lume_bi_rand_poisson (the
 * Knuth loop, stream-fixed draw count), so the whole path list — not just
 * its marginal distribution — is byte-identical across the three backends.
 * All paths answer a fresh float list of n+1 points, index 0 the initial
 * value; invalid parameters answer an empty list natively (the interpreter
 * reports an error). */
static double bi_path_dt(double T, int64_t n)
{
    if (!isfinite(T) || T <= 0.0 || n <= 0) return NAN;
    return T / (double)n;
}

LumeList *lume_bi_sim_gbm(double S0, double mu, double sigma, double T, int64_t n)
{
    if (!isfinite(S0) || S0 <= 0.0 || !isfinite(sigma) || sigma < 0.0) return lume_list_new();
    double dt = bi_path_dt(T, n);
    if (!(dt > 0.0) || !isfinite(mu)) return lume_list_new();
    double drift = (mu - 0.5 * sigma * sigma) * dt;
    double vol = sigma * sqrt(dt);
    LumeList *out = lume_list_new();
    if (!out) return NULL;
    lume_list_push_f(out, S0);
    double s = S0;
    for (int64_t i = 1; i <= n; i++) {
        s *= exp(drift + vol * lume_bi_rand_normal(0.0, 1.0));
        lume_list_push_f(out, s);
    }
    return out;
}

LumeList *lume_bi_sim_bridge(double x0, double xT, double sigma, double T, int64_t n)
{
    if (!isfinite(x0) || !isfinite(xT) || !isfinite(sigma) || sigma < 0.0) return lume_list_new();
    double dt = bi_path_dt(T, n);
    if (!(dt > 0.0)) return lume_list_new();
    double vol = sigma * sqrt(dt);
    double *w = (double *)calloc((size_t)(n + 1), sizeof(double));
    if (!w) return NULL;
    for (int64_t i = 1; i <= n; i++)
        w[i] = w[i - 1] + vol * lume_bi_rand_normal(0.0, 1.0);
    LumeList *out = lume_list_new();
    if (!out) { free(w); return NULL; }
    double span = xT - x0;
    for (int64_t i = 0; i <= n; i++) {
        double f = (double)i / (double)n;
        lume_list_push_f(out, x0 + span * f + (w[i] - f * w[n]));
    }
    free(w);
    return out;
}

LumeList *lume_bi_sim_ou(double x0, double mu, double theta, double sigma, double T, int64_t n)
{
    if (!isfinite(x0) || !isfinite(theta) || theta <= 0.0 ||
        !isfinite(sigma) || sigma < 0.0) return lume_list_new();
    double dt = bi_path_dt(T, n);
    if (!(dt > 0.0) || !isfinite(mu)) return lume_list_new();
    double decay = exp(-theta * dt);
    double sd = sigma * sqrt((1.0 - exp(-2.0 * theta * dt)) / (2.0 * theta));
    LumeList *out = lume_list_new();
    if (!out) return NULL;
    lume_list_push_f(out, x0);
    double x = x0;
    for (int64_t i = 1; i <= n; i++) {
        x = mu + (x - mu) * decay + sd * lume_bi_rand_normal(0.0, 1.0);
        lume_list_push_f(out, x);
    }
    return out;
}

LumeList *lume_bi_sim_merton(double S0, double mu, double sigma, double lambda,
                             double jmu, double jsig, double T, int64_t n)
{
    if (!isfinite(S0) || S0 <= 0.0 || !isfinite(sigma) || sigma < 0.0 ||
        !isfinite(lambda) || lambda < 0.0 || !isfinite(jsig) || jsig < 0.0)
        return lume_list_new();
    double dt = bi_path_dt(T, n);
    if (!(dt > 0.0) || !isfinite(mu) || !isfinite(jmu)) return lume_list_new();
    double drift = (mu - 0.5 * sigma * sigma) * dt;
    double vol = sigma * sqrt(dt);
    double jrate = lambda * dt;
    LumeList *out = lume_list_new();
    if (!out) return NULL;
    lume_list_push_f(out, S0);
    double s = S0;
    for (int64_t i = 1; i <= n; i++) {
        double dz = lume_bi_rand_normal(0.0, 1.0);
        int64_t nj = lume_bi_rand_poisson(jrate);  /* Knuth loop, stream-fixed */
        double jl = (double)nj * jmu;
        if (nj > 0) jl += jsig * sqrt((double)nj) * lume_bi_rand_normal(0.0, 1.0);
        s *= exp(drift + vol * dz + jl);
        lume_list_push_f(out, s);
    }
    return out;
}

/* ---- portfolio layer (2026-11-01) ----
 * sim_portfolio(paths, weights): deterministic (no RNG) combination of
 * several price paths into one portfolio-return series. paths is a list
 * of equal-length price paths (each a list of strictly positive, finite
 * values, length >= 2); weights is a list of finite numbers, one per
 * path (their sum is NOT normalised — equal weight means passing
 * [1/n]*n). The answer is a fresh float list of period returns
 * r_t = sum_i w_i * (p_{i,t} / p_{i,t-1} - 1), t = 1..len-1, so it feeds
 * directly into the #48 risk metrics and max_drawdown. Invalid shapes
 * answer an empty list natively (the interpreter reports an error). The
 * interpreter twin in builtins_math.c mirrors every check. */
static const LumeList *bi_list_at_list(const LumeList *l, int64_t i)
{
    if (!l || i < 0 || i >= l->len) return NULL;
    if (l->items[i].tag != LUME_SLOT_OBJ) return NULL;
    const LumeList *inner = (const LumeList *)(intptr_t)l->items[i].num;
    if (inner->kind != LUME_CTR_LIST) return NULL;
    return inner;
}

LumeList *lume_bi_sim_portfolio(const LumeList *paths, const LumeList *weights)
{
    if (!paths || !weights || paths->len < 1 || weights->len != paths->len)
        return lume_list_new();
    int64_t m = paths->len, n = -1;
    for (int64_t i = 0; i < m; i++) {
        const LumeList *p = bi_list_at_list(paths, i);
        if (!p || p->len < 2) return lume_list_new();
        if (n < 0) n = p->len;
        else if (p->len != n) return lume_list_new();
        for (int64_t j = 0; j < n; j++) {
            double v = lume_list_at_f(p, j);
            if (!isfinite(v) || v <= 0.0) return lume_list_new();
        }
    }
    for (int64_t i = 0; i < m; i++) {
        double w = lume_list_at_f(weights, i);
        if (!isfinite(w)) return lume_list_new();
    }
    LumeList *out = lume_list_new();
    if (!out) return NULL;
    for (int64_t t = 1; t < n; t++) {
        double r = 0.0;
        for (int64_t i = 0; i < m; i++) {
            const LumeList *p = bi_list_at_list(paths, i);
            double prev = lume_list_at_f(p, t - 1);
            double cur = lume_list_at_f(p, t);
            r += lume_list_at_f(weights, i) * (cur / prev - 1.0);
        }
        lume_list_push_f(out, r);
    }
    return out;
}

/* Black-Scholes (2026-10-28): d1/d2 through the same lume_bi_normcdf the
 * interpreter uses, so prices, deltas, gamma and vega agree to the ULP
 * across the three backends. Non-finite / non-positive inputs answer NAN
 * natively (the interpreter reports an error). */
static int bi_bs_valid(double S, double K, double r, double sigma, double T,
                       double *d1, double *d2)
{
    if (!isfinite(S) || S <= 0.0 || !isfinite(K) || K <= 0.0 ||
        !isfinite(r) || !isfinite(sigma) || sigma <= 0.0 || !isfinite(T) || T <= 0.0)
        return 0;
    double st = sigma * sqrt(T);
    *d1 = (log(S / K) + (r + 0.5 * sigma * sigma) * T) / st;
    *d2 = *d1 - st;
    return 1;
}

static double bi_normpdf(double x)
{
    return exp(-0.5 * x * x) * 0.39894228040143267794;  /* 1/sqrt(2*pi) */
}

double lume_bi_bs_call(double S, double K, double r, double sigma, double T)
{
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) return NAN;
    double df = exp(-r * T);
    return S * lume_bi_normcdf(d1) - K * df * lume_bi_normcdf(d2);
}

double lume_bi_bs_put(double S, double K, double r, double sigma, double T)
{
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) return NAN;
    double df = exp(-r * T);
    return K * df * lume_bi_normcdf(-d2) - S * lume_bi_normcdf(-d1);
}

double lume_bi_bs_delta_call(double S, double K, double r, double sigma, double T)
{
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) return NAN;
    return lume_bi_normcdf(d1);
}

double lume_bi_bs_delta_put(double S, double K, double r, double sigma, double T)
{
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) return NAN;
    return lume_bi_normcdf(d1) - 1.0;
}

double lume_bi_bs_gamma(double S, double K, double r, double sigma, double T)
{
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) return NAN;
    return bi_normpdf(d1) / (S * sigma * sqrt(T));
}

double lume_bi_bs_vega(double S, double K, double r, double sigma, double T)
{
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) return NAN;
    return S * bi_normpdf(d1) * sqrt(T);
}

/* Hypothesis testing (2026-10-29): z / t / chi-square statistics and their
 * two-sided p-values. The p-values share the interpreter's distribution
 * CDFs (lume_bi_normcdf / lume_bi_tdist_cdf / lume_bi_chisq_cdf) and the
 * descriptive stats reuse lume_bi_mean / lume_bi_stddev, so the three
 * backends agree to the ULP. Invalid inputs answer NAN natively (the
 * interpreter reports an error). */
double lume_bi_mean(const LumeList *l);
double lume_bi_stddev(const LumeList *l);
double lume_bi_z_test(const LumeList *l, double mu, double sigma)
{
    if (!isfinite(mu) || !isfinite(sigma) || sigma <= 0.0) return NAN;
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 1) { free(xs); return NAN; }
    free(xs);
    double m = lume_bi_mean(l);
    if (m != m) return NAN;
    return (m - mu) / (sigma / sqrt((double)n));
}

double lume_bi_z_pvalue(double z)
{
    if (!isfinite(z)) return NAN;
    double at = z < 0.0 ? -z : z;
    double p = 2.0 * (1.0 - lume_bi_normcdf(at));
    return p > 1.0 ? 1.0 : p;   /* ULP guard on the tiny lower tail */
}

double lume_bi_tstat(const LumeList *l, double mu)
{
    if (!isfinite(mu)) return NAN;
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    free(xs);
    double m = lume_bi_mean(l);
    if (m != m) return NAN;
    double s = lume_bi_stddev(l);
    if (s != s || s <= 0.0) return NAN;   /* zero-variance sample */
    return (m - mu) / (s / sqrt((double)n));
}

double lume_bi_ttest_p(double t, double df)
{
    if (!isfinite(t) || !isfinite(df) || df <= 0.0) return NAN;
    double at = t < 0.0 ? -t : t;
    double p = 2.0 * (1.0 - lume_bi_tdist_cdf(at, df));
    return p > 1.0 ? 1.0 : p;
}

double lume_bi_chisq_stat(const LumeList *obs, const LumeList *exp)
{
    int64_t no; double *o = bi_num_copy(obs, &no);
    if (!o) return NAN;
    int64_t ne; double *e = bi_num_copy(exp, &ne);
    if (!e || no != ne || no < 1) { free(o); free(e); return NAN; }
    double total = 0.0;
    for (int64_t i = 0; i < no; i++) {
        if (!isfinite(o[i]) || !isfinite(e[i]) || e[i] <= 0.0) {
            free(o); free(e); return NAN;
        }
        double d = o[i] - e[i];
        total += d * d / e[i];
    }
    free(o); free(e);
    return total;
}

double lume_bi_chisq_p(double x, double df)
{
    if (!isfinite(x) || x < 0.0 || !isfinite(df) || df <= 0.0) return NAN;
    double p = 1.0 - lume_bi_chisq_cdf(x, df);
    return p < 0.0 ? 0.0 : p;   /* ULP guard on the upper tail */
}

/* f_stat needs lume_bi_variance, whose definition sits later in this file;
 * forward-declare it so the native-backend compile (rt.c as -DLUME_RT_SRC)
 * sees a prototype (C11 makes the implicit declaration an error). */
double lume_bi_variance(const LumeList *l);

/* F-test family (2026-11-02): f_stat answers the sample-variance ratio
 * s1^2 / s2^2 (n-1 denominators via lume_bi_variance, so df = n-1 on
 * each side); a zero-variance denominator answers NAN. f_pvalue answers
 * the F-distribution upper tail 1 - I_x(df1/2, df2/2) with
 * x = f*df1 / (f*df1 + df2) through lume_bi_ibeta — the classic
 * variance-comparison test missing from the z/t/chi2 set. */
double lume_bi_f_stat(const LumeList *a, const LumeList *b)
{
    double va = lume_bi_variance(a);
    double vb = lume_bi_variance(b);
    if (!isfinite(va) || !isfinite(vb)) return NAN;
    if (vb == 0.0) return NAN;   /* zero-variance denominator */
    return va / vb;
}

double lume_bi_f_pvalue(double f, double df1, double df2)
{
    if (!isfinite(f) || f < 0.0 || !isfinite(df1) || !isfinite(df2) ||
        df1 <= 0.0 || df2 <= 0.0) return NAN;
    double x = f * df1 / (f * df1 + df2);   /* f = 0 -> x = 0 -> CDF 0 -> p 1 */
    double cdf = lume_bi_ibeta(df1 / 2.0, df2 / 2.0, x);
    double p = 1.0 - cdf;
    return p < 0.0 ? 0.0 : p;   /* ULP guard on the upper tail */
}

/* Multivariate / copula samplers (2026-10-30): rand_dirichlet /
 * rand_binormal / rand_gauss_copula / rand_t_copula. All reuse the single
 * deterministic PCG32 stream through the helpers above — lume_bi_rand_normal
 * for each Box-Muller z (two draws each), bi_gamma_sample for the shared
 * chi-square draw, lume_bi_normcdf / lume_bi_tdist_cdf for the probability
 * transforms — so the interpreter and both native backends advance their own
 * stream identically and answer byte-identical lists. Each answers a fresh
 * flat float list; invalid parameters answer an empty list natively (the
 * interpreter reports an error instead). */
LumeList *lume_bi_rand_dirichlet(const LumeList *alphas)
{
    LumeList *out = lume_list_new();
    int64_t n = 0; double *a = bi_num_copy(alphas, &n);
    if (!a || n < 1) { free(a); return out; }
    for (int64_t i = 0; i < n; i++)
        if (!isfinite(a[i]) || a[i] <= 0.0) { free(a); return out; }
    double *g = (double *)malloc((size_t)n * sizeof(double));
    if (!g) { free(a); return out; }
    double sum = 0.0;
    for (int64_t i = 0; i < n; i++) {
        g[i] = bi_gamma_sample(a[i]);   /* iid Gamma(alpha_i, 1) */
        sum += g[i];
    }
    free(a);
    if (!(sum > 0.0)) { free(g); return out; }
    for (int64_t i = 0; i < n; i++) lume_list_push_f(out, g[i] / sum);
    free(g);
    return out;
}

LumeList *lume_bi_rand_binormal(double mu1, double mu2, double sd1, double sd2,
                                double rho, int64_t n)
{
    LumeList *out = lume_list_new();
    if (!isfinite(mu1) || !isfinite(mu2) || !isfinite(sd1) || sd1 < 0.0 ||
        !isfinite(sd2) || sd2 < 0.0 || !isfinite(rho) || rho <= -1.0 ||
        rho >= 1.0 || n < 1) return out;
    double c = sqrt(1.0 - rho * rho);   /* Cholesky factor of the 2x2 corr */
    for (int64_t j = 0; j < n; j++) {
        double z1 = lume_bi_rand_normal(0.0, 1.0);
        double z2 = lume_bi_rand_normal(0.0, 1.0);
        lume_list_push_f(out, mu1 + sd1 * z1);
        lume_list_push_f(out, mu2 + sd2 * (rho * z1 + c * z2));
    }
    return out;
}

LumeList *lume_bi_rand_gauss_copula(double rho, int64_t n)
{
    LumeList *out = lume_list_new();
    if (!isfinite(rho) || rho <= -1.0 || rho >= 1.0 || n < 1) return out;
    double c = sqrt(1.0 - rho * rho);
    for (int64_t j = 0; j < n; j++) {
        double z1 = lume_bi_rand_normal(0.0, 1.0);
        double z2 = lume_bi_rand_normal(0.0, 1.0);
        double y2 = rho * z1 + c * z2;   /* corr(rho) normal pair */
        lume_list_push_f(out, lume_bi_normcdf(z1));
        lume_list_push_f(out, lume_bi_normcdf(y2));
    }
    return out;
}

LumeList *lume_bi_rand_t_copula(double rho, double df, int64_t n)
{
    LumeList *out = lume_list_new();
    if (!isfinite(rho) || rho <= -1.0 || rho >= 1.0 || !isfinite(df) ||
        df <= 0.0 || n < 1) return out;
    double c = sqrt(1.0 - rho * rho);
    for (int64_t j = 0; j < n; j++) {
        double z1 = lume_bi_rand_normal(0.0, 1.0);
        double z2 = lume_bi_rand_normal(0.0, 1.0);
        double v = 2.0 * bi_gamma_sample(0.5 * df);   /* chi-square(df) */
        double s = sqrt(df / v);                       /* shared scaling */
        double y1 = z1 * s;
        double y2 = (rho * z1 + c * z2) * s;
        lume_list_push_f(out, lume_bi_tdist_cdf(y1, df));
        lume_list_push_f(out, lume_bi_tdist_cdf(y2, df));
    }
    return out;
}

/* rand_multinomial(n, probs) (2026-10-28): n weighted draws against the
 * probs list, one plain draw per experiment, answered as a fresh int list
 * (counts per category). Defined here, after the LumeList machinery —
 * the list-returning samplers live with the list helpers, like shuffle. */
LumeList *lume_bi_rand_multinomial(int64_t n, const LumeList *probs)
{
    LumeList *out = lume_list_new();
    int64_t m = 0; double *w = bi_num_copy(probs, &m);
    if (!w || m < 1 || n < 0) { free(w); return out; }
    double total = 0.0;
    for (int64_t i = 0; i < m; i++) {
        if (!isfinite(w[i]) || w[i] < 0.0) { free(w); return out; }
        total += w[i];
    }
    if (!(total > 0.0)) { free(w); return out; }
    int64_t *cnt = (int64_t *)malloc((size_t)m * sizeof(int64_t));
    if (!cnt) { free(w); return out; }
    for (int64_t i = 0; i < m; i++) cnt[i] = 0;
    for (int64_t j = 0; j < n; j++) {
        double t = (double)(rng_next() >> 8) * 0.000000059604644775390625 * total;
        double acc = 0.0;
        for (int64_t i = 0; i < m; i++) {
            acc += w[i];
            if (t < acc) { cnt[i]++; break; }
        }
    }
    for (int64_t i = 0; i < m; i++) lume_list_push_i(out, cnt[i]);
    free(cnt); free(w);
    return out;
}

LumeList *lume_bi_shuffle(const LumeList *l)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs) return out;
    for (int64_t i = n - 1; i > 0; i--) {
        int64_t j = lume_bi_rand_int(0, i);
        double t = xs[i]; xs[i] = xs[j]; xs[j] = t;
    }
    for (int64_t i = 0; i < n; i++) lume_list_push_f(out, xs[i]);
    free(xs);
    return out;
}
