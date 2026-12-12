Type *infer_node_type(CG *g, Node *n)
{
    if (!n) return NULL;

    switch (n->type) {
    case N_LITERAL:
        switch (n->as.lit.kind) {
        case LIT_NUM:   return type_prim(n->as.lit.is_float ? TY_FLOAT : TY_INT);
        case LIT_STR:   return type_prim(TY_STRING);
        case LIT_TRUE:
        case LIT_FALSE: return type_prim(TY_BOOL);
        case LIT_NULL:  return type_prim(TY_NULL);
        default:        return NULL;
        }
    case N_LET_EXPR:
        /* `let x = e1 in e2` — the expression's type is the body's (the
         * annotation wins when spelled). Prefer the checker's stamp: a
         * scan-time descent into the body would resolve the binding's name
         * against the outer scope (the emit-time slot does not exist yet),
         * so an outer same-name binding of another type would poison the
         * inferred type. */
        if (n->as.letx.annot) return n->as.letx.annot;
        if (n->as.letx.ty) return n->as.letx.ty;
        return infer_node_type(g, n->as.letx.body);
    case N_VAR: {
        Asg *a = asg_find(&g->locals, n->as.var.name, n->line);
        if (a) return a->ty;
        /* A top-level binding lifts to a module global (SPEC 8.1 #10); its
         * type was fixed by the driver's pre-scan. */
        a = gvar_find(&g->gvars, n->as.var.name);
        if (a) return a->ty;
        /* The signature pass runs before any slot is allocated, so a name it
         * already typed is the only other source. */
        Type *st = lt_find(&g->scope, n->as.var.name);
        if (st) return st;
        /* A match arm whose body is being type-inferred: its binds. */
        Type *at = lt_find(&g->arm_scope, n->as.var.name);
        if (at) return at;
        /* Built-in numeric constants read back as float (interp.c seeds
         * them into the globals env; mirrors cg_var's fallback). Checked
         * LAST: a match-arm bind or signature-typed name that happens to
         * be spelled `pi` must keep its own type. */
        if (strcmp(n->as.var.name, "pi") == 0 || strcmp(n->as.var.name, "e") == 0)
            return type_prim(TY_FLOAT);
        return NULL;
    }
    case N_FUNC_LIT: {
        /* A function literal is a closure value. Thread the node through
         * `Type.func` so a later call through a variable bound to it can
         * recover the lambda's own parameter / return types. */
        Type *ft = type_func(n->as.funclit.arity, n->as.funclit.param_types,
                             n->as.funclit.ret);
        ft->func = n;
        return ft;
    }
