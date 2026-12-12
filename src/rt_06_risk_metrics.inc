/* rt_06_risk_metrics.inc — §16b variance, quantiles, correlation, VaR/ES, Sharpe, drawdown
 *
 *  rt.c 的正文片段, 由 rt.c 按顺序 #include (单 TU: static 符号与
 *  include 顺序不变)。改这里等同于改 rt.c, build/rt.o 要重建 —— 见
 *  src/rt_parts.h 与 backend.c 的 backend_build_rt()。
 */


double lume_bi_variance(const LumeList *l)
{
    /* Sample variance (n-1 denominator), the convention quant work uses.
     * Welford's single-pass algorithm: the naive two-pass mean-then-sum
     * loses the low-order digits when the data rides on a large offset
     * (prices near 1e9 with ~1e-3 fluctuations), while the running-mean
     * form keeps the same result on ordinary data. */
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    return m2 / (double)(n - 1);
}

double lume_bi_stddev(const LumeList *l)
{
    double v = lume_bi_variance(l);
    return v == v ? sqrt(v) : NAN;
}

double lume_bi_median(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n == 0) { free(xs); return NAN; }
    qsort(xs, (size_t)n, sizeof(double), bi_quant_cmp_d);
    double med = (n % 2) ? xs[n / 2]
                         : 0.5 * (xs[n / 2 - 1] + xs[n / 2]);
    free(xs);
    return med;
}

double lume_bi_percentile(const LumeList *l, double p)
{
    /* p in [0,100]; linear interpolation between the bracketing order
     * statistics (the pandas default). */
    if (p < 0.0 || p > 100.0 || p != p) return NAN;
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n == 0) { free(xs); return NAN; }
    qsort(xs, (size_t)n, sizeof(double), bi_quant_cmp_d);
    double r = p / 100.0 * (double)(n - 1);
    int64_t lo = (int64_t)r;
    double frac = r - (double)lo;
    double v = lo + 1 < n
                   ? xs[lo] + frac * (xs[lo + 1] - xs[lo])
                   : xs[lo];
    free(xs);
    return v;
}

double lume_bi_covariance(const LumeList *x, const LumeList *y)
{
    /* Joint Welford (West form), the pairwise analogue of variance: stable
     * under large offsets, single pass. The interpreter twin in
     * builtins_math.c uses the identical recurrence so the three legs stay
     * byte-identical. */
    int64_t nx, ny;
    double *xs = bi_num_copy(x, &nx), *ys = bi_num_copy(y, &ny);
    if (!xs || !ys || nx < 2 || nx != ny) { free(xs); free(ys); return NAN; }
    double mx = 0.0, my = 0.0, c = 0.0;
    for (int64_t i = 0; i < nx; i++) {
        double dx = xs[i] - mx, dy = ys[i] - my;
        mx += dx / (double)(i + 1);
        my += dy / (double)(i + 1);
        c += dx * (ys[i] - my);
    }
    free(xs); free(ys);
    return c / (double)(nx - 1);
}

double lume_bi_correlation(const LumeList *x, const LumeList *y)
{
    /* sxy/sqrt(sxx*syy) via the same joint-Welford recurrence, so the
     * native leg matches the interpreter's independent computation
     * byte-for-byte (a covariance/stddev-based formulation would differ in
     * the last ulp from the sxx/syy form on some inputs). */
    int64_t nx, ny;
    double *xs = bi_num_copy(x, &nx), *ys = bi_num_copy(y, &ny);
    if (!xs || !ys || nx < 2 || nx != ny) { free(xs); free(ys); return NAN; }
    double mx = 0.0, my = 0.0, sxx = 0.0, sxy = 0.0, syy = 0.0;
    for (int64_t i = 0; i < nx; i++) {
        double dx = xs[i] - mx, dy = ys[i] - my;
        mx += dx / (double)(i + 1);
        my += dy / (double)(i + 1);
        sxx += dx * (xs[i] - mx);
        sxy += dx * (ys[i] - my);
        syy += dy * (ys[i] - my);
    }
    free(xs); free(ys);
    if (sxx == 0.0 || syy == 0.0) return NAN;
    return sxy / sqrt(sxx * syy);
}

/* Least-squares fit y = slope*x + intercept with r^2. A fresh map holds
 * the three doubles; NULL (never returned as NAN-carrying doubles) when
 * the data is degenerate. */
LumeMap *lume_bi_linreg(const LumeList *x, const LumeList *y)
{
    int64_t nx, ny;
    double *xs = bi_num_copy(x, &nx), *ys = bi_num_copy(y, &ny);
    if (!xs || !ys || nx < 2 || nx != ny) { free(xs); free(ys); return NULL; }
    /* Joint Welford for sxx/sxy/syy (West form): slope and r2 inherit the
     * same large-offset stability as variance/covariance. */
    double mx = 0.0, my = 0.0, sxx = 0.0, sxy = 0.0, syy = 0.0;
    for (int64_t i = 0; i < nx; i++) {
        double dx = xs[i] - mx, dy = ys[i] - my;
        mx += dx / (double)(i + 1);
        my += dy / (double)(i + 1);
        sxx += dx * (xs[i] - mx);
        sxy += dx * (ys[i] - my);
        syy += dy * (ys[i] - my);
    }
    free(xs); free(ys);
    if (sxx == 0.0) return NULL;
    double slope = sxy / sxx;
    double intercept = my - slope * mx;
    double r2 = (syy == 0.0) ? (sxy == 0.0 ? 1.0 : NAN) : sxy * sxy / (sxx * syy);
    LumeMap *m = lume_map_new();
    lume_map_put_f(m, "slope", slope);
    lume_map_put_f(m, "intercept", intercept);
    lume_map_put_f(m, "r2", r2);
    return m;
}

/* Percentage change vs the previous element, in percent (100x, the way a
 * financial return column is usually shown): out[i] = 100*(x[i+1]-x[i])/x[i].
 * A zero previous element answers NAN for that step (division by zero is
 * undefined, not 0). Returns a fresh list; n<2 gives an empty list. */
LumeList *lume_bi_pct_change(const LumeList *l)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return out; }
    for (int64_t i = 1; i < n; i++) {
        double prev = xs[i - 1];
        double pc = prev == 0.0 ? NAN : 100.0 * (xs[i] - prev) / prev;
        lume_list_push_f(out, pc);
    }
    free(xs);
    return out;
}

/* ------------------------------------------------------------------ */
/* Bootstrap / resampling family (2026-10-30): percentile-method CIs and
 * the bootstrap standard error, all on the deterministic PCG32 stream.
 * One replicate = n iid uniform draws over [0,n) pick indices (plain u,
 * one rng_next per position — the same convention as rand_multinomial),
 * the chosen elements form the resampled series, and the requested
 * statistic is evaluated on it. The n_iter replicates are collected,
 * sorted, and the alpha/2 and 1-alpha/2 quantiles answer [lo, hi] with
 * the pandas linear interpolation (lume_bi_percentile's rule). Invalid
 * parameters answer an empty list natively (NAN for se_mean); the
 * interpreter twin in builtins_math.c mirrors every step so the three
 * legs stay byte-identical. */

static double bi_bs_mean(const double *xs, int64_t n)
{
    double s = 0.0;
    for (int64_t i = 0; i < n; i++) s += xs[i];
    return s / (double)n;
}

static double bi_bs_stddev(const double *xs, int64_t n)
{
    /* Welford sample stddev (n-1), identical to lume_bi_variance. */
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    return sqrt(m2 / (double)(n - 1));
}

static double bi_bs_median(double *xs, int64_t n)
{
    /* Sorts in place: xs is a freshly-resampled temporary array, safe to
     * mutate. Same rule as lume_bi_median. */
    qsort(xs, (size_t)n, sizeof(double), bi_quant_cmp_d);
    return (n % 2) ? xs[n / 2] : 0.5 * (xs[n / 2 - 1] + xs[n / 2]);
}

/* One bootstrap replicate: n iid uniform draws over [0,n). The plain u
 * is < 1 (top-24 bits), so u*n < n and idx stays in [0, n-1]. */
static double *bi_resample(const double *xs, int64_t n)
{
    double *r = (double *)malloc((size_t)n * sizeof(double));
    if (!r) return NULL;
    for (int64_t j = 0; j < n; j++) {
        int64_t idx = (int64_t)((double)(rng_next() >> 8) *
                                0.000000059604644775390625 * (double)n);
        r[j] = xs[idx];
    }
    return r;
}

/* Linear interpolation on an already-sorted array (the pandas default,
 * the same rule as lume_bi_percentile). m >= 1. */
static double bi_percentile_sorted(const double *v, int64_t m, double p100)
{
    double r = p100 / 100.0 * (double)(m - 1);
    int64_t lo = (int64_t)r;
    double frac = r - (double)lo;
    return lo + 1 < m ? v[lo] + frac * (v[lo + 1] - v[lo]) : v[lo];
}

/* Bootstrap confidence interval by the percentile method. which: 0 mean,
 * 1 median, 2 sample stddev. */
static LumeList *bi_bootstrap_ci(const LumeList *l, double n_iter, double alpha,
                                 int which)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || !isfinite(n_iter) || n_iter < 1.0 ||
        !isfinite(alpha) || alpha <= 0.0 || alpha >= 1.0) { free(xs); return out; }
    int64_t it = (int64_t)n_iter;
    double *vals = (double *)malloc((size_t)it * sizeof(double));
    if (!vals) { free(xs); return out; }
    for (int64_t r = 0; r < it; r++) {
        double *bs = bi_resample(xs, n);
        if (!bs) { free(vals); free(xs); return out; }
        vals[r] = (which == 1) ? bi_bs_median(bs, n)
                 : (which == 2) ? bi_bs_stddev(bs, n)
                                : bi_bs_mean(bs, n);
        free(bs);
    }
    free(xs);
    qsort(vals, (size_t)it, sizeof(double), bi_quant_cmp_d);
    double lo = bi_percentile_sorted(vals, it, 50.0 * alpha);
    double hi = bi_percentile_sorted(vals, it, 100.0 - 50.0 * alpha);
    free(vals);
    lume_list_push_f(out, lo);
    lume_list_push_f(out, hi);
    return out;
}

LumeList *lume_bi_bootstrap_mean_ci(const LumeList *l, double n_iter, double alpha)
{
    return bi_bootstrap_ci(l, n_iter, alpha, 0);
}

LumeList *lume_bi_bootstrap_median_ci(const LumeList *l, double n_iter, double alpha)
{
    return bi_bootstrap_ci(l, n_iter, alpha, 1);
}

LumeList *lume_bi_bootstrap_stddev_ci(const LumeList *l, double n_iter, double alpha)
{
    return bi_bootstrap_ci(l, n_iter, alpha, 2);
}

double lume_bi_bootstrap_se_mean(const LumeList *l, double n_iter)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || !isfinite(n_iter) || n_iter < 1.0) { free(xs); return NAN; }
    int64_t it = (int64_t)n_iter;
    double *vals = (double *)malloc((size_t)it * sizeof(double));
    if (!vals) { free(xs); return NAN; }
    for (int64_t r = 0; r < it; r++) {
        double *bs = bi_resample(xs, n);
        if (!bs) { free(vals); free(xs); return NAN; }
        vals[r] = bi_bs_mean(bs, n);
        free(bs);
    }
    free(xs);
    /* Bootstrap standard error = sample stddev (n-1) of the replicate
     * means, the Efron convention used by quant work. */
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < it; i++) {
        double d = vals[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (vals[i] - m);
    }
    free(vals);
    if (it < 2) return NAN;
    return sqrt(m2 / (double)(it - 1));
}

/* ---- portfolio / risk metrics (2026-10-31) ----
 * Four deterministic metrics over a return series (no RNG, so they are
 * pure functions of the list). value_at_risk answers the negative of the
 * level-quantile (pandas linear interpolation, lume_bi_percentile's rule)
 * — a positive loss figure; expected_shortfall answers the negative of
 * the mean of every observation at or below that quantile (the tail
 * conditional expectation); sharpe_ratio is (mean - rf) over the sample
 * stddev (n-1, lume_bi_stddev's Welford); sortino_ratio is (mean - rf)
 * over the downside deviation sqrt(sum(min(0, x-rf)^2)/n). Zero
 * volatility / zero downside / non-finite inputs answer NAN. The
 * interpreter twins in builtins_math.c mirror every step. */

double lume_bi_value_at_risk(const LumeList *l, double level)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 1 || !isfinite(level) || level <= 0.0 || level >= 1.0) {
        free(xs); return NAN;
    }
    qsort(xs, (size_t)n, sizeof(double), bi_quant_cmp_d);
    double q = bi_percentile_sorted(xs, n, level * 100.0);
    free(xs);
    return -q;
}

double lume_bi_expected_shortfall(const LumeList *l, double level)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 1 || !isfinite(level) || level <= 0.0 || level >= 1.0) {
        free(xs); return NAN;
    }
    qsort(xs, (size_t)n, sizeof(double), bi_quant_cmp_d);
    double q = bi_percentile_sorted(xs, n, level * 100.0);
    double s = 0.0;
    int64_t k = 0;
    while (k < n && xs[k] <= q) { s += xs[k]; k++; }
    free(xs);
    if (k < 1) return NAN;
    return -(s / (double)k);
}

double lume_bi_sharpe_ratio(const LumeList *l, double rf)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || !isfinite(rf)) { free(xs); return NAN; }
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    double sd = sqrt(m2 / (double)(n - 1));
    if (!(sd > 0.0) || !isfinite(m)) return NAN;
    return (m - rf) / sd;
}

double lume_bi_sortino_ratio(const LumeList *l, double rf)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || !isfinite(rf)) { free(xs); return NAN; }
    double m = 0.0, dd = 0.0;
    for (int64_t i = 0; i < n; i++) {
        m += xs[i];
        double d = xs[i] - rf;
        if (d < 0.0) dd += d * d;
    }
    free(xs);
    m /= (double)n;
    double ds = sqrt(dd / (double)n);
    if (!(ds > 0.0) || !isfinite(m)) return NAN;
    return (m - rf) / ds;
}

/* Rolling-window portfolio evaluation (2026-11-02, #51): apply the #48
 * metrics to every window of a return series and return the series of
 * per-window results — the backtesting shape (windowed combination
 * assessment called out after sim_portfolio). Contract: window in
 * [2, len]; the first window-1 slots answer NAN (rolling preamble); each
 * window reuses the exact #48 formula, so zero-spread windows answer NAN
 * (a data property, not an error). Invalid window / non-finite rf /
 * level outside (0,1) answers an empty list (the interpreter errors). */
LumeList *lume_bi_rolling_sharpe(const LumeList *l, int64_t window, double rf)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || window < 2 || window > n || !isfinite(rf)) {
        free(xs); return lume_list_new();
    }
    LumeList *out = lume_list_new();
    for (int64_t i = 0; i < n; i++) {
        if (i < window - 1) { lume_list_push_f(out, NAN); continue; }
        double m = 0.0, m2 = 0.0;
        int64_t k = 0;
        for (int64_t j = i - window + 1; j <= i; j++, k++) {
            double d = xs[j] - m;
            m += d / (double)(k + 1);
            m2 += d * (xs[j] - m);
        }
        double sd = sqrt(m2 / (double)(window - 1));
        if (!(sd > 0.0) || !isfinite(m)) lume_list_push_f(out, NAN);
        else lume_list_push_f(out, (m - rf) / sd);
    }
    free(xs);
    return out;
}

LumeList *lume_bi_rolling_sortino(const LumeList *l, int64_t window, double rf)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || window < 2 || window > n || !isfinite(rf)) {
        free(xs); return lume_list_new();
    }
    LumeList *out = lume_list_new();
    for (int64_t i = 0; i < n; i++) {
        if (i < window - 1) { lume_list_push_f(out, NAN); continue; }
        double m = 0.0, dd = 0.0;
        for (int64_t j = i - window + 1; j <= i; j++) {
            m += xs[j];
            double d = xs[j] - rf;
            if (d < 0.0) dd += d * d;
        }
        m /= (double)window;
        double ds = sqrt(dd / (double)window);
        if (!(ds > 0.0) || !isfinite(m)) lume_list_push_f(out, NAN);
        else lume_list_push_f(out, (m - rf) / ds);
    }
    free(xs);
    return out;
}

LumeList *lume_bi_rolling_var(const LumeList *l, int64_t window, double level)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || window < 2 || window > n ||
        !isfinite(level) || level <= 0.0 || level >= 1.0) {
        free(xs); return lume_list_new();
    }
    double *win = (double *)malloc((size_t)window * sizeof(double));
    LumeList *out = lume_list_new();
    for (int64_t i = 0; i < n; i++) {
        if (i < window - 1) { lume_list_push_f(out, NAN); continue; }
        for (int64_t j = 0; j < window; j++) win[j] = xs[i - window + 1 + j];
        qsort(win, (size_t)window, sizeof(double), bi_quant_cmp_d);
        double q = bi_percentile_sorted(win, window, level * 100.0);
        lume_list_push_f(out, -q);
    }
    free(win);
    free(xs);
    return out;
}

LumeList *lume_bi_rolling_cvar(const LumeList *l, int64_t window, double level)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || window < 2 || window > n ||
        !isfinite(level) || level <= 0.0 || level >= 1.0) {
        free(xs); return lume_list_new();
    }
    double *win = (double *)malloc((size_t)window * sizeof(double));
    LumeList *out = lume_list_new();
    for (int64_t i = 0; i < n; i++) {
        if (i < window - 1) { lume_list_push_f(out, NAN); continue; }
        for (int64_t j = 0; j < window; j++) win[j] = xs[i - window + 1 + j];
        qsort(win, (size_t)window, sizeof(double), bi_quant_cmp_d);
        double q = bi_percentile_sorted(win, window, level * 100.0);
        double s = 0.0; int64_t k = 0;
        while (k < window && win[k] <= q) { s += win[k]; k++; }
        if (k < 1) lume_list_push_f(out, NAN);
        else lume_list_push_f(out, -(s / (double)k));
    }
    free(win);
    free(xs);
    return out;
}

/* ---- technical indicators (2026-11-02, #52) — the signal layer on the
 * #33 rolling / #48 risk family. Deterministic (no RNG). */

/* rsi(prices, window): Wilder's Relative Strength Index. Needs window+1
 * prices — the first window rows answer NAN (w deltas feed the first RSI
 * at row w); after the initial simple average, gains/losses smooth with
 * Wilder's alpha = 1/w. avgLoss == 0 answers 100 (no losing periods); an
 * all-flat series answers 50 (neutral). Invalid window answers an empty
 * list (the interpreter errors). */
LumeList *lume_bi_rsi(const LumeList *l, int64_t window)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || window < 1 || window > n - 1) {
        free(xs); return lume_list_new();
    }
    LumeList *out = lume_list_new();
    double avg_gain = 0.0, avg_loss = 0.0;
    for (int64_t i = 0; i < n; i++) {
        if (i < window) { lume_list_push_f(out, NAN); continue; }
        double ch = xs[i] - xs[i - 1];
        double gain = ch > 0.0 ? ch : 0.0;
        double loss = ch < 0.0 ? -ch : 0.0;
        if (i == window) {
            double sg = 0.0, sl = 0.0;
            for (int64_t j = 1; j <= window; j++) {
                double d = xs[j] - xs[j - 1];
                if (d > 0.0) sg += d; else sl += -d;
            }
            avg_gain = sg / (double)window;
            avg_loss = sl / (double)window;
        } else {
            avg_gain = (avg_gain * (window - 1) + gain) / (double)window;
            avg_loss = (avg_loss * (window - 1) + loss) / (double)window;
        }
        if (!(avg_loss > 0.0)) {
            lume_list_push_f(out, avg_gain > 0.0 ? 100.0 : 50.0);
        } else {
            lume_list_push_f(out, 100.0 - 100.0 / (1.0 + avg_gain / avg_loss));
        }
    }
    free(xs);
    return out;
}

/* Shared EMA pass used by macd (and reusable): returns a fresh float list
 * with alpha = 2/(n+1), seeded at row 0 (no leading NANs — the same
 * recurrence as ewma). */
static LumeList *bi_ema(const LumeList *l, int64_t period)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 1 || period < 1) { free(xs); return NULL; }
    double a = 2.0 / (double)(period + 1);
    LumeList *out = lume_list_new();
    double e = xs[0];
    lume_list_push_f(out, e);
    for (int64_t i = 1; i < n; i++) {
        e = a * xs[i] + (1.0 - a) * e;
        lume_list_push_f(out, e);
    }
    free(xs);
    return out;
}

/* macd(prices, fast, slow, signal) -> {macd, signal, hist}: the MACD line
 * is EMA(fast) - EMA(slow); the signal line is EMA(signal) over the MACD
 * line; hist = macd - signal. All three columns are full-length float
 * lists (EMA starts at row 0). periods >= 1; a NULL answer means an
 * invalid period / list (the interpreter errors). */
LumeMap *lume_bi_macd(const LumeList *l, int64_t fast, int64_t slow, int64_t signal)
{
    if (!l || l->len < 1 || fast < 1 || slow < 1 || signal < 1) return NULL;
    LumeList *ef = bi_ema(l, fast);
    if (!ef) return NULL;
    LumeList *es = bi_ema(l, slow);
    if (!es) return NULL;
    LumeList *macd = lume_list_new();
    int64_t n = l->len;
    for (int64_t i = 0; i < n; i++) {
        double m = lume_list_at_f(ef, i) - lume_list_at_f(es, i);
        lume_list_push_f(macd, m);
    }
    /* signal over the macd line */
    int64_t sgn = 0; double *ms = bi_num_copy(macd, &sgn);
    if (!ms) { return NULL; }
    double a = 2.0 / (double)(signal + 1);
    LumeList *sig = lume_list_new();
    double e = ms[0];
    lume_list_push_f(sig, e);
    for (int64_t i = 1; i < sgn; i++) {
        e = a * ms[i] + (1.0 - a) * e;
        lume_list_push_f(sig, e);
    }
    free(ms);
    LumeList *hist = lume_list_new();
    for (int64_t i = 0; i < n; i++) {
        lume_list_push_f(hist, lume_list_at_f(macd, i) - lume_list_at_f(sig, i));
    }
    LumeMap *m = lume_map_new();
    lume_map_put_obj(m, "macd", macd);
    lume_map_put_obj(m, "signal", sig);
    lume_map_put_obj(m, "hist", hist);
    return m;
}

/* bollinger(prices, window, k) -> {mid, upper, lower}: mid is the rolling
 * mean, upper/lower = mid ± k * rolling stddev — the same window-1 leading
 * NANs as rolling_mean/stddev; zero-spread windows collapse the band to
 * mid (legal, not NAN). Invalid window / k answers NULL. */
LumeMap *lume_bi_bollinger(const LumeList *l, int64_t window, double k)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || window < 2 || window > n || !isfinite(k)) {
        free(xs); return NULL;
    }
    LumeList *mid = lume_list_new();
    LumeList *up = lume_list_new();
    LumeList *lo = lume_list_new();
    for (int64_t i = 0; i < n; i++) {
        if (i < window - 1) {
            lume_list_push_f(mid, NAN);
            lume_list_push_f(up, NAN);
            lume_list_push_f(lo, NAN);
            continue;
        }
        double m = 0.0, m2 = 0.0;
        int64_t kk = 0;
        for (int64_t j = i - window + 1; j <= i; j++, kk++) {
            double d = xs[j] - m;
            m += d / (double)(kk + 1);
            m2 += d * (xs[j] - m);
        }
        /* Welford's m has converged to the window mean at loop end. */
        double sd = sqrt(m2 / (double)(window - 1));
        lume_list_push_f(mid, m);
        lume_list_push_f(up, m + k * sd);
        lume_list_push_f(lo, m - k * sd);
    }
    free(xs);
    LumeMap *map = lume_map_new();
    lume_map_put_obj(map, "mid", mid);
    lume_map_put_obj(map, "upper", up);
    lume_map_put_obj(map, "lower", lo);
    return map;
}

/* Max drawdown of a price series, as a positive percentage: the largest
 * peak-to-trough drop, 0 for a monotonically rising series, NAN for n<2. */
double lume_bi_max_drawdown(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double peak = xs[0], mdd = 0.0;
    for (int64_t i = 1; i < n; i++) {
        if (xs[i] > peak) peak = xs[i];
        double dd = peak > 0.0 ? 100.0 * (peak - xs[i]) / peak : 0.0;
        if (dd > mdd) mdd = dd;
    }
    free(xs);
    return mdd;
}

/* CAPM-style attribution against a benchmark: beta = cov(r,b)/var(b)
 * (sample, joint-Welford recurrence twin of lume_bi_covariance) and
 * alpha = mean_r - rf - beta*(mean_b - rf), per-period (no annualization,
 * matching sharpe_ratio/sortino_ratio). A zero-variance benchmark answers
 * NAN for both fields — a data property, mirroring the #48 zero-spread
 * rule, not an error. A fresh map holds {alpha, beta}; NULL when the shape
 * is invalid (unequal lengths, n<2, non-finite rf), following linreg. */
LumeMap *lume_bi_alpha_beta(const LumeList *r, const LumeList *b, double rf)
{
    int64_t nr, nb;
    double *rs = bi_num_copy(r, &nr), *bs = bi_num_copy(b, &nb);
    if (!rs || !bs || nr < 2 || nr != nb || !isfinite(rf)) {
        free(rs); free(bs); return NULL;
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
    double beta = NAN, alpha = NAN;
    if (sxx != 0.0) {
        beta = sxy / sxx;
        alpha = (mr - rf) - beta * (mb - rf);
    }
    LumeMap *m = lume_map_new();
    lume_map_put_f(m, "alpha", alpha);
    lume_map_put_f(m, "beta", beta);
    return m;
}

/* Information ratio vs a benchmark: (mean_r - mean_b)/std(r-b), sample
 * stddev (n-1, Welford — the #48 sharpe_ratio twin). A zero tracking
 * error answers NAN (data property). NAN for unequal lengths or n<2. */
double lume_bi_information_ratio(const LumeList *r, const LumeList *b)
{
    int64_t nr, nb;
    double *rs = bi_num_copy(r, &nr), *bs = bi_num_copy(b, &nb);
    if (!rs || !bs || nr < 2 || nr != nb) { free(rs); free(bs); return NAN; }
    double md = 0.0, sd = 0.0;
    for (int64_t i = 0; i < nr; i++) {
        double d = (rs[i] - bs[i]) - md;
        md += d / (double)(i + 1);
        sd += d * ((rs[i] - bs[i]) - md);
    }
    double mean_diff = md;
    double std_diff = sqrt(sd / (double)(nr - 1));
    free(rs); free(bs);
    if (std_diff == 0.0) return NAN;
    return mean_diff / std_diff;
}
