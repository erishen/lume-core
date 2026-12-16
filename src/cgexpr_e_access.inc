/* cgexpr_e_access.inc — codegen_expr.c 的片段：取址与下标：cg_index / cg_member / cg_member_load
 *
 *  codegen_expr.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_expr.c, build/codegen_expr.o 要重建 —— 见
 *  Makefile 的 CGEXPR_INCS。
 */

static Val cg_index(CG *g, Node *n)
{
    Val ix  = cg_expr(g, n->as.index.index);
    if (!ix.v) ERRV(g, "line %zu: bad index expression", n->line);
    Val obj = cg_expr(g, n->as.index.obj);
    if (!obj.v) { free(ix.v); ERRV(g, "line %zu: bad index operand", n->line); }

    /* A list knows its element type; a runtime map does not, so the result is
     * the same opaque type a map literal produces and lume_index_ptr decides. */
    int known_map  = obj.ty && obj.ty->kind == TY_STRUCT && !obj.ty->name;
    int known_list = obj.ty && obj.ty->kind == TY_LIST;
    if (!known_map && !known_list) {
        Type *k = obj.ty;
        /* An opaque i8* is what a chained read leaves behind. Let it through --
         * the runtime asks the container which kind it is. A tagged-any value
         * is likewise an i8* (LumeSlot*); it takes the slot-read branch below. */
        int opaque = k && (k->kind == TY_STRUCT || k->kind == TY_LIST ||
                           k->kind == TY_ANY);
        if (!opaque) {
            free(ix.v); free(obj.v);
            ERRV(g, "line %zu: cannot index into a value of type '%s'", n->line,
                 k ? src_type_name(k) : "unknown");
        }
    }

    Type *rty = known_list ? (obj.ty->elem ? obj.ty->elem : any_type())
                           : type_anon_struct();

    if (obj.ty && obj.ty->kind == TY_ANY) {
        /* A tagged-any subscript (j["k"] / j[i]): the container is a
         * LumeSlot*, so the read goes through the slot helpers (rt.c
         * lume_slot_at_key for a string key / lume_slot_at for an int
         * index), which hand back a LumeSlot*. A NULL is a failed read
         * and goes through lume_index_error (SPEC 6.2) so try() can
         * catch it; the value stays a null slot. */
        int ix_is_str = ix.ty && ix.ty->kind == TY_STRING;
        const char *sfn = ix_is_str ? "lume_slot_at_key" : "lume_slot_at";
        Val r = ix_is_str
            ? rt_call(g, any_type(), sfn, "i8* %s, i8* %s", obj.v, ix.v)
            : rt_call(g, any_type(), sfn, "i8* %s, i64 %s", obj.v, ix.v);
        free(ix.v); free(obj.v);
        if (!r.v) ERRV(g, "line %zu: index read failed", n->line);
        char jslot[48], jtst[48];
        snprintf(jslot, sizeof jslot, "%%js%d", g->tid);
        snprintf(jtst, sizeof jtst, "%%t%d", g->tid++);
        int lbad = g->lid++, lok = g->lid++;
        EMIT(g, "  %s = alloca i8*\n", jslot);
        /* %js is an i8** (alloca of i8*): the store's destination and the
         * load's operand must spell i8**. Typed-pointer clang (bookworm's
         * LLVM 14) rejects i8* there even though opaque-pointer clang
         * folds both to ptr and would let it slide. */
        EMIT(g, "  store i8* %s, i8** %s\n", r.v, jslot);
        EMIT(g, "  %s = icmp eq i8* %s, null\n", jtst, r.v);
        free(r.v);
        EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", jtst, lbad, lok);
        EMIT(g, "L%d:\n", lbad);
        EMIT(g, "  store i8* null, i8** %s\n", jslot);
        char *what = cg_string_val(g, "index read failed", 17);
        EMIT(g, "  call void @lume_index_error(i8* %s)\n", what);
        free(what);
        EMIT(g, "  br label %%L%d\n", lok);
        EMIT(g, "L%d:\n", lok);
        char *jv = emit_instrf(g, any_type(), "load i8*, i8** %s", jslot);
        if (!jv) ERRV(g, "line %zu: index read failed to lower", n->line);
        return val_take(any_type(), jv);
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
        int ix_is_str = ix.ty && ix.ty->kind == TY_STRING;
        Val r = rt_call(g, any_type(), "lume_index_slot",
                        "i8* %s, %s %s, i8* %s", obj.v,
                        ix_is_str ? "i64" : (ix.ty ? rt_arg_type(ix.ty) : "i64"),
                        ix_is_str ? "0" : ix.v,
                        ix_is_str ? ix.v : "null");
        free(ix.v); free(obj.v);
        if (!r.v) ERRV(g, "line %zu: index read failed", n->line);
        char flag[48], test[48];
        snprintf(flag, sizeof flag, "%%c%d", g->tid++);
        snprintf(test, sizeof test, "%%c%d", g->tid++);
        EMIT(g, "  %s = call i64 @lume_index_failed()\n", flag);
        EMIT(g, "  %s = icmp ne i64 %s, 0\n", test, flag);
        int lbad = g->lid++, lok = g->lid++;
        EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", test, lbad, lok);
        EMIT(g, "L%d:\n", lbad);
        char *what = cg_string_val(g, "index read failed", 17);
        EMIT(g, "  call void @lume_index_error(i8* %s)\n", what);
        free(what);
        EMIT(g, "  br label %%L%d\n", lok);
        EMIT(g, "L%d:\n", lok);
        return r;
    }

    const char *pty = rt_arg_type(rty);

    const char *fn = strcmp(pty, "double") == 0 ? "lume_index_float"
                  : strcmp(pty, "i8*")   == 0 ? "lume_index_ptr"
                                               : "lume_index_int";
    /* A list index is an i64 and a map key a char*, so both are passed and the
     * runtime uses the one its container needs (see lume_index_int). The index
     * expression was type-checked as an int for a list and a string for a map,
     * so each is already in the right shape here. */
    /* Both key shapes are passed -- an i64 index and a char* key -- and
     * lume_index_* uses whichever its container needs. When the container kind
     * is not statically known (a chained read leaves an opaque i8*) the index
     * expression was type-checked as `any`, so it is passed as an i64: the
     * runtime will not use it, and a pointer-typed constant would not even
     * assemble. `known_list` is the only case where the index is known to be an
     * int, and it is also the only case where the element type can be spelled. */
    /* Both key shapes always go over: an i64 index and a char* key, and
     * lume_index_* uses whichever its container turns out to need. Nothing
     * decides that here, and it cannot:
     *
     *   - a *list* index is statically an int, but
     *   - a *map* read is not statically a map. `{ p: [1, 2] }` has a map value
     *     whose type is nowhere written down, so infer_node_type() answers
     *     "an anonymous struct" -- the map shape -- for `n["p"]` even when what
     *     came back is a list. Committing to the map branch there is what made
     *     `n["p"][1]` emit `i8* 1` and fail to assemble.
     *
     * rt_arg_type says how the index expression itself travels, which is the
     * one thing that *is* knowable here: a string goes in the key slot, anything
     * else in the index slot. */
    const char *ishape = rt_arg_type(ix.ty);
    int ix_is_str = strcmp(ishape, "i8*") == 0;
    char args[224];
    snprintf(args, sizeof args, "i8* %s, %s %s, i8* %s", obj.v,
             ix_is_str ? "i64" : ishape, ix_is_str ? "0" : ix.v,
             ix_is_str ? ix.v : "null");

    /* lume_index_int returns int64_t (declared i64) — the interpreter's bool
     * representation — so a bool element must be called as i64 and narrowed
     * to the i1 a bool value carries (the same lowering the acc_b accessor
     * uses). Spelling the call i1 against the i64 declaration is exactly the
     * clang rejection this file's map-put siblings hit. */
    Val r = rt_call(g, rty->kind == TY_BOOL ? type_prim(TY_INT) : rty,
                    fn, "%s", args);
    free(ix.v); free(obj.v);
    if (!r.v) ERRV(g, "line %zu: index read failed", n->line);

    /* Strictness, at run time. Every flavour sets the flag when the read did not
     * happen -- including the pointer flavour, where a NULL is either an absent
     * element or a slot holding something the type checker would have rejected,
     * and both are errors rather than values. */
    char flag[48], test[48];
    snprintf(flag, sizeof flag, "%%c%d", g->tid++);
    snprintf(test, sizeof test, "%%c%d", g->tid++);
    EMIT(g, "  %s = call i64 @lume_index_failed()\n", flag);
    EMIT(g, "  %s = icmp ne i64 %s, 0\n", test, flag);
    int lbad = g->lid++, lok = g->lid++;
    EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", test, lbad, lok);
    EMIT(g, "L%d:\n", lbad);
    /* One shared message across backends (interp.c and llvm_cg_expr.inc use
     * the same text) so try() captures an identical err string everywhere. */
    char *what = cg_string_val(g, "index read failed", 17);
    EMIT(g, "  call void @lume_index_error(i8* %s)\n", what);
    free(what);
    /* lume_index_error exits outside try(); inside try() it records the
     * message and returns, so the read's default value (0 / NULL) becomes the
     * try'd result and the wrapper builds { ok: null, err: msg }. */
    EMIT(g, "  br label %%L%d\n", lok);
    EMIT(g, "L%d:\n", lok);
    if (rty->kind == TY_BOOL) {
        char *bv = emit_instrf(g, rty, "trunc i64 %s to i1", r.v);
        free(r.v);
        if (!bv) ERRV(g, "line %zu: index read failed", n->line);
        return val_take(rty, bv);
    }
    return r;
}

static Val cg_member(CG *g, Node *n)
{
    /* Native server handler: `req.*` lowers onto the FFI arguments instead
     * of the type system (req never enters g->locals). */
    if (g->in_handler && n->as.member.obj &&
        n->as.member.obj->type == N_VAR &&
        strcmp(n->as.member.obj->as.var.name, g->hreq) == 0)
        return cg_handler_req_field(g, n);
    /* Native server handler: `req.query_params.<key>` is a query-parameter
     * lookup, not a member of an evaluated value (the @__qp__ symbol is never
     * defined — only this two-hop shape consumes it). */
    if (g->in_handler && n->as.member.obj &&
        n->as.member.obj->type == N_MEMBER &&
        n->as.member.obj->as.member.obj &&
        n->as.member.obj->as.member.obj->type == N_VAR &&
        strcmp(n->as.member.obj->as.member.obj->as.var.name, g->hreq) == 0 &&
        strcmp(n->as.member.obj->as.member.name, "query_params") == 0)
        return cg_handler_qp_field(g, n);

    /* Module member read: `b.factor` — obj is a module alias (import ns), the
     * member is that module's top-level binding, lifted into its @lv_<name>
     * global (every module's top-level statements run inside L_top).
     * Intercepted before obj evaluation, which would look `b` up as a
     * variable and fail with "unknown variable 'b'". */
    if (g->alias_list && n->as.member.obj &&
        n->as.member.obj->type == N_VAR) {
        const char *ns = n->as.member.obj->as.var.name;
        for (int m = 1; m < g->nmods; m++) {
            int na = g->alias_cnt ? g->alias_cnt[m] : 0;
            int is_ns = 0;
            for (int k = 0; k < na; k++)
                if (strcmp(g->alias_list[m][k], ns) == 0) { is_ns = 1; break; }
            if (!is_ns) continue;
            Asg *gv = gvar_find(&g->gvars, n->as.member.name);
            if (!gv)
                ERRV(g, "line %zu: module '%s' has no top-level binding '%s'",
                     n->line, ns, n->as.member.name);
            const char *lt = llvm_type_of(gv->ty);
            if (!lt)
                ERRV(g, "line %zu: '%s.%s' has no codegen type",
                     n->line, ns, n->as.member.name);
            if (gv->ty->kind == TY_STRUCT && gv->ty->name)
                return val_make(gv->ty, gv->slot);
            char *r = emit_instrf(g, gv->ty, "load %s, %s* %s",
                                  lt, lt, gv->slot);
            if (!r) ERRV(g, "line %zu: cannot load '%s.%s'",
                         n->line, ns, n->as.member.name);
            return val_take(gv->ty, r);
        }
    }

    Val obj = cg_expr(g, n->as.member.obj);
    if (!obj.v) ERRV(g, "line %zu: bad struct operand", n->line);

    /* `xs.len` / `xs.length` on a list (or a string) is not a field — it is a
     * runtime length. Checked before the struct path, whose "no such field"
     * message would send you looking for a field that is not declared anywhere. */
    int is_len = strcmp(n->as.member.name, "len") == 0 ||
                 strcmp(n->as.member.name, "length") == 0;
    /* An anonymous struct is a runtime map, which also has no declared field
     * behind `.len` — the same shape as the list case above. */
    int is_map = obj.ty && obj.ty->kind == TY_STRUCT && !obj.ty->name;
    if (is_len && obj.ty && (obj.ty->kind == TY_LIST ||
                             obj.ty->kind == TY_STRING || is_map)) {
        if (obj.ty->kind == TY_STRING) {
            char *rv = emit_instrf(g, type_prim(TY_INT),
                                   "call i64 @lume_bi_len_s(i8* %s)",
                                   obj.v);
            free(obj.v);
            if (!rv) ERRV(g, "line %zu: cannot read '%s'", n->line, n->as.member.name);
            return val_take(type_prim(TY_INT), rv);
        }
        const char *fn = obj.ty->kind == TY_LIST ? "lume_list_len"
                                                 : "lume_map_len";
        Val r = rt_call(g, type_prim(TY_INT), fn, "i8* %s", obj.v);
        free(obj.v);
        if (!r.v) { free(r.v); ERRV(g, "line %zu: cannot read '%s'",
                                    n->line, n->as.member.name); }
        return r;
    }

    Type *vt = member_field_type(g, n);
    if (!vt) vt = n->as.member.type;   /* checker-recorded fallback */
    return cg_member_load(g, obj, n->as.member.name, vt, n->line);
}

/* Load one field out of an already-evaluated base: the runtime-map path
 * (`m.x` on an anonymous struct — lume_map_get_*, dispatched by the
 * field's value type) or the named-struct path (gep + load). obj.v is
 * freed on every path — including the ones struct_addr rewrites — so a
 * caller that reuses one base for several fields (a destructuring
 * `let { a, b } = e`) hands in a fresh copy of the token each time. */
static Val cg_member_load(CG *g, Val obj, const char *name, Type *vt,
                          size_t line)
{
    /* An anonymous struct is a runtime map, which also has no declared field
     * behind `.len` — the same shape as the list case above. */
    int is_map = obj.ty && obj.ty->kind == TY_STRUCT && !obj.ty->name;
    if (is_map) {
        /* `m.x` on a runtime map: the type checker (typecheck_expr.c) already
         * required `x` to be a *declared* key, so the value is always present at
         * run time. Lower it onto the same lume_map_get_* the `?` unwrap and the
         * index read use, dispatched by the field's value type. This matches the
         * interpreter, which does a plain map_get and only falls back to a zero
         * value on a missing key (which a type-checked program cannot produce). */
        const char *gfn = map_get_fn(vt);
        if (!gfn) {
            free(obj.v);
            ERRV(g, "line %zu: map field '%s' has no codegen type",
                 line, name);
        }
        /* The getter may answer a different static type than the declared
         * field (map_get_ty: a TY_NULL err cell boxes into an any). */
        Type *et = map_get_ty(vt);
        const char *pty = rt_arg_type(et);
        const char *darg = strcmp(pty, "i8*") == 0   ? "i8* null"
                         : strcmp(pty, "double") == 0 ? "double 0.0"
                                                      : "i64 0";
        Val key = val_take(type_prim(TY_STRING),
                           cg_string_val(g, name, strlen(name)));
        char *res = emit_instrf(g, et,
                                "call %s @%s(i8* %s, i8* %s, %s)",
                                pty, gfn, obj.v, key.v, darg);
        free(obj.v); free(key.v);
        if (!res) ERRV(g, "line %zu: cannot read map field '%s'",
                       line, name);
        /* A bool travels out of lume_map_get_i as an i64 (0/1) but the
         * backend represents bool as i1; narrow it so downstream coerce and
         * print see a proper bool. */
        if (vt->kind == TY_BOOL) {
            char *b = emit_instrf(g, vt, "trunc i64 %s to i1", res);
            free(res);
            if (!b) ERRV(g, "line %zu: cannot read map field '%s'",
                         line, name);
            res = b;
        }
        return val_take(et, res);
    }

    struct_addr(g, &obj);

    /* Look the field up through the *object's* type, not the member node's
     * own type: the member node carries the field's *result* type (so
     * `o1.inner` stamps `Inner`), which would send the lookup to the wrong
     * struct. The object is always the owner of the field. */
    Type *st = obj.ty;
    if (!st || st->kind != TY_STRUCT || !st->name) {
        free(obj.v);
        ERRV(g, "line %zu: field access on a non-struct value", line);
    }

    int idx = struct_field_idx(g, st->name, name);
    if (idx < 0) {
        free(obj.v);
        ERRV(g, "line %zu: unknown field '%s' on '%s'", line, name, st->name);
    }

    /* llvm_type_of, not st->name: the spelling needs its `%` sigil. */
    const char *stn = llvm_type_of(st);
    if (!stn) { free(obj.v); ERRV(g, "line %zu: cannot access '%s'", line, name); }

    /* Two indices: the leading `0` walks the pointer to the struct, the second
     * is the field. Omitting it would turn `1` into an *array* subscript,
     * silently reading offset 16 — the wrong field. */
    char *p = emit_instrf(g, st, "getelementptr inbounds %s, %s* %s, i32 0, i32 %d",
                          stn, stn, obj.v, idx);
    if (!p) { free(obj.v); ERRV(g, "line %zu: cannot access '%s'", line, name); }

    Type *fty = struct_field_type(g, st->name, idx);
    if (!fty || !llvm_type_of(fty)) {
        free(obj.v); free(p);
        ERRV(g, "line %zu: field '%s' has no codegen type", line, name);
    }

    /* A struct field is returned by address, so a chain like `o1.inner.x`
     * keeps working: the next member access GEPs this address, and print()/
     * stringify() read it through the same path as a struct variable (which
     * is also an address). Scalar fields are loaded into a value as before. */
    if (fty->kind == TY_STRUCT && fty->name) {
        Val rv = val_make(fty, p);
        free(obj.v); free(p);
        return rv;
    }
    char *r = emit_instrf(g, fty, "load %s, %s* %s", llvm_type_of(fty), llvm_type_of(fty), p);
    free(obj.v); free(p);
    if (!r) ERRV(g, "line %zu: cannot read '%s'", line, name);
    return val_take(fty, r);
}
