/* ============================================================================
 * llvm_cg_expr_d_member.inc — member access and bindings (let_pat, member, member_load, let_expr, expr)
 *
 * A fragment of llvm_cg_expr.inc, itself textually included by
 * llvm_codegen.c: one translation unit, no separate compilation. Editing
 * here is editing the LLVM backend's expression surface.
 * ========================================================================== */

/* `let { a, b } = e;` — SPEC §4.12. One evaluation of the init, then every
 * name stored from a field load of that single value: the emitter's
 * spelling of `let a = e.a; let b = e.b;` with one e. The checker stamped
 * the field types, so each load dispatches exactly like the `m.x` it
 * mirrors. */
static void cg_let_pat(CG *g, Node *n)
{
    AT(g);
    Val base = cg_expr(g, n->as.letpat.init);
    if (!base.v) ERRX(g, "line %zu: bad destructuring value", n->line);
    for (int i = 0; i < n->as.letpat.count && !g->err[0]; i++) {
        Type *ty = n->as.letpat.types[i];
        const char *nm = n->as.letpat.names[i];
        if (!ty)
            ERRX(g, "line %zu: cannot store '%s' (the destructured map has "
                    "no known shape)", n->line, nm);
        Val v = cg_member_load(g, base, n->as.letpat.fields[i], ty, n->line);
        if (!v.v) break;
        v = coerce(g, ty, v, n->line);
        if (g->err[0]) break;   /* coerce refused (e.g. null into a scalar) */
        if (!ty_of(g, ty))
            ERRX(g, "line %zu: cannot store this into a typed local", n->line);
        /* A named-struct field arrives as an address; the slot holds the
         * aggregate, so load it first — the same conversion a struct
         * literal's field makes (see cg_stmt's N_LET). */
        if (ty->kind == TY_STRUCT && ty->name && struct_is_addr(v.v))
            v.v = LLVMBuildLoad2(g->ab, ty_of(g, ty), v.v, "ld");
        Asg *a = asg_find(&g->locals, nm, n->line);
        if (!a) ERRX(g, "line %zu: internal: '%s' was not allocated by the "
                        "scan pass", n->line, nm);
        if (!a->slot) a->slot = LLVMBuildAlloca(g->ab, ty_of(g, ty), "lv");
        LLVMBuildStore(g->ab, v.v, a->slot);
    }
}

static Val cg_member(CG *g, Node *n)
{
    AT(g);

    /* Native server route handler: req.field reads straight out of the
     * SrvReq FFI struct — checked before the object is evaluated, so the
     * req variable itself is never loaded (mirrors codegen_expr.c's
     * cg_handler_req_field). */
    if (g->in_handler && n->as.member.obj &&
        n->as.member.obj->type == N_VAR &&
        strcmp(n->as.member.obj->as.var.name, g->hreq) == 0)
        return cg_handler_req_field(g, n);

    /* req.query_params.<key>: a query-parameter lookup (mirrors
     * codegen_expr.c's cg_handler_qp_field) — lume_srv_qp over SrvReq
     * field 2 with the member name as the key. */
    if (g->in_handler && n->as.member.obj &&
        n->as.member.obj->type == N_MEMBER &&
        n->as.member.obj->as.member.obj &&
        n->as.member.obj->as.member.obj->type == N_VAR &&
        strcmp(n->as.member.obj->as.member.obj->as.var.name, g->hreq) == 0 &&
        strcmp(n->as.member.obj->as.member.name, "query_params") == 0) {
        LLVMTypeRef srv = LLVMGetTypeByName(g->mod, "struct.SrvReq");
        if (!srv) {
            srv = LLVMStructCreateNamed(g->ctx, "struct.SrvReq");
            LLVMTypeRef els[6] = { g->i8ptr, g->i8ptr, g->i8ptr, g->i8ptr,
                                   g->i64, g->i8ptr };
            LLVMStructSetBody(srv, els, 6, 0);
        }
        Asg *req = asg_find(&g->locals, g->hreq, n->line);
        if (!req) ERRV(g, "line %zu: no req parameter", n->line);
        if (!req || !req->slot)
            ERRV(g, "line %zu: internal: req parameter missing", n->line);
        LLVMValueRef rp = LLVMBuildBitCast(g->ab, req->slot,
                                           LLVMPointerType(srv, 0), "rp");
        LLVMValueRef idxv[2] = { LLVMConstInt(g->i32, 0, 0),
                                 LLVMConstInt(g->i32, 2, 0) };
        LLVMValueRef gp = LLVMBuildInBoundsGEP2(g->ab, srv, rp, idxv, 2, "rq");
        LLVMValueRef q = LLVMBuildLoad2(g->ab, g->i8ptr, gp, "rqv");
        LLVMValueRef key = cg_string_val(g, n->as.member.name,
                                         (int)strlen(n->as.member.name));
        LLVMTypeRef qpt[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
        LLVMValueRef qa[3] = { q, key, LLVMConstNull(g->i8ptr) };
        LLVMValueRef call = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i8ptr, qpt, 3, 0),
                rt_decl(g, "lume_srv_qp", g->i8ptr, qpt, 3),
                qa, 3, "qp");
        return val_make(type_prim(TY_STRING), call);
    }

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
            if (!ty_of(g, gv->ty))
                ERRV(g, "line %zu: '%s.%s' has no codegen type",
                     n->line, ns, n->as.member.name);
            if (gv->ty->kind == TY_STRUCT && gv->ty->name)
                return val_make(gv->ty, gv->slot);
            AT(g);
            return val_make(gv->ty, LLVMBuildLoad2(g->ab, ty_of(g, gv->ty),
                                                   gv->slot, "v"));
        }
    }

    Val obj = cg_expr(g, n->as.member.obj);

    /* `s.len` / `s.length` / `xs.len` / `m.len`, before the struct path: there
     * is no declared field behind any of them. It has to come before struct_addr
     * too — struct_addr turns a map's *heap pointer* into the address of a
     * stack slot holding that pointer, and passing the slot to lume_map_len
     * would read the map out of the caller's frame. */
    if (strcmp(n->as.member.name, "len") == 0 ||
        strcmp(n->as.member.name, "length") == 0) {
        if (obj.ty && obj.ty->kind == TY_LIST)
            return cg_len_of(g, "lume_list_len", obj.v, NULL);
        if (obj.ty && obj.ty->kind == TY_STRUCT && !obj.ty->name)
            return cg_len_of(g, "lume_map_len", obj.v, NULL);
        /* A string is the runtime's own i8* in a slot, not an object with a
         * header, so its length lives in the runtime's helper. Skipping this
         * branch used to fall through to print() as an unprintable value. */
        if (obj.ty && obj.ty->kind == TY_STRING)
            return cg_len_of(g, "lume_bi_len_s", obj.v, n->as.member.obj);
    }

    Type *vt = member_field_type(g, n);
    if (!vt) vt = n->as.member.type;   /* checker-recorded fallback */
    return cg_member_load(g, obj, n->as.member.name, vt, n->line);
}

/* Load one field out of an already-evaluated base: the runtime-map path
 * (`m.x` on an anonymous struct — lume_map_get_*, dispatched by the
 * field's value type) or the named-struct path (gep + load). obj.v is an
 * LLVMValueRef, so there is nothing to free and a caller may reuse one
 * base for several fields (a destructuring `let { a, b } = e`). */
static Val cg_member_load(CG *g, Val obj, const char *name, Type *vt,
                          size_t line)
{
    if (obj.ty && obj.ty->kind == TY_STRUCT && !obj.ty->name) {
        const char *gfn = map_get_fn(vt);
        if (!gfn)
            ERRV(g, "line %zu: map field '%s' has no codegen type",
                 line, name);

        /* The getter may answer a different static type than the declared
         * field: map_get_ty turns a TY_NULL err cell into a boxed any. */
        Type *et = map_get_ty(vt);
        LLVMTypeRef ret_ty, dflt_ty;
        LLVMValueRef dflt;
        if (et->kind == TY_FLOAT) {
            ret_ty = g->dbl;  dflt_ty = g->dbl;
            dflt = LLVMConstReal(g->dbl, 0.0);
        } else if (et->kind == TY_STRING || et->kind == TY_LIST ||
                   et->kind == TY_STRUCT || et->kind == TY_RESULT ||
                   et->kind == TY_ENUM  || et->kind == TY_ANY) {
            ret_ty = g->i8ptr; dflt_ty = g->i8ptr;
            dflt = LLVMConstNull(g->i8ptr);
        } else {
            ret_ty = g->i64;  dflt_ty = g->i64;
            dflt = LLVMConstInt(g->i64, 0, 0);   /* int / bool */
        }

        LLVMValueRef key = cg_string_val(g, name, (int)strlen(name));
        LLVMTypeRef params[3] = { g->i8ptr, g->i8ptr, dflt_ty };
        LLVMValueRef args[3] = { obj.v, key, dflt };
        LLVMValueRef call = LLVMBuildCall2(g->ab,
                LLVMFunctionType(ret_ty, params, 3, 0),
                rt_decl(g, gfn, ret_ty, params, 3),
                args, 3, "mf");
        /* A bool comes back from lume_map_get_i as an i64 (0/1); narrow it to
         * the backend's i1 bool representation. */
        if (vt->kind == TY_BOOL)
            call = LLVMBuildTrunc(g->ab, call, g->i1, "mf");
        return val_make(et, call);
    }

    struct_addr(g, &obj);

    /* Look the field up through the *object's* type, not the member node's
     * own type: the member node carries the field's *result* type (so
     * `o1.inner` stamps `Inner`), which would send the lookup to the wrong
     * struct. The object is always the owner of the field. */
    Type *st = obj.ty;
    if (!st || st->kind != TY_STRUCT || !st->name)
        ERRV(g, "line %zu: field access on a non-struct value", line);

    int idx = struct_field_idx(g, st->name, name);
    if (idx < 0) ERRV(g, "line %zu: unknown field '%s' on '%s'",
                      line, name, st->name);
    if (!ty_of(g, st)) ERRV(g, "line %zu: cannot access '%s'", line, name);

    Type *fty = struct_field_type(g, st->name, idx);
    if (!fty || !ty_of(g, fty))
        ERRV(g, "line %zu: field '%s' has no codegen type", line, name);

    /* StructGEP walks `%Rect* -> field` in one index, so the text backend's
     * `getelementptr inbounds %Rect, %Rect* %r, i32 0, i32 <field>` double
     * index (and the silent wrong-field bug it avoids) is gone. A struct value
     * was never loaded, so obj.v is its address already. */
    LLVMValueRef p = gep_field(g, st, obj.v, idx);
    if (!p) ERRV(g, "line %zu: cannot take the address of '%s'", line, name);

    /* A struct field is returned by address, so a chain like `o1.inner.x`
     * keeps working; scalar fields are loaded into a value as before. The
     * struct travels as a pointer through the rest of the pipeline, matching
     * how a struct variable is already represented. */
    if (fty->kind == TY_STRUCT && fty->name)
        return val_make(fty, p);
    return val_make(fty, LLVMBuildLoad2(g->ab, ty_of(g, fty), p, "f"));
}

static Type *list_type(void) { return type_list(infer_list_elem(NULL, NULL)); }

static Val cg_let_expr(CG *g, Node *n)
{
    /* `let x = e1 in e2` — e1 evaluates into a fresh alloca that only e2
     * sees. The binding registers HERE (the scan never walks expressions):
     * pushed just before the body and truncated right after — the same
     * emit-time registration match arms use, which also keeps two same-name
     * nested let-expressions from aliasing one slot and makes the binding
     * invisible to reads after the expression. The alloca is dominated by
     * every block the body later branches to, so loads inside the body are
     * legal IR. Mirrors codegen_expr.c's cg_let_expr. */
    Type *prev = g->expect;
    g->expect = n->as.letx.annot;
    Val v = cg_expr(g, n->as.letx.init);
    g->expect = prev;

    /* Prefer the annotation so the stored value matches the slot. */
    Type *ty = n->as.letx.annot ? n->as.letx.annot : v.ty;
    v = coerce(g, ty, v, n->line);
    if (g->err[0]) return (Val){ NULL, NULL };
    if (!ty_of(g, ty))
        ERRV(g, "line %zu: cannot store '%s' into a typed local",
             n->line, n->as.letx.name);

    /* A named struct may arrive as an address rather than an aggregate —
     * load it first, exactly as a statement let's store does. */
    if (ty->kind == TY_STRUCT && ty->name && struct_is_addr(v.v))
        v.v = LLVMBuildLoad2(g->ab, ty_of(g, ty), v.v, "ld");

    LLVMValueRef slot = LLVMBuildAlloca(g->ab, ty_of(g, ty), "lv");
    int saved_n = g->locals.n;
    asg_push(&g->locals, n->as.letx.name, ty, slot, n->line);
    LLVMBuildStore(g->ab, v.v, slot);

    Val bv = cg_expr(g, n->as.letx.body);
    asg_truncate(&g->locals, saved_n);   /* the binding dies with the body */
    return bv;
}

static Val cg_expr(CG *g, Node *n)
{
    if (!n) ERRV(g, "internal: null expression");

    switch (n->type) {
    case N_LITERAL:  return cg_literal(g, n);
    case N_LIST_LIT: return cg_list_lit(g, n);
    case N_MAP_LIT:  return cg_map_or_struct_lit(g, n);
    case N_STRUCT_UPDATE: return cg_struct_update(g, n);
    case N_ASSIGN:   return cg_assign_expr(g, n);
    case N_ASSIGN_MEMBER: return cg_assign_mem(g, n);
    case N_EXPR_STMT: return cg_expr(g, n->as.expr_stmt.expr);
    case N_VAR:      return cg_var(g, n);
    case N_FUNC_LIT: return cg_funclit(g, n);
    case N_UNARY:    return cg_unary(g, n);
    case N_BINARY:   return cg_binary(g, n);
    case N_TERNARY:  return cg_ternary(g, n);
    case N_MATCH:    return cg_match(g, n);
    case N_LET_EXPR: return cg_let_expr(g, n);
    case N_CTOR:     return cg_ctor(g, n);
    case N_MEMBER:   return cg_member(g, n);
    case N_INDEX:    return cg_index(g, n);
    case N_CALL:     return cg_call(g, n);
    default:         ERRV(g, "%s", bad(g, n, "this expression"));
    }
}
