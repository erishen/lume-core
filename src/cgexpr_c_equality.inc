/* cgexpr_c_equality.inc — codegen_expr.c 的片段：相等比较发射：cg_val_eq（标量/字符串）与 cg_struct_eq（逐字段）
 *
 *  codegen_expr.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_expr.c, build/codegen_expr.o 要重建 —— 见
 *  Makefile 的 CGEXPR_INCS。
 */

static char *cg_val_eq(CG *g, Val a, Val b, bool ne, size_t line)
{
    Type *boolty = type_prim(TY_BOOL);
    TypeKind ak = a.ty ? a.ty->kind : TY_ANY;
    TypeKind bk = b.ty ? b.ty->kind : TY_ANY;
    bool a_ctr = ak == TY_LIST || ak == TY_STRUCT ||
                 ak == TY_ENUM || ak == TY_RESULT;
    bool b_ctr = bk == TY_LIST || bk == TY_STRUCT ||
                 bk == TY_ENUM || bk == TY_RESULT;
    bool a_ptr = a_ctr || ak == TY_STRING || ak == TY_FUNC ||
                 ak == TY_NULL || ak == TY_ANY;
    bool b_ptr = b_ctr || bk == TY_STRING || bk == TY_FUNC ||
                 bk == TY_NULL || bk == TY_ANY;
    bool a_named = ak == TY_STRUCT && a.ty->name &&
                   sdef_find(&g->structs, a.ty->name) != NULL;
    bool b_named = bk == TY_STRUCT && b.ty->name &&
                   sdef_find(&g->structs, b.ty->name) != NULL;
    /* lume_str_eq/lume_value_eq/lume_any_eq answer 1 for "equal", so ==
     * tests the call against 0 with `ne` and != with `eq`. The direct
     * operand comparisons (bool, null, func, numerics) keep the predicate
     * the operator spells — flipping those would answer `null == null`
     * with "the pointers differ". */
    const char *cmp = ne ? "eq" : "ne";
    const char *idc = ne ? "ne" : "eq";
    char *r = NULL;

    if (a_named && b_named)
        return cg_struct_eq(g, a, b, ne, line);

    if (a_named != b_named) {
        /* A typed aggregate against an i8* heap map (a map literal that
         * matched no declared type, or a map-typed value): no runtime bridge
         * between the two representations exists, and the interpreter would
         * answer by comparing contents. Refuse here rather than emit an icmp
         * whose operands clang rejects with a line number inside the .ll. */
        free(a.v); free(b.v);
        ERR(g, "line %zu: '%s' between %s and %s is not supported "
               "by the native backend yet",
            line, ne ? "!=" : "==", src_type_name(a.ty), src_type_name(b.ty));
    }

    if (ak == TY_STRING && bk == TY_STRING) {
        /* String equality is a byte comparison — the interpreter's
         * values_equal walks the bytes. An icmp here would compare two i8*
         * pointers, which agrees by pointer-luck at best and answers `false`
         * for the same text in two literals. Only ==/!= carry string
         * semantics; the relational spellings keep the pointer order they
         * always had (matched by the libLLVM backend, which does the same). */
        char *eq64 = emit_instrf(g, type_prim(TY_INT),
                                 "call i64 @lume_str_eq(i8* %s, i8* %s)",
                                 a.v, b.v);
        if (!eq64) { free(a.v); free(b.v); return NULL; }
        r = emit_instrf(g, boolty, "icmp %s i64 %s, 0", cmp, eq64);
        free(eq64);
    }
    else if (ak == TY_BOOL && bk == TY_BOOL) {
        /* bool == bool was spelled `icmp eq i64` on two i1 values, which
         * clang rejects outright ("constant expression type mismatch: got
         * type 'i1' but expected 'i64'"). Compare as i1 — the libLLVM
         * backend's builder never had the problem, so this is also a
         * text-vs-llvm parity fix. */
        r = emit_instrf(g, boolty, "icmp %s i1 %s, %s", idc, a.v, b.v);
    }
    else if (a_ctr && b_ctr) {
        /* Structural equality (SPEC 1.8): rt.c walks the slots — list length
         * plus element-wise recursion, map key sets plus values, order
         * independent. The icmp that used to live here compared two i8*
         * pointers, so `[1,2] == [1,2]` answered false on every backend. */
        char *eq64 = emit_instrf(g, type_prim(TY_INT),
                                 "call i64 @lume_value_eq(i8* %s, i8* %s)",
                                 a.v, b.v);
        if (!eq64) { free(a.v); free(b.v); return NULL; }
        r = emit_instrf(g, boolty, "icmp %s i64 %s, 0", cmp, eq64);
        free(eq64);
    }
    else if (ak == TY_ANY && (bk == TY_INT || bk == TY_FLOAT ||
                              bk == TY_BOOL || bk == TY_STRING)) {
        /* An untyped value (a json()/sql_query() cell) against a scalar
         * literal: the scalar is an IR scalar, not an i8*, so it must be
         * boxed by the runtime before the tag-aware comparison. Mirrors
         * llvm_cg_expr.inc. */
        const char *fn = bk == TY_FLOAT ? "lume_any_eq_f64" :
                         bk == TY_STRING ? "lume_any_eq_str" :
                         "lume_any_eq_i64";
        /* A bool literal is an i1, but lume_any_eq_i64 takes i64 — widen
         * first (get(r,"ok",false) == true lands here via an any cell). */
        if (bk == TY_BOOL) {
            char *w = emit_instrf(g, type_prim(TY_INT),
                                  "zext i1 %s to i64", b.v);
            free(b.v); b.v = w;
            if (!b.v) { free(a.v); return NULL; }
        }
        char *eq64 = emit_instrf(g, type_prim(TY_INT),
                                 "call i64 @%s(i8* %s, %s %s)", fn, a.v,
                                 bk == TY_FLOAT ? "double" :
                                 bk == TY_STRING ? "i8*" : "i64", b.v);
        if (!eq64) { free(a.v); free(b.v); return NULL; }
        r = emit_instrf(g, boolty, "icmp %s i64 %s, 0", cmp, eq64);
        free(eq64);
    }
    else if (bk == TY_ANY && (ak == TY_INT || ak == TY_FLOAT ||
                              ak == TY_BOOL || ak == TY_STRING)) {
        /* Mirror of the above with the any on the left. */
        const char *fn = ak == TY_FLOAT ? "lume_any_eq_f64" :
                         ak == TY_STRING ? "lume_any_eq_str" :
                         "lume_any_eq_i64";
        if (ak == TY_BOOL) {
            char *w = emit_instrf(g, type_prim(TY_INT),
                                  "zext i1 %s to i64", a.v);
            free(a.v); a.v = w;
            if (!a.v) { free(b.v); return NULL; }
        }
        char *eq64 = emit_instrf(g, type_prim(TY_INT),
                                 "call i64 @%s(i8* %s, %s %s)", fn, b.v,
                                 ak == TY_FLOAT ? "double" :
                                 ak == TY_STRING ? "i8*" : "i64", a.v);
        if (!eq64) { free(a.v); free(b.v); return NULL; }
        r = emit_instrf(g, boolty, "icmp %s i64 %s, 0", cmp, eq64);
        free(eq64);
    }
    else if ((ak == TY_ANY && b_ptr) || (bk == TY_ANY && a_ptr)) {
        /* An any against an i8*-lowered value: the runtime probes the kind —
         * two containers structurally, a container against a non-container
         * never equal, otherwise bytes (which is what the interpreter's
         * values_equal answers for the same pair). `get(m, k) == null` lands
         * here too and used to emit an icmp with a ptr operand, which clang
         * rejects. */
        char *eq64 = emit_instrf(g, type_prim(TY_INT),
                                 "call i64 @lume_any_eq(i8* %s, i8* %s)",
                                 a.v, b.v);
        if (!eq64) { free(a.v); free(b.v); return NULL; }
        r = emit_instrf(g, boolty, "icmp %s i64 %s, 0", cmp, eq64);
        free(eq64);
    }
    else if ((ak == TY_NULL || bk == TY_NULL) && a_ptr && b_ptr) {
        /* null against another i8*-lowered value is pointer identity:
         * `x == null` for a string or container asks "is it the null
         * pointer", which is exactly this — and the only form the native side
         * can express, since it refuses to build a null scalar at all. */
        r = emit_instrf(g, boolty, "icmp %s i8* %s, %s", idc, a.v, b.v);
    }
    else if (ak == TY_FUNC && bk == TY_FUNC) {
        /* Function values compare by identity — the interpreter's
         * values_equal answers true only for the same object. */
        r = emit_instrf(g, boolty, "icmp %s i8* %s, %s", idc, a.v, b.v);
    }
    else if ((ak == TY_INT || ak == TY_FLOAT || ak == TY_BOOL) &&
             (bk == TY_INT || bk == TY_FLOAT || bk == TY_BOOL)) {
        /* Numeric (and bool) equality: `get(m,"ok",false) == true` compares
         * an int slot with a bool literal — widen the i1 to i64 first.
         * cg_binary's promotion already widened mixed int/float to double. */
        if (ak == TY_FLOAT || bk == TY_FLOAT) {
            if (ak == TY_BOOL) {
                char *w = emit_instrf(g, type_prim(TY_INT), "zext i1 %s to i64", a.v);
                free(a.v); a.v = w;
                if (!a.v) { free(b.v); return NULL; }
            }
            if (bk == TY_BOOL) {
                char *w = emit_instrf(g, type_prim(TY_INT), "zext i1 %s to i64", b.v);
                free(b.v); b.v = w;
                if (!b.v) { free(a.v); return NULL; }
            }
            if (ak != TY_FLOAT) {
                char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                      "sitofp i64 %s to double", a.v);
                free(a.v); a.v = w;
                if (!a.v) { free(b.v); return NULL; }
            }
            if (bk != TY_FLOAT) {
                char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                      "sitofp i64 %s to double", b.v);
                free(b.v); b.v = w;
                if (!b.v) { free(a.v); return NULL; }
            }
            r = emit_instrf(g, boolty, "fcmp %s double %s, %s",
                            ne ? "one" : "oeq", a.v, b.v);
        } else {
            if (ak == TY_BOOL) {
                char *w = emit_instrf(g, type_prim(TY_INT), "zext i1 %s to i64", a.v);
                free(a.v); a.v = w;
                if (!a.v) { free(b.v); return NULL; }
            }
            if (bk == TY_BOOL) {
                char *w = emit_instrf(g, type_prim(TY_INT), "zext i1 %s to i64", b.v);
                free(b.v); b.v = w;
                if (!b.v) { free(a.v); return NULL; }
            }
            r = emit_instrf(g, boolty, "icmp %s i64 %s, %s", idc, a.v, b.v);
        }
    }
    else {
        /* Whatever is left is a shape the checker's any-wildcard let through
         * but no lowering exists for (any against a scalar, null against a
         * scalar). Refuse here instead of emitting an icmp whose operands
         * clang rejects with a line number inside the generated .ll. */
        free(a.v); free(b.v);
        ERR(g, "line %zu: '%s' between %s and %s is not supported "
               "by the native backend yet",
            line, ne ? "!=" : "==", src_type_name(a.ty), src_type_name(b.ty));
    }

    free(a.v); free(b.v);
    return r;
}

static char *cg_struct_eq(CG *g, Val a, Val b, bool ne, size_t line)
{
    Type *boolty = type_prim(TY_BOOL);
    SDef *sa = sdef_find(&g->structs, a.ty->name);
    SDef *sb = sdef_find(&g->structs, b.ty->name);

    /* bj[i] is sb's index for sa's field i, or -1 when the name is absent.
     * A field-set mismatch is a well-formed question with the answer "not
     * equal" — the interpreter says the same about two maps with different
     * key sets. */
    int *bj = NULL;
    if (sa && sb && sa->count == sb->count) {
        bj = (int *)xmalloc((size_t)sa->count * sizeof *bj);
        for (int i = 0; i < sa->count; i++) {
            bj[i] = -1;
            for (int j = 0; j < sb->count; j++)
                if (strcmp(sb->names[j], sa->names[i]) == 0) { bj[i] = j; break; }
        }
        for (int i = 0; i < sa->count; i++)
            if (bj[i] < 0) { free(bj); bj = NULL; break; }
    }
    if (!bj) {
        free(a.v); free(b.v);
        return xstrdup(ne ? "true" : "false");
    }

    struct_addr(g, &a);
    struct_addr(g, &b);
    const char *at = llvm_type_of(a.ty);
    const char *bt = llvm_type_of(b.ty);
    if (!at || !bt || !a.v || !b.v) {
        free(bj); free(a.v); free(b.v);
        ERR(g, "line %zu: cannot compare these struct values", line);
    }

    char *acc = xstrdup("true");
    for (int i = 0; i < sa->count; i++) {
        int j = bj[i];
        Type *fty = sa->types[i];
        Type *gty = sb->types[j];
        const char *flt = llvm_type_of(fty);
        const char *glt = llvm_type_of(gty);
        if (!flt || !glt) {
            free(acc); free(bj); free(a.v); free(b.v);
            ERR(g, "line %zu: field '%s' has no codegen type", line, sa->names[i]);
        }

        /* Two indices: the leading 0 walks the pointer to the struct, the
         * second is the field — omitting it turns the subscript into an
         * array index (cg_member carries the same warning). */
        char *pa = emit_instrf(g, a.ty,
                               "getelementptr inbounds %s, %s* %s, i32 0, i32 %d",
                               at, at, a.v, i);
        char *pb = emit_instrf(g, b.ty,
                               "getelementptr inbounds %s, %s* %s, i32 0, i32 %d",
                               bt, bt, b.v, j);
        if (!pa || !pb) {
            free(pa); free(pb); free(acc); free(bj); free(a.v); free(b.v);
            ERR(g, "line %zu: cannot compare field '%s'", line, sa->names[i]);
        }

        Val fa = val_take(fty, emit_instrf(g, fty, "load %s, %s* %s",
                                           flt, flt, pa));
        Val fb = val_take(gty, emit_instrf(g, gty, "load %s, %s* %s",
                                           glt, glt, pb));
        free(pa); free(pb);
        /* A nested struct arrives as an aggregate *value* — tag it so
         * struct_addr knows to give it a slot before the recursive compare
         * GEPs into it (cg_var hands out references instead: agg already 0
         * and v already an address, which struct_addr leaves alone). */
        if (flt[0] == '%') fa.agg = 1;
        if (glt[0] == '%') fb.agg = 1;
        if (!fa.v || !fb.v) {
            free(fa.v); free(fb.v); free(acc); free(bj); free(a.v); free(b.v);
            ERR(g, "line %zu: cannot read field '%s'", line, sa->names[i]);
        }

        char *fe = cg_val_eq(g, fa, fb, false, line);
        if (!fe) {
            free(acc); free(bj); free(a.v); free(b.v);
            return NULL;   /* g->err already set by cg_val_eq */
        }
        char *nx = emit_instrf(g, boolty, "and i1 %s, %s", acc, fe);
        free(acc); free(fe);
        if (!nx) {
            free(bj); free(a.v); free(b.v);
            ERR(g, "line %zu: cannot compare these struct values", line);
        }
        acc = nx;
    }
    free(bj); free(a.v); free(b.v);

    if (!ne) return acc;
    char *out = emit_instrf(g, boolty, "xor i1 %s, true", acc);
    free(acc);
    if (!out) ERR(g, "line %zu: cannot negate struct comparison", line);
    return out;
}
