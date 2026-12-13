/* cgexpr_b_leaves.inc — codegen_expr.c 的片段：叶子表达式：cg_literal / cg_var / cg_unary
 *
 *  codegen_expr.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_expr.c, build/codegen_expr.o 要重建 —— 见
 *  Makefile 的 CGEXPR_INCS。
 */

static Val cg_literal(CG *g, Node *n)
{
    LitKind k = n->as.lit.kind;

    if (k == LIT_TRUE || k == LIT_FALSE)
        return val_make(type_prim(TY_BOOL), k == LIT_TRUE ? "true" : "false");

    if (k == LIT_STR) {
        /* The lexer hands over the token *with* its quotes; the IR constant
         * must hold the payload only, or strings print as "hi" including the
         * quote characters. */
        const char *t = n->as.lit.text;
        size_t      len = (size_t)n->as.lit.len;
        if (len >= 2 && t[0] == '"' && t[len - 1] == '"') { t++; len -= 2; }
        /* Language-level escapes are resolved here, once, through the shared
         * table (value.c). irbuf_emit_ir_string only escapes for the IR's own
         * syntax, so without this pass `"a\nb"` emitted four characters while
         * the interpreter printed a newline — a three-way split only the
         * interpreter-only builtins-test could have caught. */
        size_t ulen = 0;
        char *u = lume_unescape(t, len, &ulen);
        char *name = cg_string_val(g, u, ulen);
        free(u);
        return val_take(type_prim(TY_STRING), name);
    }

    if (k == LIT_NUM) {
        char buf[64];
        if (n->as.lit.is_float) {
            snprintf(buf, sizeof buf, "%.17g", n->as.lit.num);
            /* `16.0` comes out of %g as `16`, and LLVM reads that as an integer
             * constant — `double 16` then fails to parse. A decimal point or an
             * exponent is what makes the value unambiguously a double… except
             * `1e+30`: %g strips the mantissa's trailing zeros, so large powers
             * of ten arrive with an exponent but NO decimal point, and the LLVM
             * asm parser rejects `store double 1e+30` with "integer constant
             * must have integer type". Inserting `.0` before the exponent
             * (`1.0e+30`) parses everywhere. */
            if (!strchr(buf, '.')) {
                char *e = strpbrk(buf, "eE");
                if (e) {
                    memmove(e + 2, e, strlen(e) + 1);
                    e[0] = '.';
                    e[1] = '0';
                } else {
                    /* Append ".0" so the backend reads the value as a double.
                     * Write directly past the current digits (buf holds a
                     * short, '.'/'e'-free number here) instead of snprintf
                     * with overlapping src/dst, which trips -Wrestrict /
                     * -Wformat-truncation under -Werror. */
                    size_t blen = strlen(buf);
                    if (blen + 2 < sizeof buf) {
                        buf[blen] = '.';
                        buf[blen + 1] = '0';
                        buf[blen + 2] = '\0';
                    }
                }
            }
            return val_make(type_prim(TY_FLOAT), buf);
        }
        /* The i64 value comes straight from the literal, not from a round trip
         * through double: casting a >2^53 int back to long long has already
         * lost the low bits by this point. */
        snprintf(buf, sizeof buf, "%lld", n->as.lit.inum);
        return val_make(type_prim(TY_INT), buf);
    }

    if (k == LIT_NULL)
        /* `null` lowers to an opaque i8* null pointer in the native backend;
         * the runtime helper prints it as "null" (matching the interpreter). */
        return val_make(type_prim(TY_NULL), "null");

    ERRV(g, "line %zu: 'null' literals are not supported by the native backend yet", n->line);
}

static Val cg_var(CG *g, Node *n)
{
    Asg *a = asg_find(&g->locals, n->as.var.name, n->line);
    /* Not a local: a top-level binding, read through its @lv_ module global.
     * The load spelling is identical (the slot string just starts with '@'),
     * and the semantics are the interpreter's call-time env lookup — the
     * value read is whatever the top level last stored, not a snapshot. */
    if (!a) a = gvar_find(&g->gvars, n->as.var.name);
    if (!a) {
        /* Built-in numeric constants (interp.c seeds the globals env with
         * them before any user code runs). They are not gvars, so read them
         * back as IR double constants — same value the interpreter stores,
         * and user `let pi` still wins because locals/gvars resolve first. */
        if (strcmp(n->as.var.name, "pi") == 0)
            return val_make(type_prim(TY_FLOAT), "3.141592653589793");
        if (strcmp(n->as.var.name, "e") == 0)
            return val_make(type_prim(TY_FLOAT), "2.718281828459045");
        ERRV(g, "line %zu: unknown variable '%s'", n->line, n->as.var.name);
    }

    const char *lt = llvm_type_of(a->ty);
    if (!lt) ERRV(g, "line %zu: variable '%s' has no codegen type", n->line, n->as.var.name);

    /* A captured variable (`%cap<i>` slot): the closure's cap array holds the
     * address of the outer variable's slot, so a read goes through it — two
     * pointer loads, then the value. This is what makes a later write to the
     * outer variable visible inside the closure (interpreter's shared env). */
    if (strncmp(a->slot, "%cap", 4) == 0) {
        int idx = atoi(a->slot + 4);
        char *capp = emit_instrf(g, type_prim(TY_NULL),
                                 "bitcast i8* %%cap to i8**");
        char *sp = emit_instrf(g, type_prim(TY_NULL),
                               "getelementptr i8*, i8** %s, i64 %d", capp, idx);
        free(capp);
        if (!sp) ERRV(g, "line %zu: cannot address captured '%s'",
                      n->line, n->as.var.name);
        char *pp = emit_instrf(g, type_prim(TY_NULL), "load i8*, i8** %s", sp);
        free(sp);
        if (!pp) ERRV(g, "line %zu: cannot load captured '%s'",
                      n->line, n->as.var.name);
        char *pc = emit_instrf(g, type_prim(TY_NULL), "bitcast i8* %s to %s*",
                               pp, lt);
        free(pp);
        if (!pc) ERRV(g, "line %zu: cannot load captured '%s'",
                      n->line, n->as.var.name);
        char *r = emit_instrf(g, a->ty, "load %s, %s* %s", lt, lt, pc);
        free(pc);
        if (!r) ERRV(g, "line %zu: cannot load '%s'", n->line, n->as.var.name);
        return val_take(a->ty, r);
    }

    /* A *named* struct is always *referenced*: the slot is its address, and
     * loading it would hand a callee an aggregate where it expects a pointer.
     * An *anonymous* struct is a runtime map: a heap object behind an opaque
     * i8*, so the slot only holds the pointer and must be loaded -- passing
     * %lv_m straight through makes the runtime read a LumeMap out of the
     * stack slot (garbage len, then a wild deref). */
    if (a->ty->kind == TY_STRUCT && a->ty->name)
        return val_make(a->ty, a->slot);

    /* A *parameter* slot for an opaque-pointer type (anonymous struct / list
     * / enum / result / func, all i8*) ALREADY IS the value: the callee
     * receives it as `i8* %pN` (see define_params' llvm_ptr_type_of arm), not
     * as the address of a stack cell. Loading it would dereference the map
     * pointer itself -- `load i8*, i8** %p0` reads the first two words of a
     * LumeMap header as a pointer and then faults (P12). Locals keep their
     * %lv_ slot, which *is* a stack cell and must be loaded. */
    if (strncmp(a->slot, "%p", 2) == 0)
        return val_make(a->ty, a->slot);

    char *r = emit_instrf(g, a->ty, "load %s, %s* %s", lt, lt, a->slot);
    if (!r) ERRV(g, "line %zu: cannot load '%s'", n->line, n->as.var.name);
    return val_take(a->ty, r);
}

static Val cg_unary(CG *g, Node *n)
{
    Val o = cg_expr(g, n->as.unary.operand);

    if (n->as.unary.op == OP_NOT) {
        char *r = NULL;
        TypeKind k = o.ty ? o.ty->kind : TY_ANY;
        if (k == TY_BOOL) {
            r = emit_instrf(g, type_prim(TY_BOOL), "xor i1 %s, true", o.v);
        } else if (k == TY_INT) {
            /* !int == (int == 0): get(m,"ok",0) yields an i64 slot. */
            r = emit_instrf(g, type_prim(TY_BOOL), "icmp eq i64 %s, 0", o.v);
        } else if (k == TY_FLOAT) {
            r = emit_instrf(g, type_prim(TY_BOOL), "fcmp oeq double %s, 0.0", o.v);
        } else {
            /* anything pointer-lowered (string/map/any/null): !x == x is null */
            r = emit_instrf(g, type_prim(TY_BOOL), "icmp eq i8* %s, null", o.v);
        }
        free(o.v);
        if (!r) ERRV(g, "line %zu: cannot negate this value", n->line);
        return val_take(type_prim(TY_BOOL), r);
    }

    if (!o.ty || (o.ty->kind != TY_INT && o.ty->kind != TY_FLOAT)) {
        /* The operand is evaluated by now, so its name is ours to release:
         * `-f()` with a void f hands back the literal `null` (cg_call's
         * no-return-type arm) and this refusal used to drop it -- 5 bytes,
         * found by the CI fuzz target. */
        free(o.v);
        ERRV(g, "line %zu: unary '-' needs a numeric operand", n->line);
    }

    char *r;
    if (o.ty->kind == TY_FLOAT)
        r = emit_instrf(g, o.ty, "fneg double %s", o.v);
    else
        r = emit_instrf(g, o.ty, "sub i64 0, %s", o.v);
    free(o.v);
    if (!r) ERRV(g, "line %zu: cannot negate this value", n->line);
    return val_take(o.ty, r);
}
