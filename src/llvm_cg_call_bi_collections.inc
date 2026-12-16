/* llvm_cg_call_bi_collections.inc — libLLVM 后端的集合、JSON 与类型转换
 *
 *  llvm_cg_call.inc 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 llvm_cg_call.inc, build/llvm_codegen.o 要重建 —— 见
 *  Makefile 的 LLVM_INCS。
 */

static Val lvcg_bi_collections(CG *g, Node *n)
{
    const char *bname = n->as.call.callee->as.var.name;
    int argc = n->as.call.argc;
    AT(g);

    /* 本族不管的名字一律返回空 Val; 真正的错误由 ERR_SET 记在 g->err 上。 */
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
        LLVMTypeRef ft = NULL, pty = NULL, rty = NULL;
        Type *rt = NULL;

        if (is_str || strcmp(bname, "stringify") == 0 || is_json) {
            switch (a.ty ? a.ty->kind : TY_ANY) {
            case TY_INT:    ft = LLVMFunctionType(g->i8ptr, &g->i64, 1, 0);  pty = g->i64;    break;
            case TY_FLOAT:  ft = LLVMFunctionType(g->i8ptr, &g->dbl, 1, 0);  pty = g->dbl;    break;
            case TY_BOOL:   ft = LLVMFunctionType(g->i8ptr, &g->i64, 1, 0);  pty = g->i64;    break;
            case TY_STRING:
                /* str of a string is itself; stringify quotes it (the
                 * interpreter's json_append_value does); json(str) means
                 * parse: the result is a tagged-any tree (LumeSlot*),
                 * readable through the slot helpers (src/rt.c). Mirrors the
                 * text emitter's json(str) branch in codegen_call.c. */
                if (is_str) return a;
                if (is_json) {
                    LLVMTypeRef ety = LLVMArrayType(LLVMInt8TypeInContext(g->ctx), 256);
                    LLVMValueRef eb = LLVMBuildAlloca(g->ab, ety, "jeb");
                    LLVMValueRef ep = LLVMBuildInBoundsGEP2(g->ab, ety, eb,
                        (LLVMValueRef[]){ LLVMConstInt(g->i64, 0, 0),
                                         LLVMConstInt(g->i64, 0, 0) }, 2, "jep");
                    LLVMBuildStore(g->ab,
                        LLVMConstNull(LLVMInt8TypeInContext(g->ctx)), ep);
                    LLVMTypeRef p3[3] = { g->i8ptr, g->i8ptr, g->i64 };
                    LLVMValueRef v3[3] = { a.v, ep, LLVMConstInt(g->i64, 256, 0) };
                    LLVMValueRef r = LLVMBuildCall2(g->ab,
                        LLVMFunctionType(g->i8ptr, p3, 3, 0),
                        rt_decl(g, "lume_json_parse", g->i8ptr, p3, 3), v3, 3, "j");
                    if (!r) ERRV(g, "line %zu: json() parse failed", n->line);
                    /* Parse failure goes through the recoverable-error
                     * channel (rt.c lume_error_set): inside try() it records
                     * the message (ok stays a null slot, err gets the text),
                     * outside try() it prints and exits — the interpreter's
                     * json() VM error, same shape. The failure branch carries
                     * on to the shared return with r (lume_json_parse returns
                     * NULL on failure = the null slot), mirroring the text
                     * emitter's json branch in codegen_call.c. */
                    LLVMBasicBlockRef jb_bad = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "json_bad");
                    LLVMBasicBlockRef jb_ok  = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "json_ok");
                    LLVMValueRef jn = LLVMBuildIsNull(g->ab, r, "jnull");
                    if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, jn, jb_bad, jb_ok);
                    g->cur = jb_bad; AT(g);
                    LLVMBuildCall2(g->ab,
                        LLVMFunctionType(g->void_ty, (LLVMTypeRef[]){ g->i8ptr }, 1, 0),
                        rt_decl(g, "lume_error_set", g->void_ty, (LLVMTypeRef[]){ g->i8ptr }, 1),
                        (LLVMValueRef[]){ ep }, 1, "");
                    if (!DONE(g->cur)) LLVMBuildBr(g->ab, jb_ok);
                    g->cur = jb_ok; AT(g);
                    return val_make(type_prim(TY_ANY), r);
                }
                ft = LLVMFunctionType(g->i8ptr, &g->i8ptr, 1, 0); pty = g->i8ptr;
                break;
            case TY_LIST:
                /* Containers serialize to the same JSON the interpreter's
                 * print() produces; a.v is the i8* container pointer. */
                ft = LLVMFunctionType(g->i8ptr, &g->i8ptr, 1, 0);
                pty = g->i8ptr;
                break;
            case TY_STRUCT:
                /* An anonymous struct is a map (a LumeMap* i8*) and serializes
                 * directly. A named one is a raw GEP struct with no runtime
                 * header, so build a map from its fields first (the same path
                 * print() takes) and then serialize that map — by retagging
                 * `a` as an anonymous struct the existing lume_rt_to_json_obj
                 * route below picks it up. */
                if (a.ty->name) {
                    struct_addr(g, &a);
                    Val m = emit_struct_to_map(g, a.v, a.ty);
                    if (!m.v) return m;
                    a.v = m.v;
                    a.ty = type_anon_struct();
                    ft = LLVMFunctionType(g->i8ptr, &g->i8ptr, 1, 0);
                    pty = g->i8ptr;
                    break;
                }
                ft = LLVMFunctionType(g->i8ptr, &g->i8ptr, 1, 0);
                pty = g->i8ptr;
                break;
            case TY_ANY:
                /* A tagged-any value serializes by its runtime tag (src/rt.c
                 * lume_slot_str): containers as JSON, strings quoted, scalars
                 * unquoted -- the interpreter's str() rules. */
                ft = LLVMFunctionType(g->i8ptr, &g->i8ptr, 1, 0);
                pty = g->i8ptr;
                break;
            case TY_NULL:
                /* The serializer's null entry point prints the bare word the
                 * interpreter's str(null)/stringify(null) produce. */
                ft = LLVMFunctionType(g->i8ptr, &g->i8ptr, 1, 0);
                pty = g->i8ptr;
                break;
            default:
                ERRV(g, "line %zu: %s() cannot convert this value",
                     n->line, bname);
            }
            rty = g->i8ptr; rt = type_prim(TY_STRING);
        } else if (strcmp(bname, "int") == 0) {
            /* Identity on an int; a float truncates; a string parses a
             * leading number like the interpreter's atoll on the direct
             * cast path ("12x" -> 12, "abc" -> 0). */
            if (a.ty && a.ty->kind == TY_INT) return a;
            if (a.ty && a.ty->kind == TY_STRING) {
                ft = LLVMFunctionType(g->i64, &g->i8ptr, 1, 0); pty = g->i8ptr; rty = g->i64;
                rt = type_prim(TY_INT);
            } else if (a.ty && a.ty->kind == TY_FLOAT) {
                ft = LLVMFunctionType(g->i64, &g->dbl, 1, 0); pty = g->dbl; rty = g->i64;
                rt = type_prim(TY_INT);
            } else {
                ERRV(g, "line %zu: int() only converts a float or a string here", n->line);
            }
        } else {
            if (a.ty && a.ty->kind == TY_FLOAT) return a;
            if (a.ty && a.ty->kind == TY_STRING) {
                ft = LLVMFunctionType(g->dbl, &g->i8ptr, 1, 0); pty = g->i8ptr; rty = g->dbl;
                rt = type_prim(TY_FLOAT);
            } else if (a.ty && a.ty->kind == TY_INT) {
                ft = LLVMFunctionType(g->dbl, &g->i64, 1, 0); pty = g->i64; rty = g->dbl;
                rt = type_prim(TY_FLOAT);
            } else {
                ERRV(g, "line %zu: float() only converts an int or a string here", n->line);
            }
        }

        const char *name;
        if (a.ty && a.ty->kind == TY_STRING &&
            (strcmp(bname, "int") == 0 || strcmp(bname, "float") == 0))
            /* int("12x") / float("1.5x") parse a leading number (atoll/
             * strtod), the interpreter's direct cast path ("12x" -> 12,
             * "abc" -> 0). */
            name = strcmp(bname, "int") == 0 ? "lume_bi_parse_i64"
                                             : "lume_bi_parse_double";
        else if (a.ty && a.ty->kind == TY_ANY)
            /* str() of a string slot is the bare string, stringify() keeps the
             * JSON quotes (rt.c lume_slot_str_scalar / lume_slot_str) — the
             * text backend's TY_ANY rule, mirrored. `string` is str's alias. */
            name = is_str ? "lume_slot_str_scalar" : "lume_slot_str";
        else if (a.ty && (a.ty->kind == TY_LIST || a.ty->kind == TY_NULL ||
                     (a.ty->kind == TY_STRUCT && !a.ty->name)))
            name = "lume_rt_to_json_obj";
        else if (a.ty && a.ty->kind == TY_STRING)
            /* only stringify reaches here with a string (str returns it as-is,
             * json(str) is rejected above): the quoted-string flavour. */
            name = "lume_rt_quote_str";
        else if (strcmp(bname, "int") != 0 && strcmp(bname, "float") != 0)
            /* str / stringify / json share the scalar stringifying flavours
             * (int/float take their own conversion helpers below). */
            name = (a.ty && a.ty->kind == TY_FLOAT) ? "lume_bi_str_double"
                 : (a.ty && a.ty->kind == TY_BOOL)  ? "lume_bi_str_bool"
                                                     : "lume_bi_str_i64";
        else
            name = strcmp(bname, "int") == 0 ? "lume_bi_int" : "lume_bi_float";

        /* A comparison result is i1 in LLVM, but the runtime's bool builtins
         * take i64 (the interpreter's bool representation). Zext before the
         * call — otherwise str(1 == 1.0) fails to verify with an i1 argument. */
        LLVMValueRef v[1] = { a.v };
        if (a.ty && a.ty->kind == TY_BOOL && pty == g->i64)
            v[0] = LLVMBuildZExt(g->ab, a.v, g->i64, "boolarg");
        LLVMValueRef r = LLVMBuildCall2(g->ab, ft, rt_decl(g, name, rty, &pty, 1),
                                        v, 1, "b");
        return val_make(rt, r);
    }

    /* len() — the helper follows the static type, so a list and a string both
     * spelled `len(x)` still reach the right one. */
    if (strcmp(bname, "len") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: len() takes exactly one argument", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty)
            ERRV(g, "line %zu: len() needs an argument", n->line);
        LLVMValueRef r = NULL;
        /* A map is an anonymous struct here and the interpreter counts its
         * fields (lume_map_len); a named struct is the same map interpreted
         * and a raw GEP struct natively, so its length is the declared field
         * count. Pointer-shaped values have no length: refuse rather than
         * read a header that is not there. */
        if (a.ty->kind == TY_STRUCT) {
            if (a.ty->name)
                return val_make(type_prim(TY_INT),
                                LLVMConstInt(g->i64, (unsigned)a.ty->count, 0));
            LLVMTypeRef pm[1] = { g->i8ptr };
            LLVMValueRef vm[1] = { a.v };
            r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, pm, 1, 0),
                               rt_decl(g, "lume_map_len", g->i64, pm, 1), vm, 1, "len");
        } else if (a.ty->kind == TY_FUNC || a.ty->kind == TY_NS ||
                   a.ty->kind == TY_ENUM) {
            ERRV(g, "line %zu: len() has no answer for this value", n->line);
        } else if (a.ty->kind == TY_STRING) {
            LLVMTypeRef p1[1] = { g->i8ptr };
            LLVMValueRef v1[1] = { a.v };
            r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, p1, 1, 0),
                               rt_decl(g, "lume_bi_len_s", g->i64, p1, 1), v1, 1, "len");
        } else if (a.ty->kind == TY_LIST || a.ty->kind == TY_ANY) {
            LLVMTypeRef p[1] = { g->i8ptr };
            LLVMValueRef v[1] = { a.v };
            const char *lenfn = a.ty->kind == TY_LIST ? "lume_list_len"
                                                      : "lume_slot_len";
            r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, p, 1, 0),
                               rt_decl(g, lenfn, g->i64, p, 1), v, 1, "len");
        } else {
            /* Any other scalar answers 0 in the interpreter (native_len's
             * fallthrough, documented in SPEC §6.2): the constant keeps the
             * three backends agreeing instead of refusing to compile. */
            return val_make(type_prim(TY_INT), LLVMConstInt(g->i64, 0, 0));
        }
        if (!r) ERRV(g, "line %zu: cannot take the length of this value", n->line);
        return val_make(type_prim(TY_INT), r);
    }

    /* push(list, item) / put(map, key, value) — both mutate in place and hand
     * the container back, which is what the interpreter does. */
    if (strcmp(bname, "push") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: push() takes exactly two arguments", n->line);
        Val l = cg_expr(g, n->as.call.args[0]);
        Val e = cg_expr(g, n->as.call.args[1]);
        const char *fn = list_push_fn(e.ty);
        if (!l.v || !e.v || !l.ty || l.ty->kind != TY_LIST || !fn)
            ERRV(g, "line %zu: push() needs a list and a scalar", n->line);
        if (e.ty->kind == TY_BOOL) e = coerce(g, type_prim(TY_INT), e, n->line);
        LLVMTypeRef ats[2] = { g->i8ptr, ty_of(g, e.ty) };
        LLVMValueRef vs[2] = { l.v, e.v };
        Val r = rt_call(g, type_prim(TY_INT), fn, 2, ats, vs);
        if (!r.v) ERRV(g, "line %zu: push() failed", n->line);
        return l;                       /* the list itself, as the interpreter returns */
    }

    if (strcmp(bname, "put") == 0) {
        if (argc != 3)
            ERRV(g, "line %zu: put() takes exactly three arguments", n->line);
        Val m = cg_expr(g, n->as.call.args[0]);
        Val k = cg_expr(g, n->as.call.args[1]);
        Val v = cg_expr(g, n->as.call.args[2]);
        const char *fn = map_put_fn(v.ty);
        if (!m.v || !k.v || !v.v || !fn)
            ERRV(g, "line %zu: put() needs a map, a key and a scalar", n->line);
        /* Same receiver/key gate as the text backend's: native_put takes a
         * map and a string key, so anything else has to be refused here
         * rather than built into a call with the wrong operand width. */
        if (!m.ty || (m.ty->kind != TY_STRUCT && m.ty->kind != TY_ANY) ||
            !k.ty || k.ty->kind != TY_STRING)
            ERRV(g, "line %zu: put() needs a map and a string key", n->line);
        if (v.ty->kind == TY_BOOL) v = coerce(g, type_prim(TY_INT), v, n->line);
        LLVMTypeRef ats[3] = { g->i8ptr, g->i8ptr, ty_of(g, v.ty) };
        LLVMValueRef vs[3] = { m.v, k.v, v.v };
        Val r = rt_call(g, type_prim(TY_INT), fn, 3, ats, vs);
        if (!r.v) ERRV(g, "line %zu: put() failed", n->line);
        return m;
    }

    /* keys(m) — the helper builds the list, so the result is a list value. */
    if (strcmp(bname, "keys") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: keys() takes exactly one argument", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty)
            ERRV(g, "line %zu: keys() needs an argument", n->line);
        LLVMValueRef av = a.v;
        if (a.ty->kind == TY_STRUCT && a.ty->name) {
            /* SPEC §3.6: a `type` struct is a named map, and keys(p) answers
             * its field list. Natively the value is a raw GEP struct with no
             * map header, so it has to be boxed first -- the same conversion
             * get(p, "f") and print() already use. Without this branch the
             * documented example refused to compile. */
            struct_addr(g, &a);
            Val mm = emit_struct_to_map(g, a.v, a.ty);
            if (!mm.v) ERRV(g, "line %zu: keys() failed", n->line);
            av = mm.v;
            a.ty = mm.ty;
        }
        /* Same gate as the text backend's: a map is an anonymous struct, and
         * `kind == TY_LIST` refused the wrong half -- keys(1) slipped through
         * and called lume_map_keys(i64), which LLVMVerifyModule rejected. */
        if (!((a.ty->kind == TY_STRUCT && !a.ty->name) ||
              a.ty->kind == TY_ANY))
            ERRV(g, "line %zu: keys() needs a map", n->line);
        LLVMTypeRef p[1] = { g->i8ptr };
        LLVMValueRef v[1] = { av };
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i8ptr, p, 1, 0),
                                        rt_decl(g, "lume_map_keys", g->i8ptr, p, 1),
                                        v, 1, "keys");
        if (!r) ERRV(g, "line %zu: keys() failed", n->line);
        return val_make(list_type(), r);
    }

    /* range(...) — the helper runs the same double arithmetic the
     * interpreter's native_range() does (whole values become INT slots), so
     * print/for-in agree compiled or interpreted. Numeric args only: a slot
     * holds a statically-typed number, and an `any` has no reader. */
    if (strcmp(bname, "range") == 0) {
        if (argc < 1 || argc > 3)
            ERRV(g, "line %zu: range() takes one to three arguments", n->line);
        Val a = argc >= 2 ? cg_expr(g, n->as.call.args[0]) : (Val){ NULL, NULL };
        Val b = cg_expr(g, n->as.call.args[argc == 1 ? 0 : 1]);
        Val s = argc == 3 ? cg_expr(g, n->as.call.args[2]) : (Val){ NULL, NULL };
        Val *xs[3] = { &a, &b, &s };
        for (int i = 0; i < 3; i++) {
            Val *x = xs[i];
            if (!x->v) continue;                    /* absent start/step    */
            if (!x->ty || (x->ty->kind != TY_INT && x->ty->kind != TY_FLOAT))
                ERRV(g, "line %zu: range() arguments must be numbers", n->line);
            *x = coerce(g, type_prim(TY_FLOAT), *x, n->line);
        }
        LLVMTypeRef ats[3] = { g->dbl, g->dbl, g->dbl };
        LLVMValueRef vs[3] = {
            a.v ? a.v : LLVMConstReal(g->dbl, 0.0),
            b.v,
            s.v ? s.v : LLVMConstReal(g->dbl, 1.0),
        };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, ats, 3, 0),
            rt_decl(g, "lume_range", g->i8ptr, ats, 3), vs, 3, "range");
        if (!r) ERRV(g, "line %zu: range() failed", n->line);
        return val_make(list_type(), r);
    }

    /* get(m, k[, default]) — an absent key yields the default, so the flavour
     * follows the default and an unannotated get(m, k) in a bool context stays
     * an int read rather than silently becoming a string. */
    if (strcmp(bname, "get") == 0) {
        if (argc < 2 || argc > 3)
            ERRV(g, "line %zu: get() takes two or three arguments", n->line);
        return emit_get_call(g, n->as.call.args[0], n->as.call.args[1],
                             argc == 3 ? n->as.call.args[2] : NULL, n->line);
    }

    /* try(fn) — SPEC 6.3: call fn with no arguments and wrap the outcome
     * in { ok, err }, exactly as the interpreter prints. error_begin/end
     * bracket the closure call; the map is filled by branch — the error
     * branch puts obj-null ok + string err, the ok branch puts the result
     * (slot-ized for any payloads) and obj-null err. Mirrors the text
     * emitter's try block in codegen_call.c. */
    if (strcmp(bname, "try") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: try() expects (fn)", n->line);
        Node *lam = hof_lambda(g, n->as.call.args[0]);
        if (!lam)
            ERRV(g, "line %zu: try() needs a lambda or a closure variable",
                 n->line);
        Val fnv = cg_expr(g, n->as.call.args[0]);
        if (!fnv.v) ERRV(g, "line %zu: try() needs a function", n->line);

        LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, NULL, 0, 0),
                       rt_decl(g, "lume_error_begin", g->void_ty, NULL, 0),
                       NULL, 0, "");
        LLVMValueRef res = cg_clo_invoke(g, lam, fnv.v, NULL, 0);
        if (!res) ERRV(g, "line %zu: try() could not call the function", n->line);
        LLVMValueRef emsg = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i8ptr, NULL, 0, 0),
                rt_decl(g, "lume_error_end_str", g->i8ptr, NULL, 0),
                NULL, 0, "terr");
        LLVMValueRef m = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i8ptr, NULL, 0, 0),
                rt_decl(g, "lume_map_new", g->i8ptr, NULL, 0),
                NULL, 0, "tmap");
        LLVMValueRef kok = cg_string_val(g, "ok", 2);
        LLVMValueRef kerr = cg_string_val(g, "err", 3);

        LLVMBasicBlockRef bb_e = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "try.err");
        LLVMBasicBlockRef bb_o = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "try.ok");
        LLVMBasicBlockRef bb_j = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "try.end");
        LLVMValueRef terr = LLVMBuildIsNull(g->ab, emsg, "tnull");
        LLVMValueRef thas = LLVMBuildNot(g->ab, terr, "thas");
        if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, thas, bb_e, bb_o);

        g->cur = bb_e; AT(g);
        {
            LLVMTypeRef p3[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
            LLVMValueRef vn[3] = { m, kok, LLVMConstNull(g->i8ptr) };
            LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, p3, 3, 0),
                           rt_decl(g, "lume_map_put_obj", g->i64, p3, 3),
                           vn, 3, "");
            LLVMValueRef ve[3] = { m, kerr, emsg };
            LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, p3, 3, 0),
                           rt_decl(g, "lume_map_put_s", g->i64, p3, 3),
                           ve, 3, "");
        }
        LLVMBuildBr(g->ab, bb_j);

        g->cur = bb_o; AT(g);
        {
            Type *ret = lam->as.funclit.ret;
            if (ret && ret->kind != TY_NULL) {
                if (ret->kind == TY_ANY) {
                    LLVMTypeRef p3[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
                    LLVMValueRef va[3] = { m, kok, res };
                    LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, p3, 3, 0),
                                   rt_decl(g, "lume_map_put_slot", g->i64, p3, 3),
                                   va, 3, "");
                } else {
                    const char *pfn = map_put_fn(ret);
                    if (!pfn)
                        ERRV(g, "line %zu: try() result has no codegen type", n->line);
                    /* A bool payload travels as an i64 (same convention the
                     * text emitter and put() use): zext the lambda's i1
                     * before lume_map_put_b. */
                    LLVMValueRef payload = res;
                    if (ret->kind == TY_BOOL)
                        payload = LLVMBuildZExt(g->ab, res, g->i64, "tok");
                    LLVMTypeRef pa[3] = { g->i8ptr, g->i8ptr,
                                          ret->kind == TY_BOOL ? g->i64
                                                               : ty_of(g, ret) };
                    LLVMValueRef va2[3] = { m, kok, payload };
                    LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, pa, 3, 0),
                                   rt_decl(g, pfn, g->i64, pa, 3),
                                   va2, 3, "");
                }
            } else {
                LLVMTypeRef p3[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
                LLVMValueRef vn[3] = { m, kok, LLVMConstNull(g->i8ptr) };
                LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, p3, 3, 0),
                               rt_decl(g, "lume_map_put_obj", g->i64, p3, 3),
                               vn, 3, "");
            }
            LLVMTypeRef p3[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
            LLVMValueRef vn[3] = { m, kerr, LLVMConstNull(g->i8ptr) };
            LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, p3, 3, 0),
                           rt_decl(g, "lume_map_put_obj", g->i64, p3, 3),
                           vn, 3, "");
        }
        LLVMBuildBr(g->ab, bb_j);

        g->cur = bb_j; AT(g);
        return val_make(type_anon_struct(), m);
    }

    /* map(fn, list) / filter(fn, list) / reduce(fn, list, init) — SPEC 4.8's
     * higher-order builtins, looped inline. The lambda's parameters were
     * pinned by the shared signature pass (param[0] from the list element,
     * reduce's param[0] from the init), so the loop reads elements through
     * the same accessor table for-in uses and calls the closure with the
     * exact signature its define was built against. Mirrors the text
     * emitter's copy branch for branch. */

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
        Type *et = lambda->as.funclit.param_types
            ? lambda->as.funclit.param_types[0] : NULL;
        const char *atfn = list_at_fn(et);
        if (!atfn)
            ERRV(g, "line %zu: a list of this element type cannot be mapped",
                 n->line);

        Val fnv = cg_expr(g, n->as.call.args[0]);
        Val src = cg_expr(g, n->as.call.args[1]);
        if (!fnv.v || !src.v || !src.ty || src.ty->kind != TY_LIST)
            ERRV(g, "line %zu: map() needs a list as its second argument",
                 n->line);

        Val dst = rt_call(g, list_type(), "lume_list_new", 0, NULL, NULL);
        if (!dst.v) ERRV(g, "line %zu: cannot allocate a list", n->line);

        /* index + snapshot length, the for-in shape: the bound is captured
         * once, so a push() the lambda makes cannot extend the iteration. */
        LLVMValueRef idx = LLVMBuildAlloca(g->ab, g->i64, "li");
        LLVMBuildStore(g->ab, LLVMConstInt(g->i64, 0, 0), idx);
        LLVMValueRef len_slot = LLVMBuildAlloca(g->ab, g->i64, "len");
        {
            LLVMTypeRef p1[1] = { g->i8ptr };
            LLVMValueRef v1[1] = { src.v };
            LLVMValueRef len0 = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_list_len", g->i64, p1, 1), v1, 1, "len0");
            LLVMBuildStore(g->ab, len0, len_slot);
        }

        LLVMBasicBlockRef lc = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "map.cond");
        LLVMBasicBlockRef lb = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "map.body");
        LLVMBasicBlockRef li = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "map.incr");
        LLVMBasicBlockRef le = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "map.end");

        if (!DONE(g->cur)) LLVMBuildBr(g->ab, lc);
        g->cur = lc; AT(g);
        LLVMValueRef len = LLVMBuildLoad2(g->ab, g->i64, len_slot, "len");
        LLVMValueRef cur = LLVMBuildLoad2(g->ab, g->i64, idx, "cur");
        LLVMValueRef cond = LLVMBuildICmp(g->ab, LLVMIntSLT, cur, len, "c");
        LLVMBuildCondBr(g->ab, cond, lb, le);

        g->cur = lb; AT(g);
        Type *rt = et->kind == TY_BOOL ? type_prim(TY_INT) : et;
        LLVMTypeRef p2[2] = { g->i8ptr, g->i64 };
        LLVMValueRef v2[2] = { src.v, cur };
        Val e = rt_call(g, rt, atfn, 2, p2, v2);
        if (!e.v) ERRV(g, "line %zu: cannot read an element", n->line);
        Type *p0 = lambda->as.funclit.param_types
            ? lambda->as.funclit.param_types[0] : NULL;
        if (p0) e = coerce(g, p0, e, n->line);
        if (!e.v) ERRV(g, "line %zu: cannot coerce the map argument", n->line);
        LLVMValueRef rv = cg_clo_invoke(g, lambda, fnv.v, &e.v, 1);
        if (!rv) ERRV(g, "line %zu: cannot call the mapping closure", n->line);
        Val item = val_make(ret, rv);
        if (item.ty && item.ty->kind == TY_BOOL)
            item = coerce(g, type_prim(TY_INT), item, n->line);
        if (!item.v) ERRV(g, "line %zu: cannot coerce the mapped value", n->line);
        {
            LLVMTypeRef pa[2] = { g->i8ptr, ty_of(g, item.ty) };
            LLVMValueRef va[2] = { dst.v, item.v };
            Val pr = rt_call(g, type_prim(TY_INT), pushfn, 2, pa, va);
            if (!pr.v) ERRV(g, "line %zu: cannot append to a list", n->line);
        }
        LLVMBuildBr(g->ab, li);

        g->cur = li; AT(g);
        LLVMValueRef nxt = LLVMBuildAdd(g->ab, cur, LLVMConstInt(g->i64, 1, 0), "nxt");
        LLVMBuildStore(g->ab, nxt, idx);
        LLVMBuildBr(g->ab, lc);

        g->cur = le; AT(g);
        return val_make(type_list(ret), dst.v);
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

        Val fnv = cg_expr(g, n->as.call.args[0]);
        Val src = cg_expr(g, n->as.call.args[1]);
        if (!fnv.v || !src.v || !src.ty || src.ty->kind != TY_LIST)
            ERRV(g, "line %zu: filter() needs a list as its second argument",
                 n->line);

        Val dst = rt_call(g, list_type(), "lume_list_new", 0, NULL, NULL);
        if (!dst.v) ERRV(g, "line %zu: cannot allocate a list", n->line);

        LLVMValueRef idx = LLVMBuildAlloca(g->ab, g->i64, "li");
        LLVMBuildStore(g->ab, LLVMConstInt(g->i64, 0, 0), idx);
        LLVMValueRef len_slot = LLVMBuildAlloca(g->ab, g->i64, "len");
        {
            LLVMTypeRef p1[1] = { g->i8ptr };
            LLVMValueRef v1[1] = { src.v };
            LLVMValueRef len0 = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_list_len", g->i64, p1, 1), v1, 1, "len0");
            LLVMBuildStore(g->ab, len0, len_slot);
        }

        LLVMBasicBlockRef lc = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "flt.cond");
        LLVMBasicBlockRef lb = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "flt.body");
        LLVMBasicBlockRef lp = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "flt.push");
        LLVMBasicBlockRef li = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "flt.incr");
        LLVMBasicBlockRef le = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "flt.end");

        if (!DONE(g->cur)) LLVMBuildBr(g->ab, lc);
        g->cur = lc; AT(g);
        LLVMValueRef len = LLVMBuildLoad2(g->ab, g->i64, len_slot, "len");
        LLVMValueRef cur = LLVMBuildLoad2(g->ab, g->i64, idx, "cur");
        LLVMValueRef cond = LLVMBuildICmp(g->ab, LLVMIntSLT, cur, len, "c");
        LLVMBuildCondBr(g->ab, cond, lb, le);

        g->cur = lb; AT(g);
        Type *rt = et->kind == TY_BOOL ? type_prim(TY_INT) : et;
        LLVMTypeRef p2[2] = { g->i8ptr, g->i64 };
        LLVMValueRef v2[2] = { src.v, cur };
        Val e = rt_call(g, rt, atfn, 2, p2, v2);
        if (!e.v) ERRV(g, "line %zu: cannot read an element", n->line);
        /* The element travels twice: the raw runtime value into the result
         * list when the test passes, and a copy — narrowed to the
         * parameter's spelling — into the closure. coerce() replaces the
         * value it converts, so the closure argument is built from a
         * separate Val and the raw e stays owned for the push below. */
        Val arg = e;
        Type *p0 = lambda->as.funclit.param_types
            ? lambda->as.funclit.param_types[0] : NULL;
        if (p0) arg = coerce(g, p0, arg, n->line);
        if (!arg.v) ERRV(g, "line %zu: cannot coerce the filter argument", n->line);
        LLVMValueRef rv = cg_clo_invoke(g, lambda, fnv.v, &arg.v, 1);
        if (!rv) ERRV(g, "line %zu: cannot call the filter closure", n->line);

        LLVMValueRef test;
        if (ret->kind == TY_BOOL)      test = rv;
        else if (ret->kind == TY_FLOAT) test = LLVMBuildFCmp(g->ab, LLVMRealUNE,
                                                             rv, LLVMConstReal(g->dbl, 0.0), "t");
        else                            test = LLVMBuildICmp(g->ab, LLVMIntNE,
                                                             rv, LLVMConstInt(g->i64, 0, 0), "t");
        if (!test) ERRV(g, "line %zu: cannot test the filter result", n->line);
        LLVMBuildCondBr(g->ab, test, lp, li);

        g->cur = lp; AT(g);
        {
            LLVMTypeRef pa[2] = { g->i8ptr, ty_of(g, rt) };
            LLVMValueRef va[2] = { dst.v, e.v };
            Val pr = rt_call(g, type_prim(TY_INT), list_push_fn(et), 2, pa, va);
            if (!pr.v) ERRV(g, "line %zu: cannot append to a list", n->line);
        }
        LLVMBuildBr(g->ab, li);

        g->cur = li; AT(g);
        LLVMValueRef nxt = LLVMBuildAdd(g->ab, cur, LLVMConstInt(g->i64, 1, 0), "nxt");
        LLVMBuildStore(g->ab, nxt, idx);
        LLVMBuildBr(g->ab, lc);

        g->cur = le; AT(g);
        return val_make(type_list(et), dst.v);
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

        Val fnv = cg_expr(g, n->as.call.args[0]);
        Val src = cg_expr(g, n->as.call.args[1]);
        Val acc0 = cg_expr(g, n->as.call.args[2]);
        if (!fnv.v || !src.v || !src.ty || src.ty->kind != TY_LIST ||
            !acc0.v || !acc0.ty || acc0.ty->kind == TY_STRUCT)
            ERRV(g, "line %zu: reduce() needs a list and a scalar or list "
                    "accumulator", n->line);
        LLVMTypeRef acc_ty = ty_of(g, acc0.ty);
        if (!acc_ty) ERRV(g, "line %zu: the accumulator has no codegen type",
                          n->line);

        /* The accumulator lives in a slot: every iteration loads it, calls
         * the closure with (acc, item) and stores the result back. */
        LLVMValueRef acc_slot = LLVMBuildAlloca(g->ab, acc_ty, "acc");
        {
            Type *p0 = lambda->as.funclit.param_types
                ? lambda->as.funclit.param_types[0] : NULL;
            Val acc_init = p0 ? coerce(g, p0, acc0, n->line) : acc0;
            if (!acc_init.v)
                ERRV(g, "line %zu: cannot seed the accumulator", n->line);
            LLVMBuildStore(g->ab, acc_init.v, acc_slot);
        }

        LLVMValueRef idx = LLVMBuildAlloca(g->ab, g->i64, "li");
        LLVMBuildStore(g->ab, LLVMConstInt(g->i64, 0, 0), idx);
        LLVMValueRef len_slot = LLVMBuildAlloca(g->ab, g->i64, "len");
        {
            LLVMTypeRef p1[1] = { g->i8ptr };
            LLVMValueRef v1[1] = { src.v };
            LLVMValueRef len0 = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_list_len", g->i64, p1, 1), v1, 1, "len0");
            LLVMBuildStore(g->ab, len0, len_slot);
        }

        LLVMBasicBlockRef lc = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "rd.cond");
        LLVMBasicBlockRef lb = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "rd.body");
        LLVMBasicBlockRef li = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "rd.incr");
        LLVMBasicBlockRef le = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "rd.end");

        if (!DONE(g->cur)) LLVMBuildBr(g->ab, lc);
        g->cur = lc; AT(g);
        LLVMValueRef len = LLVMBuildLoad2(g->ab, g->i64, len_slot, "len");
        LLVMValueRef cur = LLVMBuildLoad2(g->ab, g->i64, idx, "cur");
        LLVMValueRef cond = LLVMBuildICmp(g->ab, LLVMIntSLT, cur, len, "c");
        LLVMBuildCondBr(g->ab, cond, lb, le);

        g->cur = lb; AT(g);
        Type *rt = et->kind == TY_BOOL ? type_prim(TY_INT) : et;
        LLVMTypeRef p2[2] = { g->i8ptr, g->i64 };
        LLVMValueRef v2[2] = { src.v, cur };
        Val e = rt_call(g, rt, atfn, 2, p2, v2);
        LLVMValueRef accv = LLVMBuildLoad2(g->ab, acc_ty, acc_slot, "acc");
        if (!e.v || !accv)
            ERRV(g, "line %zu: cannot read an element or the accumulator", n->line);
        Val argv[2] = { { accv, acc0.ty }, e };
        Type *p0 = lambda->as.funclit.param_types
            ? lambda->as.funclit.param_types[0] : NULL;
        Type *p1 = lambda->as.funclit.param_types && lambda->as.funclit.arity > 1
            ? lambda->as.funclit.param_types[1] : NULL;
        if (p0) argv[0] = coerce(g, p0, argv[0], n->line);
        if (p1) argv[1] = coerce(g, p1, argv[1], n->line);
        if (!argv[0].v || !argv[1].v)
            ERRV(g, "line %zu: cannot coerce the reduce arguments", n->line);
        /* cg_clo_invoke takes a bare LLVMValueRef array — the coerced Vals
         * must be unwrapped first (a Val* reinterpreted would hand the call
         * each Val's Type* as the argument value). */
        LLVMValueRef cargs[2] = { argv[0].v, argv[1].v };
        LLVMValueRef rv = cg_clo_invoke(g, lambda, fnv.v, cargs, 2);
        if (!rv) ERRV(g, "line %zu: cannot call the reducing closure", n->line);
        Val acc_next = val_make(acc0.ty, rv);
        acc_next = coerce(g, acc0.ty, acc_next, n->line);
        if (!acc_next.v)
            ERRV(g, "line %zu: the reducing closure's result does not fit "
                    "the accumulator", n->line);
        LLVMBuildStore(g->ab, acc_next.v, acc_slot);
        LLVMBuildBr(g->ab, li);

        g->cur = li; AT(g);
        LLVMValueRef nxt = LLVMBuildAdd(g->ab, cur, LLVMConstInt(g->i64, 1, 0), "nxt");
        LLVMBuildStore(g->ab, nxt, idx);
        LLVMBuildBr(g->ab, lc);

        g->cur = le; AT(g);
        LLVMValueRef res = LLVMBuildLoad2(g->ab, acc_ty, acc_slot, "res");
        if (!res) ERRV(g, "line %zu: cannot read the accumulator", n->line);
        return val_make(acc0.ty, res);
    }

    /* sort(l): same contract as the text emitter's copy — in-place, returns
     * l; the runtime helper (src/rt.c lume_list_sort) applies the
     * interpreter's homogeneity rule by scanning the element slots. */
    if (strcmp(bname, "sort") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: sort() takes exactly one argument", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: sort() needs a list", n->line);
        LLVMTypeRef ats[1] = { g->i8ptr };
        LLVMValueRef vs[1] = { a.v };
        LLVMBuildCall2(g->ab,
            LLVMFunctionType(LLVMVoidTypeInContext(g->ctx), ats, 1, 0),
            rt_decl(g, "lume_list_sort", LLVMVoidTypeInContext(g->ctx), ats, 1),
            vs, 1, "");
        return a;   /* sorted in place; the same list is returned */
    }

    return (Val){ NULL, NULL };
}
