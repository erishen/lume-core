static void cg_function(CG *g, Node *fn)
{
    char sym[160];
    /* A local function is defined (and called) under its synthetic cname;
     * top-level functions keep their source name. Same rule as the text
     * backend's cg_function. */
    const char *fname = fn->as.func.cname ? fn->as.func.cname
                        : (fn->as.func.name ? fn->as.func.name : "?");
    snprintf(sym, sizeof sym, "L_%s", fname);
    cg_def(g, sym, fn->as.func.names, fn->as.func.param_types,
           fn->as.func.arity, fn->as.func.ret, fn->as.func.body, 0, NULL,
           fn->line);
}

static void cg_closure(CG *g, Node *fn)
{
    if (!fn->as.funclit.cname)
        ERRX(g, "line %zu: internal: closure was never given a mangled name",
             fn->line);
    cg_def(g, fn->as.funclit.cname, fn->as.funclit.names,
           fn->as.funclit.param_types, fn->as.funclit.arity,
           fn->as.funclit.ret, fn->as.funclit.body, 1, fn, fn->line);
}

/* --- native server: route handler FFI compilation (mirrors the text
 * backend's cg_route_handler in codegen_stmt.c) --------------------------
 *
 * A handler `(req) => { ... }` compiles to
 *
 *   void @L_route_N(i8* %p0, i8** %p1, i64* %p2, i32* %p3)
 *
 * %p0 is the request (an opaque SrvReq* here — req.* member access on the
 * LLVM backend is still an open gap, so handlers that only read env()/locals
 * compile today). %p1/%p2/%p3 receive the response buffer and its length,
 * and %p3 the content-type flag (0 = text/html, 1 = application/json).
 * With in_handler set, N_RETURN serialises instead of returning a value. */
static void cg_route_handler(CG *g, Node *fn, int rid)
{
    if (fn->as.funclit.arity != 1)
        ERRX(g, "line %zu: native server: a route handler must take exactly "
                "one (req) argument", fn->line);

    LLVMTypeRef hpt[4] = { g->i8ptr, LLVMPointerType(g->i8ptr, 0),
                           LLVMPointerType(g->i64, 0),
                           LLVMPointerType(g->i32, 0) };
    LLVMTypeRef hfty = LLVMFunctionType(g->void_ty, hpt, 4, 0);
    char sym[48];
    snprintf(sym, sizeof sym, "L_route_%d", rid);
    LLVMValueRef prev = LLVMGetNamedFunction(g->mod, sym);
    LLVMValueRef saved_fn = g->fn;
    g->fn = prev ? prev : LLVMAddFunction(g->mod, sym, hfty);

    Asgs saved = g->locals;
    memset(&g->locals, 0, sizeof g->locals);
    Type *saved_ret = g->cur_ret;
    g->cur_ret = NULL;
    LLVMBasicBlockRef *saved_brk = g->brk; int snbrk = g->nbrk, scbrk = g->cbrk;
    LLVMBasicBlockRef *saved_cnt = g->cnt; int sncnt = g->ncnt, sccnt = g->ccnt;
    g->brk = g->cnt = NULL; g->nbrk = g->ncnt = g->cbrk = g->ccnt = 0;

    g->in_handler = 1;
    g->hreq = fn->as.funclit.names ? fn->as.funclit.names[0] : "req";

    LLVMValueRef pv[4];
    LLVMGetParams(g->fn, pv);
    /* The req parameter keeps its FFI slot directly (an opaque SrvReq*; its
     * static type, when the signature pass inferred one, is registered so
     * the name resolves). The response pointers are not lume variables. */
    Type *reqty = fn->as.funclit.param_types
                  ? fn->as.funclit.param_types[0] : NULL;
    asg_push(&g->locals, g->hreq, reqty, pv[0], 0);
    g->hout = pv[1]; g->hlen = pv[2]; g->hjson = pv[3];

    /* The handler body is its own function: scanning it while the driver's
     * scanning_top window is open would lift its locals into module globals
     * that every request then shares (mirrors the text backend fix in
     * codegen_stmt.c's cg_route_handler). */
    int saved_scan_top = g->scanning_top;
    g->scanning_top = 0;
    /* Same pairing as cg_def (and as the text backend's cg_route_handler):
     * emit must start reading the while marks this scan pushes, not the
     * foreign entry the top-level pre-scan left in that slot. */
    int wh_base = g->wh_idx;
    scan_block(g, fn->as.funclit.body);
    g->wh_idx = wh_base;
    g->scanning_top = saved_scan_top;

    LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(g->ctx, g->fn,
                                                           "entry");
    g->cur = entry;
    LLVMPositionBuilderAtEnd(g->ab, entry);

    for (int i = 0; i < g->locals.n; i++) {
        Asg *a = &g->locals.v[i];
        if (a->slot) continue;
        if (!ty_of(g, a->ty))
            ERRX(g, "line %zu: variable '%s' has no codegen type",
                 fn->line, a->name);
        a->slot = LLVMBuildAlloca(g->ab, ty_of(g, a->ty), "lv");
    }
    /* req's slot is pv[0] itself, so there is nothing to seed; non-param
     * locals start uninitialised exactly like cg_def's. */

    if (fn->as.funclit.body) cg_block(g, fn->as.funclit.body);

    if (!DONE(g->cur)) LLVMBuildRetVoid(g->ab);

    g->in_handler = 0;
    g->hreq = NULL;
    asgs_free(&g->locals);
    g->locals = saved;
    g->cur_ret = saved_ret;
    free(g->brk); free(g->cnt);
    g->brk = saved_brk; g->nbrk = snbrk; g->cbrk = scbrk;
    g->cnt = saved_cnt; g->ncnt = sncnt; g->ccnt = sccnt;
    g->fn = saved_fn;
}

