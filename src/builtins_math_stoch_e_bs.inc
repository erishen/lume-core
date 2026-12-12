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
    return exp(-0.5 * x * x) * 0.39894228040143267794;
}

static void native_bs_call(VM *vm, int argc, Value *args, Value *out) {
    double S, K, r, sigma, T;
    if (argc != 5 || !arg_num(vm, args[0], &S) || !arg_num(vm, args[1], &K) ||
        !arg_num(vm, args[2], &r) || !arg_num(vm, args[3], &sigma) || !arg_num(vm, args[4], &T)) return;
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) { *out = val_num(NAN); return; }
    double df = exp(-r * T);
    *out = val_num(S * bi_normcdf(d1) - K * df * bi_normcdf(d2));
}

static void native_bs_put(VM *vm, int argc, Value *args, Value *out) {
    double S, K, r, sigma, T;
    if (argc != 5 || !arg_num(vm, args[0], &S) || !arg_num(vm, args[1], &K) ||
        !arg_num(vm, args[2], &r) || !arg_num(vm, args[3], &sigma) || !arg_num(vm, args[4], &T)) return;
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) { *out = val_num(NAN); return; }
    double df = exp(-r * T);
    *out = val_num(K * df * bi_normcdf(-d2) - S * bi_normcdf(-d1));
}

static void native_bs_delta_call(VM *vm, int argc, Value *args, Value *out) {
    double S, K, r, sigma, T;
    if (argc != 5 || !arg_num(vm, args[0], &S) || !arg_num(vm, args[1], &K) ||
        !arg_num(vm, args[2], &r) || !arg_num(vm, args[3], &sigma) || !arg_num(vm, args[4], &T)) return;
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) { *out = val_num(NAN); return; }
    *out = val_num(bi_normcdf(d1));
}

static void native_bs_delta_put(VM *vm, int argc, Value *args, Value *out) {
    double S, K, r, sigma, T;
    if (argc != 5 || !arg_num(vm, args[0], &S) || !arg_num(vm, args[1], &K) ||
        !arg_num(vm, args[2], &r) || !arg_num(vm, args[3], &sigma) || !arg_num(vm, args[4], &T)) return;
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) { *out = val_num(NAN); return; }
    *out = val_num(bi_normcdf(d1) - 1.0);
}

static void native_bs_gamma(VM *vm, int argc, Value *args, Value *out) {
    double S, K, r, sigma, T;
    if (argc != 5 || !arg_num(vm, args[0], &S) || !arg_num(vm, args[1], &K) ||
        !arg_num(vm, args[2], &r) || !arg_num(vm, args[3], &sigma) || !arg_num(vm, args[4], &T)) return;
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) { *out = val_num(NAN); return; }
    *out = val_num(bi_normpdf(d1) / (S * sigma * sqrt(T)));
}

static void native_bs_vega(VM *vm, int argc, Value *args, Value *out) {
    double S, K, r, sigma, T;
    if (argc != 5 || !arg_num(vm, args[0], &S) || !arg_num(vm, args[1], &K) ||
        !arg_num(vm, args[2], &r) || !arg_num(vm, args[3], &sigma) || !arg_num(vm, args[4], &T)) return;
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) { *out = val_num(NAN); return; }
    *out = val_num(S * bi_normpdf(d1) * sqrt(T));
}

/* Hypothesis testing (2026-10-29): mirrors rt.c's lume_bi_* — the same
 * Welford sample variance, the same distribution CDFs, the same
 * invalid-input policy (error on the interpreter / NAN natively). */
static double bi_list_sum(VM *vm, ObjList *L, int *n)
{
    int cnt; double *xs = list_to_doubles(vm, L, &cnt);
    if (!xs) return NAN;
    double s = 0.0;
    for (int i = 0; i < cnt; i++) s += xs[i];
    free(xs);
    if (n) *n = cnt;
    return s;
}

static void native_z_test(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    double mu, sigma;
    if (argc != 3 || !arg_list(vm, args[0], &L) ||
        !arg_num(vm, args[1], &mu) || !arg_num(vm, args[2], &sigma)) return;
    if (!isfinite(mu) || !isfinite(sigma) || sigma <= 0.0) { *out = val_num(NAN); return; }
    int n; double s = bi_list_sum(vm, L, &n);
    if (s != s || n < 1) { *out = val_num(NAN); return; }
    *out = val_num((s / (double)n - mu) / (sigma / sqrt((double)n)));
}

static void native_z_pvalue(VM *vm, int argc, Value *args, Value *out) {
    double z;
    if (argc < 1 || !arg_num(vm, args[0], &z)) return;
    if (!isfinite(z)) { *out = val_num(NAN); return; }
    double at = z < 0.0 ? -z : z;
    double p = 2.0 * (1.0 - bi_normcdf(at));
    *out = val_num(p > 1.0 ? 1.0 : p);
}

static void native_tstat(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    double mu;
    if (argc != 2 || !arg_list(vm, args[0], &L) ||
        !arg_num(vm, args[1], &mu)) return;
    if (!isfinite(mu)) { *out = val_num(NAN); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs || n < 2) { free(xs); *out = val_num(NAN); return; }
    double m = 0.0, m2 = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    double sd = sqrt(m2 / (double)(n - 1));
    if (sd <= 0.0) { *out = val_num(NAN); return; }
    *out = val_num((m - mu) / (sd / sqrt((double)n)));
}

static void native_ttest_p(VM *vm, int argc, Value *args, Value *out) {
    double t, df;
    if (argc < 2 || !arg_num(vm, args[0], &t) || !arg_num(vm, args[1], &df)) return;
    if (!isfinite(t) || !isfinite(df) || df <= 0.0) { *out = val_num(NAN); return; }
    double at = t < 0.0 ? -t : t;
    double p = 2.0 * (1.0 - bi_tdist_cdf(at, df));
    *out = val_num(p > 1.0 ? 1.0 : p);
}

static void native_chisq_stat(VM *vm, int argc, Value *args, Value *out) {
    ObjList *LO, *LE;
    if (argc != 2 || !arg_list(vm, args[0], &LO) || !arg_list(vm, args[1], &LE)) return;
    int no, ne;
    double *o = list_to_doubles(vm, LO, &no);
    if (!o) return;
    double *e = list_to_doubles(vm, LE, &ne);
    if (!e || no != ne || no < 1) { free(o); free(e); *out = val_num(NAN); return; }
    double total = 0.0;
    for (int i = 0; i < no; i++) {
        if (!isfinite(o[i]) || !isfinite(e[i]) || e[i] <= 0.0) {
            free(o); free(e); *out = val_num(NAN); return;
        }
        double d = o[i] - e[i];
        total += d * d / e[i];
    }
    free(o); free(e);
    *out = val_num(total);
}

static void native_chisq_p(VM *vm, int argc, Value *args, Value *out) {
    double x, df;
    if (argc < 2 || !arg_num(vm, args[0], &x) || !arg_num(vm, args[1], &df)) return;
    if (!isfinite(x) || x < 0.0 || !isfinite(df) || df <= 0.0) { *out = val_num(NAN); return; }
    double p = 1.0 - bi_chisq_cdf(x, df);
    *out = val_num(p < 0.0 ? 0.0 : p);
}

/* F-test family (2026-11-02): mirror rt.c — the sample-variance ratio
 * and the F upper tail through bi_ibeta. */
static double interp_sample_var(VM *vm, ObjList *L)
{
    if (L->count < 2) return NAN;
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return NAN;
    double m = 0.0, m2 = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    return m2 / (double)(n - 1);
}

static void native_f_stat(VM *vm, int argc, Value *args, Value *out) {
    ObjList *A, *B;
    if (argc < 2 || !arg_list(vm, args[0], &A) || !arg_list(vm, args[1], &B)) return;
    double va = interp_sample_var(vm, A), vb = interp_sample_var(vm, B);
    if (!(va == va) || !(vb == vb)) { *out = val_num(NAN); return; }
    *out = val_num(vb == 0.0 ? NAN : va / vb);
}

static void native_f_pvalue(VM *vm, int argc, Value *args, Value *out) {
    double f, df1, df2;
    if (argc < 3 || !arg_num(vm, args[0], &f) || !arg_num(vm, args[1], &df1) ||
        !arg_num(vm, args[2], &df2)) return;
    if (!isfinite(f) || f < 0.0 || !isfinite(df1) || !isfinite(df2) ||
        df1 <= 0.0 || df2 <= 0.0) { *out = val_num(NAN); return; }
    double x = f * df1 / (f * df1 + df2);
    double p = 1.0 - bi_ibeta(df1 / 2.0, df2 / 2.0, x);
    *out = val_num(p < 0.0 ? 0.0 : p);
}

