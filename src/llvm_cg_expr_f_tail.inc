/* ============================================================================
 * llvm_cg_expr_f_tail.inc — if-let, member field typing, coerce, list_at
 *
 * A fragment of llvm_cg_expr.inc, itself textually included by
 * llvm_codegen.c: one translation unit, no separate compilation. Editing
 * here is editing the LLVM backend's expression surface.
 * ========================================================================== */

/* `if let P [| P] = value { then } [else ...] }` — the libLLVM mirror of
 * cg_if_let() in codegen_expr.c: one arm's worth of pattern blocks, the
 * first hit binds and runs the then-branch, a miss runs the else-branch.
 * Binds are block-scoped (registered around the then-branch, truncated
 * after). No guards in this form. */
static void cg_if_let(CG *g, Node *n)
{
    AT(g);
    Val v = cg_expr(g, n->as.iflet.value);
    if (!v.v) ERRX(g, "line %zu: bad if-let value", n->line);

    LLVMValueRef dollark = cg_string_val(g, "$", 1);
    LLVMTypeRef gats[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
    LLVMValueRef tag = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, gats, 3, 0),
            rt_decl(g, "lume_map_get_s", g->i8ptr, gats, 3),
            (LLVMValueRef[]){ v.v, dollark, LLVMConstNull(g->i8ptr) }, 3, "tag");

    MatchPat *p0 = &n->as.iflet.pats[0];
    if (p0->bindc > MATCH_BIND_MAX)
        ERRX(g, "line %zu: too many if-let bindings (max %d)",
             n->line, MATCH_BIND_MAX);
    LLVMValueRef bslots[MATCH_BIND_MAX];
    for (int kb = 0; kb < p0->bindc; kb++) {
        Type *bt = p0->vfield_types ? p0->vfield_types[kb] : NULL;
        LLVMTypeRef blt = bt ? ty_of(g, bt) : NULL;
        if (!blt)
            ERRX(g, "line %zu: if-let binding '%s' has no codegen type",
                 n->line, p0->binds[kb]);
        bslots[kb] = LLVMBuildAlloca(g->ab, blt, p0->binds[kb]);
    }

    LLVMBasicBlockRef lt = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "ilt");
    LLVMBasicBlockRef lel = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "ielse");
    LLVMBasicBlockRef lend = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "iend");

    for (int pi = 0; pi < n->as.iflet.patc; pi++) {
        MatchPat *pat = &n->as.iflet.pats[pi];
        bool last_pat = pi == n->as.iflet.patc - 1;
        LLVMBasicBlockRef lpb =
            LLVMAppendBasicBlockInContext(g->ctx, g->fn, "ipat");
        LLVMBasicBlockRef lmiss = last_pat ? lel
            : LLVMAppendBasicBlockInContext(g->ctx, g->fn, "imiss");
        if (strcmp(pat->vname, "_") == 0) {
            if (!DONE(g->cur)) LLVMBuildBr(g->ab, lpb);
        } else {
            LLVMValueRef patk = cg_string_val(g, pat->vname,
                                              strlen(pat->vname));
            LLVMValueRef eq64 = LLVMBuildCall2(g->ab,
                    LLVMFunctionType(g->i64, gats, 2, 0),
                    rt_decl(g, "lume_str_eq", g->i64,
                            (LLVMTypeRef[]){ g->i8ptr, g->i8ptr }, 2),
                    (LLVMValueRef[]){ tag, patk }, 2, "eq");
            LLVMValueRef eq = LLVMBuildICmp(g->ab, LLVMIntNE, eq64,
                                            LLVMConstInt(g->i64, 0, 0), "isv");
            if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, eq, lpb, lmiss);
        }

        g->cur = lpb; AT(g);
        for (int kb = 0; kb < pat->bindc; kb++) {
            Type *bt = pat->vfield_types ? pat->vfield_types[kb] : NULL;
            const char *gfn = map_get_fn(bt);
            if (!gfn)
                ERRX(g, "line %zu: if-let binding '%s' payload must be int, "
                        "float, string or bool", n->line, pat->binds[kb]);
            LLVMTypeRef call_ty = ty_of(g, bt);
            if (bt->kind == TY_BOOL) call_ty = g->i64;
            LLVMValueRef fk = cg_string_val(g, pat->vfields[kb],
                                            strlen(pat->vfields[kb]));
            LLVMTypeRef pf[3] = { g->i8ptr, g->i8ptr, call_ty };
            LLVMValueRef dflt = bt->kind == TY_FLOAT
                                  ? LLVMConstReal(ty_of(g, bt), 0.0)
                                : call_ty == g->i8ptr
                                  ? LLVMConstNull(g->i8ptr)
                                  : LLVMConstInt(call_ty, 0, 0);
            LLVMValueRef pv = LLVMBuildCall2(g->ab,
                    LLVMFunctionType(call_ty, pf, 3, 0),
                    rt_decl(g, gfn, call_ty, pf, 3),
                    (LLVMValueRef[]){ v.v, fk, dflt }, 3, "pv");
            if (bt->kind == TY_BOOL)
                pv = LLVMBuildICmp(g->ab, LLVMIntNE, pv,
                                   LLVMConstInt(g->i64, 0, 0), "pb");
            LLVMBuildStore(g->ab, pv, bslots[kb]);
        }
        if (!DONE(g->cur)) LLVMBuildBr(g->ab, lt);
        if (lmiss != lel) { g->cur = lmiss; AT(g); }
    }

    g->cur = lt; AT(g);
    int saved_n = g->locals.n;
    for (int kb = 0; kb < p0->bindc; kb++)
        asg_push(&g->locals, p0->binds[kb],
                 p0->vfield_types ? p0->vfield_types[kb] : NULL,
                 bslots[kb], n->line);
    cg_stmt(g, n->as.iflet.then);
    asg_truncate(&g->locals, saved_n);
    if (!DONE(g->cur)) LLVMBuildBr(g->ab, lend);

    g->cur = lel; AT(g);
    if (n->as.iflet.els) cg_stmt(g, n->as.iflet.els);
    if (!DONE(g->cur)) LLVMBuildBr(g->ab, lend);

    g->cur = lend; AT(g);
}

/* The static type of `expr.field` without emitting anything. The entry-block
 * alloca pass runs before any statement is emitted, so a `for (v in bag.xs)`
 * has to be able to answer "what type is v" from the field's declared type —
 * otherwise the loop variable is registered untyped and LLVMBuildAlloca is
 * handed a NULL type. */
static Type *member_field_type(CG *g, Node *n)
{
    /* Native server handler: req.<field> types are the SrvReq FFI contract
     * (mirrors the shared member_field_type in codegen_lit.c) — the handler
     * parameter has no declared struct type, so the generic path below would
     * return NULL and `let m = req.method` could not infer. */
    if (g->in_handler && n->as.member.obj &&
        n->as.member.obj->type == N_VAR &&
        strcmp(n->as.member.obj->as.var.name, g->hreq) == 0) {
        const char *f = n->as.member.name;
        if (strcmp(f, "method") == 0 || strcmp(f, "path") == 0 ||
            strcmp(f, "query") == 0 || strcmp(f, "body") == 0)
            return type_prim(TY_STRING);
        if (strcmp(f, "body_len") == 0) return type_prim(TY_INT);
        if (strcmp(f, "query_params") == 0) return type_prim(TY_STRING);
        /* req.user — the authenticated subject — and any other FFI field
         * the runtime exposes default to string. */
        return type_prim(TY_STRING);
    }
    /* req.query_params.<key>: the two-hop member is a query-parameter lookup
     * whose value is always a string (see the cg_member branch above). */
    if (g->in_handler && n->as.member.obj &&
        n->as.member.obj->type == N_MEMBER &&
        n->as.member.obj->as.member.obj &&
        n->as.member.obj->as.member.obj->type == N_VAR &&
        strcmp(n->as.member.obj->as.member.obj->as.var.name, g->hreq) == 0 &&
        strcmp(n->as.member.obj->as.member.name, "query_params") == 0)
        return type_prim(TY_STRING);

    Type *t = infer_node_type(g, n->as.member.obj);
    if (t && t->kind == TY_STRUCT) {
        if (t->name) {
            int idx = struct_field_idx(g, t->name, n->as.member.name);
            if (idx >= 0) return struct_field_type(g, t->name, idx);
        } else {
            /* A runtime map: prefer the member shape infer_node_type put on
             * the map-literal / get() result, so `{ a: 1 }.a` and
             * get(resources, res).actions are readable without the checker
             * having seen the read; fall back to the type the checker
             * recorded (mirrors codegen_lit.c's member_field_type). */
            for (int i = 0; i < t->count; i++)
                if (t->names[i] && strcmp(t->names[i], n->as.member.name) == 0)
                    return t->types[i];
            return n->as.member.type;
        }
    }
    return NULL;
}

static Val coerce(CG *g, Type *to, Val v, size_t line)
{
    if (!to || !v.ty || to == v.ty) return v;

    /* `null` is representable natively as an opaque i8* null pointer, and the
     * type checker lets it stand in for any type (`type_compat`: "all types
     * nullable"). But the pointer has no scalar meaning: without this guard
     * the ptrtoint/intcast edges below turned a null into 0 (or false), so
     * `let x: int = null; print(x)` printed a confident, wrong 0 where the
     * interpreter printed `null`. Reject it instead -- silently substituting a
     * value is worse than refusing to compile. Pointer-shaped targets
     * (string/list/struct) stay legal; lume_print_str and friends absorb the
     * null. */
    if (v.ty->kind == TY_NULL && to->kind != TY_STRING && to->kind != TY_LIST &&
        to->kind != TY_STRUCT && to->kind != TY_ANY && to->kind != TY_ENUM)
        ERRV(g, "line %zu: cannot use 'null' as a %s value in the native backend",
             line, src_type_name(to));

    LLVMTypeRef tt = ty_of(g, to);
    LLVMTypeRef vt = ty_of(g, v.ty);
    if (!tt || !vt || tt == vt) return v;

    AT(g);
    LLVMValueRef r;
    if (vt == g->i1 && tt == g->i64)       r = LLVMBuildZExt(g->ab, v.v, tt, "co");
    else if (vt == g->i64 && tt == g->i1)  r = LLVMBuildICmp(g->ab, LLVMIntNE, v.v,
                                                              LLVMConstInt(g->i64, 0, 0), "co");
    else if (vt == g->i64 && tt == g->dbl) r = LLVMBuildSIToFP(g->ab, v.v, tt, "co");
    else if (vt == g->dbl && tt == g->i64) r = LLVMBuildFPToSI(g->ab, v.v, tt, "co");
    else if (vt == g->i8ptr && tt == g->i64) r = LLVMBuildPtrToInt(g->ab, v.v, tt, "co");
    else if (vt == g->i64 && tt == g->i8ptr) r = LLVMBuildIntToPtr(g->ab, v.v, tt, "co");
    else r = LLVMBuildIntCast2(g->ab, v.v, tt, 1, "co");
    if (!r) ERRV(g, "line %zu: cannot convert this value", line);
    return val_make(to, r);
}

/* Which element accessor reads a list whose element type is `ty`. */
static const char *list_at_fn(Type *ty)
{
    if (!ty) return NULL;
    switch (ty->kind) {
    case TY_FLOAT:  return "lume_list_at_f";
    case TY_STRING: return "lume_list_at_s";
    case TY_INT:
    case TY_BOOL:   return "lume_list_at_i";
    /* Same branch as codegen_stmt.c's shared copy: an enum value is the
     * opaque i8* at_obj hands back, and the loop variable keeps its enum
     * type so print/match dispatch stay correct. A nested list element is
     * the same opaque i8* — `map((xs) => ..., [[1,2],[3,4]])` reads each
     * inner list as an object. */
    case TY_ENUM:
    case TY_LIST:   return "lume_list_at_obj";
    /* Same branch as codegen_stmt.c's shared copy: an `any` element (a
     * str_match / json row) is read back boxed as its own tag —
     * lume_list_at_slot returns a LumeSlot* so the caller's get/print
     * chain keeps the same boxed representation the slot getters use. */
    case TY_ANY:    return "lume_list_at_slot";
    default:        return NULL;
    }
}
