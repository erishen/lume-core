/* ------------------------------------------------------------------ *
 * Statistical distribution builtins (P4, 2026-10-20).
 *
 * The numerical core is duplicated from rt.c (the native backends' twin,
 * which --compile links separately) exactly like abs/sqrt/... already are:
 * this file must link into the interpreter binary, which does not carry
 * rt.c. Keep the series / continued fractions byte-for-byte in step with
 * rt.c or the three backends drift; the wrappers here add argument
 * validation and turn the NaN domain signal into a vm_set_error.
 *
 * 2026-12-12: 正文拆成七段 builtins_math_stoch_*.inc，本文件只留头注释：
 *
 *   a_special  不完全 gamma/beta 的级数与连分式、erf/normcdf/norminv 包装
 *   b_rng      PCG32 状态、seed 与基础抽样（rand/range/int/normal/bool/exp/poisson）
 *   c_rand     其余分布抽样（cauchy 到 multinomial），全部走同一流
 *   d_sim      路径模拟（gbm/bridge/ou/merton）与其一次/多次抽样助手
 *   e_bs       Black-Scholes 一族与 z/t/chi-square/F 检验
 *   f_copula   dirichlet/binormal/gauss-copula/t-copula
 *   g_wrap     gamma/lgamma/igamma/ibeta 与三个 CDF 的 VM 包装
 *
 * 数值核心仍与 src/rt_*.inc 的孪生副本同步：tests/special-fn-parity.sh
 * 逐函数比对两侧（忽略注释、折叠 RNG 命名差异）。
 * ------------------------------------------------------------------ */

#include "builtins_math_stoch_a_special.inc"
#include "builtins_math_stoch_b_rng.inc"
#include "builtins_math_stoch_c_rand.inc"
#include "builtins_math_stoch_d_sim.inc"
#include "builtins_math_stoch_e_bs.inc"
#include "builtins_math_stoch_f_copula.inc"
#include "builtins_math_stoch_g_wrap.inc"
