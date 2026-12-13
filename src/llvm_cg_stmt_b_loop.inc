/* Branch unless the current block already ended. This is what makes
 * `if (c) { return 1; }` legal without a trailing `unreachable`. */
static void br_to(CG *g, LLVMBasicBlockRef target)
{
    if (!DONE(g->cur)) LLVMBuildBr(g->ab, target);
}

static void cg_while(CG *g, Node *n)
{
    AT(g);
    LLVMBasicBlockRef c = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "while.cond");
    LLVMBasicBlockRef b = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "while.body");
    LLVMBasicBlockRef e = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "while.end");

    push_bb(&g->brk, &g->nbrk, &g->cbrk, e);
    push_bb(&g->cnt, &g->ncnt, &g->ccnt, c);

    if (!DONE(g->cur)) LLVMBuildBr(g->ab, c);

    g->cur = c; AT(g);
    /* The condition sits in the enclosing scope: the body's shadow `let`s
     * (wh_saved marks where they start, recorded at scan time) must not
     * capture its variable reads — interp reads the outer binding at
     * condition time. Hide them for the condition, restore for the body. */
    {
        int full_n = g->locals.n;
        /* Defensive: a mark may only *hide* bindings this table actually
         * has. A mark from another table would otherwise truncate past cap
         * and make asg_find read uninitialised entries. */
        if (g->wh_idx < g->wh_cap) {
            int hid = g->wh_saved[g->wh_idx];
            if (hid >= 0 && hid <= full_n) g->locals.n = hid;
        }
        g->wh_idx++;
        LLVMValueRef cond = cg_expr(g, n->as.whiles.cond).v;
        g->locals.n = full_n;
        if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, cond, b, e);
    }

    g->cur = b; AT(g);
    cg_stmt(g, n->as.whiles.body);
    br_to(g, c);

    g->cur = e; AT(g);
    g->nbrk--; g->ncnt--;
}

/* `for (x in xs)` / `for (k in m)`: the loop variable is an index into a heap
 * object reached through an opaque pointer, read through the accessor the
 * static element type picked. The iterable is evaluated once, but the length
 * is re-read every iteration — that is what the interpreter's for-in does and
 * what makes a `push(xs, v)` inside the body visible to the loop. */
static void cg_for_in(CG *g, Node *n)
{
    AT(g);
    Val it = cg_expr(g, n->as.fors.iterable);
    if (!it.v) ERRX(g, "line %zu: bad iterable", n->line);

    /* Only a map iterates its keys, so that spelling is the test. */
    bool is_map = it.ty && it.ty->kind == TY_STRUCT && !it.ty->name;

    Asg *a = asg_find(&g->locals, n->as.fors.var, n->line);
    if (!a) ERRX(g, "line %zu: unknown variable '%s'", n->line, n->as.fors.var);
    Type *et = a->ty;
    /* An `any` element (a list that decayed to list<any>, e.g. [null, 2, null])
     * is boxed as a LumeSlot*; read it back through lume_list_at_slot, which
     * returns the slot for ANY tag. lume_list_at_obj only serves LUME_SLOT_OBJ.
     * ty_of(g, TY_ANY) returns i8*, so the loop variable's alloca and the
     * store below stay consistent. */
    const char *fn = is_map ? NULL
        : (it.ty && it.ty->kind == TY_ANY ? "lume_slot_at"
          : (et->kind == TY_ANY ? "lume_list_at_slot" : list_at_fn(et)));
    if (!is_map && !fn)
        ERRX(g, "line %zu: a list of this element type cannot be iterated", n->line);

    LLVMValueRef idx = LLVMBuildAlloca(g->ab, g->i64, "li");
    LLVMBuildStore(g->ab, LLVMConstInt(g->i64, 0, 0), idx);

    /* Snapshot the collection length once, before the loop, to match the
     * interpreter (which captures list.count at loop entry). Re-reading it
     * every iteration made `push(xs, v)` inside the body extend the bound
     * forever and OOM the backend. */
    LLVMValueRef len_slot = LLVMBuildAlloca(g->ab, g->i64, "len");
    const char *lenfn = is_map ? "lume_map_len"
                       : (it.ty && it.ty->kind == TY_ANY ? "lume_slot_len"
                                                         : "lume_list_len");
    LLVMValueRef len0 = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, &g->i8ptr, 1, 0),
                                       rt_decl(g, lenfn, g->i64, &g->i8ptr, 1),
                                       &it.v, 1, "len0");
    LLVMBuildStore(g->ab, len0, len_slot);

    LLVMBasicBlockRef c = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "for.cond");
    LLVMBasicBlockRef b = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "for.body");
    LLVMBasicBlockRef i = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "for.incr");
    LLVMBasicBlockRef e = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "for.end");

    push_bb(&g->brk, &g->nbrk, &g->cbrk, e);
    /* `continue` has to reach the increment block, not the condition: jumping
     * back to `c` would skip the index bump and spin forever on element 0.
     * The incr block ends with a branch to `c`, so the re-test still runs. */
    push_bb(&g->cnt, &g->ncnt, &g->ccnt, i);

    if (!DONE(g->cur)) LLVMBuildBr(g->ab, c);

    g->cur = c; AT(g);
    LLVMValueRef len = LLVMBuildLoad2(g->ab, g->i64, len_slot, "len");
    LLVMValueRef cur = LLVMBuildLoad2(g->ab, g->i64, idx, "cur");
    LLVMValueRef cond = LLVMBuildICmp(g->ab, LLVMIntSLT, cur, len, "c");
    if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, cond, b, e);

    g->cur = b; AT(g);
    LLVMValueRef arg[2] = { it.v, cur };
    /* The accessor is declared with its real signature rather than through
     * rt_call, because the result type differs per element kind. */
    {
        LLVMTypeRef pts[2] = { g->i8ptr, g->i64 };
        Type *rt = et;
        if (is_map) rt = type_prim(TY_STRING);
        else if (rt->kind == TY_BOOL) rt = type_prim(TY_INT);   /* narrowed below */
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(ty_of(g, rt), pts, 2, 0),
                                        rt_decl(g, is_map ? "lume_map_key_at" : fn,
                                                ty_of(g, rt), pts, 2),
                                        arg, 2, "e");
        LLVMValueRef store = r;
        if (et->kind == TY_BOOL) store = LLVMBuildICmp(g->ab, LLVMIntNE,
                                                        r, LLVMConstInt(g->i64, 0, 0), "n");
        LLVMBuildStore(g->ab, store, a->slot);
    }
    cg_stmt(g, n->as.fors.body);
    br_to(g, i);

    g->cur = i; AT(g);
    LLVMValueRef nxt = LLVMBuildAdd(g->ab, cur, LLVMConstInt(g->i64, 1, 0), "nxt");
    LLVMBuildStore(g->ab, nxt, idx);
    br_to(g, c);

    g->cur = e; AT(g);
    g->nbrk--; g->ncnt--;
}

static void cg_for(CG *g, Node *n)
{
    AT(g);
    if (n->as.fors.is_in) { cg_for_in(g, n); return; }

    if (n->as.fors.init) cg_stmt(g, n->as.fors.init);

    LLVMBasicBlockRef c = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "for.cond");
    LLVMBasicBlockRef b = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "for.body");
    LLVMBasicBlockRef i = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "for.incr");
    LLVMBasicBlockRef e = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "for.end");

    push_bb(&g->brk, &g->nbrk, &g->cbrk, e);
    /* Same rule as the `for ... in` loop above: `continue` must land on the
     * increment block, or the loop variable never advances. */
    push_bb(&g->cnt, &g->ncnt, &g->ccnt, i);

    if (!DONE(g->cur)) LLVMBuildBr(g->ab, c);

    g->cur = c; AT(g);
    if (n->as.fors.cond) {
        LLVMValueRef cond = cg_expr(g, n->as.fors.cond).v;
        if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, cond, b, e);
    } else if (!DONE(g->cur)) {
        LLVMBuildBr(g->ab, b);
    }

    g->cur = b; AT(g);
    cg_stmt(g, n->as.fors.body);
    br_to(g, i);

    g->cur = i; AT(g);
    if (n->as.fors.incr) {
        /* The increment is a *statement*: `k = k + 1` is an assignment node
         * wrapped in an expression statement. */
        if (n->as.fors.incr->type == N_ASSIGN || n->as.fors.incr->type == N_EXPR_STMT)
            cg_stmt(g, n->as.fors.incr);
        else
            (void)cg_expr(g, n->as.fors.incr);
    }
    br_to(g, c);

    g->cur = e; AT(g);
    g->nbrk--; g->ncnt--;
}

