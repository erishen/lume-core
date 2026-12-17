/* llvm_cg_call_bi_io.inc — libLLVM 后端的文件、进程与环境
 *
 *  llvm_cg_call.inc 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 llvm_cg_call.inc, build/llvm_codegen.o 要重建 —— 见
 *  Makefile 的 LLVM_INCS。
 */

static Val lvcg_bi_io(CG *g, Node *n)
{
    const char *bname = n->as.call.callee->as.var.name;
    int argc = n->as.call.argc;
    AT(g);

    /* 本族不管的名字一律返回空 Val; 真正的错误由 ERR_SET 记在 g->err 上。 */
    /* File builtins (SPEC §6.2, mirroring the text backend's branches):
     * read_file -> string-or-null; write_file/lock_file -> bool;
     * unlock_file -> bool, releasing the process-wide lock. */
    if (strcmp(bname, "read_file") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: read_file() takes exactly one argument", n->line);
        /* const char* in the runtime: a non-string argument becomes
         * lume_error_set() instead of an i64 handed to an i8* parameter (what
         * used to happen -- the user saw LLVMVerifyModule's complaint, not the
         * interpreter's "needs a path"). */
        LLVMValueRef pv0 = cg_crypt_arg(g, n->as.call.args[0],
                                        "read_file() needs a path");
        LLVMTypeRef pp[1] = { g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(g->i8ptr, pp, 1, 0),
                                        rt_decl(g, "lume_bi_read_file", g->i8ptr, pp, 1),
                                        (LLVMValueRef[]){ pv0 }, 1, "rf");
        return val_make(type_prim(TY_STRING), r);
    }
    /* files(dir[, recurse]) -> string list. Mirrors the text backend: the
     * interpreter's truthiness for the second argument (len > 0 for strings,
     * != 0 for numbers), lowered to the i64 the runtime takes. */
    if (strcmp(bname, "files") == 0) {
        if (argc < 1 || argc > 2)
            ERRV(g, "line %zu: files() takes a path and an optional recurse",
                 n->line);
        LLVMValueRef pv0 = cg_crypt_arg(g, n->as.call.args[0],
                                        "files() needs a directory path");
        LLVMValueRef rec = LLVMConstInt(g->i64, 0, 0);
        if (argc == 2) {
            Val a = cg_expr(g, n->as.call.args[1]);
            if (!a.v) ERRV(g, "line %zu: files() recurse", n->line);
            if (a.ty && a.ty->kind == TY_BOOL)
                rec = LLVMBuildZExt(g->ab, a.v, g->i64, "flsb");
            else if (a.ty && a.ty->kind == TY_INT)
                rec = a.v;
            else if (a.ty && a.ty->kind == TY_FLOAT)
                rec = LLVMBuildFPToSI(g->ab, a.v, g->i64, "flsf");
            else if (a.ty && a.ty->kind == TY_STRING) {
                /* value_truthy(string) is len > 0; the length is in the
                 * string header, so ask the runtime. */
                LLVMTypeRef sp[1] = { g->i8ptr };
                LLVMValueRef len = LLVMBuildCall2(g->ab,
                                                  LLVMFunctionType(g->i64, sp, 1, 0),
                                                  rt_decl(g, "lume_bi_str_len",
                                                          g->i64, sp, 1),
                                                  (LLVMValueRef[]){ a.v }, 1, "flsl");
                LLVMValueRef nz = LLVMBuildICmp(g->ab, LLVMIntNE, len,
                                                LLVMConstInt(g->i64, 0, 0),
                                                "flsnz");
                rec = LLVMBuildZExt(g->ab, nz, g->i64, "flsb");
            } else if (!(a.ty && a.ty->kind == TY_NULL)) {
                /* list/map/any: assume present, same as the text backend. */
                rec = LLVMConstInt(g->i64, 1, 0);
            }
        }
        LLVMTypeRef pp[2] = { g->i8ptr, g->i64 };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(g->i8ptr, pp, 2, 0),
                                        rt_decl(g, "lume_bi_files", g->i8ptr, pp, 2),
                                        (LLVMValueRef[]){ pv0, rec }, 2, "fls");
        return val_make(type_list(type_prim(TY_STRING)), r);
    }
    if (strcmp(bname, "write_file") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: write_file() takes exactly two arguments", n->line);
        LLVMValueRef pv0 = cg_crypt_arg(g, n->as.call.args[0],
                                        "write_file() needs a path");
        LLVMValueRef pv1 = cg_crypt_arg(g, n->as.call.args[1],
                                        "write_file() needs the content as a string");
        LLVMTypeRef pp[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(g->i64, pp, 2, 0),
                                        rt_decl(g, "lume_bi_write_file", g->i64, pp, 2),
                                        (LLVMValueRef[]){ pv0, pv1 }, 2, "wf");
        /* bool in the interpreter, i64 across the ABI: narrow so print() says
         * "true" and `if (write_file(...))` gets an i1. */
        return val_make(type_prim(TY_BOOL),
                        LLVMBuildICmp(g->ab, LLVMIntNE, r,
                                      LLVMConstInt(g->i64, 0, 0), "wfb"));
    }
    if (strcmp(bname, "mkdir") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: mkdir() takes exactly one argument", n->line);
        LLVMValueRef pv0 = cg_crypt_arg(g, n->as.call.args[0],
                                        "mkdir() needs a path");
        LLVMTypeRef pp[1] = { g->i8ptr };
        LLVMValueRef raw = LLVMBuildCall2(g->ab,
                                          LLVMFunctionType(g->i64, pp, 1, 0),
                                          rt_decl(g, "lume_bi_mkdir", g->i64, pp, 1),
                                          (LLVMValueRef[]){ pv0 }, 1, "mk");
        return val_make(type_prim(TY_BOOL),
                        LLVMBuildICmp(g->ab, LLVMIntNE, raw,
                                      LLVMConstInt(g->i64, 0, 0), "mkb"));
    }
    if (strcmp(bname, "unlink") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: unlink() takes exactly one argument", n->line);
        LLVMValueRef pv0 = cg_crypt_arg(g, n->as.call.args[0],
                                        "unlink() needs a path");
        LLVMTypeRef pp[1] = { g->i8ptr };
        LLVMValueRef raw = LLVMBuildCall2(g->ab,
                                          LLVMFunctionType(g->i64, pp, 1, 0),
                                          rt_decl(g, "lume_bi_unlink", g->i64, pp, 1),
                                          (LLVMValueRef[]){ pv0 }, 1, "ul");
        /* bool in the language (the interpreter returns val_bool), i64 across
         * the ABI: narrow so `if (unlink(p))` gets an i1. */
        return val_make(type_prim(TY_BOOL),
                        LLVMBuildICmp(g->ab, LLVMIntNE, raw,
                                      LLVMConstInt(g->i64, 0, 0), "ulb"));
    }
    if (strcmp(bname, "rename") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: rename() takes an old and a new path", n->line);
        LLVMValueRef pv0 = cg_crypt_arg(g, n->as.call.args[0],
                                        "rename() needs an old path");
        LLVMValueRef pv1 = cg_crypt_arg(g, n->as.call.args[1],
                                        "rename() needs a new path");
        LLVMTypeRef pp[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef raw = LLVMBuildCall2(g->ab,
                                          LLVMFunctionType(g->i64, pp, 2, 0),
                                          rt_decl(g, "lume_bi_rename", g->i64, pp, 2),
                                          (LLVMValueRef[]){ pv0, pv1 }, 2, "rn");
        return val_make(type_prim(TY_BOOL),
                        LLVMBuildICmp(g->ab, LLVMIntNE, raw,
                                      LLVMConstInt(g->i64, 0, 0), "rnb"));
    }
    if (strcmp(bname, "lock_file") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: lock_file() takes a path and a wait (ms)", n->line);
        LLVMValueRef pv0 = cg_crypt_arg(g, n->as.call.args[0],
                                        "lock_file() needs a path");
        /* The wait is i64 in the signature and a number in the interpreter
         * (IS_NUM, floats included): truncate instead of handing a double to
         * an i64 slot. */
        Val m = cg_expr(g, n->as.call.args[1]);
        LLVMValueRef msv = NULL;
        if (m.v && m.ty && m.ty->kind == TY_INT) msv = m.v;
        else if (m.v && m.ty && m.ty->kind == TY_FLOAT)
            msv = LLVMBuildFPToSI(g->ab, m.v, g->i64, "msi");
        else
            ERRV(g, "line %zu: lock_file() needs a number of milliseconds", n->line);
        LLVMTypeRef pp[2] = { g->i8ptr, g->i64 };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(g->i64, pp, 2, 0),
                                        rt_decl(g, "lume_bi_lock_file", g->i64, pp, 2),
                                        (LLVMValueRef[]){ pv0, msv }, 2, "lf");
        return val_make(type_prim(TY_BOOL),
                        LLVMBuildICmp(g->ab, LLVMIntNE, r,
                                      LLVMConstInt(g->i64, 0, 0), "lfb"));
    }
    if (strcmp(bname, "unlock_file") == 0) {
        if (argc != 0)
            ERRV(g, "line %zu: unlock_file() takes no arguments", n->line);
        LLVMValueRef r = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(g->i64, NULL, 0, 0),
                                        rt_decl(g, "lume_bi_unlock_file", g->i64, NULL, 0),
                                        NULL, 0, "ulf");
        return val_make(type_prim(TY_BOOL),
                        LLVMBuildICmp(g->ab, LLVMIntNE, r,
                                      LLVMConstInt(g->i64, 0, 0), "ulfb"));
    }

#if LUME_HAS_SQLITE
    /* SQLite (SPEC 6.4, P6 three-backend parity) — mirror of the text
     * backend's branches; the native runtime is the same bridge_native.c.
     * sql_query(sql[, params]) / sql_query(path, sql[, params]) decided by
     * arg 1's static type; a null i8* stands in for the absent db/params. */
    if (strcmp(bname, "sql_query") == 0 || strcmp(bname, "sql_write") == 0) {
        int isq = strcmp(bname, "sql_query") == 0;
        if (argc < 1 || argc > 3)
            ERRV(g, "line %zu: %s() takes 1 to 3 arguments", n->line, bname);
        Val *av = (Val *)xmalloc((size_t)argc * sizeof *av);
        for (int i = 0; i < argc; i++) av[i] = cg_expr(g, n->as.call.args[i]);
        int bad = 0;
        for (int i = 0; i < argc; i++) if (!av[i].v) bad = 1;
        if (bad) {
            free(av);
            return (Val){ NULL, NULL };
        }
        LLVMValueRef dbv = LLVMConstNull(g->i8ptr);
        LLVMValueRef sqlv, pv = LLVMConstNull(g->i8ptr);
        if (argc == 1) {
            sqlv = av[0].v;
        } else if (argc == 2) {
            if (av[1].ty && av[1].ty->kind == TY_STRING) {
                dbv = av[0].v;
                sqlv = av[1].v;
            } else {
                sqlv = av[0].v;
                pv = av[1].v;
            }
        } else {
            dbv = av[0].v;
            sqlv = av[1].v;
            pv = av[2].v;
        }
        LLVMTypeRef pp[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
        LLVMTypeRef rty = isq ? g->i8ptr : g->i64;
        LLVMValueRef r = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(rty, pp, 3, 0),
                                        rt_decl(g, isq ? "lume_bi_sql_query"
                                                        : "lume_bi_sql_write",
                                               rty, pp, 3),
                                        (LLVMValueRef[]){ dbv, sqlv, pv }, 3,
                                        isq ? "sq" : "sw");
        free(av);
        return val_make(isq ? list_type() : type_prim(TY_INT), r);
    }
    if (strcmp(bname, "sql_tx_begin") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: sql_tx_begin() takes exactly one argument", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v) return (Val){ NULL, NULL };
        LLVMTypeRef pp[1] = { g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(g->i8ptr, pp, 1, 0),
                                        rt_decl(g, "lume_bi_sql_tx_begin",
                                               g->i8ptr, pp, 1),
                                        (LLVMValueRef[]){ a.v }, 1, "txb");
        return val_make(type_prim(TY_STRING), r);
    }
    if (strcmp(bname, "sql_tx_exec") == 0) {
        if (argc < 2 || argc > 3)
            ERRV(g, "line %zu: sql_tx_exec() takes a handle, SQL and optional params",
                 n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        Val c = argc == 3 ? cg_expr(g, n->as.call.args[2])
                          : (Val){ NULL, NULL };
        if (!a.v || !b.v || (argc == 3 && !c.v)) {
            return (Val){ NULL, NULL };
        }
        LLVMTypeRef pp[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(g->i64, pp, 3, 0),
                                        rt_decl(g, "lume_bi_sql_tx_exec",
                                               g->i64, pp, 3),
                                        (LLVMValueRef[]){ a.v, b.v,
                                                          argc == 3 ? c.v
                                                                    : LLVMConstNull(g->i8ptr) },
                                        3, "txe");
        return val_make(type_prim(TY_INT), r);
    }
    if (strcmp(bname, "sql_tx_query") == 0) {
        if (argc < 2 || argc > 3)
            ERRV(g, "line %zu: sql_tx_query() takes a handle, SQL and optional params",
                 n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        Val c = argc == 3 ? cg_expr(g, n->as.call.args[2])
                          : (Val){ NULL, NULL };
        if (!a.v || !b.v || (argc == 3 && !c.v)) {
            return (Val){ NULL, NULL };
        }
        LLVMTypeRef pp[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(g->i8ptr, pp, 3, 0),
                                        rt_decl(g, "lume_bi_sql_tx_query",
                                               g->i8ptr, pp, 3),
                                        (LLVMValueRef[]){ a.v, b.v,
                                                          argc == 3 ? c.v
                                                                    : LLVMConstNull(g->i8ptr) },
                                        3, "txq");
        return val_make(list_type(), r);
    }
    if (strcmp(bname, "sql_tx_commit") == 0 || strcmp(bname, "sql_tx_rollback") == 0) {
        int isc = strcmp(bname, "sql_tx_commit") == 0;
        if (argc != 1)
            ERRV(g, "line %zu: %s() takes exactly one argument", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v) return (Val){ NULL, NULL };
        LLVMTypeRef pp[1] = { g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(g->i64, pp, 1, 0),
                                        rt_decl(g, isc ? "lume_bi_sql_tx_commit"
                                                       : "lume_bi_sql_tx_rollback",
                                               g->i64, pp, 1),
                                        (LLVMValueRef[]){ a.v }, 1,
                                        isc ? "txc" : "txr");
        /* bool like the interpreter (print -> lume_print_bool), and every
         * other bool consumer expects an i1 — the helper returns i64, so
         * truncate to i1. */
        LLVMValueRef t = LLVMBuildTrunc(g->ab, r, g->i1,
                                        isc ? "txcb" : "txrb");
        return val_make(type_prim(TY_BOOL), t);
    }
#endif /* LUME_HAS_SQLITE */

    /* http_get(url, {opts?}) -> {ok,status,body,err} map (bridge_native.c).
     * Mirrors the text emitter; opts lowers to an i8* LumeMap* or null. */
    if (strcmp(bname, "http_get") == 0) {
        if (argc < 1 || argc > 2)
            ERRV(g, "line %zu: http_get() takes (url[, opts])", n->line);
        LLVMValueRef u = cg_crypt_arg(g, n->as.call.args[0],
                                      "http_get(): expects a string url");
        LLVMValueRef o = LLVMConstNull(g->i8ptr);
        if (argc == 2) {
            Val ov = cg_expr(g, n->as.call.args[1]);
            if (ov.v) o = ov.v;
        }
        Type *ht = type_anon_struct();
        type_add_member(ht, "ok", type_prim(TY_BOOL));
        type_add_member(ht, "status", type_prim(TY_INT));
        type_add_member(ht, "body", type_prim(TY_STRING));
        type_add_member(ht, "err", type_prim(TY_STRING));
        LLVMTypeRef p2[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p2, 2, 0),
                                        rt_decl(g, "lume_bi_http_get", g->i8ptr, p2, 2),
                                        (LLVMValueRef[]){ u, o }, 2, "hg");
        if (!r) ERRV(g, "line %zu: http_get() failed", n->line);
        return val_make(ht, r);
    }

    return (Val){ NULL, NULL };
}
