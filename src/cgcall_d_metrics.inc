/* cgcall_d_metrics.inc — statistics, risk and performance metrics
 *
 *  codegen_call.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_call.c, build/codegen_call.o 要重建 —— 见
 *  Makefile 的 CG_CALL_INCS。
 */

static Val cg_bi_metrics(CG *g, Node *n)
{
    /* 以下分支逐字取自原 cg_builtin 的 if 链; 各族名字不相交。 */
    const char *bname = n->as.call.callee->as.var.name;
    int argc = n->as.call.argc;

    /* Bootstrap family (2026-10-30): list + scalars. The three CI builtins
     * take (list, n_iter, alpha) — the list passes as i8*, the scalars widen
     * through lume_bi_float — and answer a fresh two-element float list;
     * bootstrap_se_mean takes (list, n_iter) and answers a double. */
    if (strcmp(bname, "bootstrap_mean_ci") == 0 ||
        strcmp(bname, "bootstrap_median_ci") == 0 ||
        strcmp(bname, "bootstrap_stddev_ci") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: %s() takes (list, n_iter, alpha)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        }
        const char *fn = strcmp(bname, "bootstrap_mean_ci") == 0
                             ? "lume_bi_bootstrap_mean_ci"
                         : strcmp(bname, "bootstrap_median_ci") == 0
                             ? "lume_bi_bootstrap_median_ci"
                             : "lume_bi_bootstrap_stddev_ci";
        Val scal[2];
        for (int i = 0; i < 2; i++) {
            scal[i] = cg_expr(g, n->as.call.args[i + 1]);
            if (!scal[i].v || !scal[i].ty ||
                (scal[i].ty->kind != TY_INT && scal[i].ty->kind != TY_FLOAT)) {
                free(a.v); free(scal[0].v);
                if (i == 1) free(scal[1].v);
                ERRV(g, "line %zu: %s() needs numbers for n_iter/alpha", n->line, bname);
            }
            if (scal[i].ty->kind == TY_INT) {
                char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                      "call double @lume_bi_float(i64 %s)", scal[i].v);
                free(scal[i].v);
                scal[i].v = w;
            }
        }
        char *t = emit_instrf(g, type_list(type_prim(TY_FLOAT)),
                              "call i8* @%s(i8* %s, double %s, double %s)",
                              fn, a.v, scal[0].v, scal[1].v);
        free(a.v); free(scal[0].v); free(scal[1].v);
        return val_take(type_list(type_prim(TY_FLOAT)), t);
    }
    if (strcmp(bname, "bootstrap_se_mean") == 0 || strcmp(bname, "value_at_risk") == 0 ||
        strcmp(bname, "expected_shortfall") == 0 || strcmp(bname, "sharpe_ratio") == 0 ||
        strcmp(bname, "sortino_ratio") == 0 || strcmp(bname, "sharpe_annualized") == 0 ||
        strcmp(bname, "downside_deviation") == 0 || strcmp(bname, "param_var") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes (list, number)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        }
        Val ni = cg_expr(g, n->as.call.args[1]);
        if (!ni.v || !ni.ty || (ni.ty->kind != TY_INT && ni.ty->kind != TY_FLOAT)) {
            free(a.v); free(ni.v);
            ERRV(g, "line %zu: %s() needs a number for its second argument", n->line, bname);
        }
        if (ni.ty->kind == TY_INT) {
            char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                  "call double @lume_bi_float(i64 %s)", ni.v);
            free(ni.v);
            ni.v = w;
        }
        const char *fn = "lume_bi_bootstrap_se_mean";
        if (strcmp(bname, "value_at_risk") == 0) fn = "lume_bi_value_at_risk";
        else if (strcmp(bname, "expected_shortfall") == 0) fn = "lume_bi_expected_shortfall";
        else if (strcmp(bname, "sharpe_ratio") == 0) fn = "lume_bi_sharpe_ratio";
        else if (strcmp(bname, "sortino_ratio") == 0) fn = "lume_bi_sortino_ratio";
        else if (strcmp(bname, "sharpe_annualized") == 0) fn = "lume_bi_sharpe_annualized";
        else if (strcmp(bname, "downside_deviation") == 0) fn = "lume_bi_downside_deviation";
        else if (strcmp(bname, "param_var") == 0) fn = "lume_bi_param_var";
        char *t = emit_instrf(g, type_prim(TY_FLOAT),
                              "call double @%s(i8* %s, double %s)",
                              fn, a.v, ni.v);
        free(a.v); free(ni.v);
        return val_take(type_prim(TY_FLOAT), t);
    }
    /* Black-Scholes pricing family (2026-10-28): five doubles in, one
     * double out — prices, deltas, gamma and vega. */
    if (strcmp(bname, "bs_call") == 0 || strcmp(bname, "bs_put") == 0 ||
        strcmp(bname, "bs_delta_call") == 0 || strcmp(bname, "bs_delta_put") == 0 ||
        strcmp(bname, "bs_gamma") == 0 || strcmp(bname, "bs_vega") == 0) {
        if (argc != 5)
            ERRV(g, "line %zu: %s() takes (S, K, r, sigma, T)", n->line, bname);
        Val a0 = cg_expr(g, n->as.call.args[0]);
        Val a1 = cg_expr(g, n->as.call.args[1]);
        Val a2 = cg_expr(g, n->as.call.args[2]);
        Val a3 = cg_expr(g, n->as.call.args[3]);
        Val a4 = cg_expr(g, n->as.call.args[4]);
        if (!a0.v || !a0.ty || (a0.ty->kind != TY_INT && a0.ty->kind != TY_FLOAT) ||
            !a1.v || !a1.ty || (a1.ty->kind != TY_INT && a1.ty->kind != TY_FLOAT) ||
            !a2.v || !a2.ty || (a2.ty->kind != TY_INT && a2.ty->kind != TY_FLOAT) ||
            !a3.v || !a3.ty || (a3.ty->kind != TY_INT && a3.ty->kind != TY_FLOAT) ||
            !a4.v || !a4.ty || (a4.ty->kind != TY_INT && a4.ty->kind != TY_FLOAT)) {
            free(a0.v); free(a1.v); free(a2.v); free(a3.v); free(a4.v);
            ERRV(g, "line %zu: %s() needs five numbers", n->line, bname);
        }
        Val vv[5] = { a0, a1, a2, a3, a4 };
        for (int i = 0; i < 5; i++) {
            if (vv[i].ty->kind == TY_INT) {
                char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                      "call double @lume_bi_float(i64 %s)", vv[i].v);
                free(vv[i].v);
                vv[i].v = w;
            }
        }
        const char *fn;
        if (strcmp(bname, "bs_call") == 0) fn = "lume_bi_bs_call";
        else if (strcmp(bname, "bs_put") == 0) fn = "lume_bi_bs_put";
        else if (strcmp(bname, "bs_delta_call") == 0) fn = "lume_bi_bs_delta_call";
        else if (strcmp(bname, "bs_delta_put") == 0) fn = "lume_bi_bs_delta_put";
        else if (strcmp(bname, "bs_gamma") == 0) fn = "lume_bi_bs_gamma";
        else fn = "lume_bi_bs_vega";
        char *t = emit_instrf(g, type_prim(TY_FLOAT),
                              "call double @%s(double %s, double %s, double %s, double %s, double %s)",
                              fn, vv[0].v, vv[1].v, vv[2].v, vv[3].v, vv[4].v);
        for (int i = 0; i < 5; i++) free(vv[i].v);
        return val_take(type_prim(TY_FLOAT), t);
    }
    /* Quant builtins (2026-10-24): descriptive statistics, covariance /
     * correlation / linear regression and the time-series helpers. Like
     * sort() they take lists, so they live outside the numeric BUILTINS
     * table; the helpers (src/rt.c lume_bi_*) mirror the interpreter's
     * native_* contracts in builtins_math.c. */
    if (strcmp(bname, "mean") == 0 || strcmp(bname, "variance") == 0 ||
        strcmp(bname, "stddev") == 0 || strcmp(bname, "median") == 0 ||
        strcmp(bname, "max_drawdown") == 0 || strcmp(bname, "calmar_ratio") == 0 ||
        strcmp(bname, "skew") == 0 ||
        strcmp(bname, "kurtosis") == 0 ||
        strcmp(bname, "annualized_return") == 0 ||
        strcmp(bname, "geometric_return") == 0 ||
        strcmp(bname, "annualized_volatility") == 0 ||
        strcmp(bname, "cumulative_return") == 0 ||
        strcmp(bname, "semivariance") == 0 ||
        strcmp(bname, "kelly_fraction") == 0 ||
        strcmp(bname, "profit_factor") == 0 || strcmp(bname, "win_rate") == 0 ||
        strcmp(bname, "avg_win") == 0 || strcmp(bname, "avg_loss") == 0 ||
        strcmp(bname, "max_consecutive_losses") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: %s() takes exactly one argument", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        }
        const char *fn = strcmp(bname, "mean") == 0 ? "lume_bi_mean"
                       : strcmp(bname, "variance") == 0 ? "lume_bi_variance"
                       : strcmp(bname, "stddev") == 0 ? "lume_bi_stddev"
                       : strcmp(bname, "median") == 0 ? "lume_bi_median"
                       : strcmp(bname, "max_drawdown") == 0 ? "lume_bi_max_drawdown"
                       : strcmp(bname, "calmar_ratio") == 0 ? "lume_bi_calmar_ratio"
                       : strcmp(bname, "skew") == 0 ? "lume_bi_skew"
                       : strcmp(bname, "annualized_return") == 0 ? "lume_bi_annualized_return"
                       : strcmp(bname, "geometric_return") == 0 ? "lume_bi_geometric_return"
                       : strcmp(bname, "annualized_volatility") == 0 ? "lume_bi_annualized_volatility"
                       : strcmp(bname, "cumulative_return") == 0 ? "lume_bi_cumulative_return"
                       : strcmp(bname, "semivariance") == 0 ? "lume_bi_semivariance"
                       : strcmp(bname, "kelly_fraction") == 0 ? "lume_bi_kelly_fraction"
                       : strcmp(bname, "profit_factor") == 0 ? "lume_bi_profit_factor"
                       : strcmp(bname, "win_rate") == 0 ? "lume_bi_win_rate"
                       : strcmp(bname, "avg_win") == 0 ? "lume_bi_avg_win"
                       : strcmp(bname, "avg_loss") == 0 ? "lume_bi_avg_loss"
                       : strcmp(bname, "max_consecutive_losses") == 0 ? "lume_bi_max_consecutive_losses"
                       : "lume_bi_kurtosis";
        char *t = emit_instrf(g, type_prim(TY_FLOAT),
                              "call double @%s(i8* %s)", fn, a.v);
        free(a.v);
        return val_take(type_prim(TY_FLOAT), t);
    }
    if (strcmp(bname, "percentile") == 0 || strcmp(bname, "omega_ratio") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes (list, scalar)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        }
        Val p = cg_expr(g, n->as.call.args[1]);
        if (!p.v || !p.ty || (p.ty->kind != TY_INT && p.ty->kind != TY_FLOAT)) {
            free(a.v); free(p.v);
            ERRV(g, "line %zu: %s() needs a number for the scalar", n->line, bname);
        }
        if (p.ty->kind == TY_INT) {
            char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                  "call double @lume_bi_float(i64 %s)", p.v);
            free(p.v);
            p.v = w;
        }
        const char *fn = strcmp(bname, "percentile") == 0
                             ? "lume_bi_percentile" : "lume_bi_omega_ratio";
        char *t = emit_instrf(g, type_prim(TY_FLOAT),
                              "call double @%s(i8* %s, double %s)", fn, a.v, p.v);
        free(a.v); free(p.v);
        return val_take(type_prim(TY_FLOAT), t);
    }
    /* Autocorrelation at a lag: a list plus an integer lag — the rolling
     * window pattern with a double return. */
    if (strcmp(bname, "autocorrelation") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: autocorrelation() takes (series, lag)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: autocorrelation() needs a list", n->line);
        }
        Val lag = cg_expr(g, n->as.call.args[1]);
        if (!lag.v || !lag.ty || (lag.ty->kind != TY_INT && lag.ty->kind != TY_FLOAT)) {
            free(a.v); free(lag.v);
            ERRV(g, "line %zu: autocorrelation() needs a lag size", n->line);
        }
        if (lag.ty->kind == TY_FLOAT) {
            char *wi = emit_instrf(g, type_prim(TY_INT),
                                   "call i64 @lume_bi_ftoi(double %s)", lag.v);
            free(lag.v); lag.v = wi;
        }
        char *t = emit_instrf(g, type_prim(TY_FLOAT),
                              "call double @lume_bi_autocorrelation(i8* %s, i64 %s)",
                              a.v, lag.v);
        free(a.v); free(lag.v);
        return val_take(type_prim(TY_FLOAT), t);
    }
    /* Information coefficient: rank correlation between a signal and its
     * forward returns lagged by k periods — (list, list, i64) -> double,
     * the integer lag truncates through lume_bi_ftoi. */
    if (strcmp(bname, "ic") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: ic() takes (signal, returns, lag)", n->line);
        Val s = cg_expr(g, n->as.call.args[0]);
        Val r = cg_expr(g, n->as.call.args[1]);
        if (!s.v || !s.ty || s.ty->kind != TY_LIST ||
            !r.v || !r.ty || r.ty->kind != TY_LIST) {
            free(s.v); free(r.v);
            ERRV(g, "line %zu: ic() needs two lists", n->line);
        }
        Val lag = cg_expr(g, n->as.call.args[2]);
        if (!lag.v || !lag.ty || (lag.ty->kind != TY_INT && lag.ty->kind != TY_FLOAT)) {
            free(s.v); free(r.v); free(lag.v);
            ERRV(g, "line %zu: ic() needs a lag size", n->line);
        }
        if (lag.ty->kind == TY_FLOAT) {
            char *wi = emit_instrf(g, type_prim(TY_INT),
                                   "call i64 @lume_bi_ftoi(double %s)", lag.v);
            free(lag.v); lag.v = wi;
        }
        char *t = emit_instrf(g, type_prim(TY_FLOAT),
                              "call double @lume_bi_ic(i8* %s, i8* %s, i64 %s)",
                              s.v, r.v, lag.v);
        free(s.v); free(r.v); free(lag.v);
        return val_take(type_prim(TY_FLOAT), t);
    }
    if (strcmp(bname, "covariance") == 0 || strcmp(bname, "correlation") == 0 ||
        strcmp(bname, "linreg") == 0 || strcmp(bname, "information_ratio") == 0 ||
        strcmp(bname, "spearman") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes (x, y)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        }
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!b.v || !b.ty || b.ty->kind != TY_LIST) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        }
        if (strcmp(bname, "linreg") == 0) {
            char *t = emit_instrf(g, type_anon_struct(),
                                  "call i8* @lume_bi_linreg(i8* %s, i8* %s)",
                                  a.v, b.v);
            free(a.v); free(b.v);
            return val_take(type_anon_struct(), t);
        }
        const char *fn = strcmp(bname, "covariance") == 0 ? "lume_bi_covariance"
                       : strcmp(bname, "information_ratio") == 0 ? "lume_bi_information_ratio"
                       : strcmp(bname, "spearman") == 0 ? "lume_bi_spearman"
                       : "lume_bi_correlation";
        char *t = emit_instrf(g, type_prim(TY_FLOAT),
                              "call double @%s(i8* %s, i8* %s)", fn, a.v, b.v);
        free(a.v); free(b.v);
        return val_take(type_prim(TY_FLOAT), t);
    }
    /* Technical indicators (2026-11-02, #52): macd takes a prices list
     * plus three integer periods and answers an anonymous struct
     * {macd, signal, hist} of float lists; bollinger takes a prices list,
     * an integer window and a float k and answers {mid, upper, lower} —
     * both emitted as an opaque i8* like linreg. */
    if (strcmp(bname, "macd") == 0) {
        if (argc != 4)
            ERRV(g, "line %zu: macd() takes (prices, fast, slow, signal)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: macd() needs a list", n->line);
        }
        Val f = cg_expr(g, n->as.call.args[1]);
        Val s = cg_expr(g, n->as.call.args[2]);
        Val sig = cg_expr(g, n->as.call.args[3]);
        if (!f.v || !f.ty || (f.ty->kind != TY_INT && f.ty->kind != TY_FLOAT) ||
            !s.v || !s.ty || (s.ty->kind != TY_INT && s.ty->kind != TY_FLOAT) ||
            !sig.v || !sig.ty || (sig.ty->kind != TY_INT && sig.ty->kind != TY_FLOAT)) {
            free(a.v); free(f.v); free(s.v); free(sig.v);
            ERRV(g, "line %zu: macd() needs integer periods", n->line);
        }
        if (f.ty->kind == TY_FLOAT) {
            char *wi = emit_instrf(g, type_prim(TY_INT),
                                   "call i64 @lume_bi_ftoi(double %s)", f.v);
            free(f.v); f.v = wi;
        }
        if (s.ty->kind == TY_FLOAT) {
            char *wi = emit_instrf(g, type_prim(TY_INT),
                                   "call i64 @lume_bi_ftoi(double %s)", s.v);
            free(s.v); s.v = wi;
        }
        if (sig.ty->kind == TY_FLOAT) {
            char *wi = emit_instrf(g, type_prim(TY_INT),
                                   "call i64 @lume_bi_ftoi(double %s)", sig.v);
            free(sig.v); sig.v = wi;
        }
        char *t = emit_instrf(g, type_anon_struct(),
                              "call i8* @lume_bi_macd(i8* %s, i64 %s, i64 %s, i64 %s)",
                              a.v, f.v, s.v, sig.v);
        free(a.v); free(f.v); free(s.v); free(sig.v);
        return val_take(type_anon_struct(), t);
    }
    if (strcmp(bname, "bollinger") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: bollinger() takes (prices, window, k)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: bollinger() needs a list", n->line);
        }
        Val w = cg_expr(g, n->as.call.args[1]);
        if (!w.v || !w.ty || (w.ty->kind != TY_INT && w.ty->kind != TY_FLOAT)) {
            free(a.v); free(w.v);
            ERRV(g, "line %zu: bollinger() needs a window size", n->line);
        }
        if (w.ty->kind == TY_FLOAT) {
            char *wi = emit_instrf(g, type_prim(TY_INT),
                                   "call i64 @lume_bi_ftoi(double %s)", w.v);
            free(w.v); w.v = wi;
        }
        Val k = cg_expr(g, n->as.call.args[2]);
        if (!k.v || !k.ty || (k.ty->kind != TY_INT && k.ty->kind != TY_FLOAT)) {
            free(a.v); free(w.v); free(k.v);
            ERRV(g, "line %zu: bollinger() needs a number for k", n->line);
        }
        if (k.ty->kind == TY_INT) {
            char *kd = emit_instrf(g, type_prim(TY_FLOAT),
                                   "call double @lume_bi_float(i64 %s)", k.v);
            free(k.v); k.v = kd;
        }
        char *t = emit_instrf(g, type_anon_struct(),
                              "call i8* @lume_bi_bollinger(i8* %s, i64 %s, double %s)",
                              a.v, w.v, k.v);
        free(a.v); free(w.v); free(k.v);
        return val_take(type_anon_struct(), t);
    }
    /* Technical-indicator sequences (#54): rolling_max / rolling_min are the
     * two trailing-window primitives KDJ / Williams %R / ATR need — one
     * list plus an integer window, returning a fresh float list (window-1
     * leading NANs), exactly like rolling_mean. kdj / williams_r / atr take
     * three equal OHLC lists plus an integer period; obv takes two equal
     * lists (close, volume). The three-list forms answer an opaque i8* like
     * macd (kdj -> struct map) or a float list (williams_r / atr / obv). */
    if (strcmp(bname, "rolling_max") == 0 || strcmp(bname, "rolling_min") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes (list, window)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        }
        Val w = cg_expr(g, n->as.call.args[1]);
        if (!w.v || !w.ty || (w.ty->kind != TY_INT && w.ty->kind != TY_FLOAT)) {
            free(a.v); free(w.v);
            ERRV(g, "line %zu: %s() needs a window size", n->line, bname);
        }
        if (w.ty->kind == TY_FLOAT) {
            char *wi = emit_instrf(g, type_prim(TY_INT),
                                   "call i64 @lume_bi_ftoi(double %s)", w.v);
            free(w.v);
            w.v = wi;
        }
        const char *fn = strcmp(bname, "rolling_max") == 0
                             ? "lume_bi_rolling_max" : "lume_bi_rolling_min";
        char *t = emit_instrf(g, type_list(type_prim(TY_FLOAT)),
                              "call i8* @%s(i8* %s, i64 %s)", fn, a.v, w.v);
        free(a.v); free(w.v);
        return val_take(type_list(type_prim(TY_FLOAT)), t);
    }
    if (strcmp(bname, "kdj") == 0 || strcmp(bname, "williams_r") == 0 ||
        strcmp(bname, "atr") == 0) {
        if (argc != 4)
            ERRV(g, "line %zu: %s() takes (high, low, close, period)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        Val c = cg_expr(g, n->as.call.args[2]);
        Val p = cg_expr(g, n->as.call.args[3]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST ||
            !b.v || !b.ty || b.ty->kind != TY_LIST ||
            !c.v || !c.ty || c.ty->kind != TY_LIST) {
            free(a.v); free(b.v); free(c.v); free(p.v);
            ERRV(g, "line %zu: %s() needs three lists", n->line, bname);
        }
        if (!p.v || !p.ty || (p.ty->kind != TY_INT && p.ty->kind != TY_FLOAT)) {
            free(a.v); free(b.v); free(c.v); free(p.v);
            ERRV(g, "line %zu: %s() needs a period", n->line, bname);
        }
        if (p.ty->kind == TY_FLOAT) {
            char *pi = emit_instrf(g, type_prim(TY_INT),
                                   "call i64 @lume_bi_ftoi(double %s)", p.v);
            free(p.v);
            p.v = pi;
        }
        const char *fn = strcmp(bname, "kdj") == 0 ? "lume_bi_kdj"
                             : strcmp(bname, "williams_r") == 0
                                  ? "lume_bi_williams_r" : "lume_bi_atr";
        Type *rty = strcmp(bname, "kdj") == 0 ? type_anon_struct()
                                               : type_list(type_prim(TY_FLOAT));
        char *t = emit_instrf(g, rty,
                              "call i8* @%s(i8* %s, i8* %s, i8* %s, i64 %s)",
                              fn, a.v, b.v, c.v, p.v);
        free(a.v); free(b.v); free(c.v); free(p.v);
        return val_take(rty, t);
    }
    if (strcmp(bname, "obv") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: obv() takes (close, volume)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST ||
            !b.v || !b.ty || b.ty->kind != TY_LIST) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: obv() needs two lists", n->line);
        }
        char *t = emit_instrf(g, type_list(type_prim(TY_FLOAT)),
                              "call i8* @lume_bi_obv(i8* %s, i8* %s)", a.v, b.v);
        free(a.v); free(b.v);
        return val_take(type_list(type_prim(TY_FLOAT)), t);
    }
    /* Performance attribution (2026-11-02, #53): alpha_beta takes a
     * returns list, a benchmark list and a scalar rf, and answers an
     * anonymous struct {alpha, beta} — emitted as an opaque i8* like
     * linreg / macd. The scalar widens to double, following the #48
     * (list, scalar) group. */
    if (strcmp(bname, "alpha_beta") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: alpha_beta() takes (returns, benchmark, rf)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST ||
            !b.v || !b.ty || b.ty->kind != TY_LIST) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: alpha_beta() needs two lists", n->line);
        }
        Val rf = cg_expr(g, n->as.call.args[2]);
        if (!rf.v || !rf.ty || (rf.ty->kind != TY_INT && rf.ty->kind != TY_FLOAT)) {
            free(a.v); free(b.v); free(rf.v);
            ERRV(g, "line %zu: alpha_beta() needs a number for rf", n->line);
        }
        if (rf.ty->kind == TY_INT) {
            char *fd = emit_instrf(g, type_prim(TY_FLOAT),
                                   "call double @lume_bi_float(i64 %s)", rf.v);
            free(rf.v); rf.v = fd;
        }
        char *t = emit_instrf(g, type_anon_struct(),
                              "call i8* @lume_bi_alpha_beta(i8* %s, i8* %s, double %s)",
                              a.v, b.v, rf.v);
        free(a.v); free(b.v); free(rf.v);
        return val_take(type_anon_struct(), t);
    }
    /* Treynor ratio: same (returns, benchmark, rf) shape as alpha_beta
     * but answers a double — the reward per unit of systematic risk. */
    if (strcmp(bname, "treynor_ratio") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: treynor_ratio() takes (returns, benchmark, rf)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST ||
            !b.v || !b.ty || b.ty->kind != TY_LIST) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: treynor_ratio() needs two lists", n->line);
        }
        Val rf = cg_expr(g, n->as.call.args[2]);
        if (!rf.v || !rf.ty || (rf.ty->kind != TY_INT && rf.ty->kind != TY_FLOAT)) {
            free(a.v); free(b.v); free(rf.v);
            ERRV(g, "line %zu: treynor_ratio() needs a number for rf", n->line);
        }
        if (rf.ty->kind == TY_INT) {
            char *fd = emit_instrf(g, type_prim(TY_FLOAT),
                                   "call double @lume_bi_float(i64 %s)", rf.v);
            free(rf.v); rf.v = fd;
        }
        char *t = emit_instrf(g, type_prim(TY_FLOAT),
                              "call double @lume_bi_treynor_ratio(i8* %s, i8* %s, double %s)",
                              a.v, b.v, rf.v);
        free(a.v); free(b.v); free(rf.v);
        return val_take(type_prim(TY_FLOAT), t);
    }
    /* Hypothesis tests (2026-10-29): z_test / tstat take a sample list plus
     * scalars, chisq_stat takes observed + expected lists — all answering a
     * float. The pure-scalar p-value helpers (z_pvalue / ttest_p / chisq_p)
     * live in the BUILTINS table; these three need a list argument, so they
     * follow percentile()'s hand-emit pattern. */
    if (strcmp(bname, "z_test") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: z_test() takes (list, mu, sigma)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: z_test() needs a list", n->line);
        }
        Val m = cg_expr(g, n->as.call.args[1]);
        Val s = cg_expr(g, n->as.call.args[2]);
        if (!m.v || !m.ty || (m.ty->kind != TY_INT && m.ty->kind != TY_FLOAT) ||
            !s.v || !s.ty || (s.ty->kind != TY_INT && s.ty->kind != TY_FLOAT)) {
            free(a.v); free(m.v); free(s.v);
            ERRV(g, "line %zu: z_test() needs numbers for mu and sigma", n->line);
        }
        if (m.ty->kind == TY_INT) {
            char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                  "call double @lume_bi_float(i64 %s)", m.v);
            free(m.v);
            m.v = w;
        }
        if (s.ty->kind == TY_INT) {
            char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                  "call double @lume_bi_float(i64 %s)", s.v);
            free(s.v);
            s.v = w;
        }
        char *t = emit_instrf(g, type_prim(TY_FLOAT),
                              "call double @lume_bi_z_test(i8* %s, double %s, double %s)",
                              a.v, m.v, s.v);
        free(a.v); free(m.v); free(s.v);
        return val_take(type_prim(TY_FLOAT), t);
    }
    if (strcmp(bname, "tstat") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: tstat() takes (list, mu)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: tstat() needs a list", n->line);
        }
        Val m = cg_expr(g, n->as.call.args[1]);
        if (!m.v || !m.ty || (m.ty->kind != TY_INT && m.ty->kind != TY_FLOAT)) {
            free(a.v); free(m.v);
            ERRV(g, "line %zu: tstat() needs a number for mu", n->line);
        }
        if (m.ty->kind == TY_INT) {
            char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                  "call double @lume_bi_float(i64 %s)", m.v);
            free(m.v);
            m.v = w;
        }
        char *t = emit_instrf(g, type_prim(TY_FLOAT),
                              "call double @lume_bi_tstat(i8* %s, double %s)",
                              a.v, m.v);
        free(a.v); free(m.v);
        return val_take(type_prim(TY_FLOAT), t);
    }
    if (strcmp(bname, "f_stat") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: f_stat() takes (a, b)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: f_stat() needs a list", n->line);
        }
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!b.v || !b.ty || b.ty->kind != TY_LIST) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: f_stat() needs a list", n->line);
        }
        char *t = emit_instrf(g, type_prim(TY_FLOAT),
                              "call double @lume_bi_f_stat(i8* %s, i8* %s)",
                              a.v, b.v);
        free(a.v); free(b.v);
        return val_take(type_prim(TY_FLOAT), t);
    }
    if (strcmp(bname, "chisq_stat") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: chisq_stat() takes (observed, expected)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: chisq_stat() needs a list", n->line);
        }
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!b.v || !b.ty || b.ty->kind != TY_LIST) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: chisq_stat() needs a list", n->line);
        }
        char *t = emit_instrf(g, type_prim(TY_FLOAT),
                              "call double @lume_bi_chisq_stat(i8* %s, i8* %s)",
                              a.v, b.v);
        free(a.v); free(b.v);
        return val_take(type_prim(TY_FLOAT), t);
    }
    if (strcmp(bname, "pct_change") == 0 || strcmp(bname, "rank") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: %s() takes exactly one argument", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        }
        const char *fn = strcmp(bname, "pct_change") == 0
                             ? "lume_bi_pct_change" : "lume_bi_rank";
        char *t = emit_instrf(g, type_list(type_prim(TY_FLOAT)),
                              "call i8* @%s(i8* %s)", fn, a.v);
        free(a.v);
        return val_take(type_list(type_prim(TY_FLOAT)), t);
    }
    /* matmul (2026-11-11, wall 3): A(m×p)·B(p×n) -> float[][]. 两个 list
     * 实参·C kernel (rt.c lume_bi_matmul) 返回新嵌套 list·与解释器逐位一致。 */
    if (strcmp(bname, "matmul") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: matmul() takes (A, B)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: matmul() needs a list", n->line);
        }
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!b.v || !b.ty || b.ty->kind != TY_LIST) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: matmul() needs a list", n->line);
        }
        char *t = emit_instrf(g, type_list(type_prim(TY_FLOAT)),
                              "call i8* @lume_bi_matmul(i8* %s, i8* %s)",
                              a.v, b.v);
        free(a.v); free(b.v);
        return val_take(type_list(type_prim(TY_FLOAT)), t);
    }
    /* rolling_mean/rolling_stddev/rsi (list, window) and ewma (list, alpha):
     * list plus one scalar, returning a fresh float list. The window is an
     * integer semantic — an int argument passes straight through as i64, a
     * float truncates through lume_bi_ftoi (the same truncation the
     * interpreter applies). */
    if (strcmp(bname, "rolling_mean") == 0 || strcmp(bname, "rolling_stddev") == 0 ||
        strcmp(bname, "rsi") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes (list, window)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        }
        Val w = cg_expr(g, n->as.call.args[1]);
        if (!w.v || !w.ty || (w.ty->kind != TY_INT && w.ty->kind != TY_FLOAT)) {
            free(a.v); free(w.v);
            ERRV(g, "line %zu: %s() needs a window size", n->line, bname);
        }
        if (w.ty->kind == TY_FLOAT) {
            char *wi = emit_instrf(g, type_prim(TY_INT),
                                   "call i64 @lume_bi_ftoi(double %s)", w.v);
            free(w.v);
            w.v = wi;
        }
        const char *fn = strcmp(bname, "rolling_mean") == 0
                             ? "lume_bi_rolling_mean" : strcmp(bname, "rsi") == 0
                             ? "lume_bi_rsi" : "lume_bi_rolling_stddev";
        char *t = emit_instrf(g, type_list(type_prim(TY_FLOAT)),
                              "call i8* @%s(i8* %s, i64 %s)", fn, a.v, w.v);
        free(a.v); free(w.v);
        return val_take(type_list(type_prim(TY_FLOAT)), t);
    }
    /* rolling_sharpe/sortino/var/cvar (list, window, scalar): the #48
     * metrics applied to every window of a return series — the
     * backtesting shape. (list, i64, double) -> fresh float list with
     * window-1 leading NANs; the window truncates through lume_bi_ftoi,
     * the scalar widens through lume_bi_float. */
    if (strcmp(bname, "rolling_sharpe") == 0 || strcmp(bname, "rolling_sortino") == 0 ||
        strcmp(bname, "rolling_var") == 0 || strcmp(bname, "rolling_cvar") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: %s() takes (list, window, scalar)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        }
        Val w = cg_expr(g, n->as.call.args[1]);
        if (!w.v || !w.ty || (w.ty->kind != TY_INT && w.ty->kind != TY_FLOAT)) {
            free(a.v); free(w.v);
            ERRV(g, "line %zu: %s() needs a window size", n->line, bname);
        }
        if (w.ty->kind == TY_FLOAT) {
            char *wi = emit_instrf(g, type_prim(TY_INT),
                                   "call i64 @lume_bi_ftoi(double %s)", w.v);
            free(w.v);
            w.v = wi;
        }
        Val s = cg_expr(g, n->as.call.args[2]);
        if (!s.v || !s.ty || (s.ty->kind != TY_INT && s.ty->kind != TY_FLOAT)) {
            free(a.v); free(w.v); free(s.v);
            ERRV(g, "line %zu: %s() needs a number for the third argument", n->line, bname);
        }
        if (s.ty->kind == TY_INT) {
            char *sf = emit_instrf(g, type_prim(TY_FLOAT),
                                   "call double @lume_bi_float(i64 %s)", s.v);
            free(s.v);
            s.v = sf;
        }
        const char *fn = NULL;
        if (strcmp(bname, "rolling_sharpe") == 0) fn = "lume_bi_rolling_sharpe";
        else if (strcmp(bname, "rolling_sortino") == 0) fn = "lume_bi_rolling_sortino";
        else if (strcmp(bname, "rolling_var") == 0) fn = "lume_bi_rolling_var";
        else fn = "lume_bi_rolling_cvar";
        char *t = emit_instrf(g, type_list(type_prim(TY_FLOAT)),
                              "call i8* @%s(i8* %s, i64 %s, double %s)",
                              fn, a.v, w.v, s.v);
        free(a.v); free(w.v); free(s.v);
        return val_take(type_list(type_prim(TY_FLOAT)), t);
    }
    if (strcmp(bname, "ewma") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: ewma() takes (list, alpha)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: ewma() needs a list", n->line);
        }
        Val p = cg_expr(g, n->as.call.args[1]);
        if (!p.v || !p.ty || (p.ty->kind != TY_INT && p.ty->kind != TY_FLOAT)) {
            free(a.v); free(p.v);
            ERRV(g, "line %zu: ewma() needs a number for alpha", n->line);
        }
        if (p.ty->kind == TY_INT) {
            char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                  "call double @lume_bi_float(i64 %s)", p.v);
            free(p.v);
            p.v = w;
        }
        char *t = emit_instrf(g, type_list(type_prim(TY_FLOAT)),
                              "call i8* @lume_bi_ewma(i8* %s, double %s)", a.v, p.v);
        free(a.v); free(p.v);
        return val_take(type_list(type_prim(TY_FLOAT)), t);
    }

    return (Val){ NULL, NULL, 0 };
}
