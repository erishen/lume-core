void scope_decl(Checker *c, CScope *s, const char *name, Type *t, size_t line) {
    if (!is_builtin_name(name)) {
        for (CSym *it = s->syms; it; it = it->next) {
            if (strcmp(it->name, name) == 0) {
                ck_fail(c, line,
                        "duplicate declaration of '%s' in the same scope", name);
                return;
            }
        }
    }
    scope_put(s, name, t);
}

CSym *scope_sym(CScope *s, const char *name) {
    for (CScope *sc = s; sc; sc = sc->parent) {
        for (CSym *it = sc->syms; it; it = it->next)
            if (strcmp(it->name, name) == 0) return it;
    }
    return NULL;
}

Type *scope_get(CScope *s, const char *name) {
    CSym *sym = scope_sym(s, name);
    return sym ? sym->type : NULL;
}

void scope_mark_empty_list(CScope *s, const char *name, int on) {
    CSym *sym = scope_sym(s, name);
    if (sym) sym->empty_list_init = on ? 1 : 0;
}

void scope_put_ns(CScope *s, const char *name, Module *m) {
    CNS *ns = calloc(1, sizeof(CNS));
    ns->name = strdup(name);
    ns->mod = m;
    ns->next = s->nss;
    s->nss = ns;
}

Module *scope_get_ns(CScope *s, const char *name) {
    for (CScope *sc = s; sc; sc = sc->parent) {
        for (CNS *it = sc->nss; it; it = it->next)
            if (strcmp(it->name, name) == 0) return it->mod;
    }
    return NULL;
}

StructDef *find_struct(Checker *c, const char *name) {
    for (StructDef *d = c->structs; d; d = d->next)
        if (strcmp(d->name, name) == 0) return d;
    return NULL;
}

void add_struct(Checker *c, const char *name, Type *t) {
    StructDef *d = calloc(1, sizeof(StructDef));
    d->name = strdup(name);
    d->type = t;
    d->next = c->structs;
    c->structs = d;
}

EnumDef *find_enum(Checker *c, const char *name) {
    for (EnumDef *d = c->enums; d; d = d->next)
        if (strcmp(d->name, name) == 0) return d;
    return NULL;
}

void add_enum(Checker *c, EnumDef *d) {
    d->next = c->enums;
    c->enums = d;
}

/* Two payload types are "the same" for or-pattern binds: same kind, and
 * for the named kinds the same name. Deliberately stricter than
 * type_compat — an or-pattern arm has ONE binding set, so `A(x: int) |
 * B(x: float)` is rejected rather than silently widened (write two arms). */
static bool pat_types_same(Type *a, Type *b) {
    if (!a || !b) return true;              /* unstamped: nothing to compare */
    if (a->kind != b->kind) return false;
    if (a->name || b->name) return a->name && b->name &&
                                  strcmp(a->name, b->name) == 0;
    return true;
}

/* Validate one pattern list — a match arm's or-pattern, or an if-let's.
 *  - every pattern must name a variant of `ed` and bind exactly its
 *    payload count (skipped when ed is NULL: an untyped scrutinee, where
 *    nothing can be validated);
 *  - `_` binds nothing;
 *  - no variant twice inside the list;
 *  - the alternatives bind the same names with the same types.
 * Returns pats[0].bindc — the arm's single binding-set size. */
int ck_pat_list(Checker *c, MatchPat *pats, int patc, EnumDef *ed,
                size_t line) {
    for (int pi = 0; pi < patc; pi++) {
        MatchPat *pat = &pats[pi];
        if (strcmp(pat->vname, "_") == 0) {
            if (pat->bindc > 0)
                ck_fail(c, line, "the '_' match pattern binds no payload");
            continue;
        }
        if (ed) {
            int vi = -1;
            for (int j = 0; j < ed->vcount; j++)
                if (strcmp(ed->vnames[j], pat->vname) == 0) { vi = j; break; }
            if (vi < 0) {
                ck_fail(c, line, "enum '%s' has no variant '%s'",
                        ed->name, pat->vname);
                continue;
            }
            if (ed->vfield_counts[vi] != pat->bindc)
                ck_fail(c, line,
                        "variant '%s' carries %d payload field(s), "
                        "arm binds %d",
                        pat->vname, ed->vfield_counts[vi], pat->bindc);
        }
        for (int pj = 0; pj < pi; pj++)
            if (strcmp(pats[pj].vname, pat->vname) == 0)
                ck_fail(c, line, "duplicate match pattern '%s'", pat->vname);
    }
    if (patc > 1) {
        for (int pi = 1; pi < patc; pi++) {
            if (pats[pi].bindc != pats[0].bindc)
                ck_fail(c, line,
                        "or-pattern alternatives must bind the same names "
                        "(%d vs %d)", pats[0].bindc, pats[pi].bindc);
            for (int k = 0; k < pats[0].bindc && k < pats[pi].bindc; k++) {
                if (strcmp(pats[pi].binds[k], pats[0].binds[k]) != 0)
                    ck_fail(c, line,
                            "or-pattern alternatives must bind the same "
                            "names ('%s' vs '%s')",
                            pats[0].binds[k], pats[pi].binds[k]);
                Type *t0 = pats[0].vfield_types ? pats[0].vfield_types[k]
                                                : NULL;
                Type *t1 = pats[pi].vfield_types ? pats[pi].vfield_types[k]
                                                 : NULL;
                if (!pat_types_same(t0, t1))
                    ck_fail(c, line,
                            "or-pattern binding '%s' has conflicting types "
                            "('%s' vs '%s')",
                            pats[0].binds[k], ty_str(t0), ty_str(t1));
            }
        }
    }
    return pats[0].bindc;
}

/* Declare an arm's (already validated) binding set in the CURRENT scope —
 * the caller has already switched to a fresh child scope. Types come from
 * the first alternative's stamp; an untyped scrutinee or an unstamped
 * variant degrades to any. The first (collecting) walk uses scope_put —
 * the second walk re-declares. */
void ck_put_pat_binds(Checker *c, MatchPat *pats, int bindc, size_t line) {
    /* bindc is only an upper bound: both validators that could correct it
     * (ck_pat_list's arity clamp, the or-pattern same-names check) merely
     * record their complaint, so on error paths it can exceed pats[0]'s
     * stamped arrays — binds[] is exactly pats[0].bindc long and
     * vfield_types[] is the resolve_ctors full-variant stamp (vfieldc).
     * Skipping the excess is sound: every path that lands here has already
     * failed the run with a precise diagnostic. */
    if (bindc > pats[0].bindc) bindc = pats[0].bindc;
    if (pats[0].vfield_types && bindc > pats[0].vfieldc)
        bindc = pats[0].vfieldc;
    for (int k = 0; k < bindc; k++) {
        Type *pt = pats[0].vfield_types ? pats[0].vfield_types[k]
                                        : any_type();
        if (c->collecting)
            scope_put(c->scope, pats[0].binds[k], pt);
        else
            scope_decl(c, c->scope, pats[0].binds[k], pt, line);
    }
}

/* A constructor name resolves to its enum + variant. Linear over every
 * variant of every enum — the tables are file-sized, that is fine. */
EnumDef *find_ctor(Checker *c, const char *name, int *vidx) {
    for (EnumDef *d = c->enums; d; d = d->next)
        for (int i = 0; i < d->vcount; i++)
            if (strcmp(d->vnames[i], name) == 0) {
                if (vidx) *vidx = i;
                return d;
            }
    return NULL;
}

/* A variant name is a constructor file-wide (parser.c rewrites every bare
 * use), so a let/param/func with the same name would be silently unreachable
 * — the rewrite would win. Reject the declaration instead of letting the
 * name mean two things. */
void ck_ctor_shadow(Checker *c, const char *name, size_t line) {
    if (find_ctor(c, name, NULL))
        ck_fail(c, line,
                "'%s' shadows an enum constructor (variant names are "
                "reserved across the file)", name);
}

