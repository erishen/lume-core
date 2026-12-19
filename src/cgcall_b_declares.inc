/* cgcall_b_declares.inc — emit_builtin_declares (extern declarations for the table) + emit_get_call
 *
 *  codegen_call.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_call.c, build/codegen_call.o 要重建 —— 见
 *  Makefile 的 CG_CALL_INCS。
 */

void emit_builtin_declares(CG *g)
{
    EMIT(g, "; runtime helpers (src/rt.c)\n");
    for (size_t i = 0; i < sizeof BUILTINS / sizeof BUILTINS[0]; i++) {
        const Bi *b = &BUILTINS[i];
        if (b->fn_i) {
            EMIT(g, "declare %s @%s(", b->rty_i, b->fn_i);
            for (int k = 0; k < b->np_i; k++)
                EMIT(g, "%s%s", k ? ", " : "", b->pty_i);
            EMIT(g, ")\n");
        }
        if (b->fn_f) {
            EMIT(g, "declare %s @%s(", b->rty_f, b->fn_f);
            for (int k = 0; k < b->np_f; k++)
                EMIT(g, "%s%s", k ? ", " : "", b->pty_f);
            EMIT(g, ")\n");
        }
    }
    /* Conversion and concatenation: what they take depends on the operand kind,
     * so they cannot sit in the table above. */
    EMIT(g, "declare i8* @lume_bi_str_i64(i64)\n");
    EMIT(g, "declare i8* @lume_bi_str_double(double)\n");
    EMIT(g, "declare i8* @lume_bi_str_bool(i64)\n");
    EMIT(g, "declare i8* @lume_bi_cat(i8*, i8*, i64)\n");
    EMIT(g, "declare i8* @lume_rt_to_json_obj(i8*)\n");
    EMIT(g, "declare i8* @lume_rt_quote_str(i8*)\n");
    EMIT(g, "declare i64 @lume_bi_int(double)\n");
    EMIT(g, "declare double @lume_bi_float(i64)\n");
    EMIT(g, "declare i64 @lume_bi_len_s(i8*)\n");
    /* Arithmetic guards: both operators raise the interpreter's runtime error
     * on a zero divisor instead of answering inf / trapping on srem. */
    EMIT(g, "declare i8* @lume_bi_num_str_i(i64)\n");
    EMIT(g, "declare i8* @lume_bi_num_str_f(double)\n");
    EMIT(g, "declare double @lume_div_guard(double, double)\n");
    EMIT(g, "declare i64 @lume_mod_guard(i64, i64)\n");

    /* String tools (interpreter parity, builtins_str.c / builtins.c): string
     * parameters keep these out of the numeric table above, so they are
     * declared here and dispatched by name in cg_builtin. split/str_match
     * hand back a list (i8* to a LumeList), join/replace/substr a string. */
    EMIT(g, "declare i8* @lume_bi_upper(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_lower(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_capitalize(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_trim(i8*)\n");
    EMIT(g, "declare i64 @lume_bi_contains(i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_bi_split(i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_bi_join(i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_bi_replace(i8*, i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_bi_substr(i8*, i64, i64)\n");
    EMIT(g, "declare double @lume_bi_len_chars(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_substr_chars(i8*, i64, i64)\n");
    /* String encodings and time formatting: the interpreter has carried
     * url_encode since 2026-12-12 and hex_decode since 2026-11-28, and
     * SPEC §6.1 documents strftime with no interpreter-only caveat. Both
     * emitters refused all three as unknown functions until 2026-12-16. */
    EMIT(g, "declare i8* @lume_bi_url_encode(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_hex_decode(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_strftime(i8*, i64)\n");
    /* fmt_cents(cents, decimals) -> fixed-decimal string (P20-1, 2026-12-05);
     * two i64 params, string out — rides the substr branch shape. */
    EMIT(g, "declare i8* @lume_bi_fmt_cents(i64, i64)\n");
    EMIT(g, "declare i8* @lume_bi_str_match(i8*, i8*)\n");
    /* multipart() -> list of dynamic part maps (2026-11-09, P13) */
    EMIT(g, "declare i8* @lume_bi_multipart(i8*, i8*)\n");
    /* P3 password verification (2026-11-04): both helpers return i64 so the
     * bool emitters can truncate to i1 the way contains()/sql_tx_* do. */
    EMIT(g, "declare i64 @lume_bi_crypt_verify(i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_bi_const_time_eq(i8*, i8*)\n");
    /* Crypt hash/encoding/signature bridges (2026-11-30): pure-C cores in
     * src/compat linked by backend.c; see rt.c section 18. */
    EMIT(g, "declare i8* @lume_bi_sha256(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_hmac_sha256(i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_bi_base64_encode(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_base64_decode(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_ed25519_pubkey(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_ed25519_sign(i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_bi_ed25519_verify(i8*, i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_bi_ed25519_keypair()\n");
    EMIT(g, "declare i8* @lume_bi_crypt_sha512(i8*)\n");
    /* http_get(url, opts?) -> {ok,status,body,err} map (bridge_native.c). */
    EMIT(g, "declare i8* @lume_bi_http_get(i8*, i8*)\n");
    EMIT(g, "declare double @lume_bi_exp(double)\n");
    /* Monte Carlo RNG (2026-10-24, rt.c): deterministic PCG32 behind the
     * default seed; rand() takes no arguments, so it cannot ride the
     * numeric table path — declared here, dispatched in cg_builtin. */
    EMIT(g, "declare i64 @lume_bi_seed(i64)\n");
    EMIT(g, "declare double @lume_bi_rand()\n");
    EMIT(g, "declare double @lume_bi_rand_range(double, double)\n");
    EMIT(g, "declare i64 @lume_bi_rand_int(i64, i64)\n");
    EMIT(g, "declare double @lume_bi_rand_normal(double, double)\n");
    EMIT(g, "declare i64 @lume_bi_rand_bool(double)\n");
    EMIT(g, "declare double @lume_bi_rand_exponential(double)\n");
    EMIT(g, "declare i64 @lume_bi_rand_poisson(double)\n");
    EMIT(g, "declare i8* @lume_bi_shuffle(i8*)\n");
    EMIT(g, "declare double @lume_bi_rand_cauchy(double, double)\n");
    EMIT(g, "declare double @lume_bi_rand_gamma(double, double)\n");
    EMIT(g, "declare double @lume_bi_rand_beta(double, double)\n");
    EMIT(g, "declare double @lume_bi_rand_chisq(double)\n");
    EMIT(g, "declare double @lume_bi_rand_student_t(double)\n");
    EMIT(g, "declare i64 @lume_bi_rand_geometric(double)\n");
    EMIT(g, "declare double @lume_bi_rand_weibull(double, double)\n");
    EMIT(g, "declare double @lume_bi_rand_logistic(double, double)\n");
    EMIT(g, "declare double @lume_bi_rand_pareto(double, double)\n");
    EMIT(g, "declare double @lume_bi_rand_laplace(double, double)\n");
    EMIT(g, "declare i64 @lume_bi_rand_binomial(i64, double)\n");
    EMIT(g, "declare i64 @lume_bi_rand_zipf(i64, double)\n");
    EMIT(g, "declare i64 @lume_bi_rand_negative_binomial(i64, double)\n");
    EMIT(g, "declare double @lume_bi_rand_erlang(i64, double)\n");
    EMIT(g, "declare double @lume_bi_rand_von_mises(double, double)\n");
    EMIT(g, "declare i8* @lume_bi_rand_multinomial(i64, i8*)\n");
    EMIT(g, "declare i8* @lume_bi_sim_gbm(double, double, double, double, i64)\n");
    EMIT(g, "declare i8* @lume_bi_rand_dirichlet(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_rand_binormal(double, double, double, double, double, i64)\n");
    EMIT(g, "declare i8* @lume_bi_rand_gauss_copula(double, i64)\n");
    EMIT(g, "declare i8* @lume_bi_rand_t_copula(double, double, i64)\n");
    EMIT(g, "declare i8* @lume_bi_bootstrap_mean_ci(i8*, double, double)\n");
    EMIT(g, "declare i8* @lume_bi_bootstrap_median_ci(i8*, double, double)\n");
    EMIT(g, "declare i8* @lume_bi_bootstrap_stddev_ci(i8*, double, double)\n");
    EMIT(g, "declare double @lume_bi_bootstrap_se_mean(i8*, double)\n");
    EMIT(g, "declare double @lume_bi_value_at_risk(i8*, double)\n");
    EMIT(g, "declare double @lume_bi_expected_shortfall(i8*, double)\n");
    EMIT(g, "declare double @lume_bi_sharpe_ratio(i8*, double)\n");
    EMIT(g, "declare double @lume_bi_sortino_ratio(i8*, double)\n");
    EMIT(g, "declare i8* @lume_bi_sim_bridge(double, double, double, double, i64)\n");
    EMIT(g, "declare i8* @lume_bi_sim_ou(double, double, double, double, double, i64)\n");
    EMIT(g, "declare i8* @lume_bi_sim_merton(double, double, double, double, double, double, double, i64)\n");
    EMIT(g, "declare i8* @lume_bi_sim_portfolio(i8*, i8*)\n");
    EMIT(g, "declare double @lume_bi_bs_call(double, double, double, double, double)\n");
    EMIT(g, "declare double @lume_bi_bs_put(double, double, double, double, double)\n");
    EMIT(g, "declare double @lume_bi_bs_delta_call(double, double, double, double, double)\n");
    EMIT(g, "declare double @lume_bi_bs_delta_put(double, double, double, double, double)\n");
    EMIT(g, "declare double @lume_bi_bs_gamma(double, double, double, double, double)\n");
    EMIT(g, "declare double @lume_bi_bs_vega(double, double, double, double, double)\n");
    EMIT(g, "declare double @lume_bi_z_test(i8*, double, double)\n");
    EMIT(g, "declare double @lume_bi_tstat(i8*, double)\n");
    EMIT(g, "declare double @lume_bi_chisq_stat(i8*, i8*)\n");
    EMIT(g, "declare double @lume_bi_f_stat(i8*, i8*)\n");
    EMIT(g, "declare double @lume_bi_rand_lognormal(double, double)\n");
    EMIT(g, "declare double @lume_bi_rand_gumbel(double, double)\n");
    EMIT(g, "declare double @lume_bi_rand_rayleigh(double)\n");
    EMIT(g, "declare double @lume_bi_rand_triangular(double, double)\n");
    EMIT(g, "declare double @lume_bi_log(double)\n");
    EMIT(g, "declare i64 @lume_bi_parse_i64(i8*)\n");
    EMIT(g, "declare double @lume_bi_parse_double(i8*)\n");
    EMIT(g, "declare i64 @lume_bi_bool_s(i8*)\n");
    EMIT(g, "declare i64 @lume_bi_bool_i(i64)\n");
    EMIT(g, "declare i64 @lume_bi_bool_f(double)\n");
    EMIT(g, "declare i64 @lume_bi_bool_obj(i8*)\n");
    EMIT(g, "declare i64 @lume_bi_bool_slot(i8*)\n");

    /* Lists and maps are heap objects the same shape the interpreter hands
     * out, so they travel as opaque pointers. */
    /* One declaration per helper src/rt.c defines. A missing line here does not
     * fail loudly at emit time — it surfaces as "use of undefined value
     * '@lume_list_push_i'" from clang, which names the helper but not why it
     * is missing, so keep this list and rt.c in lockstep. */
    EMIT(g, "; list / map runtime (src/rt.c)\n");
    EMIT(g, "declare i8* @lume_list_new()\n");
    EMIT(g, "declare i64 @lume_list_len(i8*)\n");
    EMIT(g, "declare i64 @lume_list_push_i(i8*, i64)\n");
    EMIT(g, "declare i64 @lume_list_push_b(i8*, i64)\n");
    EMIT(g, "declare i64 @lume_list_push_f(i8*, double)\n");
    EMIT(g, "declare i64 @lume_list_push_s(i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_list_push_obj(i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_list_at_i(i8*, i64)\n");
    EMIT(g, "declare double @lume_list_at_f(i8*, i64)\n");
    EMIT(g, "declare i8* @lume_list_at_s(i8*, i64)\n");
    EMIT(g, "declare i8* @lume_list_at_obj(i8*, i64)\n");
    EMIT(g, "declare i8* @lume_list_at_slot(i8*, i64)\n");
    EMIT(g, "declare i64 @lume_list_print(i8*)\n");
    EMIT(g, "declare void @lume_list_sort(i8*)\n");
    /* Quant builtins (2026-10-24): list-argument statistics / time-series
     * helpers. They live outside the numeric BUILTINS table (sort()'s
     * pattern — a list argument cannot travel through the i64/double
     * columns), so their signatures are declared here. */
    EMIT(g, "declare double @lume_bi_mean(i8*)\n");
    EMIT(g, "declare double @lume_bi_variance(i8*)\n");
    EMIT(g, "declare double @lume_bi_stddev(i8*)\n");
    EMIT(g, "declare double @lume_bi_median(i8*)\n");
    EMIT(g, "declare double @lume_bi_percentile(i8*, double)\n");
    EMIT(g, "declare double @lume_bi_covariance(i8*, i8*)\n");
    EMIT(g, "declare double @lume_bi_correlation(i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_bi_linreg(i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_bi_alpha_beta(i8*, i8*, double)\n");
    EMIT(g, "declare double @lume_bi_information_ratio(i8*, i8*)\n");
    EMIT(g, "declare double @lume_bi_calmar_ratio(i8*)\n");
    EMIT(g, "declare double @lume_bi_autocorrelation(i8*, i64)\n");
    EMIT(g, "declare double @lume_bi_treynor_ratio(i8*, i8*, double)\n");
    EMIT(g, "declare double @lume_bi_omega_ratio(i8*, double)\n");
    EMIT(g, "declare i8* @lume_bi_rank(i8*)\n");
    EMIT(g, "declare double @lume_bi_spearman(i8*, i8*)\n");
    EMIT(g, "declare double @lume_bi_ic(i8*, i8*, i64)\n");
    EMIT(g, "declare double @lume_bi_annualized_return(i8*)\n");
    EMIT(g, "declare double @lume_bi_geometric_return(i8*)\n");
    EMIT(g, "declare double @lume_bi_annualized_volatility(i8*)\n");
    EMIT(g, "declare double @lume_bi_sharpe_annualized(i8*, double)\n");
    EMIT(g, "declare double @lume_bi_cumulative_return(i8*)\n");
    EMIT(g, "declare double @lume_bi_semivariance(i8*)\n");
    EMIT(g, "declare double @lume_bi_downside_deviation(i8*, double)\n");
    EMIT(g, "declare double @lume_bi_param_var(i8*, double)\n");
    EMIT(g, "declare double @lume_bi_kelly_fraction(i8*)\n");
    EMIT(g, "declare double @lume_bi_profit_factor(i8*)\n");
    EMIT(g, "declare double @lume_bi_win_rate(i8*)\n");
    EMIT(g, "declare double @lume_bi_avg_win(i8*)\n");
    EMIT(g, "declare double @lume_bi_avg_loss(i8*)\n");
    EMIT(g, "declare double @lume_bi_max_consecutive_losses(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_pct_change(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_matmul(i8*, i8*)\n");
    EMIT(g, "declare double @lume_bi_max_drawdown(i8*)\n");
    EMIT(g, "declare double @lume_bi_skew(i8*)\n");
    EMIT(g, "declare double @lume_bi_kurtosis(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_rolling_mean(i8*, i64)\n");
    EMIT(g, "declare i8* @lume_bi_rolling_stddev(i8*, i64)\n");
    EMIT(g, "declare i8* @lume_bi_rsi(i8*, i64)\n");
    EMIT(g, "declare i8* @lume_bi_macd(i8*, i64, i64, i64)\n");
    EMIT(g, "declare i8* @lume_bi_bollinger(i8*, i64, double)\n");
    EMIT(g, "declare i8* @lume_bi_rolling_max(i8*, i64)\n");
    EMIT(g, "declare i8* @lume_bi_rolling_min(i8*, i64)\n");
    EMIT(g, "declare i8* @lume_bi_kdj(i8*, i8*, i8*, i64)\n");
    EMIT(g, "declare i8* @lume_bi_williams_r(i8*, i8*, i8*, i64)\n");
    EMIT(g, "declare i8* @lume_bi_atr(i8*, i8*, i8*, i64)\n");
    EMIT(g, "declare i8* @lume_bi_obv(i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_bi_rolling_sharpe(i8*, i64, double)\n");
    EMIT(g, "declare i8* @lume_bi_rolling_sortino(i8*, i64, double)\n");
    EMIT(g, "declare i8* @lume_bi_rolling_var(i8*, i64, double)\n");
    EMIT(g, "declare i8* @lume_bi_rolling_cvar(i8*, i64, double)\n");
    EMIT(g, "declare i8* @lume_bi_ewma(i8*, double)\n");
    EMIT(g, "declare i64 @lume_bi_ftoi(double)\n");

    EMIT(g, "declare i8* @lume_map_new()\n");
    EMIT(g, "declare i64 @lume_map_len(i8*)\n");
    EMIT(g, "declare i64 @lume_map_put_i(i8*, i8*, i64)\n");
    EMIT(g, "declare i64 @lume_map_put_b(i8*, i8*, i64)\n");
    EMIT(g, "declare i64 @lume_map_put_f(i8*, i8*, double)\n");
    EMIT(g, "declare i64 @lume_map_put_s(i8*, i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_map_put_obj(i8*, i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_map_put_slot(i8*, i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_map_clone(i8*)\n");    EMIT(g, "declare i64 @lume_map_get_i(i8*, i8*, i64)\n");
    EMIT(g, "declare double @lume_map_get_f(i8*, i8*, double)\n");
    EMIT(g, "declare i8* @lume_map_get_s(i8*, i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_map_get_obj(i8*, i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_map_get_slot(i8*, i8*, i8*)\n");
    /* Cast accessors (int/float/str on a map + key): the interpreter's
     * value_from_map table, answering in the cast's own type whatever
     * the field holds — see emit_acc_call below. */
    EMIT(g, "declare i64 @lume_map_acc_i(i8*, i8*, i64)\n");
    EMIT(g, "declare double @lume_map_acc_f(i8*, i8*, double)\n");
    EMIT(g, "declare i8* @lume_map_acc_s(i8*, i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_map_acc_b(i8*, i8*, i64)\n");
    EMIT(g, "declare i64 @lume_map_has(i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_str_eq(i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_value_eq(i8*, i8*)\n");   /* structural, SPEC 1.8 */
    EMIT(g, "declare i64 @lume_any_eq(i8*, i8*)\n");     /* any vs i8*-lowered */
    /* any vs a scalar literal: the scalar is boxed by the runtime helper */
    EMIT(g, "declare i64 @lume_any_eq_i64(i8*, i64)\n");
    EMIT(g, "declare i64 @lume_any_eq_f64(i8*, double)\n");
    EMIT(g, "declare i64 @lume_any_eq_str(i8*, i8*)\n");
    /* Index syntax (SPEC 6.2): one entry point per result shape, each deciding
     * list-vs-map at run time because the emitter cannot always tell. */
    EMIT(g, "declare i64 @lume_index_int(i8*, i64, i8*)\n");
    EMIT(g, "declare double @lume_index_float(i8*, i64, i8*)\n");
    EMIT(g, "declare i8* @lume_index_ptr(i8*, i64, i8*)\n");
    EMIT(g, "declare i8* @lume_index_slot(i8*, i64, i8*)\n");
    EMIT(g, "declare i64 @lume_index_failed()\n");
    EMIT(g, "declare void @lume_index_error(i8*)\n");
    EMIT(g, "declare i8* @lume_map_key_at(i8*, i64)\n");
    EMIT(g, "declare i8* @lume_map_keys(i8*)\n");
    EMIT(g, "declare i8* @lume_range(double, double, double)\n");
    EMIT(g, "declare i64 @lume_map_print(i8*)\n");
    /* Tagged-any values (json(), for-in over a list<any>): these unpack a
     * boxed LumeSlot* (src/rt.c) before the typed read or serialization. */
    EMIT(g, "declare i8* @lume_json_parse(i8*, i8*, i64)\n");
    EMIT(g, "declare i8* @lume_slot_str(i8*)\n");
    EMIT(g, "declare i8* @lume_slot_str_scalar(i8*)\n");
    EMIT(g, "declare i64 @lume_slot_get_i(i8*, i8*, i64)\n");
    EMIT(g, "declare double @lume_slot_get_f(i8*, i8*, double)\n");
    EMIT(g, "declare i8* @lume_slot_get_s(i8*, i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_slot_get_obj(i8*, i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_slot_get_any(i8*, i8*, i8*)\n");
    /* The same cast accessors on a tagged-any receiver (json(), for-in). */
    EMIT(g, "declare i64 @lume_slot_acc_i(i8*, i8*, i64)\n");
    EMIT(g, "declare double @lume_slot_acc_f(i8*, i8*, double)\n");
    EMIT(g, "declare i8* @lume_slot_acc_s(i8*, i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_slot_acc_b(i8*, i8*, i64)\n");
    EMIT(g, "declare i64 @lume_slot_len(i8*)\n");
    EMIT(g, "declare i8* @lume_slot_at(i8*, i64)\n");
    EMIT(g, "declare i8* @lume_slot_at_key(i8*, i8*)\n");

    /* Closures (SPEC 4.8): the box a lambda literal builds and every call
     * site unwraps. The record layout lives in src/rt.c (LumeClosure). */
    EMIT(g, "; closures (src/rt.c)\n");
    EMIT(g, "declare i8* @lume_closure_make(i8*, i8*)\n");

    /* try(fn) (SPEC 6.3): the runtime records the first recoverable error
     * inside try() instead of exiting, and hands it back to the wrapper. */
    EMIT(g, "declare void @lume_error_begin()\n");
    EMIT(g, "declare i8* @lume_error_end()\n");
    /* Copies the message into a real lume string (NULL when nothing fired):
     * the map holds the pointer without copying, so the raw static buffer
     * lume_error_end() returns is not storable as a value string. */
    EMIT(g, "declare i8* @lume_error_end_str()\n");
    EMIT(g, "declare void @lume_error_set(i8*)\n");

    /* Native server runtime (src/bridge_native.c): the FFI surface that
     * server{}/route handlers/run() lower onto. SrvReq's layout is a
     * contract with bridge_native.c (four pointers then one i64). */
    EMIT(g, "; native server runtime (src/bridge_native.c)\n");
    EMIT(g, "declare i8* @lume_bi_env(i8*)\n");
    /* vm_stats(): a fresh LumeMap* (src/rt_09_sys.inc). Opaque i8* here,
     * typed type_anon_struct() at the call site so keyed reads use the map
     * getters. */
    EMIT(g, "declare i8* @lume_bi_vm_stats()\n");
    /* File builtins (SPEC §6.2): read_file returns a string-or-null,
     * write_file/lock_file are booleans, unlock_file releases the lock.
     * Declared here because they take string parameters and therefore sit
     * outside the numeric builtin table. */
    EMIT(g, "declare i8* @lume_bi_read_file(i8*)\n");
    EMIT(g, "declare i64 @lume_bi_write_file(i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_bi_mkdir(i8*)\n");
    EMIT(g, "declare i64 @lume_bi_unlink(i8*)\n");
    EMIT(g, "declare i64 @lume_bi_rename(i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_bi_lock_file(i8*, i64)\n");
    EMIT(g, "declare i64 @lume_bi_unlock_file()\n");
    /* files(dir, recurse) and the length read its truthy second argument
     * needs (value_truthy of a string is len > 0, and the length only lives
     * in the string header). */
    EMIT(g, "declare i8* @lume_bi_files(i8*, i64)\n");
    EMIT(g, "declare i64 @lume_bi_str_len(i8*)\n");
    EMIT(g, "%%struct.SrvReq = type { i8*, i8*, i8*, i8*, i64, i8* }\n");
    EMIT(g, "declare void @lume_srv_init(i8*, i64)\n");
    EMIT(g, "declare void @lume_srv_route(i8*, i8*, void (%%struct.SrvReq*, i8**, i64*, i32*)*)\n");
    EMIT(g, "declare void @lume_srv_default_handler(%%struct.SrvReq*, i8**, i64*, i32*)\n");
    EMIT(g, "declare void @lume_srv_run()\n");
    EMIT(g, "declare i8* @lume_srv_qp(i8*, i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_srv_atoi(i8*)\n");
    EMIT(g, "declare void @lume_srv_json_begin(i8**, i64*)\n");
    EMIT(g, "declare void @lume_srv_json_key(i8**, i64*, i8*)\n");
    EMIT(g, "declare void @lume_srv_json_str(i8**, i64*, i8*)\n");
    EMIT(g, "declare void @lume_srv_json_int(i8**, i64*, i64)\n");
    EMIT(g, "declare void @lume_srv_json_bool(i8**, i64*, i32)\n");
    EMIT(g, "declare void @lume_srv_json_end(i8**, i64*)\n");

    /* Native SQLite runtime (src/bridge_native.c, compiled only when the
     * build probed libsqlite3): sql_query returns a row-list (i8* to a
     * LumeList) or null on error; sql_write returns the affected count
     * (-1 on error); tx handles are opaque i8* (heap LumeSqlTx). */
#if LUME_HAS_SQLITE
    EMIT(g, "; native sqlite runtime (src/bridge_native.c)\n");
    EMIT(g, "declare i8* @lume_bi_sql_query(i8*, i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_bi_sql_write(i8*, i8*, i8*)\n");
    EMIT(g, "declare i8* @lume_bi_sql_tx_begin(i8*)\n");
    EMIT(g, "declare i8* @lume_bi_sql_tx_query(i8*, i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_bi_sql_tx_exec(i8*, i8*, i8*)\n");
    EMIT(g, "declare i64 @lume_bi_sql_tx_commit(i8*)\n");
    EMIT(g, "declare i64 @lume_bi_sql_tx_rollback(i8*)\n");
#endif
}

/* Release the operand temporaries an emit has already produced. Every one of
 * them is a malloc'd IR name (a literal's %s constant, a temp), so a refusal
 * that returns without dropping them leaks -- the fuzzer caught exactly that
 * on `get(m, k, "d")` over an any-list receiver, three 4-byte %s constants
 * left behind by the early ERRV. Clears each slot, so a branch that already
 * consumed one can still call this. */
static void drop_vals(Val *a, Val *b, Val *c)
{
    free(a->v); a->v = NULL;
    free(b->v); b->v = NULL;
    if (c) { free(c->v); c->v = NULL; }
}

/* get(m, k[, default]) emission — the shared core of the get() branch in
 * cg_builtin and of the str()/int()/float()/stringify()/json() accessor
 * shorthand: the interpreter spells str(m, k[, d]) as str(get(m, k[, d]))
 * (builtins.c value_from_map), so the casts desugar to a get() read here
 * too. dnode == NULL is the two-argument form. Kept in step with the llvm
 * emitter's copy in llvm_cg_call.inc. */
static Val emit_get_call(CG *g, Node *mnode, Node *knode, Node *dnode,
                         size_t line)
{
    Val m = cg_expr(g, mnode);
    Val k = cg_expr(g, knode);
    Val d = dnode ? cg_expr(g, dnode) : (Val){ NULL, NULL, 0 };
    if (!m.v || !k.v) {
        drop_vals(&m, &k, &d);
        ERRV(g, "line %zu: get() needs a map, a key and a scalar default", line);
    }

    /* The key's value shape, resolved while the receiver still carries its
     * declared field list: boxing a named struct into a map below keeps the
     * field names only at runtime, so the shape has to be read off the SDef
     * first. NULL for an any/list receiver (map_key_shape needs a struct). */
    Type *shape = map_key_shape(g, &m, knode);

    /* A named struct is a raw GEP struct with no runtime map header, so the
     * lume_map_get_* getters would read its first field as the header — a
     * type confusion that segfaulted both native backends on get(p, "f")
     * while the interpreter answered correctly. Box it into a real map
     * first, the conversion print()/str() already use for named structs. */
    if (m.ty && m.ty->name) {
        struct_addr(g, &m);
        Val mm = emit_struct_to_map(g, m.v, m.ty);
        if (!mm.v) {
            free(m.v); free(k.v); free(d.v);
            ERRV(g, "line %zu: get() cannot read struct '%s'",
                 line, m.ty->name);
        }
        free(m.v);
        m.v = mm.v;
        m.ty = mm.ty;
    }

    /* The flavour follows the *shape* of the key when the map's static
     * type declares it: the value at that key is always the declared
     * type. A default of a different type could only ever fire for an
     * absent key, so it is refused here rather than silently reading the
     * slot through the wrong getter. Without a shape the flavour follows
     * the *default* — so an unannotated get(m, k) in a bool context stays
     * an int read rather than silently becoming a string — and the int
     * read when neither says (an absent key then reads as the zero of
     * that flavour, spelled below). */
    const char *fn = "lume_map_get_i";
    Type *rty = type_prim(TY_INT);
    /* A bool-typed read answers i1, like every other bool in the IR: the
     * getters are the integer ones, so the result is narrowed below. Leaving
     * it as an i64 made `str(get(m, "b"))` print "1" where the interpreter
     * prints "true" -- the whole Result surface (str(r.ok), json(r)) differed
     * on a byte-for-byte comparison of the three backends. */
    int want_bool = 0;
    if (m.ty && m.ty->kind == TY_ANY &&
        knode && knode->type == N_LITERAL && knode->as.lit.kind == LIT_NUM &&
        !knode->as.lit.is_float) {
        /* An any receiver with an integer key is a list-element read —
         * get(j, 0) on a json array, a str_match list. The receiver is a
         * boxed LumeSlot*; lume_slot_at takes (slot, i64) and returns a
         * boxed slot, so the read is always `any`. A default would need
         * the absent-key fallback the slot helper does not offer, so the
         * three-argument form is refused rather than silently misread.
         * Kept in step with the llvm emitter's copy. */
        if (d.v) {
            drop_vals(&m, &k, &d);
            ERRV(g, "line %zu: get() on an any list with a default is not "
                    "supported on the native backends", line);
        }
        Val r = rt_call(g, type_prim(TY_ANY), "lume_slot_at",
                        "i8* %s, i64 %s", m.v, k.v);
        drop_vals(&m, &k, &d);
        if (!r.v) ERRV(g, "line %zu: get() failed", line);
        return r;
    }
    /* Key typing, gated before any call is emitted: get() reads a map by
     * string key and a list by int index. The interpreter reports the
     * mismatch at runtime ("expected string argument" / "list index must
     * be a number"), but the emitters handed the operand's own width to a
     * fixed helper signature, so get({a:1}, 2) reached clang as "Call
     * parameter type does not match" and the libLLVM lane died on verify --
     * the same class of hole keys()/read_file() had (2026-12-16).
     * A float index is truncated rather than refused, because the
     * interpreter truncates too (get([1,2], 1.0) is 2). The any-receiver
     * integer-literal read above is already settled; everything else that
     * is not a list needs a string key. Kept in step with the llvm copy. */
    {
        int list_recv = m.ty && m.ty->kind == TY_LIST;
        if (list_recv && k.ty && k.ty->kind == TY_FLOAT)
            k = coerce(g, type_prim(TY_INT), k, line);
        if (!k.ty || k.ty->kind != (list_recv ? TY_INT : TY_STRING)) {
            drop_vals(&m, &k, &d);
            ERRV(g, "line %zu: get() needs %s", line,
                 list_recv ? "an int index" : "a string key");
        }
    }
    if (m.ty && m.ty->kind == TY_ANY) {
        /* An any-typed map operand: the value is a boxed LumeSlot* whose
         * tag only exists at runtime, so the read must unpack the slot
         * before the lookup (lume_slot_get_* in src/rt.c). There is no
         * static shape to consult, so the flavour follows the default's
         * static type; without a concrete default the raw slot is read
         * (kept in step with the llvm emitter's copy). */
        if (d.v && d.ty && d.ty->kind != TY_ANY) {
            const char *sfn; Type *srty;
            if (!get_flavour(d.ty, &sfn, &srty)) {
                drop_vals(&m, &k, &d);
                ERRV(g, "line %zu: get() cannot read a %s off an any value",
                     line, ty_str(d.ty));
            }
            if (strcmp(sfn, "lume_map_get_i") == 0)
                fn = "lume_slot_get_i";
            else if (strcmp(sfn, "lume_map_get_f") == 0)
                fn = "lume_slot_get_f";
            else if (strcmp(sfn, "lume_map_get_s") == 0)
                fn = "lume_slot_get_s";
            else if (strcmp(sfn, "lume_map_get_obj") == 0)
                fn = "lume_slot_get_obj";
            else {
                drop_vals(&m, &k, &d);
                ERRV(g, "line %zu: get() cannot read a %s off an any value",
                     line, ty_str(d.ty));
            }
            /* The result keeps the default's own type where codegen has one:
             * a [] default reads a json array back as a list, a {} default an
             * anonymous map, a string default a string. BOOL reads through the
             * integer getter and is narrowed back to i1 (see want_bool). */
            rty = d.ty && d.ty->kind != TY_BOOL ? d.ty : srty;
            if (d.ty && d.ty->kind == TY_BOOL) want_bool = 1;
        } else {
            /* No default (or an any default): read the cell back boxed
             * as its own tag — the interpreter's dynamic read. Kept in
             * step with the llvm emitter's copy. */
            fn = "lume_slot_get_any";
            rty = type_prim(TY_ANY);
        }
    } else if (m.ty && m.ty->kind == TY_LIST) {
        /* get(list, i[, default]): an index read — the interpreter's
         * dynamic get() on a list. The element type drives the accessor;
         * a default of a different scalar kind is refused like the map
         * path. */
        Type *et = m.ty->elem;
        /* A bare `list` annotation carries no element type: the read is
         * the dynamic slot path (lume_list_at_slot / any). The default
         * check below still sees the raw et (NULL skips it, as before). */
        const char *atfn = et ? list_at_fn(et) : "lume_list_at_slot";
        if (!atfn) {
            drop_vals(&m, &k, &d);
            ERRV(g, "line %zu: get() cannot index a list of %s",
                 line, et ? ty_str(et) : "unknown");
        }
        if (d.v && d.ty && d.ty->kind != TY_ANY &&
            !(et && d.ty->kind == et->kind) &&
            !(d.ty->kind == TY_BOOL && et && et->kind == TY_INT)) {
            drop_vals(&m, &k, &d);
            ERRV(g, "line %zu: get() default is %s but the list holds %s",
                 line, ty_str(d.ty), et ? ty_str(et) : "unknown");
        }
        const char *art = et && et->kind == TY_STRING ? "i8*" :
                          et && et->kind == TY_FLOAT ? "double" :
                          (!et || et->kind == TY_ANY) ? "i8*" : "i64";
        Type *lrty = et && et->kind != TY_ANY ? et : any_type();
        /* A bool element reads through the integer accessor (a slot stores
         * bool as 1/0) and is narrowed to i1 afterwards. Declaring the call
         * itself as i1 typed the result wrong and clang rejected the module
         * ("'%t6' defined with type 'i64' but expected 'i1'"), so a bool list
         * could not be indexed at all on this backend. */
        int narrow = et && et->kind == TY_BOOL;
        char *call = emit_instrf(g, narrow ? type_prim(TY_INT) : lrty,
                                 "call %s @%s(i8* %s, i64 %s)",
                                 art, atfn, m.v, k.v);
        free(m.v); free(k.v); free(d.v);
        if (narrow) {
            char *b = emit_instrf(g, lrty, "icmp ne i64 %s, 0", call);
            free(call);
            return val_take(lrty, b);
        }
        return val_take(lrty, call);
    } else {
        if (shape && shape->kind != TY_ANY) {
            const char *sfn; Type *srty;
            if (shape->kind == TY_NULL) {
                /* try()'s err member is exactly this shape: a string when
                 * the lambda failed, a null obj when it did not. Neither
                 * typed getter can serve both, so it reads as a boxed any
                 * (map_get_ty) and every reader dispatches on the tag. */
                sfn = "lume_map_get_slot"; srty = type_prim(TY_ANY);
            } else if (!get_flavour(shape, &sfn, &srty)) {
                drop_vals(&m, &k, &d);
                ERRV(g, "line %zu: get() cannot read a value of type %s",
                     line, ty_str(shape));
            }
            if (d.v && d.ty && d.ty->kind != TY_ANY && d.ty->kind != shape->kind &&
                !(d.ty->kind == TY_BOOL && shape->kind == TY_INT) &&
                !(d.ty->kind == TY_INT && shape->kind == TY_BOOL)) {
                drop_vals(&m, &k, &d);
                ERRV(g, "line %zu: get() default is %s but key %s holds %s",
                     line, ty_str(d.ty), knode->as.lit.text, ty_str(shape));
            }
            fn = sfn; rty = srty;
            if (shape->kind == TY_BOOL) want_bool = 1;
        } else if (m.ty && m.ty->kind == TY_STRUCT && !m.ty->name &&
                   struct_common_shape(m.ty) == NULL && !d.v) {
            /* Undeclared struct receiver (a list-of-maps literal element,
             * a str_match row, a json-parsed row) with no default: no static
             * field the typed getters could read and no default to infer the
             * flavour from, so this is the interpreter's dynamic read. Hand
             * back a boxed slot (any) -- lume_map_get_slot -- the same boxed
             * representation for-in and get-on-any use. When a default IS
             * present the next branch picks the typed getter by the default's
             * type, which is the correct (and verifier-clean) path for a
             * literal struct like `{ "count": 7 }` whose anon type carries no
             * field names natively. */
            fn = "lume_map_get_slot";
            rty = type_prim(TY_ANY);
        } else if (d.v && d.ty && d.ty->kind != TY_ANY) {
            const char *dfn; Type *drty;
            if (d.ty->kind == TY_NULL) {
                /* Same try()-err rule as the shape path above: a null
                 * default reads the cell as a boxed any. */
                fn = "lume_map_get_slot"; rty = type_prim(TY_ANY);
            } else if (get_flavour(d.ty, &dfn, &drty)) {
                fn = dfn; rty = drty;
                if (d.ty->kind == TY_BOOL) want_bool = 1;
            }
        }
    }

    char dflt[96];
    const char *darg = "i64 0";
    if (d.v) {
        if (d.ty->kind == TY_BOOL) d = coerce(g, type_prim(TY_INT), d, line);
        snprintf(dflt, sizeof dflt, "%s %s", rt_arg_type(d.ty), d.v);
        darg = dflt;
        free(d.v);
        d.v = NULL;
    } else if (rty->kind == TY_STRING || rty->kind == TY_NULL ||
               rty->kind == TY_ANY ||
               rty->kind == TY_LIST || rty->kind == TY_STRUCT ||
               rty->kind == TY_RESULT) {
        /* The pointer-returning getters take an i8* default; i64 0 would
         * not verify. TY_ANY is the two-argument get() on an unknown-shape
         * map: lume_map_get_slot (declared (i8*, i8*, i8*)) boxes the
         * answer, so its absent-key default is i8* null too. */
        darg = "i8* null";
    } else if (rty->kind == TY_FLOAT) {
        darg = "double 0.0";
    }
    Val r = rt_call(g, rty, fn, "i8* %s, i8* %s, %s", m.v, k.v, darg);
    drop_vals(&m, &k, &d);
    if (!r.v) ERRV(g, "line %zu: get() failed", line);
    if (want_bool) {
        char *b = emit_instrf(g, type_prim(TY_BOOL), "icmp ne i64 %s, 0", r.v);
        free(r.v);
        r.ty = type_prim(TY_BOOL);
        r.v = b;
    }
    return r;
}

/* Convert an accessor's default expression to the cast's own type, with
 * the same lowerings the direct casts use (int("12x") parses a leading
 * number, float(3) widens, str(3) renders). The interpreter hands the
 * default back verbatim — whatever type it has — but the static
 * accessor answers in the cast's type, so the default has to cross the
 * same bridge the cast would build. A bool default widens numerically
 * (the getters' bool defaults always did); a null default is treated as
 * absent, since null is not representable in a scalar cast type and the
 * two-argument form's absent-key answer is the closest static answer. */
