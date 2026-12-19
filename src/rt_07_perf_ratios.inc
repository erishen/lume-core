/* rt_07_perf_ratios.inc — §16c Calmar/Treynor/Omega, annualisation, semivariance, param VaR
 *
 *  rt.c 的正文片段, 由 rt.c 按顺序 #include (单 TU: static 符号与
 *  include 顺序不变)。改这里等同于改 rt.c, build/rt.o 要重建 —— 见
 *  src/rt_parts.h 与 backend.c 的 backend_build_rt()。
 */


/* Calmar-style payoff ratio on a price path: mean of pct_change (per
 * period, in percent units matching pct_change) divided by max_drawdown
 * (already a positive percentage). A zero drawdown (monotonic rise)
 * answers NAN (data property). NAN for n<2. */
double lume_bi_calmar_ratio(const LumeList *p)
{
    int64_t n; double *xs = bi_num_copy(p, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double m = 0.0;
    for (int64_t i = 1; i < n; i++) {
        if (xs[i - 1] == 0.0) { free(xs); return NAN; }
        m += 100.0 * (xs[i] - xs[i - 1]) / xs[i - 1];
    }
    m /= (double)(n - 1);
    double mdd = 0.0, peak = xs[0];
    for (int64_t i = 1; i < n; i++) {
        if (xs[i] > peak) peak = xs[i];
        double dd = peak > 0.0 ? 100.0 * (peak - xs[i]) / peak : 0.0;
        if (dd > mdd) mdd = dd;
    }
    free(xs);
    if (mdd == 0.0) return NAN;
    return m / mdd;
}

/* Autocorrelation at a lag: ACF(lag) = cov(x[0..n-lag], x[lag..n]) /
 * var(x[0..n-lag]), both sample (n-lag-1 denominator via the shared
 * joint-Welford) over the same aligned segment — the cleanest
 * reproducible lag-k dependence measure (a white-noise / strategy
 * residual check). Needs lag in [1, n-2]; zero variance answers NAN. */
double lume_bi_autocorrelation(const LumeList *l, int64_t lag)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 3 || lag < 1 || lag > n - 2) { free(xs); return NAN; }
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
    if (sxx == 0.0) return NAN;
    return sxy / sxx;
}

/* Treynor ratio: (mean_r - rf)/beta where beta is the alpha_beta beta
 * (joint-Welford cov/var). The reward per unit of systematic risk, the
 * benchmark-aware companion of sharpe_ratio. Zero-variance benchmark
 * answers NAN (data property, #48 rule). */
double lume_bi_treynor_ratio(const LumeList *r, const LumeList *b, double rf)
{
    int64_t nr, nb;
    double *rs = bi_num_copy(r, &nr), *bs = bi_num_copy(b, &nb);
    if (!rs || !bs || nr < 2 || nr != nb || !isfinite(rf)) {
        free(rs); free(bs); return NAN;
    }
    double mr = 0.0, mb = 0.0, sxx = 0.0, sxy = 0.0;
    for (int64_t i = 0; i < nr; i++) {
        double dr = rs[i] - mr, db = bs[i] - mb;
        mr += dr / (double)(i + 1);
        mb += db / (double)(i + 1);
        sxx += db * (bs[i] - mb);
        sxy += dr * (bs[i] - mb);
    }
    free(rs); free(bs);
    if (sxx == 0.0) return NAN;
    double beta = sxy / sxx;
    if (beta == 0.0) return NAN;
    return (mr - rf) / beta;
}

/* Omega ratio at a threshold: mean(max(x-t,0))/mean(max(t-x,0)), the
 * full-distribution gain/loss ratio (Sharpe only sees mean and
 * variance). A zero loss-side answer NAN (data property). */
double lume_bi_omega_ratio(const LumeList *l, double t)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || !isfinite(t)) { free(xs); return NAN; }
    double g = 0.0, lo = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - t;
        if (d > 0.0) g += d; else lo += -d;
    }
    free(xs);
    if (lo == 0.0) return NAN;
    return g / lo;
}

/* Annualization & return families (#56). sqrt(252)/252 are the standard
 * daily->yearly scales. annualized_return is the CAGR of strictly positive
 * prices ((end/start)^(252/(n-1)) - 1, 2026-12-19: it used to be the
 * per-step geometric rate under an "annualized" name); geometric_return
 * keeps that per-step reading. A non-positive price answers NAN. */
static const double BI_ANNUAL_SCALE = 15.874507866387544; /* sqrt(252) */

double lume_bi_annualized_return(const LumeList *p)
{
    int64_t n; double *xs = bi_num_copy(p, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    for (int64_t i = 0; i < n; i++) {
        if (!(xs[i] > 0.0)) { free(xs); return NAN; }
    }
    double r = pow(xs[n - 1] / xs[0], 252.0 / (double)(n - 1)) - 1.0;
    free(xs);
    return r;
}

double lume_bi_geometric_return(const LumeList *p)
{
    int64_t n; double *xs = bi_num_copy(p, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    for (int64_t i = 0; i < n; i++) {
        if (!(xs[i] > 0.0)) { free(xs); return NAN; }
    }
    double r = pow(xs[n - 1] / xs[0], 1.0 / (double)(n - 1)) - 1.0;
    free(xs);
    return r;
}

double lume_bi_annualized_volatility(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    if (!isfinite(m2)) return NAN;
    return sqrt(m2 / (double)(n - 1)) * BI_ANNUAL_SCALE;
}

double lume_bi_sharpe_annualized(const LumeList *l, double rf)
{
    double s = lume_bi_sharpe_ratio(l, rf);
    return s == s ? s * BI_ANNUAL_SCALE : NAN;
}

double lume_bi_cumulative_return(const LumeList *p)
{
    int64_t n; double *xs = bi_num_copy(p, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    if (!(xs[0] > 0.0) || !(xs[n - 1] > 0.0)) { free(xs); return NAN; }
    double r = xs[n - 1] / xs[0] - 1.0;
    free(xs);
    return r;
}

/* Volatility & risk derivatives (#57). Semivariance and downside
 * deviation are the mean-based lower-part moments that Sortino's
 * denominator came from; param_var is the normal-model VaR (same
 * positive-loss convention as #48); kelly_fraction is the continuous
 * Kelly bet mu/sigma^2. */
double lume_bi_semivariance(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double m = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
    }
    double sv = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        if (d < 0.0) sv += d * d;
    }
    free(xs);
    return sv / (double)n;
}

double lume_bi_downside_deviation(const LumeList *l, double t)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || !isfinite(t)) { free(xs); return NAN; }
    double dd = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - t;
        if (d < 0.0) dd += d * d;
    }
    free(xs);
    return sqrt(dd / (double)n);
}

double lume_bi_param_var(const LumeList *l, double level)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || !(level > 0.0) || !(level < 1.0)) { free(xs); return NAN; }
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    double sd = sqrt(m2 / (double)(n - 1));
    double z = lume_bi_norminv(level);
    return -(m + z * sd);
}

double lume_bi_kelly_fraction(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    double var = m2 / (double)(n - 1);
    if (!(var > 0.0)) return NAN;
    return m / var;
}

/* Trading statistics (#58): the backtest-quality layer — profit factor
 * (gross wins / |gross losses|), win rate, average win / loss and the
 * longest consecutive-loss run. Zero-loss-side properties answer NAN,
 * a no-loss streak answers 0. */
double lume_bi_profit_factor(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double w = 0.0, lo = 0.0;
    for (int64_t i = 0; i < n; i++) {
        if (xs[i] > 0.0) w += xs[i]; else lo += -xs[i];
    }
    free(xs);
    if (lo == 0.0) return NAN;
    return w / lo;
}

double lume_bi_win_rate(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    int64_t w = 0;
    for (int64_t i = 0; i < n; i++) {
        if (xs[i] > 0.0) w++;
    }
    free(xs);
    return (double)w / (double)n;
}

double lume_bi_avg_win(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double w = 0.0; int64_t c = 0;
    for (int64_t i = 0; i < n; i++) {
        if (xs[i] > 0.0) { w += xs[i]; c++; }
    }
    free(xs);
    if (c == 0) return NAN;
    return w / (double)c;
}

double lume_bi_avg_loss(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double lo = 0.0; int64_t c = 0;
    for (int64_t i = 0; i < n; i++) {
        if (xs[i] < 0.0) { lo += xs[i]; c++; }
    }
    free(xs);
    if (c == 0) return NAN;
    return lo / (double)c;
}

double lume_bi_max_consecutive_losses(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    int64_t run = 0, best = 0;
    for (int64_t i = 0; i < n; i++) {
        if (xs[i] < 0.0) { run++; if (run > best) best = run; }
        else run = 0;
    }
    free(xs);
    return (double)best;
}

/* Average ranks (1-based, ties share the mean of their rank range) over
 * a double copy — the monotonicity / IC primitive. A fresh float list;
 * empty for n < 1. */
LumeList *lume_bi_rank(const LumeList *l)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 1) { free(xs); return out; }
    double *sorted = malloc((size_t)n * sizeof(double));
    if (!sorted) { free(xs); return out; }
    memcpy(sorted, xs, (size_t)n * sizeof(double));
    qsort(sorted, (size_t)n, sizeof(double), bi_quant_cmp_d);
    for (int64_t i = 0; i < n; i++) {
        /* find the first/last index of xs[i] in the sorted copy */
        int64_t lo = 0, hi = n - 1, first = -1, last = -1;
        while (lo <= hi) {
            int64_t mid = lo + (hi - lo) / 2;
            if (sorted[mid] < xs[i]) lo = mid + 1;
            else { first = mid; hi = mid - 1; }
        }
        lo = 0; hi = n - 1;
        while (lo <= hi) {
            int64_t mid = lo + (hi - lo) / 2;
            if (sorted[mid] > xs[i]) hi = mid - 1;
            else { last = mid; lo = mid + 1; }
        }
        double r = (first >= 0 && last >= first)
                       ? ((double)(first + 1) + (double)(last + 1)) / 2.0
                       : NAN;
        lume_list_push_f(out, r);
    }
    free(sorted); free(xs);
    return out;
}

/* Shared spearman body: ranks both series (average ties) then runs the
 * joint-Welford Pearson on the rank pairs; a constant side answers NAN. */
static double spearman_pairs(const double *xs, const double *ys, int64_t n)
{
    double *sx = malloc((size_t)n * sizeof(double));
    double *sy = malloc((size_t)n * sizeof(double));
    if (!sx || !sy) { free(sx); free(sy); return NAN; }
    double *ox = malloc((size_t)n * sizeof(double));
    double *oy = malloc((size_t)n * sizeof(double));
    if (!ox || !oy) { free(sx); free(sy); free(ox); free(oy); return NAN; }
    for (int64_t i = 0; i < n; i++) { sx[i] = xs[i]; sy[i] = ys[i]; }
    qsort(sx, (size_t)n, sizeof(double), bi_quant_cmp_d);
    qsort(sy, (size_t)n, sizeof(double), bi_quant_cmp_d);
    for (int64_t i = 0; i < n; i++) {
        int64_t lo = 0, hi = n - 1, first = -1, last = -1;
        while (lo <= hi) {
            int64_t mid = lo + (hi - lo) / 2;
            if (sx[mid] < xs[i]) lo = mid + 1;
            else { first = mid; hi = mid - 1; }
        }
        lo = 0; hi = n - 1;
        while (lo <= hi) {
            int64_t mid = lo + (hi - lo) / 2;
            if (sx[mid] > xs[i]) hi = mid - 1;
            else { last = mid; lo = mid + 1; }
        }
        ox[i] = ((double)(first + 1) + (double)(last + 1)) / 2.0;
        lo = 0; hi = n - 1; first = -1; last = -1;
        while (lo <= hi) {
            int64_t mid = lo + (hi - lo) / 2;
            if (sy[mid] < ys[i]) lo = mid + 1;
            else { first = mid; hi = mid - 1; }
        }
        lo = 0; hi = n - 1;
        while (lo <= hi) {
            int64_t mid = lo + (hi - lo) / 2;
            if (sy[mid] > ys[i]) hi = mid - 1;
            else { last = mid; lo = mid + 1; }
        }
        oy[i] = ((double)(first + 1) + (double)(last + 1)) / 2.0;
    }
    free(sx); free(sy);
    double mx = 0.0, my = 0.0, sxx = 0.0, sxy = 0.0, syy = 0.0;
    for (int64_t i = 0; i < n; i++) {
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

double lume_bi_spearman(const LumeList *x, const LumeList *y)
{
    int64_t nx, ny;
    double *xs = bi_num_copy(x, &nx), *ys = bi_num_copy(y, &ny);
    if (!xs || !ys || nx < 2 || nx != ny) { free(xs); free(ys); return NAN; }
    double r = spearman_pairs(xs, ys, nx);
    free(xs); free(ys);
    return r;
}

/* Information coefficient: the rank correlation between a signal and the
 * forward returns lagged by k periods — spearman over the aligned
 * segment (signal[0..n-lag], returns[lag..n]). NAN for lag outside
 * [1, n-2] (an aligned segment shorter than 2). */
double lume_bi_ic(const LumeList *sig, const LumeList *ret, int64_t lag)
{
    int64_t ns, nr;
    double *ss = bi_num_copy(sig, &ns), *rs = bi_num_copy(ret, &nr);
    if (!ss || !rs || ns < 3 || ns != nr || lag < 1 || lag > ns - 2) {
        free(ss); free(rs); return NAN;
    }
    int64_t m = ns - lag;
    double *sa = malloc((size_t)m * sizeof(double));
    double *ra = malloc((size_t)m * sizeof(double));
    if (!sa || !ra) { free(ss); free(rs); free(sa); free(ra); return NAN; }
    for (int64_t i = 0; i < m; i++) { sa[i] = ss[i]; ra[i] = rs[i + lag]; }
    free(ss); free(rs);
    double r = spearman_pairs(sa, ra, m);
    free(sa); free(ra);
    return r;
}

/* int -> i64 for the native text emitter (float window / alpha arguments
 * must truncate before the runtime call; the LLVM leg uses fptosi). */
int64_t lume_bi_ftoi(double v) { return (int64_t)v; }

/* Sample skewness (adjusted Fisher-Pearson, the pandas / Python
 * statistics.skew default): g1 = T1/(T2*sqrt(T2)) * n/((n-1)(n-2)) with
 * T1 = sum((x-m)^3), T2 = sum((x-m)^2). NAN for n<3 or a zero spread. */
double lume_bi_skew(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 3) { free(xs); return NAN; }
    double m = 0.0;
    for (int64_t i = 0; i < n; i++) m += xs[i];
    m /= (double)n;
    double t1 = 0.0, t2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        t1 += d * d * d;
        t2 += d * d;
    }
    free(xs);
    if (t2 == 0.0) return NAN;
    /* 与解释器 native_skew 同口径：调整后 Fisher-Pearson
     * G1 = sqrt(n(n-1))/(n-2) * g1。旧式 n/((n-1)(n-2)) 少了 sqrt(n) 换算，
     * 与 pandas / R(e1071 type=2) 对不上，也是两个后端在
     * tests/quant-consistency 上不一致的来源。 */
    double g = t1 / (t2 * sqrt(t2));
    return g * (double)n * sqrt((double)(n - 1)) / (double)(n - 2);
}

/* Sample excess kurtosis (Python statistics.kurtosis / pandas kurt
 * default): n(n+1)*T1/((n-1)(n-2)(n-3)*T2^2) - 3(n-1)^2/((n-2)(n-3)),
 * T1 = sum((x-m)^4), T2 = sum((x-m)^2). NAN for n<4 or a zero spread. */
double lume_bi_kurtosis(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 4) { free(xs); return NAN; }
    double m = 0.0;
    for (int64_t i = 0; i < n; i++) m += xs[i];
    m /= (double)n;
    double t1 = 0.0, t2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        double d2 = d * d;
        t1 += d2 * d2;
        t2 += d2;
    }
    free(xs);
    if (t2 == 0.0) return NAN;
    /* 与解释器 native_kurtosis 一致：无偏超额峰度 G2 的分子带 (n-1)，
     * 分母是 (n-2)(n-3)t2^2。旧式把 (n-1) 放进了分母，均匀序列 1..6 会算出
     * -6.048（正确 -1.2）。 */
    return (double)n * ((double)n + 1.0) * (double)(n - 1) * t1
               / ((double)(n - 2) * (double)(n - 3) * t2 * t2)
           - 3.0 * (double)(n - 1) * (double)(n - 1)
               / ((double)(n - 2) * (double)(n - 3));
}

/* Rolling window mean: a fresh list of the same length; positions whose
 * window is not yet full (i < w-1) answer NAN, the rest the arithmetic
 * mean of xs[i-w+1..i]. A window < 1 gives an empty list (the
 * interpreter reports an error instead). */
LumeList *lume_bi_rolling_mean(const LumeList *l, int64_t w)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || w < 1) { free(xs); return out; }
    double s = 0.0;
    for (int64_t i = 0; i < n; i++) {
        s += xs[i];
        if (i >= w) s -= xs[i - w];
        lume_list_push_f(out, i + 1 >= w ? s / (double)w : NAN);
    }
    free(xs);
    return out;
}

/* Rolling window sample standard deviation: like rolling_mean but the
 * window's sample stddev (n-1 denominator, matching variance()). Windows
 * smaller than 2 (including w==1) answer NAN; w<1 gives an empty list. */
LumeList *lume_bi_rolling_stddev(const LumeList *l, int64_t w)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || w < 1) { free(xs); return out; }
    for (int64_t i = 0; i < n; i++) {
        if (i + 1 < w || w < 2) { lume_list_push_f(out, NAN); continue; }
        int64_t lo = i + 1 - w;
        double m = 0.0;
        for (int64_t j = lo; j <= i; j++) m += xs[j];
        m /= (double)w;
        double s = 0.0;
        for (int64_t j = lo; j <= i; j++) { double d = xs[j] - m; s += d * d; }
        lume_list_push_f(out, sqrt(s / (double)(w - 1)));
    }
    free(xs);
    return out;
}

/* Exponentially weighted moving average: out[0] = x[0],
 * out[i] = alpha*x[i] + (1-alpha)*out[i-1]. alpha in (0,1] (1 keeps the
 * series, 0 would freeze at the first element and is rejected); an
 * out-of-range alpha gives an empty list (interpreter reports an error). */
LumeList *lume_bi_ewma(const LumeList *l, double alpha)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || alpha <= 0.0 || alpha > 1.0) { free(xs); return out; }
    if (n > 0) {
        double e = xs[0];
        lume_list_push_f(out, e);
        for (int64_t i = 1; i < n; i++) {
            e = alpha * xs[i] + (1.0 - alpha) * e;
            lume_list_push_f(out, e);
        }
    }
    free(xs);
    return out;
}

/* Technical-indicator sequences (#54): native mirrors of the interpreter
 * native_* in builtins_math_quant.inc. Same windows / leading-NAN / EMA
 * seeding so every leg prints byte-identically. rolling_max / rolling_min are
 * the trailing-window extrema KDJ / Williams %R / ATR build from; kdj answers
 * a {rsv,k,d,j} map, williams_r / atr a float list, obv the on-balance volume
 * line (two-list input). */
LumeList *lume_bi_rolling_max(const LumeList *l, int64_t w)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || w < 1) { free(xs); return out; }
    for (int64_t i = 0; i < n; i++) {
        if (i + 1 < w) { lume_list_push_f(out, NAN); continue; }
        double m = xs[i + 1 - w];
        for (int64_t j = i + 2 - w; j <= i; j++) if (xs[j] > m) m = xs[j];
        lume_list_push_f(out, m);
    }
    free(xs);
    return out;
}

LumeList *lume_bi_rolling_min(const LumeList *l, int64_t w)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || w < 1) { free(xs); return out; }
    for (int64_t i = 0; i < n; i++) {
        if (i + 1 < w) { lume_list_push_f(out, NAN); continue; }
        double m = xs[i + 1 - w];
        for (int64_t j = i + 2 - w; j <= i; j++) if (xs[j] < m) m = xs[j];
        lume_list_push_f(out, m);
    }
    free(xs);
    return out;
}

LumeMap *lume_bi_kdj(const LumeList *h, const LumeList *lo,
                     const LumeList *c, int64_t w)
{
    int64_t nh, nl, nc;
    double *hx = bi_num_copy(h, &nh), *lx = bi_num_copy(lo, &nl),
           *cx = bi_num_copy(c, &nc);
    if (!hx || !lx || !cx || nh != nl || nh != nc || nh < 2 || w < 2) {
        free(hx); free(lx); free(cx); return NULL;
    }
    int64_t n = nh;
    double *rsv = malloc((size_t)n * sizeof(double));
    double *k = malloc((size_t)n * sizeof(double));
    double *d = malloc((size_t)n * sizeof(double));
    double *j = malloc((size_t)n * sizeof(double));
    if (!rsv || !k || !d || !j) {
        free(hx); free(lx); free(cx);
        free(rsv); free(k); free(d); free(j); return NULL;
    }
    double alpha = 1.0 / 3.0;
    for (int64_t i = 0; i < n; i++) {
        if (i + 1 < w) {
            rsv[i] = k[i] = d[i] = j[i] = NAN;
            continue;
        }
        int64_t s = i + 1 - w;
        double hi = hx[s], lo2 = lx[s];
        for (int64_t p = s + 1; p <= i; p++) {
            if (hx[p] > hi) hi = hx[p];
            if (lx[p] < lo2) lo2 = lx[p];
        }
        double den = hi - lo2;
        rsv[i] = (den == 0.0) ? 50.0 : (cx[i] - lo2) / den * 100.0;
    }
    int64_t seed = (w - 1 < n) ? (w - 1) : -1;
    double ek = 0.0, ed = 0.0;
    for (int64_t i = 0; i < n; i++) {
        if (i < seed || rsv[i] != rsv[i]) { k[i] = d[i] = NAN; continue; }
        ek = (i == seed) ? rsv[i] : alpha * rsv[i] + (1.0 - alpha) * ek;
        ed = (i == seed) ? ek : alpha * ek + (1.0 - alpha) * ed;
        k[i] = ek; d[i] = ed; j[i] = 3.0 * ek - 2.0 * ed;
    }
    LumeMap *m = lume_map_new();
    LumeList *lr = lume_list_new(), *lk = lume_list_new();
    LumeList *ld = lume_list_new(), *lj = lume_list_new();
    for (int64_t i = 0; i < n; i++) {
        lume_list_push_f(lr, rsv[i]);
        lume_list_push_f(lk, k[i]);
        lume_list_push_f(ld, d[i]);
        lume_list_push_f(lj, j[i]);
    }
    lume_map_put_obj(m, "rsv", lr);
    lume_map_put_obj(m, "k", lk);
    lume_map_put_obj(m, "d", ld);
    lume_map_put_obj(m, "j", lj);
    free(hx); free(lx); free(cx);
    free(rsv); free(k); free(d); free(j);
    return m;
}

LumeList *lume_bi_williams_r(const LumeList *h, const LumeList *lo,
                             const LumeList *c, int64_t w)
{
    LumeList *out = lume_list_new();
    int64_t nh, nl, nc;
    double *hx = bi_num_copy(h, &nh), *lx = bi_num_copy(lo, &nl),
           *cx = bi_num_copy(c, &nc);
    if (!hx || !lx || !cx || nh != nl || nh != nc || nh < 2 || w < 2) {
        free(hx); free(lx); free(cx); return out;
    }
    int64_t n = nh;
    for (int64_t i = 0; i < n; i++) {
        if (i + 1 < w) { lume_list_push_f(out, NAN); continue; }
        int64_t s = i + 1 - w;
        double hi = hx[s], lo2 = lx[s];
        for (int64_t p = s + 1; p <= i; p++) {
            if (hx[p] > hi) hi = hx[p];
            if (lx[p] < lo2) lo2 = lx[p];
        }
        double den = hi - lo2;
        double v = (den == 0.0) ? 0.0 : (hi - cx[i]) / den * -100.0;
        lume_list_push_f(out, v);
    }
    free(hx); free(lx); free(cx);
    return out;
}

LumeList *lume_bi_atr(const LumeList *h, const LumeList *lo,
                      const LumeList *c, int64_t w)
{
    LumeList *out = lume_list_new();
    int64_t nh, nl, nc;
    double *hx = bi_num_copy(h, &nh), *lx = bi_num_copy(lo, &nl),
           *cx = bi_num_copy(c, &nc);
    if (!hx || !lx || !cx || nh != nl || nh != nc || nh < 2 || w < 1) {
        free(hx); free(lx); free(cx); return out;
    }
    int64_t n = nh;
    double *tr = malloc((size_t)n * sizeof(double));
    if (!tr) { free(hx); free(lx); free(cx); return out; }
    for (int64_t i = 0; i < n; i++) {
        double t = hx[i] - lx[i];
        if (i > 0) {
            double t2 = hx[i] - cx[i - 1]; if (t2 < 0) t2 = -t2;
            double t3 = lx[i] - cx[i - 1]; if (t3 < 0) t3 = -t3;
            double m = t2 > t3 ? t2 : t3;
            tr[i] = m > t ? m : t;
        } else {
            tr[i] = t;
        }
    }
    /* Wilder RMA, matching the interpreter's native_atr: seed with the mean of
     * the first w true ranges, then atr[i] = (atr[i-1]*(w-1) + tr[i]) / w.
     * This used to be a plain rolling mean, which is what the interpreter had
     * before it was fixed; leaving the two implementations apart broke
     * tests/quant-consistency.lume, whose whole point is that the interpreter
     * and this runtime stay byte-identical. */
    double prev = 0.0;
    for (int64_t i = 0; i < n; i++) {
        if (i + 1 < w) { lume_list_push_f(out, NAN); continue; }
        if (i + 1 == w) {
            double s = 0.0;
            for (int64_t p = 0; p <= i; p++) s += tr[p];
            prev = s / (double)w;
        } else {
            prev = (prev * (double)(w - 1) + tr[i]) / (double)w;
        }
        lume_list_push_f(out, prev);
    }
    free(tr); free(hx); free(lx); free(cx);
    return out;
}

LumeList *lume_bi_obv(const LumeList *c, const LumeList *v)
{
    LumeList *out = lume_list_new();
    int64_t nc, nv;
    double *cx = bi_num_copy(c, &nc), *vx = bi_num_copy(v, &nv);
    if (!cx || !vx || nc != nv || nc < 2) { free(cx); free(vx); return out; }
    int64_t n = nc;
    double obv = 0.0;
    lume_list_push_f(out, obv);
    for (int64_t i = 1; i < n; i++) {
        double dd = cx[i] - cx[i - 1];
        if (dd > 0.0) obv += vx[i];
        else if (dd < 0.0) obv -= vx[i];
        lume_list_push_f(out, obv);
    }
    free(cx); free(vx);
    return out;
}
