/* builtins_math_quant_regress.inc — 量化内建：协方差相关回归、回撤与超额收益族（alpha/beta、information/calmar/treynor/omega、rank、spearman、ic）
 *
 *  builtins_math_quant.inc 的片段, 由它按顺序 #include (单 TU: static 与
 *  注册表不变)。改这里等同于改 builtins_math_quant.inc, build/builtins_math.o
 *  要重建 —— 见 Makefile 的 MATH_INCS。
 */

static void native_covariance(VM *vm, int argc, Value *args, Value *out) {
    ObjList *X, *Y;
    if (argc < 2 || !arg_list(vm, args[0], &X) || !arg_list(vm, args[1], &Y)) return;
    if (X->count != Y->count || X->count < 2) {
        vm_set_error(vm, "covariance() needs two equal-length lists (n >= 2)");
        return;
    }
    int n; double *xs = list_to_doubles(vm, X, &n);
    double *ys = xs ? list_to_doubles(vm, Y, &n) : NULL;
    if (!ys) { free(xs); return; }
    /* Joint Welford (West form) — identical recurrence to rt.c
     * lume_bi_covariance so the three legs stay byte-identical. */
    double mx = 0.0, my = 0.0, c = 0.0;
    for (int i = 0; i < n; i++) {
        double dx = xs[i] - mx, dy = ys[i] - my;
        mx += dx / (double)(i + 1);
        my += dy / (double)(i + 1);
        c += dx * (ys[i] - my);
    }
    free(xs); free(ys);
    *out = val_num(c / (double)(n - 1));
}

static void native_correlation(VM *vm, int argc, Value *args, Value *out) {
    ObjList *X, *Y;
    if (argc < 2 || !arg_list(vm, args[0], &X) || !arg_list(vm, args[1], &Y)) return;
    if (X->count != Y->count || X->count < 2) {
        vm_set_error(vm, "correlation() needs two equal-length lists (n >= 2)");
        return;
    }
    int n; double *xs = list_to_doubles(vm, X, &n);
    double *ys = xs ? list_to_doubles(vm, Y, &n) : NULL;
    if (!ys) { free(xs); return; }
    double mx = 0.0, my = 0.0, sxx = 0.0, sxy = 0.0, syy = 0.0;
    for (int i = 0; i < n; i++) {
        double dx = xs[i] - mx, dy = ys[i] - my;
        mx += dx / (double)(i + 1);
        my += dy / (double)(i + 1);
        sxx += dx * (xs[i] - mx);
        sxy += dx * (ys[i] - my);
        syy += dy * (ys[i] - my);
    }
    free(xs); free(ys);
    if (sxx == 0.0 || syy == 0.0) {
        vm_set_error(vm, "correlation(): one series is constant");
        return;
    }
    *out = val_num(sxy / sqrt(sxx * syy));
}

static void native_linreg(VM *vm, int argc, Value *args, Value *out) {
    ObjList *X, *Y;
    if (argc < 2 || !arg_list(vm, args[0], &X) || !arg_list(vm, args[1], &Y)) return;
    if (X->count != Y->count || X->count < 2) {
        vm_set_error(vm, "linreg() needs two equal-length lists (n >= 2)");
        return;
    }
    int n; double *xs = list_to_doubles(vm, X, &n);
    double *ys = xs ? list_to_doubles(vm, Y, &n) : NULL;
    if (!ys) { free(xs); return; }
    /* Joint Welford for sxx/sxy/syy — identical recurrence to rt.c
     * lume_bi_linreg. */
    double mx = 0.0, my = 0.0, sxx = 0.0, sxy = 0.0, syy = 0.0;
    for (int i = 0; i < n; i++) {
        double dx = xs[i] - mx, dy = ys[i] - my;
        mx += dx / (double)(i + 1);
        my += dy / (double)(i + 1);
        sxx += dx * (xs[i] - mx);
        sxy += dx * (ys[i] - my);
        syy += dy * (ys[i] - my);
    }
    free(xs); free(ys);
    if (sxx == 0.0) { vm_set_error(vm, "linreg(): x is constant"); return; }
    double slope = sxy / sxx;
    double intercept = my - slope * mx;
    double r2 = (syy == 0.0) ? (sxy == 0.0 ? 1.0 : NAN) : sxy * sxy / (sxx * syy);
    Obj *m = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(m));
    map_set(vm, m, "slope", val_num(slope));
    map_set(vm, m, "intercept", val_num(intercept));
    map_set(vm, m, "r2", val_num(r2));
    vm_pop(vm);
    *out = val_obj(m);
}

static void native_pct_change(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    if (L->count >= 2) {
        int n; double *xs = list_to_doubles(vm, L, &n);
        if (xs) {
            for (int i = 1; i < n; i++) {
                double prev = xs[i - 1];
                double pc = prev == 0.0 ? NAN : 100.0 * (xs[i] - prev) / prev;
                list_push(vm, res, val_num(pc));
            }
            free(xs);
        }
    }
    vm_pop(vm);
    *out = val_obj(res);
}

static void native_max_drawdown(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 2) { vm_set_error(vm, "max_drawdown() needs >= 2 elements"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double peak = xs[0], mdd = 0.0;
    for (int i = 1; i < n; i++) {
        if (xs[i] > peak) peak = xs[i];
        double dd = peak > 0.0 ? 100.0 * (peak - xs[i]) / peak : 0.0;
        if (dd > mdd) mdd = dd;
    }
    free(xs);
    *out = val_num(mdd);
}

/* Performance attribution (#53): alpha_beta answers {alpha, beta} via the
 * same joint-Welford recurrence as rt.c; a zero-variance benchmark answers
 * NAN in both fields (data property, #48 rule) instead of erroring. */
static void native_alpha_beta(VM *vm, int argc, Value *args, Value *out) {
    ObjList *R, *B; double rf;
    if (argc < 3 || !arg_list(vm, args[0], &R) || !arg_list(vm, args[1], &B) ||
        !arg_num(vm, args[2], &rf)) return;
    if (R->count != B->count || R->count < 2) {
        vm_set_error(vm, "alpha_beta() needs two equal-length lists (n >= 2)");
        return;
    }
    if (!isfinite(rf)) { vm_set_error(vm, "alpha_beta(): rf must be finite"); return; }
    int n; double *rs = list_to_doubles(vm, R, &n);
    double *bs = rs ? list_to_doubles(vm, B, &n) : NULL;
    if (!bs) { free(rs); return; }
    double mr = 0.0, mb = 0.0, sxx = 0.0, sxy = 0.0;
    for (int i = 0; i < n; i++) {
        double dr = rs[i] - mr, db = bs[i] - mb;
        mr += dr / (double)(i + 1);
        mb += db / (double)(i + 1);
        sxx += db * (bs[i] - mb);
        sxy += dr * (bs[i] - mb);
    }
    free(rs); free(bs);
    double beta = NAN, alpha = NAN;
    if (sxx != 0.0) {
        beta = sxy / sxx;
        alpha = (mr - rf) - beta * (mb - rf);
    }
    Obj *m = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(m));
    map_set(vm, m, "alpha", val_num(alpha));
    map_set(vm, m, "beta", val_num(beta));
    vm_pop(vm);
    *out = val_obj(m);
}

static void native_information_ratio(VM *vm, int argc, Value *args, Value *out) {
    ObjList *R, *B;
    if (argc < 2 || !arg_list(vm, args[0], &R) || !arg_list(vm, args[1], &B)) return;
    if (R->count != B->count || R->count < 2) {
        vm_set_error(vm, "information_ratio() needs two equal-length lists (n >= 2)");
        return;
    }
    int n; double *rs = list_to_doubles(vm, R, &n);
    double *bs = rs ? list_to_doubles(vm, B, &n) : NULL;
    if (!bs) { free(rs); return; }
    double md = 0.0, sd = 0.0;
    for (int i = 0; i < n; i++) {
        double d = (rs[i] - bs[i]) - md;
        md += d / (double)(i + 1);
        sd += d * ((rs[i] - bs[i]) - md);
    }
    free(rs); free(bs);
    double std_diff = sqrt(sd / (double)(n - 1));
    *out = val_num(std_diff == 0.0 ? NAN : md / std_diff);
}

static void native_calmar_ratio(VM *vm, int argc, Value *args, Value *out) {
    ObjList *P;
    if (argc < 1 || !arg_list(vm, args[0], &P)) return;
    if (P->count < 2) { vm_set_error(vm, "calmar_ratio() needs >= 2 elements"); return; }
    int n; double *xs = list_to_doubles(vm, P, &n);
    if (!xs) return;
    double m = 0.0;
    for (int i = 1; i < n; i++) {
        if (xs[i - 1] == 0.0) { free(xs); *out = val_num(NAN); return; }
        m += 100.0 * (xs[i] - xs[i - 1]) / xs[i - 1];
    }
    m /= (double)(n - 1);
    double mdd = 0.0, peak = xs[0];
    for (int i = 1; i < n; i++) {
        if (xs[i] > peak) peak = xs[i];
        double dd = peak > 0.0 ? 100.0 * (peak - xs[i]) / peak : 0.0;
        if (dd > mdd) mdd = dd;
    }
    free(xs);
    *out = val_num(mdd == 0.0 ? NAN : m / mdd);
}

/* Time series & ratios (#54): ACF(lag) over the aligned segment, the
 * Treynor ratio (reuses the alpha_beta joint-Welford recurrence) and
 * the full-distribution Omega ratio — identical contracts to rt.c. */
static void native_autocorrelation(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double lagd;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &lagd)) return;
    int64_t lag = (int64_t)lagd;
    if (L->count < 3 || lag < 1 || lag > L->count - 2) {
        vm_set_error(vm, "autocorrelation() needs lag in [1, n-2] with n >= 3");
        return;
    }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    int64_t m = n - lag;
    double m1 = 0.0, m2 = 0.0, sxx = 0.0, sxy = 0.0;
    for (int64_t i = 0; i < m; i++) {
        double a = xs[i], b = xs[i + lag];
        double da = a - m1, db = b - m2;
        m1 += da / (double)(i + 1);
        m2 += db / (double)(i + 1);
        sxx += da * (a - m1);
        sxy += da * (b - m2);
    }
    free(xs);
    *out = val_num(sxx == 0.0 ? NAN : sxy / sxx);
}

static void native_treynor_ratio(VM *vm, int argc, Value *args, Value *out) {
    ObjList *R, *B; double rf;
    if (argc < 3 || !arg_list(vm, args[0], &R) || !arg_list(vm, args[1], &B) ||
        !arg_num(vm, args[2], &rf)) return;
    if (R->count != B->count || R->count < 2) {
        vm_set_error(vm, "treynor_ratio() needs two equal-length lists (n >= 2)");
        return;
    }
    if (!isfinite(rf)) { vm_set_error(vm, "treynor_ratio(): rf must be finite"); return; }
    int n; double *rs = list_to_doubles(vm, R, &n);
    double *bs = rs ? list_to_doubles(vm, B, &n) : NULL;
    if (!bs) { free(rs); return; }
    double mr = 0.0, mb = 0.0, sxx = 0.0, sxy = 0.0;
    for (int i = 0; i < n; i++) {
        double dr = rs[i] - mr, db = bs[i] - mb;
        mr += dr / (double)(i + 1);
        mb += db / (double)(i + 1);
        sxx += db * (bs[i] - mb);
        sxy += dr * (bs[i] - mb);
    }
    free(rs); free(bs);
    if (sxx == 0.0) { *out = val_num(NAN); return; }
    double beta = sxy / sxx;
    *out = val_num(beta == 0.0 ? NAN : (mr - rf) / beta);
}

static void native_omega_ratio(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double t;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &t)) return;
    if (L->count < 2) { vm_set_error(vm, "omega_ratio() needs >= 2 elements"); return; }
    if (!isfinite(t)) { vm_set_error(vm, "omega_ratio(): threshold must be finite"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double g = 0.0, lo = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - t;
        if (d > 0.0) g += d; else lo += -d;
    }
    free(xs);
    *out = val_num(lo == 0.0 ? NAN : g / lo);
}

/* Rank statistics & signal evaluation (#55): average ranks (1-based,
 * ties share the mean), Spearman on the rank pairs (joint-Welford
 * Pearson, mirroring rt.c) and the information coefficient over the
 * aligned signal/forward-return segment. */
static void native_rank(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 1) { vm_set_error(vm, "rank() needs >= 1 element"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double *sorted = malloc((size_t)n * sizeof(double));
    if (!sorted) { free(xs); return; }
    memcpy(sorted, xs, (size_t)n * sizeof(double));
    qsort(sorted, (size_t)n, sizeof(double), cmp_d);
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    for (int i = 0; i < n; i++) {
        int lo = 0, hi = n - 1, first = -1, last = -1;
        while (lo <= hi) {
            int mid = lo + (hi - lo) / 2;
            if (sorted[mid] < xs[i]) lo = mid + 1;
            else { first = mid; hi = mid - 1; }
        }
        lo = 0; hi = n - 1;
        while (lo <= hi) {
            int mid = lo + (hi - lo) / 2;
            if (sorted[mid] > xs[i]) hi = mid - 1;
            else { last = mid; lo = mid + 1; }
        }
        list_push(vm, res, val_num(((double)(first + 1) + (double)(last + 1)) / 2.0));
    }
    free(sorted); free(xs);
    vm_pop(vm);
    *out = val_obj(res);
}

static double interp_spearman_pairs(const double *xs, const double *ys, int n)
{
    double *sx = malloc((size_t)n * sizeof(double));
    double *sy = malloc((size_t)n * sizeof(double));
    double *ox = malloc((size_t)n * sizeof(double));
    double *oy = malloc((size_t)n * sizeof(double));
    if (!sx || !sy || !ox || !oy) {
        free(sx); free(sy); free(ox); free(oy); return NAN;
    }
    for (int i = 0; i < n; i++) { sx[i] = xs[i]; sy[i] = ys[i]; }
    qsort(sx, (size_t)n, sizeof(double), cmp_d);
    qsort(sy, (size_t)n, sizeof(double), cmp_d);
    for (int i = 0; i < n; i++) {
        int lo = 0, hi = n - 1, first = -1, last = -1;
        while (lo <= hi) {
            int mid = lo + (hi - lo) / 2;
            if (sx[mid] < xs[i]) lo = mid + 1;
            else { first = mid; hi = mid - 1; }
        }
        lo = 0; hi = n - 1;
        while (lo <= hi) {
            int mid = lo + (hi - lo) / 2;
            if (sx[mid] > xs[i]) hi = mid - 1;
            else { last = mid; lo = mid + 1; }
        }
        ox[i] = ((double)(first + 1) + (double)(last + 1)) / 2.0;
        lo = 0; hi = n - 1; first = -1; last = -1;
        while (lo <= hi) {
            int mid = lo + (hi - lo) / 2;
            if (sy[mid] < ys[i]) lo = mid + 1;
            else { first = mid; hi = mid - 1; }
        }
        lo = 0; hi = n - 1;
        while (lo <= hi) {
            int mid = lo + (hi - lo) / 2;
            if (sy[mid] > ys[i]) hi = mid - 1;
            else { last = mid; lo = mid + 1; }
        }
        oy[i] = ((double)(first + 1) + (double)(last + 1)) / 2.0;
    }
    free(sx); free(sy);
    double mx = 0.0, my = 0.0, sxx = 0.0, sxy = 0.0, syy = 0.0;
    for (int i = 0; i < n; i++) {
        double dx = ox[i] - mx, dy = oy[i] - my;
        mx += dx / (double)(i + 1);
        my += dy / (double)(i + 1);
        sxx += dx * (ox[i] - mx);
        sxy += dx * (oy[i] - my);
        syy += dy * (oy[i] - my);
    }
    free(ox); free(oy);
    if (sxx == 0.0 || syy == 0.0) return NAN;
    return sxy / sqrt(sxx * syy);
}

static void native_spearman(VM *vm, int argc, Value *args, Value *out) {
    ObjList *X, *Y;
    if (argc < 2 || !arg_list(vm, args[0], &X) || !arg_list(vm, args[1], &Y)) return;
    if (X->count != Y->count || X->count < 2) {
        vm_set_error(vm, "spearman() needs two equal-length lists (n >= 2)");
        return;
    }
    int n; double *xs = list_to_doubles(vm, X, &n);
    double *ys = xs ? list_to_doubles(vm, Y, &n) : NULL;
    if (!ys) { free(xs); return; }
    double r = interp_spearman_pairs(xs, ys, n);
    free(xs); free(ys);
    *out = val_num(r);
}

static void native_ic(VM *vm, int argc, Value *args, Value *out) {
    ObjList *S, *R; double lagd;
    if (argc < 3 || !arg_list(vm, args[0], &S) || !arg_list(vm, args[1], &R) ||
        !arg_num(vm, args[2], &lagd)) return;
    int64_t lag = (int64_t)lagd;
    if (S->count != R->count || S->count < 3 || lag < 1 || lag > S->count - 2) {
        vm_set_error(vm, "ic() needs lag in [1, n-2] with n >= 3");
        return;
    }
    int n; double *ss = list_to_doubles(vm, S, &n);
    double *rs = ss ? list_to_doubles(vm, R, &n) : NULL;
    if (!rs) { free(ss); return; }
    int64_t m = n - lag;
    double *sa = malloc((size_t)m * sizeof(double));
    double *ra = malloc((size_t)m * sizeof(double));
    if (!sa || !ra) { free(ss); free(rs); free(sa); free(ra); return; }
    for (int64_t i = 0; i < m; i++) { sa[i] = ss[i]; ra[i] = rs[i + lag]; }
    free(ss); free(rs);
    double r = interp_spearman_pairs(sa, ra, (int)m);
    free(sa); free(ra);
    *out = val_num(r);
}

/* Annualization & returns (#56): the daily->yearly sqrt(252) scale and
 * the geometric/compound price forms, mirroring rt.c. */
#define BI_ANNUAL_SCALE_I 15.874507866387544
