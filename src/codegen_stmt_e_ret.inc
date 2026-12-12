/* return in a native handler: string -> plain text, map literal -> JSON. */
static void cg_handler_ret(CG *g, Node *n)
{
    Node *e = n->as.ret.expr;
    if (!e) { EMIT(g, "  ret void\n"); return; }

    if (e->type == N_MAP_LIT) {
        EMIT(g, "  call void @lume_srv_json_begin(i8** %%p1, i64* %%p2)\n");
        for (int i = 0; i < e->as.map.count; i++) {
            char *kc = cg_string_val(g, e->as.map.keys[i],
                                     strlen(e->as.map.keys[i]));
            EMIT(g, "  call void @lume_srv_json_key(i8** %%p1, i64* %%p2, "
                    "i8* %s)\n", kc);
            free(kc);

            Node *v = e->as.map.vals[i];
            if (v->type == N_LITERAL && v->as.lit.kind == LIT_STR) {
                const char *vt = v->as.lit.text;
                size_t vl = (size_t)v->as.lit.len;
                if (vl >= 2 && vt[0] == '"' && vt[vl - 1] == '"') { vt++; vl -= 2; }
                char *vc = cg_string_val(g, vt, vl);
                EMIT(g, "  call void @lume_srv_json_str(i8** %%p1, i64* "
                        "%%p2, i8* %s)\n", vc);
                free(vc);
            } else if (v->type == N_LITERAL &&
                       (v->as.lit.kind == LIT_TRUE ||
                        v->as.lit.kind == LIT_FALSE)) {
                /* The constant needs its i32 type: a bare "1" is invalid IR
                 * (clang: "expected type"), and the generic path below already
                 * zext's to i32 — the literal fast path just forgot it. */
                EMIT(g, "  call void @lume_srv_json_bool(i8** %%p1, i64* "
                        "%%p2, i32 %s)\n",
                     v->as.lit.kind == LIT_TRUE ? "1" : "0");
            } else if (v->type == N_LITERAL && v->as.lit.kind == LIT_NUM &&
                       !v->as.lit.is_float) {
                EMIT(g, "  call void @lume_srv_json_int(i8** %%p1, i64* "
                        "%%p2, i64 %lld)\n", v->as.lit.inum);
            } else {
                /* generic value: evaluate, then dispatch on its type */
                Val vv = cg_expr(g, v);
                if (!vv.v) { free(vv.v);
                    ERRX(g, "line %zu: cannot serialise map value", v->line); }
                if (vv.ty && vv.ty->kind == TY_INT) {
                    EMIT(g, "  call void @lume_srv_json_int(i8** %%p1, i64* "
                            "%%p2, i64 %s)\n", vv.v);
                } else if (vv.ty && vv.ty->kind == TY_STRING) {
                    EMIT(g, "  call void @lume_srv_json_str(i8** %%p1, i64* "
                            "%%p2, i8* %s)\n", vv.v);
                } else if (vv.ty && vv.ty->kind == TY_BOOL) {
                    char *b = emit_instrf(g, type_prim(TY_INT),
                                          "zext i1 %s to i32", vv.v);
                    EMIT(g, "  call void @lume_srv_json_bool(i8** %%p1, i64* "
                            "%%p2, i32 %s)\n", b);
                    free(b);
                } else if (vv.ty && vv.ty->kind == TY_FLOAT) {
                    EMIT(g, "  call void @lume_srv_json_float(i8** %%p1, i64* "
                            "%%p2, double %s)\n", vv.v);
                } else if (vv.ty && vv.ty->kind == TY_STRUCT) {
                    Val s = vv;
                    vv = (Val){ NULL, NULL, 0 };   /* cg_json_struct frees it */
                    cg_json_struct(g, s, v->line);
                } else if (vv.ty && vv.ty->kind == TY_LIST) {
                    /* array: [ sep elem sep elem ... ] — iterate the list with
                     * lume_list_len / lume_list_at_*; scalar elements only. */
                    Type *et = vv.ty->elem;
                    const char *atfn = list_at_fn(et);
                    const char *atrt = et && et->kind == TY_STRING ? "i8*" :
                                       et && et->kind == TY_FLOAT ? "double" :
                                       "i64";
                    if (!atfn)
                        ERRX(g, "line %zu: native server: list element has no "
                                "codegen type", v->line);
                    int lc = g->lid, lb = g->lid + 1, le = g->lid + 2;
                    g->lid += 3;
                    char *iv = emit_instrf(g, type_prim(TY_INT), "alloca i64");
                    EMIT(g, "  store i64 0, i64* %s\n", iv);
                    EMIT(g, "  call void @lume_srv_json_arr_begin(i8** %%p1, "
                            "i64* %%p2)\n");
                    EMIT(g, "  br label %%L%d\n", lc);
                    EMIT(g, "L%d:\n", lc);
                    char *ic = emit_instrf(g, type_prim(TY_INT),
                                           "load i64, i64* %s", iv);
                    char *ln = emit_instrf(g, type_prim(TY_INT),
                                           "call i64 @lume_list_len(i8* %s)",
                                           vv.v);
                    char *cm = emit_instrf(g, type_prim(TY_INT),
                                           "icmp slt i64 %s, %s", ic, ln);
                    free(ln);
                    EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", cm, lb, le);
                    free(cm);
                    EMIT(g, "L%d:\n", lb);
                    EMIT(g, "  call void @lume_srv_json_arr_sep(i8** %%p1, "
                            "i64* %%p2)\n");
                    char *at = emit_instrf(g, et, "call %s @%s(i8* %s, i64 %s)",
                                           atrt, atfn, vv.v, ic);
                    if (et && et->kind == TY_STRING)
                        EMIT(g, "  call void @lume_srv_json_str(i8** %%p1, i64* "
                                "%%p2, i8* %s)\n", at);
                    else if (et && (et->kind == TY_INT || et->kind == TY_BOOL))
                        EMIT(g, "  call void @lume_srv_json_int(i8** %%p1, i64* "
                                "%%p2, i64 %s)\n", at);
                    else if (et && et->kind == TY_FLOAT)
                        EMIT(g, "  call void @lume_srv_json_float(i8** %%p1, "
                                "i64* %%p2, double %s)\n", at);
                    else
                        ERRX(g, "line %zu: native server: list element must "
                                "be a scalar", v->line);
                    free(at);
                    char *nv = emit_instrf(g, type_prim(TY_INT),
                                           "add i64 %s, 1", ic);
                    free(ic);
                    EMIT(g, "  store i64 %s, i64* %s\n", nv, iv);
                    free(nv);
                    EMIT(g, "  br label %%L%d\n", lc);
                    EMIT(g, "L%d:\n", le);
                    EMIT(g, "  call void @lume_srv_json_arr_end(i8** %%p1, "
                            "i64* %%p2)\n");
                    free(iv);
                } else {
                    free(vv.v);
                    ERRX(g, "line %zu: native server: map value must be int, "
                            "string or bool", v->line);
                }
                free(vv.v);
            }
        }
        EMIT(g, "  call void @lume_srv_json_end(i8** %%p1, i64* %%p2)\n");
        EMIT(g, "  store i32 1, i32* %%p3\n");
        EMIT(g, "  ret void\n");
        return;
    }

    /* String-valued expression -> plain text. The length is unknown at
     * compile time (concatenations, str(), ...), so out_len = -1 asks the
     * runtime to strlen the buffer. */
    {
        Val sv = cg_expr(g, e);
        if (!sv.v) { free(sv.v);
            ERRX(g, "line %zu: native server: cannot evaluate handler return",
                 n->line); }
        if (sv.ty && sv.ty->kind == TY_STRING) {
            EMIT(g, "  store i8* %s, i8** %%p1\n", sv.v);
            EMIT(g, "  store i64 -1, i64* %%p2\n");
            EMIT(g, "  store i32 0, i32* %%p3\n");
            free(sv.v);
            EMIT(g, "  ret void\n");
            return;
        }
        if (sv.ty && sv.ty->kind == TY_STRUCT) {
            Val s = sv;
            sv = (Val){ NULL, NULL, 0 };   /* cg_json_struct frees it */
            cg_json_struct(g, s, n->line);
            EMIT(g, "  store i32 1, i32* %%p3\n");
            EMIT(g, "  ret void\n");
            return;
        }
        free(sv.v);
    }

    ERRX(g, "line %zu: native server: handler must return a string or a map "
            "literal", n->line);
}

/* The one shape every text-backend `define` takes. `sym` is the LLVM symbol
 * (L_<name> for a named function, the mangled __lume_clo_N for a closure);
 * `has_cap` prepends the closure-context parameter a lambda's define carries
 * and a direct call site passes i8* null (or the loaded .cap) into.
 *
 * Everything else — parameter slots, the entry-block alloca pass, the
 * terminator fallback — is byte-for-byte what cg_function always did, because
 * a closure body is a function body and there is no second emitter to keep in
 * step. */

