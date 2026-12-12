
/* Match-arm binds, for the window their arm body's type is inferred in.
 * Same shape as the signature pass's lt_push: a repeated name overwrites
 * (no new strdup), distinct names are strdup'd once and freed by
 * arm_scope_clear when the outermost match is done. */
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

/* Reset the arm-bind scope back to `n` entries. This used to free the
 * discarded entries' xstrdup'd names (the bare count reset leaked them;
 * LeakSanitizer caught it from arm_scope_push); the names are arena memory
 * now, so the reset is a bare count assignment and the arena reclaims
 * everything at end-of-emission. Same shape as the emitters' asg_truncate:
 * nested matches truncate to their own saved value, which stays correct when
 * nothing is freed. */
static void arm_scope_truncate(CG *g, int n)
{
    if (n < 0) n = 0;
    g->arm_scope.n = n;
}

/* The AST records an explicit `: T` annotation on `let` nodes; a type inferred
 * from the initializer is never stored on the node. Without this the entry
 * block would have nothing to `alloca` — and the alloca pass bails out, which
 * silently truncates the rest of the function body. */

/* Do two inferred types describe the same runtime shape? Used by the get()
 * branch: a variable key over a statically-shaped map can only carry one
 * return type when every value shares one shape. Named structs compare by
 * name; anonymous ones field-for-field (each is a fresh Type instance, so
 * pointer equality would never fire). */
static int value_shape_eq(Type *a, Type *b)
{
    if (a == b) return 1;
    if (!a || !b || a->kind != b->kind) return 0;
    if (a->kind == TY_STRUCT) {
        if (a->name && b->name) return strcmp(a->name, b->name) == 0;
        if (a->count != b->count) return 0;
        for (int i = 0; i < a->count; i++) {
            if (!a->names[i] || !b->names[i]) return 0;
            if (strcmp(a->names[i], b->names[i]) != 0) return 0;
        }
        return 1;
    }
    if (a->kind == TY_LIST) return value_shape_eq(a->elem, b->elem);
    return 1;                     /* every remaining kind is a primitive */
}

/* The one value shape every field of this struct type shares, or NULL when
 * they disagree (or it declares nothing at all — a str_match row, a
 * json-parsed row). Two callers need the same answer and must not compute
 * it twice: the get() case below promises `any` exactly when this is NULL,
 * and emit_get_call (codegen_call.c) reads the same promise to pick
 * between a typed map getter and the dynamic slot read. */
Type *struct_common_shape(Type *t)
{
    if (!t) return NULL;
    Type *first = NULL;
    for (int i = 0; i < t->count; i++) {
        if (!t->types[i] || t->types[i]->kind == TY_ANY) continue;
        if (!first) { first = t->types[i]; continue; }
        if (!value_shape_eq(first, t->types[i])) return NULL;
    }
    return first;
}

