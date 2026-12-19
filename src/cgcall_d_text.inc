/* cgcall_d_text.inc — strings, crypto and the numeric shims
 *
 *  codegen_call.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_call.c, build/codegen_call.o 要重建 —— 见
 *  Makefile 的 CG_CALL_INCS。
 */

static Val cg_bi_text(CG *g, Node *n)
{
    /* 以下分支逐字取自原 cg_builtin 的 if 链; 各族名字不相交。 */
    const char *bname = n->as.call.callee->as.var.name;
    int argc = n->as.call.argc;

    /* ---- string tools (interpreter parity, builtins_str.c) ----
     * String parameters keep every one of these out of the numeric
     * BUILTINS table (that path coerces its arguments to i64/double), so
     * each gets its own branch, the same shape read_file/env() use. The
     * helpers live in src/rt.c and mirror the interpreter's native_*
     * contracts: ASCII-only case mapping, byte-based split/substr, a
     * 16 MiB result ceiling on replace/join, and str_match's ERE
     * findall -> [{text, index, groups}]. */
    if (strcmp(bname, "upper") == 0 || strcmp(bname, "lower") == 0 ||
        strcmp(bname, "capitalize") == 0 || strcmp(bname, "trim") == 0) {
        if (argc < 1)
            ERRV(g, "line %zu: %s() needs a string", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_STRING) {
            free(a.v);
            ERRV(g, "line %zu: %s() needs a string", n->line, bname);
        }
        const char *fn = strcmp(bname, "upper") == 0 ? "lume_bi_upper"
                       : strcmp(bname, "lower") == 0 ? "lume_bi_lower"
                       : strcmp(bname, "capitalize") == 0
                             ? "lume_bi_capitalize" : "lume_bi_trim";
        Val r = val_take(type_prim(TY_STRING),
                         emit_instrf(g, type_prim(TY_STRING),
                                     "call i8* @%s(i8* %s)", fn, a.v));
        free(a.v);
        if (!r.v) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return r;
    }
    /* num_str(x) — full-precision round-trip. Dispatched on the argument's
     * static type (the interpreter dispatches on the runtime one), and on
     * anything else refused the way the interpreter refuses it. */
    if (strcmp(bname, "num_str") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: num_str() needs a number", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        const char *fn = NULL;
        if (a.v && a.ty && a.ty->kind == TY_INT)        fn = "lume_bi_num_str_i";
        else if (a.v && a.ty && a.ty->kind == TY_FLOAT) fn = "lume_bi_num_str_f";
        if (!fn) {
            free(a.v);
            ERRV(g, "line %zu: num_str() needs a number", n->line);
        }
        const char *aty = a.ty->kind == TY_FLOAT ? "double" : "i64";
        char *r = emit_instrf(g, type_prim(TY_STRING),
                              "call i8* @%s(%s %s)", fn, aty, a.v);
        free(a.v);
        if (!r) ERRV(g, "line %zu: num_str() failed", n->line);
        return val_take(type_prim(TY_STRING), r);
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
        char *a = cg_crypt_arg(g, n->as.call.args[0], msg);
        char *r = emit_instrf(g, type_prim(TY_STRING),
                              "call i8* @%s(i8* %s)", fn, a);
        free(a);
        if (!r) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return val_take(type_prim(TY_STRING), r);
    }
    if (strcmp(bname, "strftime") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: strftime() needs a format and a unix timestamp",
                 n->line);
        char msg[96];
        snprintf(msg, sizeof msg, "strftime(): the format must be a string");
        char *fmt = cg_crypt_arg(g, n->as.call.args[0], msg);
        Val ts = cg_expr(g, n->as.call.args[1]);
        if (!ts.v || !ts.ty ||
            (ts.ty->kind != TY_INT && ts.ty->kind != TY_FLOAT)) {
            free(fmt); free(ts.v);
            ERRV(g, "line %zu: strftime() timestamp must be a number", n->line);
        }
        ts = coerce(g, type_prim(TY_INT), ts, n->line);
        char *r = emit_instrf(g, type_prim(TY_STRING),
                              "call i8* @lume_bi_strftime(i8* %s, i64 %s)",
                              fmt, ts.v);
        free(fmt); free(ts.v);
        if (!r) ERRV(g, "line %zu: strftime() failed", n->line);
        return val_take(type_prim(TY_STRING), r);
    }
    /* Crypt hash/encoding/signature bridges (2026-11-30). Pure-C cores in
     * src/compat; rt.c section 18 wraps them. string→string family calls one
     * of five unary/binary bridges, ed25519_verify returns bool (trunc i64),
     * ed25519_keypair returns a {sk,pk} map, crypt_sha512 always errors
     * (crypt(3) $6$ not linked in lume-core — the test accepts that verdict).
     * Wrong-typed args go through cg_crypt_arg so try() captures them at
     * runtime, matching the interpreter. */
    /* base64_* carry a second i64 = unescaped literal byte length (or -1 for
     * non-literals), so embedded NULs such as "a\0b" encode to "YQBi" rather
     * than stopping at the first NUL via strlen(). */
    if (strcmp(bname, "base64_encode") == 0 ||
        strcmp(bname, "base64_decode") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: %s() takes exactly one string", n->line, bname);
        const char *fn = strcmp(bname, "base64_encode") == 0
                       ? "lume_bi_base64_encode" : "lume_bi_base64_decode";
        char msg[96];
        snprintf(msg, sizeof msg, "%s(): expects 1 argument (string)", bname);
        char *a = cg_crypt_arg(g, n->as.call.args[0], msg);
        char *r = emit_instrf(g, type_prim(TY_STRING),
                              "call i8* @%s(i8* %s)", fn, a);
        free(a);
        if (!r) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return val_take(type_prim(TY_STRING), r);
    }
    if (strcmp(bname, "sha256") == 0 ||
        strcmp(bname, "crypt_sha512") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: %s() takes exactly one string", n->line, bname);
        const char *fn = strcmp(bname, "sha256") == 0 ? "lume_bi_sha256"
                                                     : "lume_bi_crypt_sha512";
        char msg[96];
        snprintf(msg, sizeof msg, "%s(): expects 1 argument (string)", bname);
        char *a = cg_crypt_arg(g, n->as.call.args[0], msg);
        char *r;
        if (strcmp(bname, "sha256") == 0) {
            r = emit_instrf(g, type_prim(TY_STRING),
                            "call i8* @%s(i8* %s)", fn, a);
        } else {
            r = emit_instrf(g, type_prim(TY_STRING),
                            "call i8* @%s(i8* %s)", fn, a);
        }
        free(a);
        if (!r) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return val_take(type_prim(TY_STRING), r);
    }
    if (strcmp(bname, "hmac_sha256") == 0 ||
        strcmp(bname, "ed25519_sign") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes exactly two strings", n->line, bname);
        const char *fn = strcmp(bname, "hmac_sha256") == 0
                       ? "lume_bi_hmac_sha256" : "lume_bi_ed25519_sign";
        char msg[96];
        snprintf(msg, sizeof msg, "%s(): expects 2 arguments (string, string)", bname);
        char *a = cg_crypt_arg(g, n->as.call.args[0], msg);
        char *b = cg_crypt_arg(g, n->as.call.args[1], msg);
        char *r = emit_instrf(g, type_prim(TY_STRING),
                              "call i8* @%s(i8* %s, i8* %s)", fn, a, b);
        free(a); free(b);
        if (!r) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return val_take(type_prim(TY_STRING), r);
    }
    if (strcmp(bname, "ed25519_pubkey") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: ed25519_pubkey() takes one string", n->line);
        char *a = cg_crypt_arg(g, n->as.call.args[0],
                               "ed25519_pubkey(): expects 1 argument (string)");
        char *r = emit_instrf(g, type_prim(TY_STRING),
                              "call i8* @lume_bi_ed25519_pubkey(i8* %s)", a);
        free(a);
        if (!r) ERRV(g, "line %zu: ed25519_pubkey() failed", n->line);
        return val_take(type_prim(TY_STRING), r);
    }
    if (strcmp(bname, "ed25519_verify") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: ed25519_verify() takes three strings", n->line);
        char *a = cg_crypt_arg(g, n->as.call.args[0],
                               "ed25519_verify(): expects 3 arguments");
        char *b = cg_crypt_arg(g, n->as.call.args[1],
                               "ed25519_verify(): expects 3 arguments");
        char *c = cg_crypt_arg(g, n->as.call.args[2],
                               "ed25519_verify(): expects 3 arguments");
        char *iv = emit_instrf(g, type_prim(TY_INT),
                               "call i64 @lume_bi_ed25519_verify(i8* %s, i8* %s, i8* %s)",
                               a, b, c);
        free(a); free(b); free(c);
        if (!iv) ERRV(g, "line %zu: ed25519_verify() failed", n->line);
        char *bv = emit_instrf(g, type_prim(TY_BOOL), "trunc i64 %s to i1", iv);
        free(iv);
        if (!bv) ERRV(g, "line %zu: ed25519_verify() failed", n->line);
        return val_take(type_prim(TY_BOOL), bv);
    }
    if (strcmp(bname, "ed25519_keypair") == 0) {
        if (argc != 0)
            ERRV(g, "line %zu: ed25519_keypair() takes no arguments", n->line);
        char *r = emit_instrf(g, type_anon_struct(),
                              "call i8* @lume_bi_ed25519_keypair()");
        if (!r) ERRV(g, "line %zu: ed25519_keypair() failed", n->line);
        return val_take(type_anon_struct(), r);
    }
    /* crypt_verify(hash, pw) / const_time_eq(a, b) — P3 password
     * verification (2026-11-04). The helpers in src/rt.c mirror
     * builtins_crypt.c's VM twins; crypt_verify() reports an unsupported
     * hash family ($2*) through lume_error_set, which try() turns into the
     * same { ok: null, err: ... } map the interpreter produces. */
    if (strcmp(bname, "const_time_eq") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: const_time_eq() takes exactly two strings", n->line);
        char *sa = cg_crypt_arg(g, n->as.call.args[0],
                                "const_time_eq(): expects 2 arguments (string, string)");
        char *sb = cg_crypt_arg(g, n->as.call.args[1],
                                "const_time_eq(): expects 2 arguments (string, string)");
        char *iv = emit_instrf(g, type_prim(TY_INT),
                               "call i64 @lume_bi_const_time_eq(i8* %s, i8* %s)",
                               sa, sb);
        free(sa); free(sb);
        if (!iv) ERRV(g, "line %zu: const_time_eq() failed", n->line);
        char *bv = emit_instrf(g, type_prim(TY_BOOL), "trunc i64 %s to i1", iv);
        free(iv);
        if (!bv) ERRV(g, "line %zu: const_time_eq() failed", n->line);
        return val_take(type_prim(TY_BOOL), bv);
    }
    if (strcmp(bname, "crypt_verify") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: crypt_verify() takes exactly two strings", n->line);
        /* Wrong-typed args must report at runtime (try captures), matching
         * the interpreter — test-crypt.lume pins this at line 69. */
        char msg[96];
        snprintf(msg, sizeof msg, "%s(): expects 2 arguments (string, string)", bname);
        char *sa = cg_crypt_arg(g, n->as.call.args[0], msg);
        char *sb = cg_crypt_arg(g, n->as.call.args[1], msg);
        char *iv = emit_instrf(g, type_prim(TY_INT),
                               "call i64 @lume_bi_crypt_verify(i8* %s, i8* %s)", sa, sb);
        free(sa); free(sb);
        if (!iv) ERRV(g, "line %zu: %s() failed", n->line, bname);
        char *bv = emit_instrf(g, type_prim(TY_BOOL), "trunc i64 %s to i1", iv);
        free(iv);
        if (!bv) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return val_take(type_prim(TY_BOOL), bv);
    }
    if (strcmp(bname, "contains") == 0) {
        if (argc < 2)
            ERRV(g, "line %zu: contains() needs (s, sub)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_STRING || b.ty->kind != TY_STRING) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: contains() needs two strings", n->line);
        }
        char *iv = emit_instrf(g, type_prim(TY_INT),
                               "call i64 @lume_bi_contains(i8* %s, i8* %s)",
                               a.v, b.v);
        free(a.v); free(b.v);
        if (!iv) ERRV(g, "line %zu: contains() failed", n->line);
        char *bv = emit_instrf(g, type_prim(TY_BOOL), "trunc i64 %s to i1", iv);
        free(iv);
        if (!bv) ERRV(g, "line %zu: contains() failed", n->line);
        return val_take(type_prim(TY_BOOL), bv);
    }
    if (strcmp(bname, "split") == 0) {
        if (argc < 2)
            ERRV(g, "line %zu: split() needs (s, sep)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_STRING || b.ty->kind != TY_STRING) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: split() needs two strings", n->line);
        }
        /* The result is a list of strings: typing the element kind keeps
         * `for s in split(...)` readable through lume_list_at_s. */
        Val r = val_take(type_list(type_prim(TY_STRING)),
                         emit_instrf(g, type_list(type_prim(TY_STRING)),
                                     "call i8* @lume_bi_split(i8* %s, i8* %s)",
                                     a.v, b.v));
        free(a.v); free(b.v);
        if (!r.v) ERRV(g, "line %zu: split() failed", n->line);
        return r;
    }
    if (strcmp(bname, "join") == 0) {
        if (argc < 2)
            ERRV(g, "line %zu: join() needs (list, sep)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_LIST || b.ty->kind != TY_STRING) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: join() needs a list and a string", n->line);
        }
        Val r = val_take(type_prim(TY_STRING),
                         emit_instrf(g, type_prim(TY_STRING),
                                     "call i8* @lume_bi_join(i8* %s, i8* %s)",
                                     a.v, b.v));
        free(a.v); free(b.v);
        if (!r.v) ERRV(g, "line %zu: join() failed", n->line);
        return r;
    }
    if (strcmp(bname, "replace") == 0) {
        if (argc < 3)
            ERRV(g, "line %zu: replace() needs (s, from, to)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        Val c = cg_expr(g, n->as.call.args[2]);
        if (!a.v || !b.v || !c.v || !a.ty || !b.ty || !c.ty ||
            a.ty->kind != TY_STRING || b.ty->kind != TY_STRING ||
            c.ty->kind != TY_STRING) {
            free(a.v); free(b.v); free(c.v);
            ERRV(g, "line %zu: replace() needs three strings", n->line);
        }
        Val r = val_take(type_prim(TY_STRING),
                         emit_instrf(g, type_prim(TY_STRING),
                                     "call i8* @lume_bi_replace(i8* %s, i8* %s, i8* %s)",
                                     a.v, b.v, c.v));
        free(a.v); free(b.v); free(c.v);
        if (!r.v) ERRV(g, "line %zu: replace() failed", n->line);
        return r;
    }
    if (strcmp(bname, "len_chars") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: len_chars() needs (s)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_STRING) {
            free(a.v);
            ERRV(g, "line %zu: len_chars() needs a string", n->line);
        }
        Val r = val_take(type_prim(TY_FLOAT),
                         emit_instrf(g, type_prim(TY_FLOAT),
                                     "call double @lume_bi_len_chars(i8* %s)", a.v));
        free(a.v);
        if (!r.v) ERRV(g, "line %zu: len_chars() failed", n->line);
        return r;
    }
    if (strcmp(bname, "substr_chars") == 0) {
        if (argc < 2 || argc > 3)
            ERRV(g, "line %zu: substr_chars() needs (s, start[, len])", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        Val c = argc == 3 ? cg_expr(g, n->as.call.args[2])
                          : (Val){ NULL, NULL, 0 };
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_STRING || b.ty->kind != TY_INT ||
            (argc == 3 && (!c.v || !c.ty || c.ty->kind != TY_INT))) {
            free(a.v); free(b.v); free(c.v);
            ERRV(g, "line %zu: substr_chars() needs a string and integer bounds",
                 n->line);
        }
        /* Same -1 spelling as substr(): the helper reads it as "to the end". */
        Val r = val_take(type_prim(TY_STRING),
                         emit_instrf(g, type_prim(TY_STRING),
                                     "call i8* @lume_bi_substr_chars(i8* %s, i64 %s, i64 %s)",
                                     a.v, b.v, argc == 3 ? c.v : "-1"));
        free(a.v); free(b.v); free(c.v);
        if (!r.v) ERRV(g, "line %zu: substr_chars() failed", n->line);
        return r;
    }
    if (strcmp(bname, "substr") == 0) {
        if (argc < 2 || argc > 3)
            ERRV(g, "line %zu: substr() needs (s, start[, len])", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        Val c = argc == 3 ? cg_expr(g, n->as.call.args[2])
                          : (Val){ NULL, NULL, 0 };
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_STRING || b.ty->kind != TY_INT ||
            (argc == 3 && (!c.v || !c.ty || c.ty->kind != TY_INT))) {
            free(a.v); free(b.v); free(c.v);
            ERRV(g, "line %zu: substr() needs a string and integer bounds",
                 n->line);
        }
        /* The two-argument form spells len as -1, which the helper reads
         * as "to the end of the string" — the interpreter's default. */
        Val r = val_take(type_prim(TY_STRING),
                         emit_instrf(g, type_prim(TY_STRING),
                                     "call i8* @lume_bi_substr(i8* %s, i64 %s, i64 %s)",
                                     a.v, b.v, argc == 3 ? c.v : "-1"));
        free(a.v); free(b.v); free(c.v);
        if (!r.v) ERRV(g, "line %zu: substr() failed", n->line);
        return r;
    }
    if (strcmp(bname, "fmt_cents") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: fmt_cents() needs (cents, decimals)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_INT || b.ty->kind != TY_INT) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: fmt_cents() needs two ints", n->line);
        }
        /* P20-1 (2026-12-05): integer cents -> fixed-decimal string, no
         * float in the money path. rt.c owns the C core; the interpreter's
         * native_fmt_cents mirrors it byte-for-byte. */
        Val r = val_take(type_prim(TY_STRING),
                         emit_instrf(g, type_prim(TY_STRING),
                                     "call i8* @lume_bi_fmt_cents(i64 %s, i64 %s)",
                                     a.v, b.v));
        free(a.v); free(b.v);
        if (!r.v) ERRV(g, "line %zu: fmt_cents() failed", n->line);
        return r;
    }
    if (strcmp(bname, "str_match") == 0 || strcmp(bname, "regex") == 0) {
        if (argc < 2)
            ERRV(g, "line %zu: %s() needs (pattern, text)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_STRING || b.ty->kind != TY_STRING) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: %s() needs two strings", n->line, bname);
        }
        /* A list of match maps, each {text, index, groups}. */
        Val r = val_take(type_list(type_anon_struct()),
                         emit_instrf(g, type_list(type_anon_struct()),
                                     "call i8* @lume_bi_str_match(i8* %s, i8* %s)",
                                     a.v, b.v));
        free(a.v); free(b.v);
        if (!r.v) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return r;
    }
    /* multipart(body, content_type): RFC 7578 -> list of part maps.
     * Same dynamic row shape as str_match, so it returns list(any) and
     * rides the anon-struct / any-slot reads that str_match finished. */
    if (strcmp(bname, "multipart") == 0) {
        if (argc < 2)
            ERRV(g, "line %zu: multipart() needs (body, content_type)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !b.v || !a.ty || !b.ty ||
            a.ty->kind != TY_STRING || b.ty->kind != TY_STRING) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: multipart() needs two strings", n->line);
        }
        Val r = val_take(type_list(type_anon_struct()),
                         emit_instrf(g, type_list(type_anon_struct()),
                                     "call i8* @lume_bi_multipart(i8* %s, i8* %s)",
                                     a.v, b.v));
        free(a.v); free(b.v);
        if (!r.v) ERRV(g, "line %zu: multipart() failed", n->line);
        return r;
    }
    if (strcmp(bname, "exp") == 0 || strcmp(bname, "log") == 0 ||
        strcmp(bname, "ln") == 0) {
        if (argc < 1)
            ERRV(g, "line %zu: %s() needs a number", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty ||
            (a.ty->kind != TY_INT && a.ty->kind != TY_FLOAT)) {
            free(a.v);
            ERRV(g, "line %zu: %s() needs a number", n->line, bname);
        }
        a = coerce(g, type_prim(TY_FLOAT), a, n->line);
        if (!a.v) ERRV(g, "line %zu: %s() failed to lower", n->line, bname);
        /* exp has no domain check; log/ln refuse a non-positive argument
         * through the error channel, like the interpreter's native_log. */
        const char *fn = strcmp(bname, "exp") == 0 ? "lume_bi_exp"
                                                   : "lume_bi_log";
        Val r = val_take(type_prim(TY_FLOAT),
                         emit_instrf(g, type_prim(TY_FLOAT),
                                     "call double @%s(double %s)", fn, a.v));
        free(a.v);
        if (!r.v) ERRV(g, "line %zu: %s() failed", n->line, bname);
        return r;
    }
    /* bool(x) — value_truthy (value.c) by static type: null and "" are
     * false, 0/0.0 false, an empty container false, everything else true.
     * An any value dispatches on its runtime tag (lume_bi_bool_slot), and
     * bool(m, "k"[, d]) is the same accessor desugar the casts take
     * (the interpreter checks value_from_map first, builtins.c) — it
     * answers the truthiness of the found value, or of the default when
     * the key is absent. */
    if (strcmp(bname, "bool") == 0) {
        if (argc < 1)
            ERRV(g, "line %zu: bool() needs an argument", n->line);
        Type *a0t = infer_node_type(g, n->as.call.args[0]);
        Type *a1t = argc >= 2 ? infer_node_type(g, n->as.call.args[1]) : NULL;
        bool accessor = argc >= 2 && a0t && a1t && a1t->kind == TY_STRING &&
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
        if (a.ty && a.ty->kind == TY_BOOL) return a;    /* already i1 */
        if (a.ty && a.ty->kind == TY_NULL)
            return val_make(type_prim(TY_BOOL), "false");
        const char *fn = NULL, *pty = NULL;
        switch (a.ty ? a.ty->kind : TY_ANY) {
        case TY_INT:    fn = "lume_bi_bool_i";    pty = "i64";    break;
        case TY_FLOAT:  fn = "lume_bi_bool_f";    pty = "double"; break;
        case TY_STRING: fn = "lume_bi_bool_s";    pty = "i8*";    break;
        case TY_LIST:   fn = "lume_bi_bool_obj";  pty = "i8*";    break;
        case TY_STRUCT: fn = "lume_bi_bool_obj";  pty = "i8*";    break;
        case TY_ANY:    fn = "lume_bi_bool_slot"; pty = "i8*";    break;
        default:
            free(a.v);
            ERRV(g, "line %zu: bool() cannot convert this value", n->line);
        }
        if (a.ty && a.ty->name) {
            /* A named struct is a raw GEP record with no map header, so
             * box it first — the length the helper reads is then the
             * field count, the interpreter's map truthiness. */
            struct_addr(g, &a);
            Val m = emit_struct_to_map(g, a.v, a.ty);
            if (!m.v) {
                free(a.v);
                ERRV(g, "line %zu: bool() cannot convert struct '%s'",
                     n->line, a.ty->name);
            }
            free(a.v);
            a.v = m.v;
            a.ty = m.ty;
        }
        char *iv = emit_instrf(g, type_prim(TY_INT), "call i64 @%s(%s %s)",
                               fn, pty, a.v);
        free(a.v);
        if (!iv) ERRV(g, "line %zu: bool() failed", n->line);
        char *bv = emit_instrf(g, type_prim(TY_BOOL), "trunc i64 %s to i1", iv);
        free(iv);
        if (!bv) ERRV(g, "line %zu: bool() failed", n->line);
        return val_take(type_prim(TY_BOOL), bv);
    }

    return (Val){ NULL, NULL, 0 };

    return (Val){ NULL, NULL, 0 };
}
