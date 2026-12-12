/* return in a native handler: string -> plain text, map literal -> JSON.
 * Mirrors codegen_stmt.c's cg_handler_ret — the response is written through
 * the FFI pointers hout/hlen/hjson (the handler's p1/p2/p3). */
static void cg_handler_ret(CG *g, Node *n)
{
    Node *e = n->as.ret.expr;
    if (!e) { if (!DONE(g->cur)) LLVMBuildRetVoid(g->ab); return; }

    if (e->type == N_MAP_LIT) {
        LLVMTypeRef p2[2] = { LLVMPointerType(g->i8ptr, 0),
                              LLVMPointerType(g->i64, 0) };
        /* The value helpers differ in their third parameter: str takes an
         * i8*, int an i64, bool an i32 (mirrors the text declare block in
         * codegen_call.c). */
        LLVMTypeRef p3s[3] = { LLVMPointerType(g->i8ptr, 0),
                               LLVMPointerType(g->i64, 0), g->i8ptr };
        LLVMTypeRef p3i[3] = { LLVMPointerType(g->i8ptr, 0),
                               LLVMPointerType(g->i64, 0), g->i64 };
        LLVMTypeRef p3b[3] = { LLVMPointerType(g->i8ptr, 0),
                               LLVMPointerType(g->i64, 0), g->i32 };
        LLVMTypeRef v2ty = LLVMFunctionType(g->void_ty, p2, 2, 0);
        LLVMTypeRef vsty = LLVMFunctionType(g->void_ty, p3s, 3, 0);
        LLVMTypeRef vity = LLVMFunctionType(g->void_ty, p3i, 3, 0);
        LLVMTypeRef vbty = LLVMFunctionType(g->void_ty, p3b, 3, 0);
        LLVMValueRef v2[2] = { g->hout, g->hlen };
        LLVMBuildCall2(g->ab, v2ty, rt_decl(g, "lume_srv_json_begin",
                                            g->void_ty, p2, 2), v2, 2, "");
        for (int i = 0; i < e->as.map.count; i++) {
            LLVMValueRef kc = LLVMBuildGlobalStringPtr(g->ab,
                                                       e->as.map.keys[i], "jk");
            LLVMValueRef k3[3] = { g->hout, g->hlen, kc };
            LLVMBuildCall2(g->ab, vsty, rt_decl(g, "lume_srv_json_key",
                                                g->void_ty, p3s, 3), k3, 3, "");
            Node *v = e->as.map.vals[i];
            if (v->type == N_LITERAL && v->as.lit.kind == LIT_STR) {
                const char *vt = v->as.lit.text;
                size_t vl = (size_t)v->as.lit.len;
                if (vl >= 2 && vt[0] == '"' && vt[vl - 1] == '"') { vt++; vl -= 2; }
                char buf[1024];
                if (vl >= sizeof buf) vl = sizeof buf - 1;
                memcpy(buf, vt, vl); buf[vl] = '\0';
                LLVMValueRef sc = LLVMBuildGlobalStringPtr(g->ab, buf, "js");
                LLVMValueRef sv[3] = { g->hout, g->hlen, sc };
                LLVMBuildCall2(g->ab, vsty, rt_decl(g, "lume_srv_json_str",
                                                    g->void_ty, p3s, 3), sv, 3, "");
            } else if (v->type == N_LITERAL &&
                       (v->as.lit.kind == LIT_TRUE ||
                        v->as.lit.kind == LIT_FALSE)) {
                LLVMValueRef bv[3] = { g->hout, g->hlen,
                    LLVMConstInt(g->i32, v->as.lit.kind == LIT_TRUE ? 1 : 0, 0) };
                LLVMBuildCall2(g->ab, vbty, rt_decl(g, "lume_srv_json_bool",
                                                    g->void_ty, p3b, 3), bv, 3, "");
            } else if (v->type == N_LITERAL && v->as.lit.kind == LIT_NUM &&
                       !v->as.lit.is_float) {
                LLVMValueRef iv[3] = { g->hout, g->hlen,
                    LLVMConstInt(g->i64, (unsigned long long)v->as.lit.inum, 0) };
                LLVMBuildCall2(g->ab, vity, rt_decl(g, "lume_srv_json_int",
                                                    g->void_ty, p3i, 3), iv, 3, "");
            } else {
                Val vv = cg_expr(g, v);
                if (!vv.v)
                    ERRX(g, "line %zu: cannot serialise map value", v->line);
                if (vv.ty && vv.ty->kind == TY_INT) {
                    LLVMValueRef iv[3] = { g->hout, g->hlen, vv.v };
                    LLVMBuildCall2(g->ab, vity, rt_decl(g, "lume_srv_json_int",
                                                        g->void_ty, p3i, 3), iv, 3, "");
                } else if (vv.ty && vv.ty->kind == TY_STRING) {
                    LLVMValueRef sv[3] = { g->hout, g->hlen, vv.v };
                    LLVMBuildCall2(g->ab, vsty, rt_decl(g, "lume_srv_json_str",
                                                        g->void_ty, p3s, 3), sv, 3, "");
                } else if (vv.ty && vv.ty->kind == TY_BOOL) {
                    LLVMValueRef z = LLVMBuildZExt(g->ab, vv.v, g->i32, "jb");
                    LLVMValueRef bv[3] = { g->hout, g->hlen, z };
                    LLVMBuildCall2(g->ab, vbty, rt_decl(g, "lume_srv_json_bool",
                                                        g->void_ty, p3b, 3), bv, 3, "");
                } else if (vv.ty && vv.ty->kind == TY_FLOAT) {
                    LLVMTypeRef p3f[3] = { p2[0], p2[1], g->dbl };
                    LLVMValueRef fv[3] = { g->hout, g->hlen, vv.v };
                    LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p3f, 3, 0),
                                   rt_decl(g, "lume_srv_json_float",
                                           g->void_ty, p3f, 3), fv, 3, "");
                } else if (vv.ty && vv.ty->kind == TY_STRUCT) {
                    Val s = vv;
                    vv = (Val){ NULL, NULL };
                    llvm_json_struct(g, s, v->line);
                } else if (vv.ty && vv.ty->kind == TY_LIST) {
                    /* array: [ sep elem sep elem ... ] — iterate the list
                     * with lume_list_len / lume_list_at_*; scalar elements
                     * only (mirrors codegen_stmt.c's branch). */
                    Type *et = vv.ty->elem;
                    const char *atfn = list_at_fn(et);
                    if (!atfn)
                        ERRX(g, "line %zu: native server: list element has no "
                                "codegen type", v->line);
                    LLVMTypeRef atrt_ty = et && et->kind == TY_STRING ? g->i8ptr :
                                          et && et->kind == TY_FLOAT ? g->dbl :
                                          g->i64;
                    LLVMBasicBlockRef cur = LLVMGetInsertBlock(g->ab);
                    LLVMValueRef fnv = LLVMGetBasicBlockParent(cur);
                    LLVMBasicBlockRef lc = LLVMAppendBasicBlockInContext(g->ctx, fnv, "ljc");
                    LLVMBasicBlockRef lb = LLVMAppendBasicBlockInContext(g->ctx, fnv, "ljb");
                    LLVMBasicBlockRef le = LLVMAppendBasicBlockInContext(g->ctx, fnv, "lje");
                    LLVMValueRef iv = LLVMBuildAlloca(g->ab, g->i64, "jiv");
                    LLVMBuildStore(g->ab, LLVMConstInt(g->i64, 0, 0), iv);
                    LLVMTypeRef p2b[2] = { p2[0], p2[1] };
                    LLVMValueRef v2b[2] = { g->hout, g->hlen };
                    LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p2b, 2, 0),
                                   rt_decl(g, "lume_srv_json_arr_begin",
                                           g->void_ty, p2b, 2), v2b, 2, "");
                    LLVMBuildBr(g->ab, lc);
                    LLVMPositionBuilderAtEnd(g->ab, lc);
                    LLVMValueRef ic = LLVMBuildLoad2(g->ab, g->i64, iv, "ji");
                    LLVMTypeRef p1l[1] = { g->i8ptr };
                    LLVMValueRef ln = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(g->i64, p1l, 1, 0),
                                        rt_decl(g, "lume_list_len", g->i64,
                                                p1l, 1),
                                        (LLVMValueRef[]){ vv.v }, 1, "jl");
                    LLVMValueRef cm = LLVMBuildICmp(g->ab, LLVMIntSLT, ic, ln,
                                                    "jcmp");
                    LLVMBuildCondBr(g->ab, cm, lb, le);
                    LLVMPositionBuilderAtEnd(g->ab, lb);
                    LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p2b, 2, 0),
                                   rt_decl(g, "lume_srv_json_arr_sep",
                                           g->void_ty, p2b, 2), v2b, 2, "");
                    LLVMTypeRef pat[2] = { g->i8ptr, g->i64 };
                    LLVMValueRef at = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(atrt_ty, pat, 2, 0),
                                        rt_decl(g, atfn, atrt_ty, pat, 2),
                                        (LLVMValueRef[]){ vv.v, ic }, 2, "je");
                    if (et && et->kind == TY_STRING) {
                        LLVMValueRef sv3[3] = { g->hout, g->hlen, at };
                        LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p3s, 3, 0),
                                       rt_decl(g, "lume_srv_json_str",
                                               g->void_ty, p3s, 3), sv3, 3, "");
                    } else if (et && (et->kind == TY_INT || et->kind == TY_BOOL)) {
                        LLVMValueRef iv3[3] = { g->hout, g->hlen, at };
                        LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p3i, 3, 0),
                                       rt_decl(g, "lume_srv_json_int",
                                               g->void_ty, p3i, 3), iv3, 3, "");
                    } else if (et && et->kind == TY_FLOAT) {
                        LLVMTypeRef p3f[3] = { p2[0], p2[1], g->dbl };
                        LLVMValueRef fv3[3] = { g->hout, g->hlen, at };
                        LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p3f, 3, 0),
                                       rt_decl(g, "lume_srv_json_float",
                                               g->void_ty, p3f, 3), fv3, 3, "");
                    } else {
                        ERRX(g, "line %zu: native server: list element must "
                                "be a scalar", v->line);
                    }
                    LLVMValueRef nv = LLVMBuildAdd(g->ab, ic,
                                                   LLVMConstInt(g->i64, 1, 0), "jn");
                    LLVMBuildStore(g->ab, nv, iv);
                    LLVMBuildBr(g->ab, lc);
                    LLVMPositionBuilderAtEnd(g->ab, le);
                    LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p2b, 2, 0),
                                   rt_decl(g, "lume_srv_json_arr_end",
                                           g->void_ty, p2b, 2), v2b, 2, "");
                } else {
                    ERRX(g, "line %zu: native server: map value must be int, "
                            "string or bool", v->line);
                }
            }
        }
        LLVMValueRef ev[2] = { g->hout, g->hlen };
        LLVMBuildCall2(g->ab, v2ty, rt_decl(g, "lume_srv_json_end",
                                            g->void_ty, p2, 2), ev, 2, "");
        LLVMBuildStore(g->ab, LLVMConstInt(g->i32, 1, 0), g->hjson);
        if (!DONE(g->cur)) LLVMBuildRetVoid(g->ab);
        return;
    }

    /* String-valued expression -> plain text. The length is unknown at
     * compile time (concatenations, str(), ...), so out_len = -1 asks the
     * runtime to strlen the buffer. */
    Val sv = cg_expr(g, e);
    if (sv.ty && sv.ty->kind == TY_STRING) {
        LLVMBuildStore(g->ab, sv.v, g->hout);
        LLVMBuildStore(g->ab, LLVMConstInt(g->i64, -1, 1), g->hlen);
        LLVMBuildStore(g->ab, LLVMConstInt(g->i32, 0, 0), g->hjson);
        if (!DONE(g->cur)) LLVMBuildRetVoid(g->ab);
        return;
    }
    if (sv.ty && sv.ty->kind == TY_STRUCT) {
        Val s = sv;
        sv = (Val){ NULL, NULL };
        llvm_json_struct(g, s, n->line);
        LLVMBuildStore(g->ab, LLVMConstInt(g->i32, 1, 0), g->hjson);
        if (!DONE(g->cur)) LLVMBuildRetVoid(g->ab);
        return;
    }

    ERRX(g, "line %zu: native server: handler must return a string or a map "
            "literal", n->line);
}
