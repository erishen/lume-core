/* Match-arm binds, for the window their arm body's type is inferred in.
 * Mirrors codegen_scan.c's copy: a repeated name overwrites (no new
 * strdup), distinct names are strdup'd once and freed by arm_scope_clear
 * when the outermost match is done. */
static void arm_scope_push(CG *g, const char *name, Type *ty)
{
    if (!name || !ty) return;
    for (int i = 0; i < g->arm_scope.n; i++)
        if (strcmp(g->arm_scope.v[i].name, name) == 0) {
            g->arm_scope.v[i].ty = ty;
            return;
        }
    if (g->arm_scope.n == g->arm_scope.cap) {
        g->arm_scope.cap = g->arm_scope.cap ? g->arm_scope.cap * 2 : 8;
        g->arm_scope.v = (LTyp *)xrealloc(g->arm_scope.v,
                                          (size_t)g->arm_scope.cap * sizeof *g->arm_scope.v);
    }
    g->arm_scope.v[g->arm_scope.n].name = arena_strdup(name);
    g->arm_scope.v[g->arm_scope.n].ty   = ty;
    g->arm_scope.n++;
}

static void arm_scope_clear(CG *g)
{
    /* names are arena memory now (TODO.md P2 Stage 3): only the malloc'd
     * vector shell dies here. */
    free(g->arm_scope.v);
    g->arm_scope = (LTys){0};
}

/* LLVM twin of codegen_scan.c's arm_scope_truncate: resetting the arm-bind
 * scope between match arms. This used to free the discarded entries'
 * xstrdup'd names (they leaked when only the truncated table was cleared);
 * the names are arena memory now, so the reset is a bare count assignment
 * and the arena reclaims everything at end-of-emission. */
static void arm_scope_truncate(CG *g, int n)
{
    if (n < 0) n = 0;
    g->arm_scope.n = n;
}

/* The type of a `for (x in xs)` loop variable: a list yields its element type,
 * a map yields strings (it iterates its keys), anything else is an error --
 * a value is just an i8* here, so which reader a for-in has to call is a
 * static question and `list<any>` (a heterogeneous literal, say) has none. */
static Type *for_in_elem_type(CG *g, Node *n)
{
    Type *t = infer_node_type(g, n->as.fors.iterable);
    if (t && t->kind == TY_LIST) {
        if (!t->elem)
            ERR(g, "line %zu: cannot infer what a list of this type holds to "
                   "iterate it (annotate the list)", n->line);
        return t->elem;
    }
    /* An anonymous struct literal is a runtime map, which iterates its keys. */
    if (t && t->kind == TY_STRUCT && !t->name) return type_prim(TY_STRING);
    /* An `any` iterable (a json() array) iterates its runtime elements as
     * tagged slots; the loop variable is `any`. */
    if (t && t->kind == TY_ANY) return any_type();
    ERR(g, "line %zu: the native backend can only iterate a list or a map in "
           "a 'for ... in' loop", n->line);
    return NULL;   /* the checker is never the one that reads this path */
}

