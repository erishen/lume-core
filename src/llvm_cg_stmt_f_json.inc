/* Emit one JSON value from a struct field already loaded into `fv`. */
static void llvm_json_field_val(CG *g, Type *ft, LLVMValueRef fv,
                                LLVMTypeRef p3s[3], LLVMTypeRef p3i[3],
                                LLVMTypeRef p3f[3], size_t line)
{
    if (ft->kind == TY_STRING) {
        LLVMValueRef sv3[3] = { g->hout, g->hlen, fv };
        LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p3s, 3, 0),
                       rt_decl(g, "lume_srv_json_str", g->void_ty, p3s, 3),
                       sv3, 3, "");
    } else if (ft->kind == TY_INT) {
        LLVMValueRef iv[3] = { g->hout, g->hlen, fv };
        LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p3i, 3, 0),
                       rt_decl(g, "lume_srv_json_int", g->void_ty, p3i, 3),
                       iv, 3, "");
    } else if (ft->kind == TY_BOOL) {
        LLVMValueRef z = LLVMBuildZExt(g->ab, fv, g->i64, "jz");
        LLVMValueRef iv[3] = { g->hout, g->hlen, z };
        LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p3i, 3, 0),
                       rt_decl(g, "lume_srv_json_int", g->void_ty, p3i, 3),
                       iv, 3, "");
    } else if (ft->kind == TY_FLOAT) {
        LLVMValueRef fv3[3] = { g->hout, g->hlen, fv };
        LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p3f, 3, 0),
                       rt_decl(g, "lume_srv_json_float", g->void_ty,
                               p3f, 3), fv3, 3, "");
    } else {
        ERRX(g, "line %zu: field must be a scalar to serialise", line);
    }
}

/* Serialise a struct (map-shaped) value as a JSON object — the LLVM mirror
 * of codegen_stmt.c's cg_json_struct: begin, each declared field as a key +
 * value dispatched on its codegen type, end. A named struct is a raw GEP
 * object; an anonymous one is a runtime map read through the map getters.
 * Container fields error. */
static void llvm_json_struct(CG *g, Val sv, size_t line)
{
    Type *st = sv.ty;
    if (!st || st->kind != TY_STRUCT)
        ERRX(g, "line %zu: cannot serialise non-struct", line);
    LLVMTypeRef p2[2] = { LLVMPointerType(g->i8ptr, 0),
                          LLVMPointerType(g->i64, 0) };
    LLVMTypeRef p3s[3] = { p2[0], p2[1], g->i8ptr };
    LLVMTypeRef p3i[3] = { p2[0], p2[1], g->i64 };
    LLVMTypeRef p3f[3] = { p2[0], p2[1], g->dbl };
    LLVMValueRef v2[2] = { g->hout, g->hlen };
    LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p2, 2, 0),
                   rt_decl(g, "lume_srv_json_begin", g->void_ty, p2, 2),
                   v2, 2, "");
    if (!st->name) {
        for (int i = 0; i < st->count; i++) {
            LLVMValueRef kc = LLVMBuildGlobalStringPtr(g->ab, st->names[i], "jk");
            LLVMValueRef k3[3] = { g->hout, g->hlen, kc };
            LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p3s, 3, 0),
                           rt_decl(g, "lume_srv_json_key", g->void_ty, p3s, 3),
                           k3, 3, "");
            Type *ft = st->types[i];
            const char *gfn = map_get_fn(ft);
            if (!gfn)
                ERRX(g, "line %zu: field '%s' has no codegen type",
                     line, st->names[i]);
            LLVMTypeRef rty = ft->kind == TY_FLOAT ? g->dbl :
                              ft->kind == TY_STRING ? g->i8ptr : g->i64;
            LLVMValueRef dflt = ft->kind == TY_FLOAT ?
                                LLVMConstReal(g->dbl, 0.0) :
                                ft->kind == TY_STRING ?
                                LLVMConstNull(g->i8ptr) :
                                LLVMConstInt(g->i64, 0, 0);
            LLVMTypeRef pg[3] = { g->i8ptr, g->i8ptr, rty };
            LLVMValueRef fv = LLVMBuildCall2(g->ab,
                                LLVMFunctionType(rty, pg, 3, 0),
                                rt_decl(g, gfn, rty, pg, 3),
                                (LLVMValueRef[]){ sv.v, kc, dflt }, 3, "jf");
            llvm_json_field_val(g, ft, fv, p3s, p3i, p3f, line);
        }
        LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p2, 2, 0),
                       rt_decl(g, "lume_srv_json_end", g->void_ty, p2, 2),
                       v2, 2, "");
        return;
    }
    struct_addr(g, &sv);
    LLVMTypeRef stt = ty_of(g, st);
    if (!stt)
        ERRX(g, "line %zu: struct '%s' has no codegen type", line, st->name);
    for (int i = 0; i < st->count; i++) {
        LLVMValueRef kc = LLVMBuildGlobalStringPtr(g->ab, st->names[i], "jk");
        LLVMValueRef k3[3] = { g->hout, g->hlen, kc };
        LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p3s, 3, 0),
                       rt_decl(g, "lume_srv_json_key", g->void_ty, p3s, 3),
                       k3, 3, "");
        Type *ft = st->types[i];
        LLVMValueRef gep = LLVMBuildStructGEP2(g->ab, stt, sv.v,
                                               (unsigned)i, "fgep");
        LLVMValueRef fv = LLVMBuildLoad2(g->ab,
                                         LLVMStructGetTypeAtIndex(stt, i),
                                         gep, "fl");
        llvm_json_field_val(g, ft, fv, p3s, p3i, p3f, line);
    }
    LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p2, 2, 0),
                   rt_decl(g, "lume_srv_json_end", g->void_ty, p2, 2),
                   v2, 2, "");
}

