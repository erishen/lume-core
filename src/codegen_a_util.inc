void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) { fputs("lume(native): out of memory\n", stderr); exit(70); }
    return p;
}

void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) { fputs("lume(native): out of memory\n", stderr); exit(70); }
    return q;
}

char *xstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = (char *)xmalloc(n);
    memcpy(p, s, n);
    return p;
}

void asgs_free(Asgs *a)
{
    /* name/slot strings are arena memory now (TODO.md P2 Stage 3): only the
     * malloc'd vector shell dies here. */
    free(a->v);
    memset(a, 0, sizeof *a);
}

/* Drop the top of an Asgs table back to `n` entries. The native backends
 * scope local bindings — match-arm binds, if-let binds, let-expression
 * bindings — by pushing onto g->locals and resetting g->locals.n to a saved
 * value afterwards. This used to free the discarded entries' xstrdup'd
 * name/slot strings (the bare count reset leaked them; LeakSanitizer caught
 * it from asg_push); with the strings in the parse arena the reset is a bare
 * count assignment again, and the arena reclaims everything at
 * end-of-emission. Nested scopes each capture their own saved_n and truncate
 * to it, which stays correct when nothing is freed. */
void asg_truncate(Asgs *a, int n)
{
    if (n < 0) n = 0;
    a->n = n;
}

/* `slot` is the LLVM name holding the variable's address; passing NULL asks
 * for the ordinary `%lv_<name>` local slot. */

void asg_push(Asgs *a, const char *name, Type *ty, const char *slot,
              size_t line)
{
    if (a->n == a->cap) {
        a->cap = a->cap ? a->cap * 2 : 8;
        a->v = (Asg *)xrealloc(a->v, (size_t)a->cap * sizeof *a->v);
    }
    char default_slot[128];
    if (slot) {
        snprintf(default_slot, sizeof default_slot, "%s", slot);
    } else {
        /* A local's slot must be unique across the whole program, not just
         * within one function: the text backend emits every local as a
         * top-level LLVM `%lv_<name>`, and LLVM rejects two definitions of
         * the same local. Two `let x` in one function (or a nested `for`
         * reusing a name) used to collide and the module failed to
         * assemble. Stamping a process-wide counter onto the name keeps
         * every slot distinct; the `%lv_` prefix is preserved so the
         * entry-block alloca pass still recognises it as a stack slot. */
        static int s_uid = 0;
        snprintf(default_slot, sizeof default_slot, "%%lv_%s_%d", name, s_uid++);
    }

    a->v[a->n].name = arena_strdup(name);
    a->v[a->n].ty   = ty;
    a->v[a->n].slot = arena_strdup(default_slot);
    /* The declaration's source line. The locals table is pre-scanned flat
     * (the entry block needs every slot before any statement is emitted),
     * so a name can appear several times — a loop variable and a later
     * same-name `let` of a different type, say. Lookup is therefore
     * position-aware: a use site may only see declarations at or above its
     * own line. That is what makes the native backends agree with the
     * interpreter, whose set-or-define env rebinds a name sequentially:
     * the visible binding at a use is the latest one declared before it. */
    a->v[a->n].line = line;
    a->v[a->n].shadow = 0;
    /* Block scoping (P1-9): 0 = lives to the end of the function. Must be
     * zeroed here — the slots come from xrealloc, so a fresh entry's other
     * unset fields would otherwise hold garbage (a random end_line made
     * asg_find reject live bindings: "'lex1' was not allocated by the
     * scan pass"). */
    a->v[a->n].end_line = 0;
    a->n++;
}

void asg_push_shadow(Asgs *a, const char *name, Type *ty, const char *slot,
                     size_t line)
{
    asg_push(a, name, ty, slot, line);
    a->v[a->n - 1].shadow = 1;
}

Asg *asg_find(Asgs *a, const char *name, size_t use_line)
{
    /* Block scoping (P1-9): a binding whose end_line is set stops being
     * visible after its block's closing brace. Entries are pushed in
     * source order, so scanning backwards the most recent LIVE binding
     * wins — a shadow that has expired no longer captures the read. */
    for (int i = a->n - 1; i >= 0; i--)
        if (strcmp(a->v[i].name, name) == 0 && a->v[i].line <= use_line &&
            (a->v[i].end_line == 0 || use_line <= a->v[i].end_line))
            return &a->v[i];
    return NULL;
}

/* The top-level table has no line filter: a function body may only name a
 * top-level binding the typechecker already proved is declared before the
 * function's own text (a forward reference dies as "undefined variable" in
 * the checker), so every use that reaches codegen is of a binding that
 * exists. What the use *sees* is the single module global — which is exactly
 * the interpreter's call-time env lookup (a function reads whatever the top
 * level last stored, not a snapshot taken at definition time). */

Asg *gvar_find(Asgs *a, const char *name)
{
    for (int i = a->n - 1; i >= 0; i--)
        if (strcmp(a->v[i].name, name) == 0)
            return &a->v[i];
    return NULL;
}

void sig_push(Sigs *s, const char *name, Type *ret, Type **params, int arity)
{
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 8;
        s->v = (Sig *)xrealloc(s->v, (size_t)s->cap * sizeof *s->v);
    }
    s->v[s->n].name   = xstrdup(name);
    s->v[s->n].ret    = ret;
    s->v[s->n].params = params;
    s->v[s->n].pnames = NULL;
    s->v[s->n].arity  = arity;
    s->v[s->n].body   = NULL;
    s->v[s->n].node   = NULL;
    /* The vector grows by realloc, which does not zero the new tail — every
     * field added to Sig must be set HERE, or a named function's write-back
     * can wander into the lambda branch and spell its types through the
     * funclit union offsets (where funclit.ret sits exactly on
     * func.param_types). Found as a use-after-free that only reproduced
     * under some binaries: the garbage byte decided which branch ran. */
    s->v[s->n].is_lambda = 0;
    s->v[s->n].phmask    = 0;
    s->v[s->n].required  = arity;   /* no defaults unless a caller says so */
    s->v[s->n].defaults  = NULL;
    s->n++;
}

Sig *sig_find(Sigs *s, const char *name)
{
    for (int i = 0; i < s->n; i++)
        if (strcmp(s->v[i].name, name) == 0) return &s->v[i];
    return NULL;
}

void sdef_push(SDefs *d, const char *name, char **names, Type **types, int count)
{
    if (d->n == d->cap) {
        d->cap = d->cap ? d->cap * 2 : 8;
        d->v = (SDef *)xrealloc(d->v, (size_t)d->cap * sizeof *d->v);
    }
    d->v[d->n].name  = xstrdup(name);
    d->v[d->n].names = names;
    d->v[d->n].types = types;
    d->v[d->n].count = count;
    d->n++;
}

SDef *sdef_find(SDefs *d, const char *name)
{
    for (int i = 0; i < d->n; i++)
        if (strcmp(d->v[i].name, name) == 0) return &d->v[i];
    return NULL;
}

void stack_push_int(int **v, int *n, int *cap, int x)
{
    if (*n == *cap) {
        *cap = *cap ? *cap * 2 : 4;
        *v = (int *)xrealloc(*v, (size_t)*cap * sizeof(int));
    }
    (*v)[(*n)++] = x;
}

