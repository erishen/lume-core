static void cg_def(CG *g, const char *sym, const char *title,
                   char **names, Type **params, int arity, Type *ret,
                   Node *body, int has_cap, Node *capfn, size_t line)
{
    Sig sig;
    memset(&sig, 0, sizeof sig);
    sig.ret = ret;
    g->cur = &sig;
    sig.name = xstrdup(title);

    /* L_top is the one body that arrives with its locals already scanned
     * (the driver's pass 1.7, which lifted the top-level bindings into
     * @lv_ globals): re-scanning would push a second set of entries, and
     * the pre-scanned table is the thing whose slots name the globals the
     * function bodies read. Every other define starts from an empty table
     * and scans its own body here. */
    Asgs saved = g->locals;
    int preset = g->scanning_top && g->preset_locals;
    if (preset) {
        g->locals = *g->preset_locals;
    } else {
        memset(&g->locals, 0, sizeof g->locals);
    }
    /* While-statement scope marks pair up per function: the scan below
     * pushes saved entries from the current global while-count on; reset
     * the emit counter to the same base so this function's cg_while reads
     * its own entries (L_top's pre-scan happened in the driver, so its
     * base is whatever the pre-scan advanced the counter to). Preset mode
     * (L_top) is special: pass 1.7 recorded L_top's while marks from
     * counter 0, while every named function re-uses the post-pre-scan
     * counter as its own base — so preset mode must read from 0 or it
     * picks up the last emitted function's marks and truncates the locals
     * table to a foreign size (reading uninitialized Asg entries). */
    int wh_base = g->wh_idx;
    if (preset) wh_base = 0;

    /* A define is its own function: a `break` inside it can never target a
     * loop in whoever is being emitted around it (no loop can span a define
     * boundary in this backend, so the stacks are always empty here anyway —
     * the reset is what keeps that invariant load-bearing instead of lucky).
     * With an empty stack the N_BREAK emitter reports "'break' outside a
     * loop" instead of branching into another function. */
    int *saved_brk = g->brk; int snbrk = g->nbrk, scbrk = g->cbrk;
    int *saved_cnt = g->cnt; int sncnt = g->ncnt, sccnt = g->ccnt;
    g->brk = g->cnt = NULL; g->nbrk = g->ncnt = g->cbrk = g->ccnt = 0;

    /* parameters first, so their slots exist before the body scan. A struct
     * parameter is *already* a pointer (`%pN`), so it keeps the parameter and
     * skips the alloca/store dance below. */
    if (params) {
        for (int i = 0; i < arity; i++) {
            char pslot[48];
            snprintf(pslot, sizeof pslot, "%%p%d", i);
            asg_push(&g->locals, names[i], params[i],
                     params[i] && params[i]->kind == TY_STRUCT ? pslot : NULL,
                     0);
        }
    }
    if (!preset) scan_block(g, body);
    g->wh_idx = wh_base;   /* emit reads this function's saved entries */

    /* Phase-2 captures: each captured name gets a `%cap<i>` slot. The creation
     * site (cg_funclit) stored the address of the outer variable's slot into
     * the cap array; this slot is how the body's own N_VAR / N_ASSIGN reads
     * and writes reach it. The alloca pass skips the %cap prefix, so no stack
     * cell is needed — the slot IS the array element. */
    if (capfn) {
        for (int i = 0; i < capfn->as.funclit.cap_count; i++) {
            char capslot[48];
            snprintf(capslot, sizeof capslot, "%%cap%d", i);
            asg_push(&g->locals, capfn->as.funclit.cap_names[i],
                     capfn->as.funclit.cap_types[i], capslot, 0);
        }
    }

    const char *rty = llvm_type_of(ret);

    EMIT(g, "\n; --- %s ---\n", title);
    EMIT(g, "define ");
    if (rty) EMIT(g, "%s ", rty); else EMIT(g, "void ");
    EMIT(g, "@%s(", sym);
    if (has_cap) EMIT(g, "i8* %%cap");
    for (int i = 0; i < arity; i++) {
        const char *pt = params && params[i] ? llvm_ptr_type_of(params[i]) : NULL;
        if (!pt) ERRX(g, "line %zu: parameter '%s' has no codegen type",
                      line, names ? names[i] : "?");
        EMIT(g, "%s%s %%p%d", (has_cap || i) ? ", " : "", pt, i);
    }
    EMIT(g, ") {\n");

    /* entry: one alloca per local, then seed the parameters */
    EMIT(g, "entry:\n");
    for (int i = 0; i < g->locals.n; i++) {
        Asg *a = &g->locals.v[i];
        /* A struct *parameter* already is its slot (it arrived as a pointer);
         * a struct local still needs an alloca. Locals always live in %lv_. */
        if (strncmp(a->slot, "%lv_", 4) != 0) continue;
        const char *lt = llvm_type_of(a->ty);
        if (!lt) ERRX(g, "line %zu: variable '%s' has no codegen type", line, a->name);
        EMIT(g, "  %s = alloca %s\n", a->slot, lt);
    }
    /* Seed the globals-shadowing locals the scan's N_ASSIGN arm registered:
     * the interpreter's env lookup hands a body the top-level name's current
     * value, so an unseeded alloca first-reads stack garbage (the §8.1 #10
     * write-side half: reads already resolve through gvar_find, writes did
     * not start from the global). Done after the alloca pass so every slot
     * exists; before the body so the seed dominates every use. Named
     * structs are reference-shaped at their global and stay skipped. */
    for (int i = 0; i < g->locals.n; i++) {
        Asg *a = &g->locals.v[i];
        if (!a->shadow) continue;
        if (a->ty && a->ty->kind == TY_STRUCT && a->ty->name) continue;
        Asg *gv = gvar_find(&g->gvars, a->name);
        const char *lt = llvm_type_of(a->ty);
        if (!gv || !lt || strncmp(a->slot, "%lv_", 4) != 0) continue;
        char ld[128];
        snprintf(ld, sizeof ld, "%%gv%ds%d", i, g->tid++);
        EMIT(g, "  %s = load %s, %s* %s\n", ld, lt, lt, gv->slot);
        EMIT(g, "  store %s %s, %s* %s\n", lt, ld, lt, a->slot);
    }
    if (params) {
        for (int i = 0; i < arity; i++) {
            if (params[i] && params[i]->kind == TY_STRUCT) continue;
            const char *pt = llvm_type_of(params[i]);
            EMIT(g, "  store %s %%p%d, %s* %s\n", pt, i, pt,
                 asg_find(&g->locals, names[i], 0)->slot);
        }
    }

    if (body) cg_block(g, body);

    /* A basic block must end with a terminator. A struct-returning function
     * produces its aggregate in the body, so `ret %Rect 0` would not even
     * parse — such a body is expected to have returned already.
     *
     * Note the fallback is emitted unconditionally: it may look like dead code
     * right after a `return`, but it is what closes blocks the body opened and
     * never filled — `if (c) { return 1; }` with no else leaves an empty
     * `Lend` block that has no terminator of its own. Do not "simplify" the
     * trailing terminator away by sniffing the tail of the buffer. */
    /* The synthetic top body is the one that forwards `main()`'s result — see
     * capture_main below. */
    if (g->exit_tmp[0])  EMIT(g, "  ret %s %s\n", rty ? rty : "i64", g->exit_tmp);
    else if (!rty)       EMIT(g, "  ret void\n");
    else if (rty[0] == '%') EMIT(g, "  unreachable\n");
    /* A floating-point literal needs a decimal point: `ret double 0` is not
     * an integer constant and clang rejects it. Only `double` is affected —
     * every other scalar type the emitter can spell is an integer.
     *
     * Same story for a pointer: `ret i8* 0` is not a pointer constant, LLVM
     * spells the null pointer `null`. A Result-returning function is the first
     * thing to reach this line with a pointer result type (every `if` on the
     * way out of the body can leave it falling through), and the illegal IR
     * surfaced as `integer constant must have integer type` from clang. */
    else if (strncmp(rty, "double", 6) == 0) EMIT(g, "  ret double 0.0\n");
    else if (rty[strlen(rty) - 1] == '*') EMIT(g, "  ret %s null\n", rty);
    else                 EMIT(g, "  ret %s 0\n", rty);

    EMIT(g, "}\n");

    free(g->brk); free(g->cnt);
    g->brk = saved_brk; g->nbrk = snbrk; g->cbrk = scbrk;
    g->cnt = saved_cnt; g->ncnt = sncnt; g->ccnt = sccnt;

    if (preset) {
        /* The pre-scanned table stays owned by the driver (it is freed right
         * after this define closes) and the copy here is shallow, so the
         * driver's `v` is the same block. Emit-time binds — a match arm, a
         * `let` expression inside the top-level body — push onto this table
         * and asg_push's xrealloc can therefore MOVE it: the driver would go
         * on holding the old block and free it at the end, a double free
         * (ASan caught exactly that on a fuzzed top-level let expression).
         * Publish the live vector back before dropping the copy. */
        *g->preset_locals = g->locals;
        memset(&g->locals, 0, sizeof g->locals);
    } else {
        asgs_free(&g->locals);
    }
    g->locals = saved;
    free(sig.name);
    g->cur = NULL;
}

void cg_function(CG *g, Node *fn)
{
    char sym[256];
    /* A local function is defined (and called) under its synthetic cname;
     * top-level functions keep their source name. */
    const char *fname = fn->as.func.cname ? fn->as.func.cname
                                          : fn->as.func.name;
    snprintf(sym, sizeof sym, "L_%s", fname);
    cg_def(g, sym, fname, fn->as.func.names,
           fn->as.func.param_types, fn->as.func.arity, fn->as.func.ret,
           fn->as.func.body, 0, NULL, fn->line);
}

/* A closure's `define`: the lambda node the signature pass named, emitted with
 * the leading capture parameter its call sites always pass. The body runs
 * through the same cg_def as a named function; the capture context is the cap
 * array the creation site built (phase 2 free-variable capture), and the
 * captured names are registered as `%cap<i>` slots so the body reads and
 * writes them through the array. */

void cg_closure(CG *g, Node *fn)
{
    if (!fn->as.funclit.cname)
        ERRX(g, "line %zu: internal: closure was never given a mangled name",
             fn->line);
    cg_def(g, fn->as.funclit.cname, fn->as.funclit.cname,
           fn->as.funclit.names, fn->as.funclit.param_types,
           fn->as.funclit.arity, fn->as.funclit.ret,
           fn->as.funclit.body, 1, fn, fn->line);
}
