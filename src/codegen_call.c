/* codegen_call.c - call, closure and builtin emitters.
 *
 * Cut out of codegen_expr.c: the Bi builtin table, the closure literal and
 * its invoke/call helpers, the builtin declarations, the builtin dispatch
 * (cg_builtin) and the general call emitter (cg_call, which also routes
 * print() onto cg_print in codegen_print.c).
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codegen.h"
#include "lume.h"
#include "irbuf.h"
#include "codegen_internal.h"

typedef struct {
    const char *name;
    const char *fn_i, *pty_i, *rty_i;
    int np_i;                    /* arity of the int flavour */
    const char *fn_f, *pty_f, *rty_f;
    int np_f;                    /* arity of the float flavour */
} Bi;


/* pty_* is a *single* parameter type: every helper takes homogeneous
 * arguments, so the arity plus this one string is enough to spell the whole
 * signature, and the call site emits the type once and the values after. */
static const Bi BUILTINS[] = {
    { "abs",   "lume_bi_abs",  "i64",    "i64",    1,  "lume_bi_absf",  "double",     "double", 1 },
    { "div",   "lume_bi_div",  "i64",    "i64",    2,  NULL,            NULL,         NULL,     0 },
    { "mod",   "lume_bi_mod",  "i64",    "i64",    2,  NULL,            NULL,         NULL,     0 },
    /* 整数位运算（语言演进提案 P1-5, 2026-11-01）：纯 int 风格，与 div/mod 同机制 */
    { "shl",     "lume_bi_shl",     "i64", "i64", 2, NULL, NULL, NULL, 0 },
    { "shr",     "lume_bi_shr",     "i64", "i64", 2, NULL, NULL, NULL, 0 },
    { "bitand",  "lume_bi_bitand",  "i64", "i64", 2, NULL, NULL, NULL, 0 },
    { "bit_or",  "lume_bi_bit_or",  "i64", "i64", 2, NULL, NULL, NULL, 0 },
    { "bit_xor", "lume_bi_bit_xor", "i64", "i64", 2, NULL, NULL, NULL, 0 },
    /* `bitor` 别名（2026-11-04 自 lume e75d836 移植）：lume 的 `|` 曾保留给
     * enum variant，位或走内建 bitor；core 已有 bit_or，这里注册等价别名以
     * 兼容既有 lume 代码。 */
    { "bitor",    "lume_bi_bitor",  "i64", "i64", 2, NULL, NULL, NULL, 0 },
    /* 确定性 RNG（语言演进提案 P1-4, 2026-11-01）：int 参；rand_next 返 i64、
     * rand_float 返 double——int flavour 行的 rty_i 列独立于 pty_i 列，
     * builtin_infer_ret 按 rty 列作答（勿再按「有 fn_i 就是 int」猜） */
    { "rand_next",  "lume_bi_rand_next",  "i64", "i64",    1,  NULL, NULL, NULL, 0 },
    { "rand_float", "lume_bi_rand_float", "i64", "double", 1,  NULL, NULL, NULL, 0 },
    { "min",   "lume_bi_min",  "i64",    "i64",    2,  "lume_bi_minf", "double",     "double", 2 },
    { "max",   "lume_bi_max",  "i64",    "i64",    2,  "lume_bi_maxf", "double",     "double", 2 },
    { "sqrt",  NULL,           NULL,     NULL,     0,  "lume_bi_sqrt", "double",     "double", 1 },
    { "pow",   NULL,           NULL,     NULL,     0,  "lume_bi_pow",  "double",     "double", 2 },
    { "floor", NULL,           NULL,     NULL,     0,  "lume_bi_floor","double",     "double", 1 },
    { "ceil",  NULL,           NULL,     NULL,     0,  "lume_bi_ceil", "double",     "double", 1 },
    { "round", NULL,           NULL,     NULL,     0,  "lume_bi_round","double",     "double", 1 },
    /* Statistical distribution builtins (P4, 2026-10-20): float-only, so the
     * fn_f column carries them; emit_builtin_declares spells the signature. */
    { "normcdf",   NULL, NULL, NULL, 0, "lume_bi_normcdf",   "double", "double", 1 },
    { "norminv",   NULL, NULL, NULL, 0, "lume_bi_norminv",   "double", "double", 1 },
    { "erf",       NULL, NULL, NULL, 0, "lume_bi_erf",       "double", "double", 1 },
    { "gamma",     NULL, NULL, NULL, 0, "lume_bi_gamma",     "double", "double", 1 },
    { "lgamma",    NULL, NULL, NULL, 0, "lume_bi_lgamma",    "double", "double", 1 },
    /* trig / hyperbolic / inverse-trig (信息计算科学扩展, 2026-10-31) */
    { "sin",   NULL, NULL, NULL, 0, "lume_bi_sin",   "double", "double", 1 },
    { "cos",   NULL, NULL, NULL, 0, "lume_bi_cos",   "double", "double", 1 },
    { "tan",   NULL, NULL, NULL, 0, "lume_bi_tan",   "double", "double", 1 },
    { "asin",  NULL, NULL, NULL, 0, "lume_bi_asin",  "double", "double", 1 },
    { "acos",  NULL, NULL, NULL, 0, "lume_bi_acos",  "double", "double", 1 },
    { "atan",  NULL, NULL, NULL, 0, "lume_bi_atan",  "double", "double", 1 },
    { "atan2", NULL, NULL, NULL, 0, "lume_bi_atan2", "double", "double", 2 },
    { "sinh",  NULL, NULL, NULL, 0, "lume_bi_sinh",  "double", "double", 1 },
    { "cosh",  NULL, NULL, NULL, 0, "lume_bi_cosh",  "double", "double", 1 },
    { "tanh",  NULL, NULL, NULL, 0, "lume_bi_tanh",  "double", "double", 1 },
    { "asinh", NULL, NULL, NULL, 0, "lume_bi_asinh", "double", "double", 1 },
    { "acosh", NULL, NULL, NULL, 0, "lume_bi_acosh", "double", "double", 1 },
    { "atanh", NULL, NULL, NULL, 0, "lume_bi_atanh", "double", "double", 1 },
    { "igamma",    NULL, NULL, NULL, 0, "lume_bi_igamma",    "double", "double", 2 },
    { "ibeta",     NULL, NULL, NULL, 0, "lume_bi_ibeta",     "double", "double", 3 },
    { "tdist_cdf", NULL, NULL, NULL, 0, "lume_bi_tdist_cdf", "double", "double", 2 },
    { "chisq_cdf", NULL, NULL, NULL, 0, "lume_bi_chisq_cdf", "double", "double", 2 },
    { "z_pvalue",  NULL, NULL, NULL, 0, "lume_bi_z_pvalue",  "double", "double", 1 },
    { "ttest_p",   NULL, NULL, NULL, 0, "lume_bi_ttest_p",   "double", "double", 2 },
    { "chisq_p",   NULL, NULL, NULL, 0, "lume_bi_chisq_p",   "double", "double", 2 },
    { "f_pvalue",  NULL, NULL, NULL, 0, "lume_bi_f_pvalue",  "double", "double", 3 },
    { "now",   "lume_bi_now",  NULL,     "i64",    0,  NULL,           NULL,         NULL,     0 },
    { "argv",  "lume_bi_argv", NULL,     "i8*",    0,  NULL,           NULL,         NULL,     0 },
};

static const Bi *builtin_find(const char *name);
static Val cg_builtin(CG *g, Node *n);
Val cg_call(CG *g, Node *n);
static int cg_fill_defaults(CG *g, Sig *s, int argc, Val **args,
                            const char ***ats, const char *name, size_t line);

static void clo_fn_type(Node *lambda, char *buf, size_t n)
{
    const char *rty = lambda->as.funclit.ret
        ? llvm_type_of(lambda->as.funclit.ret) : "void";
    size_t off = (size_t)snprintf(buf, n, "%s (i8*", rty);
    for (int i = 0; lambda->as.funclit.param_types &&
                    i < lambda->as.funclit.arity && off < n; i++) {
        const char *pt = llvm_ptr_type_of(lambda->as.funclit.param_types[i]);
        off += (size_t)snprintf(buf + off, n - off, ", %s", pt ? pt : "i8*");
    }
    if (off < n) snprintf(buf + off, n - off, ")*");
}

/* 同 clo_fn_type，但签名来自 fn 注解的 TY_FUNC（types[]/ret）——用于无
 * lambda 回链的函数值（形参、返回值），ABI 与 lambda closure 完全一致。 */
static void clo_fn_type_sig(Type *ft, char *buf, size_t n)
{
    const char *rty = ft->ret ? llvm_type_of(ft->ret) : "void";
    size_t off = (size_t)snprintf(buf, n, "%s (i8*", rty);
    for (int i = 0; i < ft->count && off < n; i++) {
        const char *pt = llvm_ptr_type_of(ft->types[i]);
        off += (size_t)snprintf(buf + off, n - off, ", %s", pt ? pt : "i8*");
    }
    if (off < n) snprintf(buf + off, n - off, ")*");
}

#include "cgcall_a_helpers.inc"
#include "cgcall_b_declares.inc"
#include "cgcall_c_acc.inc"
#include "cgcall_d_random.inc"
#include "cgcall_d_metrics.inc"
#include "cgcall_d_io.inc"
#include "cgcall_d_collections.inc"
#include "cgcall_d_text.inc"

/* 分派: 每个族自报家门, 名字不相交, 所以"先命中先返回"与原先逐条
 * strcmp 等价。族内部仍保持原 if 链的顺序; 真正的错误由 ERR_SET 记在
 * g->err 上(先写者胜), 返回 NULL 只表示"这一族不管这个名字"。 */
static Val cg_builtin(CG *g, Node *n)
{
    Val v;

    if ((v = cg_bi_random(g, n)).v) return v;
    if ((v = cg_bi_metrics(g, n)).v) return v;
    if ((v = cg_bi_io(g, n)).v) return v;
    if ((v = cg_bi_collections(g, n)).v) return v;
    if ((v = cg_bi_text(g, n)).v) return v;

    return (Val){ NULL, NULL, 0 };
}
#include "cgcall_e_call.inc"
