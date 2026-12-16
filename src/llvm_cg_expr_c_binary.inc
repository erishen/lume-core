/* ============================================================================
 * llvm_cg_expr_c_binary.inc — binary and ternary operators, len_of, handler req fields
 *
 * A fragment of llvm_cg_expr.inc, itself textually included by
 * llvm_codegen.c: one translation unit, no separate compilation. Editing
 * here is editing the LLVM backend's expression surface.
 * ========================================================================== */

static Val cg_binary(CG *g, Node *n)
{
    AT(g);
    /* == / != against a named struct: when the *other* operand is statically a
     * named struct, pin it as the expect type while both operands evaluate, so
     * `p == { x: 1, y: 2 }` rebuilds the literal as a %P aggregate and
     * cg_val_eq sees named-vs-named — the content comparison the interpreter
     * answers. Only a literal consults expect; a variable or member read
     * ignores it. Mirrors codegen_expr.c's cg_binary. */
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

    /* `and`/`or` short-circuit, so the right operand is evaluated only inside
     * the long block below. This emitter used to build both operands up front
     * and merely branch afterwards, so `x != 0 and 10 / x > 1` divided by zero
     * anyway -- and then evaluated the right operand a *second* time on the
     * long path. The text backend always lowered this correctly; the two legs
     * only agreed because the eager value was discarded. Once `/` gained its
     * zero-divisor guard (rt.c lume_div_guard) the wasted evaluation became a
     * visible death, which is how tests/native-consistency found it. */
    if (n->as.binary.op == OP_AND || n->as.binary.op == OP_OR) {
        if (!a.v) { if (named_side) g->expect = saved_exp;
                    ERRV(g, "line %zu: bad logical operands", n->line); }
        bool is_and = n->as.binary.op == OP_AND;

        /* The result is parked in an alloca rather than in a phi, which is
         * what the rest of this emitter does for every other local. */
        LLVMValueRef a_slot = LLVMBuildAlloca(g->ab, g->i1, "lb");

        /* Three blocks, each writing the result slot exactly once. AND can
         * only answer `true` from the right operand, OR only from the left, so
         * the short path stores a constant: `true or 1/0` has to read `true`,
         * never the value of an expression it never evaluated. */
        LLVMBasicBlockRef ls = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "short");
        LLVMBasicBlockRef ll = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "long");
        LLVMBasicBlockRef lj = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "join");

        if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, a.v, is_and ? ll : ls, is_and ? ls : ll);

        g->cur = ls; AT(g);
        LLVMBuildStore(g->ab, LLVMConstInt(g->i1, is_and ? 0u : 1u, 0), a_slot);
        if (!DONE(g->cur)) LLVMBuildBr(g->ab, lj);

        g->cur = ll; AT(g);
        Val b2 = cg_expr(g, n->as.binary.right);
        if (named_side) g->expect = saved_exp;
        if (!b2.v) ERRV(g, "line %zu: bad logical operands", n->line);
        LLVMBuildStore(g->ab, b2.v, a_slot);
        if (!DONE(g->cur)) LLVMBuildBr(g->ab, lj);

        g->cur = lj; AT(g);
        return val_make(type_prim(TY_BOOL), LLVMBuildLoad2(g->ab, g->i1, a_slot, "l"));
    }

    Val b = cg_expr(g, n->as.binary.right);
    if (named_side) g->expect = saved_exp;

    /* Promote before emitting anything: `x / 2` with x: double would otherwise
     * hand LLVM an i64 constant where a double operand is required.
     * == / != are excluded: they go to cg_val_eq, where an any against a
     * float is answered by lume_any_eq probing the runtime kind. Widening
     * here first would coerce the opaque i8* any to double and break the
     * comparison (e.g. an untyped sql_query cell against a numeric
     * literal). Relational operators keep the promotion. Kept in step with
     * codegen_expr.c. */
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
    if (!a.v || !b.v) ERRV(g, "line %zu: bad operands", n->line);

    /* string concatenation is a runtime call — IR has no aggregate
     * instruction to concatenate with. An any operand (a json()/sql_query()
     * cell) is rendered to its scalar text first, mirroring the interpreter's
     * str() coercion on `+`. Mirrors codegen_expr.c. */
#define LUME_STR_LIKE_LLVM(t) ((t)->kind == TY_ANY || (t)->kind == TY_NULL || \
                               (t)->kind == TY_STRUCT || (t)->kind == TY_LIST)
    if (n->as.binary.op == OP_ADD && a.ty && b.ty &&
        ((a.ty->kind == TY_STRING &&
          (b.ty->kind == TY_STRING || LUME_STR_LIKE_LLVM(b.ty))) ||
         (b.ty->kind == TY_STRING && LUME_STR_LIKE_LLVM(a.ty)))) {
        LLVMValueRef av = a.v, bv = b.v;
        LLVMTypeRef st[1] = { g->i8ptr };
        LLVMTypeRef sft = LLVMFunctionType(g->i8ptr, st, 1, 0);
        if (b.ty->kind != TY_STRING) {
            LLVMValueRef fn = LLVMGetNamedFunction(g->mod, "lume_slot_str_scalar");
            if (!fn) fn = LLVMAddFunction(g->mod, "lume_slot_str_scalar", sft);
            bv = LLVMBuildCall2(g->ab, sft, fn, (LLVMValueRef[]){ b.v }, 1, "astr");
        }
        if (a.ty->kind != TY_STRING) {
            LLVMValueRef fn = LLVMGetNamedFunction(g->mod, "lume_slot_str_scalar");
            if (!fn) fn = LLVMAddFunction(g->mod, "lume_slot_str_scalar", sft);
            av = LLVMBuildCall2(g->ab, sft, fn, (LLVMValueRef[]){ a.v }, 1, "astr");
        }
        /* Third argument is the operator's source line: a null operand is a
         * runtime error the interpreter reports as "line N: operator needs
         * numbers", and try() captures that text verbatim. */
        LLVMTypeRef at[3] = { g->i8ptr, g->i8ptr, g->i64 };
        LLVMTypeRef ft = LLVMFunctionType(g->i8ptr, at, 3, 0);
        LLVMValueRef fn = LLVMGetNamedFunction(g->mod, "lume_bi_cat");
        if (!fn) fn = LLVMAddFunction(g->mod, "lume_bi_cat", ft);
        return val_make(type_prim(TY_STRING),
                        LLVMBuildCall2(g->ab, ft, fn,
                                       (LLVMValueRef[]){ av, bv,
                                           LLVMConstInt(g->i64, (unsigned long long)n->line, 0) },
                                       3, "cat"));
    }

    if (n->as.binary.op >= OP_EQ && n->as.binary.op <= OP_GE) {
        size_t k = (size_t)(n->as.binary.op - OP_EQ);
        bool is_eq = n->as.binary.op == OP_EQ || n->as.binary.op == OP_NE;
        static const unsigned iop[] = { LLVMIntEQ, LLVMIntNE, LLVMIntSLT,
                                        LLVMIntSLE, LLVMIntSGT, LLVMIntSGE };
        if (is_eq) {
            /* == / != need content or structure — never pointer luck: the
             * dispatch lives in cg_val_eq (mirrors codegen_expr.c's
             * restructured block; see the comment there for why strings stay
             * a known-broken corner on the relational spellings, which never
             * reach it). */
            LLVMValueRef r = cg_val_eq(g, a, b,
                                       n->as.binary.op == OP_NE, n->line);
            if (!r) ERRV(g, "line %zu: bad comparison", n->line);
            return val_make(type_prim(TY_BOOL), r);
        }
        if (a.ty && a.ty->kind == TY_FLOAT) {
            static const unsigned op[] = { LLVMRealOEQ, LLVMRealONE, LLVMRealOLT,
                                           LLVMRealOLE, LLVMRealOGT, LLVMRealOGE };
            return val_make(type_prim(TY_BOOL),
                            LLVMBuildFCmp(g->ab, (LLVMRealPredicate)op[k], a.v, b.v, "c"));
        }
        return val_make(type_prim(TY_BOOL),
                        LLVMBuildICmp(g->ab, (LLVMIntPredicate)iop[k], a.v, b.v, "c"));
    }

    /* Same guard the IR-text emitter puts up (see cg_binary there): a string
     * against a number is rejected with a line number in the source instead of
     * letting a libLLVM assertion with no file name surface from the builder. */
    bool astr    = a.ty && a.ty->kind == TY_STRING;
    bool bstr    = b.ty && b.ty->kind == TY_STRING;
    bool numeric = (a.ty && (a.ty->kind == TY_INT || a.ty->kind == TY_FLOAT)) ||
                   (b.ty && (b.ty->kind == TY_INT || b.ty->kind == TY_FLOAT));
    if ((astr || bstr) && numeric)
        ERRV(g, "line %zu: mixing a string with a number is not supported by the "
                "native backend yet", n->line);

    bool is_float = a.ty && a.ty->kind == TY_FLOAT;

    /* `/` is floating-point division even on two integers: the interpreter
     * answers `7 / 2` with 3.5, and an sdiv answers 3. Both native backends
     * used to emit the integer division — a wrong answer, not an error — so
     * the operands are widened here instead. */
    bool div_int = !is_float && n->as.binary.op == OP_DIV;
    Type *rty = type_prim((is_float || div_int) ? TY_FLOAT : TY_INT);
    LLVMValueRef r;
    if (is_float) {
        switch (n->as.binary.op) {
        case OP_ADD: r = LLVMBuildFAdd(g->ab, a.v, b.v, "a"); break;
        case OP_SUB: r = LLVMBuildFSub(g->ab, a.v, b.v, "a"); break;
        case OP_MUL: r = LLVMBuildFMul(g->ab, a.v, b.v, "a"); break;
        case OP_DIV: {
            /* Guarded: a zero divisor is the interpreter's runtime error,
             * not inf (rt.c lume_div_guard). */
            LLVMValueRef gv[2] = { a.v, b.v };
            r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->dbl, (LLVMTypeRef[]){ g->dbl, g->dbl }, 2, 0),
                               rt_decl(g, "lume_div_guard", g->dbl,
                                       (LLVMTypeRef[]){ g->dbl, g->dbl }, 2),
                               gv, 2, "div");
            break;
        }
        case OP_MOD: ERRV(g, "line %zu: '%%' does not apply to floats", n->line);
        default:     ERRV(g, "line %zu: bad operator", n->line);
        }
    } else {
        switch (n->as.binary.op) {
        case OP_ADD: r = LLVMBuildAdd(g->ab, a.v, b.v, "a"); break;
        case OP_SUB: r = LLVMBuildSub(g->ab, a.v, b.v, "a"); break;
        case OP_MUL: r = LLVMBuildMul(g->ab, a.v, b.v, "a"); break;
        case OP_DIV: {
            LLVMValueRef fa = LLVMBuildSIToFP(g->ab, a.v, g->dbl, "a");
            LLVMValueRef fb = LLVMBuildSIToFP(g->ab, b.v, g->dbl, "b");
            if (!fa || !fb) ERRV(g, "line %zu: bad division operands", n->line);
            LLVMValueRef gv[2] = { fa, fb };
            r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->dbl, (LLVMTypeRef[]){ g->dbl, g->dbl }, 2, 0),
                               rt_decl(g, "lume_div_guard", g->dbl,
                                       (LLVMTypeRef[]){ g->dbl, g->dbl }, 2),
                               gv, 2, "div");
            break;
        }
        case OP_MOD: {
            /* Same guard as `/`, plus the INT64_MIN % -1 trap. */
            LLVMValueRef gv[2] = { a.v, b.v };
            r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, (LLVMTypeRef[]){ g->i64, g->i64 }, 2, 0),
                               rt_decl(g, "lume_mod_guard", g->i64,
                                       (LLVMTypeRef[]){ g->i64, g->i64 }, 2),
                               gv, 2, "mod");
            break;
        }
        case OP_SHL:
        case OP_SHR: {
            /* `<<` / `>>` were missing here while the IR-text emitter had them,
             * so a program using either operator refused to compile with
             * `bad operator` on this backend alone. The shift amount is masked
             * to 0..63 exactly as cg_binary does for the text backend and as
             * the shl()/shr() builtins do: LLVM makes a shift by >= 64 poison,
             * the interpreter masks it, so a bare shift would drift. */
            LLVMValueRef m = LLVMBuildAnd(g->ab, b.v,
                                          LLVMConstInt(g->i64, 63, 0), "shm");
            r = (n->as.binary.op == OP_SHL)
                    ? LLVMBuildShl(g->ab, a.v, m, "a")
                    : LLVMBuildLShr(g->ab, a.v, m, "a");
            break;
        }
        case OP_BITAND: r = LLVMBuildAnd(g->ab, a.v, b.v, "a"); break;
        case OP_BITOR:  r = LLVMBuildOr(g->ab, a.v, b.v, "a"); break;
        case OP_BITXOR: r = LLVMBuildXor(g->ab, a.v, b.v, "a"); break;
        default:     ERRV(g, "line %zu: bad operator", n->line);
        }
    }
    return val_make(rty, r);
}

static Val cg_len_of(CG *g, const char *fn, LLVMValueRef obj, Node *arg)
{
    (void)arg;   /* P13: length now lives in the string header, not the AST */
    AT(g);
    LLVMTypeRef p[1] = { g->i8ptr };
    LLVMValueRef v[1] = { obj };
    LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, p, 1, 0),
                                    rt_decl(g, fn, g->i64, p, 1), v, 1, "len");
    return r ? val_make(type_prim(TY_INT), r) : (Val){ NULL, NULL };
}

static Val cg_member_load(CG *g, Val obj, const char *name, Type *vt,
                          size_t line);

/* req.field inside a native route handler: read straight out of the SrvReq
 * FFI struct (mirrors codegen_expr.c's cg_handler_req_field). The struct
 * layout is a contract with bridge_native.c — four i8* pointers (method,
 * path, query, body), one i64 (body_len), then an i8* user slot. */
static Val cg_handler_req_field(CG *g, Node *n)
{
    const char *f = n->as.member.name;
    int idx;
    if (strcmp(f, "method") == 0)      idx = 0;
    else if (strcmp(f, "path") == 0)   idx = 1;
    else if (strcmp(f, "query") == 0)  idx = 2;
    else if (strcmp(f, "body") == 0)   idx = 3;
    else if (strcmp(f, "body_len") == 0) idx = 4;
    else if (strcmp(f, "user") == 0)   idx = 5;
    else ERRV(g, "line %zu: unknown req field '%s' in a native server "
                 "handler", n->line, f);

    LLVMTypeRef srv = LLVMGetTypeByName(g->mod, "struct.SrvReq");
    if (!srv) {
        srv = LLVMStructCreateNamed(g->ctx, "struct.SrvReq");
        LLVMTypeRef els[6] = { g->i8ptr, g->i8ptr, g->i8ptr, g->i8ptr,
                               g->i64, g->i8ptr };
        LLVMStructSetBody(srv, els, 6, 0);
    }
    Asg *req = asg_find(&g->locals, g->hreq, n->line);
    if (!req || !req->slot)
        ERRV(g, "line %zu: internal: req parameter missing", n->line);
    LLVMValueRef rp = LLVMBuildBitCast(g->ab, req->slot,
                                       LLVMPointerType(srv, 0), "rp");
    LLVMValueRef idxv[2] = { LLVMConstInt(g->i32, 0, 0),
                             LLVMConstInt(g->i32, idx, 0) };
    if (idx == 4) {
        LLVMValueRef gp = LLVMBuildInBoundsGEP2(g->ab, srv, rp, idxv, 2, "rbl");
        LLVMValueRef ld = LLVMBuildLoad2(g->ab, g->i64, gp, "rblv");
        return val_make(type_prim(TY_INT), ld);
    }
    LLVMValueRef gp = LLVMBuildInBoundsGEP2(g->ab, srv, rp, idxv, 2, "rf");
    LLVMValueRef ld = LLVMBuildLoad2(g->ab, g->i8ptr, gp, "rfv");
    return val_make(type_prim(TY_STRING), ld);
}
