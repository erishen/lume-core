/* ============================================================================
 * interp_g_seed.inc — VM setup: seeding (verb groups, unavailability stubs, bridge builtins)
 *
 * A fragment of interp.c, not a translation unit: it is #included by
 * interp.c in section order, so editing here is editing interp.c. Anything
 * that rebuilds build/interp.o must therefore depend on these fragments --
 * see INTERP_INCS in the Makefile.
 * ========================================================================== */

/* ---------- VM setup & top-level execution ---------- */

/* Built-in verb groups, so `write "/items", h;` needs no declaration.
 * `write` maps the write methods to conventional labels (surfaced as
 * `req.label`); `read` is a plain GET/HEAD method list. A user statement
 * `verbs write = ...;` / `verbs read = ...;` simply shadows either one. */
static void seed_verb_groups(VM *vm) {
    static const char *const w_methods[] = {"POST", "PUT", "PATCH", "DELETE"};
    static const char *const w_labels[]  = {"created", "replaced",
                                            "patched", "deleted"};
    static const char *const r_methods[] = {"GET", "HEAD"};

    Obj *w = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(w)); /* root while filling */
    for (int i = 0; i < 4; i++)
        map_set(vm, w, w_methods[i], make_string_cstr(vm, w_labels[i]));
    env_set(vm, vm->globals, "write", vm_peek(vm, 0));
    vm_pop(vm);

    Obj *r = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(r)); /* root while filling */
    for (int i = 0; i < 2; i++) {
        Value s = make_string_cstr(vm, r_methods[i]);
        if (r->as.list.count == r->as.list.cap) {
            r->as.list.cap = r->as.list.cap ? r->as.list.cap * 2 : 8;
            r->as.list.items = realloc(r->as.list.items,
                                       sizeof(Value) * (size_t)r->as.list.cap);
        }
        r->as.list.items[r->as.list.count++] = s;
    }
    env_set(vm, vm->globals, "read", vm_peek(vm, 0));
    vm_pop(vm);
}

/* http_get() 的实现在 builtins_http.c, 而它并不在所有下游里。下游换用
 * 本文件(而不是自己 pin 一份)时, 注册这一行会留下一个未定义的 b_http_get,
 * 链接直接失败。做成开关而不是硬注册, 下游就能用 -DLUME_HAS_HTTP=0 显式
 * 声明「我没有这个内建」—— 这样 host 的 lang/interp.c 才有脱离 host_owned
 * 的可能。默认开, 本树照旧。 */
#ifndef LUME_HAS_HTTP
#define LUME_HAS_HTTP 1
#endif

/* P14: builtins_spawn.c is POSIX-only. The Windows build excludes it and
 * compiles the native_spawn_* stubs in builtins.c instead; a downstream that
 * swaps in its own interp.c can opt out with -DLUME_HAS_SPAWN=0, exactly the
 * LUME_HAS_HTTP pattern above. */
#ifndef LUME_HAS_SPAWN
#define LUME_HAS_SPAWN 1
#endif

/* zlib 内建 (builtins_zlib.c, 2026-12-05): Windows/mingw 没有可靠的 -lz,
 * 那份构建把本文件从 SRCS 滤掉并 -DLUME_ZLIB=0。这是 LINK 级 opt-out, 不是
 * 「把名字从语言里摘掉」—— typecheck.c 照旧注册这五个名字, 所以 --check 绿,
 * 运行期由下面的 stub 给出明确报错, 而不是 `undefined variable`。与上面
 * LUME_HAS_HTTP / LUME_HAS_SPAWN 完全同一套路。 */
#ifndef LUME_ZLIB
#define LUME_ZLIB 1
#endif

/* The two switches above are LINK-level opt-outs, not "hide the name"
 * switches: a downstream that reuses this file but supplies its own
 * builtins.c must not need any HTTP or spawn wrapper symbol. typecheck.c
 * nevertheless registers those names unconditionally, so dropping them
 * from the runtime table left --check green while the interpreter answered
 * `undefined variable` (Windows/mingw lane, filed 2026-11-09). Keep the
 * names seeded against a stub defined RIGHT HERE: no external symbol, so
 * downstream linking is unchanged, and the caller gets the same clear
 * message builtins.c's native implementations use. Those implementations
 * only exist to keep the always-compiled wrappers linkable; in an opted-out
 * build the wrappers are unreferenced. No capability is granted by a name
 * whose only behaviour is to raise an error. */
#if !LUME_HAS_HTTP
static Value b_http_unavailable(VM *vm, int argc, Value *args) {
    (void)argc; (void)args;
    vm_set_error(vm, "http_* unavailable: this build was compiled without LUME_HAS_HTTP");
    return val_null();
}
static Value b_sse_unavailable(VM *vm, int argc, Value *args) {
    (void)argc; (void)args;
    vm_set_error(vm, "sse_* unavailable: this build was compiled without LUME_HAS_HTTP");
    return val_null();
}
#endif
#if !LUME_HAS_SPAWN
static Value b_spawn_unavailable(VM *vm, int argc, Value *args) {
    (void)argc; (void)args;
    vm_set_error(vm, "spawn_* unavailable: this build has no POSIX process support");
    return val_null();
}
#endif
#if !LUME_HAS_PEER
static Value b_peer_unavailable(VM *vm, int argc, Value *args) {
    (void)argc; (void)args;
    vm_set_error(vm, "peer_* unavailable: this build was compiled without LUME_HAS_PEER");
    return val_null();
}
#endif
#if !LUME_HAS_DELEGATE
static Value b_delegate_unavailable(VM *vm, int argc, Value *args) {
    (void)argc; (void)args;
    vm_set_error(vm, "delegate_* unavailable: this build was compiled without LUME_HAS_DELEGATE");
    return val_null();
}
#endif
#if !LUME_ZLIB
static Value b_zlib_unavailable(VM *vm, int argc, Value *args) {
    (void)argc; (void)args;
    vm_set_error(vm, "inflate/deflate unavailable: this build was compiled without LUME_ZLIB");
    return val_null();
}
#endif

void bridge_seed_builtins(VM *vm) {
    struct { const char *name; NativeFn fn; } built[] = {
        {"run", b_run},
        {"print", b_print},
        {"str", b_str},
        {"int", b_int},
        {"float", b_float},
        {"bool", b_bool},
        {"string", b_string},
        {"replace", b_replace},
        {"upper", b_upper},
        {"lower", b_lower},
        {"capitalize", b_capitalize},
        {"trim", b_trim},
        {"contains", b_contains},
        {"split", b_split},
        {"join", b_join},
        {"substr", b_substr},
        {"url_encode", b_url_encode}, /* RFC3986 percent-encode (2026-12-12) */
        {"len_chars", b_len_chars},   /* 码点计数（2026-12-19） */
        {"substr_chars", b_substr_chars}, /* 码点切片（2026-12-19） */
        {"fmt_cents", b_fmt_cents}, /* P20-1 (2026-12-05) */
        {"crypt_sha512", b_crypt_sha512},
        {"sha256", b_sha256},
        {"hmac_sha256", b_hmac_sha256},
        {"hex_decode", b_hex_decode},
#if LUME_ZLIB
        {"inflate_raw", b_inflate_raw},
        {"inflate", b_inflate},
        {"inflate_gzip", b_inflate_gzip},
        {"deflate_raw", b_deflate_raw},
        {"deflate_gzip", b_deflate_gzip},
#else
        /* Names stay type-checkable and diagnosable; see the stub above. */
        {"inflate_raw", b_zlib_unavailable},
        {"inflate", b_zlib_unavailable},
        {"inflate_gzip", b_zlib_unavailable},
        {"deflate_raw", b_zlib_unavailable},
        {"deflate_gzip", b_zlib_unavailable},
#endif
        {"base64_encode", b_base64_encode},
        {"base64_decode", b_base64_decode},
        {"ed25519_pubkey", b_ed25519_pubkey},
        {"ed25519_sign", b_ed25519_sign},
        {"ed25519_verify", b_ed25519_verify},
        {"ed25519_keypair", b_ed25519_keypair},
        {"crypt_verify", b_crypt_verify},
        {"const_time_eq", b_const_time_eq},
        {"len", b_len},
        {"keys", b_keys},
        {"get", b_get},
        {"range", b_range},
        {"map", b_map},
        {"filter", b_filter},
        {"reduce", b_reduce},
        /* SQLite (2026-10-12, builtins_sql.c): guarded SELECT / write with
         * ? binding; stubs fail clearly on builds without libsqlite3.
         * Transactions (2026-10-20, P6): first-class handles, GC-finalized
         * to rollback + close. */
        {"sql_query", b_sql_query},
        {"sql_write", b_sql_write},
        {"sql_tx_begin", b_sql_tx_begin},
        {"sql_tx_exec", b_sql_tx_exec},
        {"sql_tx_query", b_sql_tx_query},
        {"sql_tx_commit", b_sql_tx_commit},
        {"sql_tx_rollback", b_sql_tx_rollback},
        {"json", b_json},
        {"num_str", b_num_str}, /* 全精度往返数字格式化 (2026-12-03) */
        {"stringify", b_stringify},
        {"typeof", b_typeof},
        {"error", b_error},
        {"now", b_now},
        {"vm_stats", b_vm_stats},
        {"env", b_env},
        {"argv", b_argv},
        {"files", b_files},
        {"read_file", b_read_file},
        {"read_stdin", b_read_stdin},
        {"write_file", b_write_file},
        {"mkdir", b_mkdir},
        {"unlink", b_unlink}, /* 删除单个普通文件 (2026-12-15) */
        {"rename", b_rename}, /* 重命名/移动，目标存在即拒绝 (2026-12-15) */
        {"lock_file", b_lock_file},
        {"unlock_file", b_unlock_file},
        {"strftime", b_strftime},
        {"put", b_put},
        {"push", b_push}, /* DSL 层列表追加 (2026-09-27) */
        {"try", b_try}, /* 捕获 VM error -> {ok}/{err} (2026-09-27) */
        {"sort", b_sort}, /* in-place list sort, homogeneous numbers/strings (2026-10-11) */
        {"str_match", b_str_match}, /* POSIX ERE findall -> [{text,index,groups}] (2026-10-11) */
        {"regex", b_str_match}, /* alias of str_match (2026-10-11) */
        {"multipart", b_multipart}, /* RFC 7578 parts -> [{name,filename,type,body}] (2026-11-09, P13) */
        /* 量化 builtins (2026-10-24, builtins_math.c): 描述统计 /
         * 相关回归 / 时间序列,与原生后端同一套公式。 */
        {"mean", b_mean},
        {"variance", b_variance},
        {"stddev", b_stddev},
        {"median", b_median},
        {"percentile", b_percentile},
        {"covariance", b_covariance},
        {"correlation", b_correlation},
        {"linreg", b_linreg},
        {"pct_change", b_pct_change},
        {"max_drawdown", b_max_drawdown},
        {"gbdt_fit", b_gbdt_fit},
        {"gbdt_predict", b_gbdt_predict},
        {"skew", b_skew},
        {"kurtosis", b_kurtosis},
        {"rolling_mean", b_rolling_mean},
        {"rolling_stddev", b_rolling_stddev},
        {"ewma", b_ewma},
        /* matmul (2026-11-11, wall 3): C-kernel dense matmul — interpreter
         * native in builtins_math_quant.inc, compiled backends call rt.c's
         * lume_bi_matmul; bit-identical to linalg.mat_mul. */
        {"matmul", b_matmul},
        /* 出站 HTTP (2026-10-04, builtins_http.c): raw socket, no libcurl.
         * 私有地址默认拒绝,--no-net / LUME_NO_NET=1 整体关掉。 */
#if LUME_HAS_HTTP
        {"http_get", b_http_get},
        {"http_post", b_http_post},
        {"http_put", b_http_put},
        {"http_patch", b_http_patch},
        {"http_delete", b_http_delete},
        {"http_stream_open", b_http_stream_open},
        {"http_stream_read", b_http_stream_read},
        {"http_stream_close", b_http_stream_close},
        /* P18 server-side SSE push (builtins_http.c): sse_open/sse_send/
         * sse_close drive the live connection; interpreter-only like the
         * http_stream_* above. */
        {"sse_open", b_sse_open},
        {"sse_send", b_sse_send},
        {"sse_close", b_sse_close},
#else
        /* Names stay type-checkable and diagnosable; see the stub above. */
        {"http_get", b_http_unavailable},
        {"http_post", b_http_unavailable},
        {"http_put", b_http_unavailable},
        {"http_patch", b_http_unavailable},
        {"http_delete", b_http_unavailable},
        {"http_stream_open", b_http_unavailable},
        {"http_stream_read", b_http_unavailable},
        {"http_stream_close", b_http_unavailable},
        {"sse_open", b_sse_unavailable},
        {"sse_send", b_sse_unavailable},
        {"sse_close", b_sse_unavailable},
#endif
        /* P14 子进程 (builtins_spawn.c): 默认全禁, --spawn + LUME_SPAWN_ALLOW
         * 双闸; argv 直接 execvp, 不过 shell, 不暴露裸 fd。 */
#if LUME_HAS_SPAWN
        {"spawn", b_spawn},
        {"proc_read", b_proc_read},
        {"proc_wait", b_proc_wait},
        {"proc_kill", b_proc_kill},
#else
        {"spawn", b_spawn_unavailable},
        {"proc_read", b_spawn_unavailable},
        {"proc_wait", b_spawn_unavailable},
        {"proc_kill", b_spawn_unavailable},
#endif
        /* 节点间点对点通讯 (builtins_peer.c): 依赖 HTTP 出站/入站, 所以与
         * LUME_HAS_HTTP 同门禁; 运行时 --peer / LUME_PEER=1 opt-IN。 */
#if LUME_HAS_PEER
        {"peer_send", b_peer_send},
        {"peer_verify", b_peer_verify},
        {"peer_node", b_peer_node},
        {"peer_nonce", b_peer_nonce},
#else
        {"peer_send", b_peer_unavailable},
        {"peer_verify", b_peer_unavailable},
        {"peer_node", b_peer_unavailable},
        {"peer_nonce", b_peer_unavailable},
#endif
        /* 任务委派观察 (builtins_delegate.c): 依赖 HTTP 出站, 与 LUME_HAS_HTTP
         * 同门禁; 运行时 --delegate / LUME_DELEGATE=1 opt-IN。 */
#if LUME_HAS_DELEGATE
        {"delegate_submit", b_delegate_submit},
        {"delegate_observe", b_delegate_observe},
        {"delegate_status", b_delegate_status},
#else
        {"delegate_submit", b_delegate_unavailable},
        {"delegate_observe", b_delegate_unavailable},
        {"delegate_status", b_delegate_unavailable},
#endif
        /* 数值内建 (2026-09-28, builtins_math.c) */
        {"abs", b_abs},
        {"div", b_div},
        {"mod", b_mod},
        {"shl", b_shl},
        {"shr", b_shr},
        {"bitand", b_bitand},
        {"bit_or", b_bit_or},
        {"bit_xor", b_bit_xor},
        {"bitor", b_bit_or},
        {"rand_next", b_rand_next},
        {"rand_float", b_rand_float},
        {"sqrt", b_sqrt},
        {"exp", b_exp},
        {"log", b_log},
        {"ln", b_ln},
        {"pow", b_pow},
        {"floor", b_floor},
        {"ceil", b_ceil},
        {"round", b_round},
        /* 三角函数 / 双曲 / 反三角 (信息计算科学扩展, 2026-10-31) */
        {"sin", b_sin},
        {"cos", b_cos},
        {"tan", b_tan},
        {"asin", b_asin},
        {"acos", b_acos},
        {"atan", b_atan},
        {"atan2", b_atan2},
        {"sinh", b_sinh},
        {"cosh", b_cosh},
        {"tanh", b_tanh},
        {"asinh", b_asinh},
        {"acosh", b_acosh},
        {"atanh", b_atanh},
        /* 统计分布内建 (2026-10-20, builtins_math.c + rt.c): normcdf/erf/
         * gamma/lgamma/igamma/ibeta/tdist_cdf/chisq_cdf 三后端一致。 */
        {"normcdf", b_normcdf},
        {"norminv", b_norminv},
        /* Monte Carlo RNG (2026-10-24, builtins_math.c): deterministic
         * PCG32, mirrors rt.c byte-for-byte. */
        {"seed", b_seed},
        {"rand", b_rand},
        {"rand_range", b_rand_range},
        {"rand_int", b_rand_int},
        {"rand_normal", b_rand_normal},
        {"rand_bool", b_rand_bool},
        {"rand_exponential", b_rand_exponential},
        {"rand_poisson", b_rand_poisson},
        {"shuffle", b_shuffle},
        {"rand_cauchy", b_rand_cauchy},
        {"rand_gamma", b_rand_gamma},
        {"rand_beta", b_rand_beta},
        {"rand_chisq", b_rand_chisq},
        {"rand_student_t", b_rand_student_t},
        {"rand_geometric", b_rand_geometric},
        {"rand_weibull", b_rand_weibull},
        {"rand_logistic", b_rand_logistic},
        {"rand_pareto", b_rand_pareto},
        {"rand_laplace", b_rand_laplace},
        {"rand_binomial", b_rand_binomial},
        {"rand_lognormal", b_rand_lognormal},
        {"rand_gumbel", b_rand_gumbel},
        {"rand_rayleigh", b_rand_rayleigh},
        {"rand_triangular", b_rand_triangular},
        {"rand_zipf", b_rand_zipf},
        {"rand_negative_binomial", b_rand_negative_binomial},
        {"rand_erlang", b_rand_erlang},
        {"rand_von_mises", b_rand_von_mises},
        {"rand_multinomial", b_rand_multinomial},
        {"sim_gbm", b_sim_gbm},
        {"sim_bridge", b_sim_bridge},
        {"sim_ou", b_sim_ou},
        {"sim_merton", b_sim_merton},
        {"sim_portfolio", b_sim_portfolio},
        {"rsi", b_rsi},
        {"macd", b_macd},
        {"bollinger", b_bollinger},
        {"rolling_max", b_rolling_max},
        {"rolling_min", b_rolling_min},
        {"kdj", b_kdj},
        {"williams_r", b_williams_r},
        {"atr", b_atr},
        {"obv", b_obv},
        {"alpha_beta", b_alpha_beta},
        {"information_ratio", b_information_ratio},
        {"calmar_ratio", b_calmar_ratio},
        {"autocorrelation", b_autocorrelation},
        {"treynor_ratio", b_treynor_ratio},
        {"omega_ratio", b_omega_ratio},
        {"rank", b_rank},
        {"spearman", b_spearman},
        {"ic", b_ic},
        {"annualized_return", b_annualized_return},
        {"geometric_return", b_geometric_return}, /* 单步几何收益（2026-12-19） */
        {"annualized_volatility", b_annualized_volatility},
        {"sharpe_annualized", b_sharpe_annualized},
        {"cumulative_return", b_cumulative_return},
        {"semivariance", b_semivariance},
        {"downside_deviation", b_downside_deviation},
        {"param_var", b_param_var},
        {"kelly_fraction", b_kelly_fraction},
        {"profit_factor", b_profit_factor},
        {"win_rate", b_win_rate},
        {"avg_win", b_avg_win},
        {"avg_loss", b_avg_loss},
        {"max_consecutive_losses", b_max_consecutive_losses},
        {"bs_call", b_bs_call},
        {"bs_put", b_bs_put},
        {"bs_delta_call", b_bs_delta_call},
        {"bs_delta_put", b_bs_delta_put},
        {"bs_gamma", b_bs_gamma},
        {"bs_vega", b_bs_vega},
        {"z_test", b_z_test},
        {"z_pvalue", b_z_pvalue},
        {"tstat", b_tstat},
        {"ttest_p", b_ttest_p},
        {"chisq_stat", b_chisq_stat},
        {"chisq_p", b_chisq_p},
        {"f_stat", b_f_stat},
        {"f_pvalue", b_f_pvalue},
        {"rand_dirichlet", b_rand_dirichlet},
        {"rand_binormal", b_rand_binormal},
        {"rand_gauss_copula", b_rand_gauss_copula},
        {"rand_t_copula", b_rand_t_copula},
        {"bootstrap_mean_ci", b_bootstrap_mean_ci},
        {"bootstrap_median_ci", b_bootstrap_median_ci},
        {"bootstrap_stddev_ci", b_bootstrap_stddev_ci},
        {"bootstrap_se_mean", b_bootstrap_se_mean},
        {"value_at_risk", b_value_at_risk},
        {"expected_shortfall", b_expected_shortfall},
        {"sharpe_ratio", b_sharpe_ratio},
        {"sortino_ratio", b_sortino_ratio},
        {"rolling_sharpe", b_rolling_sharpe},
        {"rolling_sortino", b_rolling_sortino},
        {"rolling_var", b_rolling_var},
        {"rolling_cvar", b_rolling_cvar},
        {"erf", b_erf},
        {"gamma", b_gamma},
        {"lgamma", b_lgamma},
        {"igamma", b_igamma},
        {"ibeta", b_ibeta},
        {"tdist_cdf", b_tdist_cdf},
        {"chisq_cdf", b_chisq_cdf},
        {"min", b_min},
        {"max", b_max},
        {"tools", b_tools},
        {"skills", b_skills},
        {"mcps", b_mcps},
        {"discovery_endpoints", b_discovery_endpoints},
        {"catalog", b_catalog},
        {"el", b_el},
        {"render", b_render},
        {"html", b_html},
    };
    for (size_t i = 0; i < sizeof(built) / sizeof(built[0]); i++)
        env_set(vm, vm->globals, built[i].name,
                make_native(vm, built[i].name, built[i].fn));
    /* 数值常量（非函数；用户 let 同名可局部遮蔽，与内建一致） */
    env_set(vm, vm->globals, "pi", val_num(3.141592653589793));
    env_set(vm, vm->globals, "e", val_num(2.718281828459045));
    seed_verb_groups(vm);
    vm->default_handler = make_native(vm, "__default_route", b_default_route);
}
