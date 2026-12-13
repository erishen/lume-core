static void cg_while(CG *g, Node *n)
{
    int lc = g->lid, lb = g->lid + 1, le = g->lid + 2;
    g->lid += 3;

    stack_push_int(&g->brk, &g->nbrk, &g->cbrk, le);
    stack_push_int(&g->cnt, &g->ncnt, &g->ccnt, lc);

    EMIT(g, "  br label %%L%d\n", lc);

    EMIT(g, "L%d:\n", lc);
    /* The condition sits in the enclosing scope: the body's shadow `let`s
     * (wh_saved marks where they start, recorded at scan time) must not
     * capture its variable reads — interp reads the outer binding at
     * condition time. Hide them for the condition, restore for the body. */
    int full_n = g->locals.n;
    /* Defensive: a mark may only *hide* bindings this table actually has. A
     * mark recorded against another table would otherwise truncate past cap
     * and make asg_find read uninitialised entries. */
    if (g->wh_idx < g->wh_cap) {
        int hid = g->wh_saved[g->wh_idx];
        if (hid >= 0 && hid <= full_n) g->locals.n = hid;
    }
    g->wh_idx++;
    Val c = cg_expr(g, n->as.whiles.cond);
    g->locals.n = full_n;
    EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", c.v, lb, le);
    free(c.v);

    EMIT(g, "L%d:\n", lb);
    cg_stmt(g, n->as.whiles.body);
    EMIT(g, "  br label %%L%d\n", lc);

    EMIT(g, "L%d:\n", le);
    g->nbrk--; g->ncnt--;
}

/* Which element accessor reads a list whose variable is typed `ty`.
 * Shared with the map/filter/reduce emitters (declared in codegen_internal.h):
 * one dispatch table, so for-in and the HOFs can never disagree about which
 * element types are readable. */

const char *list_at_fn(Type *ty)
{
    if (!ty) return NULL;
    switch (ty->kind) {
    case TY_FLOAT:  return "lume_list_at_f";
    case TY_STRING: return "lume_list_at_s";
    case TY_INT:
    case TY_BOOL:   return "lume_list_at_i";
    /* An enum value is the same opaque i8* a nested container is: at_obj
     * hands it back untouched, and the loop variable keeps its enum type
     * so print/match dispatch on it stay correct. A nested list element is
     * the same opaque i8* — `map((xs) => ..., [[1,2],[3,4]])` reads each
     * inner list as an object. */
    case TY_ENUM:
    case TY_LIST:   return "lume_list_at_obj";
    /* An `any` element (a str_match / json row): the read comes back
     * boxed as its own tag — lume_list_at_slot returns a LumeSlot* so the
     * caller's get/print chain keeps the same boxed representation
     * lume_slot_get_any / lume_slot_at consume. */
    case TY_ANY:    return "lume_list_at_slot";
    default:        return NULL;
    }
}

/* Which return type that accessor has — it is what the store into the
 * iteration variable's slot has to use. Shared with the HOF emitters, same
 * reason as list_at_fn above. */

Type *elem_rty(Type *ty)
{
    if (!ty) return NULL;
    switch (ty->kind) {
    case TY_FLOAT:  return type_prim(TY_FLOAT);
    case TY_STRING: return type_prim(TY_STRING);
    /* lume_list_at_obj returns i8* and an enum value IS an i8*; handing the
     * slot the enum's own type keeps llvm_type_of at i8* while the variable
     * stays enum-typed for print/match. */
    case TY_ENUM:   return type_enum(ty->name);
    /* Nested list element: at_obj returns the inner list object, which the
     * loop variable keeps typed as that inner list. */
    case TY_LIST:   return type_list(ty->elem);
    /* Any element: at_slot returns a boxed slot — the read stays `any`. */
    case TY_ANY:    return any_type();
    default:        return type_prim(TY_INT);
    }
}

/* `for (x in xs)` and `for (k in m)`.
 *
 * A loop over a heap object reached through an opaque pointer, so the
 * "iterator" is an index and the object is read through the helper the static
 * element type picked. The iterable is evaluated once before the loop, and the
 * length is captured *once*, before the loop, into a snapshot — that is what
 * the interpreter's for-in does (it reads `list.count` at loop entry). A
 * `push(xs, v)` inside the body therefore does NOT extend the iteration;
 * re-reading the length every iteration used to let the native backends spin
 * forever and OOM (exit 137), which is bug #2 fixed here. */

static void cg_for_in(CG *g, Node *n)
{
    Val it = cg_expr(g, n->as.fors.iterable);
    if (!it.v) ERRX(g, "line %zu: bad iterable", n->line);

    /* A map literal is an anonymous struct, and so is a map value; only a map
     * iterates its keys, so that spelling is the test. */
    bool is_map = it.ty && it.ty->kind == TY_STRUCT && !it.ty->name;

    Asg *a = asg_find(&g->locals, n->as.fors.var, n->line);
    if (!a) { free(it.v); ERRX(g, "line %zu: unknown variable '%s'", n->line, n->as.fors.var); }
    Type *et = a->ty;
    const char *lt = llvm_type_of(et);
    if (!lt) { free(it.v); ERRX(g, "line %zu: variable '%s' has no codegen type",
                                n->line, n->as.fors.var); }

    /* The element accessor: a statically-known element type has its own
     * flavour (lume_list_at_i / _s / _f / _obj); an `any` element (a list that
     * decayed to list<any>, e.g. [null, 2, null]) is boxed as a LumeSlot* and
     * read back through lume_list_at_slot, which returns the slot for ANY tag.
     * lume_list_at_obj would only return non-NULL for LUME_SLOT_OBJ, so it
     * cannot serve an any-typed iteration. */
    const char *acc;
    Type *accty;
    if (it.ty && it.ty->kind == TY_ANY) {
        /* Iterating an `any` value (a json() array): the value is a boxed
         * LumeSlot* whose container shape only exists at runtime, so both the
         * length and the element reads go through the slot helpers (src/rt.c),
         * and each element comes back as its own boxed slot. */
        acc = "lume_slot_at"; accty = type_prim(TY_ANY);
    } else if (et->kind == TY_ANY) { acc = "lume_list_at_slot"; accty = type_prim(TY_STRING); }
    else                    { acc = list_at_fn(et);    accty = elem_rty(et); }
    if (!is_map && !acc) {
        free(it.v);
        ERRX(g, "line %zu: a list of this element type cannot be iterated", n->line);
    }

    char idx[64];
    snprintf(idx, sizeof idx, "%%li%d", g->tid++);
    /* The index cannot wait for the entry block's alloca pass: the loop is
     * emitted where the source puts it. An alloca is legal anywhere in a
     * function as long as it dominates its uses, and this one is emitted
     * before the loop it serves. */
    EMIT(g, "  %s = alloca i64\n", idx);
    EMIT(g, "  store i64 0, i64* %s\n", idx);

    /* Snapshot the collection length once, before the loop (matches the
     * interpreter's `n_items = list.count` at loop entry). The snapshot is an
     * immutable bound loaded each time the condition is tested; re-reading it
     * every iteration made `push(xs, v)` inside the body grow the bound
     * forever and OOM the native backends. */
    char lenalloc[64];
    snprintf(lenalloc, sizeof lenalloc, "%%li%d", g->tid++);
    EMIT(g, "  %s = alloca i64\n", lenalloc);
    Val len0 = rt_call(g, type_prim(TY_INT),
                        is_map ? "lume_map_len"
                               : (it.ty && it.ty->kind == TY_ANY ? "lume_slot_len"
                                                                 : "lume_list_len"),
                        "i8* %s", it.v);
    if (!len0.v) { free(it.v); ERRX(g, "line %zu: cannot read the collection's length", n->line); }
    EMIT(g, "  store i64 %s, i64* %s\n", len0.v, lenalloc);
    free(len0.v);

    int lc = g->lid, lb = g->lid + 1, li = g->lid + 2, le = g->lid + 3;
    g->lid += 4;

    stack_push_int(&g->brk, &g->nbrk, &g->cbrk, le);
    /* `continue` lands on the *increment* block, not the condition block: a
     * jump back to the condition would skip the index bump and spin forever
     * on the same element. li ends with `br label %lc`, so the re-test
     * happens either way. */
    stack_push_int(&g->cnt, &g->ncnt, &g->ccnt, li);

    Type *boolty = type_prim(TY_BOOL);

    EMIT(g, "  br label %%L%d\n", lc);

    EMIT(g, "L%d:\n", lc);
    /* Load the loop-bound snapshot once per iteration; it is immutable, so a
     * `push(xs, v)` inside the body cannot extend the iteration. */
    char *len = emit_instrf(g, type_prim(TY_INT), "load i64, i64* %s", lenalloc);
    if (!len) { free(it.v); ERRX(g, "line %zu: cannot load the loop length", n->line); }
    char *cur = emit_instrf(g, type_prim(TY_INT), "load i64, i64* %s", idx);
    if (!cur) { free(it.v); free(len); ERRX(g, "line %zu: cannot read the loop index", n->line); }
    char *c = emit_instrf(g, boolty, "icmp slt i64 %s, %s", cur, len);
    free(len);
    if (!c) { free(it.v); free(cur); ERRX(g, "line %zu: bad 'for ... in' condition", n->line); }
    EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", c, lb, le);
    free(c);

    EMIT(g, "L%d:\n", lb);
    Val e = is_map
        ? rt_call(g, type_prim(TY_STRING), "lume_map_key_at", "i8* %s, i64 %s", it.v, cur)
        : rt_call(g, accty, acc, "i8* %s, i64 %s", it.v, cur);
    if (!e.v) { free(it.v); free(cur); ERRX(g, "line %zu: cannot read an element", n->line); }
    /* A bool iteration variable gets its slot narrowed here, so the store and
     * the later `load` both speak i1 and `print(x)` still says true/false. */
    if (et->kind == TY_BOOL) {
        char *b = emit_instrf(g, boolty, "icmp ne i64 %s, 0", e.v);
        free(e.v);
        if (!b) { free(it.v); free(cur); ERRX(g, "line %zu: cannot narrow a bool", n->line); }
        e.v = b;
    }
    EMIT(g, "  store %s %s, %s* %s\n", lt, e.v, lt, a->slot);
    free(e.v);

    cg_stmt(g, n->as.fors.body);
    EMIT(g, "  br label %%L%d\n", li);

    EMIT(g, "L%d:\n", li);
    char *nxt = emit_instrf(g, type_prim(TY_INT), "add i64 %s, 1", cur);
    if (nxt) {
        EMIT(g, "  store i64 %s, i64* %s\n", nxt, idx);
        free(nxt);
    }
    EMIT(g, "  br label %%L%d\n", lc);

    EMIT(g, "L%d:\n", le);
    g->nbrk--; g->ncnt--;
    free(it.v); free(cur);   /* `idx` is a stack buffer, not owned */
}

static void cg_for(CG *g, Node *n)
{
    if (n->as.fors.is_in) { cg_for_in(g, n); return; }

    if (n->as.fors.init) cg_stmt(g, n->as.fors.init);

    int lc = g->lid, lb = g->lid + 1, li = g->lid + 2, le = g->lid + 3;
    g->lid += 4;

    stack_push_int(&g->brk, &g->nbrk, &g->cbrk, le);
    /* The same rule as the `for ... in` loop: `continue` must reach the
     * increment block, otherwise `i = i + 1` never runs and the loop spins
     * on the same element forever. */
    stack_push_int(&g->cnt, &g->ncnt, &g->ccnt, li);

    EMIT(g, "  br label %%L%d\n", lc);

    EMIT(g, "L%d:\n", lc);
    if (n->as.fors.cond) {
        Val c = cg_expr(g, n->as.fors.cond);
        EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", c.v, lb, le);
        free(c.v);
    } else {
        EMIT(g, "  br label %%L%d\n", lb);
    }

    EMIT(g, "L%d:\n", lb);
    cg_stmt(g, n->as.fors.body);
    EMIT(g, "  br label %%L%d\n", li);

    EMIT(g, "L%d:\n", li);
    if (n->as.fors.incr) {
        /* The increment is a *statement*, not an expression: `k = k + 1` is an
         * assignment node wrapped in an expression statement, so emitting it
         * through cg_expr would bail out on the wrapper. */
        if (n->as.fors.incr->type == N_ASSIGN || n->as.fors.incr->type == N_EXPR_STMT)
            cg_stmt(g, n->as.fors.incr);
        else {
            Val v = cg_expr(g, n->as.fors.incr);
            free(v.v);
        }
    }
    EMIT(g, "  br label %%L%d\n", lc);

    EMIT(g, "L%d:\n", le);
    g->nbrk--; g->ncnt--;
}

static void cg_if(CG *g, Node *n)
{
    int lt = g->lid, lel = g->lid + 1, lend = g->lid + 2;
    g->lid += 3;

    Val c = cg_expr(g, n->as.ifs.cond);
    EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", c.v, lt, lel);
    free(c.v);

    EMIT(g, "L%d:\n", lt);
    cg_stmt(g, n->as.ifs.then);
    EMIT(g, "  br label %%L%d\n", lend);

    EMIT(g, "L%d:\n", lel);
    if (n->as.ifs.els) cg_stmt(g, n->as.ifs.els);
    EMIT(g, "  br label %%L%d\n", lend);

    EMIT(g, "L%d:\n", lend);
}

