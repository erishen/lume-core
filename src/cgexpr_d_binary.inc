/* cgexpr_d_binary.inc — codegen_expr.c 的片段：二元与三目：cg_binary / cg_ternary / handler 的 req、query 字段
 *
 *  codegen_expr.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_expr.c, build/codegen_expr.o 要重建 —— 见
 *  Makefile 的 CGEXPR_INCS。
 */

static Val cg_binary(CG *g, Node *n)
{
    /* == / != against a named struct: when the *other* operand is statically a
     * named struct, pin it as the expect type while both operands evaluate, so
     * `p == { x: 1, y: 2 }` rebuilds the literal as a %P aggregate and
     * cg_val_eq sees named-vs-named — the content comparison the interpreter
     * answers. Only a literal consults expect; a variable or member read
     * ignores it. Never active for and/or (their operands are bools and the
     * short-circuit block below returns mid-way). */
    Type *named_side = NULL;
    if (n->as.binary.op == OP_EQ || n->as.binary.op == OP_NE) {
        Type *lt = infer_node_type(g, n->as.binary.left);
        Type *rt = infer_node_type(g, n->as.binary.right);
        if (lt && lt->kind == TY_STRUCT && lt->name &&
            sdef_find(&g->structs, lt->name))
            named_side = lt;
        else if (rt && rt->kind == TY_STRUCT && rt->name &&
                 sdef_find(&g->structs, rt->name))
            named_side = rt;
    }
    Type *saved_exp = g->expect;
    if (named_side) g->expect = named_side;

    Val a = cg_expr(g, n->as.binary.left);
    Type *boolty = type_prim(TY_BOOL);

    /* `and`/`or` short-circuit, so the right operand must not be emitted yet —
     * `x != 0 and 10 / x > 1` has to skip the division entirely. The result is
     * parked in an alloca instead of a phi, which is what this emitter does
     * for every other local too. */
    if (n->as.binary.op == OP_AND || n->as.binary.op == OP_OR) {
        if (!a.v) ERRV(g, "line %zu: bad logical operands", n->line);
        bool is_and = n->as.binary.op == OP_AND;

        /* Three labels, each written exactly once. AND can only answer `true`
         * from the right operand, OR can only answer `true` from the left one,
         * so the short path stores a constant instead of merely swapping the
         * branch target: `true or 1/0` has to read `true`, never "the value of
         * 1/0", and the right operand is not even emitted on that path.
         * Note the join is a label of its own -- reusing the short-path label
         * for both the fallthrough and the branch back would emit the same
         * block twice and clang rejects it as a terminator in the middle. */
        int lj = g->lid, ls = g->lid + 1, ll = g->lid + 2;
        g->lid += 3;

        char res[64];
        snprintf(res, sizeof res, "%%lb%d", g->tid++);
        /* Same latitude as the for-in index: an alloca anywhere in the
         * function is legal, it only has to dominate the loads of it. */
        EMIT(g, "  %s = alloca i1\n", res);
        EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n",
             a.v, is_and ? ll : ls, is_and ? ls : ll);

        /* short path: the left operand already decides the answer */
        EMIT(g, "L%d:\n", ls);
        EMIT(g, "  store i1 %s, i1* %s\n", is_and ? "false" : "true", res);
        EMIT(g, "  br label %%L%d\n", lj);

        /* long path: evaluate the right operand */
        EMIT(g, "L%d:\n", ll);
        Val b = cg_expr(g, n->as.binary.right);
        if (!b.v) { free(a.v); ERRV(g, "line %zu: bad logical operands", n->line); }
        EMIT(g, "  store i1 %s, i1* %s\n", b.v, res);
        free(b.v);
        EMIT(g, "  br label %%L%d\n", lj);

        EMIT(g, "L%d:\n", lj);
        char *r = emit_instrf(g, boolty, "load i1, i1* %s", res);
        free(a.v);
        if (!r) ERRV(g, "line %zu: bad logical operands", n->line);
        return val_take(boolty, r);
    }

    Val b = cg_expr(g, n->as.binary.right);
    if (named_side) g->expect = saved_exp;

    /* Promote both operands to the arithmetic type *before* emitting anything:
     * `x / 2` with x: float must not become `fdiv double %x, 2`, because that
     * bare `2` is an i64 constant and the instruction would be rejected.
     * == / != are excluded: they go to cg_val_eq, where an any against a
     * float is answered by lume_any_eq probing the runtime kind. Widening
     * here first would coerce the opaque i8* any to double and die with
     * "cannot convert i8* to double" (e.g. an untyped sql_query cell
     * compared to a numeric literal). Relational operators keep the
     * promotion. Kept in step with llvm_cg_expr.inc. */
    bool eq_cmp = n->as.binary.op == OP_EQ || n->as.binary.op == OP_NE;
    /* An `any` side cannot be widened to double (it is an opaque i8* box);
     * such comparisons go to cg_val_eq's runtime probe. Plain int-vs-float
     * ==/!= still needs the promotion so both IR operands are double. */
    bool any_float_eq = eq_cmp && a.ty && b.ty &&
        ((a.ty->kind == TY_ANY && b.ty->kind == TY_FLOAT) ||
         (b.ty->kind == TY_ANY && a.ty->kind == TY_FLOAT));
    if (!any_float_eq && a.ty && b.ty &&
        (a.ty->kind == TY_FLOAT || b.ty->kind == TY_FLOAT)) {
        a = coerce(g, type_prim(TY_FLOAT), a, n->line);
        b = coerce(g, type_prim(TY_FLOAT), b, n->line);
    }

    /* Both operand names are already malloc'd IR text: a failure in either
     * leaves the other one owned by this frame, so drop it before bailing out
     * (the fuzzer's 6-byte `false` constant on a refused get() came from
     * here). */
    if (!a.v || !b.v) {
        free(a.v); free(b.v);
        ERRV(g, "line %zu: bad operands", n->line);
    }

    /* string concatenation is a runtime call: IR has no aggregate
     * instruction to concatenate with. An untyped operand (a json()/
     * sql_query() cell, an any) is rendered to its scalar text first,
     * mirroring the interpreter's `str()` coercion on `+`. */
    /* is_str_like: an i8*-lowered value whose text is a runtime call away.
     * A boxed any, a null (try()'s err slot) and an anonymous map all lower
     * to i8* and can be rendered with lume_slot_str_scalar. */
#define LUME_STR_LIKE(t) ((t)->kind == TY_ANY || (t)->kind == TY_NULL || \
                          (t)->kind == TY_STRUCT || (t)->kind == TY_LIST)
    if (n->as.binary.op == OP_ADD && a.ty && b.ty &&
        ((a.ty->kind == TY_STRING &&
          (b.ty->kind == TY_STRING || LUME_STR_LIKE(b.ty))) ||
         (b.ty->kind == TY_STRING && LUME_STR_LIKE(a.ty)))) {
        char *av = a.v, *bv = b.v;
        if (b.ty->kind != TY_STRING) {
            bv = emit_instrf(g, type_prim(TY_STRING),
                             "call i8* @lume_slot_str_scalar(i8* %s)", b.v);
            if (!bv) { free(a.v); free(b.v); return (Val){ NULL, NULL, 0 }; }
        }
        if (a.ty->kind != TY_STRING) {
            av = emit_instrf(g, type_prim(TY_STRING),
                             "call i8* @lume_slot_str_scalar(i8* %s)", a.v);
            if (!av) { free(a.v); free(b.v); free(bv); return (Val){ NULL, NULL, 0 }; }
        }
        /* The source line rides along: a null operand is a runtime error the
         * interpreter reports as "line N: operator needs numbers", and try()
         * captures that text verbatim. */
        char *r = emit_instrf(g, type_prim(TY_STRING),
                              "call i8* @lume_bi_cat(i8* %s, i8* %s, i64 %zu)",
                              av, bv, n->line);
        free(a.v); free(b.v);
        if (av != a.v) free(av);
        if (bv != b.v) free(bv);
        if (!r) ERRV(g, "line %zu: string concatenation failed", n->line);
        return val_take(type_prim(TY_STRING), r);
    }

    if (n->as.binary.op >= OP_EQ && n->as.binary.op <= OP_GE) {
        size_t k = (size_t)(n->as.binary.op - OP_EQ);
        const char *icmp[] = {"eq", "ne", "slt", "sle", "sgt", "sge"};
        const char *fcmp[] = {"oeq", "one", "olt", "ole", "ogt", "oge"};
        bool is_eq = n->as.binary.op == OP_EQ || n->as.binary.op == OP_NE;
        char *r = NULL;

        if (is_eq) {
            /* == / != need content or structure — never pointer luck: the
             * dispatch lives in cg_val_eq, which consumes both operand names
             * (freed on every path, including this one), so a.v/b.v are
             * NULLed here to keep the tail of this block from freeing them a
             * second time. The relational spellings never reach it — they
             * keep the numeric/pointer paths they always had (the checker
             * refuses them for containers, and strings are a known-broken
             * corner on all three backends). */
            r = cg_val_eq(g, a, b, n->as.binary.op == OP_NE, n->line);
            a.v = NULL;
            b.v = NULL;
            if (!r) ERRV(g, "line %zu: bad comparison", n->line);
            return val_take(boolty, r);
        }
        if (!r) {
            if (a.ty && a.ty->kind == TY_FLOAT)
                r = emit_instrf(g, boolty, "fcmp %s double %s, %s", fcmp[k], a.v, b.v);
            else
                r = emit_instrf(g, boolty, "icmp %s i64 %s, %s", icmp[k], a.v, b.v);
        }
        free(a.v); free(b.v);
        if (!r) ERRV(g, "line %zu: bad comparison", n->line);
        return val_take(boolty, r);
    }

    /* A string against a number fell through to `add i64 %ptr`, which clang
     * rejects with a line number *inside the generated .ll*. Say where in the
     * source instead: only `+` takes strings, and only against another string. */
    bool astr    = a.ty && a.ty->kind == TY_STRING;
    bool bstr    = b.ty && b.ty->kind == TY_STRING;
    bool numeric = (a.ty && (a.ty->kind == TY_INT || a.ty->kind == TY_FLOAT)) ||
                   (b.ty && (b.ty->kind == TY_INT || b.ty->kind == TY_FLOAT));
    if ((astr || bstr) && numeric) {
        free(a.v); free(b.v);
        ERRV(g, "line %zu: mixing a string with a number is not supported by the "
                "native backend yet", n->line);
    }

    bool is_float = a.ty && a.ty->kind == TY_FLOAT;

    /* `/` is floating-point division even on two integers: the interpreter
     * answers `7 / 2` with 3.5, and an `sdiv` would answer 3. The native
     * backends used to emit the integer division, which is a wrong answer
     * rather than an error, so the operands are widened here instead. */
    bool div_int = !is_float && n->as.binary.op == OP_DIV;
    Type *rty = type_prim((is_float || div_int) ? TY_FLOAT : TY_INT);
    const char *i64 = "i64";
    char *r = NULL;

    if (is_float) {
        switch (n->as.binary.op) {
        case OP_ADD: r = emit_instrf(g, rty, "fadd double %s, %s", a.v, b.v); break;
        case OP_SUB: r = emit_instrf(g, rty, "fsub double %s, %s", a.v, b.v); break;
        case OP_MUL: r = emit_instrf(g, rty, "fmul double %s, %s", a.v, b.v); break;
        case OP_DIV:
            /* Guarded: a zero divisor is the interpreter's runtime error, not
             * inf (see lume_div_guard in rt.c). */
            r = emit_instrf(g, rty,
                            "call double @lume_div_guard(double %s, double %s)",
                            a.v, b.v);
            break;
        case OP_MOD:
            free(a.v); free(b.v);
            ERRV(g, "line %zu: '%%' does not apply to floats", n->line);
        default:
            free(a.v); free(b.v);
            ERRV(g, "line %zu: bad operator", n->line);
        }
    } else {
        switch (n->as.binary.op) {
        case OP_ADD: r = emit_instrf(g, rty, "add %s %s, %s", i64, a.v, b.v); break;
        case OP_SUB: r = emit_instrf(g, rty, "sub %s %s, %s", i64, a.v, b.v); break;
        case OP_MUL: r = emit_instrf(g, rty, "mul %s %s, %s", i64, a.v, b.v); break;
        case OP_DIV: {
            char *fa = emit_instrf(g, rty, "sitofp i64 %s to double", a.v);
            char *fb = emit_instrf(g, rty, "sitofp i64 %s to double", b.v);
            if (!fa || !fb) {
                free(fa); free(fb); free(a.v); free(b.v);
                ERRV(g, "line %zu: bad division operands", n->line);
            }
            r = emit_instrf(g, rty,
                            "call double @lume_div_guard(double %s, double %s)",
                            fa, fb);
            free(fa); free(fb);
            break;
        }
        case OP_MOD:
            /* Guarded for the same reason as `/`, plus the INT64_MIN % -1
             * trap (lume_mod_guard). */
            r = emit_instrf(g, rty,
                            "call i64 @lume_mod_guard(i64 %s, i64 %s)",
                            a.v, b.v);
            break;
        case OP_SHL: {
            /* 移位数掩 0..63（与解释器/builtin 语义一致；LLVM 对 >=64 是 poison） */
            char *m = emit_instrf(g, rty, "and %s %s, 63", i64, b.v);
            if (!m) {
                free(a.v); free(b.v);
                ERRV(g, "line %zu: bad shift operands", n->line);
            }
            r = emit_instrf(g, rty, "shl %s %s, %s", i64, a.v, m);
            free(m);
            break;
        }
        case OP_SHR: {
            char *m = emit_instrf(g, rty, "and %s %s, 63", i64, b.v);
            if (!m) {
                free(a.v); free(b.v);
                ERRV(g, "line %zu: bad shift operands", n->line);
            }
            r = emit_instrf(g, rty, "lshr %s %s, %s", i64, a.v, m);
            free(m);
            break;
        }
        case OP_BITAND: r = emit_instrf(g, rty, "and %s %s, %s", i64, a.v, b.v); break;
        case OP_BITOR:  r = emit_instrf(g, rty, "or %s %s, %s", i64, a.v, b.v); break;
        case OP_BITXOR: r = emit_instrf(g, rty, "xor %s %s, %s", i64, a.v, b.v); break;
        default:
            free(a.v); free(b.v);
            ERRV(g, "line %zu: bad operator", n->line);
        }
    }
    free(a.v); free(b.v);
    if (!r) ERRV(g, "line %zu: bad arithmetic operands", n->line);
    return val_take(rty, r);
}

static Val cg_ternary(CG *g, Node *n)
{
    Type *rty = infer_node_type(g, n);
    if (!rty || rty->kind == TY_ANY)
        ERRV(g, "line %zu: cannot infer ternary result type", n->line);
    const char *st = llvm_type_of(rty);
    if (!st) ERRV(g, "line %zu: unsupported ternary result type", n->line);

    Val c = cg_expr(g, n->as.ternary.cond);
    if (!c.v) ERRV(g, "line %zu: bad ternary condition", n->line);

    int lt = g->lid, lf = g->lid + 1, lj = g->lid + 2;
    g->lid += 3;

    char res[64];
    snprintf(res, sizeof res, "%%tv%d", g->tid++);
    /* Same latitude as the and/or slot: an alloca anywhere in the function
     * is legal, it only has to dominate the loads of it. */
    EMIT(g, "  %s = alloca %s\n", res, st);
    EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", c.v, lt, lf);
    free(c.v);

    EMIT(g, "L%d:\n", lt);
    Val tv = cg_expr(g, n->as.ternary.then);
    if (!tv.v) ERRV(g, "line %zu: bad ternary branch", n->line);
    tv = coerce(g, rty, tv, n->line);
    EMIT(g, "  store %s %s, %s* %s\n", st, tv.v, st, res);
    free(tv.v);
    EMIT(g, "  br label %%L%d\n", lj);

    EMIT(g, "L%d:\n", lf);
    Val ev = cg_expr(g, n->as.ternary.els);
    if (!ev.v) ERRV(g, "line %zu: bad ternary branch", n->line);
    ev = coerce(g, rty, ev, n->line);
    EMIT(g, "  store %s %s, %s* %s\n", st, ev.v, st, res);
    free(ev.v);
    EMIT(g, "  br label %%L%d\n", lj);

    EMIT(g, "L%d:\n", lj);
    char *r = emit_instrf(g, rty, "load %s, %s* %s", st, st, res);
    if (!r) ERRV(g, "line %zu: bad ternary join", n->line);
    return val_take(rty, r);
}

static Val cg_handler_req_field(CG *g, Node *n)
{
    const char *f = n->as.member.name;
    if (strcmp(f, "query_params") == 0)
        return val_make(type_prim(TY_STRING), "@__qp__");

    int idx;
    if (strcmp(f, "method") == 0)      idx = 0;
    else if (strcmp(f, "path") == 0)   idx = 1;
    else if (strcmp(f, "query") == 0)  idx = 2;
    else if (strcmp(f, "body") == 0)   idx = 3;
    else if (strcmp(f, "body_len") == 0) idx = 4;
    else if (strcmp(f, "user") == 0)   idx = 5;
    else ERRV(g, "line %zu: unknown req field '%s' in a native server handler",
              n->line, f);

    Type *st = type_prim(TY_STRING);
    if (idx == 4) {
        char *gt = emit_instrf(g, st,
            "getelementptr %%struct.SrvReq, %%struct.SrvReq* %%p0, i32 0, i32 4");
        char *ld = emit_instrf(g, type_prim(TY_INT),
            "load i64, i64* %s", gt);
        free(gt);
        return val_take(type_prim(TY_INT), ld);
    }
    char *gt = emit_instrf(g, st,
        "getelementptr %%struct.SrvReq, %%struct.SrvReq* %%p0, i32 0, i32 %d", idx);
    char *ld = emit_instrf(g, st, "load i8*, i8** %s", gt);
    free(gt);
    return val_take(st, ld);
}

/* req.query_params.<key> inside a native route handler: a query-parameter
 * lookup, the same lume_srv_qp the get() branch in codegen_call.c emits. The
 * key is the member name itself (a source identifier, so always a literal),
 * the default is null. The query string is SrvReq field 2. */
static Val cg_handler_qp_field(CG *g, Node *n)
{
    Type *st = type_prim(TY_STRING);
    char *gt = emit_instrf(g, st,
        "getelementptr %%struct.SrvReq, %%struct.SrvReq* %%p0, i32 0, i32 2");
    char *q  = emit_instrf(g, st, "load i8*, i8** %s", gt);
    free(gt);
    char *kc = cg_string_val(g, n->as.member.name, strlen(n->as.member.name));
    char *r = emit_instrf(g, st,
        "call i8* @lume_srv_qp(i8* %s, i8* %s, i8* null)", q, kc);
    free(q); free(kc);
    return val_take(st, r);
}
