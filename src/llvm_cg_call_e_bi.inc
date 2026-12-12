/* Crypt bridge argument coercion (2026-11-30) — LLVM-backend twin of the
 * text emitter's cg_crypt_arg. A wrong-typed argument must be reported at
 * runtime (vm_set_error → try captures), not rejected at compile time, so
 * `try(() => sha256(42))` still compiles. Returns an i8* LLVMValueRef. */
static LLVMValueRef cg_crypt_arg(CG *g, Node *arg, const char *errmsg)
{
    AT(g);
    Val v = cg_expr(g, arg);
    if (v.v && v.ty && v.ty->kind == TY_STRING) return v.v;
    LLVMValueRef msg = LLVMBuildGlobalStringPtr(g->ab, errmsg, "cberr");
    LLVMBuildCall2(g->ab,
        LLVMFunctionType(g->void_ty, (LLVMTypeRef[]){ g->i8ptr }, 1, 0),
        rt_decl(g, "lume_error_set", g->void_ty, (LLVMTypeRef[]){ g->i8ptr }, 1),
        (LLVMValueRef[]){ msg }, 1, "");
    return LLVMBuildGlobalStringPtr(g->ab, "", "cbempty");
}

/* 内建族: 原 cg_builtin 的 80 个 if (strcmp(bname, ...)) 分支按主题拆到五个
 * 片段, 每个族只认自己名字集合内的名字。单 TU 仍成立 — 片段在这里按顺序
 * #include, static 符号与链接行为不变 (Makefile 的 LLVM_INCS 通配已覆盖)。 */
#include "llvm_cg_call_bi_random.inc"
#include "llvm_cg_call_bi_metrics.inc"
#include "llvm_cg_call_bi_io.inc"
#include "llvm_cg_call_bi_collections.inc"
#include "llvm_cg_call_bi_text.inc"

/* 分派: 每个族自报家门, 名字不相交, 所以"先命中先返回"与原先逐条 strcmp
 * 等价。族内部仍保持原 if 链的顺序; 真正的错误由 ERR_SET 记在 g->err 上
 * (先写者胜), 返回空 Val 只表示"这一族不管这个名字"。 */
static Val cg_builtin(CG *g, Node *n)
{
    Val v;

    if ((v = lvcg_bi_random(g, n)).v) return v;
    if ((v = lvcg_bi_metrics(g, n)).v) return v;
    if ((v = lvcg_bi_io(g, n)).v) return v;
    if ((v = lvcg_bi_collections(g, n)).v) return v;
    if ((v = lvcg_bi_text(g, n)).v) return v;

    return (Val){ NULL, NULL };
}

/* Is *v* already an address rather than an aggregate value?
 *
 * A struct travels as a pointer, but which of the two shapes is in hand cannot
 * be read off the frontend type: `cg_var` hands back a variable's address,
 * `cg_struct_lit` hands back an aggregate insertvalue chain, and a call that
 * returns a struct hands back an aggregate. Pointers stopped being typed in
 * LLVM 15, so the frontend type cannot distinguish them either; the value's
 * own LLVM type still can — an aggregate is the struct type, an address is
 * always the bare `ptr`. Passing the wrong shape here is silent: opaque
 * pointers let the verifier accept `%Point**` where `%Point*` is expected and
 * the callee simply loads the pointer's bytes as the first field. */
static int struct_is_addr(LLVMValueRef v)
{
    return v && LLVMTypeOf(v) && LLVMGetTypeKind(LLVMTypeOf(v)) == LLVMPointerTypeKind;
}

/* Evaluate the default expressions for the params a call omitted, mirroring
 * cg_fill_defaults in codegen_call.c but against the LLVM C API: the callee's
 * earlier params are bound into alloca'd slots under their parameter names so
 * a default expression can read them (`h(a, b = a * 2)` binds `a`). Grows
 * `avs`/`ats` to the total (arity) count and returns it, or -1 with g->err set. */
static int llvm_fill_defaults(CG *g, Sig *s, int argc, LLVMValueRef **avs,
                              LLVMTypeRef **ats, const char *name, size_t line)
{
    if (argc >= s->arity || !s->defaults) return argc;
    int saved = g->locals.n;
    int total = argc;
#define LDF_FAIL(fmt, ...) do { if ((g)->err[0] == '\0') \
                                   snprintf((g)->err, sizeof (g)->err, fmt, \
                                            ##__VA_ARGS__); \
                                g->locals.n = saved; return -1; } while (0)

    /* Bind the real arguments under the callee's parameter names. */
    for (int k = 0; k < argc; k++) {
        Type *kt = s->params ? s->params[k] : NULL;
        if (kt && kt->kind == TY_STRUCT && kt->name) {
            /* Named struct: the arg is already the aggregate address, which
             * cg_var returns directly — bind it as the slot. */
            asg_push(&g->locals, s->pnames[k], kt, (*avs)[k], 0);
        } else {
            LLVMValueRef slot = LLVMBuildAlloca(g->ab, ty_of(g, kt), "dp");
            LLVMBuildStore(g->ab, (*avs)[k], slot);
            asg_push(&g->locals, s->pnames[k], kt, slot, 0);
        }
    }

    for (int i = argc; i < s->arity; i++) {
        if (!s->defaults[i])
            LDF_FAIL("line %zu: '%s' missing argument '%s'", line, name,
                     s->pnames && s->pnames[i] ? s->pnames[i] : "?");
        Type *prev = g->expect;
        g->expect = s->params ? s->params[i] : NULL;
        Val dv = cg_expr(g, s->defaults[i]);
        g->expect = prev;
        if (s->params[i] && dv.v) dv = coerce(g, s->params[i], dv, line);
        if (!dv.v) LDF_FAIL("line %zu: cannot evaluate the default for '%s'", line, name);
        Type *dt = s->params ? s->params[i] : dv.ty;
        if (!dt) LDF_FAIL("line %zu: bad default type for '%s'", line, name);
        /* Grow the argument vectors by one. */
        *avs = (LLVMValueRef *)xrealloc(*avs, (size_t)(total + 1) * sizeof **avs);
        *ats = (LLVMTypeRef *)xrealloc(*ats, (size_t)(total + 1) * sizeof **ats);
        (*avs)[total] = dv.v;
        (*ats)[total] = ptr_of(g, dt);
        total++;
        /* Bind this param too: a later default may reference it. */
        if (dt->kind == TY_STRUCT && dt->name) {
            asg_push(&g->locals, s->pnames[i], dt, dv.v, 0);
        } else {
            LLVMValueRef slot = LLVMBuildAlloca(g->ab, ty_of(g, dt), "dp");
            LLVMBuildStore(g->ab, dv.v, slot);
            asg_push(&g->locals, s->pnames[i], dt, slot, 0);
        }
    }
    g->locals.n = saved;
    return total;
#undef LDF_FAIL
}
