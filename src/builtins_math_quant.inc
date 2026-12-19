/* ---- 量化 builtins (2026-10-24): 描述统计 / 相关回归 / 时间序列 ----
 * 与 rt.c 的 lume_bi_* 同一套公式(interp / 原生后端一致)。列表元素
 * int/float 都接受(list_num 宽化),退化输入(空 / 过短 / 非数字 / 长度
 * 不等)一律 vm_set_error。 */

/* 正文按领域拆在八个片段里, 顺序即原文件顺序; 下面是注册用的包装函数,
 * 逐字保留在原位。片段清单由 Makefile 的 MATH_INCS 通配持有。 */
#include "builtins_math_quant_stats.inc"
#include "builtins_math_quant_risk.inc"
#include "builtins_math_quant_indicator.inc"
#include "builtins_math_quant_regress.inc"
#include "builtins_math_quant_ratio.inc"
#include "builtins_math_quant_rolling.inc"
#include "builtins_math_quant_ta.inc"
#include "builtins_math_quant_linalg.inc"

Value b_matmul(VM *vm, int argc, Value *args)        { return vm_native(vm, argc, args, native_matmul); }

Value b_mean(VM *vm, int argc, Value *args)         { return vm_native(vm, argc, args, native_mean); }
Value b_variance(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_variance); }
Value b_stddev(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_stddev); }
Value b_median(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_median); }
Value b_percentile(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_percentile); }
Value b_covariance(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_covariance); }
Value b_correlation(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_correlation); }
Value b_linreg(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_linreg); }
Value b_pct_change(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_pct_change); }
Value b_max_drawdown(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_max_drawdown); }
Value b_skew(VM *vm, int argc, Value *args)         { return vm_native(vm, argc, args, native_skew); }
Value b_kurtosis(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_kurtosis); }
Value b_rolling_mean(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_rolling_mean); }
Value b_rolling_stddev(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_rolling_stddev); }
Value b_ewma(VM *vm, int argc, Value *args)         { return vm_native(vm, argc, args, native_ewma); }
Value b_bootstrap_mean_ci(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_bootstrap_mean_ci); }
Value b_bootstrap_median_ci(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_bootstrap_median_ci); }
Value b_bootstrap_stddev_ci(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_bootstrap_stddev_ci); }
Value b_bootstrap_se_mean(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_bootstrap_se_mean); }
Value b_value_at_risk(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_value_at_risk); }
Value b_expected_shortfall(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_expected_shortfall); }
Value b_sharpe_ratio(VM *vm, int argc, Value *args)        { return vm_native(vm, argc, args, native_sharpe_ratio); }
Value b_sortino_ratio(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_sortino_ratio); }
Value b_rolling_sharpe(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_rolling_sharpe); }
Value b_rolling_sortino(VM *vm, int argc, Value *args)    { return vm_native(vm, argc, args, native_rolling_sortino); }
Value b_rolling_var(VM *vm, int argc, Value *args)        { return vm_native(vm, argc, args, native_rolling_var); }
Value b_rolling_cvar(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_rolling_cvar); }
Value b_sim_portfolio(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_sim_portfolio); }
Value b_rsi(VM *vm, int argc, Value *args)                { return vm_native(vm, argc, args, native_rsi); }
Value b_macd(VM *vm, int argc, Value *args)               { return vm_native(vm, argc, args, native_macd); }
Value b_bollinger(VM *vm, int argc, Value *args)          { return vm_native(vm, argc, args, native_bollinger); }
Value b_rolling_max(VM *vm, int argc, Value *args)         { return vm_native(vm, argc, args, native_rolling_max); }
Value b_rolling_min(VM *vm, int argc, Value *args)         { return vm_native(vm, argc, args, native_rolling_min); }
Value b_kdj(VM *vm, int argc, Value *args)                 { return vm_native(vm, argc, args, native_kdj); }
Value b_williams_r(VM *vm, int argc, Value *args)          { return vm_native(vm, argc, args, native_williams_r); }
Value b_atr(VM *vm, int argc, Value *args)                 { return vm_native(vm, argc, args, native_atr); }
Value b_obv(VM *vm, int argc, Value *args)                 { return vm_native(vm, argc, args, native_obv); }
Value b_alpha_beta(VM *vm, int argc, Value *args)         { return vm_native(vm, argc, args, native_alpha_beta); }
Value b_information_ratio(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_information_ratio); }
Value b_calmar_ratio(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_calmar_ratio); }
Value b_autocorrelation(VM *vm, int argc, Value *args)    { return vm_native(vm, argc, args, native_autocorrelation); }
Value b_treynor_ratio(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_treynor_ratio); }
Value b_omega_ratio(VM *vm, int argc, Value *args)        { return vm_native(vm, argc, args, native_omega_ratio); }
Value b_rank(VM *vm, int argc, Value *args)               { return vm_native(vm, argc, args, native_rank); }
Value b_spearman(VM *vm, int argc, Value *args)           { return vm_native(vm, argc, args, native_spearman); }
Value b_ic(VM *vm, int argc, Value *args)                 { return vm_native(vm, argc, args, native_ic); }
Value b_annualized_return(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_annualized_return); }
Value b_geometric_return(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_geometric_return); }
Value b_annualized_volatility(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_annualized_volatility); }
Value b_sharpe_annualized(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_sharpe_annualized); }
Value b_cumulative_return(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_cumulative_return); }
Value b_semivariance(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_semivariance); }
Value b_downside_deviation(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_downside_deviation); }
Value b_param_var(VM *vm, int argc, Value *args)          { return vm_native(vm, argc, args, native_param_var); }
Value b_kelly_fraction(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_kelly_fraction); }
Value b_profit_factor(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_profit_factor); }
Value b_win_rate(VM *vm, int argc, Value *args)           { return vm_native(vm, argc, args, native_win_rate); }
Value b_avg_win(VM *vm, int argc, Value *args)            { return vm_native(vm, argc, args, native_avg_win); }
Value b_avg_loss(VM *vm, int argc, Value *args)           { return vm_native(vm, argc, args, native_avg_loss); }
Value b_max_consecutive_losses(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_max_consecutive_losses); }
