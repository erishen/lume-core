/* builtins_math_quant_ratio.inc — 量化内建：年化收益与风险、下行风险、凯利与交易统计、偏度峰度
 *
 *  builtins_math_quant.inc 的片段, 由它按顺序 #include (单 TU: static 与
 *  注册表不变)。改这里等同于改 builtins_math_quant.inc, build/builtins_math.o
 *  要重建 —— 见 Makefile 的 MATH_INCS。
 */

static void native_annualized_return(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 2) { vm_set_error(vm, "annualized_return() needs >= 2 prices"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    for (int i = 0; i < n; i++) {
        if (!(xs[i] > 0.0)) { free(xs); *out = val_num(NAN); return; }
    }
    /* 2026-12-19: 名字里的 annualized 现在名副其实——按每年 252 个交易日折算
     * 的 CAGR，与 annualized_volatility 的 sqrt(252) 同口径。旧的“单步几何
     * 收益”语义保留为 geometric_return()。 */
    double r = pow(xs[n - 1] / xs[0], 252.0 / (double)(n - 1)) - 1.0;
    free(xs);
    *out = val_num(r);
}

static void native_geometric_return(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 2) { vm_set_error(vm, "geometric_return() needs >= 2 prices"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    for (int i = 0; i < n; i++) {
        if (!(xs[i] > 0.0)) { free(xs); *out = val_num(NAN); return; }
    }
    double r = pow(xs[n - 1] / xs[0], 1.0 / (double)(n - 1)) - 1.0;
    free(xs);
    *out = val_num(r);
}

static void native_annualized_volatility(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 2) { vm_set_error(vm, "annualized_volatility() needs >= 2 returns"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double m = 0.0, m2 = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    *out = val_num(sqrt(m2 / (double)(n - 1)) * BI_ANNUAL_SCALE_I);
}

static void native_sharpe_annualized(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double rf;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &rf)) return;
    if (L->count < 2) { vm_set_error(vm, "sharpe_annualized() needs >= 2 returns"); return; }
    if (!isfinite(rf)) { vm_set_error(vm, "sharpe_annualized(): rf must be finite"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double m = 0.0, m2 = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    double sd = sqrt(m2 / (double)(n - 1));
    if (!(sd > 0.0) || !isfinite(m)) { *out = val_num(NAN); return; }
    *out = val_num(((m - rf) / sd) * BI_ANNUAL_SCALE_I);
}

static void native_cumulative_return(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 2) { vm_set_error(vm, "cumulative_return() needs >= 2 prices"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    if (!(xs[0] > 0.0) || !(xs[n - 1] > 0.0)) {
        free(xs); *out = val_num(NAN); return;
    }
    double r = xs[n - 1] / xs[0] - 1.0;
    free(xs);
    *out = val_num(r);
}

/* Volatility & risk derivatives (#57): mirror rt.c — mean-based
 * lower-part moments, the normal-model VaR and the Kelly fraction. */
static void native_semivariance(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 2) { vm_set_error(vm, "semivariance() needs >= 2 returns"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double m = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
    }
    double sv = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - m;
        if (d < 0.0) sv += d * d;
    }
    free(xs);
    *out = val_num(sv / (double)n);
}

static void native_downside_deviation(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double t;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &t)) return;
    if (L->count < 2) { vm_set_error(vm, "downside_deviation() needs >= 2 returns"); return; }
    if (!isfinite(t)) { vm_set_error(vm, "downside_deviation(): threshold must be finite"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double dd = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - t;
        if (d < 0.0) dd += d * d;
    }
    free(xs);
    *out = val_num(sqrt(dd / (double)n));
}

static void native_param_var(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double level;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &level)) return;
    if (L->count < 2) { vm_set_error(vm, "param_var() needs >= 2 returns"); return; }
    if (!(level > 0.0) || !(level < 1.0)) {
        vm_set_error(vm, "param_var(): level must be in (0, 1)"); return;
    }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double m = 0.0, m2 = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    double sd = sqrt(m2 / (double)(n - 1));
    double z = bi_norminv(level);
    *out = val_num(-(m + z * sd));
}

static void native_kelly_fraction(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 2) { vm_set_error(vm, "kelly_fraction() needs >= 2 returns"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double m = 0.0, m2 = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    double var = m2 / (double)(n - 1);
    if (!(var > 0.0)) { *out = val_num(NAN); return; }
    *out = val_num(m / var);
}

/* Trading statistics (#58): mirror rt.c — backtest-quality layer with
 * the same zero-loss-side NAN / zero-streak 0 data properties. */
static void native_profit_factor(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 2) { vm_set_error(vm, "profit_factor() needs >= 2 returns"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double w = 0.0, lo = 0.0;
    for (int i = 0; i < n; i++) {
        if (xs[i] > 0.0) w += xs[i]; else lo += -xs[i];
    }
    free(xs);
    *out = val_num(lo == 0.0 ? NAN : w / lo);
}

static void native_win_rate(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 2) { vm_set_error(vm, "win_rate() needs >= 2 returns"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    int64_t w = 0;
    for (int i = 0; i < n; i++) {
        if (xs[i] > 0.0) w++;
    }
    free(xs);
    *out = val_num((double)w / (double)n);
}

static void native_avg_win(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 2) { vm_set_error(vm, "avg_win() needs >= 2 returns"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double w = 0.0; int64_t c = 0;
    for (int i = 0; i < n; i++) {
        if (xs[i] > 0.0) { w += xs[i]; c++; }
    }
    free(xs);
    *out = val_num(c == 0 ? NAN : w / (double)c);
}

static void native_avg_loss(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 2) { vm_set_error(vm, "avg_loss() needs >= 2 returns"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double lo = 0.0; int64_t c = 0;
    for (int i = 0; i < n; i++) {
        if (xs[i] < 0.0) { lo += xs[i]; c++; }
    }
    free(xs);
    *out = val_num(c == 0 ? NAN : lo / (double)c);
}

static void native_max_consecutive_losses(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 2) { vm_set_error(vm, "max_consecutive_losses() needs >= 2 returns"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    int64_t run = 0, best = 0;
    for (int i = 0; i < n; i++) {
        if (xs[i] < 0.0) { run++; if (run > best) best = run; }
        else run = 0;
    }
    free(xs);
    *out = val_num((double)best);
}

static void native_skew(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 3) { vm_set_error(vm, "skew() needs >= 3 elements"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double m = 0.0;
    for (int i = 0; i < n; i++) m += xs[i];
    m /= (double)n;
    double t1 = 0.0, t2 = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - m;
        t1 += d * d * d;
        t2 += d * d;
    }
    free(xs);
    if (t2 == 0.0) { vm_set_error(vm, "skew(): series is constant"); return; }
    /* 调整后 Fisher-Pearson 偏度 G1 = sqrt(n(n-1))/(n-2) * g1，g1 = m3/m2^1.5。
     * 原来写的是 g1 * n/((n-1)(n-2))，少了 sqrt(n) 的换算，结果随 n 漂移且与
     * pandas / R(e1071 type=2) 对不上（n=5 时 0.212，正确 1.697）。 */
    double g = t1 / (t2 * sqrt(t2));
    *out = val_num(g * (double)n * sqrt((double)(n - 1)) / (double)(n - 2));
}

static void native_kurtosis(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L;
    if (argc < 1 || !arg_list(vm, args[0], &L)) return;
    if (L->count < 4) { vm_set_error(vm, "kurtosis() needs >= 4 elements"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    double m = 0.0;
    for (int i = 0; i < n; i++) m += xs[i];
    m /= (double)n;
    double t1 = 0.0, t2 = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - m;
        double d2 = d * d;
        t1 += d2 * d2;
        t2 += d2;
    }
    free(xs);
    if (t2 == 0.0) { vm_set_error(vm, "kurtosis(): series is constant"); return; }
    /* 无偏超额峰度 G2 = n(n+1)/((n-1)(n-2)(n-3)) * sum(d^4)/s^4 - 3(n-1)^2/...，
     * s^2 = sum(d^2)/(n-1)，故 sum(d^4)/s^4 = t1*(n-1)^2/t2^2。原式漏了 (n-1)^2，
     * 均匀序列 1..6 曾算出 -6.048，正确值 -1.2。 */
    double k = (double)n * ((double)n + 1.0) * (double)(n - 1) * t1
               / ((double)(n - 2) * (double)(n - 3) * t2 * t2)
               - 3.0 * (double)(n - 1) * (double)(n - 1)
                   / ((double)(n - 2) * (double)(n - 3));
    *out = val_num(k);
}
