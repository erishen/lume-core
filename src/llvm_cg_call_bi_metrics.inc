/* llvm_cg_call_bi_metrics.inc — libLLVM 后端的金融/统计指标
 *
 *  llvm_cg_call.inc 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 llvm_cg_call.inc, build/llvm_codegen.o 要重建 —— 见
 *  Makefile 的 LLVM_INCS。
 */

static Val lvcg_bi_metrics(CG *g, Node *n)
{
    const char *bname = n->as.call.callee->as.var.name;
    int argc = n->as.call.argc;
    AT(g);

    /* 本族不管的名字一律返回空 Val; 真正的错误由 ERR_SET 记在 g->err 上。 */
    /* Bootstrap family (2026-10-30, mirroring the text backend's branches):
     * list + scalars. The three CI builtins take (list, n_iter, alpha) — the
     * list passes as i8*, the scalars widen through lume_bi_float — and
     * answer a fresh two-element float list; bootstrap_se_mean takes (list,
     * n_iter) and answers a double. All values are live LLVMValueRefs. */
    if (strcmp(bname, "bootstrap_mean_ci") == 0 ||
        strcmp(bname, "bootstrap_median_ci") == 0 ||
        strcmp(bname, "bootstrap_stddev_ci") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: %s() takes (list, n_iter, alpha)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        const char *fn = strcmp(bname, "bootstrap_mean_ci") == 0
                             ? "lume_bi_bootstrap_mean_ci"
                         : strcmp(bname, "bootstrap_median_ci") == 0
                             ? "lume_bi_bootstrap_median_ci"
                             : "lume_bi_bootstrap_stddev_ci";
        LLVMTypeRef pt[3] = { g->i8ptr, g->dbl, g->dbl };
        LLVMValueRef pv[3] = { a.v, NULL, NULL };
        for (int i = 0; i < 2; i++) {
            Val s = cg_expr(g, n->as.call.args[i + 1]);
            if (!s.v || !s.ty ||
                (s.ty->kind != TY_INT && s.ty->kind != TY_FLOAT))
                ERRV(g, "line %zu: %s() needs numbers for n_iter/alpha", n->line, bname);
            if (s.ty->kind == TY_INT) {
                LLVMTypeRef p1[1] = { g->i64 };
                LLVMValueRef v1[1] = { s.v };
                pv[i + 1] = LLVMBuildCall2(g->ab,
                    LLVMFunctionType(g->dbl, p1, 1, 0),
                    rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
            } else {
                pv[i + 1] = s.v;
            }
        }
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, pt, 3, 0),
            rt_decl(g, fn, g->i8ptr, pt, 3), pv, 3, "bsci");
        return val_make(type_list(type_prim(TY_FLOAT)), r);
    }

    if (strcmp(bname, "bootstrap_se_mean") == 0 || strcmp(bname, "value_at_risk") == 0 ||
        strcmp(bname, "expected_shortfall") == 0 || strcmp(bname, "sharpe_ratio") == 0 ||
        strcmp(bname, "sortino_ratio") == 0 || strcmp(bname, "sharpe_annualized") == 0 ||
        strcmp(bname, "downside_deviation") == 0 || strcmp(bname, "param_var") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes (list, number)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        Val s = cg_expr(g, n->as.call.args[1]);
        if (!s.v || !s.ty || (s.ty->kind != TY_INT && s.ty->kind != TY_FLOAT))
            ERRV(g, "line %zu: %s() needs a number for its second argument", n->line, bname);
        if (s.ty->kind == TY_INT) {
            LLVMTypeRef p1[1] = { g->i64 };
            LLVMValueRef v1[1] = { s.v };
            s.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p1, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
        }
        const char *fn = "lume_bi_bootstrap_se_mean";
        if (strcmp(bname, "value_at_risk") == 0) fn = "lume_bi_value_at_risk";
        else if (strcmp(bname, "expected_shortfall") == 0) fn = "lume_bi_expected_shortfall";
        else if (strcmp(bname, "sharpe_ratio") == 0) fn = "lume_bi_sharpe_ratio";
        else if (strcmp(bname, "sortino_ratio") == 0) fn = "lume_bi_sortino_ratio";
        else if (strcmp(bname, "sharpe_annualized") == 0) fn = "lume_bi_sharpe_annualized";
        else if (strcmp(bname, "downside_deviation") == 0) fn = "lume_bi_downside_deviation";
        else if (strcmp(bname, "param_var") == 0) fn = "lume_bi_param_var";
        LLVMTypeRef pt[2] = { g->i8ptr, g->dbl };
        LLVMValueRef pv[2] = { a.v, s.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->dbl, pt, 2, 0),
            rt_decl(g, fn, g->dbl, pt, 2), pv, 2, "pm");
        return val_make(type_prim(TY_FLOAT), r);
    }

    /* Black-Scholes pricing family (2026-10-28): five doubles in, one
     * double out. */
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
            /* No free() here: in this backend Val.v is an LLVMValueRef owned
             * by the module, not a heap name. Freeing it was an invalid free
             * that ASan saw as a double free whenever two arguments interned
             * to one constant (fuzz, 2026-12-14 -- bs_call(..., 1 > 0)). */
            ERRV(g, "line %zu: %s() needs five numbers", n->line, bname);
        }
        Val vv[5] = { a0, a1, a2, a3, a4 };
        LLVMTypeRef pt[5];
        LLVMValueRef pv[5];
        for (int i = 0; i < 5; i++) {
            pt[i] = g->dbl;
            pv[i] = vv[i].v;
            if (vv[i].ty->kind == TY_INT) {
                LLVMTypeRef p1[1] = { g->i64 };
                LLVMValueRef v1[1] = { vv[i].v };
                pv[i] = LLVMBuildCall2(g->ab,
                    LLVMFunctionType(g->dbl, p1, 1, 0),
                    rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
            }
        }
        const char *fn;
        if (strcmp(bname, "bs_call") == 0) fn = "lume_bi_bs_call";
        else if (strcmp(bname, "bs_put") == 0) fn = "lume_bi_bs_put";
        else if (strcmp(bname, "bs_delta_call") == 0) fn = "lume_bi_bs_delta_call";
        else if (strcmp(bname, "bs_delta_put") == 0) fn = "lume_bi_bs_delta_put";
        else if (strcmp(bname, "bs_gamma") == 0) fn = "lume_bi_bs_gamma";
        else fn = "lume_bi_bs_vega";
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->dbl, pt, 5, 0),
            rt_decl(g, fn, g->dbl, pt, 5), pv, 5, "bs");
        /* Same rule as the sim block above: vv[i].v are live LLVMValueRefs. */
        return val_make(type_prim(TY_FLOAT), r);
    }

    /* Quant builtins (2026-10-24): same contract as the text emitter's
     * copy — descriptive statistics, covariance / correlation / linear
     * regression and the time-series helpers, all list-argument, so like
     * sort() they live outside the numeric BUILTINS table. The helpers
     * (src/rt.c lume_bi_*) mirror the interpreter's native_* in
     * builtins_math.c. */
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
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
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
        LLVMTypeRef p[1] = { g->i8ptr };
        LLVMValueRef vs[1] = { a.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->dbl, p, 1, 0),
            rt_decl(g, fn, g->dbl, p, 1), vs, 1, "q");
        return val_make(type_prim(TY_FLOAT), r);
    }

    if (strcmp(bname, "percentile") == 0 || strcmp(bname, "omega_ratio") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes (list, scalar)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        Val p = cg_expr(g, n->as.call.args[1]);
        if (!p.v || !p.ty || (p.ty->kind != TY_INT && p.ty->kind != TY_FLOAT))
            ERRV(g, "line %zu: %s() needs a number for the scalar", n->line, bname);
        if (p.ty->kind == TY_INT) {
            LLVMTypeRef p1[1] = { g->i64 };
            LLVMValueRef v1[1] = { p.v };
            p.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p1, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
        }
        const char *fn = strcmp(bname, "percentile") == 0
                             ? "lume_bi_percentile" : "lume_bi_omega_ratio";
        LLVMTypeRef p2[2] = { g->i8ptr, g->dbl };
        LLVMValueRef v2[2] = { a.v, p.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->dbl, p2, 2, 0),
            rt_decl(g, fn, g->dbl, p2, 2), v2, 2, "q");
        return val_make(type_prim(TY_FLOAT), r);
    }

    /* Autocorrelation at a lag: list + integer lag, double return. */
    if (strcmp(bname, "autocorrelation") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: autocorrelation() takes (series, lag)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: autocorrelation() needs a list", n->line);
        Val lag = cg_expr(g, n->as.call.args[1]);
        if (!lag.v || !lag.ty || (lag.ty->kind != TY_INT && lag.ty->kind != TY_FLOAT))
            ERRV(g, "line %zu: autocorrelation() needs a lag size", n->line);
        if (lag.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { lag.v };
            lag.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "li");
        }
        LLVMTypeRef p2[2] = { g->i8ptr, g->i64 };
        LLVMValueRef v2[2] = { a.v, lag.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->dbl, p2, 2, 0),
            rt_decl(g, "lume_bi_autocorrelation", g->dbl, p2, 2), v2, 2, "q");
        return val_make(type_prim(TY_FLOAT), r);
    }

    /* Information coefficient (#55): signal vs forward returns at lag k —
     * (list, list, i64) -> double, the integer lag truncates via
     * lume_bi_ftoi. */
    if (strcmp(bname, "ic") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: ic() takes (signal, returns, lag)", n->line);
        Val s = cg_expr(g, n->as.call.args[0]);
        Val r = cg_expr(g, n->as.call.args[1]);
        if (!s.v || !s.ty || s.ty->kind != TY_LIST ||
            !r.v || !r.ty || r.ty->kind != TY_LIST)
            ERRV(g, "line %zu: ic() needs two lists", n->line);
        Val lag = cg_expr(g, n->as.call.args[2]);
        if (!lag.v || !lag.ty || (lag.ty->kind != TY_INT && lag.ty->kind != TY_FLOAT))
            ERRV(g, "line %zu: ic() needs a lag size", n->line);
        if (lag.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { lag.v };
            lag.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "li");
        }
        LLVMTypeRef p3[3] = { g->i8ptr, g->i8ptr, g->i64 };
        LLVMValueRef v3[3] = { s.v, r.v, lag.v };
        LLVMValueRef rr = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->dbl, p3, 3, 0),
            rt_decl(g, "lume_bi_ic", g->dbl, p3, 3), v3, 3, "q");
        return val_make(type_prim(TY_FLOAT), rr);
    }

    if (strcmp(bname, "covariance") == 0 || strcmp(bname, "correlation") == 0 ||
        strcmp(bname, "linreg") == 0 || strcmp(bname, "information_ratio") == 0 ||
        strcmp(bname, "spearman") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes (x, y)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!b.v || !b.ty || b.ty->kind != TY_LIST)
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        LLVMTypeRef p2[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef v2[2] = { a.v, b.v };
        if (strcmp(bname, "linreg") == 0) {
            LLVMValueRef r = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i8ptr, p2, 2, 0),
                rt_decl(g, "lume_bi_linreg", g->i8ptr, p2, 2), v2, 2, "q");
            return val_make(type_anon_struct(), r);
        }
        const char *fn = strcmp(bname, "covariance") == 0 ? "lume_bi_covariance"
                       : strcmp(bname, "information_ratio") == 0 ? "lume_bi_information_ratio"
                       : strcmp(bname, "spearman") == 0 ? "lume_bi_spearman"
                       : "lume_bi_correlation";
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->dbl, p2, 2, 0),
            rt_decl(g, fn, g->dbl, p2, 2), v2, 2, "q");
        return val_make(type_prim(TY_FLOAT), r);
    }

    /* Technical indicators (2026-11-02, #52): macd answers {macd, signal,
     * hist}, bollinger answers {mid, upper, lower} — opaque i8* like
     * linreg. Periods truncate through lume_bi_ftoi, k widens through
     * lume_bi_float. */
    if (strcmp(bname, "macd") == 0) {
        if (argc != 4)
            ERRV(g, "line %zu: macd() takes (prices, fast, slow, signal)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: macd() needs a list", n->line);
        Val f = cg_expr(g, n->as.call.args[1]);
        Val s = cg_expr(g, n->as.call.args[2]);
        Val sig = cg_expr(g, n->as.call.args[3]);
        if (!f.v || !f.ty || (f.ty->kind != TY_INT && f.ty->kind != TY_FLOAT) ||
            !s.v || !s.ty || (s.ty->kind != TY_INT && s.ty->kind != TY_FLOAT) ||
            !sig.v || !sig.ty || (sig.ty->kind != TY_INT && sig.ty->kind != TY_FLOAT)) {
            ERRV(g, "line %zu: macd() needs integer periods", n->line);
        }
        if (f.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { f.v };
            f.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "fi");
        }
        if (s.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { s.v };
            s.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "si");
        }
        if (sig.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { sig.v };
            sig.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "gi");
        }
        LLVMTypeRef p3[4] = { g->i8ptr, g->i64, g->i64, g->i64 };
        LLVMValueRef v3[4] = { a.v, f.v, s.v, sig.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, p3, 4, 0),
            rt_decl(g, "lume_bi_macd", g->i8ptr, p3, 4), v3, 4, "q");
        return val_make(type_anon_struct(), r);
    }

    if (strcmp(bname, "bollinger") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: bollinger() takes (prices, window, k)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: bollinger() needs a list", n->line);
        Val w = cg_expr(g, n->as.call.args[1]);
        if (!w.v || !w.ty || (w.ty->kind != TY_INT && w.ty->kind != TY_FLOAT)) {
            ERRV(g, "line %zu: bollinger() needs a window size", n->line);
        }
        if (w.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { w.v };
            w.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "wi");
        }
        Val k = cg_expr(g, n->as.call.args[2]);
        if (!k.v || !k.ty || (k.ty->kind != TY_INT && k.ty->kind != TY_FLOAT)) {
            ERRV(g, "line %zu: bollinger() needs a number for k", n->line);
        }
        if (k.ty->kind == TY_INT) {
            LLVMTypeRef p1[1] = { g->i64 };
            LLVMValueRef v1[1] = { k.v };
            k.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p1, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "kd");
        }
        LLVMTypeRef p3[3] = { g->i8ptr, g->i64, g->dbl };
        LLVMValueRef v3[3] = { a.v, w.v, k.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, p3, 3, 0),
            rt_decl(g, "lume_bi_bollinger", g->i8ptr, p3, 3), v3, 3, "q");
        return val_make(type_anon_struct(), r);
    }

    /* Performance attribution (2026-11-02, #53): alpha_beta answers
     * {alpha, beta} — an opaque i8* like linreg/macd. rf widens through
     * lume_bi_float. */
    if (strcmp(bname, "alpha_beta") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: alpha_beta() takes (returns, benchmark, rf)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST ||
            !b.v || !b.ty || b.ty->kind != TY_LIST) {
            ERRV(g, "line %zu: alpha_beta() needs two lists", n->line);
        }
        Val rf = cg_expr(g, n->as.call.args[2]);
        if (!rf.v || !rf.ty || (rf.ty->kind != TY_INT && rf.ty->kind != TY_FLOAT)) {
            ERRV(g, "line %zu: alpha_beta() needs a number for rf", n->line);
        }
        if (rf.ty->kind == TY_INT) {
            LLVMTypeRef p1[1] = { g->i64 };
            LLVMValueRef v1[1] = { rf.v };
            rf.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p1, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "rd");
        }
        LLVMTypeRef p3[3] = { g->i8ptr, g->i8ptr, g->dbl };
        LLVMValueRef v3[3] = { a.v, b.v, rf.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, p3, 3, 0),
            rt_decl(g, "lume_bi_alpha_beta", g->i8ptr, p3, 3), v3, 3, "q");
        return val_make(type_anon_struct(), r);
    }

    /* Treynor ratio: (returns, benchmark, rf) -> double, the reward per
     * unit of systematic risk. rf widens through lume_bi_float. */
    if (strcmp(bname, "treynor_ratio") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: treynor_ratio() takes (returns, benchmark, rf)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST ||
            !b.v || !b.ty || b.ty->kind != TY_LIST) {
            ERRV(g, "line %zu: treynor_ratio() needs two lists", n->line);
        }
        Val rf = cg_expr(g, n->as.call.args[2]);
        if (!rf.v || !rf.ty || (rf.ty->kind != TY_INT && rf.ty->kind != TY_FLOAT)) {
            ERRV(g, "line %zu: treynor_ratio() needs a number for rf", n->line);
        }
        if (rf.ty->kind == TY_INT) {
            LLVMTypeRef p1[1] = { g->i64 };
            LLVMValueRef v1[1] = { rf.v };
            rf.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p1, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "rd");
        }
        LLVMTypeRef p3[3] = { g->i8ptr, g->i8ptr, g->dbl };
        LLVMValueRef v3[3] = { a.v, b.v, rf.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->dbl, p3, 3, 0),
            rt_decl(g, "lume_bi_treynor_ratio", g->dbl, p3, 3), v3, 3, "q");
        return val_make(type_prim(TY_FLOAT), r);
    }

    /* Hypothesis tests (2026-10-29): z_test / tstat take a sample list plus
     * scalars, chisq_stat takes observed + expected lists — all answering a
     * float. The pure-scalar p-value helpers (z_pvalue / ttest_p / chisq_p)
     * live in the stats table above; these three need a list argument, so
     * they follow percentile()'s hand-emit pattern. */
    if (strcmp(bname, "z_test") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: z_test() takes (list, mu, sigma)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: z_test() needs a list", n->line);
        Val m = cg_expr(g, n->as.call.args[1]);
        Val s = cg_expr(g, n->as.call.args[2]);
        if (!m.v || !m.ty || (m.ty->kind != TY_INT && m.ty->kind != TY_FLOAT) ||
            !s.v || !s.ty || (s.ty->kind != TY_INT && s.ty->kind != TY_FLOAT)) {
            ERRV(g, "line %zu: z_test() needs numbers for mu and sigma", n->line);
        }
        if (m.ty->kind == TY_INT) {
            LLVMTypeRef p1[1] = { g->i64 };
            LLVMValueRef v1[1] = { m.v };
            m.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p1, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
        }
        if (s.ty->kind == TY_INT) {
            LLVMTypeRef p1[1] = { g->i64 };
            LLVMValueRef v1[1] = { s.v };
            s.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p1, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
        }
        LLVMTypeRef p3[3] = { g->i8ptr, g->dbl, g->dbl };
        LLVMValueRef v3[3] = { a.v, m.v, s.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->dbl, p3, 3, 0),
            rt_decl(g, "lume_bi_z_test", g->dbl, p3, 3), v3, 3, "q");
        return val_make(type_prim(TY_FLOAT), r);
    }

    if (strcmp(bname, "tstat") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: tstat() takes (list, mu)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: tstat() needs a list", n->line);
        Val m = cg_expr(g, n->as.call.args[1]);
        if (!m.v || !m.ty || (m.ty->kind != TY_INT && m.ty->kind != TY_FLOAT)) {
            ERRV(g, "line %zu: tstat() needs a number for mu", n->line);
        }
        if (m.ty->kind == TY_INT) {
            LLVMTypeRef p1[1] = { g->i64 };
            LLVMValueRef v1[1] = { m.v };
            m.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p1, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
        }
        LLVMTypeRef p2[2] = { g->i8ptr, g->dbl };
        LLVMValueRef v2[2] = { a.v, m.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->dbl, p2, 2, 0),
            rt_decl(g, "lume_bi_tstat", g->dbl, p2, 2), v2, 2, "q");
        return val_make(type_prim(TY_FLOAT), r);
    }

    if (strcmp(bname, "f_stat") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: f_stat() takes (a, b)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: f_stat() needs a list", n->line);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!b.v || !b.ty || b.ty->kind != TY_LIST) {
            ERRV(g, "line %zu: f_stat() needs a list", n->line);
        }
        LLVMTypeRef p2[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef v2[2] = { a.v, b.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->dbl, p2, 2, 0),
            rt_decl(g, "lume_bi_f_stat", g->dbl, p2, 2), v2, 2, "q");
        return val_make(type_prim(TY_FLOAT), r);
    }

    if (strcmp(bname, "chisq_stat") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: chisq_stat() takes (observed, expected)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: chisq_stat() needs a list", n->line);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!b.v || !b.ty || b.ty->kind != TY_LIST) {
            ERRV(g, "line %zu: chisq_stat() needs a list", n->line);
        }
        LLVMTypeRef p2[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef v2[2] = { a.v, b.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->dbl, p2, 2, 0),
            rt_decl(g, "lume_bi_chisq_stat", g->dbl, p2, 2), v2, 2, "q");
        return val_make(type_prim(TY_FLOAT), r);
    }

    if (strcmp(bname, "pct_change") == 0 || strcmp(bname, "rank") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: %s() takes exactly one argument", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        const char *fn = strcmp(bname, "pct_change") == 0
                             ? "lume_bi_pct_change" : "lume_bi_rank";
        LLVMTypeRef p[1] = { g->i8ptr };
        LLVMValueRef vs[1] = { a.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, p, 1, 0),
            rt_decl(g, fn, g->i8ptr, p, 1), vs, 1, "q");
        return val_make(type_list(type_prim(TY_FLOAT)), r);
    }

    /* matmul (2026-11-11, wall 3): A(m×p)·B(p×n) -> float[][] — rt.c
     * lume_bi_matmul·与文本 IR 后端同一发射形状。 */
    if (strcmp(bname, "matmul") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: matmul() takes (A, B)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            ERRV(g, "line %zu: matmul() needs a list", n->line);
        }
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!b.v || !b.ty || b.ty->kind != TY_LIST) {
            ERRV(g, "line %zu: matmul() needs a list", n->line);
        }
        LLVMTypeRef pp[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef vs[2] = { a.v, b.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, pp, 2, 0),
            rt_decl(g, "lume_bi_matmul", g->i8ptr, pp, 2), vs, 2, "q");
        return val_make(type_list(type_prim(TY_FLOAT)), r);
    }

    /* rolling_mean/rolling_stddev (list, window) and ewma (list, alpha):
     * one list plus one scalar, returning a fresh float list. The window
     * is an integer semantic: an int passes straight through as i64, a
     * float truncates via lume_bi_ftoi — the same truncation the
     * interpreter applies to its double window argument. */
    if (strcmp(bname, "rolling_mean") == 0 || strcmp(bname, "rolling_stddev") == 0 ||
        strcmp(bname, "rsi") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes (list, window)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        Val w = cg_expr(g, n->as.call.args[1]);
        if (!w.v || !w.ty || (w.ty->kind != TY_INT && w.ty->kind != TY_FLOAT)) {
            ERRV(g, "line %zu: %s() needs a window size", n->line, bname);
        }
        if (w.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { w.v };
            w.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "wi");
        }
        const char *fn = strcmp(bname, "rolling_mean") == 0
                             ? "lume_bi_rolling_mean" : strcmp(bname, "rsi") == 0
                             ? "lume_bi_rsi" : "lume_bi_rolling_stddev";
        LLVMTypeRef p2[2] = { g->i8ptr, g->i64 };
        LLVMValueRef v2[2] = { a.v, w.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, p2, 2, 0),
            rt_decl(g, fn, g->i8ptr, p2, 2), v2, 2, "q");
        return val_make(type_list(type_prim(TY_FLOAT)), r);
    }

    /* rolling_sharpe/sortino/var/cvar (list, window, scalar): the #48
     * metrics applied to every window — (i8*, i64, double) -> fresh
     * float list with window-1 leading NANs. Window truncates via
     * lume_bi_ftoi, the scalar widens via lume_bi_float. */
    if (strcmp(bname, "rolling_sharpe") == 0 || strcmp(bname, "rolling_sortino") == 0 ||
        strcmp(bname, "rolling_var") == 0 || strcmp(bname, "rolling_cvar") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: %s() takes (list, window, scalar)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        Val w = cg_expr(g, n->as.call.args[1]);
        if (!w.v || !w.ty || (w.ty->kind != TY_INT && w.ty->kind != TY_FLOAT)) {
            ERRV(g, "line %zu: %s() needs a window size", n->line, bname);
        }
        if (w.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { w.v };
            w.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "wi");
        }
        Val s = cg_expr(g, n->as.call.args[2]);
        if (!s.v || !s.ty || (s.ty->kind != TY_INT && s.ty->kind != TY_FLOAT)) {
            ERRV(g, "line %zu: %s() needs a number for the third argument", n->line, bname);
        }
        if (s.ty->kind == TY_INT) {
            LLVMTypeRef p2[1] = { g->i64 };
            LLVMValueRef v2[1] = { s.v };
            s.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p2, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p2, 1), v2, 1, "sf");
        }
        const char *fn = NULL;
        if (strcmp(bname, "rolling_sharpe") == 0) fn = "lume_bi_rolling_sharpe";
        else if (strcmp(bname, "rolling_sortino") == 0) fn = "lume_bi_rolling_sortino";
        else if (strcmp(bname, "rolling_var") == 0) fn = "lume_bi_rolling_var";
        else fn = "lume_bi_rolling_cvar";
        LLVMTypeRef p3[3] = { g->i8ptr, g->i64, g->dbl };
        LLVMValueRef v3[3] = { a.v, w.v, s.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, p3, 3, 0),
            rt_decl(g, fn, g->i8ptr, p3, 3), v3, 3, "rq");
        return val_make(type_list(type_prim(TY_FLOAT)), r);
    }

    if (strcmp(bname, "ewma") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: ewma() takes (list, alpha)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: ewma() needs a list", n->line);
        Val p = cg_expr(g, n->as.call.args[1]);
        if (!p.v || !p.ty || (p.ty->kind != TY_INT && p.ty->kind != TY_FLOAT)) {
            ERRV(g, "line %zu: ewma() needs a number for alpha", n->line);
        }
        if (p.ty->kind == TY_INT) {
            LLVMTypeRef p1[1] = { g->i64 };
            LLVMValueRef v1[1] = { p.v };
            p.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p1, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
        }
        LLVMTypeRef p2[2] = { g->i8ptr, g->dbl };
        LLVMValueRef v2[2] = { a.v, p.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, p2, 2, 0),
            rt_decl(g, "lume_bi_ewma", g->i8ptr, p2, 2), v2, 2, "q");
        return val_make(type_list(type_prim(TY_FLOAT)), r);
    }

    /* Technical-indicator sequences (#54): rolling_max / rolling_min mirror
     * rolling_mean (one list + i64 window -> fresh float list); kdj /
     * williams_r / atr take three equal OHLC lists + i64 period (the three
     * i8* args follow the #53 multi-list shape); obv takes two equal lists.
     * kdj answers an opaque struct map, the rest a fresh float list. */
    if (strcmp(bname, "rolling_max") == 0 || strcmp(bname, "rolling_min") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes (list, window)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: %s() needs a list", n->line, bname);
        Val w = cg_expr(g, n->as.call.args[1]);
        if (!w.v || !w.ty || (w.ty->kind != TY_INT && w.ty->kind != TY_FLOAT)) {

            ERRV(g, "line %zu: %s() needs a window size", n->line, bname);
        }
        if (w.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { w.v };
            w.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "wi");
        }
        const char *fn = strcmp(bname, "rolling_max") == 0
                             ? "lume_bi_rolling_max" : "lume_bi_rolling_min";
        LLVMTypeRef p2[2] = { g->i8ptr, g->i64 };
        LLVMValueRef v2[2] = { a.v, w.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, p2, 2, 0),
            rt_decl(g, fn, g->i8ptr, p2, 2), v2, 2, "q");

        return val_make(type_list(type_prim(TY_FLOAT)), r);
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

            ERRV(g, "line %zu: %s() needs three lists", n->line, bname);
        }
        if (!p.v || !p.ty || (p.ty->kind != TY_INT && p.ty->kind != TY_FLOAT)) {

            ERRV(g, "line %zu: %s() needs a period", n->line, bname);
        }
        if (p.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { p.v };
            p.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "pi");
        }
        const char *fn = strcmp(bname, "kdj") == 0 ? "lume_bi_kdj"
                             : strcmp(bname, "williams_r") == 0
                                  ? "lume_bi_williams_r" : "lume_bi_atr";
        Type *rty = strcmp(bname, "kdj") == 0 ? type_anon_struct()
                                               : type_list(type_prim(TY_FLOAT));
        LLVMTypeRef p4[4] = { g->i8ptr, g->i8ptr, g->i8ptr, g->i64 };
        LLVMValueRef v4[4] = { a.v, b.v, c.v, p.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, p4, 4, 0),
            rt_decl(g, fn, g->i8ptr, p4, 4), v4, 4, "q");

        return val_make(rty, r);
    }

    if (strcmp(bname, "obv") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: obv() takes (close, volume)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST ||
            !b.v || !b.ty || b.ty->kind != TY_LIST) {

            ERRV(g, "line %zu: obv() needs two lists", n->line);
        }
        LLVMTypeRef p2[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef v2[2] = { a.v, b.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, p2, 2, 0),
            rt_decl(g, "lume_bi_obv", g->i8ptr, p2, 2), v2, 2, "q");

        return val_make(type_list(type_prim(TY_FLOAT)), r);
    }

    return (Val){ NULL, NULL };

    return (Val){ NULL, NULL };
}
