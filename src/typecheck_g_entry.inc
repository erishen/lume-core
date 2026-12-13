/* ===================== program entry ===================== */

/* Module-aware entry (loader.c): `self` is the module being checked, `mods`
 * the loader registry. Plain single-file checks pass NULL/NULL/0. */
bool type_check_module(struct Module *self, struct Module **mods, int mod_count,
                       Node *prog, char *errbuf, size_t errbuf_size) {
    if (!prog || prog->type != N_PROGRAM) return true;

    /* Local functions first: stamp cnames and rewrite the call sites inside
     * each enclosing function, so every pass below sees the hoisted names
     * (SPEC §4.14). Idempotent; the native backends re-run it as a guard.
     * mods[0] is the entry module (loader registry order), so `self`'s index
     * seeds the synthetic-name namespace — a module that nests local
     * functions must not collide with the entry's or another module's. */
    int mod_idx = 0;
    if (mods && mod_count > 1)
        for (int i = 0; i < mod_count; i++)
            if (mods[i] == self) { mod_idx = i; break; }
    if (!lume_resolve_localfns(prog, mod_idx, errbuf, errbuf_size)) return false;

    Checker c;
    memset(&c, 0, sizeof(c));
    if (errbuf && errbuf_size) errbuf[0] = '\0';
    c.errbuf = errbuf;
    c.errbuf_size = errbuf_size;
    /* Up first: scope_new() links onto this Checker, and the very first scope
     * is created two lines below. Setting g_ck_scopes afterwards would leave
     * the root scope off c->all_scopes, so ck_free() would skip the symbols
     * declared at the top level of the script. */
    g_ck_scopes = &c; /* scope_new() chains onto this Checker */
    c.scope = scope_new(NULL);
    c.self = self;
    c.mods = mods;
    c.mod_count = mod_count;

    /* Builtins get a real function type (arity from LUME_BUILTIN_SIG) so the
     * call checker enforces argument count up front; builtins absent from the
     * table (type words / verb groups) keep the old loose TY_ANY seeding. */
    for (size_t i = 0; i < LUME_BUILTIN_COUNT; i++) {
        int mn, mx;
        if (builtin_sig(LUME_BUILTIN_NAMES[i], &mn, &mx)) {
            /* mn = lower bound, mx = upper bound (-1 = unbounded).
             * variadic is set whenever the contract accepts more than mn
             * (either unbounded or a bounded range), so the call checker
             * enforces argc >= mn and (for bounded) argc <= mx. */
            int variadic = (mx == -1 || mx != mn) ? 1 : 0;
            int maxargs = (mx == -1) ? -1 : mx;
            scope_put(c.scope, LUME_BUILTIN_NAMES[i],
                      type_func_arity(mn, variadic, maxargs, NULL, any_type()));
        } else {
            scope_put(c.scope, LUME_BUILTIN_NAMES[i], any_type());
        }
    }

    /* P1-3: builtins stay in their own outermost scope; top-level `let`s and
     * everything derived from them live one level in. The old layout seeded
     * builtins straight into the top-level scope, so the for-init shadow
     * check in ck_stmt (which has no fn_root boundary at top level) could not
     * tell a seeded builtin such as `ic` from a user local and rejected
     * `for (let ic = ...)` in a top-level script. scope_get() walks the
     * parent chain, so name resolution is unchanged everywhere; the check
     * simply stops before the builtin scope. */
    c.scope = scope_new(c.scope);

    /* Pass A: register every struct name before resolving any body, so
     * forward references between structs work. The def Type keeps the name:
     * named-struct strict checking keys off `TY_STRUCT.name`. */
    for (int i = 0; i < prog->as.program.count; i++) {
        Node *s = prog->as.program.stmts[i];
        if (s->type == N_TYPE_DECL) {
            if (find_struct(&c, s->as.type_decl.name)) {
                ck_fail(&c, s->line, "type '%s' already defined",
                        s->as.type_decl.name);
                break;
            }
            Type *def = type_anon_struct();
            def->name = strdup(s->as.type_decl.name);
            add_struct(&c, s->as.type_decl.name, def);
        }
    }

    /* Pass A2: register every enum name the same way (same namespace as
     * structs — a file cannot declare `type X` and `enum X`). */
    for (int i = 0; i < prog->as.program.count && !c.failed; i++) {
        Node *s = prog->as.program.stmts[i];
        if (s->type != N_ENUM_DECL) continue;
        if (find_enum(&c, s->as.enum_decl.name) ||
            find_struct(&c, s->as.enum_decl.name)) {
            ck_fail(&c, s->line, "type '%s' already defined",
                    s->as.enum_decl.name);
            break;
        }
        EnumDef *d = calloc(1, sizeof(EnumDef));
        d->name = strdup(s->as.enum_decl.name);
        d->vcount = s->as.enum_decl.vcount;
        d->vnames = calloc((size_t)d->vcount + 1, sizeof(char *));
        d->vfields = calloc((size_t)d->vcount + 1, sizeof(char **));
        d->vfield_types = calloc((size_t)d->vcount + 1, sizeof(Type **));
        d->vfield_counts = calloc((size_t)d->vcount + 1, sizeof(int));
        for (int j = 0; j < d->vcount; j++) {
            d->vnames[j] = strdup(s->as.enum_decl.vnames[j]);
            d->vfield_counts[j] = s->as.enum_decl.vfield_counts[j];
        }
        d->type = type_enum(d->name);
        add_enum(&c, d);
    }

    /* Pass B: fill struct fields. */
    if (!c.failed) {
        for (int i = 0; i < prog->as.program.count && !c.failed; i++) {
            Node *s = prog->as.program.stmts[i];
            if (s->type != N_TYPE_DECL) continue;
            Type *def = find_struct(&c, s->as.type_decl.name)->type;
            for (int j = 0; j < s->as.type_decl.count; j++)
                type_add_member(def, s->as.type_decl.field_names[j],
                                resolve(&c, s->as.type_decl.field_types[j],
                                        s->line));
            if (s->is_export)
                export_add(&c, s->as.type_decl.name, def);
        }
    }

    /* Pass B2: resolve enum payload types. Only the four scalars are
     * allowed: the value is a runtime map, and a named-struct payload would
     * have to travel as an aggregate through a map slot the emitters spell
     * as i8* — that needs an explicit boxing decision before it can be
     * more than a silent mismatch waiting to happen. */
    if (!c.failed) {
        for (int i = 0; i < prog->as.program.count && !c.failed; i++) {
            Node *s = prog->as.program.stmts[i];
            if (s->type != N_ENUM_DECL) continue;
            EnumDef *d = find_enum(&c, s->as.enum_decl.name);
            for (int j = 0; j < s->as.enum_decl.vcount && !c.failed; j++) {
                int fc = s->as.enum_decl.vfield_counts[j];
                if (fc == 0) continue;
                d->vfields[j] = calloc((size_t)fc + 1, sizeof(char *));
                d->vfield_types[j] = calloc((size_t)fc + 1, sizeof(Type *));
                for (int k = 0; k < fc && !c.failed; k++) {
                    d->vfields[j][k] = s->as.enum_decl.vfields[j][k];
                    Type *ft = resolve(&c, s->as.enum_decl.vfield_types[j][k],
                                       s->line);
                    TypeKind k2 = ft ? ft->kind : TY_ANY;
                    if (k2 != TY_INT && k2 != TY_FLOAT && k2 != TY_STRING &&
                        k2 != TY_BOOL && k2 != TY_ANY)
                        ck_fail(&c, s->line,
                                "enum payload field '%s' must be int, float, "
                                "string or bool (got %s)",
                                d->vfields[j][k], ty_str(ft));
                    d->vfield_types[j][k] = ft;
                }
            }
        }
    }

    /* Pass C: register function signatures (two passes so mutual recursion
     * between functions resolves). Local functions register too, under their
     * synthetic cname: the call sites inside the enclosing function were
     * rewritten to that name, and the source name exists in no scope at all,
     * so a call from anywhere else is an undefined variable — the scoping a
     * local declaration should have (SPEC §4.14). */
    {
        int nfn = lume_collect_funcs(prog, NULL, 0);
        Node **allfns = nfn > 0 ? malloc(sizeof(Node *) * (size_t)nfn) : NULL;
        if (nfn > 0) lume_collect_funcs(prog, allfns, nfn);
        for (int i = 0; i < nfn && !c.failed; i++) {
            Node *s = allfns[i];
            const char *fname = s->as.func.cname ? s->as.func.cname
                                                 : s->as.func.name;
            ck_ctor_shadow(&c, fname, s->line);
            /* Scratch resolved-param vector; type_func() copies it out, so
             * it lives in the arena and is abandoned (TODO.md P2). A malloc
             * here had no owner after the copy — LeakSanitizer on the fuzz
             * seed replay caught the orphan. */
            Type **params = arena_alloc(((size_t)s->as.func.arity + 1)
                                        * sizeof(Type *));
            memset(params, 0,
                   ((size_t)s->as.func.arity + 1) * sizeof(Type *));
            for (int j = 0; j < s->as.func.arity; j++) {
                params[j] = s->as.func.param_types[j]
                                ? resolve(&c, s->as.func.param_types[j], s->line)
                                : any_type();
                /* Write the resolved type back: the native emitters read the
                 * AST's param_types directly, and a TY_STRUCT shell spelled
                 * `Shape` must not be mistaken for a struct aggregate when the
                 * name is an enum (the emitters have no checker tables). Only
                 * annotated slots are written — NULL means "left to inference"
                 * and the signature pass keys off that. */
                if (s->as.func.param_types[j])
                    s->as.func.param_types[j] = params[j];
            }
            Type *ret = s->as.func.ret ? resolve(&c, s->as.func.ret, s->line)
                                       : any_type();
            if (s->as.func.ret)
                s->as.func.ret = ret;   /* same write-back, for the emitters */
            /* Tag the type with the declaration it was built from: the walk
             * that checks bodies has to tell "the entry registration put
             * here" from a same-name binding that shadowed it since
             * (`let f = (x) => x;` before `func f() {}`), and the node is the
             * only identity that survives the shadowing. */
            Type *fnty = type_func_arity(s->as.func.required, 0,
                                         s->as.func.arity, params, ret);
            fnty->func = s;
            scope_decl(&c, c.scope, fname, fnty, s->line);
            /* Only a top-level function can be exported; a local's export
             * flag is never set by the parser, and its cname must not leak
             * into the module surface anyway. */
            if (s->is_export && !s->as.func.cname)
                export_add(&c, s->as.func.name, fnty);
        }
        free(allfns);
    }

    /* Pass D: walk everything (function bodies included).
     *
     * Run twice, and the reason is `?`. A call `f()?` needs f's payload type,
     * which is only knowable from the `return { ok: X }` statements inside f --
     * and those may sit *after* the call in source order. One walk would leave
     * every payload unknown for a forward reference, and the emitters cannot
     * compile `?` against an unknown type (SPEC 8.1 #6), so the first walk is
     * there to fill the payloads in and the second is the one that reports.
     *
     * Walking twice is safe because the second walk can only find *more*: every
     * diagnostic the first one produced is produced again, and the loop below
     * returns before the second walk starts if the first failed. A payload can
     * make a previously-untyped `?` typed, which can surface a genuine type
     * error that the first walk (seeing `any` there) could not -- and that is
     * the point of doing it at all.
     *
     * Only function bodies matter for the collection, and ck_stmt already
     * walks them via ck_fn with the params bound, so no separate walker is
     * needed -- which is also what keeps the two walks seeing identical scopes. */
    for (int pass = 0; pass < 2 && !c.failed; pass++) {
        bool collect = (pass == 0);
        /* The collecting walk gets a scope of its own, parented on the one
         * holding the builtins, so that nothing it declares can be seen by the
         * walk that reports. Sharing one scope made the second walk re-declare
         * every top-level `let` into a scope the first walk had already bound,
         * which scope_decl correctly rejects as a duplicate -- a diagnostic
         * about the checker rather than about the program. Its bindings are
         * thrown away with it; only the Result payloads it records on the
         * function types survive, and those live on the Type objects, not here. */
        CScope *outer = c.scope;
        if (collect) c.scope = scope_new(outer);
        for (int i = 0; i < prog->as.program.count && !c.failed; i++)
            ck_stmt_mode(&c, prog->as.program.stmts[i], collect);
        if (collect) c.scope = outer;
    }

    /* Deferred diagnostics of the collecting walk: the second walk re-raises
     * them by re-walking the same nodes, but a walk-1 node mutation can make
     * an error unreproducible. If something was noted and the second walk
     * stayed silent, report the noted message rather than passing a program
     * the checker complained about (that swallow is how `let x: num = 1.5;`
     * used to type-check while every native backend refused or crashed). */
    if (!c.failed && c.collect_failed && c.collect_err[0] != '\0' &&
        errbuf && errbuf_size) {
        snprintf(errbuf, errbuf_size, "%s", c.collect_err);
        c.failed = true;
    }

    g_ck_scopes = NULL;
    ck_free(&c);
    return !c.failed;
}

bool type_check_program(Node *prog, char *errbuf, size_t errbuf_size) {
    return type_check_module(NULL, NULL, 0, prog, errbuf, errbuf_size);
}
