/* cgcall_d_io.inc — files, sql and http_get
 *
 *  codegen_call.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_call.c, build/codegen_call.o 要重建 —— 见
 *  Makefile 的 CG_CALL_INCS。
 */

static Val cg_bi_io(CG *g, Node *n)
{
    /* 以下分支逐字取自原 cg_builtin 的 if 链; 各族名字不相交。 */
    const char *bname = n->as.call.callee->as.var.name;
    int argc = n->as.call.argc;
    const Bi *bi = builtin_find(bname);

    /* File builtins (SPEC §6.2): read_file returns the file as a string or
     * null; write_file/lock_file are booleans; unlock_file releases the
     * process-wide lock. String parameters keep these out of the numeric
     * table path below, so they get their own branches — the same shape the
     * interpreter's native_read_file/native_lock_file have (builtins_fs.c). */
    if (strcmp(bname, "read_file") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: read_file() takes exactly one argument", n->line);
        /* The runtime signature is const char*, so a non-string argument must
         * become lume_error_set() -- emitting it as-is handed an i64 to an i8*
         * parameter, and the first hint a user got was a clang type error.
         * The interpreter raises "read_file() needs a path" at run time, and
         * this keeps that shape (try() can still catch it). */
        char *p = cg_crypt_arg(g, n->as.call.args[0], "read_file() needs a path");
        Val r = val_take(type_prim(TY_STRING),
                         emit_instrf(g, type_prim(TY_STRING),
                                     "call i8* @lume_bi_read_file(i8* %s)", p));
        free(p);
        return r;
    }
    /* files(dir[, recurse]) — string list, sorted, directories with a trailing
     * "/". The interpreter has had it since the catalog work; both native
     * backends rejected it with "call to unknown function 'files'", so a
     * compiled skill/catalog walker could not list a directory at all.
     * Second argument is truthy/falsy in the interpreter (any value), so it is
     * lowered to i64 the way rt_truthy() would read it. */
    if (strcmp(bname, "files") == 0) {
        if (argc < 1 || argc > 2)
            ERRV(g, "line %zu: files() takes a path and an optional recurse",
                 n->line);
        char *p = cg_crypt_arg(g, n->as.call.args[0],
                               "files() needs a directory path");
        /* rec is always an SSA name: materialise the 0 through an add so the
         * call site can spell "i64 %s" for every case. */
        char *rec = emit_instrf(g, type_prim(TY_INT), "add i64 0, 0");
        if (argc == 2) {
            Val a = cg_expr(g, n->as.call.args[1]);
            if (!a.v) { free(p); free(rec); ERRV(g, "line %zu: files() recurse", n->line); }
            if (a.ty && a.ty->kind == TY_BOOL) {
                free(rec);
                rec = emit_instrf(g, type_prim(TY_INT), "zext i1 %s to i64", a.v);
            } else if (a.ty && a.ty->kind == TY_FLOAT) {
                free(rec);
                rec = emit_instrf(g, type_prim(TY_INT),
                                  "fptosi double %s to i64", a.v);
            } else if (a.ty && a.ty->kind == TY_INT) {
                free(rec);
                rec = a.v;
                a.v = NULL;
            } else if (a.ty && a.ty->kind == TY_STRING) {
                /* value_truthy of a string is len > 0, and in the compiled
                 * world the length lives in the string header, so the check
                 * has to be a call, not a null compare. */
                char *len = emit_instrf(g, type_prim(TY_INT),
                                        "call i64 @lume_bi_str_len(i8* %s)", a.v);
                char *nz = emit_instrf(g, type_prim(TY_INT),
                                       "icmp ne i64 %s, 0", len);
                free(rec);
                rec = emit_instrf(g, type_prim(TY_INT), "zext i1 %s to i64", nz);
                free(len); free(nz);
            } else if (a.ty && a.ty->kind == TY_NULL) {
                /* files(dir, null) is the falsy case. */
            } else {
                /* list/map/any: truthiness is "non-empty", which the compiled
                 * side only knows at runtime; the second argument is a
                 * literal in practice, so assume present. */
                free(rec);
                rec = emit_instrf(g, type_prim(TY_INT), "add i64 1, 0");
            }
            free(a.v);
        }
        Val r = rt_call(g, list_type(), "lume_bi_files", "i8* %s, i64 %s", p, rec);
        free(p); free(rec);
        if (!r.v) ERRV(g, "line %zu: files() failed", n->line);
        return r;
    }
    if (strcmp(bname, "write_file") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: write_file() takes exactly two arguments", n->line);
        char *p = cg_crypt_arg(g, n->as.call.args[0], "write_file() needs a path");
        char *c = cg_crypt_arg(g, n->as.call.args[1],
                               "write_file() needs the content as a string");
        /* bool in the interpreter (val_bool), i64 across the runtime ABI: the
         * emitted Val must be a TY_BOOL carrying an i1, or print() renders
         * "1" instead of "true" and `if (write_file(...))` feeds an i64 to a
         * br i1 -- which clang rejects outright. */
        char *raw = emit_instrf(g, type_prim(TY_INT),
                                "call i64 @lume_bi_write_file(i8* %s, i8* %s)", p, c);
        char *b = emit_instrf(g, type_prim(TY_BOOL), "icmp ne i64 %s, 0", raw);
        Val r = val_take(type_prim(TY_BOOL), b);
        free(p); free(c); free(raw);
        return r;
    }
    if (strcmp(bname, "mkdir") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: mkdir() takes exactly one argument", n->line);
        char *p = cg_crypt_arg(g, n->as.call.args[0], "mkdir() needs a path");
        char *raw = emit_instrf(g, type_prim(TY_INT),
                                "call i64 @lume_bi_mkdir(i8* %s)", p);
        char *b = emit_instrf(g, type_prim(TY_BOOL), "icmp ne i64 %s, 0", raw);
        Val r = val_take(type_prim(TY_BOOL), b);
        free(p); free(raw);
        return r;
    }
    if (strcmp(bname, "unlink") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: unlink() takes exactly one argument", n->line);
        char *p = cg_crypt_arg(g, n->as.call.args[0], "unlink() needs a path");
        /* The C bridge answers i64 (0/1) because that is what is cheap to
         * return across the ABI; the language's unlink() is a bool (the
         * interpreter returns val_bool), so narrow it here rather than leak an
         * i64 into `if (unlink(p))`. */
        char *raw = emit_instrf(g, type_prim(TY_INT),
                                "call i64 @lume_bi_unlink(i8* %s)", p);
        char *b = emit_instrf(g, type_prim(TY_BOOL), "icmp ne i64 %s, 0", raw);
        Val r = val_take(type_prim(TY_BOOL), b);
        free(p); free(raw);
        return r;
    }
    if (strcmp(bname, "rename") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: rename() takes an old and a new path", n->line);
        char *o = cg_crypt_arg(g, n->as.call.args[0], "rename() needs an old path");
        char *d = cg_crypt_arg(g, n->as.call.args[1], "rename() needs a new path");
        char *raw = emit_instrf(g, type_prim(TY_INT),
                                "call i64 @lume_bi_rename(i8* %s, i8* %s)", o, d);
        char *b = emit_instrf(g, type_prim(TY_BOOL), "icmp ne i64 %s, 0", raw);
        Val r = val_take(type_prim(TY_BOOL), b);
        free(o); free(d); free(raw);
        return r;
    }
    if (strcmp(bname, "lock_file") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: lock_file() takes a path and a wait (ms)", n->line);
        char *p = cg_crypt_arg(g, n->as.call.args[0], "lock_file() needs a path");
        /* The wait is an i64 in the signature but a number in the interpreter
         * (IS_NUM, floats included), so truncate a float instead of passing a
         * double into an i64 slot. */
        Val m = cg_expr(g, n->as.call.args[1]);
        char *wit = NULL;
        const char *ms = NULL;
        if (m.v && m.ty && m.ty->kind == TY_INT) ms = m.v;
        else if (m.v && m.ty && m.ty->kind == TY_FLOAT) {
            wit = emit_instrf(g, type_prim(TY_INT), "fptosi double %s to i64", m.v);
            ms = wit;
        } else {
            free(p); free(m.v);
            ERRV(g, "line %zu: lock_file() needs a number of milliseconds", n->line);
        }
        char *raw = emit_instrf(g, type_prim(TY_INT),
                                "call i64 @lume_bi_lock_file(i8* %s, i64 %s)", p, ms);
        char *b = emit_instrf(g, type_prim(TY_BOOL), "icmp ne i64 %s, 0", raw);
        Val r = val_take(type_prim(TY_BOOL), b);
        free(p); free(m.v); free(wit); free(raw);
        return r;
    }
    if (strcmp(bname, "unlock_file") == 0) {
        if (argc != 0)
            ERRV(g, "line %zu: unlock_file() takes no arguments", n->line);
        char *raw = emit_instrf(g, type_prim(TY_INT),
                                "call i64 @lume_bi_unlock_file()");
        char *b = emit_instrf(g, type_prim(TY_BOOL), "icmp ne i64 %s, 0", raw);
        Val r = val_take(type_prim(TY_BOOL), b);
        free(raw);
        return r;
    }

#if LUME_HAS_SQLITE
    /* SQLite (SPEC 6.4, P6 three-backend parity): sql_query / sql_write /
     * sql_tx_* lower onto the native runtime in bridge_native.c, sharing
     * the interpreter's multi-shape argument rules: sql_query(sql[, params])
     * or sql_query(path, sql[, params]). The two-argument form is
     * disambiguated by arg 1's static type — string means path, a list
     * means params. tx_begin returns an opaque i8* handle (heap LumeSqlTx)
     * typed as a string so if (tx) null-checks work like read_file. */
    if (strcmp(bname, "sql_query") == 0 || strcmp(bname, "sql_write") == 0) {
        int isq = strcmp(bname, "sql_query") == 0;
        const char *fn = isq ? "lume_bi_sql_query" : "lume_bi_sql_write";
        if (argc < 1 || argc > 3)
            ERRV(g, "line %zu: %s() takes 1 to 3 arguments", n->line, bname);
        Val *av = (Val *)xmalloc((size_t)argc * sizeof *av);
        for (int i = 0; i < argc; i++) av[i] = cg_expr(g, n->as.call.args[i]);
        int bad = 0;
        for (int i = 0; i < argc; i++) if (!av[i].v) bad = 1;
        if (bad) {
            for (int i = 0; i < argc; i++) free(av[i].v);
            free(av);
            return (Val){ NULL, NULL, 0 };
        }
        const char *db = "null", *sql, *params = "null";
        if (argc == 1) {
            sql = av[0].v;
        } else if (argc == 2) {
            if (av[1].ty && av[1].ty->kind == TY_STRING) {
                db = av[0].v;
                sql = av[1].v;
            } else {
                sql = av[0].v;
                params = av[1].v;
            }
        } else {
            db = av[0].v;
            sql = av[1].v;
            params = av[2].v;
        }
        Type *rt = isq ? list_type() : type_prim(TY_INT);
        Val r = val_take(rt,
                         emit_instrf(g, rt,
                                     "call %s @%s(i8* %s, i8* %s, i8* %s)",
                                     isq ? "i8*" : "i64", fn,
                                     db, sql, params));
        for (int i = 0; i < argc; i++) free(av[i].v);
        free(av);
        return r;
    }
    if (strcmp(bname, "sql_tx_begin") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: sql_tx_begin() takes exactly one argument", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v) return (Val){ NULL, NULL, 0 };
        Val r = val_take(type_prim(TY_STRING),
                         emit_instrf(g, type_prim(TY_STRING),
                                     "call i8* @lume_bi_sql_tx_begin(i8* %s)",
                                     a.v));
        free(a.v);
        return r;
    }
    if (strcmp(bname, "sql_tx_exec") == 0) {
        if (argc < 2 || argc > 3)
            ERRV(g, "line %zu: sql_tx_exec() takes a handle, SQL and optional params",
                 n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        Val c = argc == 3 ? cg_expr(g, n->as.call.args[2])
                          : (Val){ NULL, NULL, 0 };
        if (!a.v || !b.v || (argc == 3 && !c.v)) {
            free(a.v); free(b.v); free(c.v);
            return (Val){ NULL, NULL, 0 };
        }
        Val r = val_take(type_prim(TY_INT),
                         emit_instrf(g, type_prim(TY_INT),
                                     "call i64 @lume_bi_sql_tx_exec(i8* %s, i8* %s, i8* %s)",
                                     a.v, b.v, argc == 3 ? c.v : "null"));
        free(a.v); free(b.v); free(c.v);
        return r;
    }
    if (strcmp(bname, "sql_tx_query") == 0) {
        if (argc < 2 || argc > 3)
            ERRV(g, "line %zu: sql_tx_query() takes a handle, SQL and optional params",
                 n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        Val c = argc == 3 ? cg_expr(g, n->as.call.args[2])
                          : (Val){ NULL, NULL, 0 };
        if (!a.v || !b.v || (argc == 3 && !c.v)) {
            free(a.v); free(b.v); free(c.v);
            return (Val){ NULL, NULL, 0 };
        }
        Type *rt = list_type();
        Val r = val_take(rt,
                         emit_instrf(g, rt,
                                     "call i8* @lume_bi_sql_tx_query(i8* %s, i8* %s, i8* %s)",
                                     a.v, b.v, argc == 3 ? c.v : "null"));
        free(a.v); free(b.v); free(c.v);
        return r;
    }
    if (strcmp(bname, "sql_tx_commit") == 0 || strcmp(bname, "sql_tx_rollback") == 0) {
        int isc = strcmp(bname, "sql_tx_commit") == 0;
        if (argc != 1)
            ERRV(g, "line %zu: %s() takes exactly one argument", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v) return (Val){ NULL, NULL, 0 };
        /* The interpreter's sql_tx_commit/rollback return bool (print shows
         * "true"/"false"), so the emitted Val must be typed TY_BOOL and its
         * IR value must be an i1 — print()'s bool arm widens i1 to i64 for
         * lume_print_bool, and every other bool consumer assumes i1. The
         * runtime helper returns i64, so truncate after the call. */
        char *cv = emit_instrf(g, type_prim(TY_INT),
                               "call i64 @lume_bi_sql_tx_%s(i8* %s)",
                               isc ? "commit" : "rollback", a.v);
        if (!cv) { free(a.v); return (Val){ NULL, NULL, 0 }; }
        char *bv = emit_instrf(g, type_prim(TY_BOOL),
                               "trunc i64 %s to i1", cv);
        free(a.v); free(cv);
        if (!bv) return (Val){ NULL, NULL, 0 };
        return val_take(type_prim(TY_BOOL), bv);
    }
#endif /* LUME_HAS_SQLITE */

    if (bi) {
        if (argc < 1)
            ERRV(g, "line %zu: '%s' takes at least one argument", n->line, bname);
        Val *av = (Val *)xmalloc((size_t)argc * sizeof *av);
        for (int i = 0; i < argc; i++) av[i] = cg_expr(g, n->as.call.args[i]);

        int isf = av[0].ty && bi->fn_f &&
                  (av[0].ty->kind == TY_FLOAT ||
                   (bi->fn_i == NULL && av[0].ty->kind == TY_INT));
        /* A float-only builtin (sqrt/exp/floor/...) has no int flavour, and
         * the interpreter's arg_num accepts either kind (native_sqrt tests
         * IS_NUM), so an int operand takes the float one — refusing
         * `sqrt(4)` while the interpreter answers 2 was a three-way split.
         * Only INT promotes: a string still falls through to the
         * "does not apply" error below rather than reaching coerce(). */
        const char *fn  = isf ? bi->fn_f  : bi->fn_i;
        const char *pty = isf ? bi->pty_f : bi->pty_i;
        const char *rty = isf ? bi->rty_f : bi->rty_i;
        if (!fn || !pty || !rty) {
            for (int i = 0; i < argc; i++) free(av[i].v);
            free(av);
            ERRV(g, "line %zu: '%s' does not apply to this operand type", n->line, bname);
        }

        /* The helper's parameter type is not always the operand's: `min` has an
         * int and a float flavour and the operand decides which one is used. */
        Type *want = isf ? type_prim(TY_FLOAT) : type_prim(TY_INT);
        for (int i = 0; i < argc; i++)
            if (av[i].ty && av[i].ty->kind != want->kind)
                av[i] = coerce(g, want, av[i], n->line);
        if (g->err[0]) {
            for (int i = 0; i < argc; i++) free(av[i].v);
            free(av);
            return (Val){ NULL, NULL, 0 };
        }

        char tmp[48];
        snprintf(tmp, sizeof tmp, "%%c%d", g->tid++);
        /* Every argument carries its type, constants included — IR will not
         * accept a bare `8` in a call, same as for a user function. */
        EMIT(g, "  %s = call %s @%s(", tmp, rty, fn);
        for (int i = 0; i < argc; i++)
            EMIT(g, "%s%s %s", i ? ", " : "", pty, av[i].v);
        EMIT(g, ")\n");

        for (int i = 0; i < argc; i++) free(av[i].v);
        free(av);
        /* 结果类型跟随 rty 列而非 want：rand_float 是 int flavour 行、
         * double 返回（P1-4），want 只描述 coerce 后的实参类型。既有行
         * pty==rty 时两者恒等，此区分从未暴露。 */
        Type *rvt = want;
        if (strcmp(rty, "i64") == 0)        rvt = type_prim(TY_INT);
        else if (strcmp(rty, "double") == 0) rvt = type_prim(TY_FLOAT);
        return val_make(rvt, tmp);
    }

    /* map(fn, list) / filter(fn, list) / reduce(fn, list, init) — SPEC 4.8's
     * higher-order builtins, looped inline. The lambda's parameters were
     * pinned by the shared signature pass (param[0] from the list element,
     * reduce's param[0] from the init), so the loop reads elements through
     * the same accessor table for-in uses and calls the closure with the
     * exact spelling its define was emitted against. */
    /* http_get(url, {opts?}) -> {ok,status,body,err} map (bridge_native.c).
     * The interpreter's NO_PROXY/dead-proxy control is reproduced in the
     * bridge; the second argument is an optional opts map passed straight
     * through as an i8* (a map literal already lowers to LumeMap*). */
    if (strcmp(bname, "http_get") == 0) {
        if (argc < 1 || argc > 2)
            ERRV(g, "line %zu: http_get() takes (url[, opts])", n->line);
        char *u = cg_crypt_arg(g, n->as.call.args[0],
                               "http_get(): expects a string url");
        char *o = "null";
        if (argc == 2) {
            Val ov = cg_expr(g, n->as.call.args[1]);
            if (ov.v) o = ov.v;
        }
        Type *ht = type_anon_struct();
        type_add_member(ht, "ok", type_prim(TY_BOOL));
        type_add_member(ht, "status", type_prim(TY_INT));
        type_add_member(ht, "body", type_prim(TY_STRING));
        type_add_member(ht, "err", type_prim(TY_STRING));
        char *r = emit_instrf(g, ht,
                              "call i8* @lume_bi_http_get(i8* %s, i8* %s)", u, o);
        free(u);
        if (argc == 2 && strcmp(o, "null") != 0) free(o);
        if (!r) ERRV(g, "line %zu: http_get() failed", n->line);
        return val_take(ht, r);
    }

    return (Val){ NULL, NULL, 0 };
}
