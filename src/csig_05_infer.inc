/* csig_05_infer.inc — codegen_sig.c 的片段：推断入口：infer_one_sig / infer_sigs / infer_program 与多模块入口
 *
 *  codegen_sig.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_sig.c, build/codegen_sig.o 要重建 —— 见
 *  Makefile 的 CSIG_INCS。
 */

static void infer_one_sig(CG *g, Sig *s)
{
    if (!s->body) return;
    LTys t = {0};

    /* Top-level bindings come first: a lambda body calling another lambda
     * resolves the callee through them (the callee is not a local of the
     * body being walked). Parameters are pushed after and replace any
     * same-named global, so the innermost binding wins, and body locals are
     * collected last for the same reason. */
    lt_copy(&t, &g->globals);

    for (int i = 0; i < s->arity; i++) {
        if (s->pnames && s->pnames[i]) {
            /* A parameter shadows a same-named global even before its type is
             * pinned: leaving the global's type visible would let the body
             * inherit it and freeze the wrong return type (see lt_remove). A
             * NULL type still occupies the name so the body never falls back
             * to the global. */
            lt_remove(&t, s->pnames[i]);
            lt_push(&t, s->pnames[i], s->params[i]);
        }
    }
    /* Phase-2 captures: a lambda body may read outer locals, typed by the
     * capture pass (which reruns each fixed-point round). Push them before
     * the body's own locals, which shadow on a same-name collision. */
    if (s->is_lambda && s->node) {
        Node *fn = s->node;
        for (int i = 0; i < fn->as.funclit.cap_count; i++)
            if (fn->as.funclit.cap_names[i] && fn->as.funclit.cap_types[i])
                lt_push(&t, fn->as.funclit.cap_names[i],
                        fn->as.funclit.cap_types[i]);
    }
    collect_known(g, s->body, &t);
    g->scope = t;                 /* readable by infer_node_type */
    /* Seed a defaulted parameter's type from its default expression when the
     * param is still untyped — `b = 3` pins b to int, `c = base` to base's
     * type. A default that depends on a still-untyped earlier param
     * (`b = a * 2`) yields nothing this round and is pinned on a later one,
     * once a call site typed `a`; the fixed point drives that. */
    if (s->defaults) {
        for (int i = 0; i < s->arity; i++) {
            if (!s->defaults[i] || s->params[i]) continue;
            Type *dt = infer_node_type(g, s->defaults[i]);
            if (dt) s->params[i] = dt;
        }
    }
    walk_sigs(g, s->body, &t, s);
    g->scope = (LTys){0};
    lt_free(&t);

    /* The "parameter has no known type" check is deliberately NOT here: it
     * would fire on the first fixed-point round, before a call site in another
     * function body has had a chance to pin the parameter. It is deferred to
     * a single post-loop validation in infer_sigs() instead. */
}

/* Unannotated parameters and return types, filled from the call sites and the
 * `return` statements. Iterated to a fixed point because a call can shape the
 * caller: `g(f(n))` gives g's return type a dependency on f's parameter, and f's
 * parameter may only be knowable from an argument g is handed. */

static void infer_sigs(CG *g, int check_unresolved_params)
{
    for (int round = 0; round <= g->sigs.n + 1; round++) {
        int changed = 0;
        /* Phase-2 captures refresh every round: a capture type depends on the
         * enclosing function's locals, which this same fixed point is still
         * resolving, so the lambda's captured view must track it. */
        capture_pass(g);

        /* Top-level statements are walked too, every round: an entry-point
         * call like `half(5)` sits outside every function body, but it is
         * exactly the shape that pins a parameter's type. Re-walking each
         * round also lets a top-level closure reassignment propagate the old
         * lambda's signature into the new one the moment the old one is
         * final (the N_ASSIGN branch), after which the new lambda's body
         * infers a return type on a later round — the same fixed-point game
         * a function body plays. */
        if (g->prog && g->prog->type == N_PROGRAM) {
            LTys t = {0};
            /* Seed the top-level scope with the types of top-level `let`s — a
             * closure bound at top level (`let f = (x) => ...; f(3)`) has to be
             * visible so its call site can find the lambda's TY_FUNC type. */
            collect_known(g, g->prog, &t);
            for (int i = 0; i < g->prog->as.program.count; i++) {
                Node *st = g->prog->as.program.stmts[i];
                if (st && st->type == N_EXPR_STMT) st = st->as.expr_stmt.expr;
                g->scope = t;
                changed += walk_sigs(g, st, &t, NULL);
            }
            g->scope = (LTys){0};
            lt_free(&t);
        }

        for (int i = 0; i < g->sigs.n; i++) {
            int before = 0;
            Sig *s = &g->sigs.v[i];
            for (int k = 0; k < s->arity; k++) if (s->params[k]) before++;
            if (s->ret) before++;
            infer_one_sig(g, s);
            int after = 0;
            for (int k = 0; k < s->arity; k++) if (s->params[k]) after++;
            if (s->ret) after++;
            if (after > before) changed = 1;
        }
        if (!changed) break;
    }

    /* Hand the result back to the emitter. The AST is still the owner of
     * `params`/`ret`, so this only fills the slots the source left NULL — the
     * function emitter then sees the same types the callsite pass resolved,
     * and a `%p0`/`define` can be spelled for a parameter nobody annotated.
     *
     * This is written back rather than read from `sigs` in cg_function
     * because a few emitters (the struct-literal `expect` type, the call
     * result) look the type up through the node itself. */
    for (int i = 0; i < g->sigs.n; i++) {
        Sig *s = &g->sigs.v[i];
        if (!s->node) continue;
        if (s->is_lambda) {
            Node *fn = s->node;
            if (!fn->as.funclit.ret) fn->as.funclit.ret = s->ret;
            for (int k = 0; k < s->arity; k++)
                if (!fn->as.funclit.param_types[k])
                    fn->as.funclit.param_types[k] = s->params[k];
        } else {
            if (!s->node->as.func.ret) s->node->as.func.ret = s->ret;
            for (int k = 0; k < s->arity; k++)
                if (!s->node->as.func.param_types[k]) {
                    s->node->as.func.param_types[k] = s->params[k];
                }
        }
    }

    /* Done: anything still unresolved is a genuine error (a parameter no call
     * site typed), not a placeholder a later round would have filled. A
     * module pass skips this: an imported module's exported functions have no
     * call site inside the module itself — their untyped parameters are
     * filled by the entry pass (or a sibling module) from cross-module call
     * sites, so failing here would reject every library module. */
    if (check_unresolved_params)
    for (int i = 0; i < g->sigs.n; i++) {
        Sig *s = &g->sigs.v[i];
        for (int k = 0; k < s->arity; k++)
            if (!s->params[k])
                ERRX(g, "line %zu: parameter '%s' of %s has no known type — "
                        "annotate it or call it with a value of a known type",
                     s->body ? s->body->line : 0,
                     s->pnames && s->pnames[k] ? s->pnames[k] : "?",
                     s->is_lambda ? "the lambda" : s->name);
    }
}

/* Core of the signature pass: collect + infer on ONE program, writing the
 * results back through to the AST. The caller owns `g` (zeroed before the
 * call, cleaned up after) so the multi-file entry can run a module pass, keep
 * its function signatures, then run the entry pass with them injected. */
static int infer_program(CG *g, Node *prog, int check_unresolved_params,
                         char *err, size_t err_size)
{
    if (err && err_size) err[0] = '\0';
    if (!prog || prog->type != N_PROGRAM) return 0;

    /* Local functions first: it stamps cnames and rewrites call sites, and
     * the signature collection below must see those names. Idempotent.
     * The CG's mod_idx seeds the synthetic-name namespace in the multi-file
     * build (set by codegen_infer_signatures_multi; 0 = entry / single file,
     * which keeps the historic __lume_lf_N spelling). */
    if (!lume_resolve_localfns(prog, g->mod_idx, err, err_size)) return -1;

    /* No IrBuf is attached: the pass only types nodes, it never emits. */
    g->prog = prog;

    /* Top-level and local functions alike: a local's return type is inferred
     * from its own returns exactly like a top-level one, under its cname. */
    int nfn = lume_collect_funcs(prog, NULL, 0);
    Node **fns = nfn > 0 ? xmalloc(sizeof(Node *) * (size_t)nfn) : NULL;
    if (nfn > 0) lume_collect_funcs(prog, fns, nfn);
    for (int i = 0; i < nfn; i++) {
        Node *n = fns[i];
        const char *fname = n->as.func.cname ? n->as.func.cname
                                             : n->as.func.name;
        sig_push(&g->sigs, fname, n->as.func.ret,
                 n->as.func.param_types, n->as.func.arity);
        Sig *s = &g->sigs.v[g->sigs.n - 1];
        s->body   = n->as.func.body;
        s->pnames = n->as.func.names;
        s->node   = n;
        s->required = n->as.func.required;
        s->defaults = n->as.func.defaults;
    }
    free(fns);
    Node **top  = prog->as.program.stmts;
    int    ntop = prog->as.program.count;
    /* Structs too: resolving `a.x` asks which field `x` is, and a field type
     * is only known once the declaration is in the table. */
    for (int i = 0; i < ntop; i++) {
        Node *n = top[i];
        if (n && n->type == N_TYPE_DECL)
            sdef_push(&g->structs, n->as.type_decl.name, n->as.type_decl.field_names,
                      n->as.type_decl.field_types, n->as.type_decl.count);
    }

    /* Every lambda gets its mangled name and its Sig before inference starts
     * (see preregister_lambdas), and the top-level `let` types are collected
     * once so every function body's scope can see them. Both are safe here:
     * nothing holds a `Sig *` or aliases `g->globals` while they grow. */
    preregister_lambdas(g, prog, 0);
    collect_known(g, prog, &g->globals);

    infer_sigs(g, check_unresolved_params);  /* fills g->sigs, writes to the AST */

    if (err && err_size && g->err[0])
        snprintf(err, err_size, "%s", g->err);
    return g->err[0] ? -1 : 0;
}

static void cleanup_cg(CG *g)
{
    for (int i = 0; i < g->sigs.n; i++) free(g->sigs.v[i].name);
    free(g->sigs.v);
    for (int i = 0; i < g->structs.n; i++) free(g->structs.v[i].name);
    free(g->structs.v);
    lt_free(&g->scope);
    lt_free(&g->globals);
    memset(&g->sigs, 0, sizeof g->sigs);
    memset(&g->structs, 0, sizeof g->structs);
    memset(&g->scope, 0, sizeof g->scope);
    memset(&g->globals, 0, sizeof g->globals);
}

/* Run the signature pass over a whole program, without emitting anything.
 *
 * Exported so the *driver* can run it once before it dispatches: both native
 * backends (this one and the libLLVM walker in llvm_codegen.c) read the
 * function signatures straight off the AST, so guessing them separately in two
 * translation units is how the two would drift apart and quietly produce IR
 * that agrees with neither the source nor each other. The pass is idempotent —
 * everything it fills in is a slot the source left NULL, so a second run sees
 * nothing to do. */
int codegen_infer_signatures(Node *prog, char *err, size_t err_size)
{
    CG g;
    memset(&g, 0, sizeof g);
    int rc = infer_program(&g, prog, 1, err, err_size);
    cleanup_cg(&g);
    return rc;
}

/* Multi-file entry: imported module ASTs participate in the signature pass
 * so cross-module calls (`policy.decide(...)`) resolve their callee's
 * signature. mods[0] is the entry program (its unresolved parameters are
 * rejected); mods[1..] are the imported modules, in dependency order, with
 * alias_list[m] every alias any loaded module uses for mods[m] — the entry's
 * `as` names plus module-side imports. Each module's functions are
 * registered under "<ns>.<name>" for each referencing alias so a member call
 * resolves unambiguously, and each module's own pass runs with the
 * unresolved-parameter check disabled — an imported module's exported
 * functions have no call site inside the module itself; their untyped
 * parameters are filled by the entry's cross-module call sites. */
/* Collect a module's lambdas into the shared signature table (multi-file
 * builds). Mirrors preregister_lambdas' traversal, but pushes into an
 * arbitrary table with the lambda's already-stamped cname as the key: the
 * entry's fixed point then re-runs each lambda's body with every
 * "<ns>.<name>" signature visible, so a body calling an imported function
 * resolves its return type (see the caller for why this matters). */
static void multi_collect_lambdas(Node *n, Sigs *shared)
{
    if (!n) return;
    switch (n->type) {
    case N_FUNC_LIT:
        if (n->as.funclit.cname) {
            sig_push(shared, n->as.funclit.cname, n->as.funclit.ret,
                     n->as.funclit.param_types, n->as.funclit.arity);
            Sig *s = &shared->v[shared->n - 1];
            s->is_lambda = 1;
            s->body   = n->as.funclit.body;
            s->pnames = n->as.funclit.names;
            s->node   = n;
            s->required = n->as.funclit.required;
            s->defaults = n->as.funclit.defaults;
        }
        multi_collect_lambdas(n->as.funclit.body, shared);
        return;
    case N_PROGRAM: case N_BLOCK:
        for (int i = 0; i < n->as.block.count; i++)
            multi_collect_lambdas(n->as.block.stmts[i], shared);
        return;
    case N_FUNC_DECL:
        multi_collect_lambdas(n->as.func.body, shared);
        return;
    case N_LET:        multi_collect_lambdas(n->as.let.init, shared); return;
    case N_LET_PAT:    multi_collect_lambdas(n->as.letpat.init, shared); return;
    case N_LET_EXPR:
        multi_collect_lambdas(n->as.letx.init, shared);
        multi_collect_lambdas(n->as.letx.body, shared);
        return;
    case N_IF:
        multi_collect_lambdas(n->as.ifs.cond, shared);
        multi_collect_lambdas(n->as.ifs.then, shared);
        multi_collect_lambdas(n->as.ifs.els,  shared);
        return;
    case N_WHILE:
        multi_collect_lambdas(n->as.whiles.cond, shared);
        multi_collect_lambdas(n->as.whiles.body, shared);
        return;
    case N_FOR:
        multi_collect_lambdas(n->as.fors.init,     shared);
        multi_collect_lambdas(n->as.fors.cond,     shared);
        multi_collect_lambdas(n->as.fors.incr,     shared);
        multi_collect_lambdas(n->as.fors.iterable, shared);
        multi_collect_lambdas(n->as.fors.body,     shared);
        return;
    case N_RETURN:     multi_collect_lambdas(n->as.ret.expr, shared); return;
    case N_EXPR_STMT:  multi_collect_lambdas(n->as.expr_stmt.expr, shared); return;
    case N_ASSIGN:
        multi_collect_lambdas(n->as.assign.value, shared);
        return;
    case N_CALL:
        multi_collect_lambdas(n->as.call.callee, shared);
        for (int i = 0; i < n->as.call.argc; i++)
            multi_collect_lambdas(n->as.call.args[i], shared);
        return;
    default:
        return;
    }
}

int codegen_infer_signatures_multi(Node **mods, const char ***alias_list,
                                   const int *alias_cnt, int nmods,
                                   char *err, size_t err_size)
{
    if (err && err_size) err[0] = '\0';
    if (!mods || nmods <= 0 || !mods[0] || mods[0]->type != N_PROGRAM) return 0;

    Sigs shared = {0};   /* "<ns>.<name>" → module function Sig, injected below */
    int rc = 0;

    for (int m = 1; m < nmods && !rc; m++) {
        Node *prog = mods[m];
        int na = (alias_list && alias_cnt) ? alias_cnt[m] : 0;
        if (!prog || prog->type != N_PROGRAM || na <= 0) continue;
        CG g;
        memset(&g, 0, sizeof g);
        g.mod_idx = m;   /* synthetic names in this file carry the module index */
        if (infer_program(&g, prog, 0, err, err_size) != 0) rc = -1;

        if (!rc) {
            int nfn = lume_collect_funcs(prog, NULL, 0);
            Node **fns = nfn > 0 ? xmalloc(sizeof(Node *) * (size_t)nfn) : NULL;
            if (nfn > 0) lume_collect_funcs(prog, fns, nfn);
            for (int i = 0; i < nfn; i++) {
                Node *n = fns[i];
                const char *fname = n->as.func.cname ? n->as.func.cname
                                                     : n->as.func.name;
                /* One key per referencing alias — a module chain (A imports
                 * B) resolves B's members under A's alias, not only under
                 * the entry's. */
                for (int k = 0; k < na; k++) {
                    const char *ns = alias_list[m][k];
                    /* strlen(ns) + strlen(fname) + 2 is exact: the joined name
                     * is ns + '.' + fname, plus the NUL. snprintf is used only
                     * to drop the sprintf this TU had — the size is not a
                     * guess, so nothing can be truncated here. */
                    size_t nq = strlen(ns) + strlen(fname) + 2;
                    char *q = xmalloc(nq);
                    snprintf(q, nq, "%s.%s", ns, fname);
                    sig_push(&shared, q, n->as.func.ret,
                             n->as.func.param_types, n->as.func.arity);
                    Sig *ss = &shared.v[shared.n - 1];
                    ss->body   = n->as.func.body;
                    ss->pnames = n->as.func.names;
                    ss->node   = n;
                    ss->required = n->as.func.required;
                    ss->defaults = n->as.func.defaults;
                    free(q);
                }
            }
            free(fns);
        }
        if (!rc) {
            /* Module lambdas join the shared table too. A module's own
             * inference pass has no dependency signatures: its member calls
             * into an imported module (`(t: float) => a.f(t)`) resolve
             * nothing, so an expression-bodied lambda leaves funclit.ret
             * NULL and the emitter spells `define void` around a body that
             * ends in `ret double`. Re-running the lambda's Sig in the
             * ENTRY fixed point — where every "<ns>.<name>" key is visible
             * — lets its return/parameter types resolve and write back
             * into the AST (the infer_sigs write-back only fills empty
             * slots, so the earlier pass's partial results are kept).
             * cnames are already stamped by this module's infer_program. */
            multi_collect_lambdas(prog, &shared);
        }
        cleanup_cg(&g);
    }

    if (!rc) {
        CG g;
        memset(&g, 0, sizeof g);
        /* Inject the module signatures before the entry's fixed point so a
         * member call's callee resolves on the first round. */
        for (int i = 0; i < shared.n; i++) {
            Sig *ms = &shared.v[i];
            sig_push(&g.sigs, ms->name, ms->ret, ms->params, ms->arity);
            Sig *s = &g.sigs.v[g.sigs.n - 1];
            s->body     = ms->body;
            s->pnames   = ms->pnames;
            s->node     = ms->node;
            s->is_lambda = ms->is_lambda;
            s->phmask   = ms->phmask;
            s->required = ms->required;
            s->defaults = ms->defaults;
        }
        if (infer_program(&g, mods[0], 1, err, err_size) != 0) rc = -1;
        cleanup_cg(&g);
    }

    for (int i = 0; i < shared.n; i++) {
        free(shared.v[i].name);
        /* params is the module node's own array — the AST owns it, and the
         * injected entry sigs borrow it; do not free it here. */
    }
    free(shared.v);
    return rc;
}
