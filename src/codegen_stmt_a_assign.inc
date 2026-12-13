/* Returns the stored value, because `p.x = e` is a statement *and* an
 * expression: the parser wraps a bare `p.x = e;` in an expr-stmt, and cg_expr
 * has no N_ASSIGN_MEMBER case of its own, so the store has to be spelled from
 * whichever side asks for it. */

/* Phase-2 escape guard (§8.1 #10): a return of a capturing closure would
 * leave the cap array pointing at this frame's dead allocas. Direct literals
 * and closure variables are caught; deeper smuggling is a documented gap. */

static int returning_capturing_closure(CG *g, Node *e)
{
    if (!e) return 0;
    if (e->type == N_FUNC_LIT) return e->as.funclit.cap_count > 0;
    if (e->type == N_VAR) {
        Asg *a = asg_find(&g->locals, e->as.var.name, e->line);
        if (!a) a = gvar_find(&g->gvars, e->as.var.name);
        if (a && a->ty && a->ty->kind == TY_FUNC && a->ty->func &&
            a->ty->func->type == N_FUNC_LIT &&
            a->ty->func->as.funclit.cap_count > 0)
            return 1;
    }
    return 0;
}

Val cg_assign_mem(CG *g, Node *n)
{
    /* The node carries no type of its own — the parser only keeps
     * {obj, name, value} — so the struct spelling comes from the object's own
     * type. Reading n->as.member.type here reads the value node through a
     * Type * and hands garbage to strcmp. */
    Val obj = cg_expr(g, n->as.assign_mem.obj);
    Type *st = obj.ty;
    /* An anonymous struct is a runtime map (i8*), not an aggregate: no
     * struct_addr / gep. P20-5 lets a new member be added step by step;
     * lower `m.new = v` onto the same lume_map_put_* a put() call uses. */
    if (st && st->kind == TY_STRUCT && !st->name) {
        Val val = cg_expr(g, n->as.assign_mem.value);
        const char *fn = map_put_fn(val.ty);
        if (!obj.v || !val.v || !fn) {
            free(obj.v); free(val.v);
            ERRV(g, "line %zu: cannot assign map member '%s'",
                 n->line, n->as.assign_mem.name);
        }
        if (val.ty->kind == TY_BOOL)
            val = coerce(g, type_prim(TY_INT), val, n->line);
        char *key = cg_string_val(g, n->as.assign_mem.name,
                                  strlen(n->as.assign_mem.name));
        Val r = rt_call(g, type_prim(TY_INT), fn, "i8* %s, i8* %s, %s %s",
                        obj.v, key, rt_arg_type(val.ty), val.v);
        free(key); free(val.v);
        if (!r.v) { free(obj.v); ERRV(g, "line %zu: map member assign failed", n->line); }
        free(r.v);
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
    const char *ft = fty ? llvm_type_of(fty) : NULL;
    if (!ft) ERRV(g, "line %zu: field '%s' has no codegen type",
                  n->line, n->as.assign_mem.name);

    /* The struct spelling needs its `%` sigil: llvm_type_of, not st->name. */
    const char *stn = llvm_type_of(st);
    if (!stn) ERRV(g, "line %zu: unknown field '%s'", n->line, n->as.assign_mem.name);

    /* Two indices: the leading `0` walks the pointer to the struct, the second
     * is the field. Omitting it would turn `1` into an *array* subscript,
     * silently reading offset 16 — the wrong field. */
    char *p = emit_instrf(g, st, "getelementptr inbounds %s, %s* %s, i32 0, i32 %d",
                          stn, stn, obj.v, idx);
    if (!p) { free(obj.v); free(val.v); ERRV(g, "line %zu: cannot access '%s'",
                                             n->line, n->as.assign_mem.name); }
    EMIT(g, "  store %s %s, %s* %s\n", ft, val.v, ft, p);

    free(obj.v); free(p);
    return val;
}

