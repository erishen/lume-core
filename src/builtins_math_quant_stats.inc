/* builtins_math_quant_stats.inc — 量化内建：共享取参助手、描述统计（mean/variance/stddev/median/percentile）与 bootstrap 区间
 *
 *  builtins_math_quant.inc 的片段, 由它按顺序 #include (单 TU: static 与
 *  注册表不变)。改这里等同于改 builtins_math_quant.inc, build/builtins_math.o
 *  要重建 —— 见 Makefile 的 MATH_INCS。
 */

static bool arg_list(VM *vm, Value v, ObjList **out) {
    if (!IS_OBJ(v) || AS_OBJ(v)->type != OBJ_LIST) {
        vm_set_error(vm, "expected list argument");
        return false;
    }
    *out = &AS_OBJ(v)->as.list;
    return true;
}

static bool list_num(VM *vm, ObjList *L, int i, double *out) {
    Value v = L->items[i];
    if (IS_INT(v))   { *out = (double)AS_INT(v); return true; }
    if (IS_FLOAT(v)) { *out = v.as.n;            return true; }
    vm_set_error(vm, "quant builtin needs a list of numbers");
    return false;
}

static double *list_to_doubles(VM *vm, ObjList *L, int *n) {
    *n = L->count;
    double *xs = (double *)malloc((size_t)(*n ? *n : 1) * sizeof(double));
    if (!xs) { vm_set_error(vm, "out of memory"); return NULL; }
    for (int i = 0; i < *n; i++)
        if (!list_num(vm, L, i, &xs[i])) { free(xs); return NULL; }
    return xs;
}

/* Fisher-Yates on a fresh list (input untouched): the j draw inlines
 * bi_rng_next's two-output 64-bit reduction exactly like native_rand_int,
 * so interpreter and native backends consume the same stream. */
static void native_shuffle(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (xs) {
        for (int i = n - 1; i > 0; i--) {
            uint64_t span = (uint64_t)i + 1ULL;
            uint64_t r = (uint64_t)bi_rng_next() | ((uint64_t)bi_rng_next() << 32u);
            int64_t j = (int64_t)(r % span);
            double t = xs[i]; xs[i] = xs[j]; xs[j] = t;
        }
        for (int i = 0; i < n; i++) list_push(vm, res, val_num(xs[i]));
        free(xs);
    }
    vm_pop(vm);
    *out = val_obj(res);
}

static int cmp_d(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static void native_mean(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count == 0) { vm_set_error(vm, "mean() needs a non-empty list"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double s = 0.0;
    for (int i = 0; i < n; i++) s += xs[i];
    free(xs);
    *out = val_num(s / (double)n);
}

static void native_variance(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 2) { vm_set_error(vm, "variance() needs >= 2 elements"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    /* Welford's single-pass algorithm (mirrors rt.c lume_bi_variance):
     * stable under large offsets, identical on ordinary data. */
    double m = 0.0, m2 = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    *out = val_num(m2 / (double)(n - 1));   /* sample variance, n-1 */
}

static void native_stddev(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 2) { vm_set_error(vm, "stddev() needs >= 2 elements"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double m = 0.0, m2 = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    *out = val_num(sqrt(m2 / (double)(n - 1)));
}

static void native_median(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count == 0) { vm_set_error(vm, "median() needs a non-empty list"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    qsort(xs, (size_t)n, sizeof(double), cmp_d);
    double med = (n % 2) ? xs[n / 2] : 0.5 * (xs[n / 2 - 1] + xs[n / 2]);
    free(xs);
    *out = val_num(med);
}

static void native_percentile(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double p;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &p)) return;
    if (p < 0.0 || p > 100.0) { vm_set_error(vm, "percentile() needs p in [0,100]"); return; }
    if (L->count == 0) { vm_set_error(vm, "percentile() needs a non-empty list"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    qsort(xs, (size_t)n, sizeof(double), cmp_d);
    double r = p / 100.0 * (double)(n - 1);
    int lo = (int)r;
    double frac = r - (double)lo;
    double v = lo + 1 < n ? xs[lo] + frac * (xs[lo + 1] - xs[lo]) : xs[lo];
    free(xs);
    *out = val_num(v);
}

/* ---- bootstrap / resampling family (2026-10-30) ----
 * Mirrors rt.c bi_bootstrap_* step for step: each replicate picks n iid
 * uniform indices over [0,n) (one bi_rng_next per position — the
 * rand_multinomial convention), the statistic is evaluated on the
 * resampled series (mean / median / sample stddev), the sorted
 * replicates answer the alpha/2 and 1-alpha/2 quantiles by the pandas
 * linear interpolation (the percentile rule above); se_mean answers the
 * sample stddev (n-1) of the replicate means (the Efron convention).
 * Invalid parameters error here, empty list / NAN natively. */

static double boot_mean(const double *xs, int64_t n)
{
    double s = 0.0;
    for (int64_t i = 0; i < n; i++) s += xs[i];
    return s / (double)n;
}

static double boot_stddev(const double *xs, int64_t n)
{
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    return sqrt(m2 / (double)(n - 1));
}

static double boot_median(double *xs, int64_t n)
{
    /* sorts in place: xs is a freshly-resampled temporary array */
    qsort(xs, (size_t)n, sizeof(double), cmp_d);
    return (n % 2) ? xs[n / 2] : 0.5 * (xs[n / 2 - 1] + xs[n / 2]);
}

static double *boot_resample(const double *xs, int64_t n)
{
    double *r = (double *)malloc((size_t)n * sizeof(double));
    if (!r) return NULL;
    for (int64_t j = 0; j < n; j++) {
        int64_t idx = (int64_t)((double)(bi_rng_next() >> 8) *
                                0.000000059604644775390625 * (double)n);
        r[j] = xs[idx];
    }
    return r;
}

static double boot_pctl_sorted(const double *v, int64_t m, double p100)
{
    double r = p100 / 100.0 * (double)(m - 1);
    int64_t lo = (int64_t)r;
    double frac = r - (double)lo;
    return lo + 1 < m ? v[lo] + frac * (v[lo + 1] - v[lo]) : v[lo];
}

static void native_bootstrap_ci(VM *vm, ObjList *L, double n_iter, double alpha,
                                int which, const char *name, Value *out) {
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    if (n < 2 || !isfinite(n_iter) || n_iter < 1.0 || !isfinite(alpha) ||
        alpha <= 0.0 || alpha >= 1.0) {
        free(xs); vm_set_error(vm, "%s(): invalid parameters (n >= 2, n_iter >= 1, alpha in (0,1))", name);
        return;
    }
    int64_t it = (int64_t)n_iter;
    double *vals = (double *)malloc((size_t)it * sizeof(double));
    if (!vals) { free(xs); vm_set_error(vm, "out of memory"); return; }
    for (int64_t r = 0; r < it; r++) {
        double *bs = boot_resample(xs, n);
        if (!bs) { free(vals); free(xs); vm_set_error(vm, "out of memory"); return; }
        vals[r] = (which == 1) ? boot_median(bs, n)
                 : (which == 2) ? boot_stddev(bs, n)
                                : boot_mean(bs, n);
        free(bs);
    }
    free(xs);
    qsort(vals, (size_t)it, sizeof(double), cmp_d);
    double lo = boot_pctl_sorted(vals, it, 50.0 * alpha);
    double hi = boot_pctl_sorted(vals, it, 100.0 - 50.0 * alpha);
    free(vals);
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    list_push(vm, res, val_num(lo));
    list_push(vm, res, val_num(hi));
    vm_pop(vm);
    *out = val_obj(res);
}

static void native_bootstrap_mean_ci(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double n_iter, alpha;
    if (argc < 3 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &n_iter) ||
        !arg_num(vm, args[2], &alpha)) return;
    native_bootstrap_ci(vm, L, n_iter, alpha, 0, "bootstrap_mean_ci", out);
}

static void native_bootstrap_median_ci(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double n_iter, alpha;
    if (argc < 3 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &n_iter) ||
        !arg_num(vm, args[2], &alpha)) return;
    native_bootstrap_ci(vm, L, n_iter, alpha, 1, "bootstrap_median_ci", out);
}

static void native_bootstrap_stddev_ci(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double n_iter, alpha;
    if (argc < 3 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &n_iter) ||
        !arg_num(vm, args[2], &alpha)) return;
    native_bootstrap_ci(vm, L, n_iter, alpha, 2, "bootstrap_stddev_ci", out);
}

static void native_bootstrap_se_mean(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double n_iter;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &n_iter)) return;
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    if (n < 2 || !isfinite(n_iter) || n_iter < 1.0) {
        free(xs); vm_set_error(vm, "bootstrap_se_mean(): invalid parameters (n >= 2, n_iter >= 1)");
        return;
    }
    int64_t it = (int64_t)n_iter;
    double *vals = (double *)malloc((size_t)it * sizeof(double));
    if (!vals) { free(xs); vm_set_error(vm, "out of memory"); return; }
    for (int64_t r = 0; r < it; r++) {
        double *bs = boot_resample(xs, n);
        if (!bs) { free(vals); free(xs); vm_set_error(vm, "out of memory"); return; }
        vals[r] = boot_mean(bs, n);
        free(bs);
    }
    free(xs);
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < it; i++) {
        double d = vals[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (vals[i] - m);
    }
    free(vals);
    if (it < 2) { vm_set_error(vm, "bootstrap_se_mean(): need n_iter >= 2"); return; }
    *out = val_num(sqrt(m2 / (double)(it - 1)));
}

/* ---- portfolio / risk metrics (2026-10-31) ----
 * Mirrors rt.c lume_bi_* step for step: value_at_risk answers the
 * negative of the level-quantile (pandas linear interpolation, the
 * percentile rule above) — a positive loss figure; expected_shortfall
 * the negative mean of every observation at or below that quantile;
 * sharpe_ratio (mean - rf) / sample stddev (n-1); sortino_ratio
 * (mean - rf) / downside deviation (n denominator). Deterministic, no
 * RNG. Invalid parameters error here, NAN natively. */
