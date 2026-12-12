/* cgcall_a_helpers.inc — closure/annotated-call helpers and the get/acc scaffolding
 *
 *  codegen_call.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_call.c, build/codegen_call.o 要重建 —— 见
 *  Makefile 的 CG_CALL_INCS。
 */

Val cg_funclit(CG *g, Node *n)
{
    const char *cname = n->as.funclit.cname;
    if (!cname)
        ERRV(g, "line %zu: internal: lambda was never named by the signature "
                "pass", n->line);
    char ftype[256];
    clo_fn_type(n, ftype, sizeof ftype);

    /* The same TY_FUNC-with-back-pointer infer_node_type builds, so a call
     * through the boxed value (or through a variable bound to it) finds the
     * lambda and its pinned signature again. */
    Type *ft = type_func(n->as.funclit.arity, n->as.funclit.param_types,
                         n->as.funclit.ret);
    ft->func = n;
    /* Phase-2 free-variable capture: build the capture array — one i8* per
     * captured name, holding the address of the outer variable's slot — and
     * hand it to lume_closure_make as the record's second word. The closure's
     * own define reads those addresses back through its `%cap` parameter, so
     * a later write to the outer variable is visible inside (shared env,
     * SPEC §4.7). A no-capture closure keeps passing null. */
    if (n->as.funclit.cap_count > 0) {
        char arrsym[48];
        snprintf(arrsym, sizeof arrsym, "%%caparr%d", g->tid++);
        EMIT(g, "  %s = alloca [%d x i8*]\n", arrsym,
             n->as.funclit.cap_count);
        for (int i = 0; i < n->as.funclit.cap_count; i++) {
            const char *nm = n->as.funclit.cap_names[i];
            Asg *a = asg_find(&g->locals, nm, n->line);
            if (!a) ERRV(g, "line %zu: captured variable '%s' has no codegen "
                            "slot", n->line, nm);
            const char *lt = llvm_type_of(a->ty);
            if (!lt) ERRV(g, "line %zu: captured variable '%s' has no codegen "
                             "type", n->line, nm);
            if (strncmp(a->slot, "%cap", 4) == 0)
                ERRV(g, "line %zu: capturing a variable already captured by "
                        "the enclosing closure is not supported", n->line);
            char el[48];
            snprintf(el, sizeof el, "%%capel%d", g->tid++);
            EMIT(g, "  %s = getelementptr [%d x i8*], [%d x i8*]* %s, "
                    "i32 0, i32 %d\n",
                 el, n->as.funclit.cap_count, n->as.funclit.cap_count,
                 arrsym, i);
            /* The slot is the alloca itself, so its address is the slot; a
             * captured string/container slot is a pointer slot, and storing
             * THAT address shares the outer cell too. The bitcast is a real
             * instruction, not a constant expression — %lv_* is an SSA value,
             * which LLVM rejects inside a constant. */
            char *bc = emit_instrf(g, type_prim(TY_NULL),
                                   "bitcast %s* %s to i8*", lt, a->slot);
            if (!bc) ERRV(g, "line %zu: cannot capture '%s'", n->line, nm);
            EMIT(g, "  store i8* %s, i8** %s\n", bc, el);
            free(bc);
        }
        char *arr = emit_instrf(g, type_prim(TY_NULL),
            "bitcast [%d x i8*]* %s to i8*", n->as.funclit.cap_count, arrsym);
        char *r = emit_instrf(g, ft,
            "call i8* @lume_closure_make(i8* bitcast (%s @%s to i8*), i8* %s)",
            ftype, cname, arr);
        free(arr);
        if (!r) ERRV(g, "line %zu: cannot build this closure", n->line);
        return val_take(ft, r);
    }
    char *r = emit_instrf(g, ft,
        "call i8* @lume_closure_make(i8* bitcast (%s @%s to i8*), i8* null)",
        ftype, cname);
    if (!r) ERRV(g, "line %zu: cannot build this closure", n->line);
    return val_take(ft, r);
}

static char *cg_clo_invoke(CG *g, Node *lambda, const char *clo_v,
                           Val *args, int argc)
{
    char ftype[256];
    clo_fn_type(lambda, ftype, sizeof ftype);
    const char *rty = lambda->as.funclit.ret
        ? llvm_type_of(lambda->as.funclit.ret) : NULL;

    /* Split the { i8* fn, i8* cap } record. The struct type is spelled
     * inline: it is a private ABI between the boxing call, this load pair,
     * and LumeClosure in src/rt.c. */
    char *rec = emit_instrf(g, type_prim(TY_NULL),
                            "bitcast i8* %s to { i8*, i8* }*", clo_v);
    if (!rec) return NULL;
    char *fnp = emit_instrf(g, type_prim(TY_NULL),
        "getelementptr inbounds { i8*, i8* }, { i8*, i8* }* %s, i32 0, i32 0",
        rec);
    char *capp = emit_instrf(g, type_prim(TY_NULL),
        "getelementptr inbounds { i8*, i8* }, { i8*, i8* }* %s, i32 0, i32 1",
        rec);
    free(rec);
    if (!fnp || !capp) { free(fnp); free(capp); return NULL; }
    char *fnv = emit_instrf(g, type_prim(TY_NULL), "load i8*, i8** %s", fnp);
    char *capv = emit_instrf(g, type_prim(TY_NULL), "load i8*, i8** %s", capp);
    free(fnp); free(capp);
    if (!fnv || !capv) { free(fnv); free(capv); return NULL; }
    char *fnbc = emit_instrf(g, type_prim(TY_NULL),
                             "bitcast i8* %s to %s", fnv, ftype);
    free(fnv);
    if (!fnbc) { free(capv); return NULL; }

    char res[48];
    snprintf(res, sizeof res, "%%t%d", g->tid++);
    if (rty) EMIT(g, "  %s = call %s %s(i8* %s", res, rty, fnbc, capv);
    else     EMIT(g, "  call void %s(i8* %s", fnbc, capv);
    free(fnbc);
    for (int i = 0; i < argc; i++) {
        const char *pt = args[i].ty ? llvm_ptr_type_of(args[i].ty) : "i8*";
        EMIT(g, ", %s %s", pt ? pt : "i8*", args[i].v);
    }
    EMIT(g, ")\n");
    free(capv);
    return xstrdup(res);
}

/* 签名版间接调用：签名来自 fn 注解的 TY_FUNC（而非 lambda 节点）。
 * closure ABI 与 cg_clo_invoke 完全一致（{ i8* fn, i8* cap }，被调首参
 * 为 cap）。服务「无 lambda 回链的函数值」——fn 类型形参、fn 返回值
 * （语言演进提案 P0-1, 2026-11-01；解释器此前已支持，两个原生后端以
 * call to unknown function 拒绝，是等价性缺口之首）。 */
static char *cg_clo_invoke_sig(CG *g, Type *sig, const char *clo_v,
                               Val *args, int argc)
{
    char ftype[256];
    clo_fn_type_sig(sig, ftype, sizeof ftype);
    const char *rty = sig->ret ? llvm_type_of(sig->ret) : NULL;

    char *rec = emit_instrf(g, type_prim(TY_NULL),
                            "bitcast i8* %s to { i8*, i8* }*", clo_v);
    if (!rec) return NULL;
    char *fnp = emit_instrf(g, type_prim(TY_NULL),
        "getelementptr inbounds { i8*, i8* }, { i8*, i8* }* %s, i32 0, i32 0",
        rec);
    char *capp = emit_instrf(g, type_prim(TY_NULL),
        "getelementptr inbounds { i8*, i8* }, { i8*, i8* }* %s, i32 0, i32 1",
        rec);
    free(rec);
    if (!fnp || !capp) { free(fnp); free(capp); return NULL; }
    char *fnv = emit_instrf(g, type_prim(TY_NULL), "load i8*, i8** %s", fnp);
    char *capv = emit_instrf(g, type_prim(TY_NULL), "load i8*, i8** %s", capp);
    free(fnp); free(capp);
    if (!fnv || !capv) { free(fnv); free(capv); return NULL; }
    char *fnbc = emit_instrf(g, type_prim(TY_NULL),
                             "bitcast i8* %s to %s", fnv, ftype);
    free(fnv);
    if (!fnbc) { free(capv); return NULL; }

    char res[48];
    snprintf(res, sizeof res, "%%t%d", g->tid++);
    if (rty) EMIT(g, "  %s = call %s %s(i8* %s", res, rty, fnbc, capv);
    else     EMIT(g, "  call void %s(i8* %s", fnbc, capv);
    free(fnbc);
    for (int i = 0; i < argc; i++) {
        const char *pt = args[i].ty ? llvm_ptr_type_of(args[i].ty) : "i8*";
        EMIT(g, ", %s %s", pt ? pt : "i8*", args[i].v);
    }
    EMIT(g, ")\n");
    free(capv);
    return xstrdup(res);
}

/* 通过 fn 注解值调用（f 形参 / fn 返回值绑定）：签名取自注解类型，
 * 不依赖 lambda 回链。 */
static Val cg_annotated_fn_call(CG *g, Node *n, Type *sig)
{
    if (sig->variadic) {
        /* fn 注解目前不产 variadic；防御性拒绝以保持三后端一致。 */
        ERRV(g, "line %zu: variadic function values are not supported",
             n->line);
    }
    if (n->as.call.argc != sig->count)
        ERRV(g, "line %zu: this function value expects %d argument(s), got %d",
             n->line, sig->count, n->as.call.argc);

    Val clo = cg_expr(g, n->as.call.callee);
    if (!clo.v) ERRV(g, "line %zu: cannot evaluate the function value", n->line);

    Val *args = NULL;
    if (n->as.call.argc > 0) {
        args = (Val *)xmalloc((size_t)n->as.call.argc * sizeof *args);
        for (int i = 0; i < n->as.call.argc; i++) {
            Type *prev = g->expect;
            g->expect = sig->types ? sig->types[i] : NULL;
            args[i] = cg_expr(g, n->as.call.args[i]);
            g->expect = prev;
            if (args[i].ty && args[i].ty->kind == TY_STRUCT) {
                Type *pt0 = sig->types ? sig->types[i] : NULL;
                if (!args[i].ty->name && pt0 && pt0->kind == TY_STRUCT && pt0->name)
                    ERRV(g, "line %zu: this function value expects a '%s' "
                            "struct, but argument %d is an untyped map value",
                         n->line, pt0->name, i + 1);
                struct_addr(g, &args[i]);
            }
            Type *pt = sig->types ? sig->types[i] : NULL;
            if (pt && args[i].v) args[i] = coerce(g, pt, args[i], n->line);
            if (!args[i].v) {
                for (int k = 0; k < i; k++) free(args[k].v);
                free(args); free(clo.v);
                ERRV(g, "line %zu: bad argument %d for the function value",
                     n->line, i + 1);
            }
        }
    }

    char *res = cg_clo_invoke_sig(g, sig, clo.v, args, n->as.call.argc);
    free(clo.v);
    if (args) {
        for (int i = 0; i < n->as.call.argc; i++) free(args[i].v);
        free(args);
    }
    if (!res) ERRV(g, "line %zu: cannot call through this function value", n->line);
    if (!sig->ret) {
        free(res);
        return val_make(type_prim(TY_NULL), "null");
    }
    Val v = val_make(sig->ret, res);
    free(res);
    const char *rty = llvm_type_of(sig->ret);
    if (rty && rty[0] == '%') v.agg = 1;
    return v;
}

static Val cg_clo_call(CG *g, Node *n, Node *lambda)
{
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

    Val *args = NULL;
    if (n->as.call.argc > 0) {
        args = (Val *)xmalloc((size_t)n->as.call.argc * sizeof *args);
        for (int i = 0; i < n->as.call.argc; i++) {
            /* Same expect pinning as a named call: the checker threads the
             * parameter type into the argument (ck_expr(arg, param)), so a
             * struct/tuple literal argument resolves to the parameter's
             * declared type here too. */
            Type *prev = g->expect;
            g->expect = lambda->as.funclit.param_types
                ? lambda->as.funclit.param_types[i] : NULL;
            args[i] = cg_expr(g, n->as.call.args[i]);
            g->expect = prev;
            if (args[i].ty && args[i].ty->kind == TY_STRUCT) {
                /* Same representation guard as the named-call path: an
                 * untyped map value must not be passed to a named struct
                 * parameter of a closure either. */
                Type *pt0 = lambda->as.funclit.param_types
                    ? lambda->as.funclit.param_types[i] : NULL;
                if (!args[i].ty->name && pt0 && pt0->kind == TY_STRUCT && pt0->name)
                    ERRV(g, "line %zu: this closure expects a '%s' struct, but "
                            "argument %d is an untyped map value — bind it to "
                            "the struct type first (`let v: %s = ...`)",
                         n->line, pt0->name, i + 1, pt0->name);
                struct_addr(g, &args[i]);
            }
            /* Pin the value to the parameter's spelling, the way a named
             * call's coerce does: int/float/bool conversions, and the no-op
             * everything else is. */
            Type *pt = lambda->as.funclit.param_types
                ? lambda->as.funclit.param_types[i] : NULL;
            if (pt && args[i].v) args[i] = coerce(g, pt, args[i], n->line);
            if (!args[i].v) {
                for (int k = 0; k < i; k++) free(args[k].v);
                free(args); free(clo.v);
                ERRV(g, "line %zu: bad argument %d for the closure",
                     n->line, i + 1);
            }
        }
    }

    /* Defaults: a closure call may omit trailing params too; fill them from
     * the lambda's default expressions (the same machinery as a named call,
     * via a Sig-shaped view of the lambda). */
    Sig ls;
    memset(&ls, 0, sizeof ls);
    ls.ret = lambda->as.funclit.ret;
    ls.params = lambda->as.funclit.param_types;
    ls.pnames = lambda->as.funclit.names;
    ls.arity = lambda->as.funclit.arity;
    ls.required = lambda->as.funclit.required;
    ls.defaults = lambda->as.funclit.defaults;
    ls.name = "(anonymous)";
    const char **cats = NULL;
    int total_args = n->as.call.argc;
    if (n->as.call.argc < lambda->as.funclit.arity) {
        /* Rebuild the arg-type vector the named path keeps alongside args. */
        cats = (const char **)xmalloc((size_t)n->as.call.argc * sizeof *cats);
        for (int i = 0; i < n->as.call.argc; i++)
            cats[i] = llvm_ptr_type_of(args[i].ty);
        total_args = cg_fill_defaults(g, &ls, n->as.call.argc, &args, &cats,
                                      "(anonymous)", n->line);
        if (total_args < 0) {
            for (int i = 0; i < n->as.call.argc; i++) free(args[i].v);
            free(args); free((void *)cats); free(clo.v);
            return (Val){ NULL, NULL, 0 };
        }
    }

    char *res = cg_clo_invoke(g, lambda, clo.v, args, total_args);
    free(clo.v);
    for (int i = 0; i < total_args; i++) free(args[i].v);
    free(args);
    free((void *)cats);
    if (!res) ERRV(g, "line %zu: cannot call through this closure", n->line);

    Type *ret = lambda->as.funclit.ret;
    const char *rty = ret ? llvm_type_of(ret) : NULL;
    if (!rty) {
        /* A closure whose body yields no value is null when its result is
         * used as one — the interpreter pushes/prints null. Spelling the
         * type name as the value token ("void") emitted `i8* void`, which
         * is not IR; a null i8* is (TY_NULL lowers to i8*). */
        free(res);
        return val_make(type_prim(TY_NULL), "null");
    }
    Val v = val_make(ret, res);
    free(res);
    if (rty[0] == '%') v.agg = 1;
    return v;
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

static const Bi *builtin_find(const char *name)
{
    for (size_t i = 0; i < sizeof BUILTINS / sizeof BUILTINS[0]; i++)
        if (strcmp(BUILTINS[i].name, name) == 0) return &BUILTINS[i];
    return NULL;
}

/* Return type of a native builtin call, for the compile backends' static
 * inference (语言演进提案 P1-1): `let x = cos(...)` / `let y = abs(z)` should
 * infer without an explicit annotation, the way imported-function results
 * already do. Mirrors cg_builtin's flavour selection (codegen_call.c ~1884): a
 * float-only builtin always answers float; an int-only one always int; a
 * polymorphic one (abs/min/max) answers from the first argument's static type.
 * Returns NULL when the name is not a builtin or the first argument's type is
 * unknown — the binding keeps requiring an annotation (safe: never a type
 * mismatch with the emitter). */
Type *builtin_infer_ret(const char *name, Type *arg0)
{
    const Bi *b = builtin_find(name);
    if (!b) return NULL;
    /* 与 cg_builtin 的 flavour 选择逐字镜像，但返回类型改读真实的 rty 列
     * （P1-4 的 rand_float 是 int flavour 行、double 返回——按「有 fn_i
     * 就是 int」的启发式会答错）：float 实参或「float-only 遇 int 实参」
     * 走 float 列；多态内置（abs/min/max）首参类型未知时维持旧行为返回
     * NULL，绑定保持标注要求——绝不静默错型。 */
    int isf = arg0 && b->fn_f &&
              (arg0->kind == TY_FLOAT ||
               (b->fn_i == NULL && arg0->kind == TY_INT));
    if (!isf && b->fn_f && b->fn_i && !arg0) return NULL;
    const char *rty = isf ? b->rty_f : b->rty_i;
    if (!rty && !isf && b->fn_f) rty = b->rty_f;   /* float-only、首参未知 */
    if (!rty) return NULL;
    if (strcmp(rty, "i64") == 0)    return type_prim(TY_INT);
    if (strcmp(rty, "double") == 0) return type_prim(TY_FLOAT);
    return NULL;
}

/* The value type a literal key maps to in m's static shape — the key set a
 * map literal carries, or a named struct's declared fields — or NULL when the
 * key is not a string literal or the shape does not mention it. get(m, "k")
 * dispatches its runtime getter on this: the value sitting at a key the shape
 * declares is always that type, whatever a default would have been. */
static Type *map_key_shape(CG *g, Val *m, Node *knode)
{
    if (!knode || knode->type != N_LITERAL ||
        knode->as.lit.kind != LIT_STR || !m->ty || m->ty->kind != TY_STRUCT)
        return NULL;
    /* A string literal's text keeps its quotes; map keys do not carry any. */
    const char *kt = knode->as.lit.text;
    size_t kl = (size_t)knode->as.lit.len;
    if (kl >= 2 && kt[0] == '"' && kt[kl - 1] == '"') { kt++; kl -= 2; }
    Type *mt = m->ty;
    if (mt->name) {
        /* A declared struct's shape lives in the SDef table, not on the Type. */
        char kb[128];
        if (kl >= sizeof kb) return NULL;
        memcpy(kb, kt, kl);
        kb[kl] = '\0';
        int idx = struct_field_idx(g, mt->name, kb);
        return idx >= 0 ? struct_field_type(g, mt->name, idx) : NULL;
    }
    for (int i = 0; i < mt->count; i++)
        if (strlen(mt->names[i]) == kl && strncmp(mt->names[i], kt, kl) == 0)
            return mt->types[i];
    return NULL;
}

/* Which lume_map_get_* flavour reads a value of type t, and the static type
 * the read result carries. Returns 0 for a type no getter covers. */
static int get_flavour(Type *t, const char **fn, Type **rty)
{
    if (!t) return 0;
    switch (t->kind) {
    case TY_STRING: *fn = "lume_map_get_s";   *rty = type_prim(TY_STRING);  return 1;
    case TY_FLOAT:  *fn = "lume_map_get_f";   *rty = type_prim(TY_FLOAT);   return 1;
    case TY_INT:
    case TY_BOOL:   *fn = "lume_map_get_i";   *rty = type_prim(TY_INT);     return 1;
    case TY_LIST:
        /* A list-typed default reads a real LumeList* back, so the answer
         * is indexable — not the anon struct used for maps. The element
         * type is unknowable at compile time (the map does not say), so it
         * reads as a list of any; indexing it goes through the boxed slot
         * path, and the interpreter's dynamic get() agrees. */
        *fn = "lume_map_get_obj";
        *rty = type_list(type_prim(TY_ANY));
        return 1;
    case TY_STRUCT:
    case TY_RESULT:
    case TY_NULL:   *fn = "lume_map_get_obj"; *rty = type_anon_struct();    return 1;
    default: return 0;
    }
}
