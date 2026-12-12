/* builtins_math_quant_risk.inc — 量化内建：风险与风险调整收益：VaR / ES / 夏普 / 索提诺 / 组合模拟 / 滚动风险
 *
 *  builtins_math_quant.inc 的片段, 由它按顺序 #include (单 TU: static 与
 *  注册表不变)。改这里等同于改 builtins_math_quant.inc, build/builtins_math.o
 *  要重建 —— 见 Makefile 的 MATH_INCS。
 */

static void native_value_at_risk(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double level;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &level)) return;
    if (!isfinite(level) || level <= 0.0 || level >= 1.0) {
        vm_set_error(vm, "value_at_risk() needs level in (0,1)"); return;
    }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    if (n < 1) { free(xs); vm_set_error(vm, "value_at_risk() needs a non-empty list"); return; }
    qsort(xs, (size_t)n, sizeof(double), cmp_d);
    double q = boot_pctl_sorted(xs, n, level * 100.0);
    free(xs);
    *out = val_num(-q);
}

static void native_expected_shortfall(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double level;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &level)) return;
    if (!isfinite(level) || level <= 0.0 || level >= 1.0) {
        vm_set_error(vm, "expected_shortfall() needs level in (0,1)"); return;
    }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    if (n < 1) { free(xs); vm_set_error(vm, "expected_shortfall() needs a non-empty list"); return; }
    qsort(xs, (size_t)n, sizeof(double), cmp_d);
    double q = boot_pctl_sorted(xs, n, level * 100.0);
    double s = 0.0; int64_t k = 0;
    while (k < n && xs[k] <= q) { s += xs[k]; k++; }
    free(xs);
    if (k < 1) { vm_set_error(vm, "expected_shortfall() has no tail observations"); return; }
    *out = val_num(-(s / (double)k));
}

static void native_sharpe_ratio(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double rf;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &rf)) return;
    if (!isfinite(rf)) { vm_set_error(vm, "sharpe_ratio() needs a finite risk-free rate"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    if (n < 2) { free(xs); vm_set_error(vm, "sharpe_ratio() needs at least two observations"); return; }
    double m = 0.0, m2 = 0.0;
    for (int i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    double sd = sqrt(m2 / (double)(n - 1));
    /* zero or non-finite volatility is a data property, not a parameter
     * error: answer NAN like the native backends (fuzz series with no
     * spread) instead of aborting the run. */
    if (!(sd > 0.0) || !isfinite(m)) { *out = val_num(NAN); return; }
    *out = val_num((m - rf) / sd);
}

static void native_sortino_ratio(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double rf;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &rf)) return;
    if (!isfinite(rf)) { vm_set_error(vm, "sortino_ratio() needs a finite risk-free rate"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    if (n < 2) { free(xs); vm_set_error(vm, "sortino_ratio() needs at least two observations"); return; }
    double m = 0.0, dd = 0.0;
    for (int i = 0; i < n; i++) {
        m += xs[i];
        double d = xs[i] - rf;
        if (d < 0.0) dd += d * d;
    }
    free(xs);
    m /= (double)n;
    double ds = sqrt(dd / (double)n);
    /* zero downside deviation (a series with no observations below rf) is
     * a data property, not a parameter error: answer NAN like the native
     * backends instead of aborting the run. */
    if (!(ds > 0.0) || !isfinite(m)) { *out = val_num(NAN); return; }
    *out = val_num((m - rf) / ds);
}

/* ---- portfolio layer (2026-11-01) ----
 * Mirrors rt.c lume_bi_sim_portfolio step for step: paths is a list of
 * equal-length strictly-positive finite price paths (each a list, length
 * >= 2), weights is a list of finite numbers, one per path (the sum is
 * not normalised); the answer is the portfolio-return series
 * r_t = sum_i w_i * (p_{i,t} / p_{i,t-1} - 1) as a fresh float list,
 * ready to feed the #48 risk metrics. Invalid shapes error here, empty
 * list natively. */
static ObjList *interp_list_at_list(Value v)
{
    if (!IS_OBJ(v)) return NULL;
    Obj *o = AS_OBJ(v);
    if (o->type != OBJ_LIST) return NULL;
    return &o->as.list;
}

static void native_sim_portfolio(VM *vm, int argc, Value *args, Value *out) {
    ObjList *P, *W;
    if (argc < 2 || !arg_list(vm, args[0], &P) || !arg_list(vm, args[1], &W)) return;
    if (P->count < 1 || W->count != P->count) {
        vm_set_error(vm, "sim_portfolio() needs equal-length paths and weights");
        return;
    }
    int m = P->count, n = -1;
    for (int i = 0; i < m; i++) {
        ObjList *p = interp_list_at_list(P->items[i]);
        if (!p || p->count < 2) {
            vm_set_error(vm, "sim_portfolio() paths must be lists of at least two prices");
            return;
        }
        if (n < 0) n = p->count;
        else if (p->count != n) {
            vm_set_error(vm, "sim_portfolio() paths must be equal length");
            return;
        }
        for (int j = 0; j < n; j++) {
            double v = AS_NUM(p->items[j]);
            if (!isfinite(v) || v <= 0.0) {
                vm_set_error(vm, "sim_portfolio() prices must be finite and positive");
                return;
            }
        }
    }
    for (int i = 0; i < m; i++) {
        double w = AS_NUM(W->items[i]);
        if (!isfinite(w)) {
            vm_set_error(vm, "sim_portfolio() weights must be finite");
            return;
        }
    }
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    for (int t = 1; t < n; t++) {
        double r = 0.0;
        for (int i = 0; i < m; i++) {
            ObjList *p = interp_list_at_list(P->items[i]);
            double prev = AS_NUM(p->items[t - 1]);
            double cur = AS_NUM(p->items[t]);
            r += AS_NUM(W->items[i]) * (cur / prev - 1.0);
        }
        list_push(vm, res, val_num(r));
    }
    vm_pop(vm);
    *out = val_obj(res);
}

/* ---- rolling window portfolio evaluation (2026-11-02, #51) ----
 * Mirrors rt.c lume_bi_rolling_* step for step: every window of the
 * return series gets the #48 metric, the first window-1 slots answer
 * NAN, and zero-spread windows answer NAN (a data property — same as
 * the whole-series metrics). Invalid window / non-finite scalar errors
 * here, empty list natively. */
static void native_rolling_sharpe(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double rf, wd;
    if (argc < 3 || !arg_list(vm, args[0], &L) ||
        !arg_num(vm, args[1], &wd) || !arg_num(vm, args[2], &rf)) return;
    int64_t window = (int64_t)wd;
    if (!isfinite(rf)) { vm_set_error(vm, "rolling_sharpe() needs a finite risk-free rate"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    if (n < 2 || window < 2 || window > n) {
        free(xs);
        vm_set_error(vm, "rolling_sharpe() needs window in [2, len]");
        return;
    }
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    for (int i = 0; i < n; i++) {
        if (i < window - 1) { list_push(vm, res, val_num(NAN)); continue; }
        double m = 0.0, m2 = 0.0;
        int k = 0;
        for (int64_t j = i - window + 1; j <= i; j++, k++) {
            double d = xs[j] - m;
            m += d / (double)(k + 1);
            m2 += d * (xs[j] - m);
        }
        double sd = sqrt(m2 / (double)(window - 1));
        if (!(sd > 0.0) || !isfinite(m)) list_push(vm, res, val_num(NAN));
        else list_push(vm, res, val_num((m - rf) / sd));
    }
    free(xs);
    vm_pop(vm);
    *out = val_obj(res);
}

static void native_rolling_sortino(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double rf, wd;
    if (argc < 3 || !arg_list(vm, args[0], &L) ||
        !arg_num(vm, args[1], &wd) || !arg_num(vm, args[2], &rf)) return;
    int64_t window = (int64_t)wd;
    if (!isfinite(rf)) { vm_set_error(vm, "rolling_sortino() needs a finite risk-free rate"); return; }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    if (n < 2 || window < 2 || window > n) {
        free(xs);
        vm_set_error(vm, "rolling_sortino() needs window in [2, len]");
        return;
    }
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    for (int i = 0; i < n; i++) {
        if (i < window - 1) { list_push(vm, res, val_num(NAN)); continue; }
        double m = 0.0, dd = 0.0;
        for (int64_t j = i - window + 1; j <= i; j++) {
            m += xs[j];
            double d = xs[j] - rf;
            if (d < 0.0) dd += d * d;
        }
        m /= (double)window;
        double ds = sqrt(dd / (double)window);
        if (!(ds > 0.0) || !isfinite(m)) list_push(vm, res, val_num(NAN));
        else list_push(vm, res, val_num((m - rf) / ds));
    }
    free(xs);
    vm_pop(vm);
    *out = val_obj(res);
}

static void native_rolling_var(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double level, wd;
    if (argc < 3 || !arg_list(vm, args[0], &L) ||
        !arg_num(vm, args[1], &wd) || !arg_num(vm, args[2], &level)) return;
    int64_t window = (int64_t)wd;
    if (!isfinite(level) || level <= 0.0 || level >= 1.0) {
        vm_set_error(vm, "rolling_var() needs level in (0, 1)");
        return;
    }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    if (n < 2 || window < 2 || window > n) {
        free(xs);
        vm_set_error(vm, "rolling_var() needs window in [2, len]");
        return;
    }
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    double *win = (double *)malloc((size_t)window * sizeof(double));
    if (!win) { free(xs); vm_set_error(vm, "rolling_var(): out of memory"); return; }
    for (int i = 0; i < n; i++) {
        if (i < window - 1) { list_push(vm, res, val_num(NAN)); continue; }
        for (int64_t j = 0; j < window; j++) win[j] = xs[i - window + 1 + j];
        qsort(win, (size_t)window, sizeof(double), cmp_d);
        double q = boot_pctl_sorted(win, window, level * 100.0);
        list_push(vm, res, val_num(-q));
    }
    free(win);
    free(xs);
    vm_pop(vm);
    *out = val_obj(res);
}

static void native_rolling_cvar(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double level, wd;
    if (argc < 3 || !arg_list(vm, args[0], &L) ||
        !arg_num(vm, args[1], &wd) || !arg_num(vm, args[2], &level)) return;
    int64_t window = (int64_t)wd;
    if (!isfinite(level) || level <= 0.0 || level >= 1.0) {
        vm_set_error(vm, "rolling_cvar() needs level in (0, 1)");
        return;
    }
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (!xs) return;
    if (n < 2 || window < 2 || window > n) {
        free(xs);
        vm_set_error(vm, "rolling_cvar() needs window in [2, len]");
        return;
    }
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    double *win = (double *)malloc((size_t)window * sizeof(double));
    if (!win) { free(xs); vm_set_error(vm, "rolling_cvar(): out of memory"); return; }
    for (int i = 0; i < n; i++) {
        if (i < window - 1) { list_push(vm, res, val_num(NAN)); continue; }
        for (int64_t j = 0; j < window; j++) win[j] = xs[i - window + 1 + j];
        qsort(win, (size_t)window, sizeof(double), cmp_d);
        double q = boot_pctl_sorted(win, window, level * 100.0);
        double s = 0.0; int64_t k = 0;
        while (k < window && win[k] <= q) { s += win[k]; k++; }
        if (k < 1) list_push(vm, res, val_num(NAN));
        else list_push(vm, res, val_num(-(s / (double)k)));
    }
    free(win);
    free(xs);
    vm_pop(vm);
    *out = val_obj(res);
}

/* ---- technical indicators (2026-11-02, #52) — interpreter twins of the
 * rt.c lume_bi_* signal layer. Deterministic (no RNG). */
