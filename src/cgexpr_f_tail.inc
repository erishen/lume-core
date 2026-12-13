/* cgexpr_f_tail.inc — codegen_expr.c 的片段：解构与赋值：cg_let_pat、cg_assign_expr、cg_let_expr、cg_expr、coerce
 *
 *  codegen_expr.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_expr.c, build/codegen_expr.o 要重建 —— 见
 *  Makefile 的 CGEXPR_INCS。
 */

/* `let { a, b } = e;` — SPEC §4.12. The init is evaluated once and every
 * name is stored from a field load of that single value, so this is the
 * emitter's spelling of `let a = e.a; let b = e.b;` with one e. The
 * checker has already stamped the field types and rejected unknown
 * names, so each load dispatches exactly like the `m.x` it mirrors. */
void cg_let_pat(CG *g, Node *n)
{
    Val base = cg_expr(g, n->as.letpat.init);
    if (!base.v) ERRX(g, "line %zu: bad destructuring value", n->line);
    for (int i = 0; i < n->as.letpat.count && !g->err[0]; i++) {
        Type *ty = n->as.letpat.types[i];
        const char *nm = n->as.letpat.names[i];
        if (!ty) {
            free(base.v);
            ERRX(g, "line %zu: cannot store '%s' (the destructured map has "
                    "no known shape)", n->line, nm);
        }
        /* cg_member_load frees the token it is given, so each field gets
         * its own copy of the base's name. */
        Val b = base;
        b.v = xstrdup(base.v);
        Val v = cg_member_load(g, b, n->as.letpat.fields[i], ty, n->line);
        if (!v.v) break;
        v = coerce(g, ty, v, n->line);
        if (g->err[0]) { free(v.v); break; }
        const char *lt = llvm_type_of(ty);
        if (!lt) {
            free(v.v); free(base.v);
            ERRX(g, "line %zu: cannot store '%s' into a typed local",
                 n->line, nm);
        }
        /* A named-struct field arrives as an address (v.agg == 0); the slot
         * holds the aggregate, so load it first — the same conversion a
         * struct literal's field makes (see cg_stmt's N_LET). */
        if (ty->kind == TY_STRUCT && ty->name && !v.agg) {
            const char *stf = llvm_type_of(ty);
            char *ld = emit_instrf(g, ty, "load %s, %s* %s", stf, stf, v.v);
            free(v.v);
            if (!ld) {
                free(base.v);
                ERRX(g, "line %zu: cannot load '%s'", n->line, nm);
            }
            v = val_make_agg(ty, ld);
            free(ld);
        }
        Asg *a = asg_find(&g->locals, nm, n->line);
        if (!a) {
            free(v.v); free(base.v);
            ERRX(g, "line %zu: unknown variable '%s'", n->line, nm);
        }
        EMIT(g, "  store %s %s, %s* %s\n", lt, v.v, lt, a->slot);
        free(v.v);
    }
    free(base.v);
}

Val cg_assign_expr(CG *g, Node *n)
{
    Val v = cg_expr(g, n->as.assign.value);

    Asg *a = asg_find(&g->locals, n->as.assign.name, n->line);
    if (!a) { free(v.v); ERRV(g, "line %zu: assignment to unknown variable '%s'",
                              n->line, n->as.assign.name); }

    v = coerce(g, a->ty, v, n->line);
    /* coerce only frees what it replaces when it actually converts; with the
     * type already matching it hands the name straight back, so a sticky error
     * from an earlier statement would drop it here (the fuzzer's 4-byte add
     * temp inside a refused handler body). */
    if (g->err[0]) { free(v.v); return (Val){ NULL, NULL, 0 }; }
    const char *lt = llvm_type_of(a->ty);
    if (!lt) { free(v.v); ERRV(g, "line %zu: variable '%s' has no codegen type",
                               n->line, n->as.assign.name); }

    /* A captured variable writes through the cap array to the outer slot, so
     * the enclosing function sees the new value (shared env, §4.7). */
    if (strncmp(a->slot, "%cap", 4) == 0) {
        int idx = atoi(a->slot + 4);
        char *capp = emit_instrf(g, type_prim(TY_NULL),
                                 "bitcast i8* %%cap to i8**");
        char *sp = emit_instrf(g, type_prim(TY_NULL),
                               "getelementptr i8*, i8** %s, i64 %d", capp, idx);
        free(capp);
        if (!sp) { free(v.v); ERRV(g, "line %zu: cannot address captured '%s'",
                                   n->line, n->as.assign.name); }
        char *pp = emit_instrf(g, type_prim(TY_NULL), "load i8*, i8** %s", sp);
        free(sp);
        if (!pp) { free(v.v); ERRV(g, "line %zu: cannot write captured '%s'",
                                   n->line, n->as.assign.name); }
        char *pc = emit_instrf(g, type_prim(TY_NULL), "bitcast i8* %s to %s*",
                               pp, lt);
        free(pp);
        if (!pc) { free(v.v); ERRV(g, "line %zu: cannot write captured '%s'",
                                    n->line, n->as.assign.name); }
        EMIT(g, "  store %s %s, %s* %s\n", lt, v.v, lt, pc);
        free(pc);
        return v;
    }

    EMIT(g, "  store %s %s, %s* %s\n", lt, v.v, lt, a->slot);
    return v;
}

static Val cg_let_expr(CG *g, Node *n)
{
    /* `let x = e1 in e2` — e1 evaluates into a fresh slot that only e2
     * sees. The slot registers HERE rather than in the scan pass (the scan
     * never walks expressions): pushed just before the body is emitted and
     * truncated right after — the same emit-time registration match arms
     * use, which is also what keeps two same-name nested let-expressions
     * from aliasing one slot and what makes the binding invisible to reads
     * after the expression. The alloca sits mid-function like a for-index
     * or an and/or slot: legal anywhere, and dominated by every block the
     * body later branches to. */
    Type *prev = g->expect;
    g->expect = n->as.letx.annot;
    Val v = cg_expr(g, n->as.letx.init);
    g->expect = prev;

    /* Prefer the annotation so the stored value matches the slot (same
     * rule as a statement let). */
    Type *ty = n->as.letx.annot ? n->as.letx.annot : v.ty;
    v = coerce(g, ty, v, n->line);
    if (g->err[0]) { free(v.v); return (Val){ NULL, NULL, 0 }; }
    const char *lt = llvm_type_of(ty);
    if (!lt) { free(v.v); ERRV(g, "line %zu: cannot store '%s' into a typed local",
                               n->line, n->as.letx.name); }
    /* A named struct may arrive as an address rather than an aggregate —
     * load it first, exactly as a statement let's store does. */
    if (ty->kind == TY_STRUCT && ty->name && !v.agg) {
        char *ld = emit_instrf(g, ty, "load %s, %s* %s", lt, lt, v.v);
        free(v.v);
        if (!ld) ERRV(g, "line %zu: cannot load '%s'", n->line, n->as.letx.name);
        v = val_make_agg(ty, ld);
        free(ld);
    }

    /* The slot name comes from asg_push's own uid counter — the same source
     * the scan pass names locals from — so a let-expression slot can never
     * collide with a scanned local of the same source name. */
    int saved_n = g->locals.n;
    asg_push(&g->locals, n->as.letx.name, ty, NULL, n->line);
    Asg *a = asg_find(&g->locals, n->as.letx.name, n->line);
    if (!a) ERRV(g, "internal: let-expression slot missing");
    EMIT(g, "  %s = alloca %s\n", a->slot, lt);
    EMIT(g, "  store %s %s, %s* %s\n", lt, v.v, lt, a->slot);
    free(v.v);

    Val bv = cg_expr(g, n->as.letx.body);
    asg_truncate(&g->locals, saved_n);   /* the binding dies with the body */
    return bv;
}

Val cg_expr(CG *g, Node *n)
{
    if (!n) ERRV(g, "internal: null expression");

    switch (n->type) {
    case N_LITERAL: return cg_literal(g, n);
    case N_LIST_LIT: return cg_list_lit(g, n);
    case N_MAP_LIT: return cg_map_or_struct_lit(g, n);
    case N_STRUCT_UPDATE: return cg_struct_update(g, n);
    /* An assignment in expression position — a C-style `for` header wraps it
     * in an expression statement, and the parser hands those to expressions. */
    case N_ASSIGN:  return cg_assign_expr(g, n);
    case N_ASSIGN_MEMBER: return cg_assign_mem(g, n);
    case N_EXPR_STMT: return cg_expr(g, n->as.expr_stmt.expr);
    case N_VAR:     return cg_var(g, n);
    case N_FUNC_LIT: return cg_funclit(g, n);
    case N_UNARY:   return cg_unary(g, n);
    case N_BINARY:  return cg_binary(g, n);
    case N_TERNARY: return cg_ternary(g, n);
    case N_MATCH:   return cg_match(g, n);
    case N_LET_EXPR: return cg_let_expr(g, n);
    case N_CTOR:    return cg_ctor(g, n);
    case N_MEMBER:  return cg_member(g, n);
    case N_INDEX:   return cg_index(g, n);
    case N_CALL:    return cg_call(g, n);
    default:        ERRV(g, "%s", bad(n, "this expression"));
    }
}

Val coerce(CG *g, Type *to, Val v, size_t line)
{
    if (!to || !v.ty || to == v.ty) return v;

    /* `null` is an opaque i8* null pointer natively, and the type checker lets
     * it stand in for any type ("all types nullable"). Pointer-shaped targets
     * stay legal; a scalar target has no null, and the IR text below has no
     * edge that could spell one -- so reject it with the same message the
     * libLLVM backend uses, rather than letting the two backends disagree
     * about whether `let x: int = null` compiles. */
    if (v.ty && v.ty->kind == TY_NULL && to && to->kind != TY_STRING &&
        to->kind != TY_LIST && to->kind != TY_STRUCT && to->kind != TY_ANY &&
        to->kind != TY_ENUM) {
        free(v.v);
        ERRV(g, "line %zu: cannot use 'null' as a %s value in the native backend",
             line, src_type_name(to));
    }

    const char *lt = llvm_type_of(v.ty);
    const char *tt = llvm_type_of(to);
    if (!lt || !tt || strcmp(lt, tt) == 0) return v;

    char *r = NULL;
    if (strcmp(lt, "i1") == 0 && strcmp(tt, "i64") == 0)
        r = emit_instrf(g, to, "zext i1 %s to i64", v.v);
    else if (strcmp(lt, "i64") == 0 && strcmp(tt, "i1") == 0)
        r = emit_instrf(g, to, "icmp ne i64 %s, 0", v.v);
    else if (strcmp(lt, "i64") == 0 && strcmp(tt, "double") == 0)
        r = emit_instrf(g, to, "sitofp i64 %s to double", v.v);
    else if (strcmp(lt, "double") == 0 && strcmp(tt, "i64") == 0)
        r = emit_instrf(g, to, "fptosi double %s to i64", v.v);

    if (!r) { free(v.v); ERRV(g, "line %zu: cannot convert %s to %s", line, lt, tt); }
    free(v.v);
    return val_take(to, r);
}
