/* llvm_cg_call_bi_text.inc — libLLVM 后端的字符串、正则、编码与哈希
 *
 *  llvm_cg_call.inc 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 llvm_cg_call.inc, build/llvm_codegen.o 要重建 —— 见
 *  Makefile 的 LLVM_INCS。
 */

static Val lvcg_bi_text(CG *g, Node *n)
{
    const char *bname = n->as.call.callee->as.var.name;
    int argc = n->as.call.argc;
    AT(g);

    /* 本族不管的名字一律返回空 Val; 真正的错误由 ERR_SET 记在 g->err 上。 */
    /* ---- string tools (interpreter parity, builtins_str.c) ----
     * String parameters keep every one of these out of the numeric
     * BUILTINS table (that path coerces its arguments to i64/double), so
     * each gets its own branch, the same shape read_file/env() use. The
     * helpers live in src/rt.c and mirror the interpreter's native_*
     * contracts: ASCII-only case mapping, byte-based split/substr, a
     * 16 MiB result ceiling on replace/join, and str_match's ERE
     * findall -> [{text, index, groups}]. Mirrors the text backend. */
    if (strcmp(bname, "upper") == 0 || strcmp(bname, "lower") == 0 ||
        strcmp(bname, "capitalize") == 0 || strcmp(bname, "trim") == 0) {
        if (argc < 1)
            ERRV(g, "line %zu: %s() needs a string", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_STRING)
            ERRV(g, "line %zu: %s() needs a string", n->line, bname);
        const char *fn = strcmp(bname, "upper") == 0 ? "lume_bi_upper"
                       : strcmp(bname, "lower") == 0 ? "lume_bi_lower"
                       : strcmp(bname, "capitalize") == 0
                             ? "lume_bi_capitalize" : "lume_bi_trim";
        LLVMTypeRef p1[1] = { g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p1, 1, 0),
                                        rt_decl(g, fn, g->i8ptr, p1, 1),
                                        (LLVMValueRef[]){ a.v }, 1, "s");
        if (!r) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return val_make(type_prim(TY_STRING), r);
    }

    /* num_str(x) — full-precision round-trip, mirroring the text backend. */
    if (strcmp(bname, "num_str") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: num_str() needs a number", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        const char *fn = NULL;
        LLVMTypeRef at = NULL;
        if (a.v && a.ty && a.ty->kind == TY_INT)        { fn = "lume_bi_num_str_i"; at = g->i64; }
        else if (a.v && a.ty && a.ty->kind == TY_FLOAT) { fn = "lume_bi_num_str_f"; at = g->dbl; }
        if (!fn) ERRV(g, "line %zu: num_str() needs a number", n->line);
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, &at, 1, 0),
                                        rt_decl(g, fn, g->i8ptr, &at, 1),
                                        (LLVMValueRef[]){ a.v }, 1, "ns");
        if (!r) ERRV(g, "line %zu: num_str() failed", n->line);
        return val_make(type_prim(TY_STRING), r);
    }

    /* url_encode(s) / hex_decode(s) / strftime(fmt, ts) — the three string
     * builtins the interpreter has had since 2026-11-28 / 2026-12-12 and
     * this backend never learned: they answered "call to unknown function",
     * so a program that percent-encoded a slug or closed the SigV4 key chain
     * ran interpreted and would not compile. Semantics live in
     * src/rt_04_builtins.inc and mirror the interpreter's native_* copies. */
    if (strcmp(bname, "url_encode") == 0 || strcmp(bname, "hex_decode") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: %s() takes exactly one string", n->line, bname);
        const char *fn = strcmp(bname, "url_encode") == 0 ? "lume_bi_url_encode"
                                                         : "lume_bi_hex_decode";
        char msg[96];
        snprintf(msg, sizeof msg, "%s(): expects 1 argument (string)", bname);
        LLVMValueRef a = cg_crypt_arg(g, n->as.call.args[0], msg);
        LLVMTypeRef p1[1] = { g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p1, 1, 0),
                                        rt_decl(g, fn, g->i8ptr, p1, 1),
                                        (LLVMValueRef[]){ a }, 1, "ue");
        if (!r) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return val_make(type_prim(TY_STRING), r);
    }
    if (strcmp(bname, "strftime") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: strftime() needs a format and a unix timestamp",
                 n->line);
        char msg[96];
        snprintf(msg, sizeof msg, "strftime(): the format must be a string");
        LLVMValueRef fmt = cg_crypt_arg(g, n->as.call.args[0], msg);
        Val ts = cg_expr(g, n->as.call.args[1]);
        if (!ts.v || !ts.ty ||
            (ts.ty->kind != TY_INT && ts.ty->kind != TY_FLOAT))
            ERRV(g, "line %zu: strftime() timestamp must be a number", n->line);
        ts = coerce(g, type_prim(TY_INT), ts, n->line);
        LLVMTypeRef p2[2] = { g->i8ptr, g->i64 };
        LLVMValueRef a2[2] = { fmt, ts.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p2, 2, 0),
                                        rt_decl(g, "lume_bi_strftime", g->i8ptr, p2, 2),
                                        a2, 2, "st");
        if (!r) ERRV(g, "line %zu: strftime() failed", n->line);
        return val_make(type_prim(TY_STRING), r);
    }

    /* Crypt hash/encoding/signature bridges (2026-11-30) — mirrors the text
     * emitter's branch. rt_decl creates each declaration on demand. */
    /* base64_* pass a second i64 = unescaped literal byte length (or -1). */
    if (strcmp(bname, "base64_encode") == 0 ||
        strcmp(bname, "base64_decode") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: %s() takes exactly one string", n->line, bname);
        const char *fn = strcmp(bname, "base64_encode") == 0
                       ? "lume_bi_base64_encode" : "lume_bi_base64_decode";
        char msg[96];
        snprintf(msg, sizeof msg, "%s(): expects 1 argument (string)", bname);
        LLVMValueRef a = cg_crypt_arg(g, n->as.call.args[0], msg);
        LLVMTypeRef p1[1] = { g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p1, 1, 0),
                                        rt_decl(g, fn, g->i8ptr, p1, 1),
                                        (LLVMValueRef[]){ a }, 1, "cr");
        if (!r) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return val_make(type_prim(TY_STRING), r);
    }
    if (strcmp(bname, "sha256") == 0 ||
        strcmp(bname, "crypt_sha512") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: %s() takes exactly one string", n->line, bname);
        const char *fn = strcmp(bname, "sha256") == 0 ? "lume_bi_sha256"
                                                     : "lume_bi_crypt_sha512";
        char msg[96];
        snprintf(msg, sizeof msg, "%s(): expects 1 argument (string)", bname);
        LLVMValueRef a = cg_crypt_arg(g, n->as.call.args[0], msg);
        LLVMValueRef r;
        if (strcmp(bname, "sha256") == 0) {
            LLVMTypeRef p1[1] = { g->i8ptr };
            r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p1, 1, 0),
                               rt_decl(g, fn, g->i8ptr, p1, 1),
                               (LLVMValueRef[]){ a }, 1, "cr");
        } else {
            LLVMTypeRef p1[1] = { g->i8ptr };
            r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p1, 1, 0),
                               rt_decl(g, fn, g->i8ptr, p1, 1),
                               (LLVMValueRef[]){ a }, 1, "cr");
        }
        if (!r) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return val_make(type_prim(TY_STRING), r);
    }
    if (strcmp(bname, "hmac_sha256") == 0 ||
        strcmp(bname, "ed25519_sign") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes exactly two strings", n->line, bname);
        const char *fn = strcmp(bname, "hmac_sha256") == 0
                       ? "lume_bi_hmac_sha256" : "lume_bi_ed25519_sign";
        char msg[96];
        snprintf(msg, sizeof msg, "%s(): expects 2 arguments (string, string)", bname);
        LLVMValueRef a = cg_crypt_arg(g, n->as.call.args[0], msg);
        LLVMValueRef b = cg_crypt_arg(g, n->as.call.args[1], msg);
        LLVMTypeRef p2[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p2, 2, 0),
                                        rt_decl(g, fn, g->i8ptr, p2, 2),
                                        (LLVMValueRef[]){ a, b }, 2, "cr");
        if (!r) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return val_make(type_prim(TY_STRING), r);
    }
    if (strcmp(bname, "ed25519_pubkey") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: ed25519_pubkey() takes one string", n->line);
        LLVMValueRef a = cg_crypt_arg(g, n->as.call.args[0],
                                      "ed25519_pubkey(): expects 1 argument (string)");
        LLVMTypeRef p1[1] = { g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p1, 1, 0),
                                        rt_decl(g, "lume_bi_ed25519_pubkey", g->i8ptr, p1, 1),
                                        (LLVMValueRef[]){ a }, 1, "ep");
        if (!r) ERRV(g, "line %zu: ed25519_pubkey() failed", n->line);
        return val_make(type_prim(TY_STRING), r);
    }
    if (strcmp(bname, "ed25519_verify") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: ed25519_verify() takes three strings", n->line);
        LLVMValueRef a = cg_crypt_arg(g, n->as.call.args[0],
                                      "ed25519_verify(): expects 3 arguments");
        LLVMValueRef b = cg_crypt_arg(g, n->as.call.args[1],
                                      "ed25519_verify(): expects 3 arguments");
        LLVMValueRef c = cg_crypt_arg(g, n->as.call.args[2],
                                      "ed25519_verify(): expects 3 arguments");
        LLVMTypeRef p3[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
        LLVMValueRef iv = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, p3, 3, 0),
                                         rt_decl(g, "lume_bi_ed25519_verify", g->i64, p3, 3),
                                         (LLVMValueRef[]){ a, b, c }, 3, "ev");
        if (!iv) ERRV(g, "line %zu: ed25519_verify() failed", n->line);
        LLVMValueRef bv = LLVMBuildTrunc(g->ab, iv, g->i1, "evb");
        return val_make(type_prim(TY_BOOL), bv);
    }
    if (strcmp(bname, "ed25519_keypair") == 0) {
        if (argc != 0)
            ERRV(g, "line %zu: ed25519_keypair() takes no arguments", n->line);
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, NULL, 0, 0),
                                        rt_decl(g, "lume_bi_ed25519_keypair", g->i8ptr, NULL, 0),
                                        NULL, 0, "kp");
        if (!r) ERRV(g, "line %zu: ed25519_keypair() failed", n->line);
        return val_make(type_anon_struct(), r);
    }

    /* P3 password verification (2026-11-04) — mirrors the text emitter's
     * branch and src/rt.c's helpers. rt_decl creates the i64(i8*, i8*)
     * declaration on demand, so no declare table entry is needed here. */
    if (strcmp(bname, "const_time_eq") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: const_time_eq() takes exactly two strings", n->line);
        LLVMValueRef sa = cg_crypt_arg(g, n->as.call.args[0],
            "const_time_eq(): expects 2 arguments (string, string)");
        LLVMValueRef sb = cg_crypt_arg(g, n->as.call.args[1],
            "const_time_eq(): expects 2 arguments (string, string)");
        LLVMTypeRef p2[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef iv = LLVMBuildCall2(g->ab,
                                         LLVMFunctionType(g->i64, p2, 2, 0),
                                         rt_decl(g, "lume_bi_const_time_eq", g->i64, p2, 2),
                                         (LLVMValueRef[]){ sa, sb }, 2, "cv");
        if (!iv) ERRV(g, "line %zu: const_time_eq() failed", n->line);
        LLVMValueRef bv = LLVMBuildTrunc(g->ab, iv, g->i1, "cvb");
        return val_make(type_prim(TY_BOOL), bv);
    }
    if (strcmp(bname, "crypt_verify") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: crypt_verify() takes exactly two strings", n->line);
        char msg[96];
        snprintf(msg, sizeof msg, "%s(): expects 2 arguments (string, string)", bname);
        LLVMValueRef sa = cg_crypt_arg(g, n->as.call.args[0], msg);
        LLVMValueRef sb = cg_crypt_arg(g, n->as.call.args[1], msg);
        LLVMTypeRef p2[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef iv = LLVMBuildCall2(g->ab,
                                         LLVMFunctionType(g->i64, p2, 2, 0),
                                         rt_decl(g, "lume_bi_crypt_verify", g->i64, p2, 2),
                                         (LLVMValueRef[]){ sa, sb }, 2, "cv");
        if (!iv) ERRV(g, "line %zu: crypt_verify() failed", n->line);
        LLVMValueRef bv = LLVMBuildTrunc(g->ab, iv, g->i1, "cvb");
        return val_make(type_prim(TY_BOOL), bv);
    }

    if (strcmp(bname, "contains") == 0) {
        if (argc < 2)
            ERRV(g, "line %zu: contains() needs (s, sub)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_STRING || b.ty->kind != TY_STRING)
            ERRV(g, "line %zu: contains() needs two strings", n->line);
        LLVMTypeRef p2[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef iv = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, p2, 2, 0),
                                         rt_decl(g, "lume_bi_contains", g->i64, p2, 2),
                                         (LLVMValueRef[]){ a.v, b.v }, 2, "c");
        if (!iv) ERRV(g, "line %zu: contains() failed", n->line);
        LLVMValueRef bv = LLVMBuildTrunc(g->ab, iv, g->i1, "cb");
        return val_make(type_prim(TY_BOOL), bv);
    }

    if (strcmp(bname, "split") == 0) {
        if (argc < 2)
            ERRV(g, "line %zu: split() needs (s, sep)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_STRING || b.ty->kind != TY_STRING)
            ERRV(g, "line %zu: split() needs two strings", n->line);
        LLVMTypeRef p2[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p2, 2, 0),
                                        rt_decl(g, "lume_bi_split", g->i8ptr, p2, 2),
                                        (LLVMValueRef[]){ a.v, b.v }, 2, "sp");
        if (!r) ERRV(g, "line %zu: split() failed", n->line);
        return val_make(list_type(), r);
    }

    if (strcmp(bname, "join") == 0) {
        if (argc < 2)
            ERRV(g, "line %zu: join() needs (list, sep)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_LIST || b.ty->kind != TY_STRING)
            ERRV(g, "line %zu: join() needs a list and a string", n->line);
        LLVMTypeRef p2[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p2, 2, 0),
                                        rt_decl(g, "lume_bi_join", g->i8ptr, p2, 2),
                                        (LLVMValueRef[]){ a.v, b.v }, 2, "jn");
        if (!r) ERRV(g, "line %zu: join() failed", n->line);
        return val_make(type_prim(TY_STRING), r);
    }

    if (strcmp(bname, "replace") == 0) {
        if (argc < 3)
            ERRV(g, "line %zu: replace() needs (s, from, to)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        Val c = cg_expr(g, n->as.call.args[2]);
        if (!a.v || !b.v || !c.v || !a.ty || !b.ty || !c.ty ||
            a.ty->kind != TY_STRING || b.ty->kind != TY_STRING ||
            c.ty->kind != TY_STRING)
            ERRV(g, "line %zu: replace() needs three strings", n->line);
        LLVMTypeRef p3[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p3, 3, 0),
                                        rt_decl(g, "lume_bi_replace", g->i8ptr, p3, 3),
                                        (LLVMValueRef[]){ a.v, b.v, c.v }, 3, "rp");
        if (!r) ERRV(g, "line %zu: replace() failed", n->line);
        return val_make(type_prim(TY_STRING), r);
    }

    if (strcmp(bname, "len_chars") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: len_chars() needs (s)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_STRING)
            ERRV(g, "line %zu: len_chars() needs a string", n->line);
        LLVMTypeRef p1[1] = { g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->dbl, p1, 1, 0),
                                        rt_decl(g, "lume_bi_len_chars", g->dbl, p1, 1),
                                        (LLVMValueRef[]){ a.v }, 1, "lch");
        if (!r) ERRV(g, "line %zu: len_chars() failed", n->line);
        return val_make(type_prim(TY_FLOAT), r);
    }
    if (strcmp(bname, "substr_chars") == 0) {
        if (argc < 2 || argc > 3)
            ERRV(g, "line %zu: substr_chars() needs (s, start[, len])", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        Val c = argc == 3 ? cg_expr(g, n->as.call.args[2])
                          : (Val){ NULL, NULL };
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_STRING || b.ty->kind != TY_INT ||
            (argc == 3 && (!c.v || !c.ty || c.ty->kind != TY_INT)))
            ERRV(g, "line %zu: substr_chars() needs a string and integer bounds", n->line);
        LLVMTypeRef p3[3] = { g->i8ptr, g->i64, g->i64 };
        LLVMValueRef cv = argc == 3 ? c.v : LLVMConstInt(g->i64, -1, 1);
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p3, 3, 0),
                                        rt_decl(g, "lume_bi_substr_chars", g->i8ptr, p3, 3),
                                        (LLVMValueRef[]){ a.v, b.v, cv }, 3, "sch");
        if (!r) ERRV(g, "line %zu: substr_chars() failed", n->line);
        return val_make(type_prim(TY_STRING), r);
    }
    if (strcmp(bname, "substr") == 0) {
        if (argc < 2 || argc > 3)
            ERRV(g, "line %zu: substr() needs (s, start[, len])", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        Val c = argc == 3 ? cg_expr(g, n->as.call.args[2])
                          : (Val){ NULL, NULL };
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_STRING || b.ty->kind != TY_INT ||
            (argc == 3 && (!c.v || !c.ty || c.ty->kind != TY_INT)))
            ERRV(g, "line %zu: substr() needs a string and integer bounds", n->line);
        LLVMTypeRef p3[3] = { g->i8ptr, g->i64, g->i64 };
        LLVMValueRef cv = argc == 3 ? c.v : LLVMConstInt(g->i64, -1, 1);
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p3, 3, 0),
                                        rt_decl(g, "lume_bi_substr", g->i8ptr, p3, 3),
                                        (LLVMValueRef[]){ a.v, b.v, cv }, 3, "sub");
        if (!r) ERRV(g, "line %zu: substr() failed", n->line);
        return val_make(type_prim(TY_STRING), r);
    }

    if (strcmp(bname, "fmt_cents") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: fmt_cents() needs (cents, decimals)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_INT || b.ty->kind != TY_INT)
            ERRV(g, "line %zu: fmt_cents() needs two ints", n->line);
        /* P20-1 (2026-12-05): integer cents -> fixed-decimal string; kept
         * in step with the text emitter's cg_builtin branch. */
        LLVMTypeRef p2[2] = { g->i64, g->i64 };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p2, 2, 0),
                                        rt_decl(g, "lume_bi_fmt_cents", g->i8ptr, p2, 2),
                                        (LLVMValueRef[]){ a.v, b.v }, 2, "fc");
        if (!r) ERRV(g, "line %zu: fmt_cents() failed", n->line);
        return val_make(type_prim(TY_STRING), r);
    }

    if (strcmp(bname, "str_match") == 0 || strcmp(bname, "regex") == 0) {
        if (argc < 2)
            ERRV(g, "line %zu: %s() needs (pattern, text)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_STRING || b.ty->kind != TY_STRING)
            ERRV(g, "line %zu: %s() needs two strings", n->line, bname);
        LLVMTypeRef p2[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p2, 2, 0),
                                        rt_decl(g, "lume_bi_str_match", g->i8ptr, p2, 2),
                                        (LLVMValueRef[]){ a.v, b.v }, 2, "sm");
        if (!r) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return val_make(list_type(), r);
    }

    /* multipart(body, content_type): RFC 7578 -> list of part maps.
     * Kept in step with the text emitter's cg_builtin branch. */
    if (strcmp(bname, "multipart") == 0) {
        if (argc < 2)
            ERRV(g, "line %zu: multipart() needs (body, content_type)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_STRING || b.ty->kind != TY_STRING)
            ERRV(g, "line %zu: multipart() needs two strings", n->line);
        LLVMTypeRef p2[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p2, 2, 0),
                                        rt_decl(g, "lume_bi_multipart", g->i8ptr, p2, 2),
                                        (LLVMValueRef[]){ a.v, b.v }, 2, "mp");
        if (!r) ERRV(g, "line %zu: multipart() failed", n->line);
        return val_make(list_type(), r);
    }

    if (strcmp(bname, "exp") == 0 || strcmp(bname, "log") == 0 ||
        strcmp(bname, "ln") == 0) {
        if (argc < 1)
            ERRV(g, "line %zu: %s() needs a number", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty ||
            (a.ty->kind != TY_INT && a.ty->kind != TY_FLOAT))
            ERRV(g, "line %zu: %s() needs a number", n->line, bname);
        a = coerce(g, type_prim(TY_FLOAT), a, n->line);
        if (!a.v) ERRV(g, "line %zu: %s() failed to lower", n->line, bname);
        const char *fn = strcmp(bname, "exp") == 0 ? "lume_bi_exp"
                                                   : "lume_bi_log";
        LLVMTypeRef p1[1] = { g->dbl };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->dbl, p1, 1, 0),
                                        rt_decl(g, fn, g->dbl, p1, 1),
                                        (LLVMValueRef[]){ a.v }, 1, "e");
        if (!r) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return val_make(type_prim(TY_FLOAT), r);
    }

    /* Statistical CDFs / special functions: normcdf/erf/gamma/lgamma take
     * one double; igamma/tdist_cdf/chisq_cdf take two; ibeta takes three.
     * Same helpers the interpreter uses (rt.c lume_bi_*); kept in step with
     * codegen_call.c's Bi table and the inference lists in codegen_scan.c /
     * llvm_cg_scan.inc. */
    {
        static const struct {
            const char *name;
            const char *fn;
            int arity;
        } stats[] = {
            {"normcdf", "lume_bi_normcdf", 1},
            {"erf",     "lume_bi_erf",     1},
            {"gamma",   "lume_bi_gamma",   1},
            {"lgamma",  "lume_bi_lgamma",  1},
            {"igamma",  "lume_bi_igamma",  2},
            {"ibeta",   "lume_bi_ibeta",   3},
            {"tdist_cdf", "lume_bi_tdist_cdf", 2},
            {"chisq_cdf", "lume_bi_chisq_cdf", 2},
            {"z_pvalue",  "lume_bi_z_pvalue",  1},
            {"ttest_p",   "lume_bi_ttest_p",   2},
            {"chisq_p",   "lume_bi_chisq_p",   2},
            {"f_pvalue",  "lume_bi_f_pvalue",  3},
        };
        for (size_t i = 0; i < sizeof(stats) / sizeof(stats[0]); i++) {
            if (strcmp(bname, stats[i].name) == 0) {
                int na = stats[i].arity;
                if (argc != na)
                    ERRV(g, "line %zu: %s() needs %d argument(s)", n->line, bname, na);
                LLVMValueRef av[3];
                LLVMTypeRef pt[3];
                for (int k = 0; k < na; k++) {
                    Val a = cg_expr(g, n->as.call.args[k]);
                    if (!a.v || !a.ty ||
                        (a.ty->kind != TY_INT && a.ty->kind != TY_FLOAT))
                        ERRV(g, "line %zu: %s() needs a number", n->line, bname);
                    a = coerce(g, type_prim(TY_FLOAT), a, n->line);
                    if (!a.v)
                        ERRV(g, "line %zu: %s() failed to lower", n->line, bname);
                    av[k] = a.v;
                    pt[k] = g->dbl;
                }
                LLVMValueRef r = LLVMBuildCall2(g->ab,
                    LLVMFunctionType(g->dbl, pt, na, 0),
                    rt_decl(g, stats[i].fn, g->dbl, pt, na),
                    av, na, "s");
                if (!r) ERRV(g, "line %zu: %s() failed", n->line, bname);
                return val_make(type_prim(TY_FLOAT), r);
            }
        }
    }

    /* bool(x) — value_truthy by static type. An any value dispatches on its
     * runtime tag (lume_bi_bool_slot); bool(m, "k"[, d]) is the same
     * accessor desugar the casts take — the interpreter checks
     * value_from_map first (native_bool, builtins.c) and answers the
     * truthiness of the found value, or of the default when the key is
     * absent. A named struct is boxed first. */
    if (strcmp(bname, "bool") == 0) {
        if (argc < 1)
            ERRV(g, "line %zu: bool() needs an argument", n->line);
        Type *a0t = infer_node_type(g, n->as.call.args[0]);
        Type *a1t = argc >= 2 ? infer_node_type(g, n->as.call.args[1]) : NULL;
        int accessor = argc >= 2 && a0t && a1t && a1t->kind == TY_STRING &&
                        (a0t->kind == TY_STRUCT || a0t->kind == TY_ANY);
        if (accessor) {
            return emit_acc_call(g, n->as.call.args[0], n->as.call.args[1],
                                 argc == 3 ? n->as.call.args[2] : NULL,
                                 false, false, true, a0t->kind == TY_ANY,
                                 n->line);
        }
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v)
            ERRV(g, "line %zu: bool() failed to lower", n->line);
        if (a.ty && a.ty->kind == TY_BOOL) return a;
        if (a.ty && a.ty->kind == TY_NULL)
            return val_make(type_prim(TY_BOOL), LLVMConstInt(g->i1, 0, 0));
        const char *fn = NULL;
        LLVMTypeRef pt = NULL;
        switch (a.ty ? a.ty->kind : TY_ANY) {
        case TY_INT:    fn = "lume_bi_bool_i";    pt = g->i64;    break;
        case TY_FLOAT:  fn = "lume_bi_bool_f";    pt = g->dbl;    break;
        case TY_STRING: fn = "lume_bi_bool_s";    pt = g->i8ptr;  break;
        case TY_LIST:   fn = "lume_bi_bool_obj";  pt = g->i8ptr;  break;
        case TY_STRUCT: fn = "lume_bi_bool_obj";  pt = g->i8ptr;  break;
        case TY_ANY:    fn = "lume_bi_bool_slot"; pt = g->i8ptr;  break;
        default:
            ERRV(g, "line %zu: bool() cannot convert this value", n->line);
        }
        if (a.ty && a.ty->name) {
            struct_addr(g, &a);
            Val m = emit_struct_to_map(g, a.v, a.ty);
            if (!m.v)
                ERRV(g, "line %zu: bool() cannot convert struct '%s'",
                     n->line, a.ty->name);
            a.v = m.v;
            a.ty = m.ty;
        }
        LLVMTypeRef p1[1] = { pt };
        LLVMValueRef iv = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, p1, 1, 0),
                                         rt_decl(g, fn, g->i64, p1, 1),
                                         (LLVMValueRef[]){ a.v }, 1, "b");
        if (!iv) ERRV(g, "line %zu: bool() failed", n->line);
        LLVMValueRef bv = LLVMBuildTrunc(g->ab, iv, g->i1, "bb");
        return val_make(type_prim(TY_BOOL), bv);
    }

    return (Val){ NULL, NULL };
}
