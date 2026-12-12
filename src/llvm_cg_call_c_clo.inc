static LLVMValueRef cg_clo_invoke(CG *g, Node *lambda, LLVMValueRef clo,
                                  LLVMValueRef *args, int argc)
{
    AT(g);
    LLVMTypeRef rec_elems[2] = { g->i8ptr, g->i8ptr };
    LLVMTypeRef rec = LLVMStructTypeInContext(g->ctx, rec_elems, 2, 0);
    LLVMValueRef fnp = LLVMBuildStructGEP2(g->ab, rec, clo, 0, "fnp");
    LLVMValueRef capp = LLVMBuildStructGEP2(g->ab, rec, clo, 1, "capp");
    if (!fnp || !capp) return NULL;
    LLVMValueRef fnv = LLVMBuildLoad2(g->ab, g->i8ptr, fnp, "fn");
    LLVMValueRef capv = LLVMBuildLoad2(g->ab, g->i8ptr, capp, "cap");
    if (!fnv || !capv) return NULL;

    int arity = lambda->as.funclit.arity;
    LLVMTypeRef *pts = (LLVMTypeRef *)xmalloc(sizeof(LLVMTypeRef) * (size_t)(arity + 1));
    pts[0] = g->i8ptr;
    for (int i = 0; i < arity; i++) {
        pts[i + 1] = lambda->as.funclit.param_types
            ? ptr_of(g, lambda->as.funclit.param_types[i]) : NULL;
        if (!pts[i + 1]) { free(pts); return NULL; }
    }
    LLVMTypeRef rty = lambda->as.funclit.ret
        ? ty_of(g, lambda->as.funclit.ret) : g->void_ty;
    LLVMTypeRef fty = LLVMFunctionType(rty ? rty : g->void_ty,
                                       pts, (unsigned)(arity + 1), 0);
    free(pts);
    if (!fty) return NULL;

    LLVMValueRef *all = (LLVMValueRef *)xmalloc(sizeof(LLVMValueRef) * (size_t)(argc + 1));
    all[0] = capv;
    for (int i = 0; i < argc; i++) all[i + 1] = args[i];
    LLVMValueRef r = LLVMBuildCall2(g->ab, fty, fnv, all,
                                    (unsigned)(argc + 1), lambda->as.funclit.ret ? "c" : "");
    free(all);
    return r;
}

/* 签名版间接调用：签名来自 fn 注解的 TY_FUNC（types[]/ret），closure ABI
 * 与 cg_clo_invoke 一致（{ i8* fn, i8* cap }，首参 cap）。服务无 lambda
 * 回链的函数值——fn 形参、fn 返回值（语言演进提案 P0-1, 2026-11-01）。 */
static LLVMValueRef cg_clo_invoke_sig(CG *g, Type *sig, LLVMValueRef clo,
                                      LLVMValueRef *args, int argc)
{
    AT(g);
    LLVMTypeRef rec_elems[2] = { g->i8ptr, g->i8ptr };
    LLVMTypeRef rec = LLVMStructTypeInContext(g->ctx, rec_elems, 2, 0);
    LLVMValueRef fnp = LLVMBuildStructGEP2(g->ab, rec, clo, 0, "fnp");
    LLVMValueRef capp = LLVMBuildStructGEP2(g->ab, rec, clo, 1, "capp");
    if (!fnp || !capp) return NULL;
    LLVMValueRef fnv = LLVMBuildLoad2(g->ab, g->i8ptr, fnp, "fn");
    LLVMValueRef capv = LLVMBuildLoad2(g->ab, g->i8ptr, capp, "cap");
    if (!fnv || !capv) return NULL;

    LLVMTypeRef *pts = (LLVMTypeRef *)xmalloc(sizeof(LLVMTypeRef) * (size_t)(sig->count + 1));
    pts[0] = g->i8ptr;
    for (int i = 0; i < sig->count; i++) {
        pts[i + 1] = sig->types ? ptr_of(g, sig->types[i]) : NULL;
        if (!pts[i + 1]) { free(pts); return NULL; }
    }
    LLVMTypeRef rty = sig->ret ? ty_of(g, sig->ret) : g->void_ty;
    LLVMTypeRef fty = LLVMFunctionType(rty ? rty : g->void_ty,
                                       pts, (unsigned)(sig->count + 1), 0);
    free(pts);
    if (!fty) return NULL;

    LLVMValueRef *all = (LLVMValueRef *)xmalloc(sizeof(LLVMValueRef) * (size_t)(argc + 1));
    all[0] = capv;
    for (int i = 0; i < argc; i++) all[i + 1] = args[i];
    LLVMValueRef r = LLVMBuildCall2(g->ab, fty, fnv, all,
                                    (unsigned)(argc + 1), sig->ret ? "c" : "");
    free(all);
    return r;
}

static Val cg_clo_call(CG *g, Node *n, Node *lambda)
{
    AT(g);
    if (n->as.call.argc < lambda->as.funclit.required ||
        n->as.call.argc > lambda->as.funclit.arity) {
        if (lambda->as.funclit.required == lambda->as.funclit.arity)
            ERRV(g, "line %zu: this closure expects %d argument(s), got %d",
                 n->line, lambda->as.funclit.arity, n->as.call.argc);
        else
            ERRV(g, "line %zu: this closure expects %d to %d argument(s), got %d",
                 n->line, lambda->as.funclit.required, lambda->as.funclit.arity,
                 n->as.call.argc);
    }

    Val clo = cg_expr(g, n->as.call.callee);
    if (!clo.v) ERRV(g, "line %zu: cannot evaluate the closure", n->line);

    LLVMValueRef *avs = NULL;
    LLVMTypeRef *cats = NULL;
    if (n->as.call.argc > 0) {
        avs = (LLVMValueRef *)xmalloc(
            sizeof(LLVMValueRef) * (size_t)n->as.call.argc);
        cats = (LLVMTypeRef *)xmalloc(
            sizeof(LLVMTypeRef) * (size_t)n->as.call.argc);
        for (int i = 0; i < n->as.call.argc; i++) {
            /* Same expect pinning as a named call: the checker threads the
             * parameter type into the argument (ck_expr(arg, param)), so a
             * struct/tuple literal argument resolves to the parameter's
             * declared type here too. */
            Type *prev = g->expect;
            g->expect = lambda->as.funclit.param_types
                ? lambda->as.funclit.param_types[i] : NULL;
            Val a = cg_expr(g, n->as.call.args[i]);
            g->expect = prev;
            if (a.ty && a.ty->kind == TY_STRUCT && !struct_is_addr(a.v)) {
                LLVMValueRef slot = LLVMBuildAlloca(g->ab, ty_of(g, a.ty), "sa");
                LLVMBuildStore(g->ab, a.v, slot);
                a.v = slot;
            }
            Type *pt = lambda->as.funclit.param_types
                ? lambda->as.funclit.param_types[i] : NULL;
            if (pt) a = coerce(g, pt, a, n->line);
            if (!a.v) { free(avs); free(cats); ERRV(g, "line %zu: bad argument %d for the "
                                        "closure", n->line, i + 1); }
            avs[i] = a.v;
            cats[i] = ptr_of(g, a.ty);
        }
    }

    /* Defaults: fill the omitted trailing params via a Sig-shaped view. */
    Sig ls;
    memset(&ls, 0, sizeof ls);
    ls.ret = lambda->as.funclit.ret;
    ls.params = lambda->as.funclit.param_types;
    ls.pnames = lambda->as.funclit.names;
    ls.arity = lambda->as.funclit.arity;
    ls.required = lambda->as.funclit.required;
    ls.defaults = lambda->as.funclit.defaults;
    ls.name = "(anonymous)";
    int total_args = n->as.call.argc;
    if (n->as.call.argc < lambda->as.funclit.arity) {
        if (!cats) cats = (LLVMTypeRef *)xmalloc(
            sizeof(LLVMTypeRef) * (size_t)n->as.call.argc);
        total_args = llvm_fill_defaults(g, &ls, n->as.call.argc, &avs, &cats,
                                        "(anonymous)", n->line);
        if (total_args < 0) { free(avs); free(cats); return (Val){ NULL, NULL }; }
    }

    LLVMValueRef r = cg_clo_invoke(g, lambda, clo.v, avs, total_args);
    free(avs); free(cats);
    if (!r) ERRV(g, "line %zu: cannot call through this closure", n->line);
    Type *ret = lambda->as.funclit.ret;
    /* A closure whose body yields no value is null when its result is used
     * as one — the interpreter's answer, and what the text emitter now
     * builds (it used to emit the type name as a value token). */
    if (!ret)
        return val_make(type_prim(TY_NULL), LLVMConstNull(g->i8ptr));
    return val_make(ret, r);
}

/* 通过 fn 注解值调用（f 形参 / fn 返回值绑定）：签名取自注解类型，
 * 不依赖 lambda 回链（语言演进提案 P0-1, 2026-11-01）。 */
static Val cg_annotated_fn_call(CG *g, Node *n, Type *sig)
{
    AT(g);
    if (sig->variadic)
        ERRV(g, "line %zu: variadic function values are not supported", n->line);
    if (n->as.call.argc != sig->count)
        ERRV(g, "line %zu: this function value expects %d argument(s), got %d",
             n->line, sig->count, n->as.call.argc);

    Val clo = cg_expr(g, n->as.call.callee);
    if (!clo.v) ERRV(g, "line %zu: cannot evaluate the function value", n->line);

    LLVMValueRef *avs = NULL;
    if (n->as.call.argc > 0) {
        avs = (LLVMValueRef *)xmalloc(
            sizeof(LLVMValueRef) * (size_t)n->as.call.argc);
        for (int i = 0; i < n->as.call.argc; i++) {
            Type *prev = g->expect;
            g->expect = sig->types ? sig->types[i] : NULL;
            Val a = cg_expr(g, n->as.call.args[i]);
            g->expect = prev;
            if (a.ty && a.ty->kind == TY_STRUCT && !struct_is_addr(a.v)) {
                LLVMValueRef slot = LLVMBuildAlloca(g->ab, ty_of(g, a.ty), "sa");
                LLVMBuildStore(g->ab, a.v, slot);
                a.v = slot;
            }
            Type *pt = sig->types ? sig->types[i] : NULL;
            if (pt) a = coerce(g, pt, a, n->line);
            if (!a.v) { free(avs); ERRV(g, "line %zu: bad argument %d for the "
                                        "function value", n->line, i + 1); }
            avs[i] = a.v;
        }
    }

    LLVMValueRef r = cg_clo_invoke_sig(g, sig, clo.v, avs, n->as.call.argc);
    free(avs);
    if (!r) ERRV(g, "line %zu: cannot call through this function value", n->line);
    if (!sig->ret)
        return val_make(type_prim(TY_NULL), LLVMConstNull(g->i8ptr));
    return val_make(sig->ret, r);
}

static Node *hof_lambda(CG *g, Node *a)
{
    if (a && a->type == N_FUNC_LIT) return a;
    if (a && a->type == N_VAR) {
        Type *ct = infer_node_type(g, a);
        if (ct && ct->kind == TY_FUNC && ct->func &&
            ct->func->type == N_FUNC_LIT)
            return ct->func;
    }
    return NULL;
}

