/* ============================================================================
 * llvm_cg_expr_e_collections.inc — index, ctor and match
 *
 * A fragment of llvm_cg_expr.inc, itself textually included by
 * llvm_codegen.c: one translation unit, no separate compilation. Editing
 * here is editing the LLVM backend's expression surface.
 * ========================================================================== */

/* `m["k"]` / `l[0]`.
 *
 * Lowered the same way as the text backend: index first, then container
 * (matching the interpreter's evaluation order so a key with a side effect runs
 * first), and the read goes through the unified lume_index_* entry points
 * rather than a per-shape accessor chosen here. The emitter often cannot tell a
 * list from a map -- `m["p"][1]` hands over an opaque i8* and a runtime map's
 * value type is written down nowhere -- so the container's own kind does the
 * dispatch, in rt.c, once.
 *
 * Strictness (a missing key or out-of-range index stopping the program) has to
 * be a call the emitted program makes, exactly as in the text backend: the
 * read sets g_index_failed and lume_index_error() reports and exits, like every
 * other fatal native condition. The three-block shape (bad / ok, the join is
 * implicit -- the read's result is used directly from the pre-branch block)
 * follows the `?` propagation lowering in cg_call. */
static Val cg_index(CG *g, Node *n)
{
    Val ix  = cg_expr(g, n->as.index.index);
    if (!ix.v) ERRV(g, "line %zu: bad index expression", n->line);
    Val obj = cg_expr(g, n->as.index.obj);
    if (!obj.v) ERRV(g, "line %zu: bad index operand", n->line);

    int known_map  = obj.ty && obj.ty->kind == TY_STRUCT && !obj.ty->name;
    int known_list = obj.ty && obj.ty->kind == TY_LIST;
    if (!known_map && !known_list) {
        Type *k = obj.ty;
        int opaque = k && (k->kind == TY_STRUCT || k->kind == TY_LIST ||
                           k->kind == TY_ANY);
        if (!opaque)
            ERRV(g, "line %zu: cannot index into a value of type '%s'", n->line,
                 k ? src_type_name(k) : "unknown");
    }

    Type *rty = known_list ? (obj.ty->elem ? obj.ty->elem : any_type())
                           : type_anon_struct();
    LLVMTypeRef ret_ty;
    const char *fn;
    switch (rty->kind) {
    case TY_FLOAT:
        ret_ty = g->dbl;  fn = "lume_index_float";  break;
    case TY_STRING: case TY_STRUCT: case TY_LIST: case TY_NULL: case TY_ANY:
    case TY_ENUM:   /* an enum value is the same opaque i8* a container is */
        ret_ty = g->i8ptr; fn = "lume_index_ptr";  break;
    default:
        ret_ty = g->i64;  fn = "lume_index_int";   break;  /* int / bool */
    }

    /* The index is an i64 for a list and an i8* for a map, passed in that order
     * so the runtime uses whichever its container needs. Which slot the index
     * travels in is the one thing knowable here, and it is the same rule the
     * text backend's rt_arg_type() applies: a string / list / struct / result
     * index is a pointer (the key), everything else an integer (the index). An
     * `any` index lowers to i64 on both backends, so a backend that refused it
     * for the wrong reason refuses it the same way as its sibling. */
    int ix_is_str;
    if (ix.ty) {
        switch (ix.ty->kind) {
        case TY_STRING: case TY_LIST: case TY_STRUCT: case TY_RESULT:
            ix_is_str = 1; break;
        default:
            ix_is_str = 0;
        }
    } else ix_is_str = 0;

    if (obj.ty && obj.ty->kind == TY_ANY) {
        /* A tagged-any subscript (j["k"] / j[i]): the container is a
         * LumeSlot*, so the read goes through the slot helpers (rt.c
         * lume_slot_at_key for a string key / lume_slot_at for an int
         * index), which hand back a LumeSlot*. A NULL is a failed read
         * and goes through lume_index_error (SPEC 6.2); inside try() it
         * records the message and returns — the failure branch then falls
         * through to the shared return with sc (the NULL result = the
         * null slot), mirroring the text emitter. Outside try() the
         * error exits, so the fall-through only ever happens under try(). */
        const char *sfn = ix_is_str ? "lume_slot_at_key" : "lume_slot_at";
        LLVMTypeRef sp[2];
        LLVMValueRef sv[2];
        if (ix_is_str) {
            sp[0] = g->i8ptr; sp[1] = g->i8ptr;
            sv[0] = obj.v;    sv[1] = ix.v;
        } else {
            sp[0] = g->i8ptr; sp[1] = g->i64;
            sv[0] = obj.v;    sv[1] = ix.v;
        }
        LLVMValueRef sc = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i8ptr, sp, 2, 0),
                rt_decl(g, sfn, g->i8ptr, sp, 2),
                sv, 2, "jsl");
        LLVMBasicBlockRef sb_bad = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "jsl_bad");
        LLVMBasicBlockRef sb_ok  = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "jsl_ok");
        LLVMValueRef snull = LLVMBuildIsNull(g->ab, sc, "jslnull");
        if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, snull, sb_bad, sb_ok);
        g->cur = sb_bad; AT(g);
        LLVMValueRef swhat = cg_string_val(g, "index read failed", 17);
        LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->void_ty, (LLVMTypeRef[]){ g->i8ptr }, 1, 0),
                rt_decl(g, "lume_index_error", g->void_ty, (LLVMTypeRef[]){ g->i8ptr }, 1),
                (LLVMValueRef[]){ swhat }, 1, "");
        if (!DONE(g->cur)) LLVMBuildBr(g->ab, sb_ok);
        g->cur = sb_ok; AT(g);
        return val_make(any_type(), sc);
    }

    /* A read whose result the static type cannot pin down -- a list of
     * maps ([{"a":1},{"a":2}]), an anonymous-map subscript (m["k"] where m
     * is a runtime map), or an any element -- hands back a boxed slot
     * (lume_index_slot) typed `any`, the same boxed representation a
     * for-in loop variable over the same container gets (lume_list_at_slot),
     * so print/len/get/==/str all agree with the interpreter. The typed
     * accessors (lume_index_int/ptr) would read a string field as an
     * integer or a container field as a raw pointer. A tuple element whose
     * static type is an anonymous struct is still a GEP struct at runtime,
     * so it keeps the raw accessor (its fields are read with `.0`/`.x`). */
    if (rty->kind == TY_ANY && !(obj.ty && obj.ty->kind == TY_ANY)) {
        LLVMTypeRef sp[3] = { g->i8ptr, g->i64, g->i8ptr };
        LLVMValueRef sv[3];
        sv[0] = obj.v;
        if (ix_is_str) { sv[1] = LLVMConstInt(g->i64, 0, 0); sv[2] = ix.v; }
        else { sv[1] = ix.v; sv[2] = LLVMConstNull(g->i8ptr); }
        LLVMValueRef sc = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i8ptr, sp, 3, 0),
                rt_decl(g, "lume_index_slot", g->i8ptr, sp, 3),
                sv, 3, "idsl");
        LLVMBasicBlockRef bb_bad = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "idsl_bad");
        LLVMBasicBlockRef bb_ok  = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "idsl_ok");
        LLVMValueRef failed = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, NULL, 0, 0),
                rt_decl(g, "lume_index_failed", g->i64, NULL, 0), NULL, 0, "idslf");
        LLVMValueRef fr = LLVMBuildICmp(g->ab, LLVMIntNE, failed,
                                        LLVMConstInt(g->i64, 0, 0), "idslfr");
        if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, fr, bb_bad, bb_ok);
        g->cur = bb_bad; AT(g);
        LLVMValueRef swhat = cg_string_val(g, "index read failed", 17);
        LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->void_ty, (LLVMTypeRef[]){ g->i8ptr }, 1, 0),
                rt_decl(g, "lume_index_error", g->void_ty, (LLVMTypeRef[]){ g->i8ptr }, 1),
                (LLVMValueRef[]){ swhat }, 1, "");
        if (!DONE(g->cur)) LLVMBuildBr(g->ab, bb_ok);
        g->cur = bb_ok; AT(g);
        return val_make(any_type(), sc);
    }

    LLVMTypeRef iparams[3] = { g->i8ptr, g->i64, g->i8ptr };
    LLVMValueRef iargs[3];
    iargs[0] = obj.v;
    if (ix_is_str) {
        iargs[1] = LLVMConstInt(g->i64, 0, 0);
        iargs[2] = ix.v;
    } else {
        iargs[1] = ix.v;
        iargs[2] = LLVMConstNull(g->i8ptr);
    }

    LLVMValueRef call = LLVMBuildCall2(g->ab,
            LLVMFunctionType(ret_ty, iparams, 3, 0),
            rt_decl(g, fn, ret_ty, iparams, 3),
            iargs, 3, "idx");

    /* Strictness, at run time. lume_index_failed() is non-zero when the read
     * did not happen, and lume_index_error() reports: outside try() it exits,
     * inside try() it records the message and returns, so the bad branch
     * falls through to the shared result (the read's 0/NULL default),
     * mirroring the text emitter. */
    LLVMBasicBlockRef bb_bad = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "idx_bad");
    LLVMBasicBlockRef bb_ok  = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "idx_ok");

    LLVMValueRef failed = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i64, NULL, 0, 0),
            rt_decl(g, "lume_index_failed", g->i64, NULL, 0),
            NULL, 0, "idxfail");
    LLVMValueRef cond = LLVMBuildICmp(g->ab, LLVMIntNE, failed,
                                      LLVMConstInt(g->i64, 0, 0), "idxbad");
    if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, cond, bb_bad, bb_ok);

    g->cur = bb_bad; AT(g);
    /* One shared message across backends (interp.c and codegen_expr.c use
     * the same text) so try() captures an identical err string everywhere. */
    LLVMValueRef what = cg_string_val(g, "index read failed", 17);
    LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->void_ty, (LLVMTypeRef[]){ g->i8ptr }, 1, 0),
            rt_decl(g, "lume_index_error", g->void_ty, (LLVMTypeRef[]){ g->i8ptr }, 1),
            (LLVMValueRef[]){ what }, 1, "");
    if (!DONE(g->cur)) LLVMBuildBr(g->ab, bb_ok);

    g->cur = bb_ok; AT(g);
    return val_make(rty, call);
}

/* `cond ? then : els`。形状与 cg_binary 的 and/or 短路一致：结果停在
 * alloca 而不是 phi，三个块各写一次。槽类型取 infer_node_type 的统一
 * 结果（typecheck 已保证可统一），分支值 store 前 coerce（int→float）。
 * 只求值选中分支。 */
static Val cg_ternary(CG *g, Node *n)
{
    Type *rty = infer_node_type(g, n);
    if (!rty || rty->kind == TY_ANY)
        ERRV(g, "line %zu: cannot infer ternary result type", n->line);
    LLVMTypeRef slot;
    switch (rty->kind) {
    case TY_FLOAT:             slot = g->dbl;   break;
    case TY_BOOL:              slot = g->i1;    break; /* and/or 同款 i1 槽 */
    case TY_INT:               slot = g->i64;   break;
    default:                   slot = g->i8ptr; break; /* string/list/map/result/closure */
    }

    Val c = cg_expr(g, n->as.ternary.cond);
    if (!c.v) ERRV(g, "line %zu: bad ternary condition", n->line);

    LLVMValueRef res = LLVMBuildAlloca(g->ab, slot, "tv");
    LLVMBasicBlockRef bt = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "then");
    LLVMBasicBlockRef be = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "else");
    LLVMBasicBlockRef lj = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "join");

    if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, c.v, bt, be);

    g->cur = bt; AT(g);
    Val tv = cg_expr(g, n->as.ternary.then);
    if (!tv.v) ERRV(g, "line %zu: bad ternary branch", n->line);
    tv = coerce(g, rty, tv, n->line);
    LLVMBuildStore(g->ab, tv.v, res);
    if (!DONE(g->cur)) LLVMBuildBr(g->ab, lj);

    g->cur = be; AT(g);
    Val ev = cg_expr(g, n->as.ternary.els);
    if (!ev.v) ERRV(g, "line %zu: bad ternary branch", n->line);
    ev = coerce(g, rty, ev, n->line);
    LLVMBuildStore(g->ab, ev.v, res);
    if (!DONE(g->cur)) LLVMBuildBr(g->ab, lj);

    g->cur = lj; AT(g);
    return val_make(rty, LLVMBuildLoad2(g->ab, slot, res, "t"));
}

/* An enum constructor: the interpreter's `{ "$": V, ...payload }` map, built
 * with the same runtime helpers a map literal uses. Kept in step with
 * cg_ctor() in codegen_expr.c (docs/SPEC.md §enum). */
static Val cg_ctor(CG *g, Node *n)
{
    AT(g);
    LLVMTypeRef newp[1] = { g->i8ptr };
    LLVMValueRef nv[1] = { NULL };
    LLVMValueRef m = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, NULL, 0, 0),
                                    rt_decl(g, "lume_map_new", g->i8ptr, newp, 0),
                                    nv, 0, "m");
    if (!m) ERRV(g, "line %zu: cannot allocate an enum value", n->line);

    Val k = val_make(type_prim(TY_STRING), cg_string_val(g, "$", 1));
    Val tv = val_make(type_prim(TY_STRING),
                      cg_string_val(g, n->as.ctor.name, strlen(n->as.ctor.name)));
    LLVMTypeRef ats[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
    LLVMValueRef vs[3] = { m, k.v, tv.v };
    Val r = rt_call(g, type_prim(TY_INT), "lume_map_put_s", 3, ats, vs);
    if (!r.v) ERRV(g, "line %zu: cannot store the variant tag", n->line);

    for (int i = 0; i < n->as.ctor.argc; i++) {
        Val v = cg_expr(g, n->as.ctor.args[i]);
        Val fk = val_make(type_prim(TY_STRING),
                          cg_string_val(g, n->as.ctor.fields[i],
                                        strlen(n->as.ctor.fields[i])));
        const char *fn = map_put_fn(v.ty);
        if (!fn)
            ERRV(g, "line %zu: enum payload must be int, float, string or bool",
                 n->line);
        if (v.ty && v.ty->kind == TY_BOOL) v = coerce(g, type_prim(TY_INT), v, n->line);
        LLVMTypeRef pats[3] = { g->i8ptr, g->i8ptr, ty_of(g, v.ty) };
        LLVMValueRef pvs[3] = { m, fk.v, v.v };
        Val rr = rt_call(g, type_prim(TY_INT), fn, 3, pats, pvs);
        if (!rr.v) ERRV(g, "line %zu: cannot store the payload", n->line);
    }
    return val_make(n->as.ctor.ename ? type_enum(n->as.ctor.ename)
                                     : type_anon_struct(), m);
}

static Val cg_match(CG *g, Node *n)
{
    Type *rty = infer_node_type(g, n);
    if (!rty || rty->kind == TY_ANY)
        ERRV(g, "line %zu: cannot infer the match result type", n->line);
    LLVMTypeRef slot;
    switch (rty->kind) {
    case TY_FLOAT:             slot = g->dbl;   break;
    case TY_BOOL:              slot = g->i1;    break;
    case TY_INT:               slot = g->i64;   break;
    default:                   slot = g->i8ptr; break;
    }

    AT(g);
    Val s = cg_expr(g, n->as.matchn.scrutinee);
    if (!s.v) ERRV(g, "line %zu: bad match scrutinee", n->line);

    LLVMValueRef dollark = cg_string_val(g, "$", 1);
    LLVMTypeRef gats[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
    LLVMValueRef tag = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, gats, 3, 0),
            rt_decl(g, "lume_map_get_s", g->i8ptr, gats, 3),
            (LLVMValueRef[]){ s.v, dollark, LLVMConstNull(g->i8ptr) }, 3, "tag");

    LLVMValueRef res = LLVMBuildAlloca(g->ab, slot, "mv");
    LLVMBasicBlockRef lj = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "mjoin");

    for (int i = 0; i < n->as.matchn.armc; i++) {
        MatchArm *arm = &n->as.matchn.arms[i];
        bool last_arm = i == n->as.matchn.armc - 1;
        MatchPat *p0 = &arm->pats[0];
        if (p0->bindc > MATCH_BIND_MAX)
            ERRV(g, "line %zu: too many match bindings (max %d)",
                 arm->line, MATCH_BIND_MAX);

        /* the arm's bind slots, allocated in the block every pattern block
         * of this arm is entered from (so they dominate the arm block's
         * loads); one set serves all alternatives */
        LLVMValueRef bslots[MATCH_BIND_MAX];
        for (int kb = 0; kb < p0->bindc; kb++) {
            Type *bt = p0->vfield_types ? p0->vfield_types[kb] : NULL;
            LLVMTypeRef blt = bt ? ty_of(g, bt) : NULL;
            if (!blt)
                ERRV(g, "line %zu: match binding '%s' has no codegen type",
                     arm->line, p0->binds[kb]);
            bslots[kb] = LLVMBuildAlloca(g->ab, blt, p0->binds[kb]);
        }

        LLVMBasicBlockRef larm = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "marm");
        LLVMBasicBlockRef lnext =
            (last_arm && !arm->guard) ? NULL
            : LLVMAppendBasicBlockInContext(g->ctx, g->fn, "mnext");
        LLVMBasicBlockRef lbody = arm->guard
            ? LLVMAppendBasicBlockInContext(g->ctx, g->fn, "mguard") : NULL;

        for (int pi = 0; pi < arm->patc; pi++) {
            MatchPat *pat = &arm->pats[pi];
            bool last_pat = pi == arm->patc - 1;
            bool catch_all = last_arm && last_pat;
            LLVMBasicBlockRef lpb =
                LLVMAppendBasicBlockInContext(g->ctx, g->fn, "mpat");
            LLVMBasicBlockRef lmiss = catch_all ? NULL
                                   : last_pat ? lnext
                                   : LLVMAppendBasicBlockInContext(g->ctx, g->fn, "mmiss");
            if (catch_all || strcmp(pat->vname, "_") == 0) {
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
                    ERRV(g, "line %zu: match binding '%s' payload must be int, "
                            "float, string or bool", arm->line, pat->binds[kb]);
                /* The rt helper's own spelling rules the call:
                 * lume_map_get_i (the bool reader) returns and takes i64,
                 * while the slot spells i1. Read as i64, narrow after. */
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
                        (LLVMValueRef[]){ s.v, fk, dflt }, 3, "pv");
                if (bt->kind == TY_BOOL)
                    pv = LLVMBuildICmp(g->ab, LLVMIntNE, pv,
                                       LLVMConstInt(g->i64, 0, 0), "pb");
                LLVMBuildStore(g->ab, pv, bslots[kb]);
            }
            if (!DONE(g->cur)) LLVMBuildBr(g->ab, larm);
            if (lmiss) { g->cur = lmiss; AT(g); }
        }

        g->cur = larm; AT(g);
        int saved_n = g->locals.n;
        for (int kb = 0; kb < p0->bindc; kb++)
            asg_push(&g->locals, p0->binds[kb],
                     p0->vfield_types ? p0->vfield_types[kb] : NULL,
                     bslots[kb], arm->line);
        if (arm->guard) {
            Val gv = cg_expr(g, arm->guard);
            if (!gv.v) ERRV(g, "line %zu: bad match guard", arm->line);
            if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, gv.v, lbody, lnext);
            g->cur = lbody; AT(g);
        }
        Val bv = cg_expr(g, arm->body);
        if (!bv.v) ERRV(g, "line %zu: bad match arm body", arm->line);
        bv = coerce(g, rty, bv, arm->line);
        LLVMBuildStore(g->ab, bv.v, res);
        asg_truncate(&g->locals, saved_n); /* truncate this arm's binds */
        if (!DONE(g->cur)) LLVMBuildBr(g->ab, lj);
        if (last_arm && arm->guard) {
            /* a guarded last arm falling through is a forged map */
            g->cur = lnext; AT(g);
            LLVMBuildUnreachable(g->ab);
        } else if (lnext) {
            g->cur = lnext; AT(g);
        }
    }

    g->cur = lj; AT(g);
    return val_make(rty, LLVMBuildLoad2(g->ab, slot, res, "mv"));
}
