/* ===================== rt.c — table of contents =====================
 *
 *   1. Print helpers (lume_print_i64 / _double / _bool / _str / _null)                 (L66)
 *   2. String allocation & runtime helpers (LUME_STR_MIN)                              (L143)
 *   3. Statistical math builtins (normcdf / igamma / ibeta / t / chi-squared CDF)      (L218)
 *   4. Runtime value types: LumeSlot / LumeList / LumeMap / LumeClosure                (L373)
 *   5. List runtime: push / grow                                                       (L425)
 *   6. argv() — CLI trailing arguments (SPEC 5)                                        (L500)
 *   7. Value rendering: slot / list -> text & JSON (container_body / slot_emit / jb_*) (L548)
 *   8. Map runtime: grow / find                                                        (L885)
 *   9. Error handling & list sort                                                      (L978)
 *  10. Indexing & container type predicates                                            (L1057)
 *  11. Map put / get / accumulate                                                      (L1293)
 *  12. Value equality: slot / value / any                                              (L1537)
 *  13. Map helpers: len / print                                                        (L1702)
 *  14. JSON parser (text -> tagged-any tree)                                           (L1768)
 *  15. Builtins: contains / log / parse / bool                                         (L2122)
 *  16. Slot accessors: get / accumulate / length                                       (L2396)
 *  17. Password verification: crypt_verify / const_time_eq (P3)                        (L4818)
 *
 *  Compiled standalone by backend.c (LUME_RT_SRC) and linted via LINT_SRCS.
 *  No rt.h: this TU is self-contained; native/LLVM emit code links it.
 * ==================================================================== */

/* lume runtime (native backend) — non-variadic print helpers.
 *
 * Why this file exists: on macOS/arm64, `va_start` reads an argument save area
 * that the *caller* is required to build — that is why the C compiler emits a
 * `str x8, [sp]` sequence before `bl _printf`. A hand-written .ll that simply
 * leaves a value in x1 prints garbage (the callee re-reads whatever the stack
 * happens to hold). Declaring printf with a fixed prototype does not help,
 * because the broken part is the caller-side save area, not the signature.
 *
 * These helpers are compiled *from C*, so the compiler emits a correctly set
 * up call; the IR backend only issues ordinary non-variadic calls to them,
 * which pass arguments in plain integer registers.
 */

#include "lume_str_abi.h"

#include <math.h>
#include <regex.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__)
#include <sys/syscall.h>
#include <unistd.h>
#endif

/* Windows CRT defaults stdout/stderr to text mode, translating a '\n' written
 * by the C runtime into '\r\n'. That makes program output redirected to a file
 * differ from the LF-terminated expected files the test suite diffs against (and
 * from POSIX output), so native-text / native-consistency / ai-verify fail on
 * Windows while the same binaries pass on macOS/Linux. Put redirect/piped
 * streams into binary mode so output is byte-identical across platforms. This
 * mirrors the per-entry _setmode calls already in bridge_mcp.c / bridge_lsp.c,
 * lifted to the shared runtime so the interpreter and every native-compiled
 * program (both link rt.o) are covered from one place. Guarded to Windows: the
 * functions and macros below do not exist elsewhere. */
#if defined(_WIN32)
#include <io.h>
#include <fcntl.h>
static void lume_stdio_binary_init(void) __attribute__((constructor));
static void lume_stdio_binary_init(void) {
    if (!_isatty(_fileno(stdout))) _setmode(_fileno(stdout), _O_BINARY);
    if (!_isatty(_fileno(stderr))) _setmode(_fileno(stderr), _O_BINARY);
}
#endif

/* ============ 1. Print helpers (lume_print_i64 / _double / _bool / _str / _null) ============ */
static int emit(const char *s)
{
    fputs(s, stdout);
    return (int)strlen(s);
}

/* Defined below but called from lume_print_str's null guard. */
int64_t lume_print_null(void);

int64_t lume_print_i64(int64_t v)
{
    char buf[40];
    /* (long long): int64_t is `long` on Linux LP64, so a bare %lld makes the
     * runtime cc -O2 step (backend.c) print -Wformat warnings — and
     * native_backends.sh treats any compiler output as a failure. */
    int n = snprintf(buf, sizeof buf, "%lld\n", (long long)v);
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
    int n = snprintf(buf, sizeof buf, "%g\n", v);
    emit(buf);
    return n;
}

int64_t lume_print_bool(int64_t v)
{
    return emit(v ? "true\n" : "false\n");
}

int64_t lume_print_str(const char *s)
{
    /* Same line-ending contract as the other helpers: every print() ends the
     * line, so mixed int/string output stays readable.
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
    int n = emit(s);
    return n + emit("\n");
}

/* `null` has no value to pass — it prints the bare word and takes no
 * argument, so `print(null)` matches the interpreter's "null" exactly. */
int64_t lume_print_null(void)
{
    return emit("null\n");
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
 * P13: every runtime string is a 32-byte header followed by its bytes. The
 * pointer handed to IR / bridges points at the DATA, so existing fputs/%s
 * code keeps working; the byte length lives at s-32. Keeping the data pointer
 * (rather than the header pointer) as the ABI value is what preserves the
 * +16 tag probe in ctr_kind()/ptr_is_slot(): short strings still have zeroed
 * padding past their data, exactly as under the old LUME_STR_MIN scheme.
 */
static char *lume_alloc_str(const void *src, size_t len)
{
    size_t cap = len + 1 < LUME_STR_HDR ? LUME_STR_HDR : len + 1;
    char *p = (char *)calloc(1, LUME_STR_HDR + cap);
    if (!p) return NULL;
    LumeStrHdr *h = (LumeStrHdr *)(void *)p;
    h->len = (int64_t)len;
    h->cap = (int64_t)cap;
    h->magic = LUME_STR_MAGIC;
    if (src && len) memcpy(p + LUME_STR_HDR, src, len);
    return p + LUME_STR_HDR;
}

/* Length of a runtime string. The magic check keeps the helper usable on the
 * handful of plain C strings that still live inside rt.c (error text, printf
 * formats); every value crossing the IR/bridge boundary carries the header. */
static int64_t lume_str_len(const char *s)
{
    if (!s) return 0;
    const LumeStrHdr *h = (const LumeStrHdr *)(void *)(s - LUME_STR_HDR);
    return h->magic == LUME_STR_MAGIC ? h->len : (int64_t)strlen(s);
}

/* Fix up the header when a caller allocates with an upper-bound capacity and
 * writes fewer bytes (base64 padding, JSON escape buffers). */
static void lume_str_set_len(char *s, int64_t n)
{
    if (s) ((LumeStrHdr *)(void *)(s - LUME_STR_HDR))->len = n;
}

/* P13 strings hand out the DATA pointer, so free() must step back over the
 * header. Calling free() on the data pointer corrupts the heap. */
static void lume_str_free(char *s)
{
    if (s) free((void *)(s - LUME_STR_HDR));
}

/* Duplicate preserving embedded NULs. Use this instead of dup_str() when the
 * source is a runtime string; dup_str() remains the C-literal helper. */
static char *lume_dup_str(const char *s)
{
    if (!s) return lume_alloc_str(NULL, 0);
    int64_t n = lume_str_len(s);
    return lume_alloc_str(s, (size_t)n);
}

static char *dup_str(const char *s)
{
    if (!s) return lume_alloc_str(NULL, 0);
    return lume_alloc_str(s, strlen(s));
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

/* Native bridges take an optional explicit byte length for string arguments.
 *
 *   len >= 0  the emitter proved the argument is a string literal; the value
 *             is its unescaped byte count (embedded NUL included).
 *   len == -1 plain native C-string contract: strlen().
 *   len == -2 DYNAMIC: look up a bridge-produced string in the registry
 *             below, and fall back to strlen() when it was never registered.
 *
 * -2 is what the emitters pass for every non-literal argument. It closes the
 * common chaining gap ("sha256(base64_decode(...))", "cat(...)" fed to len()
 * or write_file) without changing the i8* / i64 bridge signatures or taking
 * on the P13 value-representation redesign. The registry is strictly
 * best-effort: a collision or an unregistered pointer only restores the old
 * strlen() truncation, it can never produce a wrong length. Entries are never
 * removed because native strings are not freed (no GC in the compiled ABI). */
#define LUME_LEN_DYNAMIC (-2)
#define RT_LEN_CACHE_BITS 12
#define RT_LEN_CACHE_SIZE (1u << RT_LEN_CACHE_BITS)
#define RT_LEN_PROBE_MAX 8

static struct { const char *p; size_t n; } rt_len_cache[RT_LEN_CACHE_SIZE];

static size_t rt_len_slot(const char *p)
{
    uintptr_t h = (uintptr_t)p;
    h ^= h >> 33;
    h *= (uintptr_t)0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    return (size_t)h & (RT_LEN_CACHE_SIZE - 1);
}

void lume_rt_str_remember(const char *s, size_t n)
{
    if (!s) return;
    size_t i = rt_len_slot(s);
    for (size_t k = 0; k < RT_LEN_PROBE_MAX; k++) {
        size_t at = (i + k) & (RT_LEN_CACHE_SIZE - 1);
        if (rt_len_cache[at].p == s || !rt_len_cache[at].p) {
            rt_len_cache[at].p = s;
            rt_len_cache[at].n = n;
            return;
        }
    }
    /* Table locally full: overwrite the home slot. Losing an entry only
     * degrades that pointer to strlen(), never a memory-safety issue. */
    rt_len_cache[i].p = s;
    rt_len_cache[i].n = n;
}

static size_t rt_str_len(const char *s, int64_t len)
{
    if (len >= 0) return (size_t)len;
    if (len == LUME_LEN_DYNAMIC && s) {
        size_t i = rt_len_slot(s);
        for (size_t k = 0; k < RT_LEN_PROBE_MAX; k++) {
            size_t at = (i + k) & (RT_LEN_CACHE_SIZE - 1);
            if (!rt_len_cache[at].p) break;
            if (rt_len_cache[at].p == s) return rt_len_cache[at].n;
        }
    }
    return s ? strlen(s) : 0;
}

/* bridge_native.c is compiled into the interpreter too, where rt.o is absent.
 * It links against this wrapper only in native builds (LUME_HAS_SQLITE). */
size_t lume_rt_str_len(const char *s, int64_t len) { return rt_str_len(s, len); }

char *lume_bi_cat(const char *a, const char *b, int64_t alen, int64_t blen)
{
    size_t na = rt_str_len(a, alen);
    size_t nb = rt_str_len(b, blen);
    char *p = lume_alloc_str(NULL, na + nb);
    if (!p) return NULL;
    memcpy(p, a, na);
    memcpy(p + na, b, nb);
    lume_rt_str_remember(p, na + nb);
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
int64_t lume_bi_len_s(const char *s, int64_t len)
{ return (int64_t)rt_str_len(s, len); }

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
/* ============ 4. Runtime value types: LumeSlot / LumeList / LumeMap / LumeClosure ============ */
/* A nested container: another LumeList or LumeMap, reached through the same
 * opaque i8* everything else travels as. Before this tag every slot held a
 * scalar, so `{ a: { b: 1 } }` and `[[1,2],[3]]` could not be built at all —
 * the emitters refused with "map values must be int, float or string" /
 * "list elements must be int, float or string" while the interpreter has
 * always accepted them. */
#define LUME_SLOT_OBJ    3
/* A bool. The interpreter renders `true`/`false` inside containers, so the
 * native side needs its own tag rather than borrowing LUME_SLOT_INT (which
 * rendered container bools as 1/0). `num` is 0 or 1. */
#define LUME_SLOT_BOOL   4

typedef struct { int64_t num; const char *str; int tag; } LumeSlot;

/* Which container kind an LUME_SLOT_OBJ pointer refers to. A bare i8* does
 * not say, and the printer has to know to walk it as a list or as a map, so
 * the tag lives in the object itself and the slot just carries the address. */
#define LUME_CTR_LIST    0x4c49   /* 'LI' */
#define LUME_CTR_MAP     0x4d41   /* 'MA' */

typedef struct { int64_t len, cap; int kind; LumeSlot *items; }    LumeList;
typedef struct { int64_t len, cap; int kind; char **keys; LumeSlot *vals; } LumeMap;

/* A first-class function value for the native backends. `fn` is the raw
 * function pointer (a bitcast i8* in IR); `cap` is reserved for capture and
 * is always null in phase 1 (no-capture closures only). The whole struct is
 * opaque to the emitted IR — it travels as an i8* and the backends read
 * `.fn` / `.cap` by fixed byte offset (two pointers, so cap sits at +8). The
 * closure ABI is shared by both native backends so a `let f = (x) => ...`
 * yields the same record whether it runs through the text emitter or the
 * libLLVM emitter. */
typedef struct { void *fn; void *cap; } LumeClosure;

static void *rt_alloc(size_t n)
{
    void *p = calloc(1, n ? n : 1);
    if (!p) { fputs("lume(native): out of memory\n", stderr); exit(70); }
    return p;
}

/* Build a closure record. Called once per evaluation of a function literal;
 * each call returns a distinct heap record so closures stored in variables
 * keep stable addresses. Returns an opaque i8* to the compiled IR. */
LumeClosure *lume_closure_make(void *fn, void *cap)
{
    LumeClosure *c = rt_alloc(sizeof(LumeClosure));
    c->fn = fn;
    c->cap = cap;
    return c;
}

/* ============ 5. List runtime: push / grow ============ */
static void list_grow(LumeList *l)
{
    int64_t cap = l->cap ? l->cap * 2 : 8;
    LumeSlot *it = realloc(l->items, (size_t)cap * sizeof *it);
    if (!it) { fputs("lume(native): out of memory\n", stderr); exit(70); }
    memset(it + (size_t)l->cap, 0, (size_t)(cap - l->cap) * sizeof *it);
    l->items = it;
    l->cap = cap;
}

LumeList *lume_list_new(void)
{
    LumeList *l = rt_alloc(sizeof(LumeList));
    l->kind = LUME_CTR_LIST;
    return l;
}

int64_t lume_list_len(const LumeList *l) { return l ? l->len : 0; }

/* One push per element type: the caller picked the flavour from the static
 * type, so the slot can be filled without a tag round-trip. */
int64_t lume_list_push_i(LumeList *l, int64_t v)
{
    if (!l) return 0;
    if (l->len >= l->cap) list_grow(l);
    l->items[l->len].num = v;
    l->items[l->len].tag = LUME_SLOT_INT;
    return ++l->len;
}

/* Push a bool with its own tag so print()/str() render `true`/`false` the way
 * the interpreter does (an INT-tagged 1 rendered as `1`). */
int64_t lume_list_push_b(LumeList *l, int64_t v)
{
    if (!l) return 0;
    if (l->len >= l->cap) list_grow(l);
    l->items[l->len].num = v ? 1 : 0;
    l->items[l->len].tag = LUME_SLOT_BOOL;
    return ++l->len;
}

int64_t lume_list_push_f(LumeList *l, double v)
{
    if (!l) return 0;
    if (l->len >= l->cap) list_grow(l);
    int64_t bits;
    memcpy(&bits, &v, sizeof bits);
    l->items[l->len].num = bits;
    l->items[l->len].tag = LUME_SLOT_FLOAT;
    return ++l->len;
}

int64_t lume_list_push_s(LumeList *l, const char *v)
{
    if (!l) return 0;
    if (l->len >= l->cap) list_grow(l);
    l->items[l->len].str = v;
    l->items[l->len].tag = LUME_SLOT_STR;
    return ++l->len;
}

/* Push a nested container. `v` is the lume_list_new() / lume_map_new()
 * pointer, and its own `kind` is what tells a reader how to walk it later, so
 * one function serves both container kinds. */
int64_t lume_list_push_obj(LumeList *l, void *v)
{
    if (!l) return 0;
    if (l->len >= l->cap) list_grow(l);
    l->items[l->len].num = (int64_t)(intptr_t)v;
    l->items[l->len].str = NULL;
    l->items[l->len].tag = LUME_SLOT_OBJ;
    return ++l->len;
}

/* ============ 6. argv() — CLI trailing arguments (SPEC 5) ============ */
/* ---- argv() (SPEC 5): the script's trailing CLI arguments ----
 * The generated entry point calls lume_cli_init once, before any top-level
 * statement runs; lume_bi_argv then hands the stashed list back. Interpreter
 * parity: the list holds strings and is empty when the program received no
 * arguments. The argv[] array the C runtime hands main() lives for the whole
 * process, so push_s can store the pointers without copying. */
static LumeList *lume_argv_cache;
static int lume_argv_ready;

void lume_cli_init(int argc, char **argv)
{
    lume_argv_cache = lume_list_new();
    lume_argv_ready = 1;
    for (int i = 1; i < argc; i++) {
        if (!argv[i]) break;
        lume_list_push_s(lume_argv_cache, argv[i]);
    }
}

void *lume_bi_argv(void)
{
    if (!lume_argv_ready) {          /* embedded path that never ran the entry */
        lume_argv_cache = lume_list_new();
        lume_argv_ready = 1;
    }
    return lume_argv_cache;
}

/* Render one slot the way the interpreter would print it. The interpreter's
 * print() falls back to JSON for anything that is not a plain scalar, so a
 * string inside a list or a map keeps its quotes and escapes — `["a","b"]`,
 * not `[a,b]`.
 *
 * Writes straight to stdout and returns the byte count rather than handing
 * back a string: a nested container (LUME_SLOT_OBJ) is printed by recursing
 * into its own elements, which cannot render into a fixed buffer — the depth
 * is unbounded and two of them can sit side by side in one list. Scalars
 * still go through a static buffer, each emitted before the next is written. */
/* Mutually recursive: a container body holds slots, and a slot may hold a
 * container. Declared before either body so both can call the other. */
static int slot_emit(LumeSlot s);

/* Write a container's body -- the elements between the brackets, no brackets
 * and no trailing newline. Both printers and slot_emit's LUME_SLOT_OBJ branch
 * go through here, so a nested container renders by exactly the same rules as
 * a top-level one and the three cannot drift. The cast to LumeList is safe for
 * both shapes: `kind` is the first int in each and `len`/`cap` follow it. */
/* ============ 7. Value rendering: slot / list -> text & JSON (container_body / slot_emit / jb_*) ============ */
static int container_body(const void *p)
{
    const LumeList *as_list = (const LumeList *)p;
    if (as_list->kind != LUME_CTR_LIST) {
        const LumeMap *m = (const LumeMap *)p;
        int n = 0;
        for (int64_t i = 0; i < m->len; i++) {
            if (i) n += emit(",");
            n += emit("\"");
            n += emit(m->keys[i]);
            n += emit("\":");
            n += slot_emit(m->vals[i]);
        }
        return n;
    }
    int n = 0;
    for (int64_t i = 0; i < as_list->len; i++) {
        if (i) n += emit(",");
        n += slot_emit(as_list->items[i]);
    }
    return n;
}

static int slot_emit(LumeSlot s)
{
    if (s.tag == LUME_SLOT_OBJ) {
        /* The slot holds the container's address; its own `kind` says which
         * of the two container shapes it is, since an i8* does not. The
         * printers below end with a newline, so the brackets are written
         * here -- this is a container *inside* a value, not a whole one. */
        const void *p = (const void *)(intptr_t)s.num;
        if (!p) return emit("null");
        const LumeList *shape = (const LumeList *)p;
        int n = emit(shape->kind == LUME_CTR_LIST ? "[" : "{");
        n += container_body(p);
        return n + emit(shape->kind == LUME_CTR_LIST ? "]" : "}");
    }

    static char buf[1024];
    if (!s.str) s.str = "";
    switch (s.tag) {
    case LUME_SLOT_STR: {
        size_t n = 0;
        buf[0] = '\0';
        buf[n++] = '"';
        for (const unsigned char *p = (const unsigned char *)s.str;
             *p && n + 8 < sizeof buf; p++) {
            switch (*p) {
            case '"':  n += (size_t)snprintf(buf + n, sizeof buf - n, "\\\""); break;
            case '\\': n += (size_t)snprintf(buf + n, sizeof buf - n, "\\\\"); break;
            case '\n': n += (size_t)snprintf(buf + n, sizeof buf - n, "\\n");  break;
            case '\t': n += (size_t)snprintf(buf + n, sizeof buf - n, "\\t");  break;
            case '\r': n += (size_t)snprintf(buf + n, sizeof buf - n, "\\r");  break;
            default:
                if (*p < 0x20)
                    n += (size_t)snprintf(buf + n, sizeof buf - n, "\\u%04x", *p);
                else
                    buf[n++] = (char)*p;
            }
        }
        /* The closing quote has to be NUL-terminated, not just written: emit() is
         * fputs + strlen, so whatever the previous caller left in this static
         * buffer would still be read after it. That went unnoticed while every
         * string in a program was written once per run — the first use of the
         * buffer was always preceded by a longer one filling it, or by nothing
         * at all and a zeroed buffer. Recursion is what made it visible: a
         * nested container is the second string rendered into the same buffer,
         * so `{ a: "AAAAAAAAAAAAAAAA" }` followed by `{ x: { y: "s" } }` printed
         * `{"y":"s"AAAAAAAAAAAAAA}` -- the 16-byte tail of the earlier string,
         * because the short one left the old bytes in place after its quote. */
        size_t end = n < sizeof buf ? n : sizeof buf - 1;
        buf[end] = '"';
        buf[end + 1 < sizeof buf ? end + 1 : end] = '\0';
        return emit(buf);
    }
    case LUME_SLOT_FLOAT: {
        double d = 0;
        memcpy(&d, &s.num, sizeof d);
        snprintf(buf, sizeof buf, "%g", d);
        return emit(buf);
    }
    case LUME_SLOT_BOOL:
        return emit(s.num ? "true" : "false");
    default:              snprintf(buf, sizeof buf, "%lld", (long long)s.num); return emit(buf);
    }
}

/* Serialize a slot to a malloc'd JSON string with the same rendering rules
 * as print() (a string keeps its quotes and escapes, a float prints via %g).
 * Grows a private buffer instead of sharing slot_emit's static one: str()
 * can be called on values of arbitrary depth and size, and the static
 * buffer's documented tail bug (a shorter string leaving the previous one's
 * bytes after its closing quote) becomes a real correctness hazard here.
 * Caller frees the result. */
typedef struct { char *p; size_t len, cap; } JsonBuf;

static void jb_putc(JsonBuf *b, char c)
{
    if (b->len + 1 >= b->cap) {
        b->cap = b->cap ? b->cap * 2 : 64;
        b->p = realloc(b->p, b->cap);
        if (!b->p) { fputs("lume(native): out of memory\n", stderr); exit(70); }
    }
    b->p[b->len++] = c;
}

static void jb_puts(JsonBuf *b, const char *s) { while (*s) jb_putc(b, *s++); }

static void jb_escape(JsonBuf *b, const char *s)
{
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
        case '"':  jb_puts(b, "\\\""); break;
        case '\\': jb_puts(b, "\\\\"); break;
        case '\n': jb_puts(b, "\\n");  break;
        case '\t': jb_puts(b, "\\t");  break;
        case '\r': jb_puts(b, "\\r");  break;
        case '\b': jb_puts(b, "\\b");  break;
        case '\f': jb_puts(b, "\\f");  break;
        default:
            if (*p < 0x20) {
                char tmp[8];
                snprintf(tmp, sizeof tmp, "\\u%04x", *p);
                jb_puts(b, tmp);
            } else {
                jb_putc(b, (char)*p);
            }
        }
    }
}

/* Mutually recursive with itself: a slot may hold a container, a container
 * body holds slots. */
static void slot_to_json(JsonBuf *b, LumeSlot s)
{
    switch (s.tag) {
    case LUME_SLOT_OBJ: {
        const void *p = (const void *)(intptr_t)s.num;
        if (!p) { jb_puts(b, "null"); return; }
        const LumeList *shape = (const LumeList *)p;
        if (shape->kind == LUME_CTR_LIST) {
            jb_putc(b, '[');
            for (int64_t i = 0; i < shape->len; i++) {
                if (i) jb_putc(b, ',');
                slot_to_json(b, shape->items[i]);
            }
            jb_putc(b, ']');
        } else {
            const LumeMap *m = (const LumeMap *)p;
            jb_putc(b, '{');
            for (int64_t i = 0; i < m->len; i++) {
                if (i) jb_putc(b, ',');
                jb_putc(b, '"');
                jb_escape(b, m->keys[i]);
                jb_puts(b, "\":");
                slot_to_json(b, m->vals[i]);
            }
            jb_putc(b, '}');
        }
        return;
    }
    case LUME_SLOT_STR:
        jb_putc(b, '"');
        jb_escape(b, s.str ? s.str : "");
        jb_putc(b, '"');
        return;
    case LUME_SLOT_FLOAT: {
        double d = 0;
        memcpy(&d, &s.num, sizeof d);
        char tmp[32];
        snprintf(tmp, sizeof tmp, "%g", d);
        jb_puts(b, tmp);
        return;
    }
    case LUME_SLOT_BOOL:
        jb_puts(b, s.num ? "true" : "false");
        return;
    default: {
        char tmp[32];
        snprintf(tmp, sizeof tmp, "%lld", (long long)s.num);
        jb_puts(b, tmp);
        return;
    }
    }
}

/* Entry point for str() on containers: `obj` is the LumeMap or LumeList
 * pointer the emitted IR passes as i8*. Returns a malloc'd JSON string
 * (never NULL; a null pointer serializes as "null"). Caller frees. */
char *lume_rt_to_json_obj(const void *obj)
{
    JsonBuf b = { 0, 0, 0 };
    LumeSlot s;
    memset(&s, 0, sizeof s);
    s.tag = LUME_SLOT_OBJ;
    s.num = (int64_t)(intptr_t)obj;
    slot_to_json(&b, s);
    jb_putc(&b, '\0');
    return b.p;
}

/* Entry point for stringify() on a string: the interpreter's json_append_value
 * quotes it (stringify("x") is "\"x\""), so the native flavour must too.
 * Same escape set as jb_escape, wrapped in double quotes. Caller frees. */
char *lume_rt_quote_str(const char *s)
{
    JsonBuf b = { 0, 0, 0 };
    jb_putc(&b, '"');
    if (s) jb_escape(&b, s);
    jb_putc(&b, '"');
    jb_putc(&b, '\0');
    return b.p;
}

/* Element access for the three statically known element types — the call
 * site picks the flavour, and a string slot read through the int helper
 * reads 0 rather than a dangling pointer. */
int64_t lume_list_at_i(const LumeList *l, int64_t i)
{
    if (!l || i < 0 || i >= l->len) return 0;
    return l->items[i].tag == LUME_SLOT_STR ? 0 : l->items[i].num;
}

double lume_list_at_f(const LumeList *l, int64_t i)
{
    double d = 0;
    if (!l || i < 0 || i >= l->len) return d;
    if (l->items[i].tag == LUME_SLOT_STR) return d;
    /* lume_range pushes a whole value as an INT slot even in a float-arg
     * range (the interpreter's rule), so the float reader widens it instead
     * of reinterpreting the integer as a bit pattern. */
    if (l->items[i].tag == LUME_SLOT_INT) return (double)l->items[i].num;
    memcpy(&d, &l->items[i].num, sizeof d);
    return d;
}

const char *lume_list_at_s(const LumeList *l, int64_t i)
{
    if (!l || i < 0 || i >= l->len) return "";
    return l->items[i].tag == LUME_SLOT_STR ? l->items[i].str : "";
}

/* Read a nested container back out of a list -- the counterpart of
 * lume_map_get_obj, and the reason `for (let row in [[1],[2]])` has a way to
 * see the inner lists. Null for an out-of-range index or a scalar element. */
void *lume_list_at_obj(const LumeList *l, int64_t i)
{
    if (!l || i < 0 || i >= l->len || l->items[i].tag != LUME_SLOT_OBJ) return NULL;
    return (void *)(intptr_t)l->items[i].num;
}

/* Read back a boxed LumeSlot for ANY element kind (null/int/float/str/bool/
 * obj), used by `for (x in xs)` when xs decayed to list<any> (e.g. [null, 2,
 * null]). Contrast with lume_list_at_obj, which only returns non-NULL for
 * LUME_SLOT_OBJ — an any-typed iteration must see every element, so it cannot
 * use that accessor. Returns NULL for an out-of-range index. The returned
 * pointer is into the list's own items array and stays valid while the list
 * lives (the whole iteration). */
void *lume_list_at_slot(const LumeList *l, int64_t i)
{
    if (!l || i < 0 || i >= l->len) return NULL;
    return (void *)&l->items[i];
}

/* Convert one list element to the text sqlite wants (native sql builtins
 * in bridge_native.c): strings pass through; int/float render like the
 * interpreter's str(); bool renders 1/0; null (and containers) become
 * NULL — the "bind SQL NULL" sentinel, exactly like the interpreter's
 * sql_arg_bind. One static buffer is enough: the caller binds each
 * parameter before the next call. */
const char *lume_list_param_cstr(const LumeList *l, int64_t i)
{
    if (!l || i < 0 || i >= l->len) return NULL;
    const LumeSlot *s = &l->items[i];
    switch (s->tag) {
    case LUME_SLOT_STR:
        return s->str ? s->str : "";
    case LUME_SLOT_INT: {
        static char b[32];
        snprintf(b, sizeof b, "%lld", (long long)s->num);
        return b;
    }
    case LUME_SLOT_FLOAT: {
        static char b[48];
        double d;
        memcpy(&d, &s->num, sizeof d);
        snprintf(b, sizeof b, "%g", d);
        return b;
    }
    case LUME_SLOT_BOOL:
        return s->num ? "1" : "0";
    default:
        return NULL;                    /* null / container */
    }
}

/* Print a single boxed value the way the interpreter would — used by
 * print(x) when x is an `any`-typed value (a for-in loop variable, a
 * get()/index read off a json() tree or a str_match row). NULL prints the
 * bare word "null" (matching lume_print_null and the interpreter).
 * Reuses slot_emit(), which renders one LumeSlot by its tag (scalars,
 * escaped strings, and nested containers alike), so native and
 * interpreter agree byte-for-byte.
 *
 * A top-level *string* slot is the one place slot_emit's quoting is
 * wrong for print(): the interpreter's print() of a string value writes
 * the bare string, and only a string *inside* a container keeps its
 * quotes (that is what slot_to_json / container_body implement). Going
 * through slot_emit here printed `"12"` for `print(get(m, "text"))`
 * where the interpreter printed `12` — the same rule str() already
 * applies through lume_slot_str_scalar. */
int64_t lume_print_slot(const LumeSlot *s)
{
    if (!s) return emit("null\n");
    if (s->tag == LUME_SLOT_STR)
        return emit(s->str ? s->str : "") + emit("\n");
    int n = slot_emit(*s);
    return n + emit("\n");
}

int64_t lume_list_print(const LumeList *l)
{
    /* A null list value (a null element read back, or `let l: list = null`)
     * prints the bare word the interpreter prints for null -- not "[]", which
     * is what a real, allocated empty list prints. */
    if (!l) return emit("null\n");
    /* An opaque i8* that is really a string (e.g. the result of a map read)
     * reaches here with a bogus kind; dereferencing its slots would crash.
     * The interpreter tags values, the native path does not, so it can only
     * tell a container from a string by this field. Anything that is not a
     * list is not printable this way (SPEC 6.2). */
    if (l->kind != LUME_CTR_LIST) { fputs("(opaque value)\n", stdout); return 0; }
    return emit("[") + container_body(l) + emit("]\n");
}


/* ============ 8. Map runtime: grow / find ============ */
/* ---------------------------------------------------------------- maps --- */

static void map_grow(LumeMap *m)
{
    int64_t cap = m->cap ? m->cap * 2 : 8;
    char **ks = realloc(m->keys, (size_t)cap * sizeof *ks);
    if (!ks) { fputs("lume(native): out of memory\n", stderr); exit(70); }
    memset(ks + (size_t)m->cap, 0, (size_t)(cap - m->cap) * sizeof *ks);
    LumeSlot *vs = realloc(m->vals, (size_t)cap * sizeof *vs);
    if (!vs) { fputs("lume(native): out of memory\n", stderr); exit(70); }
    memset(vs + (size_t)m->cap, 0, (size_t)(cap - m->cap) * sizeof *vs);
    m->keys = ks;
    m->vals = vs;
    m->cap  = cap;
}

static int64_t map_find(const LumeMap *m, const char *k)
{
    if (!m || !k) return -1;
    for (int64_t i = 0; i < m->len; i++)
        if (m->keys[i] && strcmp(m->keys[i], k) == 0) return i;
    return -1;
}

LumeMap *lume_map_new(void)
{
    LumeMap *m = rt_alloc(sizeof(LumeMap));
    m->kind = LUME_CTR_MAP;
    return m;
}

/* `{ m with k: v, ... }` — the native half of the structure update: a fresh
 * map holding the same keys and slots. Slots are shared verbatim, so a nested
 * container stays aliased between the original and the update, exactly like
 * the interpreter's shallow copy (value.c) and Lean's functional update. The
 * caller then overwrites the updated keys with the usual lume_map_put_*. */
LumeMap *lume_map_clone(const LumeMap *src)
{
    if (!src) return lume_map_new();
    LumeMap *m = rt_alloc(sizeof(LumeMap));
    m->kind = LUME_CTR_MAP;
    m->len = m->cap = src->len;
    if (m->cap) {
        m->keys = malloc((size_t)m->cap * sizeof *m->keys);
        m->vals = malloc((size_t)m->cap * sizeof *m->vals);
        for (int64_t i = 0; i < src->len; i++) {
            m->keys[i] = dup_str(src->keys[i]);
            m->vals[i] = src->vals[i];
        }
    }
    return m;
}

/* ---------- strict accessors for the index syntax (SPEC 6.2) ----------
 *
 * `l[0]` / `m["k"]` are strict: an out-of-range index or a missing key is a
 * runtime error, where the existing lume_list_at_* / lume_map_get_* helpers
 * answer 0 / a default. Those stay as they are because `el()` and `get()` are
 * specified in terms of them and quietly tightening them would change every
 * existing caller. These are for the syntax instead.
 *
 * A negative index counts from the end, so l[-1] is the last element --
 * resolved here once, for both native backends, rather than in each of them.
 *
 * The numeric flavours report failure out of band, via lume_index_failed(),
 * because a stored 0 is a legal value and cannot be told from a failed read by
 * the return alone. The string flavours take an `ok` out-param instead, since a
 * string has no sentinel of its own. */
static int g_index_failed = 0;
/* Distinguishes *why* an opaque (`i8*`) index read failed, so the message can
 * name the real cause instead of a misleading one. The `m["k"]` syntax lowers
 * every map read to lume_index_ptr (the i8* accessor), which only carries
 * string and container values -- a scalar (int / float / bool) value cannot
 * travel through it. Such a read is *not* "no such key": the key is present,
 * the value is just a scalar the pointer accessor cannot return. The language
 * documents binding `m["k"]` to a typed variable or using get(m, k) for that,
 * so the failure reason steers the user there rather than at a missing key.
 *   0 = key absent / index out of range (the generic `what` message applies)
 *   1 = the value is a scalar the pointer accessor cannot return */
static int g_index_fail_kind = 0;

/* try(fn) support (SPEC 6.3). A compiled program normally has no error channel
 * back to a caller -- a failed index read prints and exits, exactly like every
 * other fatal runtime condition. Inside try() the runtime records the first
 * recoverable error in a slot instead, and the IR reads it back after the call
 * to build the { ok, err } map the interpreter produces. Outside try() the
 * behaviour is unchanged (lume_error_set still prints and exits). */
static char g_native_err[512];
static int  g_in_try = 0;

void lume_error_begin(void) { g_in_try = 1; g_native_err[0] = '\0'; }
const char *lume_error_end(void) { g_in_try = 0; return g_native_err[0] ? g_native_err : NULL; }
/* ============ 9. Error handling & list sort ============ */
void lume_error_set(const char *msg)
{
    if (g_in_try) {
        if (!msg) { g_native_err[0] = '\0'; return; }
        size_t n = strlen(msg);
        if (n > sizeof g_native_err - 1) n = sizeof g_native_err - 1;
        memcpy(g_native_err, msg, n);
        g_native_err[n] = '\0';
    } else {
        fprintf(stderr, "lume(native): %s\n", msg ? msg : "runtime error");
        exit(1);
    }
}

/* sort(l) — in-place, returns l (SPEC collection tools). The interpreter's
 * native_sort (builtins.c) requires a homogeneous list — all int (exact i64
 * compare), all float (double), or all string (strcmp byte order) — and
 * rejects bools, containers and mixes; empty and single-element lists are
 * already sorted and skip the check. The native backends' slots carry their
 * tag, so this helper applies the same rule by scanning the slots and uses
 * the same comparators, with the same two error wordings. */
static int cmp_sort_slot_i(const void *a, const void *b)
{
    const LumeSlot *sa = (const LumeSlot *)a, *sb = (const LumeSlot *)b;
    return (sa->num > sb->num) - (sa->num < sb->num);
}
static int cmp_sort_slot_f(const void *a, const void *b)
{
    const LumeSlot *sa = (const LumeSlot *)a, *sb = (const LumeSlot *)b;
    double da, db;
    memcpy(&da, &sa->num, sizeof da);
    memcpy(&db, &sb->num, sizeof db);
    return (da > db) - (da < db);
}
static int cmp_sort_slot_s(const void *a, const void *b)
{
    const LumeSlot *sa = (const LumeSlot *)a, *sb = (const LumeSlot *)b;
    return strcmp(sa->str ? sa->str : "", sb->str ? sb->str : "");
}
void lume_list_sort(LumeList *l)
{
    if (!l || l->len <= 1) return;   /* empty / single: already sorted */
    int kind = -1, bad = 0;
    for (int64_t i = 0; i < l->len; i++) {
        int k;
        switch (l->items[i].tag) {
        case LUME_SLOT_INT:   k = 0; break;
        case LUME_SLOT_FLOAT: k = 1; break;
        case LUME_SLOT_STR:   k = 2; break;
        default:              k = 3; break;   /* bool / container / null */
        }
        if (k == 3) { bad = 1; break; }       /* not a number or string */
        if (kind == -1) kind = k;
        else if (kind != k) { bad = 2; break; }  /* mixed number kinds */
    }
    if (bad == 1)
        lume_error_set("sort() needs a list of numbers or strings");
    else if (bad == 2)
        lume_error_set("sort() needs a homogeneous list "
                       "(all numbers or all strings)");
    if (bad) return;
    if (kind == 0)
        qsort(l->items, (size_t)l->len, sizeof *l->items, cmp_sort_slot_i);
    else if (kind == 1)
        qsort(l->items, (size_t)l->len, sizeof *l->items, cmp_sort_slot_f);
    else
        qsort(l->items, (size_t)l->len, sizeof *l->items, cmp_sort_slot_s);
}

int lume_index_failed(void) { return g_index_failed; }

/* Report a failed index read. Inside try() this records the message and
 * returns -- the IR that called it falls through to the value the strict
 * accessor already returned (0 / NULL) and the try wrapper builds { ok: null,
 * err: msg }. Outside try() it prints and exits, which is what every other
 * fatal runtime condition in the native path does. The interpreter reports
 * the same "index read failed" text (interp.c) so try() captures an identical
 * err string on every backend (SPEC 6.2). */
/* ============ 10. Indexing & container type predicates ============ */
void lume_index_error(const char *what)
{
    if (g_in_try) {
        if (g_index_fail_kind == 1)
            lume_error_set("map value at this key is a scalar; "
                           "use get(m, k, d) to read it -- typed binding via "
                           "m[\"k\"] only works for string / container values");
        else
            lume_error_set(what ? what : "index read failed");
        return;
    }
    if (g_index_fail_kind == 1)
        fputs("lume(native): map value at this key is a scalar; "
              "use get(m, k, d) to read it -- typed binding via m[\"k\"] only "
              "works for string / container values\n",
              stderr);
    else
        fprintf(stderr, "lume(native): %s\n", what ? what : "index read failed");
    exit(1);
}

int64_t lume_list_at_strict(const LumeList *l, int64_t i)
{
    g_index_failed = 0;
    if (!l) { g_index_failed = 1; return 0; }
    if (i < 0) i += l->len;
    if (i < 0 || i >= l->len) { g_index_failed = 1; return 0; }
    return l->items[i].tag == LUME_SLOT_STR ? 0 : l->items[i].num;
}

double lume_list_at_strict_f(const LumeList *l, int64_t i)
{
    g_index_failed = 0;
    if (!l) { g_index_failed = 1; return 0; }
    if (i < 0) i += l->len;
    if (i < 0 || i >= l->len) { g_index_failed = 1; return 0; }
    double d = 0;
    if (l->items[i].tag != LUME_SLOT_STR) memcpy(&d, &l->items[i].num, sizeof d);
    return d;
}

/* An element that travels as an i8* -- a string or another container -- cannot
 * be told apart by the IR type, so the accessor dispatches on the slot tag at
 * runtime and returns the pointer either way. A string slot yields its char*;
 * an object slot yields the container; any other slot is a type mismatch and
 * fails. That is what lets `m["k"]` work without the emitter knowing what the
 * map holds, which it cannot know. */
void *lume_list_at_strict_ptr(const LumeList *l, int64_t i)
{
    g_index_failed = 0;
    if (!l) { g_index_failed = 1; return NULL; }
    if (i < 0) i += l->len;
    if (i < 0 || i >= l->len) { g_index_failed = 1; return NULL; }
    LumeSlot sl = l->items[i];
    if (sl.tag == LUME_SLOT_STR) return (void *)(intptr_t)sl.str;
    if (sl.tag == LUME_SLOT_OBJ) return (void *)(intptr_t)sl.num;
    g_index_failed = 1;
    return NULL;
}

/* A string element has no sentinel, so `ok` reports whether one was there. */
const char *lume_list_at_strict_str(const LumeList *l, int64_t i, int *ok)
{
    *ok = 0;
    if (!l) return NULL;
    if (i < 0) i += l->len;
    if (i < 0 || i >= l->len) return NULL;
    if (l->items[i].tag != LUME_SLOT_STR) return NULL;
    *ok = 1;
    return l->items[i].str;
}

int64_t lume_map_at_strict_i(const LumeMap *m, const char *k)
{
    g_index_failed = 0;
    int64_t i = map_find(m, k);
    if (i < 0 || m->vals[i].tag == LUME_SLOT_STR) { g_index_failed = 1; return 0; }
    return m->vals[i].num;
}

double lume_map_at_strict_f(const LumeMap *m, const char *k)
{
    g_index_failed = 0;
    int64_t i = map_find(m, k);
    if (i < 0 || m->vals[i].tag == LUME_SLOT_STR) { g_index_failed = 1; return 0; }
    double d = 0;
    memcpy(&d, &m->vals[i].num, sizeof d);
    return d;
}

/* Same tag dispatch as lume_list_at_strict_ptr(): a key whose value is a
 * string and a key whose value is a container both come back as the i8* the IR
 * already has, and the caller cannot (and need not) tell them apart. */
void *lume_map_at_strict_ptr(const LumeMap *m, const char *k)
{
    g_index_failed = 0;
    g_index_fail_kind = 0;
    int64_t i = map_find(m, k);
    if (i < 0) { g_index_failed = 1; return NULL; }
    LumeSlot sv = m->vals[i];
    if (sv.tag == LUME_SLOT_STR) return (void *)(intptr_t)sv.str;
    if (sv.tag == LUME_SLOT_OBJ) return (void *)(intptr_t)sv.num;
    /* A scalar (int / float / bool) value cannot travel through the i8*
     * pointer accessor the syntax always lowers to. The key exists; the
     * value just is not one this accessor can hand back. Flag it so the
     * message points at get() / a typed binding instead of "no such key". */
    g_index_failed = 1;
    g_index_fail_kind = 1;
    return NULL;
}

const char *lume_map_at_strict_str(const LumeMap *m, const char *k, int *ok)
{
    *ok = 0;
    int64_t i = map_find(m, k);
    if (i < 0 || m->vals[i].tag != LUME_SLOT_STR) return NULL;
    *ok = 1;
    return m->vals[i].str;
}

/* ---------- unified index entry (SPEC 6.2) ----------
 *
 * Both emitters lower `m["k"]` and `l[0]` through these, for one reason: the
 * emitter often cannot know which of the two it is looking at. `m["p"][1]`
 * reads a container out of a map and what comes back is an opaque i8* -- the
 * same pointer a string is -- so there is nothing in the IR to dispatch on.
 *
 * The container knows, though: `kind` sits at the same offset in LumeList and
 * LumeMap, so reading one field off the pointer answers it. That branch lives
 * here, once, rather than being duplicated across two emitters and guessed at
 * each one.
 *
 * Each sets g_index_failed when the read did not happen; the caller checks the
 * flag and calls lume_index_error(). A negative list index counts from the end.
 */

/* The boxed shape of null: an OBJ slot with no payload. Every "absent"
 * answer in the slot readers hands one back, so print() renders the bare
 * word "null" the way the interpreter's null does — a NULL pointer would
 * print the same word but could not be told from a failed read by a
 * caller that wants to keep going (the emitters' strictness check reads
 * g_index_failed, not the pointer). */
static LumeSlot *null_slot_box(void)
{
    LumeSlot *box = rt_alloc(sizeof(LumeSlot));
    memset(box, 0, sizeof *box);
    box->tag = LUME_SLOT_OBJ;
    return box;
}

int lume_is_map(void *c)
{
    return c && ((const LumeList *)c)->kind == LUME_CTR_MAP;
}

int lume_is_list(void *c)
{
    return c && ((const LumeList *)c)->kind == LUME_CTR_LIST;
}

/* The key travels as its own argument in the shape its container needs: an i64
 * for a list index (so `l[0]` emits `i64 0`, not `i8* 0` -- an integer constant
 * spelled as a pointer is rejected by clang), and a char* for a map key. Both are
 * always passed; the unused one is ignored, which is cheaper than two entry
 * points per shape. */
int64_t lume_index_int(void *c, int64_t idx, const char *key)
{
    g_index_failed = 0;
    if (!c) { g_index_failed = 1; return 0; }
    if (((const LumeList *)c)->kind == LUME_CTR_LIST)
        return lume_list_at_strict((const LumeList *)c, idx);
    return lume_map_at_strict_i((const LumeMap *)c, key);
}

double lume_index_float(void *c, int64_t idx, const char *key)
{
    g_index_failed = 0;
    if (!c) { g_index_failed = 1; return 0; }
    if (((const LumeList *)c)->kind == LUME_CTR_LIST)
        return lume_list_at_strict_f((const LumeList *)c, idx);
    return lume_map_at_strict_f((const LumeMap *)c, key);
}

/* The i8* result case: a string element and a nested container are the same
 * pointer in IR, so this dispatches on the slot tag and hands back whichever it
 * is. */
void *lume_index_ptr(void *c, int64_t idx, const char *key)
{
    g_index_failed = 0;
    if (!c) { g_index_failed = 1; return NULL; }
    if (((const LumeList *)c)->kind == LUME_CTR_LIST)
        return lume_list_at_strict_ptr((const LumeList *)c, idx);
    return lume_map_at_strict_ptr((const LumeMap *)c, key);
}

/* The slot-flavoured sibling: `l[0]` / `m["k"]` whose result the emitter
 * types as `any` — a list literal whose elements share no static shape
 * (`[{"a":1},{"a":2}]`), so list_at_fn has no accessor for them and the
 * int/pointer flavours would read the element as one scalar kind: an int
 * read answers 0 for a string field and the raw pointer for a container
 * one, neither of which is the value. This hands back a boxed copy of the
 * slot itself, whatever it holds — exactly what a for-in over the same
 * list gives its loop variable (lume_list_at_slot), and what every
 * downstream reader of an `any` (print, len, get, ==, str) expects.
 *
 * The text emitter used to route an any element through lume_index_int
 * here and then pass the i64 result where an i8* was declared, which
 * assembled into reading the element's integer payload as a pointer: the
 * libLLVM emitter picked lume_index_ptr and got away with the raw
 * container only because the slot readers below tolerate one. An absent
 * element sets the failure flag like its siblings and answers the null
 * slot. */
void *lume_index_slot(void *c, int64_t idx, const char *key)
{
    g_index_failed = 0;
    if (!c) { g_index_failed = 1; return null_slot_box(); }
    if (((const LumeList *)c)->kind == LUME_CTR_LIST) {
        const LumeList *l = (const LumeList *)c;
        if (idx < 0) idx += l->len;
        if (idx < 0 || idx >= l->len) { g_index_failed = 1; return null_slot_box(); }
        LumeSlot *box = rt_alloc(sizeof(LumeSlot));
        *box = l->items[idx];
        return box;
    }
    const LumeMap *m = (const LumeMap *)c;
    int64_t i = map_find(m, key);
    if (i < 0) { g_index_failed = 1; return null_slot_box(); }
    LumeSlot *box = rt_alloc(sizeof(LumeSlot));
    *box = m->vals[i];
    return box;
}


int64_t lume_map_len(const LumeMap *m) { return m ? m->len : 0; }

/* ============ 11. Map put / get / accumulate ============ */
static int64_t map_put(LumeMap *m, const char *k, int64_t num, const char *str, int tag)
{
    if (!m) return 0;
    int64_t i = map_find(m, k);
    if (i < 0) {
        if (m->len >= m->cap) map_grow(m);
        i = m->len++;
        /* Key ownership: the map keeps its own copy, because a key that came
         * from a literal is a global constant but one that came from a
         * `put(m, expr, v)` call may be a temporary the IR drops. */
        m->keys[i] = dup_str(k);
    }
    m->vals[i].num = num;
    m->vals[i].str = str;
    m->vals[i].tag = tag;
    return m->len;
}

int64_t lume_map_put_i(LumeMap *m, const char *k, int64_t v) { return map_put(m, k, v, NULL, LUME_SLOT_INT); }
int64_t lume_map_put_b(LumeMap *m, const char *k, int64_t v) { return map_put(m, k, v ? 1 : 0, NULL, LUME_SLOT_BOOL); }
static double slot_float_of(LumeSlot s); /* forward decl (defined in the json parser below) */

int64_t lume_map_put_f(LumeMap *m, const char *k, double v)
{
    int64_t bits;
    memcpy(&bits, &v, sizeof bits);
    return map_put(m, k, bits, NULL, LUME_SLOT_FLOAT);
}
int64_t lume_map_put_s(LumeMap *m, const char *k, const char *v) { return map_put(m, k, 0, v, LUME_SLOT_STR); }

/* Store a nested container as a value -- the map half of lume_list_push_obj.
 * `map_put` is the shared writer; all it needs is the object tag and the
 * pointer in the num field. */
int64_t lume_map_put_obj(LumeMap *m, const char *k, void *v)
{
    return map_put(m, k, (int64_t)(intptr_t)v, NULL, LUME_SLOT_OBJ);
}

/* Store a tagged-any slot's payload as a map field — the ok half of
 * try(fn) when fn returns any. The slot's own tag picks the writer
 * (int/float/string/bool payloads land as scalars, container payloads
 * as obj pointers), mirroring the json object reader's dispatch below
 * (json_value:1326-1332), so the resulting map prints exactly like the
 * interpreter's { ok: <value> }. A null slot, or an OBJ slot with a
 * null payload, stores obj-null. */
int64_t lume_map_put_slot(LumeMap *m, const char *k, const LumeSlot *s)
{
    if (!s) return lume_map_put_obj(m, k, NULL);
    switch (s->tag) {
    case LUME_SLOT_INT:   return lume_map_put_i(m, k, s->num);
    case LUME_SLOT_FLOAT: return lume_map_put_f(m, k, slot_float_of(*s));
    case LUME_SLOT_STR:   return lume_map_put_s(m, k, s->str ? s->str : "");
    case LUME_SLOT_BOOL:  return lume_map_put_b(m, k, s->num);
    case LUME_SLOT_OBJ:   return lume_map_put_obj(m, k, (void *)(intptr_t)s->num);
    default:              return lume_map_put_obj(m, k, NULL);
    }
}


/* get() with the interpreter's default: an absent key yields `dflt`. */
int64_t lume_map_get_i(const LumeMap *m, const char *k, int64_t dflt)
{
    int64_t i = map_find(m, k);
    if (i < 0) return dflt;
    return m->vals[i].tag == LUME_SLOT_STR ? 0 : m->vals[i].num;
}
/* Read a nested container back out. Returns null for an absent key or one that
 * does not hold a container -- the caller hands the result straight to another
 * container helper or to a printer, both of which take a null pointer as an
 * empty container. This is what makes `get(m, k, { x: 1 })` and a nested read
 * work: the getter has to give back a pointer, not the int/float/string the
 * other three return.
 *
 * The third parameter exists only so the call site can pass a default the way
 * it does for every other flavour (get() picks its getter from the default's
 * type). A container default is never stored -- an absent key reads as null,
 * which the container helpers already treat as empty. */
void *lume_map_get_obj(const LumeMap *m, const char *k, void *dflt)
{
    (void)dflt;
    int64_t i = map_find(m, k);
    if (i < 0 || m->vals[i].tag != LUME_SLOT_OBJ) return NULL;
    return (void *)(intptr_t)m->vals[i].num;
}

/* try()'s err slot: a string when a recoverable error fired, a null obj slot
 * when it did not. Neither slot flavour alone can serve both states, so this
 * reads either: the string itself or the obj payload (NULL for null). Scalars
 * cannot appear in the slot the type checker gives it. */
void *lume_map_get_any(const LumeMap *m, const char *k, void *dflt)
{
    int64_t i = map_find(m, k);
    if (i < 0) return dflt;
    LumeSlot s = m->vals[i];
    if (s.tag == LUME_SLOT_STR) return (void *)s.str;
    if (s.tag == LUME_SLOT_OBJ) return (void *)(intptr_t)s.num;
    return NULL;
}

/* get(m, k) with no default on a map whose static shape declares no
 * common value type — a str_match row, a json-parsed row, a map literal
 * the scan side could not type. This is the interpreter's dynamic read:
 * the value comes back as whatever the cell holds, which for the native
 * side means a boxed copy of the slot, the same box lume_slot_get_any
 * hands back for an any receiver, so every downstream reader (print,
 * len, get, ==, str) treats the two identically. The typed getters above
 * would answer 0 for a string field and the raw pointer for a container
 * one — `get(str_match("[0-9]+", "a12")[0], "text")` read 0 where the
 * interpreter read "12".
 *
 * An absent key reads as the null slot, which is what the interpreter
 * answers for it (the typed getters answer their flavour's zero, the
 * documented phase-1 difference a three-argument default exists to
 * close). The third parameter exists only so the call site can pass a
 * default the way it does for every other flavour; it is ignored here. */
void *lume_map_get_slot(const LumeMap *m, const char *k, void *dflt)
{
    (void)dflt;
    int64_t i = map_find(m, k);
    if (i < 0) return null_slot_box();
    LumeSlot *box = rt_alloc(sizeof(LumeSlot));
    *box = m->vals[i];
    return box;
}

/* ---- cast accessors: int(m,"k"[,d]) / float(m,"k"[,d]) / str(m,"k"[,d]) /
 * bool(m,"k"[,d]) --
 * The interpreter's value_from_map + native_int / native_float /
 * native_str / native_bool (src/builtins.c). The default applies to an
 * ABSENT key and -- unlike the direct casts -- a found string that does
 * not whole-string parse also falls back to it ("12x" -> dflt, "42" ->
 * 42). A found number converts the way the cast converts; a found BOOL
 * falls back to the default for int/float (the interpreter's IS_NUM is
 * int|float only, so bool lands in native_int's final else) and takes
 * its own truthiness for bool(); a found container falls back for
 * int/float and JSON-renders for str (native_str -> str_of_value). The
 * accessor's answer is always the cast's own type no matter what the
 * field holds, which is why these exist next to the typed getters
 * above: no single lume_map_get_* can express it. */
int64_t lume_bi_bool_obj(const void *p); /* defined with the bool builtins below */
int64_t lume_map_acc_i(const LumeMap *m, const char *k, int64_t dflt)
{
    int64_t i = map_find(m, k);
    if (i < 0) return dflt;
    switch (m->vals[i].tag) {
    case LUME_SLOT_INT:   return m->vals[i].num;
    case LUME_SLOT_STR: {
        const char *s = m->vals[i].str;
        char *end = NULL;
        if (s && *s) {
            long long v = strtoll(s, &end, 10);
            if (end && end != s && *end == '\0') return (int64_t)v;
        }
        return dflt;
    }
    case LUME_SLOT_FLOAT: return (int64_t)slot_float_of(m->vals[i]);
    default:              return dflt;   /* BOOL, null and containers: the interpreter's else */
    }
}

double lume_map_acc_f(const LumeMap *m, const char *k, double dflt)
{
    int64_t i = map_find(m, k);
    if (i < 0) return dflt;
    switch (m->vals[i].tag) {
    case LUME_SLOT_INT:   return (double)m->vals[i].num;
    case LUME_SLOT_STR: {
        const char *s = m->vals[i].str;
        char *end = NULL;
        if (s && *s) {
            double v = strtod(s, &end);
            if (end && end != s && *end == '\0') return v;
        }
        return dflt;
    }
    case LUME_SLOT_FLOAT: return slot_float_of(m->vals[i]);
    default:              return dflt;   /* BOOL, null and containers */
    }
}

/* str(m, "k"[, d]): a found scalar serializes exactly as str() of that
 * value would (the interpreter's native_str -> str_of_value); a found
 * container JSON-renders (str_of_value -> json_append_value), which is
 * the one shape the typed getters never served — lume_rt_to_json_obj
 * renders it here with print()'s rules, the same bytes the three
 * backends were swept to agree on. A null is an OBJ slot with no
 * payload and renders the bare word "null".
 *
 * The default arrives pre-serialized: the emitters run the default
 * expression through the same str() conversion the direct call would
 * use, so this always receives text. A NULL default means the
 * two-argument form, whose absent-key answer is the interpreter's
 * str_of_value(null) — the word "null", not empty text. */
char *lume_map_acc_s(const LumeMap *m, const char *k, const char *dflt)
{
    int64_t i = map_find(m, k);
    if (i < 0) return dup_str(dflt ? dflt : "null");
    switch (m->vals[i].tag) {
    case LUME_SLOT_STR:   return dup_str(m->vals[i].str ? m->vals[i].str : "");
    case LUME_SLOT_INT:   return lume_bi_str_i64(m->vals[i].num);
    case LUME_SLOT_FLOAT: return lume_bi_str_double(slot_float_of(m->vals[i]));
    case LUME_SLOT_BOOL:  return lume_bi_str_bool(m->vals[i].num);
    case LUME_SLOT_OBJ:
        return m->vals[i].num
            ? lume_rt_to_json_obj((const void *)(intptr_t)m->vals[i].num)
            : dup_str("null");
    default:              return dup_str(dflt ? dflt : "null");
    }
}

/* bool(m, "k"[, d]): the interpreter's native_bool -> value_truthy
 * (value.c) of the found value, or of the default when the key is
 * absent. Truthiness is defined for every tag — non-empty string,
 * non-zero number, the bool itself, a non-empty container, null false
 * — so unlike the numeric accessors there is no conversion and no
 * fallback: only the found/absent split. */
int64_t lume_map_acc_b(const LumeMap *m, const char *k, int64_t dflt)
{
    int64_t i = map_find(m, k);
    if (i < 0) return dflt;
    switch (m->vals[i].tag) {
    case LUME_SLOT_STR:   return m->vals[i].str && *m->vals[i].str;
    case LUME_SLOT_BOOL:  return m->vals[i].num != 0;
    case LUME_SLOT_FLOAT: return slot_float_of(m->vals[i]) != 0.0;
    case LUME_SLOT_OBJ:   return lume_bi_bool_obj((const void *)(intptr_t)m->vals[i].num);
    default:              return m->vals[i].num != 0;   /* INT */
    }
}

/* Does this Result hold an error? `?` branches on it right after the call and
 * before the payload is read, which is the order the interpreter uses
 * (interp.c's propagate branch looks for "err" first and only then reads "ok").
 * A Result with neither key -- a callee typed any -- counts as no error, so a
 * loose call keeps working rather than propagating something that is not there. */
int64_t lume_map_has(const LumeMap *m, const char *k)
{
    return map_find(m, k) >= 0;
}

/* Content string equality for the emitters. The interpreter's `==` walks
 * values_equal (strcmp on the bytes), but the emitters spell `==` as an
 * icmp on the two i8* pointers, which only ever agrees by pointer-luck.
 * match's tag dispatch needs the real thing, so it calls this. */
/* ============ 12. Value equality: slot / value / any ============ */
int64_t lume_str_eq(const char *a, const char *b)
{
    if (a == b) return 1;
    if (!a || !b) return 0;
    int64_t na = lume_str_len(a), nb = lume_str_len(b);
    if (na != nb) return 0;
    return na == 0 || memcmp(a, b, (size_t)na) == 0;
}

/* ---- structural equality (SPEC 1.8) ------------------------------------
 * The emitters spell container `==` as a call to lume_value_eq. Before this
 * it was an icmp on the two i8* pointers, which answers false for two maps
 * that hold the same keys — `[1,2] == [1,2]` was false on every backend.
 * LumeList and LumeMap both start with `int64_t len, cap;` and keep their kind
 * tag at the same offset, so one probe tells them apart. */

/* The `kind` field sits after two longs in both container headers. Reading
 * it is only sound for a real container or a dup_str'd string (which is
 * zero-padded to at least 32 bytes, see dup_str) — the emitters only route
 * values here whose static type is a container, or an any that came out of
 * the runtime's own heap. */
static int ctr_kind(const void *p)
{
    if (!p) return -1;
    return *(const int *)((const char *)p + 2 * sizeof(int64_t));
}

/* Is this pointer a boxed LumeSlot* rather than a raw container or a
 * string? A slot's `tag` and a container's `kind` sit at the same offset
 * — both follow two int64 fields — and the two value sets are disjoint
 * (slot tags are 0..4, container kinds 'LI'/'MA'), so one read tells them
 * apart. An `any` value travels either way: json(), for-in and get-on-any
 * hand back a box, an index read hands back the raw container, and
 * lume_any_eq has to compare across both. */
static int ptr_is_slot(const void *p)
{
    if (!p) return 0;
    int t = *(const int *)((const char *)p + 2 * sizeof(int64_t));
    return t == LUME_SLOT_INT || t == LUME_SLOT_FLOAT || t == LUME_SLOT_STR ||
           t == LUME_SLOT_BOOL || t == LUME_SLOT_OBJ;
}

static int is_ctr_kind(int k)
{
    return k == LUME_CTR_LIST || k == LUME_CTR_MAP;
}

int64_t lume_value_eq(void *a, void *b);   /* defined below; slot_eq recurses */

static int64_t slot_eq(const LumeSlot *x, const LumeSlot *y)
{
    if (x->tag != y->tag) return 0;
    switch (x->tag) {
    case LUME_SLOT_INT:
        return x->num == y->num;
    case LUME_SLOT_BOOL:
        /* both sides normalized to 0/1 by the push/put helpers */
        return x->num == y->num;
    case LUME_SLOT_FLOAT: {
        double a, b;
        memcpy(&a, &x->num, sizeof a);
        memcpy(&b, &y->num, sizeof b);
        return a == b;
    }
    case LUME_SLOT_STR:
        return lume_str_eq(x->str, y->str);
    case LUME_SLOT_OBJ:
        return lume_value_eq((void *)(intptr_t)x->num,
                             (void *)(intptr_t)y->num);
    }
    return 0;
}

int64_t lume_value_eq(void *a, void *b)
{
    if (a == b) return 1;            /* same object (also covers null == null) */
    if (!a || !b) return 0;          /* one side null: not equal */
    int ka = ctr_kind(a), kb = ctr_kind(b);
    if (ka != kb || !is_ctr_kind(ka)) return 0;   /* different kinds / opaque */
    if (ka == LUME_CTR_LIST) {
        const LumeList *x = (const LumeList *)a, *y = (const LumeList *)b;
        if (x->len != y->len) return 0;
        for (int64_t i = 0; i < x->len; i++)
            if (!slot_eq(&x->items[i], &y->items[i])) return 0;
        return 1;
    }
    const LumeMap *x = (const LumeMap *)a, *y = (const LumeMap *)b;
    if (x->len != y->len) return 0;
    /* Order-independent, the way map membership works: equal lengths plus
     * every key of one side present in the other pins both key sets. An
     * enum's "$" tag is just another key, so tag and payload both count. */
    for (int64_t i = 0; i < x->len; i++) {
        int64_t j = map_find(y, x->keys[i]);
        if (j < 0) return 0;
        if (!slot_eq(&x->vals[i], &y->vals[j])) return 0;
    }
    return 1;
}

/* `==` where one side is statically `any`. An any is an opaque i8* with
 * no tag of its own, and it may travel as a boxed LumeSlot* (json(),
 * for-in, get-on-any) or as the raw container/string pointer an index
 * read hands back, so each side is first resolved to the value it
 * carries. Two containers then compare structurally (lume_value_eq), two
 * strings by bytes (lume_str_eq — which is what an any holding a string
 * needs, and what the interpreter's values_equal does for the same
 * pair), two scalars by tag and payload, a null payload by null, and
 * anything across those kinds is never equal. */
int64_t lume_any_eq(void *a, void *b)
{
    if (a == b) return 1;
    const LumeSlot *sa = ptr_is_slot(a) ? (const LumeSlot *)a : NULL;
    const LumeSlot *sb = ptr_is_slot(b) ? (const LumeSlot *)b : NULL;
    /* Resolve each side to (tag, payload). A boxed slot carries its own
     * tag; a raw pointer is a container when it says so at the kind
     * offset and a string otherwise (the emitters only ever hand a raw
     * any out as one of those two). */
    int ta, tb;
    void *pa, *pb;
    if (sa) {
        ta = sa->tag;
        pa = (void *)(intptr_t)sa->num;
    } else if (a && is_ctr_kind(ctr_kind(a))) {
        ta = LUME_SLOT_OBJ;
        pa = a;
    } else {
        ta = LUME_SLOT_STR;
        pa = a;                       /* the string itself */
    }
    if (sb) {
        tb = sb->tag;
        pb = (void *)(intptr_t)sb->num;
    } else if (b && is_ctr_kind(ctr_kind(b))) {
        tb = LUME_SLOT_OBJ;
        pb = b;
    } else {
        tb = LUME_SLOT_STR;
        pb = b;
    }
    if (ta != tb) return 0;
    switch (ta) {
    case LUME_SLOT_OBJ:
        /* A null payload on either side is the value null: two nulls are
         * equal, a null never equals a live container. */
        if (!pa || !pb) return pa == pb;
        return lume_value_eq(pa, pb);
    case LUME_SLOT_STR: {
        const char *xa = sa ? (sa->str ? sa->str : "") : (const char *)pa;
        const char *xb = sb ? (sb->str ? sb->str : "") : (const char *)pb;
        return lume_str_eq(xa, xb);
    }
    case LUME_SLOT_INT:
    case LUME_SLOT_BOOL:
        return sa && sb && sa->num == sb->num;
    case LUME_SLOT_FLOAT: {
        if (!sa || !sb) return 0;
        double da, db;
        memcpy(&da, &sa->num, sizeof da);
        memcpy(&db, &sb->num, sizeof db);
        return da == db;
    }
    default:
        return 0;
    }
}

/* any against a scalar literal: box the scalar into a LumeSlot and reuse
 * lume_any_eq's tag-aware comparison. Needed where an untyped value (a
 * json()/sql_query() cell) is compared to a numeric or string literal —
 * the scalar arrives as an IR i64/double/i8* and cannot be handed to
 * lume_any_eq directly, which expects two pointers. */
int64_t lume_any_eq_i64(void *a, int64_t v)
{
    LumeSlot s;
    memset(&s, 0, sizeof s);
    s.tag = LUME_SLOT_INT;
    s.num = v;
    return lume_any_eq(a, &s);
}
int64_t lume_any_eq_f64(void *a, double v)
{
    LumeSlot s;
    memset(&s, 0, sizeof s);
    s.tag = LUME_SLOT_FLOAT;
    memcpy(&s.num, &v, sizeof v);
    return lume_any_eq(a, &s);
}
int64_t lume_any_eq_str(void *a, const char *v)
{
    LumeSlot s;
    memset(&s, 0, sizeof s);
    s.tag = LUME_SLOT_STR;
    s.str = v;
    return lume_any_eq(a, &s);
}

/* ============ 13. Map helpers: len / print ============ */
double lume_map_get_f(const LumeMap *m, const char *k, double dflt)
{
    int64_t i = map_find(m, k);
    double d = dflt;
    if (i >= 0 && m->vals[i].tag != LUME_SLOT_STR) memcpy(&d, &m->vals[i].num, sizeof d);
    return d;
}
const char *lume_map_get_s(const LumeMap *m, const char *k, const char *dflt)
{
    int64_t i = map_find(m, k);
    if (i < 0) return dflt;
    return m->vals[i].tag == LUME_SLOT_STR ? m->vals[i].str : "";
}

const char *lume_map_key_at(const LumeMap *m, int64_t i)
{
    if (!m || i < 0 || i >= m->len) return "";
    return m->keys[i];
}

/* keys() — the interpreter hands back a *list*, so this builds one and the
 * call site treats the result as a list value. */
LumeList *lume_map_keys(const LumeMap *m)
{
    LumeList *l = lume_list_new();
    if (!m) return l;
    for (int64_t i = 0; i < m->len; i++) lume_list_push_s(l, m->keys[i]);
    return l;
}

/* range(stop) / range(start, stop) / range(start, stop, step) — the same
 * double arithmetic the interpreter's native_range() runs, whole values
 * included, so a compiled range prints and iterates exactly like the
 * interpreted one. step == 0 is the interpreter's run-time error. */
LumeList *lume_range(double a, double b, double step)
{
    if (step == 0) {
        fputs("lume: range() step must not be zero\n", stderr);
        exit(1);
    }
    LumeList *l = lume_list_new();
    if (step > 0) {
        for (double v = a; v < b; v += step)
            if (v == (double)(long long)v) lume_list_push_i(l, (long long)v);
            else lume_list_push_f(l, v);
    } else {
        for (double v = a; v > b; v += step)
            if (v == (double)(long long)v) lume_list_push_i(l, (long long)v);
            else lume_list_push_f(l, v);
    }
    return l;
}

int64_t lume_map_print(const LumeMap *m)
{
    /* Same null-value rule as lume_list_print: a null map value prints
     * "null", while a real empty map (a live lume_map_new pointer) still
     * prints "{}" below. */
    if (!m) return emit("null\n");
    /* Same opaque-i8* guard as lume_list_print: a string the emitter could
     * not type (map value types are not tracked) looks like a map here but is
     * not one. Printing it as a map would dereference string bytes as slots. */
    if (m->kind != LUME_CTR_MAP) { fputs("(opaque value)\n", stdout); return 0; }
    return emit("{") + container_body(m) + emit("}\n");
}
/* ============ 14. JSON parser (text -> tagged-any tree) ============ */
/* ------------------------------------------------------------------ *
 * JSON parsing (the reverse of slot_to_json): text -> tagged-any tree.
 *
 * The interpreter's json() decodes into GC Values; the native backends
 * have no GC, so this builds the same shape out of rt objects — a
 * LumeSlot per value, maps and lists as rt containers, string bytes
 * copied via dup_str. Number rules match the interpreter exactly: a
 * JSON number with no '.', 'e' or 'E' becomes an INT slot, anything
 * else a FLOAT slot. \uXXXX escapes (including surrogate pairs) decode
 * to UTF-8. A parse failure fills errbuf with "json parse error" plus
 * the byte offset, so a later native try() path can surface the same
 * text the interpreter prints.
 * ------------------------------------------------------------------ */

typedef struct { const char *p; char err[128]; } JsonSt;

static void js_ws(JsonSt *st)
{
    while (*st->p == ' ' || *st->p == '\t' || *st->p == '\n' || *st->p == '\r')
        st->p++;
}

/* Decode one JSON string starting at the opening quote into b. Returns
 * a pointer just past the closing quote, or NULL on malformed input.
 * Caller NUL-terminates via b.p[b.len] (jb_putc keeps cap > len). */
static const char *json_read_string(const char *p, JsonBuf *b)
{
    if (*p != '"') return NULL;
    p++;
    while (*p != '"') {
        if (!*p) return NULL;
        if (*p == '\\') {
            p++;
            switch (*p) {
                case 'n': jb_putc(b, '\n'); p++; break;
                case 't': jb_putc(b, '\t'); p++; break;
                case 'r': jb_putc(b, '\r'); p++; break;
                case 'b': jb_putc(b, '\b'); p++; break;
                case 'f': jb_putc(b, '\f'); p++; break;
                case '/': jb_putc(b, '/');  p++; break;
                case '\\': jb_putc(b, '\\'); p++; break;
                case '"': jb_putc(b, '"');  p++; break;
                case 'u': {
                    unsigned long cp = 0;
                    if (p[1] == 0 || p[2] == 0 || p[3] == 0 || p[4] == 0) return NULL;
                    for (int i = 1; i <= 4; i++) {
                        char c = p[i];
                        cp <<= 4;
                        if (c >= '0' && c <= '9') cp |= (unsigned)(c - '0');
                        else if (c >= 'a' && c <= 'f') cp |= (unsigned)(c - 'a' + 10);
                        else if (c >= 'A' && c <= 'F') cp |= (unsigned)(c - 'A' + 10);
                        else return NULL;
                    }
                    p += 5;
                    if (cp >= 0xD800 && cp <= 0xDBFF && p[0] == '\\' && p[1] == 'u') {
                        unsigned long lo = 0;
                        for (int i = 2; i <= 5; i++) {
                            char c = p[i];
                            lo <<= 4;
                            if (c >= '0' && c <= '9') lo |= (unsigned)(c - '0');
                            else if (c >= 'a' && c <= 'f') lo |= (unsigned)(c - 'a' + 10);
                            else if (c >= 'A' && c <= 'F') lo |= (unsigned)(c - 'A' + 10);
                            else return NULL;
                        }
                        if (lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            p += 6;
                        }
                    }
                    if (cp < 0x80) jb_putc(b, (char)cp);
                    else if (cp < 0x800) {
                        jb_putc(b, (char)(0xC0 | (cp >> 6)));
                        jb_putc(b, (char)(0x80 | (cp & 0x3F)));
                    } else if (cp < 0x10000) {
                        jb_putc(b, (char)(0xE0 | (cp >> 12)));
                        jb_putc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
                        jb_putc(b, (char)(0x80 | (cp & 0x3F)));
                    } else {
                        jb_putc(b, (char)(0xF0 | (cp >> 18)));
                        jb_putc(b, (char)(0x80 | ((cp >> 12) & 0x3F)));
                        jb_putc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
                        jb_putc(b, (char)(0x80 | (cp & 0x3F)));
                    }
                    break;
                }
                default:
                    return NULL;
            }
        } else {
            jb_putc(b, *p);
            p++;
        }
    }
    return p + 1;
}

/* The num field of a FLOAT slot holds the double's bits (map_put_f and
 * slot_emit both rely on this), so reading one back is a memcpy. */
static double slot_float_of(LumeSlot s)
{
    double d = 0;
    memcpy(&d, &s.num, sizeof d);
    return d;
}

/* Parse one JSON value into a slot. On failure st->err is set and the
 * slot is a zeroed INT — callers must check st->err before using it.
 * Containers built on the way to a failure are intentionally not freed:
 * the error paths are rare, and the interpreter's vm_pop only drops the
 * stack reference, not the tree. A future lume_slot_free will own them. */
static LumeSlot json_value(JsonSt *st)
{
    LumeSlot s;
    memset(&s, 0, sizeof s);
    js_ws(st);
    char c = *st->p;

    if (c == '{') {
        st->p++;
        LumeMap *m = lume_map_new();
        js_ws(st);
        if (*st->p == '}') { st->p++; s.tag = LUME_SLOT_OBJ; s.num = (int64_t)(intptr_t)m; return s; }
        while (true) {
            js_ws(st);
            if (*st->p != '"') { snprintf(st->err, sizeof st->err, "expected object key"); break; }
            JsonBuf k = { 0, 0, 0 };
            const char *after = json_read_string(st->p, &k);
            if (k.p) k.p[k.len] = '\0';
            if (!after) { snprintf(st->err, sizeof st->err, "bad object key"); free(k.p); break; }
            st->p = after;
            js_ws(st);
            if (*st->p != ':') { snprintf(st->err, sizeof st->err, "expected ':'"); free(k.p); break; }
            st->p++;
            LumeSlot v = json_value(st);
            if (st->err[0]) { free(k.p); break; }
            const char *key = k.p ? k.p : "";
            switch (v.tag) {
            case LUME_SLOT_INT:   lume_map_put_i(m, key, v.num); break;
            case LUME_SLOT_FLOAT: lume_map_put_f(m, key, slot_float_of(v)); break;
            case LUME_SLOT_STR:   lume_map_put_s(m, key, v.str ? v.str : ""); break;
            case LUME_SLOT_BOOL:  lume_map_put_b(m, key, v.num); break;
            case LUME_SLOT_OBJ:   lume_map_put_obj(m, key, (void *)(intptr_t)v.num); break;
            }
            free(k.p);
            js_ws(st);
            if (*st->p == ',') { st->p++; continue; }
            if (*st->p == '}') { st->p++; break; }
            snprintf(st->err, sizeof st->err, "expected ',' or '}' in object");
            break;
        }
        if (st->err[0]) { s.tag = LUME_SLOT_INT; return s; }
        s.tag = LUME_SLOT_OBJ; s.num = (int64_t)(intptr_t)m;
        return s;
    }

    if (c == '[') {
        st->p++;
        LumeList *l = lume_list_new();
        js_ws(st);
        if (*st->p == ']') { st->p++; s.tag = LUME_SLOT_OBJ; s.num = (int64_t)(intptr_t)l; return s; }
        while (true) {
            LumeSlot v = json_value(st);
            if (st->err[0]) break;
            switch (v.tag) {
            case LUME_SLOT_INT:   lume_list_push_i(l, v.num); break;
            case LUME_SLOT_FLOAT: lume_list_push_f(l, slot_float_of(v)); break;
            case LUME_SLOT_STR:   lume_list_push_s(l, v.str ? v.str : ""); break;
            case LUME_SLOT_BOOL:  lume_list_push_b(l, v.num); break;
            case LUME_SLOT_OBJ:   lume_list_push_obj(l, (void *)(intptr_t)v.num); break;
            }
            js_ws(st);
            if (*st->p == ',') { st->p++; continue; }
            if (*st->p == ']') { st->p++; break; }
            snprintf(st->err, sizeof st->err, "expected ',' or ']' in array");
            break;
        }
        if (st->err[0]) { s.tag = LUME_SLOT_INT; return s; }
        s.tag = LUME_SLOT_OBJ; s.num = (int64_t)(intptr_t)l;
        return s;
    }

    if (c == '"') {
        JsonBuf b = { 0, 0, 0 };
        const char *after = json_read_string(st->p, &b);
        if (!after) { snprintf(st->err, sizeof st->err, "bad string"); free(b.p); return s; }
        st->p = after;
        if (b.p) b.p[b.len] = '\0';
        s.tag = LUME_SLOT_STR;
        s.str = dup_str(b.p ? b.p : "");
        free(b.p);
        return s;
    }

    if (c == '-' || (c >= '0' && c <= '9')) {
        const char *q = st->p;
        int is_int = 1;
        if (*q == '-') q++;
        if (*q == '-') is_int = 0;   /* "--" is malformed, not a number */
        while (*q >= '0' && *q <= '9') q++;
        if (*q == '.' || *q == 'e' || *q == 'E') is_int = 0;
        char *end = NULL;
        if (is_int) {
            long long iv = strtoll(st->p, &end, 10);
            if (end == st->p) { snprintf(st->err, sizeof st->err, "bad number"); return s; }
            st->p = end;
            s.tag = LUME_SLOT_INT; s.num = iv;
        } else {
            double d = strtod(st->p, &end);
            if (end == st->p) { snprintf(st->err, sizeof st->err, "bad number"); return s; }
            st->p = end;
            s.tag = LUME_SLOT_FLOAT;
            memcpy(&s.num, &d, sizeof d);
        }
        return s;
    }

    if (strncmp(st->p, "true", 4) == 0)  { st->p += 4; s.tag = LUME_SLOT_BOOL; s.num = 1; return s; }
    if (strncmp(st->p, "false", 5) == 0) { st->p += 5; s.tag = LUME_SLOT_BOOL; s.num = 0; return s; }
    if (strncmp(st->p, "null", 4) == 0)  { st->p += 4; s.tag = LUME_SLOT_OBJ; s.num = 0; return s; }

    snprintf(st->err, sizeof st->err, "unexpected character");
    return s;
}

/* Parse a full JSON document into a tagged-any tree. Returns a malloc'd
 * root slot on success, NULL on failure with "json parse error (at
 * offset N)" in errbuf — the same message shape the interpreter's
 * json() surfaces. The tree is malloc'd throughout and currently lives
 * for the whole process (a future lume_slot_free will own it, see the
 * note at lume_list_new's error path); a long-lived host embedding the
 * runtime should free slot trees once the ownership API lands. */
LumeSlot *lume_json_parse(const char *src, char *errbuf, size_t errbuf_size)
{
    JsonSt st;
    st.p = src ? src : "";
    st.err[0] = '\0';
    LumeSlot root = json_value(&st);
    if (st.err[0]) {
        if (errbuf && errbuf_size)
            snprintf(errbuf, errbuf_size, "json parse error (at offset %td)", st.p - src);
        return NULL;
    }
    LumeSlot *box = rt_alloc(sizeof(LumeSlot));
    *box = root;
    return box;
}

/* str() on a tagged-any value: serialize the slot tree the way the
 * interpreter's str() does. slot_to_json already implements every case
 * — scalars unquoted (INT via %lld, FLOAT via %g, BOOL via
 * true/false), strings kept with their quotes and escapes, containers
 * as JSON, the null obj slot as the bare word null. The interpreter
 * prints root maps and lists as compact JSON, so a boxed root slot
 * serializes identically. Returns malloc'd; caller frees. */
char *lume_slot_str(const LumeSlot *s)
{
    if (!s) return dup_str("null");
    JsonBuf b = { 0, 0, 0 };
    slot_to_json(&b, *s);
    jb_putc(&b, '\0');
    return b.p;
}

/* str() on a boxed slot in a scalar position (str(j["k"])): the
 * interpreter's str() of a string value is the bare string, while a
 * *container* still serializes as compact JSON (strings inside it keep
 * their quotes). slot_to_json is the container path; only a top-level
 * string slot is unquoted here. Caller frees. */
char *lume_slot_str_scalar(const LumeSlot *s)
{
    if (!s) return dup_str("null");
    if (s->tag == LUME_SLOT_STR)
        return dup_str(s->str ? s->str : "");
    JsonBuf b = { 0, 0, 0 };
    slot_to_json(&b, *s);
    jb_putc(&b, '\0');
    return b.p;
}

/* ------------------------------------------------------------------ *
 * String tools and scalar helpers (interpreter parity, 2026-10-21).
 *
 * The interpreter's implementations live in builtins_str.c / builtins.c /
 * builtins_math.c; these are the native-runtime counterparts the two
 * compile backends lower onto. Same contracts, plain scalars only:
 *   - case mapping is ASCII-only, exactly like the interpreter's
 *     native_upper/lower/capitalize (non-ASCII bytes pass through);
 *   - split/substr are byte-based, and substr's negative start counts
 *     from the end;
 *   - replace/join keep the interpreter's 16 MiB result ceiling;
 *   - str_match/regex are POSIX ERE findall over the same 10-slot
 *     regmatch_t window, yielding [{text, index, groups}] maps;
 *   - int("42")/float("1.5") parse a leading number like the
 *     interpreter's atoll/atof on the direct (non-accessor) path — a
 *     non-numeric string reads as 0;
 *   - bool(x) is value_truthy: null -> false, "" -> false, 0 -> false,
 *     an empty list/map -> false, everything else -> true.
 * ------------------------------------------------------------------ */

/* Result ceiling shared with replace()/join() in the interpreter. */
#define LUME_STR_CAP ((size_t)16u << 20)

static char *case_map(const char *s, int dir)
{
    if (!s) return dup_str("");
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (!p) return NULL;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (dir > 0 && c >= 'a' && c <= 'z') c = (char)(c - 32);
        else if (dir < 0 && c >= 'A' && c <= 'Z') c = (char)(c + 32);
        p[i] = c;
    }
    p[n] = '\0';
    return p;
}

char *lume_bi_upper(const char *s) { return case_map(s, 1); }
char *lume_bi_lower(const char *s) { return case_map(s, -1); }

/* capitalize(s): first ASCII char uppercased, the rest untouched (the
 * interpreter does NOT lowercase the tail). */
char *lume_bi_capitalize(const char *s)
{
    if (!s) return dup_str("");
    char *p = case_map(s, 0);
    if (p && p[0] >= 'a' && p[0] <= 'z') p[0] = (char)(p[0] - 32);
    return p;
}

static int rt_is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
           c == '\f' || c == '\v';
}

char *lume_bi_trim(const char *s)
{
    if (!s) return dup_str("");
    size_t n = strlen(s), a = 0;
    while (a < n && rt_is_space(s[a])) a++;
    size_t b = n;
    while (b > a && rt_is_space(s[b - 1])) b--;
    char *p = malloc(b - a + 1);
    if (!p) return NULL;
    memcpy(p, s + a, b - a);
    p[b - a] = '\0';
    return p;
}

/* contains(s, sub): an empty sub is contained in everything, like the
 * interpreter's native_contains. */
/* ============ 15. Builtins: contains / log / parse / bool ============ */
int64_t lume_bi_contains(const char *s, const char *sub)
{
    if (!sub || !*sub) return 1;
    if (!s) return 0;
    return strstr(s, sub) != NULL;
}

/* split(s, sep): byte-based, strstr-driven. An empty sep yields [s]
 * (the interpreter's rule), and a trailing separator leaves a final
 * empty piece ("a," -> ["a", ""]). */
LumeList *lume_bi_split(const char *s, const char *sep)
{
    LumeList *out = lume_list_new();
    if (!out) return NULL;
    if (!s) s = "";
    size_t flen = sep ? strlen(sep) : 0;
    if (flen == 0) {
        lume_list_push_s(out, dup_str(s));
        return out;
    }
    const char *p = s, *end = s + strlen(s);
    for (;;) {
        const char *hit = strstr(p, sep);
        if (!hit) {
            lume_list_push_s(out, dup_str(p));
            return out;
        }
        size_t n = (size_t)(hit - p);
        char *piece = malloc(n + 1);
        if (!piece) return out;
        memcpy(piece, p, n);
        piece[n] = '\0';
        lume_list_push_s(out, piece);
        p = hit + flen;
        if (p > end) p = end;
    }
}

/* join(list, sep): the interpreter's str_of_value per element — strings
 * verbatim, ints %lld, floats %g, bools true/false, containers as the
 * same compact JSON print() renders. Same 16 MiB ceiling. */
char *lume_bi_join(const LumeList *l, const char *sep)
{
    JsonBuf b = { 0, 0, 0 };
    if (!l) return dup_str("");
    size_t flen = sep ? strlen(sep) : 0;
    for (int64_t i = 0; i < l->len; i++) {
        if (i && flen) {
            if (b.len + flen > LUME_STR_CAP) goto too_big;
            jb_puts(&b, sep);
        }
        LumeSlot s = l->items[i];
        switch (s.tag) {
        case LUME_SLOT_STR:
            if (s.str) {
                size_t n = strlen(s.str);
                if (b.len + n > LUME_STR_CAP) goto too_big;
                jb_puts(&b, s.str);
            }
            break;
        case LUME_SLOT_FLOAT:
        case LUME_SLOT_BOOL:
        case LUME_SLOT_OBJ:
        case LUME_SLOT_INT:
        default:
            /* Scalars render exactly like the interpreter's str_of_value
             * (%g for floats, true/false for bools, %lld for ints), and a
             * container as compact JSON. slot_to_json quotes a string, so
             * the STR tag is handled above instead. */
            slot_to_json(&b, s);
            break;
        }
    }
    jb_putc(&b, '\0');
    return b.p ? b.p : dup_str("");
too_big:
    free(b.p);
    lume_error_set("join() result too large");
    return dup_str("");
}

/* replace(s, from, to): literal global replace, byte-exact like the
 * interpreter's native_replace. An empty `from` returns s unchanged. */
char *lume_bi_replace(const char *s, const char *from, const char *to)
{
    if (!s) s = "";
    if (!from || !*from) return dup_str(s);
    if (!to) to = "";
    size_t slen = strlen(s), flen = strlen(from), tlen = strlen(to);
    JsonBuf b = { 0, 0, 0 };
    const char *p = s, *end = s + slen;
    int matched = 0;
    while (p < end) {
        if ((size_t)(end - p) >= flen && memcmp(p, from, flen) == 0) {
            if (b.len + tlen > LUME_STR_CAP) goto too_big;
            jb_puts(&b, to);
            p += flen;
            matched = 1;
        } else {
            if (b.len + 1 > LUME_STR_CAP) goto too_big;
            jb_putc(&b, *p);
            p++;
        }
    }
    if (!matched) { free(b.p); return dup_str(s); }
    jb_putc(&b, '\0');
    return b.p ? b.p : dup_str("");
too_big:
    free(b.p);
    lume_error_set("replace() result too large");
    return dup_str(s);
}

/* substr(s, start, len): byte-based; a negative start counts from the
 * end and both bounds clamp. len < 0 means "to the end of the string"
 * — the spelling the emitters use for the two-argument form, where the
 * interpreter defaults len to n - start. */
char *lume_bi_substr(const char *s, int64_t start, int64_t len, int64_t slen)
{
    if (!s) return dup_str("");
    int64_t n = (int64_t)rt_str_len(s, slen);
    if (start < 0) start = n + start;
    if (start < 0) start = 0;
    if (start > n) start = n;
    if (len < 0 || start + len > n) len = n - start;
    char *p = lume_alloc_str(s + start, (size_t)len);
    if (!p) return NULL;
    lume_rt_str_remember(p, (size_t)len);
    return p;
}

/* ================= multipart(body, content_type) — RFC 7578 =================
 * This parser block is kept byte-for-byte in step across three build sites:
 *   lume-core/src/builtins.c   (interpreter)
 *   lume-core/src/rt.c         (both native emitters)
 *   lume/lang/builtins.c       (host mirror)
 * rt.c is a self-contained TU compiled on its own by backend.c, so a shared
 * header would have to ship with every packed build; duplicating this small
 * parser follows the native_str_match / lume_bi_str_match precedent instead.
 * The multipart legs of tests/native_backends.sh diff all three backends on
 * the same fixture, so a copy that drifts turns make test red.
 *
 * Input is (buf, len), not a C string: the interpreter's strings carry an
 * explicit length (read_file() is NUL-safe), so a part body containing NUL
 * survives. The native runtime passes strlen(body) because its
 * LumeSlot.str is a NUL-terminated C string — compiled programs keep the
 * platform's existing binary-string boundary (documented in TODO.md P13).
 */

#define MP_MAX_PARTS     4096
#define MP_BOUNDARY_MAX  200
#define MP_FIELD_MAX     1024

typedef struct { const char *p; size_t n; } MPSlice;
typedef struct {
    MPSlice name, filename, type, body;
} MPPart;

static int mp_space(int c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int mp_ieq(const char *a, size_t an, const char *b)
{
    size_t i, bn = strlen(b);
    if (an != bn) return 0;
    for (i = 0; i < an; i++) {
        int x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return 1;
}

static MPSlice mp_trim(MPSlice s)
{
    while (s.n && mp_space((unsigned char)s.p[0])) { s.p++; s.n--; }
    while (s.n && mp_space((unsigned char)s.p[s.n - 1])) s.n--;
    return s;
}

/* Copy a header slice into dst, folding the backslash escapes RFC 7578
 * permits inside quoted parameters. Header values are text, so the result
 * is a NUL-terminated C string. */
static size_t mp_copy(MPSlice s, char *dst, size_t cap)
{
    size_t k = 0, w = 0;
    while (k < s.n && w + 1 < cap) {
        if (s.p[k] == '\\' && k + 1 < s.n) k++;
        dst[w++] = s.p[k++];
    }
    dst[w] = '\0';
    return w;
}

/* memmem() is a GNU extension; MinGW/apple libc do not agree on it. */
static const char *mp_memmem(const char *h, size_t n, const char *nd, size_t m)
{
    const char *end, *p;
    if (!m || n < m) return NULL;
    end = h + n - m;
    p = h;
    while (p <= end) {
        p = (const char *)memchr(p, nd[0], (size_t)(end - p) + 1);
        if (!p) return NULL;
        if (memcmp(p, nd, m) == 0) return p;
        p++;
    }
    return NULL;
}

/* Slice of the line at *pos without its EOL, then advance past the EOL.
 * Accepts CRLF (RFC 2046) and bare LF (some clients). */
static int mp_line(const char *buf, size_t len, size_t *pos, MPSlice *out)
{
    size_t s, e;
    if (*pos >= len) return 0;
    s = *pos;
    e = s;
    while (e < len && buf[e] != '\n') e++;
    out->p = buf + s;
    out->n = e - s;
    if (out->n && buf[e - 1] == '\r') out->n--;
    *pos = (e < len) ? e + 1 : e;
    return 1;
}

/* Next occurrence of "--boundary" that starts a line, at or after `from`. */
static const char *mp_next_delim(const char *buf, size_t len,
                                 const char *mark, size_t marklen, size_t from)
{
    size_t i = from;
    while (i + marklen <= len) {
        const char *p = mp_memmem(buf + i, len - i, mark, marklen);
        size_t off;
        if (!p) return NULL;
        off = (size_t)(p - buf);
        if (off == 0 || buf[off - 1] == '\n') return p;
        i = off + 1;
    }
    return NULL;
}

/* Pull `boundary=` out of a Content-Type header. Quoted values and
 * whitespace around the token are accepted (browsers emit both). */
static int mp_boundary(MPSlice ct, char *out, size_t cap, const char **err)
{
    size_t semi = 0;
    MPSlice main;
    main.p = ct.p;
    main.n = 0;
    while (semi < ct.n && ct.p[semi] != ';') semi++;
    main.n = semi;
    main = mp_trim(main);
    if (!mp_ieq(main.p, main.n, "multipart/form-data")) {
        *err = "multipart(): content_type is not multipart/form-data";
        return 0;
    }
    while (semi < ct.n) {
        size_t ks, ke, i = semi + 1;        /* step over ';' */
        MPSlice v;
        int quoted;
        while (i < ct.n && mp_space((unsigned char)ct.p[i])) i++;
        ks = i;
        while (i < ct.n && ct.p[i] != '=' && ct.p[i] != ';') i++;
        ke = i;
        while (ke > ks && mp_space((unsigned char)ct.p[ke - 1])) ke--;
        if (i >= ct.n || ct.p[i] != '=') {
            while (i < ct.n && ct.p[i] != ';') i++;
            semi = i;
            continue;
        }
        i++;
        while (i < ct.n && mp_space((unsigned char)ct.p[i])) i++;
        v.p = ct.p + i;
        v.n = 0;
        quoted = (i < ct.n && ct.p[i] == '"');
        if (quoted) {
            i++;
            v.p = ct.p + i;
            while (i < ct.n && ct.p[i] != '"') {
                if (ct.p[i] == '\\' && i + 1 < ct.n) i++;
                i++;
            }
            v.n = (size_t)(ct.p + i - v.p);
            if (i < ct.n) i++;
        } else {
            while (i < ct.n && ct.p[i] != ';') i++;
            v.n = (size_t)(ct.p + i - v.p);
            v = mp_trim(v);
        }
        if (mp_ieq(ct.p + ks, ke - ks, "boundary")) {
            size_t w = mp_copy(v, out, cap);
            if (!w) { *err = "multipart(): empty boundary"; return 0; }
            if (w > MP_BOUNDARY_MAX) {
                *err = "multipart(): boundary too long";
                return 0;
            }
            return 1;
        }
        while (i < ct.n && ct.p[i] != ';') i++;
        semi = i;
    }
    *err = "multipart(): missing boundary in content_type";
    return 0;
}

/* Read a `name="..."` / `filename="..."` parameter from a
 * Content-Disposition header value. The returned slice still points into
 * the body and may carry backslash escapes; mp_copy() folds them. */
static MPSlice mp_param(MPSlice hv, const char *key)
{
    size_t i = 0;
    MPSlice empty;
    empty.p = NULL;
    empty.n = 0;
    while (i < hv.n && hv.p[i] != ';') i++;   /* disposition type token */
    while (i < hv.n) {
        size_t ks, ke;
        MPSlice v;
        int quoted;
        i++;                                   /* step over ';' */
        while (i < hv.n && mp_space((unsigned char)hv.p[i])) i++;
        ks = i;
        while (i < hv.n && hv.p[i] != '=' && hv.p[i] != ';') i++;
        ke = i;
        while (ke > ks && mp_space((unsigned char)hv.p[ke - 1])) ke--;
        if (i >= hv.n || hv.p[i] != '=') {
            while (i < hv.n && hv.p[i] != ';') i++;
            continue;
        }
        i++;
        while (i < hv.n && mp_space((unsigned char)hv.p[i])) i++;
        v.p = hv.p + i;
        v.n = 0;
        quoted = (i < hv.n && hv.p[i] == '"');
        if (quoted) {
            i++;
            v.p = hv.p + i;
            while (i < hv.n && hv.p[i] != '"') {
                if (hv.p[i] == '\\' && i + 1 < hv.n) i++;
                i++;
            }
            v.n = (size_t)(hv.p + i - v.p);
            if (i < hv.n) i++;
        } else {
            while (i < hv.n && hv.p[i] != ';') i++;
            v.n = (size_t)(hv.p + i - v.p);
            v = mp_trim(v);
        }
        if (mp_ieq(hv.p + ks, ke - ks, key)) return v;
        while (i < hv.n && hv.p[i] != ';') i++;
    }
    return empty;
}

/* Returns a malloc'd array of part descriptors (slices into buf); the
 * caller frees it. NULL + *err means malformed input. Header parsing adds
 * no allocations, so an error never leaves half-built VM containers. */
static MPPart *mp_parse(const char *buf, size_t len, MPSlice ct,
                        size_t *count, const char **err)
{
    char bnd[MP_BOUNDARY_MAX + 2];
    char mark[MP_BOUNDARY_MAX + 4];
    size_t marklen, pos, used = 0, cap = 8;
    MPPart *parts;
    const char *d;

    *count = 0;
    *err = NULL;
    if (!mp_boundary(ct, bnd, sizeof bnd, err)) return NULL;
    mark[0] = '-';
    mark[1] = '-';
    marklen = strlen(bnd);
    memcpy(mark + 2, bnd, marklen);
    marklen += 2;

    parts = (MPPart *)malloc(sizeof(MPPart) * cap);
    if (!parts) { *err = "multipart(): out of memory"; return NULL; }
    if (!len) return parts;                 /* empty body -> empty list */

    d = mp_next_delim(buf, len, mark, marklen, 0);
    if (!d) { *err = "multipart(): no boundary delimiter in body"; goto fail; }
    pos = (size_t)(d - buf);               /* the first delimiter line */

    for (;;) {
        MPSlice line;
        MPPart part;
        size_t body_start, body_end;
        const char *next;
        int closing, saw_blank = 0;

        if (!mp_line(buf, len, &pos, &line)) {
            *err = "multipart(): truncated boundary";
            goto fail;
        }
        if (line.n < marklen || memcmp(line.p, mark, marklen) != 0) {
            *err = "multipart(): malformed boundary line";
            goto fail;
        }
        closing = (line.n >= marklen + 2 &&
                   line.p[marklen] == '-' && line.p[marklen + 1] == '-');
        if (closing) break;
        {
            size_t k = marklen;
            while (k < line.n && mp_space((unsigned char)line.p[k])) k++;
            if (k != line.n) {
                *err = "multipart(): malformed boundary line";
                goto fail;
            }
        }

        memset(&part, 0, sizeof part);
        while (mp_line(buf, len, &pos, &line)) {
            size_t colon;
            MPSlice hn, hv;
            if (!line.n) { saw_blank = 1; break; }
            colon = 0;
            while (colon < line.n && line.p[colon] != ':') colon++;
            if (colon == line.n) continue;  /* ignore a header without ':' */
            hn.p = line.p;
            hn.n = colon;
            hv.p = line.p + colon + 1;
            hv.n = line.n - colon - 1;
            hv = mp_trim(hv);
            if (mp_ieq(hn.p, hn.n, "content-disposition")) {
                MPSlice nm = mp_param(hv, "name");
                MPSlice fn = mp_param(hv, "filename");
                if (nm.p) part.name = nm;
                if (fn.p) part.filename = fn;
            } else if (mp_ieq(hn.p, hn.n, "content-type")) {
                part.type = hv;
            }
        }
        if (!saw_blank) {
            *err = "multipart(): unterminated part headers";
            goto fail;
        }

        body_start = pos;
        next = mp_next_delim(buf, len, mark, marklen, body_start);
        if (!next) { *err = "multipart(): missing closing boundary"; goto fail; }
        body_end = (size_t)(next - buf);
        /* The CRLF just before the delimiter belongs to the delimiter, not
         * to the part body (RFC 2046 §5.1.1). Guard the empty-body case:
         * then `next == body_start` and the preceding LF is the blank
         * header line, which must not be subtracted. */
        if (body_end > body_start) {
            if (body_end >= body_start + 2 &&
                buf[body_end - 2] == '\r' && buf[body_end - 1] == '\n')
                body_end -= 2;
            else if (buf[body_end - 1] == '\n')
                body_end -= 1;
        }
        part.body.p = buf + body_start;
        part.body.n = body_end - body_start;

        if (used == cap) {
            MPPart *np;
            if (cap >= MP_MAX_PARTS) {
                *err = "multipart(): too many parts";
                goto fail;
            }
            cap = cap * 2 > MP_MAX_PARTS ? MP_MAX_PARTS : cap * 2;
            np = (MPPart *)realloc(parts, sizeof(MPPart) * cap);
            if (!np) { *err = "multipart(): out of memory"; goto fail; }
            parts = np;
        }
        parts[used++] = part;
        pos = (size_t)(next - buf);        /* consume that delimiter line next */
    }
    *count = used;
    return parts;
fail:
    free(parts);
    return NULL;
}

/* multipart(body, content_type) -> list of {name, filename, type, body}.
 * Native mirror of native_multipart (builtins.c). LumeSlot.str is a
 * NUL-terminated C string, so `body` is strlen-bound here; a part carrying
 * an embedded NUL therefore stops at that byte in a compiled program.
 * That is the platform's existing binary-string boundary (read_file /
 * str_match have it too), documented in TODO.md P13. */
LumeList *lume_bi_multipart(const char *body, const char *content_type)
{
    LumeList *out = lume_list_new();
    MPPart *parts;
    MPSlice cts;
    size_t n = 0, i;
    const char *err = NULL;
    if (!out) return NULL;
    if (!body) body = "";
    if (!content_type) content_type = "";
    cts.p = content_type;
    cts.n = strlen(content_type);
    parts = mp_parse(body, strlen(body), cts, &n, &err);
    if (!parts) {
        lume_error_set(err ? err : "multipart(): parse failed");
        return out;
    }
    for (i = 0; i < n; i++) {
        char name[MP_FIELD_MAX], filename[MP_FIELD_MAX], type[MP_FIELD_MAX];
        char *b;
        LumeMap *m = lume_map_new();
        if (!m) break;
        mp_copy(parts[i].name, name, sizeof name);
        mp_copy(parts[i].filename, filename, sizeof filename);
        mp_copy(parts[i].type, type, sizeof type);
        lume_map_put_s(m, "name", dup_str(name));
        /* "" (not a null OBJ slot) for absent optional headers — see the
         * interpreter's native_multipart for the parity reason. */
        lume_map_put_s(m, "filename", dup_str(filename));
        lume_map_put_s(m, "type", dup_str(type));
        b = (char *)malloc(parts[i].body.n + 1);
        if (b) {
            memcpy(b, parts[i].body.p, parts[i].body.n);
            b[parts[i].body.n] = '\0';
        }
        lume_map_put_s(m, "body", b ? b : dup_str(""));
        lume_list_push_obj(out, m);
    }
    free(parts);
    return out;
}

/* str_match(pattern, text) / regex(pattern, text): POSIX ERE findall.
 * Each hit becomes {text, index, groups} — groups is the list of
 * capture groups 1..9, cut at the first unmatched one, exactly like the
 * interpreter's native_str_match (builtins.c). A zero-width match ends
 * the scan; an invalid pattern goes through the error channel so
 * try(str_match, ...) reports it like the interpreter's VM error. */
LumeList *lume_bi_str_match(const char *pat, const char *txt)
{
    LumeList *out = lume_list_new();
    if (!out) return NULL;
    if (!pat) pat = "";
    if (!txt) txt = "";
    regex_t re;
    if (regcomp(&re, pat, REG_EXTENDED) != 0) {
        lume_error_set("str_match(): invalid regex pattern");
        return out;
    }
    const char *p = txt;
    regmatch_t m[10];               /* m[0] = whole match, m[1..9] = groups */
    while (regexec(&re, p, 10, m, 0) == 0) {
        int so = m[0].rm_so, eo = m[0].rm_eo;
        if (eo <= so) break;        /* zero-width match: stop, like the interpreter */
        size_t start = (size_t)(p - txt) + (size_t)so;
        size_t mlen = (size_t)eo - (size_t)so;
        LumeMap *mo = lume_map_new();
        char *text = malloc(mlen + 1);
        if (!mo || !text) { if (mo) free(mo); break; }
        memcpy(text, txt + start, mlen);
        text[mlen] = '\0';
        lume_map_put_s(mo, "text", text);
        lume_map_put_i(mo, "index", (int64_t)start);
        LumeList *gs = lume_list_new();
        for (int gi = 1; gi < 10; gi++) {
            if (m[gi].rm_so == -1) break;
            int gso = m[gi].rm_so, geo = m[gi].rm_eo;
            size_t glen = (size_t)geo - (size_t)gso;
            char *g = malloc(glen + 1);
            if (!g) break;
            memcpy(g, p + gso, glen);
            g[glen] = '\0';
            lume_list_push_s(gs, g);
        }
        lume_map_put_obj(mo, "groups", gs);
        lume_list_push_obj(out, mo);
        p += eo;
        if (*p == '\0') break;
    }
    regfree(&re);
    return out;
}

double lume_bi_exp(double x) { return exp(x); }

/* log(x) / ln(x): the interpreter refuses a non-positive argument with
 * a VM error, so the native flavour goes through the error channel —
 * inside try() it fills { err: ... }, outside it prints and exits. */
double lume_bi_log(double x)
{
    if (x <= 0.0) {
        lume_error_set("log(): argument must be positive");
        return 0.0;
    }
    return log(x);
}

/* int("42") / float("1.5"): the interpreter's direct (non-accessor) cast
 * path is atoll/atof — a leading number parses, anything else reads as
 * 0 ("12x" -> 12, "abc" -> 0, "  7 " -> 7). The accessor path
 * int(m, "k", d) is stricter (whole-string parse, else the default) and
 * stays on the get() desugar, where the default is applied by
 * lume_map_get_* instead. */
int64_t lume_bi_parse_i64(const char *s)
{
    return s ? (int64_t)strtoll(s, NULL, 10) : 0;
}

double lume_bi_parse_double(const char *s)
{
    return s ? strtod(s, NULL) : 0.0;
}

/* bool(x) — value_truthy per static type, so the emitters pick the
 * flavour from the operand's type the way len() does. The slot flavour
 * dispatches on the runtime tag for an `any` (json()) value. */
int64_t lume_bi_bool_s(const char *s) { return s && *s; }
int64_t lume_bi_bool_i(int64_t v) { return v != 0; }
int64_t lume_bi_bool_f(double v) { return v != 0.0; }
int64_t lume_bi_bool_obj(const void *p)
{
    if (!p) return 0;
    return ((const LumeList *)p)->len > 0;
}
int64_t lume_bi_bool_slot(const LumeSlot *s)
{
    if (!s) return 0;
    switch (s->tag) {
    case LUME_SLOT_STR:   return s->str && *s->str;
    case LUME_SLOT_BOOL:  return s->num != 0;
    case LUME_SLOT_OBJ:   return lume_bi_bool_obj((const void *)(intptr_t)s->num);
    case LUME_SLOT_FLOAT: {
        double d = 0;
        memcpy(&d, &s->num, sizeof d);
        return d != 0.0;
    }
    case LUME_SLOT_INT:
    default:              return s->num != 0;
    }
}

/* The string tools take a `string` in the source, but an `any` argument
 * is legal there (the interpreter's native_upper accepts a dynamic
 * string value — `upper(get(j, "k"))` works), and an any is either a
 * boxed LumeSlot* or the raw char* an index read hands back. This is the
 * one place that knows the difference: a string slot (or a raw pointer,
 * which can only be a string) passes through, and anything else — a
 * number, a container, a null — goes through the error channel with the
 * interpreter's wording, so `upper(5)` fails the same way on both paths
 * instead of silently reading slot bytes as text. */
const char *lume_bi_str_unwrap(const void *v)
{
    if (!v) {
        lume_error_set("expected string argument");
        return "";
    }
    if (ptr_is_slot(v)) {
        const LumeSlot *s = (const LumeSlot *)v;
        if (s->tag == LUME_SLOT_STR) return s->str ? s->str : "";
        lume_error_set("expected string argument");
        return "";
    }
    return (const char *)v;
}

/* ------------------------------------------------------------------ *
 * Field/element access on a tagged-any slot (the json()/for-in value).
 * An any value is a boxed LumeSlot*, so get(j, k, d) on one has to
 * unpack the slot before the map lookup — a non-map slot reads the
 * default, matching get()'s absent-key semantics. Codegen picks the
 * flavour from the default's static type, exactly like lume_map_get_*.
 * ------------------------------------------------------------------ */

/* ============ 16. Slot accessors: get / accumulate / length ============ */
int64_t lume_slot_get_i(const LumeSlot *s, const char *k, int64_t d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_get_i(m, k, d);
}

double lume_slot_get_f(const LumeSlot *s, const char *k, double d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_get_f(m, k, d);
}

const char *lume_slot_get_s(const LumeSlot *s, const char *k, const char *d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_get_s(m, k, d);
}

void *lume_slot_get_obj(const LumeSlot *s, const char *k, void *d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_get_obj(m, k, d);
}

/* The cast accessors (int/float/str/bool) on a tagged-any receiver — a
 * json() parse, a for-in value. The interpreter's value_from_map
 * accepts any runtime map, so an any holding one behaves exactly like
 * a struct receiver: unpack the slot like the getters above, then run
 * the same lume_map_acc_* table (found string whole-string-parses or
 * falls back, found bool/container falls back for int/float, absent
 * falls back). A non-map slot reads the default; the interpreter would
 * cast the receiver itself there — the corner get()'s any path already
 * documents, unchanged. */
int64_t lume_slot_acc_i(const LumeSlot *s, const char *k, int64_t d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_acc_i(m, k, d);
}

double lume_slot_acc_f(const LumeSlot *s, const char *k, double d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_acc_f(m, k, d);
}

const char *lume_slot_acc_s(const LumeSlot *s, const char *k, const char *d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_acc_s(m, k, d);
}

int64_t lume_slot_acc_b(const LumeSlot *s, const char *k, int64_t d)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return d;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return d;
    return lume_map_acc_b(m, k, d);
}

/* get(m, k) with no default on an any value: the key reads back as its own
 * boxed slot, whatever the cell holds — the interpreter's dynamic read.
 * An absent key (or a non-map receiver) reads as the null slot, the boxed
 * shape the literal null already travels in. The third parameter exists so
 * every getter shares one three-operand call shape in the emitters; it is
 * ignored here. */
LumeSlot *lume_slot_get_any(const LumeSlot *s, const char *k, LumeSlot *dflt)
{
    (void)dflt;
    if (!s || s->tag != LUME_SLOT_OBJ) return null_slot_box();
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return null_slot_box();
    int64_t i = map_find(m, k);
    if (i >= 0) {
        LumeSlot *box = rt_alloc(sizeof(LumeSlot));
        *box = m->vals[i];
        return box;
    }
    return null_slot_box();
}

/* len() on an any value: a container slot answers with its length, a
 * scalar or a null slot with 0 (the interpreter's len(map)/len(list)
 * only sees containers; asking anything else reads 0 there too). */
int64_t lume_slot_len(const LumeSlot *s)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return 0;
    const LumeList *c = (const LumeList *)(intptr_t)s->num;
    if (!c) return 0;
    return c->kind == LUME_CTR_MAP ? lume_map_len((const LumeMap *)c)
                                   : lume_list_len(c);
}

/* Element read off an any list slot (for-in / indexing): returns a
 * boxed LumeSlot copy so every element kind survives; NULL for a
 * non-list slot or an out-of-range index. */
LumeSlot *lume_slot_at(const LumeSlot *s, int64_t i)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return NULL;
    const LumeList *l = (const LumeList *)(intptr_t)s->num;
    if (!l || l->kind != LUME_CTR_LIST) return NULL;
    if (i < 0 || i >= l->len) return NULL;
    LumeSlot *box = rt_alloc(sizeof(LumeSlot));
    *box = l->items[i];
    return box;
}

/* Keyed element read off an any map slot (j["k"]): returns a pointer
 * into the map's own value array so every element kind survives; NULL
 * for a non-map slot or a missing key. The caller reports the failure
 * through lume_index_error (SPEC 6.2) when it sees NULL. */
LumeSlot *lume_slot_at_key(const LumeSlot *s, const char *k)
{
    if (!s || s->tag != LUME_SLOT_OBJ) return NULL;
    LumeMap *m = (LumeMap *)(intptr_t)s->num;
    if (!m || m->kind != LUME_CTR_MAP) return NULL;
    int64_t i = map_find(m, k);
    if (i < 0) return NULL;
    return &m->vals[i];
}

/* ------------------------------------------------------------------ *
 * Quant builtins (2026-10-24): descriptive statistics, correlation /
 * linear regression, and the time-series helpers a quant workflow
 * needs. The native side mirrors the interpreter's native_* contracts
 * in builtins_math.c; element reads go through lume_list_at_f so int
 * and float slots both widen, exactly like the interpreter's list
 * reads. Return values: double helpers answer NAN on a degenerate
 * input; pct_change() builds a fresh list (length n-1, empty for n<2);
 * linreg() builds a fresh {slope, intercept, r2} map.
 * ------------------------------------------------------------------ */

static int bi_quant_cmp_d(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* Extract the list as a plain double array (int slots widen). NULL with
 * n=0 when the list is null/empty. */
static double *bi_num_copy(const LumeList *l, int64_t *n)
{
    *n = l ? l->len : 0;
    if (*n == 0) return NULL;
    double *buf = (double *)calloc((size_t)*n, sizeof(double));
    if (!buf) return NULL;
    for (int64_t i = 0; i < *n; i++) buf[i] = lume_list_at_f(l, i);
    return buf;
}

double lume_bi_mean(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n == 0) { free(xs); return NAN; }
    double s = 0.0;
    for (int64_t i = 0; i < n; i++) s += xs[i];
    free(xs);
    return s / (double)n;
}

/* matmul (2026-11-11, wall 3 — C-kernel backed dense linear algebra):
 * A(m×p)·B(p×n) -> float[][], laid out row-major like linalg.mat_mul.
 * Bit-identical to the pure-lume triple loop: the inner sum still walks k
 * ascending per output element, and the mul goes through a temp so clang
 * cannot contract it into an FMA and change the rounding (FP_CONTRACT off —
 * the interpreter native and this kernel share the same strict-FP contract
 * as linalg.mat_mul). Layout never changes accumulation order: B is copied
 * column-major (bt[j*p+k] = B[k][j]) so the inner k loop reads contiguous
 * doubles; results are the same values in the same order.
 * Invalid input (null/empty/ragged) answers an empty list; the interpreter
 * native reports a proper error, mirroring the quant-builtin convention. */
LumeList *lume_bi_matmul(const LumeList *A, const LumeList *B)
{
    #pragma STDC FP_CONTRACT OFF
    if (!A || !B) return lume_list_new();
    int64_t m = lume_list_len(A), p = lume_list_len(B);
    LumeList *result = lume_list_new();
    if (m == 0 || p == 0) return result;
    const LumeList *b0 = lume_list_at_obj(B, 0);
    int64_t n = b0 ? lume_list_len(b0) : 0;
    if (n == 0) return result;
    double *bt = (double *)malloc((size_t)(p * n) * sizeof(double));
    double *ar = (double *)malloc((size_t)(p ? p : 1) * sizeof(double));
    if (!bt || !ar) { free(bt); free(ar); return result; }
    for (int64_t k = 0; k < p; k++) {
        const LumeList *row = lume_list_at_obj(B, k);
        if (!row || lume_list_len(row) != n) { free(bt); free(ar); return result; }
        for (int64_t j = 0; j < n; j++) bt[j * p + k] = lume_list_at_f(row, j);
    }
    for (int64_t i = 0; i < m; i++) {
        const LumeList *arow = lume_list_at_obj(A, i);
        if (!arow || lume_list_len(arow) != p) { free(bt); free(ar); return result; }
        for (int64_t k = 0; k < p; k++) ar[k] = lume_list_at_f(arow, k);
        LumeList *outrow = lume_list_new();
        for (int64_t j = 0; j < n; j++) {
            double s = 0.0;
            for (int64_t k = 0; k < p; k++) {
                double t = ar[k] * bt[j * p + k];
                s += t;
            }
            lume_list_push_f(outrow, s);
        }
        lume_list_push_obj(result, outrow);
    }
    free(bt); free(ar);
    return result;
}

/* Fisher-Yates shuffle of a fresh list (the input is left untouched): for
 * i = n-1 down to 1, swap i with rand_int(0, i). rand_int consumes two
 * PCG32 draws per step, and the fixed stream makes the permutation
 * deterministic across backends and runs. */
/* Financial path simulators + Black-Scholes pricing (2026-10-28): every
 * path is driven by the deterministic PCG32 stream through
 * lume_bi_rand_normal (two draws per point) and lume_bi_rand_poisson (the
 * Knuth loop, stream-fixed draw count), so the whole path list — not just
 * its marginal distribution — is byte-identical across the three backends.
 * All paths answer a fresh float list of n+1 points, index 0 the initial
 * value; invalid parameters answer an empty list natively (the interpreter
 * reports an error). */
static double bi_path_dt(double T, int64_t n)
{
    if (!isfinite(T) || T <= 0.0 || n <= 0) return NAN;
    return T / (double)n;
}

LumeList *lume_bi_sim_gbm(double S0, double mu, double sigma, double T, int64_t n)
{
    if (!isfinite(S0) || S0 <= 0.0 || !isfinite(sigma) || sigma < 0.0) return lume_list_new();
    double dt = bi_path_dt(T, n);
    if (!(dt > 0.0) || !isfinite(mu)) return lume_list_new();
    double drift = (mu - 0.5 * sigma * sigma) * dt;
    double vol = sigma * sqrt(dt);
    LumeList *out = lume_list_new();
    if (!out) return NULL;
    lume_list_push_f(out, S0);
    double s = S0;
    for (int64_t i = 1; i <= n; i++) {
        s *= exp(drift + vol * lume_bi_rand_normal(0.0, 1.0));
        lume_list_push_f(out, s);
    }
    return out;
}

LumeList *lume_bi_sim_bridge(double x0, double xT, double sigma, double T, int64_t n)
{
    if (!isfinite(x0) || !isfinite(xT) || !isfinite(sigma) || sigma < 0.0) return lume_list_new();
    double dt = bi_path_dt(T, n);
    if (!(dt > 0.0)) return lume_list_new();
    double vol = sigma * sqrt(dt);
    double *w = (double *)calloc((size_t)(n + 1), sizeof(double));
    if (!w) return NULL;
    for (int64_t i = 1; i <= n; i++)
        w[i] = w[i - 1] + vol * lume_bi_rand_normal(0.0, 1.0);
    LumeList *out = lume_list_new();
    if (!out) { free(w); return NULL; }
    double span = xT - x0;
    for (int64_t i = 0; i <= n; i++) {
        double f = (double)i / (double)n;
        lume_list_push_f(out, x0 + span * f + (w[i] - f * w[n]));
    }
    free(w);
    return out;
}

LumeList *lume_bi_sim_ou(double x0, double mu, double theta, double sigma, double T, int64_t n)
{
    if (!isfinite(x0) || !isfinite(theta) || theta <= 0.0 ||
        !isfinite(sigma) || sigma < 0.0) return lume_list_new();
    double dt = bi_path_dt(T, n);
    if (!(dt > 0.0) || !isfinite(mu)) return lume_list_new();
    double decay = exp(-theta * dt);
    double sd = sigma * sqrt((1.0 - exp(-2.0 * theta * dt)) / (2.0 * theta));
    LumeList *out = lume_list_new();
    if (!out) return NULL;
    lume_list_push_f(out, x0);
    double x = x0;
    for (int64_t i = 1; i <= n; i++) {
        x = mu + (x - mu) * decay + sd * lume_bi_rand_normal(0.0, 1.0);
        lume_list_push_f(out, x);
    }
    return out;
}

LumeList *lume_bi_sim_merton(double S0, double mu, double sigma, double lambda,
                             double jmu, double jsig, double T, int64_t n)
{
    if (!isfinite(S0) || S0 <= 0.0 || !isfinite(sigma) || sigma < 0.0 ||
        !isfinite(lambda) || lambda < 0.0 || !isfinite(jsig) || jsig < 0.0)
        return lume_list_new();
    double dt = bi_path_dt(T, n);
    if (!(dt > 0.0) || !isfinite(mu) || !isfinite(jmu)) return lume_list_new();
    double drift = (mu - 0.5 * sigma * sigma) * dt;
    double vol = sigma * sqrt(dt);
    double jrate = lambda * dt;
    LumeList *out = lume_list_new();
    if (!out) return NULL;
    lume_list_push_f(out, S0);
    double s = S0;
    for (int64_t i = 1; i <= n; i++) {
        double dz = lume_bi_rand_normal(0.0, 1.0);
        int64_t nj = lume_bi_rand_poisson(jrate);  /* Knuth loop, stream-fixed */
        double jl = (double)nj * jmu;
        if (nj > 0) jl += jsig * sqrt((double)nj) * lume_bi_rand_normal(0.0, 1.0);
        s *= exp(drift + vol * dz + jl);
        lume_list_push_f(out, s);
    }
    return out;
}

/* ---- portfolio layer (2026-11-01) ----
 * sim_portfolio(paths, weights): deterministic (no RNG) combination of
 * several price paths into one portfolio-return series. paths is a list
 * of equal-length price paths (each a list of strictly positive, finite
 * values, length >= 2); weights is a list of finite numbers, one per
 * path (their sum is NOT normalised — equal weight means passing
 * [1/n]*n). The answer is a fresh float list of period returns
 * r_t = sum_i w_i * (p_{i,t} / p_{i,t-1} - 1), t = 1..len-1, so it feeds
 * directly into the #48 risk metrics and max_drawdown. Invalid shapes
 * answer an empty list natively (the interpreter reports an error). The
 * interpreter twin in builtins_math.c mirrors every check. */
static const LumeList *bi_list_at_list(const LumeList *l, int64_t i)
{
    if (!l || i < 0 || i >= l->len) return NULL;
    if (l->items[i].tag != LUME_SLOT_OBJ) return NULL;
    const LumeList *inner = (const LumeList *)(intptr_t)l->items[i].num;
    if (inner->kind != LUME_CTR_LIST) return NULL;
    return inner;
}

LumeList *lume_bi_sim_portfolio(const LumeList *paths, const LumeList *weights)
{
    if (!paths || !weights || paths->len < 1 || weights->len != paths->len)
        return lume_list_new();
    int64_t m = paths->len, n = -1;
    for (int64_t i = 0; i < m; i++) {
        const LumeList *p = bi_list_at_list(paths, i);
        if (!p || p->len < 2) return lume_list_new();
        if (n < 0) n = p->len;
        else if (p->len != n) return lume_list_new();
        for (int64_t j = 0; j < n; j++) {
            double v = lume_list_at_f(p, j);
            if (!isfinite(v) || v <= 0.0) return lume_list_new();
        }
    }
    for (int64_t i = 0; i < m; i++) {
        double w = lume_list_at_f(weights, i);
        if (!isfinite(w)) return lume_list_new();
    }
    LumeList *out = lume_list_new();
    if (!out) return NULL;
    for (int64_t t = 1; t < n; t++) {
        double r = 0.0;
        for (int64_t i = 0; i < m; i++) {
            const LumeList *p = bi_list_at_list(paths, i);
            double prev = lume_list_at_f(p, t - 1);
            double cur = lume_list_at_f(p, t);
            r += lume_list_at_f(weights, i) * (cur / prev - 1.0);
        }
        lume_list_push_f(out, r);
    }
    return out;
}

/* Black-Scholes (2026-10-28): d1/d2 through the same lume_bi_normcdf the
 * interpreter uses, so prices, deltas, gamma and vega agree to the ULP
 * across the three backends. Non-finite / non-positive inputs answer NAN
 * natively (the interpreter reports an error). */
static int bi_bs_valid(double S, double K, double r, double sigma, double T,
                       double *d1, double *d2)
{
    if (!isfinite(S) || S <= 0.0 || !isfinite(K) || K <= 0.0 ||
        !isfinite(r) || !isfinite(sigma) || sigma <= 0.0 || !isfinite(T) || T <= 0.0)
        return 0;
    double st = sigma * sqrt(T);
    *d1 = (log(S / K) + (r + 0.5 * sigma * sigma) * T) / st;
    *d2 = *d1 - st;
    return 1;
}

static double bi_normpdf(double x)
{
    return exp(-0.5 * x * x) * 0.39894228040143267794;  /* 1/sqrt(2*pi) */
}

double lume_bi_bs_call(double S, double K, double r, double sigma, double T)
{
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) return NAN;
    double df = exp(-r * T);
    return S * lume_bi_normcdf(d1) - K * df * lume_bi_normcdf(d2);
}

double lume_bi_bs_put(double S, double K, double r, double sigma, double T)
{
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) return NAN;
    double df = exp(-r * T);
    return K * df * lume_bi_normcdf(-d2) - S * lume_bi_normcdf(-d1);
}

double lume_bi_bs_delta_call(double S, double K, double r, double sigma, double T)
{
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) return NAN;
    return lume_bi_normcdf(d1);
}

double lume_bi_bs_delta_put(double S, double K, double r, double sigma, double T)
{
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) return NAN;
    return lume_bi_normcdf(d1) - 1.0;
}

double lume_bi_bs_gamma(double S, double K, double r, double sigma, double T)
{
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) return NAN;
    return bi_normpdf(d1) / (S * sigma * sqrt(T));
}

double lume_bi_bs_vega(double S, double K, double r, double sigma, double T)
{
    double d1, d2;
    if (!bi_bs_valid(S, K, r, sigma, T, &d1, &d2)) return NAN;
    return S * bi_normpdf(d1) * sqrt(T);
}

/* Hypothesis testing (2026-10-29): z / t / chi-square statistics and their
 * two-sided p-values. The p-values share the interpreter's distribution
 * CDFs (lume_bi_normcdf / lume_bi_tdist_cdf / lume_bi_chisq_cdf) and the
 * descriptive stats reuse lume_bi_mean / lume_bi_stddev, so the three
 * backends agree to the ULP. Invalid inputs answer NAN natively (the
 * interpreter reports an error). */
double lume_bi_mean(const LumeList *l);
double lume_bi_stddev(const LumeList *l);
double lume_bi_z_test(const LumeList *l, double mu, double sigma)
{
    if (!isfinite(mu) || !isfinite(sigma) || sigma <= 0.0) return NAN;
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 1) { free(xs); return NAN; }
    free(xs);
    double m = lume_bi_mean(l);
    if (m != m) return NAN;
    return (m - mu) / (sigma / sqrt((double)n));
}

double lume_bi_z_pvalue(double z)
{
    if (!isfinite(z)) return NAN;
    double at = z < 0.0 ? -z : z;
    double p = 2.0 * (1.0 - lume_bi_normcdf(at));
    return p > 1.0 ? 1.0 : p;   /* ULP guard on the tiny lower tail */
}

double lume_bi_tstat(const LumeList *l, double mu)
{
    if (!isfinite(mu)) return NAN;
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    free(xs);
    double m = lume_bi_mean(l);
    if (m != m) return NAN;
    double s = lume_bi_stddev(l);
    if (s != s || s <= 0.0) return NAN;   /* zero-variance sample */
    return (m - mu) / (s / sqrt((double)n));
}

double lume_bi_ttest_p(double t, double df)
{
    if (!isfinite(t) || !isfinite(df) || df <= 0.0) return NAN;
    double at = t < 0.0 ? -t : t;
    double p = 2.0 * (1.0 - lume_bi_tdist_cdf(at, df));
    return p > 1.0 ? 1.0 : p;
}

double lume_bi_chisq_stat(const LumeList *obs, const LumeList *exp)
{
    int64_t no; double *o = bi_num_copy(obs, &no);
    if (!o) return NAN;
    int64_t ne; double *e = bi_num_copy(exp, &ne);
    if (!e || no != ne || no < 1) { free(o); free(e); return NAN; }
    double total = 0.0;
    for (int64_t i = 0; i < no; i++) {
        if (!isfinite(o[i]) || !isfinite(e[i]) || e[i] <= 0.0) {
            free(o); free(e); return NAN;
        }
        double d = o[i] - e[i];
        total += d * d / e[i];
    }
    free(o); free(e);
    return total;
}

double lume_bi_chisq_p(double x, double df)
{
    if (!isfinite(x) || x < 0.0 || !isfinite(df) || df <= 0.0) return NAN;
    double p = 1.0 - lume_bi_chisq_cdf(x, df);
    return p < 0.0 ? 0.0 : p;   /* ULP guard on the upper tail */
}

/* f_stat needs lume_bi_variance, whose definition sits later in this file;
 * forward-declare it so the native-backend compile (rt.c as -DLUME_RT_SRC)
 * sees a prototype (C11 makes the implicit declaration an error). */
double lume_bi_variance(const LumeList *l);

/* F-test family (2026-11-02): f_stat answers the sample-variance ratio
 * s1^2 / s2^2 (n-1 denominators via lume_bi_variance, so df = n-1 on
 * each side); a zero-variance denominator answers NAN. f_pvalue answers
 * the F-distribution upper tail 1 - I_x(df1/2, df2/2) with
 * x = f*df1 / (f*df1 + df2) through lume_bi_ibeta — the classic
 * variance-comparison test missing from the z/t/chi2 set. */
double lume_bi_f_stat(const LumeList *a, const LumeList *b)
{
    double va = lume_bi_variance(a);
    double vb = lume_bi_variance(b);
    if (!isfinite(va) || !isfinite(vb)) return NAN;
    if (vb == 0.0) return NAN;   /* zero-variance denominator */
    return va / vb;
}

double lume_bi_f_pvalue(double f, double df1, double df2)
{
    if (!isfinite(f) || f < 0.0 || !isfinite(df1) || !isfinite(df2) ||
        df1 <= 0.0 || df2 <= 0.0) return NAN;
    double x = f * df1 / (f * df1 + df2);   /* f = 0 -> x = 0 -> CDF 0 -> p 1 */
    double cdf = lume_bi_ibeta(df1 / 2.0, df2 / 2.0, x);
    double p = 1.0 - cdf;
    return p < 0.0 ? 0.0 : p;   /* ULP guard on the upper tail */
}

/* Multivariate / copula samplers (2026-10-30): rand_dirichlet /
 * rand_binormal / rand_gauss_copula / rand_t_copula. All reuse the single
 * deterministic PCG32 stream through the helpers above — lume_bi_rand_normal
 * for each Box-Muller z (two draws each), bi_gamma_sample for the shared
 * chi-square draw, lume_bi_normcdf / lume_bi_tdist_cdf for the probability
 * transforms — so the interpreter and both native backends advance their own
 * stream identically and answer byte-identical lists. Each answers a fresh
 * flat float list; invalid parameters answer an empty list natively (the
 * interpreter reports an error instead). */
LumeList *lume_bi_rand_dirichlet(const LumeList *alphas)
{
    LumeList *out = lume_list_new();
    int64_t n = 0; double *a = bi_num_copy(alphas, &n);
    if (!a || n < 1) { free(a); return out; }
    for (int64_t i = 0; i < n; i++)
        if (!isfinite(a[i]) || a[i] <= 0.0) { free(a); return out; }
    double *g = (double *)malloc((size_t)n * sizeof(double));
    if (!g) { free(a); return out; }
    double sum = 0.0;
    for (int64_t i = 0; i < n; i++) {
        g[i] = bi_gamma_sample(a[i]);   /* iid Gamma(alpha_i, 1) */
        sum += g[i];
    }
    free(a);
    if (!(sum > 0.0)) { free(g); return out; }
    for (int64_t i = 0; i < n; i++) lume_list_push_f(out, g[i] / sum);
    free(g);
    return out;
}

LumeList *lume_bi_rand_binormal(double mu1, double mu2, double sd1, double sd2,
                                double rho, int64_t n)
{
    LumeList *out = lume_list_new();
    if (!isfinite(mu1) || !isfinite(mu2) || !isfinite(sd1) || sd1 < 0.0 ||
        !isfinite(sd2) || sd2 < 0.0 || !isfinite(rho) || rho <= -1.0 ||
        rho >= 1.0 || n < 1) return out;
    double c = sqrt(1.0 - rho * rho);   /* Cholesky factor of the 2x2 corr */
    for (int64_t j = 0; j < n; j++) {
        double z1 = lume_bi_rand_normal(0.0, 1.0);
        double z2 = lume_bi_rand_normal(0.0, 1.0);
        lume_list_push_f(out, mu1 + sd1 * z1);
        lume_list_push_f(out, mu2 + sd2 * (rho * z1 + c * z2));
    }
    return out;
}

LumeList *lume_bi_rand_gauss_copula(double rho, int64_t n)
{
    LumeList *out = lume_list_new();
    if (!isfinite(rho) || rho <= -1.0 || rho >= 1.0 || n < 1) return out;
    double c = sqrt(1.0 - rho * rho);
    for (int64_t j = 0; j < n; j++) {
        double z1 = lume_bi_rand_normal(0.0, 1.0);
        double z2 = lume_bi_rand_normal(0.0, 1.0);
        double y2 = rho * z1 + c * z2;   /* corr(rho) normal pair */
        lume_list_push_f(out, lume_bi_normcdf(z1));
        lume_list_push_f(out, lume_bi_normcdf(y2));
    }
    return out;
}

LumeList *lume_bi_rand_t_copula(double rho, double df, int64_t n)
{
    LumeList *out = lume_list_new();
    if (!isfinite(rho) || rho <= -1.0 || rho >= 1.0 || !isfinite(df) ||
        df <= 0.0 || n < 1) return out;
    double c = sqrt(1.0 - rho * rho);
    for (int64_t j = 0; j < n; j++) {
        double z1 = lume_bi_rand_normal(0.0, 1.0);
        double z2 = lume_bi_rand_normal(0.0, 1.0);
        double v = 2.0 * bi_gamma_sample(0.5 * df);   /* chi-square(df) */
        double s = sqrt(df / v);                       /* shared scaling */
        double y1 = z1 * s;
        double y2 = (rho * z1 + c * z2) * s;
        lume_list_push_f(out, lume_bi_tdist_cdf(y1, df));
        lume_list_push_f(out, lume_bi_tdist_cdf(y2, df));
    }
    return out;
}

/* rand_multinomial(n, probs) (2026-10-28): n weighted draws against the
 * probs list, one plain draw per experiment, answered as a fresh int list
 * (counts per category). Defined here, after the LumeList machinery —
 * the list-returning samplers live with the list helpers, like shuffle. */
LumeList *lume_bi_rand_multinomial(int64_t n, const LumeList *probs)
{
    LumeList *out = lume_list_new();
    int64_t m = 0; double *w = bi_num_copy(probs, &m);
    if (!w || m < 1 || n < 0) { free(w); return out; }
    double total = 0.0;
    for (int64_t i = 0; i < m; i++) {
        if (!isfinite(w[i]) || w[i] < 0.0) { free(w); return out; }
        total += w[i];
    }
    if (!(total > 0.0)) { free(w); return out; }
    int64_t *cnt = (int64_t *)malloc((size_t)m * sizeof(int64_t));
    if (!cnt) { free(w); return out; }
    for (int64_t i = 0; i < m; i++) cnt[i] = 0;
    for (int64_t j = 0; j < n; j++) {
        double t = (double)(rng_next() >> 8) * 0.000000059604644775390625 * total;
        double acc = 0.0;
        for (int64_t i = 0; i < m; i++) {
            acc += w[i];
            if (t < acc) { cnt[i]++; break; }
        }
    }
    for (int64_t i = 0; i < m; i++) lume_list_push_i(out, cnt[i]);
    free(cnt); free(w);
    return out;
}

LumeList *lume_bi_shuffle(const LumeList *l)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs) return out;
    for (int64_t i = n - 1; i > 0; i--) {
        int64_t j = lume_bi_rand_int(0, i);
        double t = xs[i]; xs[i] = xs[j]; xs[j] = t;
    }
    for (int64_t i = 0; i < n; i++) lume_list_push_f(out, xs[i]);
    free(xs);
    return out;
}

double lume_bi_variance(const LumeList *l)
{
    /* Sample variance (n-1 denominator), the convention quant work uses.
     * Welford's single-pass algorithm: the naive two-pass mean-then-sum
     * loses the low-order digits when the data rides on a large offset
     * (prices near 1e9 with ~1e-3 fluctuations), while the running-mean
     * form keeps the same result on ordinary data. */
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    return m2 / (double)(n - 1);
}

double lume_bi_stddev(const LumeList *l)
{
    double v = lume_bi_variance(l);
    return v == v ? sqrt(v) : NAN;
}

double lume_bi_median(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n == 0) { free(xs); return NAN; }
    qsort(xs, (size_t)n, sizeof(double), bi_quant_cmp_d);
    double med = (n % 2) ? xs[n / 2]
                         : 0.5 * (xs[n / 2 - 1] + xs[n / 2]);
    free(xs);
    return med;
}

double lume_bi_percentile(const LumeList *l, double p)
{
    /* p in [0,100]; linear interpolation between the bracketing order
     * statistics (the pandas default). */
    if (p < 0.0 || p > 100.0 || p != p) return NAN;
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n == 0) { free(xs); return NAN; }
    qsort(xs, (size_t)n, sizeof(double), bi_quant_cmp_d);
    double r = p / 100.0 * (double)(n - 1);
    int64_t lo = (int64_t)r;
    double frac = r - (double)lo;
    double v = lo + 1 < n
                   ? xs[lo] + frac * (xs[lo + 1] - xs[lo])
                   : xs[lo];
    free(xs);
    return v;
}

double lume_bi_covariance(const LumeList *x, const LumeList *y)
{
    /* Joint Welford (West form), the pairwise analogue of variance: stable
     * under large offsets, single pass. The interpreter twin in
     * builtins_math.c uses the identical recurrence so the three legs stay
     * byte-identical. */
    int64_t nx, ny;
    double *xs = bi_num_copy(x, &nx), *ys = bi_num_copy(y, &ny);
    if (!xs || !ys || nx < 2 || nx != ny) { free(xs); free(ys); return NAN; }
    double mx = 0.0, my = 0.0, c = 0.0;
    for (int64_t i = 0; i < nx; i++) {
        double dx = xs[i] - mx, dy = ys[i] - my;
        mx += dx / (double)(i + 1);
        my += dy / (double)(i + 1);
        c += dx * (ys[i] - my);
    }
    free(xs); free(ys);
    return c / (double)(nx - 1);
}

double lume_bi_correlation(const LumeList *x, const LumeList *y)
{
    /* sxy/sqrt(sxx*syy) via the same joint-Welford recurrence, so the
     * native leg matches the interpreter's independent computation
     * byte-for-byte (a covariance/stddev-based formulation would differ in
     * the last ulp from the sxx/syy form on some inputs). */
    int64_t nx, ny;
    double *xs = bi_num_copy(x, &nx), *ys = bi_num_copy(y, &ny);
    if (!xs || !ys || nx < 2 || nx != ny) { free(xs); free(ys); return NAN; }
    double mx = 0.0, my = 0.0, sxx = 0.0, sxy = 0.0, syy = 0.0;
    for (int64_t i = 0; i < nx; i++) {
        double dx = xs[i] - mx, dy = ys[i] - my;
        mx += dx / (double)(i + 1);
        my += dy / (double)(i + 1);
        sxx += dx * (xs[i] - mx);
        sxy += dx * (ys[i] - my);
        syy += dy * (ys[i] - my);
    }
    free(xs); free(ys);
    if (sxx == 0.0 || syy == 0.0) return NAN;
    return sxy / sqrt(sxx * syy);
}

/* Least-squares fit y = slope*x + intercept with r^2. A fresh map holds
 * the three doubles; NULL (never returned as NAN-carrying doubles) when
 * the data is degenerate. */
LumeMap *lume_bi_linreg(const LumeList *x, const LumeList *y)
{
    int64_t nx, ny;
    double *xs = bi_num_copy(x, &nx), *ys = bi_num_copy(y, &ny);
    if (!xs || !ys || nx < 2 || nx != ny) { free(xs); free(ys); return NULL; }
    /* Joint Welford for sxx/sxy/syy (West form): slope and r2 inherit the
     * same large-offset stability as variance/covariance. */
    double mx = 0.0, my = 0.0, sxx = 0.0, sxy = 0.0, syy = 0.0;
    for (int64_t i = 0; i < nx; i++) {
        double dx = xs[i] - mx, dy = ys[i] - my;
        mx += dx / (double)(i + 1);
        my += dy / (double)(i + 1);
        sxx += dx * (xs[i] - mx);
        sxy += dx * (ys[i] - my);
        syy += dy * (ys[i] - my);
    }
    free(xs); free(ys);
    if (sxx == 0.0) return NULL;
    double slope = sxy / sxx;
    double intercept = my - slope * mx;
    double r2 = (syy == 0.0) ? (sxy == 0.0 ? 1.0 : NAN) : sxy * sxy / (sxx * syy);
    LumeMap *m = lume_map_new();
    lume_map_put_f(m, "slope", slope);
    lume_map_put_f(m, "intercept", intercept);
    lume_map_put_f(m, "r2", r2);
    return m;
}

/* Percentage change vs the previous element, in percent (100x, the way a
 * financial return column is usually shown): out[i] = 100*(x[i+1]-x[i])/x[i].
 * A zero previous element answers NAN for that step (division by zero is
 * undefined, not 0). Returns a fresh list; n<2 gives an empty list. */
LumeList *lume_bi_pct_change(const LumeList *l)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return out; }
    for (int64_t i = 1; i < n; i++) {
        double prev = xs[i - 1];
        double pc = prev == 0.0 ? NAN : 100.0 * (xs[i] - prev) / prev;
        lume_list_push_f(out, pc);
    }
    free(xs);
    return out;
}

/* ------------------------------------------------------------------ */
/* Bootstrap / resampling family (2026-10-30): percentile-method CIs and
 * the bootstrap standard error, all on the deterministic PCG32 stream.
 * One replicate = n iid uniform draws over [0,n) pick indices (plain u,
 * one rng_next per position — the same convention as rand_multinomial),
 * the chosen elements form the resampled series, and the requested
 * statistic is evaluated on it. The n_iter replicates are collected,
 * sorted, and the alpha/2 and 1-alpha/2 quantiles answer [lo, hi] with
 * the pandas linear interpolation (lume_bi_percentile's rule). Invalid
 * parameters answer an empty list natively (NAN for se_mean); the
 * interpreter twin in builtins_math.c mirrors every step so the three
 * legs stay byte-identical. */

static double bi_bs_mean(const double *xs, int64_t n)
{
    double s = 0.0;
    for (int64_t i = 0; i < n; i++) s += xs[i];
    return s / (double)n;
}

static double bi_bs_stddev(const double *xs, int64_t n)
{
    /* Welford sample stddev (n-1), identical to lume_bi_variance. */
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    return sqrt(m2 / (double)(n - 1));
}

static double bi_bs_median(double *xs, int64_t n)
{
    /* Sorts in place: xs is a freshly-resampled temporary array, safe to
     * mutate. Same rule as lume_bi_median. */
    qsort(xs, (size_t)n, sizeof(double), bi_quant_cmp_d);
    return (n % 2) ? xs[n / 2] : 0.5 * (xs[n / 2 - 1] + xs[n / 2]);
}

/* One bootstrap replicate: n iid uniform draws over [0,n). The plain u
 * is < 1 (top-24 bits), so u*n < n and idx stays in [0, n-1]. */
static double *bi_resample(const double *xs, int64_t n)
{
    double *r = (double *)malloc((size_t)n * sizeof(double));
    if (!r) return NULL;
    for (int64_t j = 0; j < n; j++) {
        int64_t idx = (int64_t)((double)(rng_next() >> 8) *
                                0.000000059604644775390625 * (double)n);
        r[j] = xs[idx];
    }
    return r;
}

/* Linear interpolation on an already-sorted array (the pandas default,
 * the same rule as lume_bi_percentile). m >= 1. */
static double bi_percentile_sorted(const double *v, int64_t m, double p100)
{
    double r = p100 / 100.0 * (double)(m - 1);
    int64_t lo = (int64_t)r;
    double frac = r - (double)lo;
    return lo + 1 < m ? v[lo] + frac * (v[lo + 1] - v[lo]) : v[lo];
}

/* Bootstrap confidence interval by the percentile method. which: 0 mean,
 * 1 median, 2 sample stddev. */
static LumeList *bi_bootstrap_ci(const LumeList *l, double n_iter, double alpha,
                                 int which)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || !isfinite(n_iter) || n_iter < 1.0 ||
        !isfinite(alpha) || alpha <= 0.0 || alpha >= 1.0) { free(xs); return out; }
    int64_t it = (int64_t)n_iter;
    double *vals = (double *)malloc((size_t)it * sizeof(double));
    if (!vals) { free(xs); return out; }
    for (int64_t r = 0; r < it; r++) {
        double *bs = bi_resample(xs, n);
        if (!bs) { free(vals); free(xs); return out; }
        vals[r] = (which == 1) ? bi_bs_median(bs, n)
                 : (which == 2) ? bi_bs_stddev(bs, n)
                                : bi_bs_mean(bs, n);
        free(bs);
    }
    free(xs);
    qsort(vals, (size_t)it, sizeof(double), bi_quant_cmp_d);
    double lo = bi_percentile_sorted(vals, it, 50.0 * alpha);
    double hi = bi_percentile_sorted(vals, it, 100.0 - 50.0 * alpha);
    free(vals);
    lume_list_push_f(out, lo);
    lume_list_push_f(out, hi);
    return out;
}

LumeList *lume_bi_bootstrap_mean_ci(const LumeList *l, double n_iter, double alpha)
{
    return bi_bootstrap_ci(l, n_iter, alpha, 0);
}

LumeList *lume_bi_bootstrap_median_ci(const LumeList *l, double n_iter, double alpha)
{
    return bi_bootstrap_ci(l, n_iter, alpha, 1);
}

LumeList *lume_bi_bootstrap_stddev_ci(const LumeList *l, double n_iter, double alpha)
{
    return bi_bootstrap_ci(l, n_iter, alpha, 2);
}

double lume_bi_bootstrap_se_mean(const LumeList *l, double n_iter)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || !isfinite(n_iter) || n_iter < 1.0) { free(xs); return NAN; }
    int64_t it = (int64_t)n_iter;
    double *vals = (double *)malloc((size_t)it * sizeof(double));
    if (!vals) { free(xs); return NAN; }
    for (int64_t r = 0; r < it; r++) {
        double *bs = bi_resample(xs, n);
        if (!bs) { free(vals); free(xs); return NAN; }
        vals[r] = bi_bs_mean(bs, n);
        free(bs);
    }
    free(xs);
    /* Bootstrap standard error = sample stddev (n-1) of the replicate
     * means, the Efron convention used by quant work. */
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < it; i++) {
        double d = vals[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (vals[i] - m);
    }
    free(vals);
    if (it < 2) return NAN;
    return sqrt(m2 / (double)(it - 1));
}

/* ---- portfolio / risk metrics (2026-10-31) ----
 * Four deterministic metrics over a return series (no RNG, so they are
 * pure functions of the list). value_at_risk answers the negative of the
 * level-quantile (pandas linear interpolation, lume_bi_percentile's rule)
 * — a positive loss figure; expected_shortfall answers the negative of
 * the mean of every observation at or below that quantile (the tail
 * conditional expectation); sharpe_ratio is (mean - rf) over the sample
 * stddev (n-1, lume_bi_stddev's Welford); sortino_ratio is (mean - rf)
 * over the downside deviation sqrt(sum(min(0, x-rf)^2)/n). Zero
 * volatility / zero downside / non-finite inputs answer NAN. The
 * interpreter twins in builtins_math.c mirror every step. */

double lume_bi_value_at_risk(const LumeList *l, double level)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 1 || !isfinite(level) || level <= 0.0 || level >= 1.0) {
        free(xs); return NAN;
    }
    qsort(xs, (size_t)n, sizeof(double), bi_quant_cmp_d);
    double q = bi_percentile_sorted(xs, n, level * 100.0);
    free(xs);
    return -q;
}

double lume_bi_expected_shortfall(const LumeList *l, double level)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 1 || !isfinite(level) || level <= 0.0 || level >= 1.0) {
        free(xs); return NAN;
    }
    qsort(xs, (size_t)n, sizeof(double), bi_quant_cmp_d);
    double q = bi_percentile_sorted(xs, n, level * 100.0);
    double s = 0.0;
    int64_t k = 0;
    while (k < n && xs[k] <= q) { s += xs[k]; k++; }
    free(xs);
    if (k < 1) return NAN;
    return -(s / (double)k);
}

double lume_bi_sharpe_ratio(const LumeList *l, double rf)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || !isfinite(rf)) { free(xs); return NAN; }
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    double sd = sqrt(m2 / (double)(n - 1));
    if (!(sd > 0.0) || !isfinite(m)) return NAN;
    return (m - rf) / sd;
}

double lume_bi_sortino_ratio(const LumeList *l, double rf)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || !isfinite(rf)) { free(xs); return NAN; }
    double m = 0.0, dd = 0.0;
    for (int64_t i = 0; i < n; i++) {
        m += xs[i];
        double d = xs[i] - rf;
        if (d < 0.0) dd += d * d;
    }
    free(xs);
    m /= (double)n;
    double ds = sqrt(dd / (double)n);
    if (!(ds > 0.0) || !isfinite(m)) return NAN;
    return (m - rf) / ds;
}

/* Rolling-window portfolio evaluation (2026-11-02, #51): apply the #48
 * metrics to every window of a return series and return the series of
 * per-window results — the backtesting shape (windowed combination
 * assessment called out after sim_portfolio). Contract: window in
 * [2, len]; the first window-1 slots answer NAN (rolling preamble); each
 * window reuses the exact #48 formula, so zero-spread windows answer NAN
 * (a data property, not an error). Invalid window / non-finite rf /
 * level outside (0,1) answers an empty list (the interpreter errors). */
LumeList *lume_bi_rolling_sharpe(const LumeList *l, int64_t window, double rf)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || window < 2 || window > n || !isfinite(rf)) {
        free(xs); return lume_list_new();
    }
    LumeList *out = lume_list_new();
    for (int64_t i = 0; i < n; i++) {
        if (i < window - 1) { lume_list_push_f(out, NAN); continue; }
        double m = 0.0, m2 = 0.0;
        int64_t k = 0;
        for (int64_t j = i - window + 1; j <= i; j++, k++) {
            double d = xs[j] - m;
            m += d / (double)(k + 1);
            m2 += d * (xs[j] - m);
        }
        double sd = sqrt(m2 / (double)(window - 1));
        if (!(sd > 0.0) || !isfinite(m)) lume_list_push_f(out, NAN);
        else lume_list_push_f(out, (m - rf) / sd);
    }
    free(xs);
    return out;
}

LumeList *lume_bi_rolling_sortino(const LumeList *l, int64_t window, double rf)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || window < 2 || window > n || !isfinite(rf)) {
        free(xs); return lume_list_new();
    }
    LumeList *out = lume_list_new();
    for (int64_t i = 0; i < n; i++) {
        if (i < window - 1) { lume_list_push_f(out, NAN); continue; }
        double m = 0.0, dd = 0.0;
        for (int64_t j = i - window + 1; j <= i; j++) {
            m += xs[j];
            double d = xs[j] - rf;
            if (d < 0.0) dd += d * d;
        }
        m /= (double)window;
        double ds = sqrt(dd / (double)window);
        if (!(ds > 0.0) || !isfinite(m)) lume_list_push_f(out, NAN);
        else lume_list_push_f(out, (m - rf) / ds);
    }
    free(xs);
    return out;
}

LumeList *lume_bi_rolling_var(const LumeList *l, int64_t window, double level)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || window < 2 || window > n ||
        !isfinite(level) || level <= 0.0 || level >= 1.0) {
        free(xs); return lume_list_new();
    }
    double *win = (double *)malloc((size_t)window * sizeof(double));
    LumeList *out = lume_list_new();
    for (int64_t i = 0; i < n; i++) {
        if (i < window - 1) { lume_list_push_f(out, NAN); continue; }
        for (int64_t j = 0; j < window; j++) win[j] = xs[i - window + 1 + j];
        qsort(win, (size_t)window, sizeof(double), bi_quant_cmp_d);
        double q = bi_percentile_sorted(win, window, level * 100.0);
        lume_list_push_f(out, -q);
    }
    free(win);
    free(xs);
    return out;
}

LumeList *lume_bi_rolling_cvar(const LumeList *l, int64_t window, double level)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || window < 2 || window > n ||
        !isfinite(level) || level <= 0.0 || level >= 1.0) {
        free(xs); return lume_list_new();
    }
    double *win = (double *)malloc((size_t)window * sizeof(double));
    LumeList *out = lume_list_new();
    for (int64_t i = 0; i < n; i++) {
        if (i < window - 1) { lume_list_push_f(out, NAN); continue; }
        for (int64_t j = 0; j < window; j++) win[j] = xs[i - window + 1 + j];
        qsort(win, (size_t)window, sizeof(double), bi_quant_cmp_d);
        double q = bi_percentile_sorted(win, window, level * 100.0);
        double s = 0.0; int64_t k = 0;
        while (k < window && win[k] <= q) { s += win[k]; k++; }
        if (k < 1) lume_list_push_f(out, NAN);
        else lume_list_push_f(out, -(s / (double)k));
    }
    free(win);
    free(xs);
    return out;
}

/* ---- technical indicators (2026-11-02, #52) — the signal layer on the
 * #33 rolling / #48 risk family. Deterministic (no RNG). */

/* rsi(prices, window): Wilder's Relative Strength Index. Needs window+1
 * prices — the first window rows answer NAN (w deltas feed the first RSI
 * at row w); after the initial simple average, gains/losses smooth with
 * Wilder's alpha = 1/w. avgLoss == 0 answers 100 (no losing periods); an
 * all-flat series answers 50 (neutral). Invalid window answers an empty
 * list (the interpreter errors). */
LumeList *lume_bi_rsi(const LumeList *l, int64_t window)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || window < 1 || window > n - 1) {
        free(xs); return lume_list_new();
    }
    LumeList *out = lume_list_new();
    double avg_gain = 0.0, avg_loss = 0.0;
    for (int64_t i = 0; i < n; i++) {
        if (i < window) { lume_list_push_f(out, NAN); continue; }
        double ch = xs[i] - xs[i - 1];
        double gain = ch > 0.0 ? ch : 0.0;
        double loss = ch < 0.0 ? -ch : 0.0;
        if (i == window) {
            double sg = 0.0, sl = 0.0;
            for (int64_t j = 1; j <= window; j++) {
                double d = xs[j] - xs[j - 1];
                if (d > 0.0) sg += d; else sl += -d;
            }
            avg_gain = sg / (double)window;
            avg_loss = sl / (double)window;
        } else {
            avg_gain = (avg_gain * (window - 1) + gain) / (double)window;
            avg_loss = (avg_loss * (window - 1) + loss) / (double)window;
        }
        if (!(avg_loss > 0.0)) {
            lume_list_push_f(out, avg_gain > 0.0 ? 100.0 : 50.0);
        } else {
            lume_list_push_f(out, 100.0 - 100.0 / (1.0 + avg_gain / avg_loss));
        }
    }
    free(xs);
    return out;
}

/* Shared EMA pass used by macd (and reusable): returns a fresh float list
 * with alpha = 2/(n+1), seeded at row 0 (no leading NANs — the same
 * recurrence as ewma). */
static LumeList *bi_ema(const LumeList *l, int64_t period)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 1 || period < 1) { free(xs); return NULL; }
    double a = 2.0 / (double)(period + 1);
    LumeList *out = lume_list_new();
    double e = xs[0];
    lume_list_push_f(out, e);
    for (int64_t i = 1; i < n; i++) {
        e = a * xs[i] + (1.0 - a) * e;
        lume_list_push_f(out, e);
    }
    free(xs);
    return out;
}

/* macd(prices, fast, slow, signal) -> {macd, signal, hist}: the MACD line
 * is EMA(fast) - EMA(slow); the signal line is EMA(signal) over the MACD
 * line; hist = macd - signal. All three columns are full-length float
 * lists (EMA starts at row 0). periods >= 1; a NULL answer means an
 * invalid period / list (the interpreter errors). */
LumeMap *lume_bi_macd(const LumeList *l, int64_t fast, int64_t slow, int64_t signal)
{
    if (!l || l->len < 1 || fast < 1 || slow < 1 || signal < 1) return NULL;
    LumeList *ef = bi_ema(l, fast);
    if (!ef) return NULL;
    LumeList *es = bi_ema(l, slow);
    if (!es) return NULL;
    LumeList *macd = lume_list_new();
    int64_t n = l->len;
    for (int64_t i = 0; i < n; i++) {
        double m = lume_list_at_f(ef, i) - lume_list_at_f(es, i);
        lume_list_push_f(macd, m);
    }
    /* signal over the macd line */
    int64_t sgn = 0; double *ms = bi_num_copy(macd, &sgn);
    if (!ms) { return NULL; }
    double a = 2.0 / (double)(signal + 1);
    LumeList *sig = lume_list_new();
    double e = ms[0];
    lume_list_push_f(sig, e);
    for (int64_t i = 1; i < sgn; i++) {
        e = a * ms[i] + (1.0 - a) * e;
        lume_list_push_f(sig, e);
    }
    free(ms);
    LumeList *hist = lume_list_new();
    for (int64_t i = 0; i < n; i++) {
        lume_list_push_f(hist, lume_list_at_f(macd, i) - lume_list_at_f(sig, i));
    }
    LumeMap *m = lume_map_new();
    lume_map_put_obj(m, "macd", macd);
    lume_map_put_obj(m, "signal", sig);
    lume_map_put_obj(m, "hist", hist);
    return m;
}

/* bollinger(prices, window, k) -> {mid, upper, lower}: mid is the rolling
 * mean, upper/lower = mid ± k * rolling stddev — the same window-1 leading
 * NANs as rolling_mean/stddev; zero-spread windows collapse the band to
 * mid (legal, not NAN). Invalid window / k answers NULL. */
LumeMap *lume_bi_bollinger(const LumeList *l, int64_t window, double k)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || window < 2 || window > n || !isfinite(k)) {
        free(xs); return NULL;
    }
    LumeList *mid = lume_list_new();
    LumeList *up = lume_list_new();
    LumeList *lo = lume_list_new();
    for (int64_t i = 0; i < n; i++) {
        if (i < window - 1) {
            lume_list_push_f(mid, NAN);
            lume_list_push_f(up, NAN);
            lume_list_push_f(lo, NAN);
            continue;
        }
        double m = 0.0, m2 = 0.0;
        int64_t kk = 0;
        for (int64_t j = i - window + 1; j <= i; j++, kk++) {
            double d = xs[j] - m;
            m += d / (double)(kk + 1);
            m2 += d * (xs[j] - m);
        }
        /* Welford's m has converged to the window mean at loop end. */
        double sd = sqrt(m2 / (double)(window - 1));
        lume_list_push_f(mid, m);
        lume_list_push_f(up, m + k * sd);
        lume_list_push_f(lo, m - k * sd);
    }
    free(xs);
    LumeMap *map = lume_map_new();
    lume_map_put_obj(map, "mid", mid);
    lume_map_put_obj(map, "upper", up);
    lume_map_put_obj(map, "lower", lo);
    return map;
}

/* Max drawdown of a price series, as a positive percentage: the largest
 * peak-to-trough drop, 0 for a monotonically rising series, NAN for n<2. */
double lume_bi_max_drawdown(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double peak = xs[0], mdd = 0.0;
    for (int64_t i = 1; i < n; i++) {
        if (xs[i] > peak) peak = xs[i];
        double dd = peak > 0.0 ? 100.0 * (peak - xs[i]) / peak : 0.0;
        if (dd > mdd) mdd = dd;
    }
    free(xs);
    return mdd;
}

/* CAPM-style attribution against a benchmark: beta = cov(r,b)/var(b)
 * (sample, joint-Welford recurrence twin of lume_bi_covariance) and
 * alpha = mean_r - rf - beta*(mean_b - rf), per-period (no annualization,
 * matching sharpe_ratio/sortino_ratio). A zero-variance benchmark answers
 * NAN for both fields — a data property, mirroring the #48 zero-spread
 * rule, not an error. A fresh map holds {alpha, beta}; NULL when the shape
 * is invalid (unequal lengths, n<2, non-finite rf), following linreg. */
LumeMap *lume_bi_alpha_beta(const LumeList *r, const LumeList *b, double rf)
{
    int64_t nr, nb;
    double *rs = bi_num_copy(r, &nr), *bs = bi_num_copy(b, &nb);
    if (!rs || !bs || nr < 2 || nr != nb || !isfinite(rf)) {
        free(rs); free(bs); return NULL;
    }
    double mr = 0.0, mb = 0.0, sxx = 0.0, sxy = 0.0;
    for (int64_t i = 0; i < nr; i++) {
        double dr = rs[i] - mr, db = bs[i] - mb;
        mr += dr / (double)(i + 1);
        mb += db / (double)(i + 1);
        sxx += db * (bs[i] - mb);
        sxy += dr * (bs[i] - mb);
    }
    free(rs); free(bs);
    double beta = NAN, alpha = NAN;
    if (sxx != 0.0) {
        beta = sxy / sxx;
        alpha = (mr - rf) - beta * (mb - rf);
    }
    LumeMap *m = lume_map_new();
    lume_map_put_f(m, "alpha", alpha);
    lume_map_put_f(m, "beta", beta);
    return m;
}

/* Information ratio vs a benchmark: (mean_r - mean_b)/std(r-b), sample
 * stddev (n-1, Welford — the #48 sharpe_ratio twin). A zero tracking
 * error answers NAN (data property). NAN for unequal lengths or n<2. */
double lume_bi_information_ratio(const LumeList *r, const LumeList *b)
{
    int64_t nr, nb;
    double *rs = bi_num_copy(r, &nr), *bs = bi_num_copy(b, &nb);
    if (!rs || !bs || nr < 2 || nr != nb) { free(rs); free(bs); return NAN; }
    double md = 0.0, sd = 0.0;
    for (int64_t i = 0; i < nr; i++) {
        double d = (rs[i] - bs[i]) - md;
        md += d / (double)(i + 1);
        sd += d * ((rs[i] - bs[i]) - md);
    }
    double mean_diff = md;
    double std_diff = sqrt(sd / (double)(nr - 1));
    free(rs); free(bs);
    if (std_diff == 0.0) return NAN;
    return mean_diff / std_diff;
}

/* Calmar-style payoff ratio on a price path: mean of pct_change (per
 * period, in percent units matching pct_change) divided by max_drawdown
 * (already a positive percentage). A zero drawdown (monotonic rise)
 * answers NAN (data property). NAN for n<2. */
double lume_bi_calmar_ratio(const LumeList *p)
{
    int64_t n; double *xs = bi_num_copy(p, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double m = 0.0;
    for (int64_t i = 1; i < n; i++) {
        if (xs[i - 1] == 0.0) { free(xs); return NAN; }
        m += 100.0 * (xs[i] - xs[i - 1]) / xs[i - 1];
    }
    m /= (double)(n - 1);
    double mdd = 0.0, peak = xs[0];
    for (int64_t i = 1; i < n; i++) {
        if (xs[i] > peak) peak = xs[i];
        double dd = peak > 0.0 ? 100.0 * (peak - xs[i]) / peak : 0.0;
        if (dd > mdd) mdd = dd;
    }
    free(xs);
    if (mdd == 0.0) return NAN;
    return m / mdd;
}

/* Autocorrelation at a lag: ACF(lag) = cov(x[0..n-lag], x[lag..n]) /
 * var(x[0..n-lag]), both sample (n-lag-1 denominator via the shared
 * joint-Welford) over the same aligned segment — the cleanest
 * reproducible lag-k dependence measure (a white-noise / strategy
 * residual check). Needs lag in [1, n-2]; zero variance answers NAN. */
double lume_bi_autocorrelation(const LumeList *l, int64_t lag)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 3 || lag < 1 || lag > n - 2) { free(xs); return NAN; }
    int64_t m = n - lag;
    double m1 = 0.0, m2 = 0.0, sxx = 0.0, sxy = 0.0;
    for (int64_t i = 0; i < m; i++) {
        double a = xs[i], b = xs[i + lag];
        double da = a - m1, db = b - m2;
        m1 += da / (double)(i + 1);
        m2 += db / (double)(i + 1);
        sxx += da * (a - m1);
        sxy += da * (b - m2);
    }
    free(xs);
    if (sxx == 0.0) return NAN;
    return sxy / sxx;
}

/* Treynor ratio: (mean_r - rf)/beta where beta is the alpha_beta beta
 * (joint-Welford cov/var). The reward per unit of systematic risk, the
 * benchmark-aware companion of sharpe_ratio. Zero-variance benchmark
 * answers NAN (data property, #48 rule). */
double lume_bi_treynor_ratio(const LumeList *r, const LumeList *b, double rf)
{
    int64_t nr, nb;
    double *rs = bi_num_copy(r, &nr), *bs = bi_num_copy(b, &nb);
    if (!rs || !bs || nr < 2 || nr != nb || !isfinite(rf)) {
        free(rs); free(bs); return NAN;
    }
    double mr = 0.0, mb = 0.0, sxx = 0.0, sxy = 0.0;
    for (int64_t i = 0; i < nr; i++) {
        double dr = rs[i] - mr, db = bs[i] - mb;
        mr += dr / (double)(i + 1);
        mb += db / (double)(i + 1);
        sxx += db * (bs[i] - mb);
        sxy += dr * (bs[i] - mb);
    }
    free(rs); free(bs);
    if (sxx == 0.0) return NAN;
    double beta = sxy / sxx;
    if (beta == 0.0) return NAN;
    return (mr - rf) / beta;
}

/* Omega ratio at a threshold: mean(max(x-t,0))/mean(max(t-x,0)), the
 * full-distribution gain/loss ratio (Sharpe only sees mean and
 * variance). A zero loss-side answer NAN (data property). */
double lume_bi_omega_ratio(const LumeList *l, double t)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || !isfinite(t)) { free(xs); return NAN; }
    double g = 0.0, lo = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - t;
        if (d > 0.0) g += d; else lo += -d;
    }
    free(xs);
    if (lo == 0.0) return NAN;
    return g / lo;
}

/* Annualization & return families (#56). sqrt(252) is the standard
 * daily->yearly scale. Geometric annualization from strictly positive
 * prices (end/start ^ (1/(n-1)) - 1); a non-positive price answers NAN. */
static const double BI_ANNUAL_SCALE = 15.874507866387544; /* sqrt(252) */

double lume_bi_annualized_return(const LumeList *p)
{
    int64_t n; double *xs = bi_num_copy(p, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    for (int64_t i = 0; i < n; i++) {
        if (!(xs[i] > 0.0)) { free(xs); return NAN; }
    }
    double r = pow(xs[n - 1] / xs[0], 1.0 / (double)(n - 1)) - 1.0;
    free(xs);
    return r;
}

double lume_bi_annualized_volatility(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    if (!isfinite(m2)) return NAN;
    return sqrt(m2 / (double)(n - 1)) * BI_ANNUAL_SCALE;
}

double lume_bi_sharpe_annualized(const LumeList *l, double rf)
{
    double s = lume_bi_sharpe_ratio(l, rf);
    return s == s ? s * BI_ANNUAL_SCALE : NAN;
}

double lume_bi_cumulative_return(const LumeList *p)
{
    int64_t n; double *xs = bi_num_copy(p, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    if (!(xs[0] > 0.0) || !(xs[n - 1] > 0.0)) { free(xs); return NAN; }
    double r = xs[n - 1] / xs[0] - 1.0;
    free(xs);
    return r;
}

/* Volatility & risk derivatives (#57). Semivariance and downside
 * deviation are the mean-based lower-part moments that Sortino's
 * denominator came from; param_var is the normal-model VaR (same
 * positive-loss convention as #48); kelly_fraction is the continuous
 * Kelly bet mu/sigma^2. */
double lume_bi_semivariance(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double m = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
    }
    double sv = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        if (d < 0.0) sv += d * d;
    }
    free(xs);
    return sv / (double)n;
}

double lume_bi_downside_deviation(const LumeList *l, double t)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || !isfinite(t)) { free(xs); return NAN; }
    double dd = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - t;
        if (d < 0.0) dd += d * d;
    }
    free(xs);
    return sqrt(dd / (double)n);
}

double lume_bi_param_var(const LumeList *l, double level)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2 || !(level > 0.0) || !(level < 1.0)) { free(xs); return NAN; }
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    double sd = sqrt(m2 / (double)(n - 1));
    double z = lume_bi_norminv(level);
    return -(m + z * sd);
}

double lume_bi_kelly_fraction(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double m = 0.0, m2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        m += d / (double)(i + 1);
        m2 += d * (xs[i] - m);
    }
    free(xs);
    double var = m2 / (double)(n - 1);
    if (!(var > 0.0)) return NAN;
    return m / var;
}

/* Trading statistics (#58): the backtest-quality layer — profit factor
 * (gross wins / |gross losses|), win rate, average win / loss and the
 * longest consecutive-loss run. Zero-loss-side properties answer NAN,
 * a no-loss streak answers 0. */
double lume_bi_profit_factor(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double w = 0.0, lo = 0.0;
    for (int64_t i = 0; i < n; i++) {
        if (xs[i] > 0.0) w += xs[i]; else lo += -xs[i];
    }
    free(xs);
    if (lo == 0.0) return NAN;
    return w / lo;
}

double lume_bi_win_rate(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    int64_t w = 0;
    for (int64_t i = 0; i < n; i++) {
        if (xs[i] > 0.0) w++;
    }
    free(xs);
    return (double)w / (double)n;
}

double lume_bi_avg_win(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double w = 0.0; int64_t c = 0;
    for (int64_t i = 0; i < n; i++) {
        if (xs[i] > 0.0) { w += xs[i]; c++; }
    }
    free(xs);
    if (c == 0) return NAN;
    return w / (double)c;
}

double lume_bi_avg_loss(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    double lo = 0.0; int64_t c = 0;
    for (int64_t i = 0; i < n; i++) {
        if (xs[i] < 0.0) { lo += xs[i]; c++; }
    }
    free(xs);
    if (c == 0) return NAN;
    return lo / (double)c;
}

double lume_bi_max_consecutive_losses(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 2) { free(xs); return NAN; }
    int64_t run = 0, best = 0;
    for (int64_t i = 0; i < n; i++) {
        if (xs[i] < 0.0) { run++; if (run > best) best = run; }
        else run = 0;
    }
    free(xs);
    return (double)best;
}

/* Average ranks (1-based, ties share the mean of their rank range) over
 * a double copy — the monotonicity / IC primitive. A fresh float list;
 * empty for n < 1. */
LumeList *lume_bi_rank(const LumeList *l)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 1) { free(xs); return out; }
    double *sorted = malloc((size_t)n * sizeof(double));
    if (!sorted) { free(xs); return out; }
    memcpy(sorted, xs, (size_t)n * sizeof(double));
    qsort(sorted, (size_t)n, sizeof(double), bi_quant_cmp_d);
    for (int64_t i = 0; i < n; i++) {
        /* find the first/last index of xs[i] in the sorted copy */
        int64_t lo = 0, hi = n - 1, first = -1, last = -1;
        while (lo <= hi) {
            int64_t mid = lo + (hi - lo) / 2;
            if (sorted[mid] < xs[i]) lo = mid + 1;
            else { first = mid; hi = mid - 1; }
        }
        lo = 0; hi = n - 1;
        while (lo <= hi) {
            int64_t mid = lo + (hi - lo) / 2;
            if (sorted[mid] > xs[i]) hi = mid - 1;
            else { last = mid; lo = mid + 1; }
        }
        double r = (first >= 0 && last >= first)
                       ? ((double)(first + 1) + (double)(last + 1)) / 2.0
                       : NAN;
        lume_list_push_f(out, r);
    }
    free(sorted); free(xs);
    return out;
}

/* Shared spearman body: ranks both series (average ties) then runs the
 * joint-Welford Pearson on the rank pairs; a constant side answers NAN. */
static double spearman_pairs(const double *xs, const double *ys, int64_t n)
{
    double *sx = malloc((size_t)n * sizeof(double));
    double *sy = malloc((size_t)n * sizeof(double));
    if (!sx || !sy) { free(sx); free(sy); return NAN; }
    double *ox = malloc((size_t)n * sizeof(double));
    double *oy = malloc((size_t)n * sizeof(double));
    if (!ox || !oy) { free(sx); free(sy); free(ox); free(oy); return NAN; }
    for (int64_t i = 0; i < n; i++) { sx[i] = xs[i]; sy[i] = ys[i]; }
    qsort(sx, (size_t)n, sizeof(double), bi_quant_cmp_d);
    qsort(sy, (size_t)n, sizeof(double), bi_quant_cmp_d);
    for (int64_t i = 0; i < n; i++) {
        int64_t lo = 0, hi = n - 1, first = -1, last = -1;
        while (lo <= hi) {
            int64_t mid = lo + (hi - lo) / 2;
            if (sx[mid] < xs[i]) lo = mid + 1;
            else { first = mid; hi = mid - 1; }
        }
        lo = 0; hi = n - 1;
        while (lo <= hi) {
            int64_t mid = lo + (hi - lo) / 2;
            if (sx[mid] > xs[i]) hi = mid - 1;
            else { last = mid; lo = mid + 1; }
        }
        ox[i] = ((double)(first + 1) + (double)(last + 1)) / 2.0;
        lo = 0; hi = n - 1; first = -1; last = -1;
        while (lo <= hi) {
            int64_t mid = lo + (hi - lo) / 2;
            if (sy[mid] < ys[i]) lo = mid + 1;
            else { first = mid; hi = mid - 1; }
        }
        lo = 0; hi = n - 1;
        while (lo <= hi) {
            int64_t mid = lo + (hi - lo) / 2;
            if (sy[mid] > ys[i]) hi = mid - 1;
            else { last = mid; lo = mid + 1; }
        }
        oy[i] = ((double)(first + 1) + (double)(last + 1)) / 2.0;
    }
    free(sx); free(sy);
    double mx = 0.0, my = 0.0, sxx = 0.0, sxy = 0.0, syy = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double dx = ox[i] - mx, dy = oy[i] - my;
        mx += dx / (double)(i + 1);
        my += dy / (double)(i + 1);
        sxx += dx * (ox[i] - mx);
        sxy += dx * (oy[i] - my);
        syy += dy * (oy[i] - my);
    }
    free(ox); free(oy);
    if (sxx == 0.0 || syy == 0.0) return NAN;
    return sxy / sqrt(sxx * syy);
}

double lume_bi_spearman(const LumeList *x, const LumeList *y)
{
    int64_t nx, ny;
    double *xs = bi_num_copy(x, &nx), *ys = bi_num_copy(y, &ny);
    if (!xs || !ys || nx < 2 || nx != ny) { free(xs); free(ys); return NAN; }
    double r = spearman_pairs(xs, ys, nx);
    free(xs); free(ys);
    return r;
}

/* Information coefficient: the rank correlation between a signal and the
 * forward returns lagged by k periods — spearman over the aligned
 * segment (signal[0..n-lag], returns[lag..n]). NAN for lag outside
 * [1, n-2] (an aligned segment shorter than 2). */
double lume_bi_ic(const LumeList *sig, const LumeList *ret, int64_t lag)
{
    int64_t ns, nr;
    double *ss = bi_num_copy(sig, &ns), *rs = bi_num_copy(ret, &nr);
    if (!ss || !rs || ns < 3 || ns != nr || lag < 1 || lag > ns - 2) {
        free(ss); free(rs); return NAN;
    }
    int64_t m = ns - lag;
    double *sa = malloc((size_t)m * sizeof(double));
    double *ra = malloc((size_t)m * sizeof(double));
    if (!sa || !ra) { free(ss); free(rs); free(sa); free(ra); return NAN; }
    for (int64_t i = 0; i < m; i++) { sa[i] = ss[i]; ra[i] = rs[i + lag]; }
    free(ss); free(rs);
    double r = spearman_pairs(sa, ra, m);
    free(sa); free(ra);
    return r;
}

/* int -> i64 for the native text emitter (float window / alpha arguments
 * must truncate before the runtime call; the LLVM leg uses fptosi). */
int64_t lume_bi_ftoi(double v) { return (int64_t)v; }

/* Sample skewness (adjusted Fisher-Pearson, the pandas / Python
 * statistics.skew default): g1 = T1/(T2*sqrt(T2)) * n/((n-1)(n-2)) with
 * T1 = sum((x-m)^3), T2 = sum((x-m)^2). NAN for n<3 or a zero spread. */
double lume_bi_skew(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 3) { free(xs); return NAN; }
    double m = 0.0;
    for (int64_t i = 0; i < n; i++) m += xs[i];
    m /= (double)n;
    double t1 = 0.0, t2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        t1 += d * d * d;
        t2 += d * d;
    }
    free(xs);
    if (t2 == 0.0) return NAN;
    double g = t1 / (t2 * sqrt(t2));
    return g * (double)n / ((double)(n - 1) * (double)(n - 2));
}

/* Sample excess kurtosis (Python statistics.kurtosis / pandas kurt
 * default): n(n+1)*T1/((n-1)(n-2)(n-3)*T2^2) - 3(n-1)^2/((n-2)(n-3)),
 * T1 = sum((x-m)^4), T2 = sum((x-m)^2). NAN for n<4 or a zero spread. */
double lume_bi_kurtosis(const LumeList *l)
{
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || n < 4) { free(xs); return NAN; }
    double m = 0.0;
    for (int64_t i = 0; i < n; i++) m += xs[i];
    m /= (double)n;
    double t1 = 0.0, t2 = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double d = xs[i] - m;
        double d2 = d * d;
        t1 += d2 * d2;
        t2 += d2;
    }
    free(xs);
    if (t2 == 0.0) return NAN;
    return (double)n * ((double)n + 1.0) * t1
               / ((double)(n - 1) * (double)(n - 2) * (double)(n - 3) * t2 * t2)
           - 3.0 * (double)(n - 1) * (double)(n - 1)
               / ((double)(n - 2) * (double)(n - 3));
}

/* Rolling window mean: a fresh list of the same length; positions whose
 * window is not yet full (i < w-1) answer NAN, the rest the arithmetic
 * mean of xs[i-w+1..i]. A window < 1 gives an empty list (the
 * interpreter reports an error instead). */
LumeList *lume_bi_rolling_mean(const LumeList *l, int64_t w)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || w < 1) { free(xs); return out; }
    double s = 0.0;
    for (int64_t i = 0; i < n; i++) {
        s += xs[i];
        if (i >= w) s -= xs[i - w];
        lume_list_push_f(out, i + 1 >= w ? s / (double)w : NAN);
    }
    free(xs);
    return out;
}

/* Rolling window sample standard deviation: like rolling_mean but the
 * window's sample stddev (n-1 denominator, matching variance()). Windows
 * smaller than 2 (including w==1) answer NAN; w<1 gives an empty list. */
LumeList *lume_bi_rolling_stddev(const LumeList *l, int64_t w)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || w < 1) { free(xs); return out; }
    for (int64_t i = 0; i < n; i++) {
        if (i + 1 < w || w < 2) { lume_list_push_f(out, NAN); continue; }
        int64_t lo = i + 1 - w;
        double m = 0.0;
        for (int64_t j = lo; j <= i; j++) m += xs[j];
        m /= (double)w;
        double s = 0.0;
        for (int64_t j = lo; j <= i; j++) { double d = xs[j] - m; s += d * d; }
        lume_list_push_f(out, sqrt(s / (double)(w - 1)));
    }
    free(xs);
    return out;
}

/* Exponentially weighted moving average: out[0] = x[0],
 * out[i] = alpha*x[i] + (1-alpha)*out[i-1]. alpha in (0,1] (1 keeps the
 * series, 0 would freeze at the first element and is rejected); an
 * out-of-range alpha gives an empty list (interpreter reports an error). */
LumeList *lume_bi_ewma(const LumeList *l, double alpha)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || alpha <= 0.0 || alpha > 1.0) { free(xs); return out; }
    if (n > 0) {
        double e = xs[0];
        lume_list_push_f(out, e);
        for (int64_t i = 1; i < n; i++) {
            e = alpha * xs[i] + (1.0 - alpha) * e;
            lume_list_push_f(out, e);
        }
    }
    free(xs);
    return out;
}

/* Technical-indicator sequences (#54): native mirrors of the interpreter
 * native_* in builtins_math_quant.inc. Same windows / leading-NAN / EMA
 * seeding so every leg prints byte-identically. rolling_max / rolling_min are
 * the trailing-window extrema KDJ / Williams %R / ATR build from; kdj answers
 * a {rsv,k,d,j} map, williams_r / atr a float list, obv the on-balance volume
 * line (two-list input). */
LumeList *lume_bi_rolling_max(const LumeList *l, int64_t w)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || w < 1) { free(xs); return out; }
    for (int64_t i = 0; i < n; i++) {
        if (i + 1 < w) { lume_list_push_f(out, NAN); continue; }
        double m = xs[i + 1 - w];
        for (int64_t j = i + 2 - w; j <= i; j++) if (xs[j] > m) m = xs[j];
        lume_list_push_f(out, m);
    }
    free(xs);
    return out;
}

LumeList *lume_bi_rolling_min(const LumeList *l, int64_t w)
{
    LumeList *out = lume_list_new();
    int64_t n; double *xs = bi_num_copy(l, &n);
    if (!xs || w < 1) { free(xs); return out; }
    for (int64_t i = 0; i < n; i++) {
        if (i + 1 < w) { lume_list_push_f(out, NAN); continue; }
        double m = xs[i + 1 - w];
        for (int64_t j = i + 2 - w; j <= i; j++) if (xs[j] < m) m = xs[j];
        lume_list_push_f(out, m);
    }
    free(xs);
    return out;
}

LumeMap *lume_bi_kdj(const LumeList *h, const LumeList *lo,
                     const LumeList *c, int64_t w)
{
    int64_t nh, nl, nc;
    double *hx = bi_num_copy(h, &nh), *lx = bi_num_copy(lo, &nl),
           *cx = bi_num_copy(c, &nc);
    if (!hx || !lx || !cx || nh != nl || nh != nc || nh < 2 || w < 2) {
        free(hx); free(lx); free(cx); return NULL;
    }
    int64_t n = nh;
    double *rsv = malloc((size_t)n * sizeof(double));
    double *k = malloc((size_t)n * sizeof(double));
    double *d = malloc((size_t)n * sizeof(double));
    double *j = malloc((size_t)n * sizeof(double));
    if (!rsv || !k || !d || !j) {
        free(hx); free(lx); free(cx);
        free(rsv); free(k); free(d); free(j); return NULL;
    }
    double alpha = 1.0 / 3.0;
    for (int64_t i = 0; i < n; i++) {
        if (i + 1 < w) {
            rsv[i] = k[i] = d[i] = j[i] = NAN;
            continue;
        }
        int64_t s = i + 1 - w;
        double hi = hx[s], lo2 = lx[s];
        for (int64_t p = s + 1; p <= i; p++) {
            if (hx[p] > hi) hi = hx[p];
            if (lx[p] < lo2) lo2 = lx[p];
        }
        double den = hi - lo2;
        rsv[i] = (den == 0.0) ? 50.0 : (cx[i] - lo2) / den * 100.0;
    }
    int64_t seed = (w - 1 < n) ? (w - 1) : -1;
    double ek = 0.0, ed = 0.0;
    for (int64_t i = 0; i < n; i++) {
        if (i < seed || rsv[i] != rsv[i]) { k[i] = d[i] = NAN; continue; }
        ek = (i == seed) ? rsv[i] : alpha * rsv[i] + (1.0 - alpha) * ek;
        ed = (i == seed) ? ek : alpha * ek + (1.0 - alpha) * ed;
        k[i] = ek; d[i] = ed; j[i] = 3.0 * ek - 2.0 * ed;
    }
    LumeMap *m = lume_map_new();
    LumeList *lr = lume_list_new(), *lk = lume_list_new();
    LumeList *ld = lume_list_new(), *lj = lume_list_new();
    for (int64_t i = 0; i < n; i++) {
        lume_list_push_f(lr, rsv[i]);
        lume_list_push_f(lk, k[i]);
        lume_list_push_f(ld, d[i]);
        lume_list_push_f(lj, j[i]);
    }
    lume_map_put_obj(m, "rsv", lr);
    lume_map_put_obj(m, "k", lk);
    lume_map_put_obj(m, "d", ld);
    lume_map_put_obj(m, "j", lj);
    free(hx); free(lx); free(cx);
    free(rsv); free(k); free(d); free(j);
    return m;
}

LumeList *lume_bi_williams_r(const LumeList *h, const LumeList *lo,
                             const LumeList *c, int64_t w)
{
    LumeList *out = lume_list_new();
    int64_t nh, nl, nc;
    double *hx = bi_num_copy(h, &nh), *lx = bi_num_copy(lo, &nl),
           *cx = bi_num_copy(c, &nc);
    if (!hx || !lx || !cx || nh != nl || nh != nc || nh < 2 || w < 2) {
        free(hx); free(lx); free(cx); return out;
    }
    int64_t n = nh;
    for (int64_t i = 0; i < n; i++) {
        if (i + 1 < w) { lume_list_push_f(out, NAN); continue; }
        int64_t s = i + 1 - w;
        double hi = hx[s], lo2 = lx[s];
        for (int64_t p = s + 1; p <= i; p++) {
            if (hx[p] > hi) hi = hx[p];
            if (lx[p] < lo2) lo2 = lx[p];
        }
        double den = hi - lo2;
        double v = (den == 0.0) ? 0.0 : (hi - cx[i]) / den * -100.0;
        lume_list_push_f(out, v);
    }
    free(hx); free(lx); free(cx);
    return out;
}

LumeList *lume_bi_atr(const LumeList *h, const LumeList *lo,
                      const LumeList *c, int64_t w)
{
    LumeList *out = lume_list_new();
    int64_t nh, nl, nc;
    double *hx = bi_num_copy(h, &nh), *lx = bi_num_copy(lo, &nl),
           *cx = bi_num_copy(c, &nc);
    if (!hx || !lx || !cx || nh != nl || nh != nc || nh < 2 || w < 1) {
        free(hx); free(lx); free(cx); return out;
    }
    int64_t n = nh;
    double *tr = malloc((size_t)n * sizeof(double));
    if (!tr) { free(hx); free(lx); free(cx); return out; }
    for (int64_t i = 0; i < n; i++) {
        double t = hx[i] - lx[i];
        if (i > 0) {
            double t2 = hx[i] - cx[i - 1]; if (t2 < 0) t2 = -t2;
            double t3 = lx[i] - cx[i - 1]; if (t3 < 0) t3 = -t3;
            double m = t2 > t3 ? t2 : t3;
            tr[i] = m > t ? m : t;
        } else {
            tr[i] = t;
        }
    }
    for (int64_t i = 0; i < n; i++) {
        if (i + 1 < w) { lume_list_push_f(out, NAN); continue; }
        double s = 0.0;
        for (int64_t p = i + 1 - w; p <= i; p++) s += tr[p];
        lume_list_push_f(out, s / (double)w);
    }
    free(tr); free(hx); free(lx); free(cx);
    return out;
}

LumeList *lume_bi_obv(const LumeList *c, const LumeList *v)
{
    LumeList *out = lume_list_new();
    int64_t nc, nv;
    double *cx = bi_num_copy(c, &nc), *vx = bi_num_copy(v, &nv);
    if (!cx || !vx || nc != nv || nc < 2) { free(cx); free(vx); return out; }
    int64_t n = nc;
    double obv = 0.0;
    lume_list_push_f(out, obv);
    for (int64_t i = 1; i < n; i++) {
        double dd = cx[i] - cx[i - 1];
        if (dd > 0.0) obv += vx[i];
        else if (dd < 0.0) obv -= vx[i];
        lume_list_push_f(out, obv);
    }
    free(cx); free(vx);
    return out;
}

/* ============ 17. Password verification (P3, 2026-11-04) ============
 *
 * Native twins of src/builtins_crypt.c's crypt_verify() / const_time_eq().
 * The VM and this standalone runtime cannot share a symbol: backend.c
 * compiles rt.c alone and links it into generated binaries without a single
 * VM object. So the verdict logic below is a verbatim mirror of
 * builtins_crypt.c's crypt_verify_impl() / ct_eq_bytes() — keep both in
 * lockstep. tests/native-consistency.lume pins the agreement across the
 * interpreter and both IR emitters, which is exactly the guard this
 * duplication needs.
 *
 * HAVE_CRYPT is undefined in lume-core (the VM TU is built the same way), so
 * glibc's $5$/$6$ crypt(3) is not linked in and a strong hash fails closed
 * here too. bcrypt ($2*) is the documented core limitation: the host links
 * agent-httpd's bcrypt via sync-lang. The error channel differs
 * (lume_error_set here, vm_set_error there) but the verdict must not.
 *
 * NUL handling: the emitters pass the unescaped byte length of a string
 * literal as an extra i64 arg (>=0, embedded NUL counted); non-literals pass
 * -2 so these bridges consult the runtime registry first (cat/substr/
 * base64_decode results carry their length), then fall back to strlen() for
 * every other value — the native C-string contract, TODO.md P13 boundary.
 */
#ifdef HAVE_CRYPT
/* Standalone TU: no <crypt.h> dependency unless a build opts in, and such a
 * build must also add -lcrypt to the backend link (backend.c / backend_llvm.c)
 * and define HAVE_CRYPT for the VM TU. lume-core itself does neither. */
extern char *crypt(const char *key, const char *salt);
#endif

static int rt_ct_eq_bytes(const char *a, const char *b, size_t n)
{
    unsigned char acc = 0;
    for (size_t i = 0; i < n; i++)
        acc |= (unsigned char)(a[i] ^ b[i]);
    return acc == 0;
}

/* -1 = hash family this build cannot verify ($2*), 0 = reject, 1 = ok */
static int rt_crypt_verify_impl(const char *hash, const char *pw)
{
    size_t hl = strlen(hash);
    if (hl < 4) return 0;
    if (strncmp(hash, "$5$", 3) == 0 || strncmp(hash, "$6$", 3) == 0) {
#ifdef HAVE_CRYPT
        char *got = crypt(pw, hash);
        if (!got || strlen(got) != hl) return 0;
        return rt_ct_eq_bytes(got, hash, hl) ? 1 : 0;
#else
        (void)pw;
        return 0;
#endif
    }
    if (strncmp(hash, "$2a$", 4) == 0 || strncmp(hash, "$2b$", 4) == 0 ||
        strncmp(hash, "$2y$", 4) == 0)
        return -1;   /* core has no bcrypt: documented limitation, host covers */
    return 0;
}

int64_t lume_bi_crypt_verify(const char *hash, const char *pw)
{
    if (!hash || !pw) {
        lume_error_set("crypt_verify(): expects 2 arguments (hash, password)");
        return 0;
    }
    int r = rt_crypt_verify_impl(hash, pw);
    if (r < 0) {
        lume_error_set("crypt_verify(): bcrypt ($2*) support lives in the host "
                       "build (lume links agent-httpd's bcrypt)");
        return 0;
    }
    return r == 1 ? 1 : 0;
}

int64_t lume_bi_const_time_eq(const char *a, const char *b,
                              int64_t alen, int64_t blen)
{
    if (!a || !b) {
        lume_error_set("const_time_eq(): expects 2 arguments (a, b)");
        return 0;
    }
    size_t na = rt_str_len(a, alen), nb = rt_str_len(b, blen);
    if (na != nb) return 0;
    return rt_ct_eq_bytes(a, b, na) ? 1 : 0;
}

/* ============ 18. Crypt hash/signature bridges (2026-11-30) ============
 *
 * Native twins of src/builtins_crypt.c's sha256 / hmac_sha256 / base64_* /
 * ed25519_* / crypt_sha512. The pure-C cores live in src/compat/{sha256,
 * sha512,ed25519} and are linked into generated binaries by backend.c (the
 * CRYPTO_OBJS set); this TU supplies only the plain-C ABI the emitters call.
 * As with crypt_verify above, the verdict/encoding logic must stay in sync
 * with builtins_crypt.c — tests/native-consistency.lume is the guard.
 *
 * Error contract: a wrong-typed argument is reported through lume_error_set
 * so try() captures it, and the bridge returns an empty/safe value rather
 * than NULL — the native error channel records a message but does NOT unwind
 * the caller, so a lambda like `let h = sha256(42); len(h)` must keep running
 * without dereferencing NULL. This mirrors the interpreter, where vm_set_error
 * aborts the op but try() turns it into { ok: null, err: msg }.
 *
 * NUL handling (as with the crypt bridges above): each bridge takes an extra
 * i64 literal byte length so vectors like "a\0b" encode/decode to the same
 * bytes as the length-carried VM strings. Non-literals pass -1 (strlen).
 */
#include "compat/sha256/sha256.h"
#include "compat/ed25519/ed25519.h"

static void rt_hash_hex(const uint8_t d[32], char out[65])
{
    static const char hexd[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2]     = hexd[d[i] >> 4];
        out[i * 2 + 1] = hexd[d[i] & 0x0f];
    }
    out[64] = '\0';
}

/* Safe fallback for a wrong-typed argument: record the error and return a
 * heap empty string so a caller that keeps executing cannot crash. */
static char *rt_crypt_badarg(const char *msg)
{
    lume_error_set(msg);
    return dup_str("");
}

static int64_t rt_crypt_badarg_bool(const char *msg)
{
    lume_error_set(msg);
    return 0;
}

char *lume_bi_sha256(const char *s, int64_t len)
{
    if (!s) return rt_crypt_badarg("sha256(): expects 1 argument (string)");
    uint8_t d[32]; char hex[65];
    sha256((const uint8_t *)s, rt_str_len(s, len), d);
    rt_hash_hex(d, hex);
    return dup_str(hex);
}

char *lume_bi_hmac_sha256(const char *key, const char *msg,
                          int64_t klen, int64_t mlen)
{
    if (!key || !msg)
        return rt_crypt_badarg("hmac_sha256(): expects 2 arguments (key, message)");
    uint8_t d[32]; char hex[65];
    hmac_sha256((const uint8_t *)key, rt_str_len(key, klen),
                (const uint8_t *)msg, rt_str_len(msg, mlen), d);
    rt_hash_hex(d, hex);
    return dup_str(hex);
}

static const char rt_b64_enc[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int rt_b64_index(char c)
{
    if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
    if (c >= 'a' && c <= 'z') return (int)(c - 'a' + 26);
    if (c >= '0' && c <= '9') return (int)(c - '0' + 52);
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

char *lume_bi_base64_encode(const char *s, int64_t len)
{
    if (!s) return rt_crypt_badarg("base64_encode(): expects 1 argument (string)");
    /* len is the unescaped byte length (>=0) when the emitter can prove the
     * argument is a string literal — that is what makes embedded NULs such
     * as "a\0b" encode to "YQBi" instead of stopping at the first NUL. A
     * non-literal passes -2 and consults the runtime registry, so the result
     * of cat()/substr()/base64_decode() keeps its embedded NULs too. */
    size_t n = rt_str_len(s, len);
    if (n == 0) return dup_str("");
    size_t outlen = ((n + 2) / 3) * 4;
    char *buf = lume_alloc_str(NULL, outlen);
    if (!buf) return rt_crypt_badarg("base64_encode(): out of memory");
    size_t o = 0, i = 0;
    while (i < n) {
        unsigned int b0 = (unsigned char)s[i];
        unsigned int b1 = (i + 1 < n) ? (unsigned char)s[i + 1] : 0;
        unsigned int b2 = (i + 2 < n) ? (unsigned char)s[i + 2] : 0;
        unsigned int triple = (b0 << 16) | (b1 << 8) | b2;
        buf[o++] = rt_b64_enc[(triple >> 18) & 0x3f];
        buf[o++] = rt_b64_enc[(triple >> 12) & 0x3f];
        buf[o++] = (i + 1 < n) ? rt_b64_enc[(triple >> 6) & 0x3f] : '=';
        buf[o++] = (i + 2 < n) ? rt_b64_enc[triple & 0x3f] : '=';
        i += 3;
    }
    buf[o] = '\0';
    return buf;
}

char *lume_bi_base64_decode(const char *s, int64_t len)
{
    if (!s) return rt_crypt_badarg("base64_decode(): expects 1 argument (string)");
    /* See lume_bi_base64_encode: len>=0 is the literal's byte length, -2 asks
     * the registry (or strlen as last resort). Kept symmetric so both halves
     * of a roundtrip agree. */
    size_t n = rt_str_len(s, len);
    if (n == 0) return dup_str("");
    if (n % 4 != 0)
        return rt_crypt_badarg("base64_decode(): length must be a multiple of 4");
    size_t outcap = (n / 4) * 3;
    char *buf = lume_alloc_str(NULL, outcap);
    if (!buf) return rt_crypt_badarg("base64_decode(): out of memory");
    size_t o = 0;
    for (size_t g = 0; g < n; g += 4) {
        int v[4]; int pad = 0, pad_seen = 0;
        for (int k = 0; k < 4; k++) {
            char c = s[g + k];
            if (c == '=') { pad++; pad_seen = 1; v[k] = 0; }
            else {
                if (pad_seen) { lume_str_free(buf);
                    return rt_crypt_badarg("base64_decode(): misplaced padding"); }
                int idx = rt_b64_index(c);
                if (idx < 0) { lume_str_free(buf);
                    return rt_crypt_badarg("base64_decode(): invalid character"); }
                v[k] = idx;
            }
        }
        if (pad > 2) { lume_str_free(buf);
            return rt_crypt_badarg("base64_decode(): misplaced padding"); }
        unsigned int triple = ((unsigned)v[0] << 18) | ((unsigned)v[1] << 12)
                            | ((unsigned)v[2] << 6) | (unsigned)v[3];
        buf[o++] = (char)((triple >> 16) & 0xff);
        if (pad < 2) buf[o++] = (char)((triple >> 8) & 0xff);
        if (pad < 1) buf[o++] = (char)(triple & 0xff);
    }
    buf[o] = '\0';
    lume_str_set_len(buf, o);        /* padding makes o < outcap */
    lume_rt_str_remember(buf, o);
    return buf;
}

char *lume_bi_ed25519_pubkey(const char *sk_hex)
{
    if (!sk_hex)
        return rt_crypt_badarg("ed25519_pubkey(): expects 1 argument (string)");
    uint8_t sk[ED25519_SECRET_LEN], pk[ED25519_PUBLIC_LEN];
    if (ed25519_unhex(sk_hex, sk, ED25519_SECRET_LEN) != 0 ||
        ed25519_public_key(pk, sk) != 0)
        return rt_crypt_badarg("ed25519_pubkey(): invalid secret key");
    char *out = (char *)calloc(1, ED25519_PUBLIC_LEN * 2 + 1);
    if (!out) return rt_crypt_badarg("ed25519_pubkey(): out of memory");
    ed25519_hex(pk, ED25519_PUBLIC_LEN, out);
    return out;
}

char *lume_bi_ed25519_sign(const char *msg, const char *sk_hex, int64_t mlen)
{
    if (!msg || !sk_hex)
        return rt_crypt_badarg("ed25519_sign(): expects 2 arguments (message, secret key)");
    uint8_t sk[ED25519_SECRET_LEN], pk[ED25519_PUBLIC_LEN], sig[ED25519_SIGN_LEN];
    if (ed25519_unhex(sk_hex, sk, ED25519_SECRET_LEN) != 0 ||
        ed25519_public_key(pk, sk) != 0 ||
        ed25519_sign(sig, (const uint8_t *)msg, rt_str_len(msg, mlen), pk, sk) != 0)
        return rt_crypt_badarg("ed25519_sign(): invalid key or signing failure");
    char *out = (char *)calloc(1, ED25519_SIGN_LEN * 2 + 1);
    if (!out) return rt_crypt_badarg("ed25519_sign(): out of memory");
    ed25519_hex(sig, ED25519_SIGN_LEN, out);
    return out;
}

int64_t lume_bi_ed25519_verify(const char *msg, const char *sig_hex,
                               const char *pk_hex, int64_t mlen)
{
    if (!msg || !sig_hex || !pk_hex)
        return rt_crypt_badarg_bool("ed25519_verify(): expects 3 arguments");
    uint8_t sig[ED25519_SIGN_LEN], pk[ED25519_PUBLIC_LEN];
    /* Malformed hex/signature must answer false, not error (test pins this). */
    if (ed25519_unhex(sig_hex, sig, ED25519_SIGN_LEN) != 0 ||
        ed25519_unhex(pk_hex, pk, ED25519_PUBLIC_LEN) != 0)
        return 0;
    return ed25519_verify(sig, (const uint8_t *)msg, rt_str_len(msg, mlen), pk) == 1 ? 1 : 0;
}

/* CSPRNG for the keypair seed: mirrors builtins_crypt.c's read_urandom()
 * (Linux getrandom, macOS arc4random_buf, Windows lume_win32_random).
 * Returns 0 on success, -1 when no secure source is available. */
static int rt_crypt_random(uint8_t *dst, size_t n)
{
#if defined(_WIN32)
    extern int lume_win32_random(uint8_t *, size_t);
    return lume_win32_random(dst, n);
#elif defined(__APPLE__)
    arc4random_buf(dst, n);
    return 0;
#elif defined(__linux__)
    long r = syscall(SYS_getrandom, dst, n, 0);
    return (r == (long)n) ? 0 : -1;
#else
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) return -1;
    size_t got = fread(dst, 1, n, f);
    fclose(f);
    return (got == n) ? 0 : -1;
#endif
}

void *lume_bi_ed25519_keypair(void)
{
    uint8_t sk[ED25519_SECRET_LEN], pk[ED25519_PUBLIC_LEN];
    if (rt_crypt_random(sk, ED25519_SECRET_LEN) != 0) {
        lume_error_set("ed25519_keypair(): no secure random source available");
        return lume_map_new();
    }
    if (ed25519_public_key(pk, sk) != 0) {
        lume_error_set("ed25519_keypair(): failed");
        return lume_map_new();
    }
    char sk_hex[ED25519_SECRET_LEN * 2 + 1], pk_hex[ED25519_PUBLIC_LEN * 2 + 1];
    ed25519_hex(sk, ED25519_SECRET_LEN, sk_hex);
    ed25519_hex(pk, ED25519_PUBLIC_LEN, pk_hex);
    void *m = lume_map_new();
    lume_map_put_s(m, "sk", dup_str(sk_hex));
    lume_map_put_s(m, "pk", dup_str(pk_hex));
    return m;
}

/* crypt_sha512() is crypt(3)'s $6$ SHA-512-crypt, not the raw SHA-512 in
 * compat/. lume-core does not link crypt(3) (HAVE_CRYPT undefined), exactly
 * like the VM TU, so this reports the platform limitation through the error
 * channel. tests/test-crypt.lume treats "generated OR platform error" as PASS,
 * so the fail-closed verdict is the correct native behaviour here. */
char *lume_bi_crypt_sha512(const char *pw)
{
    (void)pw;
    lume_error_set("crypt_sha512(): SHA-512 crypt ($6$) is not available in this build");
    return dup_str("");
}
