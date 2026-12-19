        /* vm_stats() -> the fixed 7-field map (SPEC §6.2). Zero arguments,
         * so it sits before the argc >= 1 block below. The shape lives in
         * tc_vm_stats_type() (shared with the checker and the sibling
         * emitter): without it `let s = vm_stats()` has no inferable type
         * and s["pid"] reads as an opaque obj. */
        if (strcmp(name, "vm_stats") == 0 && n->as.call.argc == 0)
            return tc_vm_stats_type();

        /* String tools (builtins_str.c interpreter parity) and the scalar
         * casts: the answer kind does not depend on the argument, so
         * `let parts = split(s, ",")` infers without an annotation the
         * way the interpreter's dynamic value already does. The accessor
         * forms str(m,"k") / int(m,"k") / float(m,"k") / bool(m,"k")
         * answer their own kind too (the field is resolved first, then
         * converted — builtins.c value_from_map). Kept in step with
         * llvm_cg_scan.inc. */
        if (n->as.call.argc >= 1) {
            if ((strcmp(name, "upper") == 0 || strcmp(name, "lower") == 0 ||
                 strcmp(name, "capitalize") == 0 || strcmp(name, "trim") == 0 ||
                 strcmp(name, "str") == 0 || strcmp(name, "string") == 0))
                return type_prim(TY_STRING);
            if (strcmp(name, "int") == 0) return type_prim(TY_INT);
            if (strcmp(name, "float") == 0) return type_prim(TY_FLOAT);
            if (strcmp(name, "bool") == 0) return type_prim(TY_BOOL);
            if (strcmp(name, "join") == 0 && n->as.call.argc >= 2)
                return type_prim(TY_STRING);
            if (strcmp(name, "replace") == 0 && n->as.call.argc == 3)
                return type_prim(TY_STRING);
            if (strcmp(name, "substr") == 0 &&
                n->as.call.argc >= 2 && n->as.call.argc <= 3)
                return type_prim(TY_STRING);
            if (strcmp(name, "len_chars") == 0 && n->as.call.argc == 1)
                return type_prim(TY_FLOAT); /* 码点计数（2026-12-19） */
            if (strcmp(name, "substr_chars") == 0 &&
                n->as.call.argc >= 2 && n->as.call.argc <= 3)
                return type_prim(TY_STRING);
            if (strcmp(name, "fmt_cents") == 0 && n->as.call.argc == 2)
                return type_prim(TY_STRING); /* P20-1 (2026-12-05) */
            if (strcmp(name, "split") == 0 && n->as.call.argc == 2)
                return type_list(type_prim(TY_STRING));
            if ((strcmp(name, "str_match") == 0 || strcmp(name, "regex") == 0) &&
                n->as.call.argc == 2)
                /* rows are boxed OBJ slots whose shape only exists at
                 * runtime — type them list(any), the same spelling a json()
                 * array parses to, so get(len/get/slot reads) infer and
                 * emit through the any-slot path on the native backends. */
                return type_list(any_type());
            /* multipart() rows are boxed OBJ slots with a runtime-only
             * shape, exactly like str_match / json() array rows. */
            if (strcmp(name, "multipart") == 0 && n->as.call.argc == 2)
                return type_list(any_type());
            if (strcmp(name, "contains") == 0 && n->as.call.argc == 2)
                return type_prim(TY_BOOL);
            /* crypt_verify / const_time_eq answer a bool (2026-11-04, P3):
             * without this the try(() => crypt_verify(...)) lambda's ret is
             * never pinned, the define falls back to void and the body's
             * `ret i1` no longer parses. Kept in step with llvm_cg_scan.inc. */
            if ((strcmp(name, "crypt_verify") == 0 ||
                 strcmp(name, "const_time_eq") == 0) && n->as.call.argc == 2)
                return type_prim(TY_BOOL);
            /* Crypt hash/encoding/signature bridges (2026-11-30): pin the
             * result type so `let x = sha256(...)` / `try(() => sha256(...))`
             * infer without an annotation. sha256/hmac/base64/ed25519
             * pubkey/sign and crypt_sha512 answer a string (hex or bytes);
             * ed25519_verify a bool; keypair a {sk,pk} map. Mirrors the
             * emitters in codegen_call.c and llvm_cg_call.inc. */
            if ((strcmp(name, "sha256") == 0 ||
                 strcmp(name, "hmac_sha256") == 0 ||
                 strcmp(name, "base64_encode") == 0 ||
                 strcmp(name, "base64_decode") == 0 ||
                 strcmp(name, "ed25519_pubkey") == 0 ||
                 strcmp(name, "ed25519_sign") == 0 ||
                 strcmp(name, "crypt_sha512") == 0))
                return type_prim(TY_STRING);
            /* url_encode / hex_decode / strftime answer a string, so
             * `let u = url_encode(slug)` and `try(() => hex_decode(h))` infer
             * without an annotation. Without this the try() result's `ok`
             * field has no codegen type and both backends refused the
             * documented catch-an-error pattern (2026-12-16). */
            if ((strcmp(name, "url_encode") == 0 ||
                 strcmp(name, "hex_decode") == 0 ||
                 strcmp(name, "strftime") == 0 ||
                 strcmp(name, "num_str") == 0))
                return type_prim(TY_STRING);
            if (strcmp(name, "ed25519_verify") == 0 && n->as.call.argc == 3)
                return type_prim(TY_BOOL);
            /* http_get(url, {opts?}) -> {ok,status,body,err} map (native
             * bridge in bridge_native.c). Unlike http_stream_*, this has no
             * emitter gate: http_get is an ordinary one-shot request. */
            if (strcmp(name, "http_get") == 0 &&
                n->as.call.argc >= 1 && n->as.call.argc <= 2) {
                /* Give the result a shape so get(r,"ok"/"status"/...) infers
                 * the same type the emitters read: ok is a bool (the bridge
                 * calls lume_map_put_b; reading it as int made `str(r.ok)`
                 * print "0"/"1" where the interpreter prints "false"/"true"),
                 * status an int, body/err strings. */
                Type *ht = type_anon_struct();
                type_add_member(ht, "ok", type_prim(TY_BOOL));
                type_add_member(ht, "status", type_prim(TY_INT));
                type_add_member(ht, "body", type_prim(TY_STRING));
                type_add_member(ht, "err", type_prim(TY_STRING));
                return ht;
            }
            if ((strcmp(name, "exp") == 0 || strcmp(name, "log") == 0 ||
                 strcmp(name, "ln") == 0))
                return type_prim(TY_FLOAT);
            /* Statistical CDFs / special functions: the interpreter and both
             * native emitters already know them (typecheck arity table,
             * codegen_call.c Bi table, rt.c lume_bi_* helpers); this is the
             * inference half — without it `let p = tdist_cdf(...)` needs an
             * explicit `: float` annotation (the P4 counter-example). */
            if ((strcmp(name, "normcdf") == 0 || strcmp(name, "norminv") == 0 ||
                 strcmp(name, "erf") == 0 ||
                 strcmp(name, "gamma") == 0 || strcmp(name, "lgamma") == 0 ||
                 strcmp(name, "igamma") == 0 || strcmp(name, "ibeta") == 0 ||
                 strcmp(name, "tdist_cdf") == 0 || strcmp(name, "chisq_cdf") == 0 ||
                 strcmp(name, "rand") == 0 || strcmp(name, "rand_range") == 0 ||
                 strcmp(name, "rand_normal") == 0 || strcmp(name, "rand_exponential") == 0 ||
                 strcmp(name, "rand_cauchy") == 0 || strcmp(name, "rand_gamma") == 0 ||
                 strcmp(name, "rand_beta") == 0 || strcmp(name, "rand_chisq") == 0 ||
                 strcmp(name, "rand_student_t") == 0 ||
                 strcmp(name, "rand_weibull") == 0 || strcmp(name, "rand_logistic") == 0 ||
                 strcmp(name, "rand_pareto") == 0 || strcmp(name, "rand_laplace") == 0 ||
                 strcmp(name, "rand_lognormal") == 0 || strcmp(name, "rand_gumbel") == 0 ||
                 strcmp(name, "rand_rayleigh") == 0 || strcmp(name, "rand_triangular") == 0 ||
                 strcmp(name, "rand_erlang") == 0 || strcmp(name, "rand_von_mises") == 0 ||
                 strcmp(name, "bs_call") == 0 || strcmp(name, "bs_put") == 0 ||
                 strcmp(name, "bs_delta_call") == 0 || strcmp(name, "bs_delta_put") == 0 ||
                 strcmp(name, "bs_gamma") == 0 || strcmp(name, "bs_vega") == 0 ||
                 strcmp(name, "z_test") == 0 || strcmp(name, "z_pvalue") == 0 ||
                 strcmp(name, "tstat") == 0 || strcmp(name, "ttest_p") == 0 ||
                 strcmp(name, "chisq_stat") == 0 || strcmp(name, "chisq_p") == 0 ||
                 strcmp(name, "f_stat") == 0 || strcmp(name, "f_pvalue") == 0))
                return type_prim(TY_FLOAT);
            /* Monte Carlo RNG integer flavours (2026-10-24): seed() returns
             * the seed it was given, rand_int() a bounded draw; the
             * distribution family (2026-10-25): rand_bool() answers 0/1,
             * rand_poisson() a count; inverse-transform (2026-10-26):
             * rand_geometric() a failure count; mixed (2026-10-27):
             * rand_binomial() a success count; advanced (2026-10-28):
             * rand_zipf() a Zipf draw, rand_negative_binomial() a failure
             * count. */
            if (strcmp(name, "seed") == 0 || strcmp(name, "rand_int") == 0 ||
                strcmp(name, "rand_bool") == 0 || strcmp(name, "rand_poisson") == 0 ||
                strcmp(name, "rand_geometric") == 0 || strcmp(name, "rand_binomial") == 0 ||
                strcmp(name, "rand_zipf") == 0 || strcmp(name, "rand_negative_binomial") == 0)
                return type_prim(TY_INT);
            /* Quant builtins (2026-10-24): the scalar statistics answer a
             * float; the rolling helpers and ewma build fresh float lists;
             * linreg() a struct map. Kept in step with llvm_cg_scan.inc. */
            if ((strcmp(name, "mean") == 0 || strcmp(name, "variance") == 0 ||
                 strcmp(name, "stddev") == 0 || strcmp(name, "median") == 0 ||
                 strcmp(name, "percentile") == 0 || strcmp(name, "covariance") == 0 ||
                 strcmp(name, "correlation") == 0 || strcmp(name, "max_drawdown") == 0 ||
                 strcmp(name, "skew") == 0 || strcmp(name, "kurtosis") == 0 ||
                 strcmp(name, "bootstrap_se_mean") == 0 || strcmp(name, "value_at_risk") == 0 ||
                 strcmp(name, "expected_shortfall") == 0 || strcmp(name, "sharpe_ratio") == 0 ||
                 strcmp(name, "sortino_ratio") == 0 ||
                 strcmp(name, "information_ratio") == 0 || strcmp(name, "calmar_ratio") == 0 ||
                 strcmp(name, "autocorrelation") == 0 || strcmp(name, "treynor_ratio") == 0 ||
                 strcmp(name, "omega_ratio") == 0 ||
                 strcmp(name, "spearman") == 0 || strcmp(name, "ic") == 0 ||
                 strcmp(name, "annualized_return") == 0 ||
                 strcmp(name, "geometric_return") == 0 ||
                 strcmp(name, "annualized_volatility") == 0 ||
                 strcmp(name, "cumulative_return") == 0 ||
                 strcmp(name, "semivariance") == 0 ||
                 strcmp(name, "kelly_fraction") == 0 ||
                 strcmp(name, "profit_factor") == 0 || strcmp(name, "win_rate") == 0 ||
                 strcmp(name, "avg_win") == 0 || strcmp(name, "avg_loss") == 0 ||
                 strcmp(name, "max_consecutive_losses") == 0))
                return type_prim(TY_FLOAT);
            if (strcmp(name, "pct_change") == 0 || strcmp(name, "rolling_mean") == 0 ||
                strcmp(name, "rolling_stddev") == 0 || strcmp(name, "ewma") == 0 ||
                strcmp(name, "shuffle") == 0 || strcmp(name, "rank") == 0 ||
                strcmp(name, "sim_gbm") == 0 || strcmp(name, "sim_bridge") == 0 ||
                strcmp(name, "sim_ou") == 0 || strcmp(name, "sim_merton") == 0 ||
                strcmp(name, "sim_portfolio") == 0 ||
                strcmp(name, "rand_dirichlet") == 0 || strcmp(name, "rand_binormal") == 0 ||
                strcmp(name, "rand_gauss_copula") == 0 || strcmp(name, "rand_t_copula") == 0 ||
                strcmp(name, "bootstrap_mean_ci") == 0 || strcmp(name, "bootstrap_median_ci") == 0 ||
                strcmp(name, "bootstrap_stddev_ci") == 0 ||
                strcmp(name, "rolling_sharpe") == 0 || strcmp(name, "rolling_sortino") == 0 ||
                strcmp(name, "rolling_var") == 0 || strcmp(name, "rolling_cvar") == 0 ||
                strcmp(name, "rsi") == 0 || strcmp(name, "rolling_max") == 0 ||
                strcmp(name, "rolling_min") == 0 || strcmp(name, "williams_r") == 0 ||
                strcmp(name, "atr") == 0 || strcmp(name, "obv") == 0)
                return type_list(type_prim(TY_FLOAT));
            /* rand_multinomial (2026-10-28) builds a fresh int list: the
             * success counts per category. */
            if (strcmp(name, "rand_multinomial") == 0)
                return type_list(type_prim(TY_INT));
            if (strcmp(name, "linreg") == 0 || strcmp(name, "macd") == 0 ||
                strcmp(name, "bollinger") == 0 || strcmp(name, "alpha_beta") == 0 ||
                strcmp(name, "kdj") == 0)
                return type_anon_struct();
        }

