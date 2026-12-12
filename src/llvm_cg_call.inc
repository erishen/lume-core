/* llvm_cg_call.inc - LLVM backend call functions.
 * Textually included by llvm_codegen.c (single translation unit).
 * Do not compile this file on its own. */

static int llvm_fill_defaults(CG *g, Sig *s, int argc, LLVMValueRef **avs,
                              LLVMTypeRef **ats, const char *name, size_t line);


/* `fn(<object>, <args...>)`: the object is always the opaque i8* the runtime
 * hands back, the remaining arguments are spelled by the caller so that a
 * map's key (i8*) and value (i64/double/i8*) can differ, and the result is
 * the helper's own return type. */
static Val rt_call(CG *g, Type *rty, const char *fn, int n,
                   LLVMTypeRef *ats, LLVMValueRef *vs)
{
    AT(g);
    LLVMTypeRef fty = LLVMFunctionType(ty_of(g, rty), ats, (unsigned)n, 0);
    LLVMValueRef r = LLVMBuildCall2(g->ab, fty,
                                    rt_decl(g, fn, ty_of(g, rty), ats, n),
                                    vs, (unsigned)n, "r");
    return r ? val_make(rty, r) : (Val){ NULL, NULL };
}

/* Declare a runtime helper (src/rt.c) once, then hand it back. */
static LLVMValueRef rt_decl(CG *g, const char *name, LLVMTypeRef ret,
                            LLVMTypeRef *params, int n)
{
    LLVMValueRef fn = LLVMGetNamedFunction(g->mod, name);
    if (fn) return fn;
    return LLVMAddFunction(g->mod, name, LLVMFunctionType(ret, params, (unsigned)n, 0));
}

/* The value type a literal key maps to in m's static shape — the key set a
 * map literal carries, or a named struct's declared fields — or NULL when the
 * key is not a string literal or the shape does not mention it. Kept in step
 * with the text emitter's copy in codegen_call.c. */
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
         * is indexable — not the anon struct used for maps (mirror of
         * codegen_call.c). */
        *fn = "lume_map_get_obj";
        *rty = type_list(type_prim(TY_ANY));
        return 1;
    case TY_STRUCT:
    case TY_RESULT:
    case TY_NULL:   *fn = "lume_map_get_obj"; *rty = type_anon_struct();    return 1;
    default: return 0;
    }
}

/* The zero of a read flavour, as the default argument's operand: the
 * pointer-returning getters take an i8* null, the float getter a double. */
static LLVMValueRef get_zero_default(CG *g, Type *rty)
{
    if (rty->kind == TY_STRING || rty->kind == TY_NULL ||
        rty->kind == TY_LIST || rty->kind == TY_STRUCT ||
        rty->kind == TY_RESULT || rty->kind == TY_ANY)
        return LLVMConstNull(g->i8ptr);
    if (rty->kind == TY_FLOAT)
        return LLVMConstReal(g->dbl, 0.0);
    return LLVMConstInt(g->i64, 0, 0);
}

static const Bi *builtin_find(const char *name)
{
    for (size_t i = 0; i < sizeof BUILTINS / sizeof BUILTINS[0]; i++)
        if (strcmp(BUILTINS[i].name, name) == 0) return &BUILTINS[i];
    return NULL;
}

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

/* get(m, k[, default]) emission — the shared core of the get() branch in
 * cg_builtin and of the str()/int()/float()/stringify()/json() accessor
 * shorthand: the interpreter spells str(m, k[, d]) as str(get(m, k[, d]))
 * (builtins.c value_from_map), so the casts desugar to a get() read here
 * too. dnode == NULL is the two-argument form. Kept in step with the text
 * emitter's copy in codegen_call.c. */
static Val emit_get_call(CG *g, Node *mnode, Node *knode, Node *dnode,
                         size_t line)
{
    Val m = cg_expr(g, mnode);
    Val k = cg_expr(g, knode);
    Val d = dnode ? cg_expr(g, dnode) : (Val){ NULL, NULL };
    if (!m.v || !k.v)
        ERRV(g, "line %zu: get() needs a map, a key and a scalar default", line);

    /* The key's value shape, resolved while the receiver still carries its
     * declared field list: boxing a named struct into a map below keeps the
     * field names only at runtime, so the shape has to be read off the SDef
     * first. NULL for an any/list receiver (map_key_shape needs a struct). */
    Type *shape = map_key_shape(g, &m, knode);

    /* A named struct is a raw GEP struct with no runtime map header, so the
     * lume_map_get_* getters would read its first field as the header — a
     * type confusion that segfaulted both native backends on get(p, "f")
     * while the interpreter answered correctly. Box it into a real map
     * first, the conversion print()/str() already use for named structs. */
    if (m.ty && m.ty->name) {
        struct_addr(g, &m);
        Val mm = emit_struct_to_map(g, m.v, m.ty);
        if (!mm.v)
            ERRV(g, "line %zu: get() cannot read struct '%s'",
                 line, m.ty->name);
        m.v = mm.v;
        m.ty = mm.ty;
    }

    /* The flavour follows the *shape* of the key when the map's static
     * type declares it: the value at that key is always the declared
     * type. A default of a different type could only ever fire for an
     * absent key, so it is refused here rather than silently reading the
     * slot through the wrong getter. Without a shape the flavour follows
     * the *default*, and the int read when neither says. */
    const char *fn = "lume_map_get_i";
    Type    *rty = type_prim(TY_INT);
    if (m.ty && m.ty->kind == TY_ANY &&
        knode && knode->type == N_LITERAL && knode->as.lit.kind == LIT_NUM &&
        !knode->as.lit.is_float) {
        /* An any receiver with an integer key is a list-element read —
         * get(j, 0) on a json array, a str_match list. lume_slot_at takes
         * (slot, i64) and returns a boxed slot, so the read is always
         * `any`; the three-argument form is refused (the slot helper has
         * no absent-key fallback). Mirrors the text emitter's copy. */
        if (d.v)
            ERRV(g, "line %zu: get() on an any list with a default is not "
                    "supported on the native backends", line);
        LLVMTypeRef patA[2] = { g->i8ptr, g->i64 };
        LLVMValueRef rvA = LLVMBuildCall2(g->ab,
                            LLVMFunctionType(g->i8ptr, patA, 2, 0),
                            rt_decl(g, "lume_slot_at", g->i8ptr, patA, 2),
                            (LLVMValueRef[]){ m.v, k.v }, 2, "gl");
        return val_make(type_prim(TY_ANY), rvA);
    }
    if (m.ty && m.ty->kind == TY_ANY) {
        /* A tagged-any value (a json() parse): the runtime shape is only
         * known at runtime, so the read goes through the slot getters
         * (src/rt.c), chosen by the default's type -- the same mapping
         * the text emitter's copy uses. The result keeps the default's
         * own type where codegen has one: a [] default reads a json
         * array back as a list, a {} default an anonymous map, a string
         * default a string. BOOL keeps the get_flavour mapping (an int
         * read), matching get() on a typed map. */
        if (d.v && d.ty && d.ty->kind != TY_ANY) {
            const char *sfn; Type *srty;
            if (!get_flavour(d.ty, &sfn, &srty))
                ERRV(g, "line %zu: get() cannot read a %s off an any value",
                     line, ty_str(d.ty));
            if (strcmp(sfn, "lume_map_get_i") == 0)      fn = "lume_slot_get_i";
            else if (strcmp(sfn, "lume_map_get_f") == 0) fn = "lume_slot_get_f";
            else if (strcmp(sfn, "lume_map_get_s") == 0) fn = "lume_slot_get_s";
            else if (strcmp(sfn, "lume_map_get_obj") == 0) fn = "lume_slot_get_obj";
            else
                ERRV(g, "line %zu: get() cannot read a %s off an any value",
                     line, ty_str(d.ty));
            rty = d.ty->kind != TY_BOOL ? d.ty : srty;
        } else {
            /* No default (or an any default): read the cell back boxed
             * as its own tag — the interpreter's dynamic read. Kept in
             * step with the text emitter's copy. */
            fn = "lume_slot_get_any";
            rty = type_prim(TY_ANY);
        }
    } else if (m.ty && m.ty->kind == TY_LIST) {
        /* get(list, i[, default]): an index read — mirrors the text
         * emitter's branch. The element type drives the accessor. */
        Type *et = m.ty->elem;
        /* A bare `list` annotation carries no element type: the read is
         * the dynamic slot path (lume_list_at_slot / any). The default
         * check below still sees the raw et (NULL skips it, as before). */
        const char *atfn = et ? list_at_fn(et) : "lume_list_at_slot";
        if (!atfn)
            ERRV(g, "line %zu: get() cannot index a list of %s",
                 line, et ? ty_str(et) : "unknown");
        if (d.v && d.ty && d.ty->kind != TY_ANY &&
            !(et && d.ty->kind == et->kind) &&
            !(d.ty->kind == TY_BOOL && et && et->kind == TY_INT))
            ERRV(g, "line %zu: get() default is %s but the list holds %s",
                 line, ty_str(d.ty), et ? ty_str(et) : "unknown");
        LLVMTypeRef rty_t = et && et->kind == TY_STRING ? g->i8ptr :
                            et && et->kind == TY_FLOAT ? g->dbl :
                            (!et || et->kind == TY_ANY) ? g->i8ptr : g->i64;
        Type *rty = et && et->kind != TY_ANY ? et : any_type();
        LLVMTypeRef pat[2] = { g->i8ptr, g->i64 };
        LLVMValueRef rv = LLVMBuildCall2(g->ab,
                            LLVMFunctionType(rty_t, pat, 2, 0),
                            rt_decl(g, atfn, rty_t, pat, 2),
                            (LLVMValueRef[]){ m.v, k.v }, 2, "gl");
        return val_make(rty, rv);
    } else {
        if (shape && shape->kind != TY_ANY) {
            const char *sfn; Type *srty;
            if (shape->kind == TY_NULL) {
                /* try()'s err member is exactly this shape: a string when
                 * the lambda failed, a null obj when it did not. The
                 * tag-strict obj getter would answer NULL for the string,
                 * so the read goes through the any getter — rt.c keeps
                 * lume_map_get_any for this slot (map_get_fn routes
                 * TY_NULL there too). Mirror of codegen_call.c. */
                sfn = "lume_map_get_any"; srty = type_anon_struct();
            } else if (!get_flavour(shape, &sfn, &srty))
                ERRV(g, "line %zu: get() cannot read a value of type %s",
                     line, ty_str(shape));
            if (d.v && d.ty && d.ty->kind != TY_ANY && d.ty->kind != shape->kind &&
                !(d.ty->kind == TY_BOOL && shape->kind == TY_INT) &&
                !(d.ty->kind == TY_INT && shape->kind == TY_BOOL))
                ERRV(g, "line %zu: get() default is %s but key %s holds %s",
                     line, ty_str(d.ty), knode->as.lit.text, ty_str(shape));
            fn = sfn; rty = srty;
        } else if (m.ty && m.ty->kind == TY_STRUCT && !m.ty->name &&
                   struct_common_shape(m.ty) == NULL && !d.v) {
            /* Undeclared struct receiver (a list-of-maps literal element,
             * a str_match row, a json-parsed row) with no default: no static
             * field the typed getters could read and no default to infer the
             * flavour from, so this is the interpreter's dynamic read. Hand
             * back a boxed slot (any) -- lume_map_get_slot -- the same boxed
             * representation for-in and get-on-any use. When a default IS
             * present the next branch picks the typed getter by the default's
             * type, which is the correct (and verifier-clean) path for a
             * literal struct like `{ "count": 7 }` whose anon type carries no
             * field names natively. */
            fn = "lume_map_get_slot";
            rty = type_prim(TY_ANY);
        } else if (d.v && d.ty && d.ty->kind != TY_ANY) {
            const char *dfn; Type *drty;
            if (d.ty->kind == TY_NULL) {
                /* Same try()-err rule as the shape path above: a null
                 * default reads the slot's string or null-obj payload,
                 * never the tag-strict obj getter. */
                fn = "lume_map_get_any"; rty = type_anon_struct();
            } else if (get_flavour(d.ty, &dfn, &drty)) { fn = dfn; rty = drty; }
        }
    }
    if (d.v && d.ty && d.ty->kind == TY_BOOL)
        d = coerce(g, type_prim(TY_INT), d, line);

    /* Always three operands: the runtime getters are declared with the
     * default parameter, and a two-operand call against that declaration
     * left the default reading stack garbage — an absent key then handed
     * that garbage back (printed as, e.g., 73896). */
    LLVMTypeRef ats[3] = { g->i8ptr, g->i8ptr, ty_of(g, rty) };
    LLVMValueRef vs[3] = { m.v, k.v,
                           d.v ? d.v : get_zero_default(g, rty) };
    Val r = rt_call(g, rty, fn, 3, ats, vs);
    if (!r.v) ERRV(g, "line %zu: get() failed", line);
    return r;
}

/* Convert an accessor's default expression to the cast's own type —
 * the same lowerings the direct casts build below (int("12x") parses a
 * leading number, float(3) widens, str(3) renders). The interpreter
 * hands the default back verbatim — whatever type it has — but the
 * static accessor answers in the cast's type, so the default crosses
 * the same bridge the cast would build. A bool default widens
 * numerically (the getters' bool defaults always did); a null default
 * is treated as absent, since null is not representable in a scalar
 * cast type and the two-argument form's absent-key answer is the
 * closest static answer. Kept in step with the text emitter's copy. */
static Val acc_default(CG *g, Type *rty, Val d, size_t line)
{
    if (!d.v) return d;
    if (d.ty && d.ty->kind == TY_NULL) return (Val){ NULL, NULL };
    /* A bool default travels as the interpreter's bool representation,
     * i64 — widen it before the same-kind shortcut below can pass an
     * i1 through to a helper that takes i64. */
    if (d.ty && d.ty->kind == TY_BOOL && rty->kind == TY_BOOL)
        return coerce(g, type_prim(TY_INT), d, line);
    if (!d.ty || d.ty->kind == rty->kind) return d;

    if (d.ty->kind == TY_BOOL &&
        (rty->kind == TY_INT || rty->kind == TY_FLOAT || rty->kind == TY_BOOL)) {
        Val i = coerce(g, type_prim(TY_INT), d, line);
        if (!i.v || rty->kind != TY_FLOAT) return i;
        return coerce(g, type_prim(TY_FLOAT), i, line);
    }

    const char *name = NULL;
    LLVMTypeRef pty = NULL, rt = NULL;
    switch (rty->kind) {
    case TY_INT:
        if (d.ty->kind == TY_STRING)     { name = "lume_bi_parse_i64";    pty = g->i8ptr; rt = g->i64; }
        else if (d.ty->kind == TY_FLOAT) { name = "lume_bi_int";          pty = g->dbl;   rt = g->i64; }
        break;
    case TY_FLOAT:
        if (d.ty->kind == TY_STRING)     { name = "lume_bi_parse_double"; pty = g->i8ptr; rt = g->dbl; }
        else if (d.ty->kind == TY_INT)   { name = "lume_bi_float";        pty = g->i64;   rt = g->dbl; }
        break;
    case TY_STRING:
        if (d.ty->kind == TY_INT)        { name = "lume_bi_str_i64";      pty = g->i64;   rt = g->i8ptr; }
        else if (d.ty->kind == TY_FLOAT) { name = "lume_bi_str_double";   pty = g->dbl;   rt = g->i8ptr; }
        else if (d.ty->kind == TY_BOOL)  { name = "lume_bi_str_bool";     pty = g->i64;   rt = g->i8ptr; }
        else if (d.ty->kind == TY_ANY)   { name = "lume_slot_str_scalar"; pty = g->i8ptr; rt = g->i8ptr; }
        else if (d.ty->kind == TY_LIST ||
                 (d.ty->kind == TY_STRUCT && !d.ty->name))
                                        { name = "lume_rt_to_json_obj";  pty = g->i8ptr; rt = g->i8ptr; }
        break;
    case TY_BOOL:
        /* A bool accessor's default crosses by its own truthiness — the
         * same helpers the direct bool() cast dispatches to (value.c
         * value_truthy), answering in the interpreter's bool
         * representation (i64). */
        if (d.ty->kind == TY_INT)        { name = "lume_bi_bool_i";      pty = g->i64;   rt = g->i64; }
        else if (d.ty->kind == TY_STRING){ name = "lume_bi_bool_s";      pty = g->i8ptr; rt = g->i64; }
        else if (d.ty->kind == TY_FLOAT) { name = "lume_bi_bool_f";      pty = g->dbl;   rt = g->i64; }
        else if (d.ty->kind == TY_ANY)   { name = "lume_bi_bool_slot";   pty = g->i8ptr; rt = g->i64; }
        else if (d.ty->kind == TY_LIST ||
                 (d.ty->kind == TY_STRUCT && !d.ty->name))
                                        { name = "lume_bi_bool_obj";    pty = g->i8ptr; rt = g->i64; }
        break;
    default: break;
    }
    if (!name)
        ERRV(g, "line %zu: accessor default cannot convert to %s",
             line, src_type_name(rty));

    LLVMValueRef v[1] = { d.v };
    if (d.ty->kind == TY_BOOL && pty == g->i64)
        v[0] = LLVMBuildZExt(g->ab, d.v, g->i64, "boolarg");
    LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(rt, &pty, 1, 0),
                                    rt_decl(g, name, rt, &pty, 1), v, 1, "b");
    if (!r) ERRV(g, "line %zu: accessor default failed to lower", line);
    return val_make(rty, r);
}

/* str/int/float/bool accessor emission: int(m, "k"[, d]) and friends —
 * the interpreter's value_from_map + native_int/native_float/
 * native_str/native_bool (src/builtins.c), where the answer is ALWAYS
 * the cast's own type no matter what the field holds or what the
 * default is. That is why this exists next to emit_get_call instead of
 * routing through it: there, a default whose type differs from the
 * key's declared shape is refused (a get() default of the wrong type
 * would read the slot through the wrong getter), but for an accessor a
 * mismatched default is the normal case — `int(acc, "n", 0)` reading
 * the string "42" is the point of the sugar. The runtime helpers
 * lume_map_acc_* / lume_slot_acc_* (src/rt.c) carry the interpreter's
 * whole table, so neither the field's static type nor the default's
 * type picks the flavour here. Kept in step with the text emitter's
 * copy in codegen_call.c. */
static Val emit_acc_call(CG *g, Node *mnode, Node *knode, Node *dnode,
                         bool is_str, bool is_float, bool is_bool,
                         bool is_any, size_t line)
{
    Val m = cg_expr(g, mnode);
    Val k = cg_expr(g, knode);
    Val d = dnode ? cg_expr(g, dnode) : (Val){ NULL, NULL };
    if (!m.v || !k.v)
        ERRV(g, "line %zu: accessor needs a map and a key", line);

    /* A named struct is a raw GEP struct with no runtime map header, so
     * the helper would read its first field as the header — the same
     * boxing get() does before its getters run. An any receiver is
     * already the boxed slot the slot helpers unpack. */
    if (!is_any && m.ty && m.ty->name) {
        struct_addr(g, &m);
        Val mm = emit_struct_to_map(g, m.v, m.ty);
        if (!mm.v)
            ERRV(g, "line %zu: accessor cannot read struct '%s'",
                 line, m.ty->name);
        m.v = mm.v;
        m.ty = mm.ty;
    }

    /* The helpers answer the cast's own type; bool answers the
     * interpreter's bool representation (i64), narrowed to i1 below
     * like the direct bool() cast does. */
    Type *rty = is_str ? type_prim(TY_STRING)
             : is_float ? type_prim(TY_FLOAT)
                        : type_prim(TY_INT);
    const char *fn = is_str ? (is_any ? "lume_slot_acc_s" : "lume_map_acc_s")
                   : is_float ? (is_any ? "lume_slot_acc_f" : "lume_map_acc_f")
                   : is_bool ? (is_any ? "lume_slot_acc_b" : "lume_map_acc_b")
                             : (is_any ? "lume_slot_acc_i" : "lume_map_acc_i");

    if (d.v) d = acc_default(g, is_bool ? type_prim(TY_BOOL) : rty, d, line);
    if (g->err[0]) return (Val){ NULL, NULL };

    LLVMTypeRef ats[3] = { g->i8ptr, g->i8ptr, ty_of(g, rty) };
    LLVMValueRef vs[3] = { m.v, k.v, d.v ? d.v : get_zero_default(g, rty) };
    Val r = rt_call(g, rty, fn, 3, ats, vs);
    if (!r.v) ERRV(g, "line %zu: accessor failed", line);
    if (is_bool) {
        LLVMValueRef b = LLVMBuildICmp(g->ab, LLVMIntNE, r.v,
                                       LLVMConstInt(g->i64, 0, 0), "accb");
        if (!b) ERRV(g, "line %zu: accessor failed", line);
        return val_make(type_prim(TY_BOOL), b);
    }
    return r;
}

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

static Val cg_call(CG *g, Node *n)
{
    AT(g);

    /* run(): hand control to the native server loop (blocking; mirrors
     * codegen_call.c). */
    if (n->as.call.callee && n->as.call.callee->type == N_VAR &&
        strcmp(n->as.call.callee->as.var.name, "run") == 0) {
        if (n->as.call.argc != 0)
            ERRV(g, "line %zu: run() takes no arguments", n->line);
        LLVMBuildCall2(g->ab,
                       LLVMFunctionType(g->void_ty, NULL, 0, 0),
                       rt_decl(g, "lume_srv_run", g->void_ty, NULL, 0),
                       NULL, 0, "");
        return val_make(type_prim(TY_NULL), LLVMConstNull(g->i8ptr));
    }

    if (n->as.call.callee && n->as.call.callee->type == N_VAR &&
        strcmp(n->as.call.callee->as.var.name, "print") == 0) {
        if (n->as.call.argc != 1)
            ERRV(g, "line %zu: print() takes exactly one argument", n->line);
        return cg_print(g, n, cg_expr(g, n->as.call.args[0]));
    }

    /* Native server handler: get(req.query_params, key, default?) lowers to
     * lume_srv_qp with the handler's query FFI argument (mirrors
     * codegen_call.c's in-handler branch). */
    if (g->in_handler && n->as.call.callee &&
        n->as.call.callee->type == N_VAR &&
        strcmp(n->as.call.callee->as.var.name, "get") == 0) {
        Node *a0 = n->as.call.argc >= 1 ? n->as.call.args[0] : NULL;
        int qp = a0 && a0->type == N_MEMBER && a0->as.member.obj &&
                 a0->as.member.obj->type == N_VAR &&
                 strcmp(a0->as.member.obj->as.var.name, g->hreq) == 0 &&
                 strcmp(a0->as.member.name, "query_params") == 0;
        if (!qp)
            ERRV(g, "line %zu: native server: get() must be called on "
                    "req.query_params", n->line);
        if (n->as.call.argc < 2 || n->as.call.argc > 3)
            ERRV(g, "line %zu: get() takes (query_params, key, default?)",
                 n->line);
        Node *a1 = n->as.call.args[1];
        if (!(a1->type == N_LITERAL && a1->as.lit.kind == LIT_STR))
            ERRV(g, "line %zu: native server: get() key must be a string "
                    "literal", n->line);
        const char *kt = a1->as.lit.text;
        size_t kl = (size_t)a1->as.lit.len;
        if (kl >= 2 && kt[0] == '"' && kt[kl - 1] == '"') { kt++; kl -= 2; }
        LLVMValueRef key = cg_string_val(g, kt, (int)kl);
        LLVMValueRef dflt;
        if (n->as.call.argc == 3) {
            Node *a2 = n->as.call.args[2];
            if (!(a2->type == N_LITERAL && a2->as.lit.kind == LIT_STR))
                ERRV(g, "line %zu: native server: get() default must be a "
                        "string literal", n->line);
            const char *dt = a2->as.lit.text;
            size_t dl = (size_t)a2->as.lit.len;
            if (dl >= 2 && dt[0] == '"' && dt[dl - 1] == '"') { dt++; dl -= 2; }
            dflt = cg_string_val(g, dt, (int)dl);
        } else {
            dflt = LLVMConstNull(g->i8ptr);
        }
        /* query string = SrvReq field 2; reuse the struct registration from
         * cg_handler_req_field. */
        LLVMTypeRef srv = LLVMGetTypeByName(g->mod, "struct.SrvReq");
        if (!srv) {
            srv = LLVMStructCreateNamed(g->ctx, "struct.SrvReq");
            LLVMTypeRef els[6] = { g->i8ptr, g->i8ptr, g->i8ptr, g->i8ptr,
                                   g->i64, g->i8ptr };
            LLVMStructSetBody(srv, els, 6, 0);
        }
        Asg *req = asg_find(&g->locals, g->hreq, n->line);
        if (!req || !req->slot)
            ERRV(g, "line %zu: internal: req parameter missing", n->line);
        LLVMValueRef rp = LLVMBuildBitCast(g->ab, req->slot,
                                           LLVMPointerType(srv, 0), "rp");
        LLVMValueRef idxv[2] = { LLVMConstInt(g->i32, 0, 0),
                                 LLVMConstInt(g->i32, 2, 0) };
        LLVMValueRef gp = LLVMBuildInBoundsGEP2(g->ab, srv, rp, idxv, 2, "rq");
        LLVMValueRef q = LLVMBuildLoad2(g->ab, g->i8ptr, gp, "rqv");
        LLVMTypeRef qpt[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
        LLVMValueRef qa[3] = { q, key, dflt };
        LLVMValueRef call = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i8ptr, qpt, 3, 0),
                rt_decl(g, "lume_srv_qp", g->i8ptr, qpt, 3),
                qa, 3, "qp");
        return val_make(type_prim(TY_STRING), call);
    }

    /* Native server handler: int(...) — string/number to i64 via atoi
     * (mirrors codegen_call.c's in-handler branch). */
    if (g->in_handler && n->as.call.callee &&
        n->as.call.callee->type == N_VAR &&
        strcmp(n->as.call.callee->as.var.name, "int") == 0) {
        if (n->as.call.argc != 1)
            ERRV(g, "line %zu: int() takes one argument", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v) ERRV(g, "line %zu: bad int() operand", n->line);
        if (a.ty && a.ty->kind == TY_INT) return a;
        LLVMValueRef call = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, &g->i8ptr, 1, 0),
                rt_decl(g, "lume_srv_atoi", g->i64, &g->i8ptr, 1),
                &a.v, 1, "atoi");
        return val_make(type_prim(TY_INT), call);
    }

    Sig *s = NULL;
    const char *name = NULL;
    Node *callee = n->as.call.callee;
    if (callee && callee->type == N_MEMBER && callee->as.member.obj &&
        callee->as.member.obj->type == N_VAR) {
        /* ns member call: policy.decide(...) — the module signature injected
         * by codegen_infer_signatures_multi resolves under "<ns>.<name>"; the
         * call emits against the module function's own symbol (@L_<fname>),
         * which cg_function defines under its source name. */
        char qname[512];
        snprintf(qname, sizeof qname, "%s.%s",
                 callee->as.member.obj->as.var.name, callee->as.member.name);
        s = sig_find(&g->sigs, qname);
        if (!s)
            ERRV(g, "line %zu: call to unknown function '%s'", n->line, qname);
        name = s->node ? (s->node->as.func.cname ? s->node->as.func.cname
                                                 : s->node->as.func.name)
                       : qname;
    } else {
        if (!callee || callee->type != N_VAR)
            ERRV(g, "line %zu: only direct calls to named functions are supported", n->line);

        /* A closure-valued variable: `f(3)` where f was bound to a lambda. The
         * variable's TY_FUNC type carries the back-pointer to the lambda node
         * the signature pass pinned; a plain named-function reference has no
         * back-pointer and falls through to the sig_find path below. */
        {
            Type *ct = infer_node_type(g, callee);
            if (ct && ct->kind == TY_FUNC && ct->func &&
                ct->func->type == N_FUNC_LIT)
                return cg_clo_call(g, n, ct->func);
            /* fn-annotated value without a lambda back-pointer — a fn-typed
             * parameter or return. Indirect call driven by the annotation's
             * own signature (语言演进提案 P0-1, 2026-11-01); the interpreter
             * already accepted these. */
            if (ct && ct->kind == TY_FUNC && !ct->func)
                return cg_annotated_fn_call(g, n, ct);
        }

        name = callee->as.var.name;
        s = NULL;
        if (g->cur_ns) {
            /* Inside a module function, a plain call spells the bare name but
             * the multi-file signature table registered it under "<ns>.<name>"
             * (see llvm_cg_emit_ir_multi pass 1); resolve the module key first,
             * then fall back to the bare name (entry functions / builtins). */
            char qname[512];
            snprintf(qname, sizeof qname, "%s.%s", g->cur_ns, name);
            s = sig_find(&g->sigs, qname);
        }
        if (!s) s = sig_find(&g->sigs, name);
        if (!s) {
            /* Only after sig_find: a script that shadows a builtin with its own
             * function must still call the script's. */
            Val bv = cg_builtin(g, n);
            if (bv.v) return bv;
            ERRV(g, "line %zu: call to unknown function '%s'", n->line, name);
        }
    }
    /* pass 1.6 stamps a module-qualified cname (m<idx>_<name>) onto imported
     * module top-level functions; definitions emit under that cname, so a bare
     * call inside a module body targets the same symbol (mirrors
     * codegen_call.c). Entry functions keep their source name (cname NULL). */
    if (s->node && s->node->as.func.cname)
        name = s->node->as.func.cname;
    if (n->as.call.argc < s->required || n->as.call.argc > s->arity) {
        if (s->required == s->arity)
            ERRV(g, "line %zu: '%s' expects %d argument(s), got %d",
                 n->line, name, s->arity, n->as.call.argc);
        else
            ERRV(g, "line %zu: '%s' expects %d to %d argument(s), got %d",
                 n->line, name, s->required, s->arity, n->as.call.argc);
    }

    LLVMTypeRef rty = ty_of(g, s->ret);
    /* Named struct returns need their aggregate defined; anonymous ones are
     * heap maps (i8*) and need nothing (mirrors codegen_call.c). */
    if (s->ret && s->ret->kind == TY_STRUCT && s->ret->name &&
        !sdef_find(&g->structs, s->ret->name))
        ERRV(g, "line %zu: '%s' returns a struct this backend cannot build", n->line, name);

    /* A call needs the callee's *symbol* to exist, and bodies are emitted in
     * source order: IR text declares by name the moment it sees a call, but
     * through the C API a forward call (the usual shape — main calling a
     * helper defined below it) has to create it here. cg_function adds the
     * same name and signature later, which returns this symbol and attaches
     * the body to it. */
    {
        char fname[160];
        if (snprintf(fname, sizeof fname, "L_%s", name) >= (int)sizeof fname)
            ERRV(g, "line %zu: function name too long for symbol: '%s'", n->line, name);
        if (!LLVMGetNamedFunction(g->mod, fname)) {
            LLVMTypeRef *pts = (LLVMTypeRef *)xmalloc(
                sizeof(LLVMTypeRef) * (s->arity > 0 ? (size_t)s->arity : 1));
            for (int i = 0; i < s->arity; i++)
                pts[i] = ptr_of(g, s->params ? s->params[i] : NULL);
            LLVMTypeRef ft = LLVMFunctionType(rty ? rty : g->void_ty,
                                              s->arity > 0 ? pts : NULL,
                                              (unsigned)s->arity, 0);
            LLVMAddFunction(g->mod, fname, ft);
            free(pts);
        }
    }

    /* Arguments are evaluated first, so a type error cannot leave a half-built
     * call behind. */
    int argc = n->as.call.argc;
    LLVMValueRef *avs = (LLVMValueRef *)xmalloc(sizeof(LLVMValueRef) * (argc > 0 ? argc : 1));
    LLVMTypeRef *ats = (LLVMTypeRef *)xmalloc(sizeof(LLVMTypeRef) * (argc > 0 ? argc : 1));
    for (int i = 0; i < argc; i++) {
        /* Pin each argument's expected type to the parameter's, so a
         * struct/tuple literal in argument position resolves to the
         * parameter's declared type — the same rule the type checker applies
         * (ck_expr(arg, callee_t->types[i]) in typecheck_expr.c) and the same
         * pinning codegen_call.c's copy of this loop makes. Without this an
         * unannotated `(7, 9)` passed to a `T2` parameter would stay an
         * anonymous runtime map while the callee's body reads declared fields
         * off a %T2 aggregate. */
        Type *prev = g->expect;
        g->expect = s->params ? s->params[i] : NULL;
        Val a = cg_expr(g, n->as.call.args[i]);
        g->expect = prev;
        avs[i] = a.v;
        if (a.ty && a.ty->kind == TY_STRUCT && !struct_is_addr(a.v)) {
            /* An aggregate (an insertvalue chain) has to be materialised into
             * a stack slot before it can travel as a pointer. An address that
             * already is one — a struct variable — is passed straight through:
             * storing it into a slot again would build a `%Point**` and the
             * callee would read the pointer instead of the struct. */
            LLVMValueRef slot = LLVMBuildAlloca(g->ab, ty_of(g, a.ty), "sa");
            LLVMBuildStore(g->ab, a.v, slot);
            a.v    = slot;
            ats[i] = ptr_of(g, a.ty);
        } else {
            ats[i] = ptr_of(g, a.ty);
        }
        avs[i] = a.v;
        if (!ats[i]) ERRV(g, "line %zu: bad argument type for '%s'", n->line, name);
    }

    /* Defaults: fill the omitted trailing params so the fixed-arity callee
     * gets every argument. On error g->err already holds the message. */
    int total_args = llvm_fill_defaults(g, s, n->as.call.argc, &avs, &ats,
                                        name, n->line);
    if (total_args < 0) {
        free(ats); free(avs);
        return (Val){ NULL, NULL };
    }

    char fname[160];
    if (snprintf(fname, sizeof fname, "L_%s", name) >= (int)sizeof fname)
        ERRV(g, "line %zu: function name too long for symbol: '%s'", n->line, name);
    LLVMValueRef fcallee = LLVMGetNamedFunction(g->mod, fname);
    if (!fcallee) ERRV(g, "line %zu: '%s' was never defined", n->line, name);

    /* The call type is rebuilt from the signature rather than read back off the
     * callee: LLVMGetElementType(LLVMTypeOf(callee)) no longer yields the
     * function type on LLVM ≥ 20 (opaque pointers), and a wrong call type is
     * reported by the verifier as "Incorrect number of arguments", which
     * points nowhere near the real mistake. Going through the same helpers
     * cg_function used guarantees the two agree. */
    if (s->arity > 64)
        ERRV(g, "line %zu: '%s' has too many parameters", n->line, name);
    LLVMTypeRef pt[65];
    for (int i = 0; i < s->arity; i++)
        pt[i] = ptr_of(g, s->params ? s->params[i] : NULL);
    LLVMTypeRef ft = LLVMFunctionType(rty ? rty : g->void_ty,
                                      s->arity > 0 ? pt : NULL,
                                      (unsigned)s->arity, 0);

    /* The result, not an undef: handing back an undef placeholder here is what
     * turns `n * fact(n - 1)` into `mul i64 %v, undef` and quietly produces
     * wrong numbers instead of a failed build. A void call still has a value
     * (the call instruction); its type is what tells callers to ignore it. */
    /* A void call must stay anonymous (the verifier rejects a call with a name
     * that returns nothing) and the name slot must not be NULL (this libLLVM
     * segfaults on it), so an empty string is the only safe spelling — see the
     * L_top call in llvm_codegen_module. */
    LLVMValueRef res = LLVMBuildCall2(g->ab, ft, fcallee, avs,
                                      (unsigned)total_args, s->ret ? "c" : "");
    free(ats); free(avs);
    if (!res) ERRV(g, "line %zu: failed to emit the call to '%s'", n->line, name);
    /* Only the captured call survives past cg_function: it is the value the
     * synthetic top body returns, and from there the entry's exit status. */
    if (g->capture_main && rty && strcmp(name, "main") == 0)
        g->exit_val = res;

    /* `f()?` — see the matching block in cg_call() in codegen_expr.c for why
     * this has to branch rather than read `ok` directly. Kept in step with that
     * copy deliberately: the two emitters are separate implementations of one
     * lowering, and a change made to only one of them shows up as a backend
     * that accepts what the other rejects. */
    if (n->as.call.propagate) {
        Type *payload = s->ret ? s->ret->elem : NULL;
        if (!payload || payload->kind == TY_ANY)
            ERRV(g, "line %zu: '?' needs '%s' to return at least one "
                    "{ ok: <value> } whose type is known", n->line, name);
        const char *get_fn = map_get_fn(payload);
        if (!get_fn)
            ERRV(g, "line %zu: '?' cannot unwrap a payload of type '%s'",
                 n->line, src_type_name(payload));

        /* Same three-block shape the short-circuit and/or lowering uses: park
         * the payload in an alloca rather than a phi, which is what the rest of
         * this emitter does for every local. The `err` block returns the Result
         * unchanged -- `?` moves the failure out of this function, it does not
         * rewrite it -- and the join block reads the payload back. */
        LLVMTypeRef pty   = ty_of(g, payload);
        LLVMValueRef slot = LLVMBuildAlloca(g->ab, pty, "prop");

        LLVMBasicBlockRef bb_err = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "prop_err");
        LLVMBasicBlockRef bb_ok  = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "prop_ok");
        LLVMBasicBlockRef bb_end = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "prop_end");

        LLVMValueRef errk = cg_string_val(g, "err", 3);
        LLVMValueRef has  = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, (LLVMTypeRef[]){ g->i8ptr, g->i8ptr }, 2, 0),
                rt_decl(g, "lume_map_has", g->i64,
                        (LLVMTypeRef[]){ g->i8ptr, g->i8ptr }, 2),
                (LLVMValueRef[]){ res, errk }, 2, "has");
        LLVMValueRef cond = LLVMBuildICmp(g->ab, LLVMIntNE, has,
                                          LLVMConstInt(g->i64, 0, 0), "iserr");
        if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, cond, bb_err, bb_ok);

        g->cur = bb_err; AT(g);
        if (!DONE(g->cur)) LLVMBuildRet(g->ab, res);
        if (!DONE(g->cur)) LLVMBuildBr(g->ab, bb_end);

        g->cur = bb_ok; AT(g);
        LLVMTypeRef ats[3] = { g->i8ptr, g->i8ptr, pty };
        LLVMValueRef dflt = payload->kind == TY_FLOAT ? LLVMConstReal(pty, 0.0)
                            : pty == g->i8ptr         ? LLVMConstNull(g->i8ptr)
                                                     : LLVMConstInt(pty, 0, 0);
        LLVMValueRef okk = cg_string_val(g, "ok", 2);
        LLVMValueRef pay = LLVMBuildCall2(g->ab,
                LLVMFunctionType(pty, ats, 3, 0),
                rt_decl(g, get_fn, pty, ats, 3),
                (LLVMValueRef[]){ res, okk, dflt }, 3, "p");
        if (!DONE(g->cur)) LLVMBuildStore(g->ab, pay, slot);
        if (!DONE(g->cur)) LLVMBuildBr(g->ab, bb_end);

        g->cur = bb_end; AT(g);
        return val_make(payload, LLVMBuildLoad2(g->ab, pty, slot, "pv"));
    }

    /* A call to a function with no return type yields null when its result
     * is used as a value (the interpreter's answer, and the text emitter's
     * — see cg_clo_call above). */
    if (!s->ret)
        return val_make(type_prim(TY_NULL), LLVMConstNull(g->i8ptr));
    return val_make(s->ret, res);
}

/* Returns the stored value: `p.x = e` is both a statement and an expression,
 * and the parser wraps a bare `p.x = e;` in an expr-stmt, so the store has to
 * be reachable from cg_expr too. */
static Val cg_assign_mem(CG *g, Node *n)
{
    AT(g);
    /* The node carries no type: the parser's assign_mem is only {obj, name,
     * value}, so the struct spelling comes from the object's own type.
     * Reading n->as.member.type here would read the value node through a
     * Type * and compare garbage against the struct names. */
    Val obj = cg_expr(g, n->as.assign_mem.obj);
    Type *st = obj.ty;
    /* P20-5: anonymous struct = runtime map (i8*), no struct_addr / gep.
     * Lower a new-member assignment onto the same lume_map_put_* a put()
     * call uses, so interpreter / IR-text / LLVM all agree. */
    if (st && st->kind == TY_STRUCT && !st->name) {
        Val val = cg_expr(g, n->as.assign_mem.value);
        const char *fn = map_put_fn(val.ty);
        if (!obj.v || !val.v || !fn)
            ERRV(g, "line %zu: cannot assign map member '%s'",
                 n->line, n->as.assign_mem.name);
        if (val.ty->kind == TY_BOOL)
            val = coerce(g, type_prim(TY_INT), val, n->line);
        LLVMValueRef key = cg_string_val(g, n->as.assign_mem.name,
                                         (int)strlen(n->as.assign_mem.name));
        LLVMTypeRef ats[3] = { g->i8ptr, g->i8ptr, ty_of(g, val.ty) };
        LLVMValueRef vs[3] = { obj.v, key, val.v };
        Val r = rt_call(g, type_prim(TY_INT), fn, 3, ats, vs);
        if (!r.v) ERRV(g, "line %zu: map member assign failed", n->line);
        return obj;
    }
    struct_addr(g, &obj);
    if (!st || st->kind != TY_STRUCT)
        ERRV(g, "line %zu: field '%s' on a non-struct value",
             n->line, n->as.assign_mem.name);
    int idx = struct_field_idx(g, st->name, n->as.assign_mem.name);
    if (idx < 0) ERRV(g, "line %zu: unknown field '%s' on '%s'",
                      n->line, n->as.assign_mem.name, st->name);

    Val val = cg_expr(g, n->as.assign_mem.value);

    Type *fty = struct_field_type(g, st->name, idx);
    if (!fty || !ty_of(g, fty))
        ERRV(g, "line %zu: field '%s' has no codegen type", n->line, n->as.assign_mem.name);

    LLVMValueRef p = gep_field(g, st, obj.v, idx);
    if (!p) ERRV(g, "line %zu: cannot take the address of '%s'", n->line, n->as.assign_mem.name);
    LLVMBuildStore(g->ab, val.v, p);
    return val;
}
