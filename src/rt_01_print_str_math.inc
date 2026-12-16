/* rt_01_print_str_math.inc — §1-3  print helpers, string ABI, statistical math (CDF/quantile)
 *
 *  rt.c 的正文片段, 由 rt.c 按顺序 #include (单 TU: static 符号与
 *  include 顺序不变)。改这里等同于改 rt.c, build/rt.o 要重建 —— 见
 *  src/rt_parts.h 与 backend.c 的 backend_build_rt()。
 */

/* ============ 1. Print helpers (lume_print_i64 / _double / _bool / _str / _null) ============ */
static int emit(const char *s)
{
    fputs(s, stdout);
    return (int)strlen(s);
}

/* Defined below but called from lume_print_str's null guard. */
int64_t lume_print_null(void);

/* The print helpers below render *one value and nothing else*: no trailing
 * newline. print() is variadic in the interpreter (`print("total", n)` writes
 * "total 42" and one newline at the end), so the line ending belongs to the
 * caller: the emitters interleave lume_print_space() between arguments and
 * finish with lume_print_nl(). Keeping the newline out of the value helpers is
 * what lets a single-argument print stay byte-for-byte identical to what these
 * helpers used to write on their own. */
int64_t lume_print_space(void)
{
    return emit(" ");
}

int64_t lume_print_nl(void)
{
    return emit("\n");
}

int64_t lume_print_i64(int64_t v)
{
    char buf[40];
    /* (long long): int64_t is `long` on Linux LP64, so a bare %lld makes the
     * runtime cc -O2 step (backend.c) print -Wformat warnings — and
     * native_backends.sh treats any compiler output as a failure. */
    int n = snprintf(buf, sizeof buf, "%lld", (long long)v);
    emit(buf);
    return n;
}

int64_t lume_print_double(double v)
{
    char buf[64];
    /* %g, not %f: the interpreter prints floats the same way (`print(1.0)`
     * is "1", `print(1e6)` is "1e+06"), and this helper is what a compiled
     * script calls, so the two have to agree or the same program prints
     * differently compiled than interpreted. */
    int n = snprintf(buf, sizeof buf, "%g", v);
    emit(buf);
    return n;
}

int64_t lume_print_bool(int64_t v)
{
    return emit(v ? "true" : "false");
}

int64_t lume_print_str(const char *s)
{
    /* No line ending here: see lume_print_space / lume_print_nl above.
     *
     * The null guard is load-bearing, not defensive padding. A `let x: string
     * = null` reaches here as a null `i8*` (both native backends represent
     * TY_NULL as an opaque pointer), and handing that to snprintf's "%s" is
     * undefined behaviour -- glibc happens to print "(null)", but nothing
     * promises it. The backends now reject null for scalar annotations, so
     * only the string-annotated case can land here, and it must print the
     * same bare word the interpreter prints. */
    if (!s) return lume_print_null();
    /* No fixed buffer: a printed string can be arbitrarily long (e.g. a
     * stringify of a large list), and a 512-byte buf silently truncated it
     * on the compiled backends while the interpreter printed it whole — a
     * three-backend drift. emit() is unbounded (fputs), so write directly. */
    return emit(s);
}

/* `null` has no value to pass — it prints the bare word and takes no
 * argument, so `print(null)` matches the interpreter's "null" exactly. */
int64_t lume_print_null(void)
{
    return emit("null");
}

/* ------------------------------------------------------------------ *
 * Builtin helpers.
 *
 * lume's own builtins are Value-based: `Native2(VM *, int, Value *, Value *)`.
 * A compile-time backend has no VM to hand them and no way to rebuild the
 * Value layout in IR, so the native backend exposes its own plain-scalar
 * helpers and lowers builtin calls to those instead. They are deliberately
 * dumb — no VM, no error reporting, no allocation policy — and the type
 * checker is what keeps them honest.
 * ------------------------------------------------------------------ */

/* ============ 2. String allocation & runtime helpers (P13 ABI) ============
 *
 * The ABI helpers (lume_alloc_str / lume_str_len / lume_dup_str / ...) live in
 * lume_str_abi.h so bridge_native.c can use them without linking rt.o.
 *
 * dup_str() is the C-literal helper: it copies up to the first NUL. Runtime
 * strings crossing the IR boundary already carry a header, so lume_dup_str()
 * is the one to use when an embedded NUL must survive.
 */
static char *dup_str(const char *s)
{
    return lume_cstr_dup(s);
}

/* Defined in the error-handling section further down (rt.c keeps the
 * sections in include order, and this one comes first). */
void lume_error_set(const char *msg);

/* `/` and `%` check the divisor, exactly as the interpreter does
 * (interp_d_expr.inc: "division by zero" / "modulo by zero"). Compiled code
 * emitted a bare fdiv/srem instead: `1 / 0` answered inf, `n % 0` was
 * undefined (SIGFPE on the arm64 lane), and try(() => 1 / 0) reported
 * success where the interpreter and docs/SPEC.md 6.3 answer
 * {"ok":null,"err":"division by zero"}. Both hand back 0 after raising so
 * the surrounding IR still has a value; lume_error_set already exits when
 * no try() is active.
 *
 * INT64_MIN % -1 is C UB as well (the true quotient does not fit), and the
 * interpreter's `ia % ib` would trip the same trap -- it answers 0 there. */
double lume_div_guard(double a, double b)
{
    if (b == 0.0) { lume_error_set("division by zero"); return 0.0; }
    return a / b;
}

int64_t lume_mod_guard(int64_t a, int64_t b)
{
    if (b == 0) { lume_error_set("modulo by zero"); return 0; }
    if (b == -1) return 0;   /* INT64_MIN % -1 */
    return a % b;
}

char *lume_bi_str_i64(int64_t v)
{
    char buf[32];
    snprintf(buf, sizeof buf, "%lld", (long long)v);
    return dup_str(buf);
}

char *lume_bi_str_double(double v)
{
    char buf[48];
    snprintf(buf, sizeof buf, "%g", v);
    return dup_str(buf);
}

char *lume_bi_str_bool(int64_t v) { return dup_str(v ? "true" : "false"); }

/* num_str(x): the round-trip spelling, not the display one (interpreter
 * native_num_str in builtins_d_seq.inc). str() keeps %g's ~6 significant
 * digits, which is fine for a human and lossy for a JSON pipeline or another
 * host, so num_str walks %.15g -> %.16g -> %.17g and stops at the first
 * spelling strtod() restores bit for bit. Integers stay exact. */
char *lume_bi_num_str_i(int64_t v)
{
    char buf[32];
    snprintf(buf, sizeof buf, "%lld", (long long)v);
    return dup_str(buf);
}

char *lume_bi_num_str_f(double v)
{
    char buf[64];
    int exact = 0;
    for (int p = 15; p <= 17 && !exact; p++) {
        snprintf(buf, sizeof buf, "%.*g", p, v);
        if (strtod(buf, NULL) == v) exact = 1;
    }
    if (!exact) snprintf(buf, sizeof buf, "%.17g", v);   /* nan / inf */
    return dup_str(buf);
}

/* P13: every string crossing the IR boundary carries its byte length in
 * the header, so bridges no longer need an explicit i64 length argument or
 * the old pointer->length registry. lume_str_len() reads the header directly;
 * plain C strings kept inside this TU still fall back to strlen(). */

char *lume_bi_cat(const char *a, const char *b, int64_t line)
{
    /* A null *string* operand is not an empty string: the interpreter's `+`
     * rejects it, while the native backends used to take lume_str_len(NULL)
     * == 0 and quietly concatenate to "". That made `"host=" + env("UNSET")`
     * fail in the interpreter and print "host=" when compiled -- a missing
     * config value silently becoming empty instead of failing loudly.
     *
     * The message carries the operator's source line because the interpreter's
     * does (`vm_set_error` formats "line %zu: ..." for operator errors), and
     * try() captures that text verbatim; line 0 means "no line known".
     * Outside try() lume_error_set prints and exits (rt_02). */
    if (!a || !b) {
        char msg[80];
        if (line > 0)
            snprintf(msg, sizeof msg, "line %lld: operator needs numbers",
                     (long long)line);
        lume_error_set(line > 0 ? msg : "operator needs numbers");
        return lume_alloc_str(NULL, 0);
    }
    size_t na = (size_t)lume_str_len(a);
    size_t nb = (size_t)lume_str_len(b);
    char *p = lume_alloc_str(NULL, na + nb);
    if (!p) return NULL;
    if (na) memcpy(p, a, na);
    if (nb) memcpy(p + na, b, nb);
    return p;
}

int64_t lume_bi_abs(int64_t v)     { return v < 0 ? -v : v; }
double lume_bi_absf(double v)      { return fabs(v); }
/* 整数除法/求模（语言演进提案 P0-2, 2026-11-01）：除零返回 0，与解释器
 * native_div/native_mod 的选择一致（避免 error vs SIGFPE 的后端分裂）。 */
int64_t lume_bi_div(int64_t a, int64_t b) { return b == 0 ? 0 : a / b; }
int64_t lume_bi_mod(int64_t a, int64_t b) { return b == 0 ? 0 : a % b; }
/* 整数位运算原语（语言演进提案 P1-5, 2026-11-01）：与 native_* 一致，移位按
 * 无符号 64 位逻辑移位，移位数掩 0..63（C 对 >=64 移位未定义）。 */
int64_t lume_bi_shl(int64_t a, int64_t b)   { return (int64_t)((uint64_t)a << (b & 63)); }
int64_t lume_bi_shr(int64_t a, int64_t b)   { return (int64_t)((uint64_t)a >> (b & 63)); }
int64_t lume_bi_bitand(int64_t a, int64_t b){ return a & b; }
int64_t lume_bi_bit_or(int64_t a, int64_t b){ return a | b; }
int64_t lume_bi_bit_xor(int64_t a, int64_t b){ return a ^ b; }
/* bitor 别名（2026-11-04 自 lume e75d836 移植）：core 的位或名是 bit_or，
 * lume 旧代码用 bitor()——独立包装（非别名表项）避免 codegen declare 与
 * bit_or 重复声明。 */
int64_t lume_bi_bitor(int64_t a, int64_t b){ return a | b; }
/* 确定性 RNG（语言演进提案 P1-4, 2026-11-01）：纯函数式 splitmix64。
 * 与 2026-10-24 的全局 PCG32 流互补：无隐藏状态、序无关，rand_next(seed + k)
 * 可并行/乱序取值（ml 权重初始化场景）。rand_next 推进黄金比例常数后过
 * finalizer，全部 64 位整数算术；rand_float 取输出高 53 位映射到 [0,1)
 * （除数 2^53 精确表示，IEEE754 下三后端逐字节一致）。 */
int64_t lume_bi_rand_next(int64_t s)
{
    uint64_t z = (uint64_t)s + 0x9E3779B97F4A7C15ULL;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return (int64_t)(z ^ (z >> 31));
}
double lume_bi_rand_float(int64_t s)
{
    uint64_t z = (uint64_t)lume_bi_rand_next(s);
    return (double)(z >> 11) * (1.0 / 9007199254740992.0);   /* 2^-53 */
}
int64_t lume_bi_min(int64_t a, int64_t b) { return a < b ? a : b; }
int64_t lume_bi_max(int64_t a, int64_t b) { return a > b ? a : b; }
double lume_bi_minf(double a, double b) { return a < b ? a : b; }
double lume_bi_maxf(double a, double b) { return a > b ? a : b; }

double lume_bi_sqrt(double v) { return sqrt(v); }
double lume_bi_pow(double a, double b) { return pow(a, b); }
double lume_bi_floor(double v) { return floor(v); }
double lume_bi_ceil(double v)  { return ceil(v); }
double lume_bi_round(double v) { return round(v); }

/* trig / hyperbolic / inverse-trig (信息计算科学扩展, 2026-10-31) */
double lume_bi_sin(double v)  { return sin(v); }
double lume_bi_cos(double v)  { return cos(v); }
double lume_bi_tan(double v)  { return tan(v); }
double lume_bi_asin(double v) { return asin(v); }
double lume_bi_acos(double v) { return acos(v); }
double lume_bi_atan(double v) { return atan(v); }
double lume_bi_atan2(double y, double x) { return atan2(y, x); }
double lume_bi_sinh(double v) { return sinh(v); }
double lume_bi_cosh(double v) { return cosh(v); }
double lume_bi_tanh(double v) { return tanh(v); }
double lume_bi_asinh(double v){ return asinh(v); }
double lume_bi_acosh(double v){ return acosh(v); }
double lume_bi_atanh(double v){ return atanh(v); }

/* ------------------------------------------------------------------ *
 * Statistical distribution builtins (P4, 2026-10-20).
 *
 * The medical-stats pipeline needs p-values: correlation r -> t tail,
 * group-baseline t / chi-square, regression coefficient t / Wald tests.
 * The engine's hand-written `normal_quantile` set the house style for
 * self-contained numerical code, so these live here as plain C on top of
 * math.h — erf/lgamma from the C library, the regularized incomplete
 * Gamma and Beta as self-authored series / continued fractions (the
 * standard Temme / Lentz forms), and t / chi-square CDFs as one-liners
 * on top of them.
 *
 * The native backend has no error channel of its own, so out-of-domain
 * arguments come back as NaN (the interpreter's twin implementations
 * report vm_set_error instead). The CDFs clamp at their tails the way a
 * CDF should (x <= 0 -> 0, +inf -> 1).
 * ------------------------------------------------------------------ */

/* Regularized incomplete Gamma P(a,x), lower tail. Series form, good for
 * x < a+1. The prefactor goes through exp() so huge a or x underflows to
 * zero instead of overflowing to inf. */
/* ============ 3. Statistical math builtins (normcdf / igamma / ibeta / t / chi-squared CDF) ============ */
static double igamma_series(double a, double x)
{
    double lnf = -x + a * log(x) - lgamma(a);
    if (lnf < -745.0) return 0.0;      /* exp underflow */
    double term = 1.0 / a, sum = term;
    for (int n = 1; n < 2000; n++) {
        term *= x / (a + n);
        sum += term;
        if (term < sum * 1e-15) break;
    }
    return exp(lnf) * sum;
}

/* Regularized incomplete Gamma Q(a,x) = 1 - P(a,x), upper tail, via the
 * Temme continued fraction, good for x >= a+1. Evaluated with the modified
 * Lentz algorithm so a divergent-looking early term cannot blow up. */
static double igamma_cf(double a, double x)
{
    double lnf = -x + a * log(x) - lgamma(a);
    if (lnf < -745.0) return 0.0;
    double b = x + 1.0 - a;
    double c = 1.0e30, d = 1.0 / b, h = d;   /* c ~ 1/FPMIN (Lentz) */
    for (int i = 1; i < 2000; i++) {
        double an = -(double)i * (i - a);
        b += 2.0;
        d = an * d + b;
        if (fabs(d) < 1e-30) d = 1e-30;
        c = b + an / c;
        if (fabs(c) < 1e-30) c = 1e-30;
        d = 1.0 / d;
        double del = d * c;
        h *= del;
        if (fabs(del - 1.0) < 1e-15) break;
    }
    return exp(lnf) * h;
}

/* Continued fraction for the incomplete Beta (Lentz), the I_x(a,b) core. */
static double ibeta_cf(double a, double b, double x)
{
    double qab = a + b, qap = a + 1.0, qam = a - 1.0;
    double c = 1.0, d = 1.0 - qab * x / qap;
    if (fabs(d) < 1e-30) d = 1e-30;
    d = 1.0 / d;
    double h = d;
    for (int m = 1; m <= 2000; m++) {
        int m2 = 2 * m;
        double aa = (double)m * (b - m) * x / ((qam + m2) * (a + m2));
        d = 1.0 + aa * d;
        if (fabs(d) < 1e-30) d = 1e-30;
        c = 1.0 + aa / c;
        if (fabs(c) < 1e-30) c = 1e-30;
        d = 1.0 / d;
        h *= d * c;
        aa = -(a + m) * (qab + m) * x / ((a + m2) * (qap + m2));
        d = 1.0 + aa * d;
        if (fabs(d) < 1e-30) d = 1e-30;
        c = 1.0 + aa / c;
        if (fabs(c) < 1e-30) c = 1e-30;
        d = 1.0 / d;
        double del = d * c;
        h *= del;
        if (fabs(del - 1.0) < 1e-15) break;
    }
    return h;
}

double lume_bi_erf(double x) { return erf(x); }

double lume_bi_normcdf(double x)
{
    /* Phi(x) = (1 + erf(x/sqrt(2)))/2; 1/sqrt(2) written out so MSVC's
     * missing M_SQRT1_2 cannot bite. */
    return 0.5 * (1.0 + erf(x * 0.70710678118654752440));
}

/* Inverse standard-normal CDF Phi^{-1}(p). Acklam's rational
 * approximation (rev. 2011): max |error| ~1.15e-9, with dedicated
 * low/high-tail branches so extreme p keep full precision. p outside
 * (0,1) answers NAN — the native backend has no error channel (the
 * interpreter's twin reports vm_set_error). */
double lume_bi_norminv(double p)
{
    static const double a[6] = { -3.969683028665376e+01, 2.209460984245205e+02,
        -2.759285104469687e+02, 1.383577518672690e+02, -3.066479806614716e+01,
        2.506628277459239e+00 };
    static const double b[5] = { -5.447609879822406e+01, 1.615858368580409e+02,
        -1.556989798598866e+02, 6.680131188771972e+01, -1.328068155288572e+01 };
    static const double c[6] = { -7.784894002430293e-03, -3.223964580411365e-01,
        -2.400758277161838e+00, -2.549732539343734e+00, 4.374664141464968e+00,
        2.938163982698783e+00 };
    static const double d[4] = { 7.784695709041462e-03, 3.224671290700398e-01,
        2.445134137142996e+00, 3.754408661907416e+00 };
    static const double plow = 0.02425, phigh = 0.97575;
    double q, r;

    if (p <= 0.0 || p >= 1.0) return NAN;
    if (p < plow) {
        q = sqrt(-2.0 * log(p));
        return (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
               ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
    }
    if (p > phigh) {
        q = sqrt(-2.0 * log(1.0 - p));
        return -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
                ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
    }
    q = p - 0.5;
    r = q * q;
    return (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q /
           (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1.0);
}

/* ------------------------------------------------------------------ *
 * Monte Carlo RNG builtins (2026-10-24).
 *
 * Deterministic PCG32 (O'Neill, PCG-XSH-RR) behind a fixed default seed,
 * so the same program produces the same stream on every run and every
 * backend — the interpreter (builtins_math.c) and both native backends
 * share the same constants and the same consume order, keeping output
 * byte-identical. seed(n) re-bases the stream for reproducible
 * experiments. rand() maps the top 24 bits to [0,1); rand_normal adds a
 * 2^-25 bias so u1/u2 stay in (0,1) and log() cannot hit zero.
 * ------------------------------------------------------------------ */
static uint64_t rng_state = 0x853c49e6748fea9bULL;
static uint64_t rng_inc   = 0xda3e39cb94b95bdbULL;

static uint32_t rng_next(void)
{
    uint64_t old = rng_state;
    rng_state = old * 6364136223846793005ULL + rng_inc;
    uint32_t xs = (uint32_t)(((old >> 18u) ^ old) >> 27u);
    uint32_t rot = (uint32_t)(old >> 59u);
    return (xs >> rot) | (xs << ((32u - rot) & 31u));
}

int64_t lume_bi_seed(int64_t s)
{
    rng_state = (uint64_t)s;
    rng_inc   = 0xda3e39cb94b95bdbULL;
    return s;
}

double lume_bi_rand(void)
{
    return (double)(rng_next() >> 8) * 0.000000059604644775390625; /* 2^-24 */
}

double lume_bi_rand_range(double lo, double hi)
{
    if (!isfinite(lo) || !isfinite(hi) || hi < lo) return NAN;
    return lo + (hi - lo) * lume_bi_rand();
}

int64_t lume_bi_rand_int(int64_t lo, int64_t hi)
{
    if (hi < lo) return -1;   /* no error channel natively; interp reports */
    uint64_t span = (uint64_t)(hi - lo) + 1ULL;
    uint64_t r = (uint64_t)rng_next() | ((uint64_t)rng_next() << 32u);
    return lo + (int64_t)(r % span);
}

double lume_bi_rand_normal(double mu, double sigma)
{
    double u1 = (double)(rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125; /* +2^-25 */
    double u2 = (double)(rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    double z = sqrt(-2.0 * log(u1)) * cos(6.28318530717958647693 * u2);
    return mu + sigma * z;
}

/* Bernoulli draw: 1 with probability p (0 <= p <= 1), else 0. The draw is
 * the same rand() the interpreter uses, so the fixed stream keeps every
 * backend identical; an out-of-range p answers 0 natively (the interpreter
 * reports an error). */
int64_t lume_bi_rand_bool(double p)
{
    if (!isfinite(p) || p < 0.0 || p > 1.0) return 0;
    return ((double)(rng_next() >> 8) * 0.000000059604644775390625) < p;
}

/* Exponential(rate): inverse-CDF -ln(u)/rate, with the same 2^-25 anti-zero
 * bias on u as rand_normal (u == 0 would give +inf). */
double lume_bi_rand_exponential(double rate)
{
    if (!isfinite(rate) || rate <= 0.0) return NAN;
    double u = (double)(rng_next() >> 8) * 0.000000059604644775390625
               + 0.0000000298023223876953125;
    return -log(u) / rate;
}

/* Poisson(lambda): Knuth's multiplicative method. Each step consumes one
 * u (biased like rand_normal); exp(-lambda) == 0 means lambda is so large
 * the loop could never terminate, so that answers -1 natively (the
 * interpreter reports an error). */
int64_t lume_bi_rand_poisson(double lambda)
{
    if (!isfinite(lambda) || lambda <= 0.0) return -1;
    double l = exp(-lambda);
    if (!(l > 0.0)) return -1;
    double p = 1.0;
    int64_t k = 0;
    do {
        k++;
        double u = (double)(rng_next() >> 8) * 0.000000059604644775390625
                   + 0.0000000298023223876953125;
        p *= u;
    } while (p > l);
    return k - 1;
}

/* Continuous samplers (2026-10-25): gamma / beta / chisq / student_t /
 * cauchy on the same deterministic PCG32 stream. All answer NAN natively
 * for invalid parameters (the interpreter reports an error instead). */
double lume_bi_rand_cauchy(double loc, double scale)
{
    if (!isfinite(loc) || !isfinite(scale) || scale <= 0.0) return NAN;
    double u = (double)(rng_next() >> 8) * 0.000000059604644775390625;
    return loc + scale * tan(3.14159265358979323846 * (u - 0.5));
}

/* Gamma sample, Marsaglia-Tsang 2000 (ACM TOMS, algorithm 679). shape < 1
 * uses the boost trick — sample shape+1, then raise a fresh draw to
 * 1/shape; shape >= 1 runs the rejection loop, one Box-Muller z (two
 * draws) plus one u per round. The loop count is data-dependent, but the
 * fixed stream makes the accepted value — and the next consumer's stream
 * position — identical across backends and runs. */
static double bi_gamma_sample(double shape)
{
    if (shape < 1.0)
        return bi_gamma_sample(shape + 1.0)
               * pow((double)(rng_next() >> 8) * 0.000000059604644775390625,
                     1.0 / shape);
    double d = shape - 0.3333333333333333;
    double c = 1.0 / sqrt(9.0 * d);
    for (;;) {
        double u1 = (double)(rng_next() >> 8) * 0.000000059604644775390625
                    + 0.0000000298023223876953125;
        double u2 = (double)(rng_next() >> 8) * 0.000000059604644775390625
                    + 0.0000000298023223876953125;
        double z = sqrt(-2.0 * log(u1)) * cos(6.28318530717958647693 * u2);
        double v = (1.0 + c * z);
        v = v * v * v;
        if (v <= 0.0) continue;
        double u = (double)(rng_next() >> 8) * 0.000000059604644775390625;
        if (u < 1.0 - 0.0331 * z * z * z * z) return d * v;
        if (log(u) < 0.5 * z * z + d * (1.0 - v + log(v))) return d * v;
    }
}

/* Gamma(shape, rate), rate-parameterised: mean shape/rate. */
double lume_bi_rand_gamma(double shape, double rate)
{
    if (!isfinite(shape) || !isfinite(rate) || shape <= 0.0 || rate <= 0.0) return NAN;
    return bi_gamma_sample(shape) / rate;
}

/* Beta(a, b): Ga / (Ga + Gb) from two sequential gamma samples. */
double lume_bi_rand_beta(double a, double b)
{
    if (!isfinite(a) || !isfinite(b) || a <= 0.0 || b <= 0.0) return NAN;
    double ga = bi_gamma_sample(a);
    double gb = bi_gamma_sample(b);
    return ga / (ga + gb);
}

/* Chi-squared(k): Gamma(k/2, 1/2), i.e. twice a gamma(k/2) sample. */
double lume_bi_rand_chisq(double k)
{
    if (!isfinite(k) || k <= 0.0) return NAN;
    return 2.0 * bi_gamma_sample(0.5 * k);
}

/* Student t(df): Z / sqrt(V/df), Z a standard normal (Box-Muller, two
 * draws) and V ~ chisq(df); the consume order is 2 + the chisq draws. */
double lume_bi_rand_student_t(double df)
{
    if (!isfinite(df) || df <= 0.0) return NAN;
    double u1 = (double)(rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    double u2 = (double)(rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    double z = sqrt(-2.0 * log(u1)) * cos(6.28318530717958647693 * u2);
    double v = 2.0 * bi_gamma_sample(0.5 * df);
    return z / sqrt(v / df);
}

/* Inverse-transform samplers (2026-10-26): geometric / weibull / logistic
 * / pareto / laplace, each consuming exactly one biased draw. All carry
 * the 2^-25 anti-zero bias (ln has poles at the endpoints); laplace's
 * |ub-0.5| stays clear of 0 the same way. Invalid parameters answer -1 /
 * NAN natively (the interpreter reports an error instead). */
int64_t lume_bi_rand_geometric(double p)
{
    if (!isfinite(p) || p <= 0.0 || p > 1.0) return -1;
    double ub = (double)(rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    return (int64_t)floor(log(ub) / log(1.0 - p));
}

double lume_bi_rand_weibull(double shape, double scale)
{
    if (!isfinite(shape) || !isfinite(scale) || shape <= 0.0 || scale <= 0.0) return NAN;
    double ub = (double)(rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    return scale * pow(-log(ub), 1.0 / shape);
}

double lume_bi_rand_logistic(double mu, double s)
{
    if (!isfinite(mu) || !isfinite(s) || s <= 0.0) return NAN;
    double ub = (double)(rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    return mu + s * log(ub / (1.0 - ub));
}

double lume_bi_rand_pareto(double xm, double alpha)
{
    if (!isfinite(xm) || !isfinite(alpha) || xm <= 0.0 || alpha <= 0.0) return NAN;
    double ub = (double)(rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    return xm / pow(ub, 1.0 / alpha);
}

double lume_bi_rand_laplace(double mu, double b)
{
    if (!isfinite(mu) || !isfinite(b) || b <= 0.0) return NAN;
    double ub = (double)(rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    double s = (ub < 0.5) ? -1.0 : 1.0;
    return mu - b * s * log(1.0 - 2.0 * fabs(ub - 0.5));
}

/* Mixed samplers (2026-10-27): binomial / lognormal / gumbel / rayleigh /
 * triangular on the same deterministic stream. rand_binomial consumes n
 * plain draws (u < p counts a success, matching rand_bool); rand_lognormal
 * is exp(Box-Muller) on two biased draws; gumbel / rayleigh are one biased
 * draw (double log has no pole inside the biased domain); triangular is
 * the symmetric inverse CDF on one plain draw (no poles). Invalid
 * parameters answer -1 / NAN natively (the interpreter reports errors). */
int64_t lume_bi_rand_binomial(int64_t n, double p)
{
    if (n < 0 || !isfinite(p) || p < 0.0 || p > 1.0) return -1;
    int64_t k = 0;
    for (int64_t i = 0; i < n; i++) {
        double u = (double)(rng_next() >> 8) * 0.000000059604644775390625;
        if (u < p) k++;
    }
    return k;
}

double lume_bi_rand_lognormal(double mu, double sigma)
{
    if (!isfinite(mu) || !isfinite(sigma) || sigma <= 0.0) return NAN;
    double u1 = (double)(rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    double u2 = (double)(rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    double z = sqrt(-2.0 * log(u1)) * cos(6.28318530717958647693 * u2);
    return exp(mu + sigma * z);
}

double lume_bi_rand_gumbel(double mu, double beta)
{
    if (!isfinite(mu) || !isfinite(beta) || beta <= 0.0) return NAN;
    double ub = (double)(rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    return mu - beta * log(-log(ub));
}

double lume_bi_rand_rayleigh(double scale)
{
    if (!isfinite(scale) || scale <= 0.0) return NAN;
    double ub = (double)(rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    return scale * sqrt(-2.0 * log(ub));
}

double lume_bi_rand_triangular(double lo, double hi)
{
    if (!isfinite(lo) || !isfinite(hi) || hi <= lo) return NAN;
    double u = (double)(rng_next() >> 8) * 0.000000059604644775390625;
    double span = hi - lo;
    if (u < 0.5)
        return lo + sqrt(0.5 * u) * span;
    return hi - sqrt(0.5 * (1.0 - u)) * span;
}

/* Advanced samplers (2026-10-28): zipf / negative-binomial / erlang /
 * von Mises / multinomial on the same deterministic stream. rand_zipf
 * precomputes the i^-s weights per call and answers one plain draw
 * against the cumulative mass (O(n) setup; TY_INT); rand_negative_binomial
 * sums r geometric failure counts (r biased draws; TY_INT); rand_erlang
 * sums k exponentials (k biased draws); rand_von_mises runs the
 * Best-Fisher rejection loop — each round consumes exactly two draws (one
 * plain for z, one biased for the acceptance test), so the data-dependent
 * round count stays byte-identical across backends; kappa = 0 (and the
 * vanishing-rho case) falls back to one plain draw on the uniform circle;
 * rand_multinomial runs n weighted draws against the probs list and
 * answers a fresh int list (n plain draws; an empty / invalid probs list
 * answers an empty list, like shuffle's null-array case). */
int64_t lume_bi_rand_zipf(int64_t n, double s)
{
    if (n < 1 || !isfinite(s) || s <= 1.0) return -1;
    double total = 0.0;
    for (int64_t i = 1; i <= n; i++) total += pow((double)i, -s);
    double t = (double)(rng_next() >> 8) * 0.000000059604644775390625 * total;
    double acc = 0.0;
    for (int64_t i = 1; i <= n; i++) {
        acc += pow((double)i, -s);
        if (t < acc) return i;
    }
    return n;
}

int64_t lume_bi_rand_negative_binomial(int64_t r, double p)
{
    if (r < 1 || !isfinite(p) || p <= 0.0 || p >= 1.0) return -1;
    int64_t k = 0;
    double lq = log(1.0 - p);
    for (int64_t i = 0; i < r; i++) {
        double ub = (double)(rng_next() >> 8) * 0.000000059604644775390625
                    + 0.0000000298023223876953125;
        k += (int64_t)(log(ub) / lq);   /* floor: both logs negative */
    }
    return k;
}

double lume_bi_rand_erlang(int64_t k, double rate)
{
    if (k < 1 || !isfinite(rate) || rate <= 0.0) return NAN;
    double s = 0.0;
    for (int64_t i = 0; i < k; i++) {
        double ub = (double)(rng_next() >> 8) * 0.000000059604644775390625
                    + 0.0000000298023223876953125;
        s += -log(ub) / rate;
    }
    return s;
}

double lume_bi_rand_von_mises(double mu, double kappa)
{
    if (!isfinite(mu) || !isfinite(kappa) || kappa < 0.0) return NAN;
    if (kappa == 0.0) {
        double u = (double)(rng_next() >> 8) * 0.000000059604644775390625;
        return mu + (u - 0.5) * 6.28318530717958647693;
    }
    double tau = 1.0 + sqrt(1.0 + 4.0 * kappa * kappa);
    double rho = (tau - sqrt(2.0 * tau)) / (2.0 * kappa);
    if (rho == 0.0) {   /* kappa so small the Taylor term vanishes: uniform */
        double u = (double)(rng_next() >> 8) * 0.000000059604644775390625;
        return mu + (u - 0.5) * 6.28318530717958647693;
    }
    double r = (1.0 + rho * rho) / (2.0 * rho);
    for (;;) {
        double u1 = (double)(rng_next() >> 8) * 0.000000059604644775390625;
        double u2 = (double)(rng_next() >> 8) * 0.000000059604644775390625
                    + 0.0000000298023223876953125;
        double z = cos(3.14159265358979323846 * u1);
        double f = (1.0 + r * z) / (r + z);
        double c = kappa * (r - f);
        if (c * (2.0 - c) - u2 > 0.0 || log(c / u2) + 1.0 - c >= 0.0)
            return mu + (u1 < 0.5 ? -1.0 : 1.0) * acos(f);
    }
}

double lume_bi_lgamma(double x) { return lgamma(x); }

double lume_bi_gamma(double x)  { return exp(lgamma(x)); }

/* Regularized incomplete Gamma P(a,x): series below a+1, 1 - Q above. */
double lume_bi_igamma(double a, double x)
{
    if (a <= 0.0 || x < 0.0 || !isfinite(a)) return NAN;
    if (x == 0.0) return 0.0;
    if (!isfinite(x)) return 1.0;
    return x < a + 1.0 ? igamma_series(a, x) : 1.0 - igamma_cf(a, x);
}

/* Regularized incomplete Beta I_x(a,b). Uses the symmetry I_x(a,b) =
 * 1 - I_{1-x}(b,a) on the right half so the continued fraction stays on
 * its convergent side. */
double lume_bi_ibeta(double a, double b, double x)
{
    if (a <= 0.0 || b <= 0.0 || x < 0.0 || x > 1.0) return NAN;
    if (x == 0.0) return 0.0;
    if (x == 1.0) return 1.0;
    double lnbt = lgamma(a) + lgamma(b) - lgamma(a + b);
    double lfront = a * log(x) + b * log1p(-x) - lnbt;
    if (x < (a + 1.0) / (a + b + 2.0)) {
        if (lfront < -745.0) return 0.0;
        return exp(lfront) * ibeta_cf(a, b, x) / a;
    }
    /* Right half: 1 - I_{1-x}(b,a); front shares lnbt so only the flipped
     * powers change. */
    double lr = b * log(1.0 - x) + a * log(x) - lnbt;
    if (lr < -745.0) return 1.0;
    return 1.0 - exp(lr) * ibeta_cf(b, a, 1.0 - x) / b;
}

/* Student t CDF. P(T <= t) = 1 - 0.5 * I_{df/(df+t^2)}(df/2, 1/2), with the
 * mirror P(T <= -t) = 1 - P(T <= t) fixing the negative half. */
double lume_bi_tdist_cdf(double t, double df)
{
    if (df <= 0.0 || !isfinite(df)) return NAN;
    if (!isfinite(t)) return t < 0.0 ? 0.0 : 1.0;
    double x = df / (df + t * t);
    double ib = lume_bi_ibeta(df / 2.0, 0.5, x);
    return t >= 0.0 ? 1.0 - 0.5 * ib : 0.5 * ib;
}

/* Chi-square CDF: P(X <= x) = igamma(df/2, x/2). */
double lume_bi_chisq_cdf(double x, double df)
{
    if (df <= 0.0 || !isfinite(df)) return NAN;
    if (x <= 0.0) return 0.0;
    if (!isfinite(x)) return 1.0;
    return lume_bi_igamma(df / 2.0, x / 2.0);
}


int64_t   lume_bi_int(double v)  { return (int64_t)v; }
double lume_bi_float(int64_t v)  { return (double)v; }
int64_t lume_bi_len_s(const char *s)
{ return lume_str_len(s); }

/* ------------------------------------------------------------------ *
 * List and map objects.
 *
 * The interpreter keeps every value behind a GC-managed Value, so a list is
 * an Obj and a map is an Obj. The native backend has no GC, so these are
 * plain malloc'd records reached through an opaque pointer — codegen knows
 * the static element type and picks whichever helper fits, which is why the
 * slots carry a tag instead of a whole union: one push() lowers onto one
 * helper for ints, floats and strings alike.
 *
 * `num` holds an integer or the bit pattern of a double, `str` the body of
 * a string. A missing index reads as a zero slot rather than crashing: the
 * native path has no error channel of its own, and the type checker's
 * bounds rules are the thing that is supposed to keep indices in range.
 * ------------------------------------------------------------------ */

#define LUME_SLOT_INT    0
#define LUME_SLOT_FLOAT  1
#define LUME_SLOT_STR    2
