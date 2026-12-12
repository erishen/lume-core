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
