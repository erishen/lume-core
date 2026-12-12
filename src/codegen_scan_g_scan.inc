/* The type a `for (x in it)` variable binds to.
 *
 * The checker is satisfied with `any` here (it only checks that the body uses
 * x consistently), but the native backend has to spell a type for the entry
 * block's alloca, and `any` has none. So the iterable is read directly:
 * a list yields its element type, an anonymous struct literal is a map and the
 * variable is the string key. */

static Type *for_in_elem_type(CG *g, Node *n)
{
    Type *t = infer_node_type(g, n->as.fors.iterable);

    /* ERR, not ERRX: this one returns a Type * and ERRX's bare `return;` does
     * not compile there; ERR's `return NULL;` is the honest failure value. */
    if (t && t->kind == TY_LIST) {
        if (!t->elem)
            ERR(g, "line %zu: cannot infer what a list of this type holds to "
                   "iterate it (annotate the list)", n->line);
        return t->elem;
    }
    if (t && t->kind == TY_STRUCT && !t->name) return type_prim(TY_STRING);

    ERR(g, "line %zu: the native backend can only iterate a list or a map in "
            "a 'for ... in' loop", n->line);
    return NULL;
}

/* The @lv_ global slot a top-level binding is lifted into (SPEC 8.1 #10).
 * Numbered like asg_push's %lv_ slots so two same-name bindings (a for-in
 * variable rebound by a later `let`) never share storage. */

static void gvar_slot(char *buf, size_t cap, const char *name)
{
    static int s_uid = 0;
    snprintf(buf, cap, "@lv_%s_%d", name, s_uid++);
}

/* The "cannot infer" hint: when the init is a call, name the callee — the
 * rule users must apply (annotate local-function/native-call bindings, while
 * imported-function results do infer) is otherwise impossible to recall from
 * a bare variable name (语言演进提案 P0-4). */
static void infer_hint(char *buf, size_t cap, Node *init)
{
    if (init && init->type == N_CALL && init->as.call.callee &&
        init->as.call.callee->type == N_VAR)
        snprintf(buf, cap,
                 " (the return type of '%s' is not inferable here — annotate "
                 "the binding with an explicit type, e.g. ': float[]')",
                 init->as.call.callee->as.var.name);
    else
        snprintf(buf, cap, " (add an explicit annotation)");
}

static void scan_stmt(CG *g, Node *n)
{
    if (!n) return;

    switch (n->type) {
    case N_LET: {
        Type *ty = n->as.let.annot ? n->as.let.annot : infer_node_type(g, n->as.let.init);
        if (!ty) {
            char hint[160];
            infer_hint(hint, sizeof hint, n->as.let.init);
            ERRX(g, "line %zu: cannot infer a type for '%s'%s",
                 n->line, n->as.let.name, hint);
        }
        /* `let f: fn(int) => int = (x) => x * 2;` (SPEC §4.8): the annotated
         * TY_FUNC carries no back-pointer of its own, but `f(3)` recovers the
         * lambda through Type.func — thread the literal through so the call
         * emitter can pin the parameter types. Same wiring as
         * infer_node_type's N_FUNC_LIT case. */
        if (ty->kind == TY_FUNC && !ty->func && n->as.let.init &&
            n->as.let.init->type == N_FUNC_LIT)
            ty->func = n->as.let.init;
        /* Block scoping (P1-9): a `let` owned by a block — even a block at
         * the module top level (an `if`/`while`/`{}` in the module body) —
         * carries a non-zero end_line from parse_block. Such a binding dies
         * with its block and must NOT become module storage: if it were
         * pushed into gvars (and aliased onto the same @lv_ slot as the
         * outer global it shadows), it would leak past the block and the
         * native backends would disagree with the interpreter. So only a
         * genuine module-storage binding (end_line == 0) takes the global
         * path; everything block-scoped falls through to the local-only
         * branch below, which stamps end_line and lets asg_find scope it. */
        if (g->scanning_top && n->as.let.end_line == 0) {
            /* A top-level binding is module storage: the same @lv_ global is
             * registered as a gvar (what function bodies resolve through)
             * and as L_top's own local (what the top level's stores hit), so
             * a mutation the top level makes after a function is defined is
             * visible when that function runs — the interpreter's env
             * semantics, spelled as one shared slot. */
            char slot[128];
            gvar_slot(slot, sizeof slot, n->as.let.name);
            asg_push(&g->gvars, n->as.let.name, ty, slot, n->line);
            asg_push(&g->locals, n->as.let.name, ty, slot, n->line);
            break;
        }
        asg_push(&g->locals, n->as.let.name, ty, NULL, n->line);
        /* Block scoping (P1-9): stamp the let's live range (the owning
         * block's closing-brace line; 0 = top level / for-init). */
        g->locals.v[g->locals.n - 1].end_line = n->as.let.end_line;
        break;
    }

    case N_LET_PAT: {
        /* One binding per pattern name, registered exactly like a `let`:
         * a top-level name becomes module storage (the @lv_ global plus
         * L_top's own local), a function-local name a plain local. The
         * types were stamped by the checker; a NULL stamp means the map's
         * shape was unknown, which has no codegen type — the wall `m.x`
         * hits on a dynamic map, reported here because a binding needs a
         * slot. The init is an expression and needs no scanning of its
         * own (lambdas inside it are pre-registered elsewhere). */
        for (int i = 0; i < n->as.letpat.count; i++) {
            Type *ty = n->as.letpat.types[i];
            const char *nm = n->as.letpat.names[i];
            if (!ty)
                ERRX(g, "line %zu: cannot infer a type for '%s' (the "
                        "destructured map has no known shape)",
                     n->line, nm);
            /* Block scoping (P1-9): a block-owned destructured binding (even
             * at module top level) carries a non-zero end_line and must stay
             * local-only, not become module storage — see the N_LET note
             * above. Only a genuine module-storage binding (end_line == 0)
             * takes the global path. */
            if (g->scanning_top && n->as.letpat.end_line == 0) {
                char slot[128];
                gvar_slot(slot, sizeof slot, nm);
                asg_push(&g->gvars, nm, ty, slot, n->line);
                asg_push(&g->locals, nm, ty, slot, n->line);
            } else {
                asg_push(&g->locals, nm, ty, NULL, n->line);
                /* Block scoping (P1-9): mirrors the N_LET stamp — a
                 * destructured shadow binding dies with its block. */
                g->locals.v[g->locals.n - 1].end_line = n->as.letpat.end_line;
            }
        }
        break;
    }

    case N_FOR: {
        /* A for-in variable is a *binding*, not a `let`, so nothing registers
         * it and the entry-block alloca pass would silently skip it — every
         * use of the variable then dies as an unknown variable. It binds in
         * the enclosing scope (the interpreter's for-in assigns through to an
         * existing name and leaves it bound after the loop), so it takes the
         * for statement's own line and no block of its own. At the top level
         * the enclosing scope is the module: the variable is lifted exactly
         * like a `let`, because a function the top level calls after the loop
         * must see the rebound value. */        if (n->as.fors.is_in) {
            Type *et = for_in_elem_type(g, n);
            if (g->scanning_top) {
                char slot[128];
                gvar_slot(slot, sizeof slot, n->as.fors.var);
                asg_push(&g->gvars, n->as.fors.var, et, slot, n->line);
                asg_push(&g->locals, n->as.fors.var, et, slot, n->line);
            } else {
                asg_push(&g->locals, n->as.fors.var, et, NULL, n->line);
            }
            scan_stmt(g, n->as.fors.body);
            break;
        }
        Node *init = n->as.fors.init;
        if (init && init->type == N_LET) {
            Type *ty = init->as.let.annot ? init->as.let.annot
                                          : infer_node_type(g, init->as.let.init);
            if (!ty) {
                char hint[160];
                infer_hint(hint, sizeof hint, init->as.let.init);
                ERRX(g, "line %zu: cannot infer a type for '%s'%s",
                     init->line, init->as.let.name, hint);
            }
            /* A C-style for's init `let` stays a plain local even at the top
             * level: the interpreter binds it for the loop, not for the
             * program, and no function can name it. P1-3: the parser stamped
             * the loop's closing line on the init let, so carry it over —
             * asg_find must stop resolving that name past the loop. */
            asg_push(&g->locals, init->as.let.name, ty, NULL, init->line);
            if (init->as.let.end_line)
                g->locals.v[g->locals.n - 1].end_line = init->as.let.end_line;
        } else if (init) {
            /* `for (i = 0; ...)` assigns rather than declares — the target
             * needs its local registered all the same. */
            scan_stmt(g, init);
        }
        if (n->as.fors.incr &&
            (n->as.fors.incr->type == N_ASSIGN ||
             n->as.fors.incr->type == N_EXPR_STMT))
            scan_stmt(g, n->as.fors.incr);
        scan_stmt(g, n->as.fors.body);
        break;
    }

    /* NOTE: match arms deliberately do NOT register their payload binds here.
     * match is an *expression*, so it appears where scan_stmt never walks
     * (let inits, returns, call arguments); the emitter registers each arm's
     * binds at emit time and truncates g->locals afterwards, which also keeps
     * two arms that bind the same name from aliasing one slot. */

    /* An assignment to a name that is not a local *is* meaningful inside a
     * function: the interpreter's assignment does not reach through to a
     * top-level binding — it defines a fresh function-local cell (a `g = 2`
     * in a body leaves the top-level `g` untouched, and a read after the
     * assignment sees the new local). The fresh cell needs a slot like any
     * other local, registered at the assignment's own line so reads before
     * it still resolve to the top-level global and reads after it see the
     * local — the same position-aware rule every binding follows. The type
     * is the assigned value's; a second assignment to the same name can
     * register another entry of a different type, and lookup sorts it out. */
    case N_ASSIGN: {
        if (!g->scanning_top &&
            !asg_find(&g->locals, n->as.assign.name, n->line)) {
            Asg *gv = gvar_find(&g->gvars, n->as.assign.name);
            if (gv) {
                Type *ty = infer_node_type(g, n->as.assign.value);
                /* shadow-marked: the entry block seeds this local from the
                 * @lv_ global, matching the interpreter's call-time env
                 * lookup (first read sees the global's value, not stack
                 * garbage — §8.1 #10's write-side half). */
                asg_push_shadow(&g->locals, n->as.assign.name,
                                ty ? ty : gv->ty, NULL, n->line);
            }
        }
        break;
    }

    /* A bare `x = e;` statement wraps its assignment in an expr-stmt; the
     * registration above only fires if the walk actually reaches the
     * N_ASSIGN, so unwrap the common shapes here. (A C-style for's init and
     * increment are bare N_ASSIGNs handled by their own case.) */
    case N_EXPR_STMT: {
        Node *e = n->as.expr_stmt.expr;
        if (e && (e->type == N_ASSIGN || e->type == N_ASSIGN_MEMBER))
            scan_stmt(g, e);
        break;
    }

    /* A nested block is the body of if/while/for and any bare { } — its `let`s
     * have to be registered too, or every use of such a local dies in codegen
     * ("bad operands" on a read, "unknown variable" on an assignment).
     * N_BLOCK walks one level and scan_block() recurses into its statements. */
    case N_BLOCK:  scan_block(g, n); break;
    case N_IF:     scan_stmt(g, n->as.ifs.then); scan_stmt(g, n->as.ifs.els); break;
    /* if-let binds are NOT registered here (same rule as match arms): the
     * emitter registers them around the then-branch at emit time. The
     * branches still have to be walked — their lets/assignments need slots. */
    case N_IF_LET: scan_stmt(g, n->as.iflet.then); scan_stmt(g, n->as.iflet.els); break;
    /* The condition is scanned BEFORE the body: it sits in the enclosing
     * scope, so its variable reads must bind to the outer slot — the body's
     * same-named `let` (a shadow) registers later and would otherwise
     * capture the condition's read (a read of an uninitialized shadow slot
     * on the native backends, where interp read the outer value). Emit
     * also re-hides the body's binds while generating the condition
     * (cg_while / wh_saved). Kept in step with llvm_cg_scan.inc. */
    case N_WHILE:
        if (g->wh_idx == g->wh_cap) {
            g->wh_cap = g->wh_cap ? g->wh_cap * 2 : 16;
            g->wh_saved = (int *)xrealloc(g->wh_saved,
                                          (size_t)g->wh_cap * sizeof *g->wh_saved);
        }
        g->wh_saved[g->wh_idx++] = g->locals.n;   /* before the body's lets */
        scan_stmt(g, n->as.whiles.cond);
        scan_stmt(g, n->as.whiles.body); break;
    default: break;
    }
}

void scan_block(CG *g, Node *blk)
{
    if (!blk) return;
    for (int i = 0; i < blk->as.block.count; i++) scan_stmt(g, blk->as.block.stmts[i]);
}
