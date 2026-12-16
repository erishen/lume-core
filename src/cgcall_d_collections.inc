/* cgcall_d_collections.inc — maps, lists, higher-order and conversion
 *
 *  codegen_call.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_call.c, build/codegen_call.o 要重建 —— 见
 *  Makefile 的 CG_CALL_INCS。
 */

static Val cg_bi_collections(CG *g, Node *n)
{
    /* 以下分支逐字取自原 cg_builtin 的 if 链; 各族名字不相交。 */
    const char *bname = n->as.call.callee->as.var.name;
    int argc = n->as.call.argc;

    if (strcmp(bname, "map") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: map() takes exactly two arguments", n->line);
        Node *lambda = hof_lambda(g, n->as.call.args[0]);
        if (!lambda)
            ERRV(g, "line %zu: map() needs a lambda as its first argument",
                 n->line);
        Type *ret = lambda->as.funclit.ret;
        const char *pushfn = list_push_fn(ret);
        if (!ret || !pushfn)
            ERRV(g, "line %zu: map() needs a lambda that returns a value "
                    "this backend can put in a list", n->line);

        Val fn = cg_expr(g, n->as.call.args[0]);
        Val src = cg_expr(g, n->as.call.args[1]);
        Type *et = lambda->as.funclit.param_types
            ? lambda->as.funclit.param_types[0] : NULL;
        const char *atfn = list_at_fn(et);
        if (!fn.v || !src.v || !src.ty || src.ty->kind != TY_LIST) {
            free(fn.v); free(src.v);
            ERRV(g, "line %zu: map() needs a list as its second argument",
                 n->line);
        }
        if (!atfn) {
            free(fn.v); free(src.v);
            ERRV(g, "line %zu: a list of this element type cannot be mapped",
                 n->line);
        }

        Val dst = rt_call(g, list_type(), "lume_list_new", "");
        if (!dst.v) { free(fn.v); free(src.v); ERRV(g, "line %zu: cannot allocate a list", n->line); }

        char idx[64], lenalloc[64];
        snprintf(idx, sizeof idx, "%%li%d", g->tid++);
        snprintf(lenalloc, sizeof lenalloc, "%%li%d", g->tid++);
        EMIT(g, "  %s = alloca i64\n", idx);
        EMIT(g, "  store i64 0, i64* %s\n", idx);
        EMIT(g, "  %s = alloca i64\n", lenalloc);
        Val len0 = rt_call(g, type_prim(TY_INT), "lume_list_len", "i8* %s", src.v);
        if (!len0.v) {
            free(fn.v); free(src.v); free(dst.v);
            ERRV(g, "line %zu: cannot read the list's length", n->line);
        }
        EMIT(g, "  store i64 %s, i64* %s\n", len0.v, lenalloc);
        free(len0.v);

        int lc = g->lid++, lb = g->lid++, li = g->lid++, le = g->lid++;
        EMIT(g, "  br label %%L%d\n", lc);
        EMIT(g, "L%d:\n", lc);
        char *len = emit_instrf(g, type_prim(TY_INT), "load i64, i64* %s", lenalloc);
        char *cur = emit_instrf(g, type_prim(TY_INT), "load i64, i64* %s", idx);
        char *cond = len && cur
            ? emit_instrf(g, type_prim(TY_BOOL), "icmp slt i64 %s, %s", cur, len)
            : NULL;
        free(len);
        if (!cond) { free(cur); free(fn.v); free(src.v); free(dst.v);
                     ERRV(g, "line %zu: cannot spell the map loop", n->line); }
        EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", cond, lb, le);
        free(cond);

        EMIT(g, "L%d:\n", lb);
        Val e = rt_call(g, elem_rty(et), atfn, "i8* %s, i64 %s", src.v, cur);
        if (!e.v) { free(cur); free(fn.v); free(src.v); free(dst.v);
                    ERRV(g, "line %zu: cannot read an element", n->line); }
        Type *p0 = lambda->as.funclit.param_types
            ? lambda->as.funclit.param_types[0] : NULL;
        if (p0) e = coerce(g, p0, e, n->line);
        if (!e.v) { free(cur); free(fn.v); free(src.v); free(dst.v);
                    ERRV(g, "line %zu: cannot coerce the map argument", n->line); }
        Val argv[1] = { e };
        char *rv = cg_clo_invoke(g, lambda, fn.v, argv, 1);
        free(e.v);
        if (!rv) { free(cur); free(fn.v); free(src.v); free(dst.v);
                   ERRV(g, "line %zu: cannot call the mapping closure", n->line); }
        Val item = val_make(ret, rv);
        free(rv);
        if (item.ty && item.ty->kind == TY_BOOL)
            item = coerce(g, type_prim(TY_INT), item, n->line);
        Val pr = rt_call(g, type_prim(TY_INT), pushfn, "i8* %s, %s %s",
                         dst.v, rt_arg_type(item.ty), item.v);
        free(item.v);
        if (!pr.v) { free(cur); free(fn.v); free(src.v); free(dst.v);
                     ERRV(g, "line %zu: cannot append to a list", n->line); }
        free(pr.v);

        EMIT(g, "  br label %%L%d\n", li);
        EMIT(g, "L%d:\n", li);
        char *nxt = emit_instrf(g, type_prim(TY_INT), "add i64 %s, 1", cur);
        free(cur);
        if (nxt) {
            EMIT(g, "  store i64 %s, i64* %s\n", nxt, idx);
            free(nxt);
        }
        EMIT(g, "  br label %%L%d\n", lc);
        EMIT(g, "L%d:\n", le);

        free(fn.v); free(src.v);
        { Val r = dst; r.ty = type_list(ret); return r; }
    }
    if (strcmp(bname, "filter") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: filter() takes exactly two arguments", n->line);
        Node *lambda = hof_lambda(g, n->as.call.args[0]);
        if (!lambda)
            ERRV(g, "line %zu: filter() needs a lambda as its first argument",
                 n->line);
        Type *ret = lambda->as.funclit.ret;
        if (!ret || (ret->kind != TY_BOOL && ret->kind != TY_INT &&
                     ret->kind != TY_FLOAT))
            ERRV(g, "line %zu: filter() needs a lambda that returns a bool "
                    "(the native backend tests the truth of a bool, an int "
                    "or a float)", n->line);
        Type *et = lambda->as.funclit.param_types
            ? lambda->as.funclit.param_types[0] : NULL;
        const char *atfn = list_at_fn(et);
        if (!atfn)
            ERRV(g, "line %zu: a list of this element type cannot be filtered",
                 n->line);

        Val fn = cg_expr(g, n->as.call.args[0]);
        Val src = cg_expr(g, n->as.call.args[1]);
        if (!fn.v || !src.v || !src.ty || src.ty->kind != TY_LIST) {
            free(fn.v); free(src.v);
            ERRV(g, "line %zu: filter() needs a list as its second argument",
                 n->line);
        }

        Val dst = rt_call(g, list_type(), "lume_list_new", "");
        if (!dst.v) { free(fn.v); free(src.v); ERRV(g, "line %zu: cannot allocate a list", n->line); }

        char idx[64], lenalloc[64];
        snprintf(idx, sizeof idx, "%%li%d", g->tid++);
        snprintf(lenalloc, sizeof lenalloc, "%%li%d", g->tid++);
        EMIT(g, "  %s = alloca i64\n", idx);
        EMIT(g, "  store i64 0, i64* %s\n", idx);
        EMIT(g, "  %s = alloca i64\n", lenalloc);
        Val len0 = rt_call(g, type_prim(TY_INT), "lume_list_len", "i8* %s", src.v);
        if (!len0.v) {
            free(fn.v); free(src.v); free(dst.v);
            ERRV(g, "line %zu: cannot read the list's length", n->line);
        }
        EMIT(g, "  store i64 %s, i64* %s\n", len0.v, lenalloc);
        free(len0.v);

        int lc = g->lid++, lb = g->lid++, li = g->lid++, le = g->lid++;
        EMIT(g, "  br label %%L%d\n", lc);
        EMIT(g, "L%d:\n", lc);
        char *len = emit_instrf(g, type_prim(TY_INT), "load i64, i64* %s", lenalloc);
        char *cur = emit_instrf(g, type_prim(TY_INT), "load i64, i64* %s", idx);
        char *cond = len && cur
            ? emit_instrf(g, type_prim(TY_BOOL), "icmp slt i64 %s, %s", cur, len)
            : NULL;
        free(len);
        if (!cond) { free(cur); free(fn.v); free(src.v); free(dst.v);
                     ERRV(g, "line %zu: cannot spell the filter loop", n->line); }
        EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", cond, lb, le);
        free(cond);

        EMIT(g, "L%d:\n", lb);
        Val e = rt_call(g, elem_rty(et), atfn, "i8* %s, i64 %s", src.v, cur);
        if (!e.v) { free(cur); free(fn.v); free(src.v); free(dst.v);
                    ERRV(g, "line %zu: cannot read an element", n->line); }
        /* The element travels twice: once into the closure (narrowed to the
         * parameter's spelling) and once — the raw runtime value as read —
         * into the result list when the test passes. The closure argument is
         * a *copy* of the register name precisely because coerce() consumes
         * the string it converts: the raw spelling has to survive for the
         * push below. */
        Val arg = { xstrdup(e.v), e.ty, 0 };
        Type *p0 = lambda->as.funclit.param_types
            ? lambda->as.funclit.param_types[0] : NULL;
        if (p0) arg = coerce(g, p0, arg, n->line);
        if (!arg.v) {
            free(e.v); free(cur); free(fn.v); free(src.v); free(dst.v);
            ERRV(g, "line %zu: cannot coerce the filter argument", n->line);
        }
        Val argv[1] = { arg };
        char *rv = cg_clo_invoke(g, lambda, fn.v, argv, 1);
        free(arg.v);
        if (!rv) { free(e.v); free(cur); free(fn.v); free(src.v); free(dst.v);
                   ERRV(g, "line %zu: cannot call the filter closure", n->line); }

        /* truthy test on the lambda's return, spelled by its kind. For a
         * bool return the register IS the test, so `test` takes ownership
         * of rv and the free below must not run — aliasing it and freeing
         * it was a use-after-free ASan caught on the first filter(). */
        char *test = NULL;
        if (ret->kind == TY_BOOL)
            test = rv;                       /* already i1; takes ownership */
        else if (ret->kind == TY_FLOAT)
            test = emit_instrf(g, type_prim(TY_BOOL),
                               "fcmp une double %s, 0.0", rv);
        else
            test = emit_instrf(g, type_prim(TY_BOOL),
                               "icmp ne i64 %s, 0", rv);
        if (ret->kind != TY_BOOL) free(rv);
        if (!test) { free(e.v); free(cur); free(fn.v); free(src.v); free(dst.v);
                     ERRV(g, "line %zu: cannot test the filter result", n->line); }

        int lpush = g->lid++, lnext = g->lid++;
        EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", test, lpush, lnext);
        free(test);
        EMIT(g, "L%d:\n", lpush);
        Val pr = rt_call(g, type_prim(TY_INT), list_push_fn(et),
                         "i8* %s, %s %s", dst.v, rt_arg_type(e.ty), e.v);
        free(e.v);
        if (!pr.v) { free(cur); free(fn.v); free(src.v); free(dst.v);
                     ERRV(g, "line %zu: cannot append to a list", n->line); }
        free(pr.v);
        EMIT(g, "  br label %%L%d\n", lnext);
        EMIT(g, "L%d:\n", lnext);

        EMIT(g, "  br label %%L%d\n", li);
        EMIT(g, "L%d:\n", li);
        char *nxt = emit_instrf(g, type_prim(TY_INT), "add i64 %s, 1", cur);
        free(cur);
        if (nxt) {
            EMIT(g, "  store i64 %s, i64* %s\n", nxt, idx);
            free(nxt);
        }
        EMIT(g, "  br label %%L%d\n", lc);
        EMIT(g, "L%d:\n", le);

        free(fn.v); free(src.v);
        { Val r = dst; r.ty = type_list(et); return r; }
    }
    if (strcmp(bname, "reduce") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: reduce() takes exactly three arguments", n->line);
        Node *lambda = hof_lambda(g, n->as.call.args[0]);
        if (!lambda)
            ERRV(g, "line %zu: reduce() needs a lambda as its first argument",
                 n->line);
        if (lambda->as.funclit.arity != 2)
            ERRV(g, "line %zu: reduce()'s lambda takes (accumulator, item)",
                 n->line);
        Type *et = lambda->as.funclit.param_types && lambda->as.funclit.arity > 1
            ? lambda->as.funclit.param_types[1] : NULL;
        const char *atfn = list_at_fn(et);
        if (!atfn)
            ERRV(g, "line %zu: a list of this element type cannot be reduced",
                 n->line);

        Val fn = cg_expr(g, n->as.call.args[0]);
        Val src = cg_expr(g, n->as.call.args[1]);
        Val acc0 = cg_expr(g, n->as.call.args[2]);
        if (!fn.v || !src.v || !src.ty || src.ty->kind != TY_LIST || !acc0.v ||
            !acc0.ty || acc0.ty->kind == TY_STRUCT) {
            free(fn.v); free(src.v); free(acc0.v);
            ERRV(g, "line %zu: reduce() needs a list and a scalar or list "
                    "accumulator", n->line);
        }
        const char *at_acc = llvm_type_of(acc0.ty);
        if (!at_acc) { free(fn.v); free(src.v); free(acc0.v);
                       ERRV(g, "line %zu: the accumulator has no codegen type",
                            n->line); }

        char accslot[64];
        snprintf(accslot, sizeof accslot, "%%la%d", g->tid++);
        EMIT(g, "  %s = alloca %s\n", accslot, at_acc);
        Val acc_init = acc0.ty && lambda->as.funclit.param_types &&
                       lambda->as.funclit.param_types[0]
            ? coerce(g, lambda->as.funclit.param_types[0], acc0, n->line)
            : acc0;
        if (!acc_init.v) { free(fn.v); free(src.v);
                           ERRV(g, "line %zu: cannot seed the accumulator",
                                n->line); }
        EMIT(g, "  store %s %s, %s* %s\n", at_acc, acc_init.v, at_acc, accslot);
        free(acc_init.v);

        char idx[64], lenalloc[64];
        snprintf(idx, sizeof idx, "%%li%d", g->tid++);
        snprintf(lenalloc, sizeof lenalloc, "%%li%d", g->tid++);
        EMIT(g, "  %s = alloca i64\n", idx);
        EMIT(g, "  store i64 0, i64* %s\n", idx);
        EMIT(g, "  %s = alloca i64\n", lenalloc);
        Val len0 = rt_call(g, type_prim(TY_INT), "lume_list_len", "i8* %s", src.v);
        if (!len0.v) { free(fn.v); free(src.v);
                       ERRV(g, "line %zu: cannot read the list's length", n->line); }
        EMIT(g, "  store i64 %s, i64* %s\n", len0.v, lenalloc);
        free(len0.v);

        int lc = g->lid++, lb = g->lid++, li = g->lid++, le = g->lid++;
        EMIT(g, "  br label %%L%d\n", lc);
        EMIT(g, "L%d:\n", lc);
        char *len = emit_instrf(g, type_prim(TY_INT), "load i64, i64* %s", lenalloc);
        char *cur = emit_instrf(g, type_prim(TY_INT), "load i64, i64* %s", idx);
        char *cond = len && cur
            ? emit_instrf(g, type_prim(TY_BOOL), "icmp slt i64 %s, %s", cur, len)
            : NULL;
        free(len);
        if (!cond) { free(cur); free(fn.v); free(src.v);
                     ERRV(g, "line %zu: cannot spell the reduce loop", n->line); }
        EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", cond, lb, le);
        free(cond);

        EMIT(g, "L%d:\n", lb);
        Val e = rt_call(g, elem_rty(et), atfn, "i8* %s, i64 %s", src.v, cur);
        char *accv = emit_instrf(g, acc0.ty, "load %s, %s* %s", at_acc, at_acc,
                                 accslot);
        if (!e.v || !accv) {
            free(e.v); free(accv); free(cur); free(fn.v); free(src.v);
            ERRV(g, "line %zu: cannot read an element or the accumulator",
                 n->line);
        }
        Val argv[2] = { { accv, acc0.ty, 0 }, e };
        Type *p0 = lambda->as.funclit.param_types
            ? lambda->as.funclit.param_types[0] : NULL;
        Type *p1 = lambda->as.funclit.param_types &&
                   lambda->as.funclit.arity > 1
            ? lambda->as.funclit.param_types[1] : NULL;
        if (p0) argv[0] = coerce(g, p0, argv[0], n->line);
        if (p1) argv[1] = coerce(g, p1, argv[1], n->line);
        if (!argv[0].v || !argv[1].v) {
            free(argv[0].v); free(argv[1].v); free(cur); free(fn.v); free(src.v);
            ERRV(g, "line %zu: cannot coerce the reduce arguments", n->line);
        }
        char *rv = cg_clo_invoke(g, lambda, fn.v, argv, 2);
        free(argv[0].v); free(argv[1].v);
        if (!rv) { free(cur); free(fn.v); free(src.v);
                   ERRV(g, "line %zu: cannot call the reducing closure", n->line); }
        Val acc_next = val_make(acc0.ty, rv);
        free(rv);
        acc_next = coerce(g, acc0.ty, acc_next, n->line);
        if (!acc_next.v) { free(cur); free(fn.v); free(src.v);
                           ERRV(g, "line %zu: the reducing closure's result "
                                "does not fit the accumulator", n->line); }
        EMIT(g, "  store %s %s, %s* %s\n", at_acc, acc_next.v, at_acc, accslot);
        free(acc_next.v);

        EMIT(g, "  br label %%L%d\n", li);
        EMIT(g, "L%d:\n", li);
        char *nxt = emit_instrf(g, type_prim(TY_INT), "add i64 %s, 1", cur);
        free(cur);
        if (nxt) {
            EMIT(g, "  store i64 %s, i64* %s\n", nxt, idx);
            free(nxt);
        }
        EMIT(g, "  br label %%L%d\n", lc);
        EMIT(g, "L%d:\n", le);

        free(fn.v); free(src.v);
        char *res = emit_instrf(g, acc0.ty, "load %s, %s* %s", at_acc, at_acc,
                                accslot);
        if (!res) ERRV(g, "line %zu: cannot read the accumulator", n->line);
        return val_take(acc0.ty, res);
    }
    /* try(fn) — SPEC 6.3: call fn with no arguments and wrap the outcome in
     * { ok, err }, exactly as the interpreter prints. Inside try the runtime
     * records the first recoverable error (a failed index read, SPEC 6.2)
     * instead of exiting; ok then holds a null obj slot and err the message,
     * otherwise ok holds the result and err a null obj slot. The map_put
     * writer overwrites the tag, so the ok slot can be int/float/string on
     * success and obj-null on failure. */
    if (strcmp(bname, "try") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: try() expects (fn)", n->line);
        Node *lam = hof_lambda(g, n->as.call.args[0]);
        if (!lam)
            ERRV(g, "line %zu: try() needs a lambda or a closure variable "
                    "(a named function is not a value on the native backend)",
                n->line);
        Val fnv = cg_expr(g, n->as.call.args[0]);
        if (!fnv.v) ERRV(g, "line %zu: try() needs a function", n->line);

        EMIT(g, "  call void @lume_error_begin()\n");
        char *res = cg_clo_invoke(g, lam, fnv.v, NULL, 0);
        free(fnv.v);
        if (!res) ERRV(g, "line %zu: try() could not call the function", n->line);
        char *emsg = emit_instrf(g, type_prim(TY_STRING),
                                 "call i8* @lume_error_end_str()");
        if (!emsg) { free(res); ERRV(g, "line %zu: try() failed", n->line); }

        Val m = rt_call(g, type_anon_struct(), "lume_map_new", "");
        if (!m.v) { free(res); free(emsg);
            ERRV(g, "line %zu: try() failed to allocate", n->line); }
        char *kok = cg_string_val(g, "ok", 2);
        char *kerr = cg_string_val(g, "err", 3);

        char test[48];
        snprintf(test, sizeof test, "%%t%d", g->tid++);
        EMIT(g, "  %s = icmp ne i8* %s, null\n", test, emsg);
        int ler = g->lid++, lok = g->lid++, le = g->lid++;
        EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", test, ler, lok);

        EMIT(g, "L%d:\n", ler);                 /* error fired */
        {
            /* ok becomes a null obj slot ("null"), err a string slot: the
             * json printer renders obj-null as null and a string as a quoted
             * message, exactly like the interpreter's { ok: null, err: msg }. */
            Val r = rt_call(g, type_prim(TY_INT), "lume_map_put_obj",
                            "i8* %s, i8* %s, i8* null", m.v, kok);
            free(r.v);
            r = rt_call(g, type_prim(TY_INT), "lume_map_put_s",
                        "i8* %s, i8* %s, i8* %s", m.v, kerr, emsg);
            free(r.v);
        }
        EMIT(g, "  br label %%L%d\n", le);

        EMIT(g, "L%d:\n", lok);                 /* no error */
        {
            Type *ret = lam->as.funclit.ret;
            if (ret && ret->kind != TY_NULL) {
                if (ret->kind == TY_ANY) {
                    /* any payload (e.g. try(() => json(...))): the slot
                     * helper dispatches by tag — scalar payloads land as
                     * int/float/string/bool, container payloads as obj
                     * pointers — so the map prints like the interpreter's
                     * { ok: <value>, err: ... }. */
                    Val r = rt_call(g, type_prim(TY_INT), "lume_map_put_slot",
                                    "i8* %s, i8* %s, i8* %s", m.v, kok, res);
                    free(r.v);
                } else {
                    const char *pfn = map_put_fn(ret);
                    if (!pfn) { free(res); free(emsg); free(kok); free(kerr);
                        ERRV(g, "line %zu: try() result has no codegen type", n->line); }
                    /* A bool payload travels as an i64 (put() does the same
                     * via coerce): zext the lambda's i1 before lume_map_put_b
                     * or the call site spells `i64 %t` on an i1 register. */
                    char *payload = res, *zb = NULL;
                    if (ret->kind == TY_BOOL) {
                        zb = emit_instrf(g, type_prim(TY_INT),
                                         "zext i1 %s to i64", res);
                        if (!zb) { free(res); free(emsg); free(kok); free(kerr);
                            ERRV(g, "line %zu: try() failed", n->line); }
                        payload = zb;
                    }
                    Val r = rt_call(g, type_prim(TY_INT), pfn, "i8* %s, i8* %s, %s %s",
                                    m.v, kok, rt_arg_type(ret), payload);
                    free(r.v);
                    free(zb);
                }
            } else {
                Val r = rt_call(g, type_prim(TY_INT), "lume_map_put_obj",
                                "i8* %s, i8* %s, i8* null", m.v, kok);
                free(r.v);
            }
            Val r = rt_call(g, type_prim(TY_INT), "lume_map_put_obj",
                            "i8* %s, i8* %s, i8* null", m.v, kerr);
            free(r.v);
        }
        EMIT(g, "  br label %%L%d\n", le);
        EMIT(g, "L%d:\n", le);

        free(res); free(emsg); free(kok); free(kerr);
        return m;
    }
    /* len() — a list answers with its length, a string with its byte length.
     * The helper is picked from the static type, so a list and a string both
     * spell `len(x)` and still reach the right one. */
    if (strcmp(bname, "len") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: len() takes exactly one argument", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty) {
            free(a.v);
            ERRV(g, "line %zu: len() needs an argument", n->line);
        }
        /* A map is an anonymous struct here, and the interpreter counts its
         * fields — so the answer comes from lume_map_len, not from the
         * scalar fallthrough below (which would print 0 for a two-key
         * literal). A *named* struct is the same map in the interpreter and
         * a raw GEP struct natively, so its length is the declared field
         * count, a compile-time constant. A pointer value (fn / namespace /
         * enum) has no length at all; refusing keeps a memcpy-free answer
         * out of a garbage read. */
        if (a.ty->kind == TY_STRUCT) {
            if (a.ty->name) {
                free(a.v);
                char buf[24];
                snprintf(buf, sizeof buf, "%d", a.ty->count);
                return val_take(type_prim(TY_INT), xstrdup(buf));
            }
            Val r = rt_call(g, type_prim(TY_INT), "lume_map_len", "i8* %s", a.v);
            free(a.v);
            if (!r.v) ERRV(g, "line %zu: cannot take the length of this value", n->line);
            return r;
        }
        if (a.ty->kind == TY_FUNC || a.ty->kind == TY_NS ||
            a.ty->kind == TY_ENUM) {
            free(a.v);
            ERRV(g, "line %zu: len() has no answer for this value", n->line);
        }
        /* Any other scalar answers 0 in the interpreter (native_len's
         * fallthrough, documented in SPEC §6.2), so refusing it here was a
         * one-way gap: len(1) printed 0 interpreted and would not compile.
         * The static type settles the answer, so emitting the constant keeps
         * the three backends agreeing (2026-12-16). */
        if (a.ty->kind != TY_LIST && a.ty->kind != TY_STRING &&
            a.ty->kind != TY_ANY) {
            free(a.v);
            return val_take(type_prim(TY_INT), xstrdup("0"));
        }
        if (a.ty->kind == TY_STRING) {
            char *rv = emit_instrf(g, type_prim(TY_INT),
                                   "call i64 @lume_bi_len_s(i8* %s)",
                                   a.v);
            free(a.v);
            if (!rv) ERRV(g, "line %zu: cannot take the length of this value", n->line);
            return val_take(type_prim(TY_INT), rv);
        }
        const char *lfn = a.ty->kind == TY_LIST ? "lume_list_len"
                                                : "lume_slot_len";
        Val r = rt_call(g, type_prim(TY_INT), lfn, "i8* %s", a.v);
        free(a.v);
        if (!r.v) ERRV(g, "line %zu: cannot take the length of this value", n->line);
        return r;
    }
    /* push(list, item) / put(map, key, value) — both mutate in place and hand
     * the container back, exactly as the interpreter does. */
    if (strcmp(bname, "push") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: push() takes exactly two arguments", n->line);
        Val l = cg_expr(g, n->as.call.args[0]);
        Val e = cg_expr(g, n->as.call.args[1]);
        const char *fn = list_push_fn(e.ty);
        if (!l.v || !e.v || !l.ty || l.ty->kind != TY_LIST || !fn) {
            free(l.v); free(e.v);
            ERRV(g, "line %zu: push() needs a list and a scalar", n->line);
        }
        if (e.ty->kind == TY_BOOL) e = coerce(g, type_prim(TY_INT), e, n->line);
        Val r = rt_call(g, type_prim(TY_INT), fn, "i8* %s, %s %s", l.v,
                        rt_arg_type(e.ty), e.v);
        free(e.v);
        if (!r.v) { free(l.v); ERRV(g, "line %zu: push() failed", n->line); }
        free(r.v);
        return l;                       /* the list itself, as the interpreter returns */
    }
    if (strcmp(bname, "put") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: put() takes exactly three arguments", n->line);
        Val m = cg_expr(g, n->as.call.args[0]);
        Val k = cg_expr(g, n->as.call.args[1]);
        Val v = cg_expr(g, n->as.call.args[2]);
        const char *fn = map_put_fn(v.ty);
        if (!m.v || !k.v || !v.v || !fn) {
            free(m.v); free(k.v); free(v.v);
            ERRV(g, "line %zu: put() needs a map, a key and a scalar", n->line);
        }
        /* Receiver and key typing, mirroring native_put (builtins_fs.c): a
         * map receiver and a string key. Without the same gate put([1,2],
         * "a", 3) emitted a map write over a list pointer -- a type
         * confusion clang could not see, because lume_map_put_* take an
         * i8* -- and put(m, 2, 3) handed an i64 where the signature wants
         * an i8*. The interpreter answers both with "put() key must be a
         * map" / "expected string argument". Kept in step with the llvm
         * copy. */
        if (!m.ty || (m.ty->kind != TY_STRUCT && m.ty->kind != TY_ANY) ||
            !k.ty || k.ty->kind != TY_STRING) {
            free(m.v); free(k.v); free(v.v);
            ERRV(g, "line %zu: put() needs a map and a string key", n->line);
        }
        if (v.ty->kind == TY_BOOL) v = coerce(g, type_prim(TY_INT), v, n->line);
        Val r = rt_call(g, type_prim(TY_INT), fn, "i8* %s, i8* %s, %s %s", m.v, k.v,
                        rt_arg_type(v.ty), v.v);
        free(k.v); free(v.v);
        if (!r.v) { free(m.v); ERRV(g, "line %zu: put() failed", n->line); }
        free(r.v);
        return m;
    }
    /* keys(m) — the interpreter hands back a list, so the helper builds one. */
    if (strcmp(bname, "keys") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: keys() takes exactly one argument", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty) {
            free(a.v);
            ERRV(g, "line %zu: keys() needs an argument", n->line);
        }
        /* SPEC §3.6: a `type` struct is a named map, so keys(p) answers its
         * field list. Natively the value is a raw GEP struct without a map
         * header, so box it first -- the conversion get(p, "f") already
         * uses. Without this the documented example refused to compile. */
        if (a.ty->kind == TY_STRUCT && a.ty->name) {
            struct_addr(g, &a);
            Val mm = emit_struct_to_map(g, a.v, a.ty);
            free(a.v);
            if (!mm.v) ERRV(g, "line %zu: keys() failed", n->line);
            a = mm;
        }
        /* A map is an anonymous struct here (`map` parses to one, and a map
         * literal builds one). The condition used to be `kind == TY_LIST`,
         * which refused exactly the wrong half: keys([1]) was rejected while
         * keys(1) passed and emitted `lume_map_keys(i64)`, invalid IR that
         * only clang caught. An `any` value stays a runtime question. */
        if (!((a.ty->kind == TY_STRUCT && !a.ty->name) ||
              a.ty->kind == TY_ANY)) {
            free(a.v);
            ERRV(g, "line %zu: keys() needs a map", n->line);
        }
        Val r = rt_call(g, list_type(), "lume_map_keys", "i8* %s", a.v);
        free(a.v);
        if (!r.v) ERRV(g, "line %zu: keys() failed", n->line);
        return r;
    }
    /* range(...) — the helper runs the same double arithmetic the
     * interpreter's native_range() does (whole values become INT slots), so
     * print/for-in agree compiled or interpreted. Numeric args only: a slot
     * holds a statically-typed number, and an `any` has no reader. */
    if (strcmp(bname, "range") == 0) {
        if (argc < 1 || argc > 3)
            ERRV(g, "line %zu: range() takes one to three arguments", n->line);
        Val a = argc >= 2 ? cg_expr(g, n->as.call.args[0])
                          : (Val){ NULL, NULL, 0 };
        Val b = cg_expr(g, n->as.call.args[argc == 1 ? 0 : 1]);
        Val s = argc == 3 ? cg_expr(g, n->as.call.args[2])
                          : (Val){ NULL, NULL, 0 };
        Val *xs[3] = { &a, &b, &s };
        for (int i = 0; i < 3; i++) {
            Val *x = xs[i];
            if (!x->v) continue;                    /* absent start/step    */
            if (!x->ty || (x->ty->kind != TY_INT && x->ty->kind != TY_FLOAT))
                ERRV(g, "line %zu: range() arguments must be numbers", n->line);
            *x = coerce(g, type_prim(TY_FLOAT), *x, n->line);
        }
        Val r = rt_call(g, list_type(), "lume_range",
                        "double %s, double %s, double %s",
                        a.v ? a.v : "0.000000e+00",
                        b.v, s.v ? s.v : "1.000000e+00");
        free(a.v); free(b.v); free(s.v);
        if (!r.v) ERRV(g, "line %zu: range() failed", n->line);
        return r;
    }
    /* get(m, k[, default]) — an absent key yields the default, which is what
     * the interpreter's three-argument form means. The emission itself lives
     * in emit_get_call so the cast accessors below can share it. */
    if (strcmp(bname, "get") == 0) {
        if (argc < 2 || argc > 3)
            ERRV(g, "line %zu: get() takes two or three arguments", n->line);
        return emit_get_call(g, n->as.call.args[0], n->as.call.args[1],
                             argc == 3 ? n->as.call.args[2] : NULL, n->line);
    }
    /* str() / int() / float(): which helper they need depends on the operand.
     * `string` is the interpreter's direct alias for str (b_string forwards to
     * native_str), so it takes the same branch and the same accessor desugar. */
    if (strcmp(bname, "str") == 0 || strcmp(bname, "string") == 0 ||
        strcmp(bname, "int") == 0 ||
        strcmp(bname, "float") == 0 || strcmp(bname, "stringify") == 0 ||
        strcmp(bname, "json") == 0) {
        if (argc < 1)
            ERRV(g, "line %zu: '%s' needs an argument", n->line, bname);
        /* str(m, k[, d]) is the interpreter's accessor shorthand —
         * value_from_map + the cast (src/builtins.c) — but only in the
         * shape value_from_map accepts: a map receiver and a string
         * key. Anything else keeps the interpreter's fallback
         * (serialize args[0]; the extra arguments are ignored there),
         * so the desugar fires only when the static types promise
         * that shape. Only str/int/float take the accessor:
         * stringify/json look at args[0] alone and ignore the rest
         * (native_stringify / native_json). Both receiver shapes go
         * to emit_acc_call — the accessor answers in the cast's own
         * type whatever the field holds, so neither the field's
         * declared shape nor the default's type may pick the flavour;
         * routing through emit_get_call instead would refuse
         * `int(acc, "n", 0)` on a string field, the sugar's primary
         * use. */
        bool is_str = strcmp(bname, "str") == 0 ||
                      strcmp(bname, "string") == 0;
        bool is_json = strcmp(bname, "json") == 0;
        Type *a0t = infer_node_type(g, n->as.call.args[0]);
        Type *a1t = argc >= 2 ? infer_node_type(g, n->as.call.args[1]) : NULL;
        bool accessor = argc >= 2 && a0t && a1t && a1t->kind == TY_STRING &&
                        (a0t->kind == TY_STRUCT || a0t->kind == TY_ANY) &&
                        (is_str || strcmp(bname, "int") == 0 ||
                         strcmp(bname, "float") == 0);
        if (accessor) {
            bool is_flt = strcmp(bname, "float") == 0;
            return emit_acc_call(g, n->as.call.args[0], n->as.call.args[1],
                                 argc == 3 ? n->as.call.args[2] : NULL,
                                 is_str, is_flt, false, a0t->kind == TY_ANY,
                                 n->line);
        }
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v)
            ERRV(g, "line %zu: '%s' failed to lower", n->line, bname);
        const char *fn = NULL, *pty = NULL, *rty = NULL;
        Type *rt = NULL;

        if (is_str || strcmp(bname, "stringify") == 0 || is_json) {
            switch (a.ty ? a.ty->kind : TY_ANY) {
            case TY_INT:    fn = "@lume_bi_str_i64";    pty = "i64";    break;
            case TY_FLOAT:  fn = "@lume_bi_str_double"; pty = "double"; break;
            case TY_BOOL:   fn = "@lume_bi_str_bool";   pty = "i64";    break;
            case TY_STRING:
                /* str of a string is itself; stringify quotes it (the
                 * interpreter's json_append_value does); json(str) means
                 * parse, whose result type is dynamic -- the statically
                 * typed emitters cannot spell it yet. */
                if (is_str) return a;
                if (is_json) {
                    /* json("...") parses into a tagged-any tree: emit a call to
                     * lume_json_parse (src/rt.c), which hands back a boxed
                     * LumeSlot* (TY_ANY lowers to i8*). The error buffer is a
                     * 256-byte stack slot zeroed before the call; a parse
                     * failure returns null and the value serializes as null
                     * (the try() error path is a follow-up). */
                    char eb[32], ep[32], tmp2[48];
                    snprintf(eb, sizeof eb, "%%jeb%d", g->tid);
                    snprintf(ep, sizeof ep, "%%jep%d", g->tid);
                    snprintf(tmp2, sizeof tmp2, "%%c%d", g->tid++);
                    EMIT(g, "  %s = alloca [256 x i8]\n", eb);
                    EMIT(g, "  %s = getelementptr [256 x i8], [256 x i8]* %s, i32 0, i32 0\n", ep, eb);
                    EMIT(g, "  store i8 0, i8* %s\n", ep);
                    EMIT(g, "  %s = call i8* @lume_json_parse(i8* %s, i8* %s, i64 256)\n",
                         tmp2, a.v, ep);
                    /* Parse failure goes through the recoverable-error channel
                     * (rt.c lume_error_set): inside try() it fills { err: ... }
                     * and ok stays a null slot; outside try() it prints and
                     * exits — the interpreter's json() VM error, same shape. */
                    char jslot[32], jtst[48];
                    snprintf(jslot, sizeof jslot, "%%js%d", g->tid);
                    snprintf(jtst, sizeof jtst, "%%t%d", g->tid++);
                    int jler = g->lid++, jlok = g->lid++, jle = g->lid++;
                    EMIT(g, "  %s = alloca i8*\n", jslot);
                    /* %js is an i8** (alloca of i8*): stores/load must spell
                     * the pointer-to-pointer level. Typed-pointer clang
                     * (bookworm's LLVM 14) rejects the i8* spelling even
                     * though opaque-pointer clang folds both to ptr. */
                    EMIT(g, "  store i8* %s, i8** %s\n", tmp2, jslot);
                    EMIT(g, "  %s = icmp eq i8* %s, null\n", jtst, tmp2);
                    EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", jtst, jler, jlok);
                    EMIT(g, "L%d:\n", jler);
                    EMIT(g, "  store i8* null, i8** %s\n", jslot);
                    EMIT(g, "  call void @lume_error_set(i8* %s)\n", ep);
                    EMIT(g, "  br label %%L%d\n", jle);
                    EMIT(g, "L%d:\n", jlok);
                    EMIT(g, "  br label %%L%d\n", jle);
                    EMIT(g, "L%d:\n", jle);
                    char *jv = emit_instrf(g, type_prim(TY_ANY),
                                           "load i8*, i8** %s", jslot);
                    if (!jv) { free(a.v);
                               ERRV(g, "line %zu: json() failed to lower", n->line); }
                    free(a.v);
                    return val_take(type_prim(TY_ANY), jv);
                }
                fn = "@lume_rt_quote_str"; pty = "i8*"; break;
            case TY_LIST:
                /* Containers serialize to the same JSON the interpreter's
                 * print() produces; a.v holds the i8* container pointer. */
                fn = "@lume_rt_to_json_obj"; pty = "i8*"; break;
            case TY_STRUCT:
                /* An anonymous struct is a map (a LumeMap* i8*) and serializes
                 * directly. A named one is a raw GEP struct with no runtime
                 * header, so build a map from its fields first (the same path
                 * print() takes) and then serialize that map. */
                if (a.ty->name) {
                    struct_addr(g, &a);
                    Val m = emit_struct_to_map(g, a.v, a.ty);
                    if (!m.v) { free(a.v);
                                ERRV(g, "line %zu: cannot convert struct '%s'",
                                     n->line, a.ty->name); }
                    free(a.v);
                    a.v = m.v;
                    fn = "@lume_rt_to_json_obj"; pty = "i8*"; break;
                }
                fn = "@lume_rt_to_json_obj"; pty = "i8*"; break;
            case TY_ANY:
                /* A tagged-any value serializes by its runtime tag (src/rt.c):
                 * str() of a string slot is the bare string (lume_slot_str_scalar),
                 * stringify() keeps the JSON quotes (lume_slot_str); containers
                 * are JSON either way — the interpreter's str()/stringify()
                 * rules. */
                fn = is_str ? "@lume_slot_str_scalar" : "@lume_slot_str";
                pty = "i8*"; break;
            case TY_NULL:
                /* The serializer's null entry point prints the bare word the
                 * interpreter's str(null)/stringify(null) produce. */
                fn = "@lume_rt_to_json_obj"; pty = "i8*"; break;
            default:
                /* An enum value (or anything else the switch above does not
                 * cover) is already a heap map here -- the fuzzer caught the
                 * enum variant leaking its lume_map_new call. */
                free(a.v);
                ERRV(g, "line %zu: %s() cannot convert this value",
                     n->line, bname);
            }
            rty = "i8*"; rt = type_prim(TY_STRING);
        } else if (strcmp(bname, "int") == 0) {
            /* Identity on an int (the interpreter's IS_NUM branch, and the
             * shape int(m, "k") takes on an int field); a float truncates;
             * a string parses a leading number like the interpreter's
             * atoll on the direct cast path ("12x" -> 12, "abc" -> 0). */
            if (a.ty && a.ty->kind == TY_INT) return a;
            if (a.ty && a.ty->kind == TY_STRING) {
                fn = "@lume_bi_parse_i64"; pty = "i8*"; rty = "i64";
                rt = type_prim(TY_INT);
            } else if (a.ty && a.ty->kind == TY_FLOAT) {
                fn = "@lume_bi_int"; pty = "double"; rty = "i64";
                rt = type_prim(TY_INT);
            } else {
                free(a.v);
                ERRV(g, "line %zu: int() only converts a float or a string here",
                     n->line);
            }
        } else {
            if (a.ty && a.ty->kind == TY_FLOAT) return a;
            if (a.ty && a.ty->kind == TY_STRING) {
                fn = "@lume_bi_parse_double"; pty = "i8*"; rty = "double";
                rt = type_prim(TY_FLOAT);
            } else if (a.ty && a.ty->kind == TY_INT) {
                fn = "@lume_bi_float"; pty = "i64"; rty = "double";
                rt = type_prim(TY_FLOAT);
            } else {
                free(a.v);
                ERRV(g, "line %zu: float() only converts an int or a string here",
                     n->line);
            }
        }

        char tmp[48];
        snprintf(tmp, sizeof tmp, "%%c%d", g->tid++);
        /* A comparison yields i1 in LLVM, but the runtime's bool builtins take
         * the interpreter's bool representation, which is i64. Widen before the
         * call; without this, str(1 == 1.0) fails to assemble with "%t36 defined
         * with type 'i1' but expected 'i64'" (reachable now that int/float
         * comparison is well-typed instead of rejected). */
        if (pty && strcmp(pty, "i64") == 0 && a.ty && a.ty->kind == TY_BOOL) {
            char *w = emit_instrf(g, type_prim(TY_BOOL), "zext i1 %s to i64", a.v);
            free(a.v);
            a.v = w;
        }
        EMIT(g, "  %s = call %s %s(%s %s)\n", tmp, rty, fn, pty, a.v);
        free(a.v);
        return val_make(rt, tmp);
    }
    /* sort(l): sort the list in place and return it (SPEC collection tools).
     * The runtime helper (src/rt.c lume_list_sort) applies the interpreter's
     * homogeneity rule by scanning the element slots, so any statically typed
     * list compiles and the runtime error shape matches the interpreter; a
     * non-list argument is a compile-time error here. The same list pointer
     * is returned (in place, like the interpreter's sort). */
    if (strcmp(bname, "sort") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: sort() takes exactly one argument", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: sort() needs a list", n->line);
        }
        EMIT(g, "  call void @lume_list_sort(i8* %s)\n", a.v);
        return a;   /* sorted in place; the same list is returned */
    }

    return (Val){ NULL, NULL, 0 };
}
