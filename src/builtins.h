#ifndef LUME_BUILTINS_H
#define LUME_BUILTINS_H

#include "lume.h"

/* Function-pointer shape of a native builtin implementation. */
typedef void (*Native2)(VM *, int, Value *, Value *);

/* Shared helper (builtins.c): run a native implementation and return its
 * output value. Used by the b_* wrappers and by the vdom trio (vdom.c). */
Value vm_native(VM *vm, int argc, Value *args, Native2 impl);

/* The b_* wrappers registered by bridge_seed_builtins() in interp.c.
 * Implementations live in builtins.c (general builtins) and vdom.c
 * (el / render / html). */
Value b_run(VM *vm, int argc, Value *args);
Value b_print(VM *vm, int argc, Value *args);
Value b_str(VM *vm, int argc, Value *args);
Value b_int(VM *vm, int argc, Value *args);
Value b_float(VM *vm, int argc, Value *args);
Value b_bool(VM *vm, int argc, Value *args);
Value b_string(VM *vm, int argc, Value *args);
Value b_replace(VM *vm, int argc, Value *args);
Value b_upper(VM *vm, int argc, Value *args);
Value b_lower(VM *vm, int argc, Value *args);
Value b_capitalize(VM *vm, int argc, Value *args);
Value b_trim(VM *vm, int argc, Value *args);
Value b_contains(VM *vm, int argc, Value *args);
Value b_split(VM *vm, int argc, Value *args);
Value b_join(VM *vm, int argc, Value *args);
Value b_substr(VM *vm, int argc, Value *args);
Value b_url_encode(VM *vm, int argc, Value *args);
Value b_len_chars(VM *vm, int argc, Value *args);   /* 2026-12-19 */
Value b_substr_chars(VM *vm, int argc, Value *args);
/* fmt_cents: integer cents -> fixed-decimal string (P20-1, 2026-12-05). */
Value b_fmt_cents(VM *vm, int argc, Value *args);
Value b_crypt_sha512(VM *vm, int argc, Value *args);
/* Hash builtins (builtins_crypt.c; SHA-256 vendored in compat/sha256/). */
Value b_sha256(VM *vm, int argc, Value *args);
Value b_hmac_sha256(VM *vm, int argc, Value *args);
Value b_hex_decode(VM *vm, int argc, Value *args);
/* zlib builtins (2026-12-05): raw DEFLATE / zlib / gzip 容器,供纯 Lume 解 zip(xlsx)。
 * ⚠️ 只有 LUME_ZLIB=1 的构建才有定义: Windows(或 `make LUME_ZLIB=0`)那份把
 * builtins_zlib.c 整片滤掉, 所以引用点必须像 interp.c 那样用 #if LUME_ZLIB 包住,
 * 否则是链接期 undefined symbol, 不是编译期能看见的错。 */
Value b_inflate_raw(VM *vm, int argc, Value *args);
Value b_inflate(VM *vm, int argc, Value *args);
Value b_inflate_gzip(VM *vm, int argc, Value *args);
Value b_deflate_raw(VM *vm, int argc, Value *args);
Value b_deflate_gzip(VM *vm, int argc, Value *args);
/* Base64 (builtins_crypt.c; RFC 4648, 2026-10-16, PayPal OAuth2 Basic). */
Value b_base64_encode(VM *vm, int argc, Value *args);
Value b_base64_decode(VM *vm, int argc, Value *args);
/* Ed25519 (builtins_crypt.c; RFC 8032 vendored in compat/ed25519/, 2026-10-31).
 * hex in/out: 私钥 32B / 公钥 32B / 签名 64B。 */
Value b_ed25519_pubkey(VM *vm, int argc, Value *args);
Value b_ed25519_sign(VM *vm, int argc, Value *args);
Value b_ed25519_verify(VM *vm, int argc, Value *args);
Value b_ed25519_keypair(VM *vm, int argc, Value *args);
/* crypt_verify / const_time_eq (builtins_crypt.c, P3 2026-11-04): 强哈希
 * 校验(常量时间)与等长 branchless 比较。$2* 在 core 无 bcrypt → 文档化
 * 限制报错, host(lume) 经 sync-lang 覆盖。 */
Value b_crypt_verify(VM *vm, int argc, Value *args);
Value b_const_time_eq(VM *vm, int argc, Value *args);
Value b_len(VM *vm, int argc, Value *args);
Value b_keys(VM *vm, int argc, Value *args);
Value b_get(VM *vm, int argc, Value *args);
Value b_range(VM *vm, int argc, Value *args);
Value b_map(VM *vm, int argc, Value *args);
Value b_filter(VM *vm, int argc, Value *args);
Value b_reduce(VM *vm, int argc, Value *args);
/* SQLite builtins (builtins_sql.c, compiled when libsqlite3 was probed;
 * builtins.c carries runtime stubs otherwise). */
Value b_sql_query(VM *vm, int argc, Value *args);
Value b_sql_write(VM *vm, int argc, Value *args);
Value b_sql_tx_begin(VM *vm, int argc, Value *args);
Value b_sql_tx_exec(VM *vm, int argc, Value *args);
Value b_sql_tx_query(VM *vm, int argc, Value *args);
Value b_sql_tx_commit(VM *vm, int argc, Value *args);
Value b_sql_tx_rollback(VM *vm, int argc, Value *args);
Value b_json(VM *vm, int argc, Value *args);
Value b_num_str(VM *vm, int argc, Value *args);
Value b_stringify(VM *vm, int argc, Value *args);
Value b_typeof(VM *vm, int argc, Value *args);
Value b_error(VM *vm, int argc, Value *args);
Value b_now(VM *vm, int argc, Value *args);
Value b_vm_stats(VM *vm, int argc, Value *args);
Value b_env(VM *vm, int argc, Value *args);
Value b_argv(VM *vm, int argc, Value *args);
Value b_files(VM *vm, int argc, Value *args);
Value b_read_file(VM *vm, int argc, Value *args);
Value b_read_stdin(VM *vm, int argc, Value *args);
Value b_write_file(VM *vm, int argc, Value *args);
Value b_mkdir(VM *vm, int argc, Value *args);
Value b_unlink(VM *vm, int argc, Value *args);
Value b_rename(VM *vm, int argc, Value *args);
Value b_lock_file(VM *vm, int argc, Value *args);
Value b_unlock_file(VM *vm, int argc, Value *args);
Value b_strftime(VM *vm, int argc, Value *args);
Value b_put(VM *vm, int argc, Value *args);
Value b_push(VM *vm, int argc, Value *args);
Value b_try(VM *vm, int argc, Value *args);
Value b_sort(VM *vm, int argc, Value *args);
Value b_str_match(VM *vm, int argc, Value *args);
/* multipart(body, content_type) -> [{name, filename, type, body}] (2026-11-09, P13) */
Value b_multipart(VM *vm, int argc, Value *args);
Value b_tools(VM *vm, int argc, Value *args);
Value b_skills(VM *vm, int argc, Value *args);
Value b_mcps(VM *vm, int argc, Value *args);
Value b_discovery_endpoints(VM *vm, int argc, Value *args);
Value b_catalog(VM *vm, int argc, Value *args);
Value b_http_get(VM *vm, int argc, Value *args);
Value b_http_post(VM *vm, int argc, Value *args);
Value b_http_put(VM *vm, int argc, Value *args);
Value b_http_patch(VM *vm, int argc, Value *args);
Value b_http_delete(VM *vm, int argc, Value *args);
Value b_http_stream_open(VM *vm, int argc, Value *args);
Value b_http_stream_read(VM *vm, int argc, Value *args);
Value b_http_stream_close(VM *vm, int argc, Value *args);
/* P18 server-side SSE push (interpreter-only, mirror of http_stream_*). */
Value b_sse_open(VM *vm, int argc, Value *args);
Value b_sse_send(VM *vm, int argc, Value *args);
Value b_sse_close(VM *vm, int argc, Value *args);
Value b_default_route(VM *vm, int argc, Value *args);
Value b_abs(VM *vm, int argc, Value *args);
Value b_sqrt(VM *vm, int argc, Value *args);
Value b_exp(VM *vm, int argc, Value *args);
Value b_log(VM *vm, int argc, Value *args);
Value b_ln(VM *vm, int argc, Value *args);
Value b_pow(VM *vm, int argc, Value *args);
Value b_floor(VM *vm, int argc, Value *args);
Value b_ceil(VM *vm, int argc, Value *args);
Value b_round(VM *vm, int argc, Value *args);
Value b_min(VM *vm, int argc, Value *args);
Value b_max(VM *vm, int argc, Value *args);
/* 整数除法/求模（语言演进提案 P0-2, 2026-11-01） */
Value b_div(VM *vm, int argc, Value *args);
Value b_mod(VM *vm, int argc, Value *args);
/* 整数位运算（语言演进提案 P1-5, 2026-11-01）：shl/shr/bitand/bit_or/bit_xor */
Value b_shl(VM *vm, int argc, Value *args);
Value b_shr(VM *vm, int argc, Value *args);
Value b_bitand(VM *vm, int argc, Value *args);
Value b_bit_or(VM *vm, int argc, Value *args);
Value b_bit_xor(VM *vm, int argc, Value *args);
/* 确定性 RNG（语言演进提案 P1-4, 2026-11-01）：纯函数式 splitmix64 */
Value b_rand_next(VM *vm, int argc, Value *args);
Value b_rand_float(VM *vm, int argc, Value *args);
/* trig / hyperbolic / inverse-trig (信息计算科学扩展, 2026-10-31) */
Value b_sin(VM *vm, int argc, Value *args);
Value b_cos(VM *vm, int argc, Value *args);
Value b_tan(VM *vm, int argc, Value *args);
Value b_asin(VM *vm, int argc, Value *args);
Value b_acos(VM *vm, int argc, Value *args);
Value b_atan(VM *vm, int argc, Value *args);
Value b_atan2(VM *vm, int argc, Value *args);
Value b_sinh(VM *vm, int argc, Value *args);
Value b_cosh(VM *vm, int argc, Value *args);
Value b_tanh(VM *vm, int argc, Value *args);
Value b_asinh(VM *vm, int argc, Value *args);
Value b_acosh(VM *vm, int argc, Value *args);
Value b_atanh(VM *vm, int argc, Value *args);
/* Statistical distribution builtins (P4, 2026-10-20): the interpreter
 * wrappers validate arguments and surface vm_set_error; the same numbers
 * are computed by rt.c's lume_bi_* for the native backends. */
Value b_normcdf(VM *vm, int argc, Value *args);
Value b_norminv(VM *vm, int argc, Value *args);
Value b_seed(VM *vm, int argc, Value *args);
Value b_rand(VM *vm, int argc, Value *args);
Value b_rand_range(VM *vm, int argc, Value *args);
Value b_rand_int(VM *vm, int argc, Value *args);
Value b_rand_normal(VM *vm, int argc, Value *args);
Value b_rand_bool(VM *vm, int argc, Value *args);
Value b_rand_exponential(VM *vm, int argc, Value *args);
Value b_rand_poisson(VM *vm, int argc, Value *args);
Value b_shuffle(VM *vm, int argc, Value *args);
Value b_rand_cauchy(VM *vm, int argc, Value *args);
Value b_rand_gamma(VM *vm, int argc, Value *args);
Value b_rand_beta(VM *vm, int argc, Value *args);
Value b_rand_chisq(VM *vm, int argc, Value *args);
Value b_rand_student_t(VM *vm, int argc, Value *args);
Value b_rand_geometric(VM *vm, int argc, Value *args);
Value b_rand_weibull(VM *vm, int argc, Value *args);
Value b_rand_logistic(VM *vm, int argc, Value *args);
Value b_rand_pareto(VM *vm, int argc, Value *args);
Value b_rand_laplace(VM *vm, int argc, Value *args);
Value b_rand_binomial(VM *vm, int argc, Value *args);
Value b_rand_lognormal(VM *vm, int argc, Value *args);
Value b_rand_gumbel(VM *vm, int argc, Value *args);
Value b_rand_rayleigh(VM *vm, int argc, Value *args);
Value b_rand_triangular(VM *vm, int argc, Value *args);
Value b_rand_zipf(VM *vm, int argc, Value *args);
Value b_rand_negative_binomial(VM *vm, int argc, Value *args);
Value b_rand_erlang(VM *vm, int argc, Value *args);
Value b_rand_von_mises(VM *vm, int argc, Value *args);
Value b_rand_multinomial(VM *vm, int argc, Value *args);
Value b_sim_gbm(VM *vm, int argc, Value *args);
Value b_sim_bridge(VM *vm, int argc, Value *args);
Value b_sim_ou(VM *vm, int argc, Value *args);
Value b_sim_merton(VM *vm, int argc, Value *args);
Value b_sim_portfolio(VM *vm, int argc, Value *args);
Value b_rsi(VM *vm, int argc, Value *args);
Value b_macd(VM *vm, int argc, Value *args);
Value b_bollinger(VM *vm, int argc, Value *args);
Value b_rolling_max(VM *vm, int argc, Value *args);
Value b_rolling_min(VM *vm, int argc, Value *args);
Value b_kdj(VM *vm, int argc, Value *args);
Value b_williams_r(VM *vm, int argc, Value *args);
Value b_atr(VM *vm, int argc, Value *args);
Value b_obv(VM *vm, int argc, Value *args);
Value b_alpha_beta(VM *vm, int argc, Value *args);
Value b_information_ratio(VM *vm, int argc, Value *args);
Value b_calmar_ratio(VM *vm, int argc, Value *args);
Value b_autocorrelation(VM *vm, int argc, Value *args);
Value b_treynor_ratio(VM *vm, int argc, Value *args);
Value b_omega_ratio(VM *vm, int argc, Value *args);
Value b_rank(VM *vm, int argc, Value *args);
Value b_spearman(VM *vm, int argc, Value *args);
Value b_ic(VM *vm, int argc, Value *args);
Value b_annualized_return(VM *vm, int argc, Value *args);
Value b_geometric_return(VM *vm, int argc, Value *args);
Value b_annualized_volatility(VM *vm, int argc, Value *args);
Value b_sharpe_annualized(VM *vm, int argc, Value *args);
Value b_cumulative_return(VM *vm, int argc, Value *args);
Value b_semivariance(VM *vm, int argc, Value *args);
Value b_downside_deviation(VM *vm, int argc, Value *args);
Value b_param_var(VM *vm, int argc, Value *args);
Value b_kelly_fraction(VM *vm, int argc, Value *args);
Value b_profit_factor(VM *vm, int argc, Value *args);
Value b_win_rate(VM *vm, int argc, Value *args);
Value b_avg_win(VM *vm, int argc, Value *args);
Value b_avg_loss(VM *vm, int argc, Value *args);
Value b_max_consecutive_losses(VM *vm, int argc, Value *args);
Value b_bs_call(VM *vm, int argc, Value *args);
Value b_bs_put(VM *vm, int argc, Value *args);
Value b_bs_delta_call(VM *vm, int argc, Value *args);
Value b_bs_delta_put(VM *vm, int argc, Value *args);
Value b_bs_gamma(VM *vm, int argc, Value *args);
Value b_bs_vega(VM *vm, int argc, Value *args);
Value b_z_test(VM *vm, int argc, Value *args);
Value b_z_pvalue(VM *vm, int argc, Value *args);
Value b_tstat(VM *vm, int argc, Value *args);
Value b_ttest_p(VM *vm, int argc, Value *args);
Value b_chisq_stat(VM *vm, int argc, Value *args);
Value b_chisq_p(VM *vm, int argc, Value *args);
Value b_f_stat(VM *vm, int argc, Value *args);
Value b_f_pvalue(VM *vm, int argc, Value *args);
Value b_rand_dirichlet(VM *vm, int argc, Value *args);
Value b_rand_binormal(VM *vm, int argc, Value *args);
Value b_rand_gauss_copula(VM *vm, int argc, Value *args);
Value b_rand_t_copula(VM *vm, int argc, Value *args);
Value b_bootstrap_mean_ci(VM *vm, int argc, Value *args);
Value b_bootstrap_median_ci(VM *vm, int argc, Value *args);
Value b_bootstrap_stddev_ci(VM *vm, int argc, Value *args);
Value b_bootstrap_se_mean(VM *vm, int argc, Value *args);
Value b_value_at_risk(VM *vm, int argc, Value *args);
Value b_expected_shortfall(VM *vm, int argc, Value *args);
Value b_sharpe_ratio(VM *vm, int argc, Value *args);
Value b_sortino_ratio(VM *vm, int argc, Value *args);
Value b_rolling_sharpe(VM *vm, int argc, Value *args);
Value b_rolling_sortino(VM *vm, int argc, Value *args);
Value b_rolling_var(VM *vm, int argc, Value *args);
Value b_rolling_cvar(VM *vm, int argc, Value *args);
Value b_erf(VM *vm, int argc, Value *args);
Value b_gamma(VM *vm, int argc, Value *args);
Value b_lgamma(VM *vm, int argc, Value *args);
Value b_igamma(VM *vm, int argc, Value *args);
Value b_ibeta(VM *vm, int argc, Value *args);
Value b_tdist_cdf(VM *vm, int argc, Value *args);
Value b_chisq_cdf(VM *vm, int argc, Value *args);
/* Quant builtins (2026-10-24): descriptive statistics, covariance /
 * correlation / linear regression, pct_change and max_drawdown. The
 * interpreter wrappers validate and surface vm_set_error; rt.c's
 * lume_bi_* compute the same numbers for the native backends. */
Value b_mean(VM *vm, int argc, Value *args);
Value b_variance(VM *vm, int argc, Value *args);
Value b_stddev(VM *vm, int argc, Value *args);
Value b_median(VM *vm, int argc, Value *args);
Value b_percentile(VM *vm, int argc, Value *args);
Value b_covariance(VM *vm, int argc, Value *args);
Value b_correlation(VM *vm, int argc, Value *args);
Value b_linreg(VM *vm, int argc, Value *args);
/* matmul (2026-11-11, wall 3): A(m×p)·B(p×n) -> float[][] — C-kernel backed
 * dense linear algebra (rt.c lume_bi_matmul mirrors native_matmul). */
Value b_matmul(VM *vm, int argc, Value *args);
Value b_pct_change(VM *vm, int argc, Value *args);
Value b_max_drawdown(VM *vm, int argc, Value *args);
Value b_skew(VM *vm, int argc, Value *args);
Value b_kurtosis(VM *vm, int argc, Value *args);
Value b_rolling_mean(VM *vm, int argc, Value *args);
Value b_rolling_stddev(VM *vm, int argc, Value *args);
Value b_ewma(VM *vm, int argc, Value *args);
Value b_el(VM *vm, int argc, Value *args);
Value b_render(VM *vm, int argc, Value *args);
Value b_html(VM *vm, int argc, Value *args);

/* ---- GBDT regression (builtins_math_gbdt.inc) ---- */
Value b_gbdt_fit(VM *vm, int argc, Value *args);
Value b_gbdt_predict(VM *vm, int argc, Value *args);

/* ---- P14 gated child processes (builtins_spawn.c) ---- */
Value b_spawn(VM *vm, int argc, Value *args);
Value b_proc_read(VM *vm, int argc, Value *args);
Value b_proc_wait(VM *vm, int argc, Value *args);
Value b_proc_kill(VM *vm, int argc, Value *args);

/* ---- 节点间点对点通讯 (builtins_peer.c) ---- */
Value b_peer_send(VM *vm, int argc, Value *args);
Value b_peer_verify(VM *vm, int argc, Value *args);
Value b_peer_node(VM *vm, int argc, Value *args);
Value b_peer_nonce(VM *vm, int argc, Value *args);

/* ---- 任务委派观察 (builtins_delegate.c) ---- */
Value b_delegate_submit(VM *vm, int argc, Value *args);
Value b_delegate_observe(VM *vm, int argc, Value *args);
Value b_delegate_status(VM *vm, int argc, Value *args);

#endif /* LUME_BUILTINS_H */
