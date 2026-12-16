/* --- native server: route handler FFI compilation --------------------------
 *
 * A handler `(req) => { ... }` compiles to
 *
 *   define void @L_route_N(%%struct.SrvReq* %p0, i8** %p1, i64* %p2, i32* %p3)
 *
 * %p0 is the request: req.* member access lowers onto it in codegen_expr.c.
 * %p1/%p2 receive the response buffer and its length; %p3 receives the
 * content-type flag (0 = text/html, 1 = application/json). The handler body
 * runs with g->in_handler set, so N_RETURN serialises instead of returning a
 * value. */

static void cg_route_handler(CG *g, Node *fn, int rid)
{
    if (fn->as.funclit.arity != 1)
        ERRX(g, "line %zu: native server: a route handler must take exactly "
                "one (req) argument", fn->line);

    Sig sig;
    memset(&sig, 0, sizeof sig);
    char fname[48];
    snprintf(fname, sizeof fname, "route_%d", rid);
    sig.name = xstrdup(fname);
    sig.ret = NULL;
    g->cur = &sig;

    Asgs saved = g->locals;
    memset(&g->locals, 0, sizeof g->locals);

    g->in_handler = 1;
    g->hreq = fn->as.funclit.names ? fn->as.funclit.names[0] : "req";
    /* The handler body is its own function: scanning it while the driver's
     * scanning_top window is open would lift its locals into @lv_ globals
     * that the handlers buffer never defines (serve-env's `let who` inside
     * the route handler compiled to an undefined @lv_who_2). */
    int saved_scan_top = g->scanning_top;
    g->scanning_top = 0;
    /* While-statement scope marks pair up per function, exactly as in cg_def:
     * the emit-time counter has to restart at the mark this scan pushes, or
     * the handler's cg_while reads the entry the *top-level* pre-scan left in
     * that slot (a count taken against the driver's locals table) and
     * truncates the handler's own table to a foreign size — past its
     * capacity, so asg_find walked uninitialised entries and segfaulted in
     * strcmp. Fuzzer-found via tests/sse-stream.lume. */
    int wh_base = g->wh_idx;
    scan_block(g, fn->as.funclit.body);
    g->wh_idx = wh_base;
    g->scanning_top = saved_scan_top;

    /* Emit into the handlers buffer: a `define` is only legal at module
     * top level, so handler bodies wait until L_top has closed. */
    IrBuf *saved_ir = g->ir;
    g->ir = &g->handlers;

    EMIT(g, "\n; --- route handler %s ---\n", fname);
    EMIT(g, "define void @L_%s(%%struct.SrvReq* %%p0, i8** %%p1, i64* %%p2, "
            "i32* %%p3) {\n", fname);
    EMIT(g, "entry:\n");
    for (int i = 0; i < g->locals.n; i++) {
        Asg *a = &g->locals.v[i];
        if (strncmp(a->slot, "%lv_", 4) != 0) continue;
        const char *lt = llvm_type_of(a->ty);
        if (!lt)
            ERRX(g, "line %zu: variable '%s' has no codegen type",
                 fn->line, a->name);
        EMIT(g, "  %s = alloca %s\n", a->slot, lt);
    }
    /* Same shadow seeding as cg_def's entry: a handler body that writes a
     * top-level name reads it first, and the interpreter's env lookup would
     * hand it the global's value, not stack garbage. */
    for (int i = 0; i < g->locals.n; i++) {
        Asg *a = &g->locals.v[i];
        if (!a->shadow) continue;
        if (a->ty && a->ty->kind == TY_STRUCT && a->ty->name) continue;
        Asg *gv = gvar_find(&g->gvars, a->name);
        const char *lt = llvm_type_of(a->ty);
        if (!gv || !lt || strncmp(a->slot, "%lv_", 4) != 0) continue;
        char ld[128];
        snprintf(ld, sizeof ld, "%%gv%ds%d", i, g->tid++);
        EMIT(g, "  %s = load %s, %s* %s\n", ld, lt, lt, gv->slot);
        EMIT(g, "  store %s %s, %s* %s\n", lt, ld, lt, a->slot);
    }

    if (fn->as.funclit.body) cg_block(g, fn->as.funclit.body);
    g->in_handler = 0;
    g->hreq = NULL;

    EMIT(g, "  ret void\n}\n");

    g->ir = saved_ir;
    asgs_free(&g->locals);
    g->locals = saved;
    free(sig.name);
    g->cur = NULL;
}

/* Emit one JSON value from a struct field already loaded into `fv`. */
static void cg_json_field_val(CG *g, Type *ft, char *fv, size_t line)
{
    if (ft->kind == TY_STRING) {
        EMIT(g, "  call void @lume_srv_json_str(i8** %%p1, i64* %%p2, "
                "i8* %s)\n", fv);
    } else if (ft->kind == TY_INT) {
        EMIT(g, "  call void @lume_srv_json_int(i8** %%p1, i64* %%p2, "
                "i64 %s)\n", fv);
    } else if (ft->kind == TY_BOOL) {
        char *z = emit_instrf(g, type_prim(TY_INT), "zext i1 %s to i64", fv);
        EMIT(g, "  call void @lume_srv_json_int(i8** %%p1, i64* %%p2, "
                "i64 %s)\n", z);
        free(z);
    } else if (ft->kind == TY_FLOAT) {
        EMIT(g, "  call void @lume_srv_json_float(i8** %%p1, i64* %%p2, "
                "double %s)\n", fv);
    } else {
        ERRX(g, "line %zu: field must be a scalar to serialise", line);
    }
}

/* Serialise a struct (map-shaped) value as a JSON object: begin, then each
 * declared field as a key + value dispatched on its codegen type. Field
 * order follows the type declaration, matching the interpreter's map
 * serialisation of the same value. A named struct is a raw GEP object
 * (field loads by index); an anonymous one is a runtime map (LumeMap*)
 * whose fields are read through the map getters. Container fields are not
 * produced by the DSL's route handlers yet, so they error. */
static void cg_json_struct(CG *g, Val sv, size_t line)
{
    Type *st = sv.ty;
    if (!st || st->kind != TY_STRUCT)
        ERRX(g, "line %zu: cannot serialise non-struct", line);
    if (!st->name) {
        EMIT(g, "  call void @lume_srv_json_begin(i8** %%p1, i64* %%p2)\n");
        for (int i = 0; i < st->count; i++) {
            char *kc = cg_string_val(g, st->names[i], strlen(st->names[i]));
            EMIT(g, "  call void @lume_srv_json_key(i8** %%p1, i64* %%p2, "
                    "i8* %s)\n", kc);
            Type *ft = map_get_ty(st->types[i]);   /* TY_NULL boxes into any */
            const char *gfn = map_get_fn(ft);
            const char *rty = ft->kind == TY_FLOAT ? "double" :
                              ft->kind == TY_STRING ? "i8*" : "i64";
            const char *dflt = ft->kind == TY_FLOAT ? "double 0.0" :
                               ft->kind == TY_STRING ? "i8* null" : "i64 0";
            if (!gfn)
                ERRX(g, "line %zu: field '%s' has no codegen type",
                     line, st->names[i]);
            char *fv = emit_instrf(g, ft,
                                   "call %s @%s(i8* %s, i8* %s, %s)",
                                   rty, gfn, sv.v, kc, dflt);
            free(kc);   /* kc is read by emit_instrf's %s above; free after use
                         * (gcc -Wuse-after-free, ASan heap-use-after-free) */
            cg_json_field_val(g, ft, fv, line);
            free(fv);
        }
        EMIT(g, "  call void @lume_srv_json_end(i8** %%p1, i64* %%p2)\n");
        free(sv.v);
        return;
    }
    struct_addr(g, &sv);
    /* llvm_type_of, not st->name: the spelling needs its `%` sigil. */
    const char *stn = llvm_type_of(st);
    EMIT(g, "  call void @lume_srv_json_begin(i8** %%p1, i64* %%p2)\n");
    for (int i = 0; i < st->count; i++) {
        char *kc = cg_string_val(g, st->names[i], strlen(st->names[i]));
        EMIT(g, "  call void @lume_srv_json_key(i8** %%p1, i64* %%p2, i8* %s)\n",
             kc);
        free(kc);
        Type *ft = st->types[i];
        const char *ftn = llvm_type_of(ft);
        if (!ftn)
            ERRX(g, "line %zu: field '%s' has no codegen type",
                 line, st->names[i]);
        char *gep = emit_instrf(g, type_prim(TY_STRING),
                                "getelementptr inbounds %s, %s* %s, i32 0, i32 %d",
                                stn, stn, sv.v, i);
        char *fv = emit_instrf(g, ft, "load %s, %s* %s", ftn, ftn, gep);
        free(gep);
        cg_json_field_val(g, ft, fv, line);
        free(fv);
    }
    EMIT(g, "  call void @lume_srv_json_end(i8** %%p1, i64* %%p2)\n");
    free(sv.v);
}

