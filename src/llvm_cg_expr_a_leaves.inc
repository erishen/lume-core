/* ============================================================================
 * llvm_cg_expr_a_leaves.inc — node names, error helper, literal / var / unary leaves
 *
 * A fragment of llvm_cg_expr.inc, itself textually included by
 * llvm_codegen.c: one translation unit, no separate compilation. Editing
 * here is editing the LLVM backend's expression surface.
 * ========================================================================== */

/* The vendored frontend exports no node-name helper; keep a local table so
 * "not supported yet" errors point at the actual construct. */
static const char *node_type_name(NodeType t)
{
    switch (t) {
    case N_PROGRAM: return "program";           case N_BLOCK:  return "block";
    case N_LET:     return "let";               case N_IF:     return "if";
    case N_IF_LET:  return "if-let";
    case N_LET_PAT: return "let-pattern";
    case N_LET_EXPR: return "let-expression";
    case N_WHILE:   return "while";             case N_FOR:    return "for";
    case N_BREAK:   return "break";             case N_CONTINUE: return "continue";
    case N_RETURN:  return "return";            case N_EXPR_STMT: return "expression statement";
    case N_SERVER:  return "server";            case N_ROUTE:  return "route";
    case N_TOOL:    return "tool";              case N_VERBS:  return "verbs";
    case N_FUNC_DECL: return "func";            case N_TYPE_DECL: return "type";
    case N_VAR:     return "variable";          case N_ASSIGN: return "assign";
    case N_ASSIGN_MEMBER: return "member assign";              case N_LITERAL: return "literal";
    case N_MAP_LIT: return "struct literal";    case N_LIST_LIT: return "list literal";
    case N_FUNC_LIT: return "closure";          case N_CALL:   return "call";
    case N_MEMBER:  return "field access";      case N_UNARY:  return "unary";
    case N_BINARY:  return "binary";            case N_TERNARY: return "ternary";
    case N_IMPORT: return "import";
    case N_INDEX:   return "index";
    case N_ENUM_DECL: return "enum";
    case N_MATCH:   return "match";             case N_CTOR: return "constructor";
    case N_STRUCT_UPDATE: return "struct update";
    }
    return "node";
}

static const char *bad(CG *g, Node *n, const char *what)
{
    snprintf(g->err, sizeof g->err,
             "line %zu: %s (%s) is not supported by the native backend yet",
             n ? n->line : 0, node_type_name(n->type), what);
    return g->err;
}

static Val cg_literal(CG *g, Node *n)
{
    AT(g);
    LitKind k = n->as.lit.kind;

    if (k == LIT_TRUE || k == LIT_FALSE)
        return val_make(type_prim(TY_BOOL),
                        LLVMConstInt(g->i1, k == LIT_TRUE ? 1u : 0u, 0));

    if (k == LIT_STR) {
        /* The lexer hands over the token *with* its quotes. */
        const char *t = n->as.lit.text;
        size_t      len = (size_t)n->as.lit.len;
        if (len >= 2 && t[0] == '"' && t[len - 1] == '"') { t++; len -= 2; }
        /* Language-level escapes resolved through the shared table:
         * LLVMConstStringInContext takes the bytes verbatim, so without this
         * pass `"a\nb"` emitted four characters while the interpreter printed
         * a newline (mirrors codegen_expr.c's cg_literal). */
        size_t ulen = 0;
        char *u = lume_unescape(t, len, &ulen);
        LLVMValueRef s = cg_string_val(g, u, ulen);
        free(u);
        return val_make(type_prim(TY_STRING), s);
    }

    if (k == LIT_NUM) {
        if (n->as.lit.is_float)
            return val_make(type_prim(TY_FLOAT), LLVMConstReal(g->dbl, n->as.lit.num));
        /* Read the literal's i64 directly; going through lit.num (a double)
         * would round anything past 2^53 before LLVM ever sees it. */
        return val_make(type_prim(TY_INT),
                        LLVMConstInt(g->i64, (unsigned long long)n->as.lit.inum, 0));
    }

    if (k == LIT_NULL)
        /* `null` lowers to an opaque i8* null pointer (LLVMConstNull); the
         * runtime helper prints it as "null", matching the interpreter. */
        return val_make(type_prim(TY_NULL), LLVMConstNull(g->i8ptr));

    ERRV(g, "line %zu: 'null' literals are not supported by the native backend yet", n->line);
}

static Val cg_var(CG *g, Node *n)
{
    Asg *a = asg_find(&g->locals, n->as.var.name, n->line);
    /* Not a local: a top-level binding, read through its module global (the
     * slot value is the global itself — a valid pointer operand for the load,
     * same as an alloca). Mirrors codegen_expr.c's fallback. */
    if (!a) a = gvar_find(&g->gvars, n->as.var.name);
    if (!a) {
        /* Built-in numeric constants (interp.c seeds the globals env with
         * them before any user code runs). They are not gvars, so read them
         * back as LLVM double constants — same value the interpreter stores,
         * and user `let pi` still wins because locals/gvars resolve first.
         * Mirrors codegen_expr.c's fallback. */
        if (strcmp(n->as.var.name, "pi") == 0)
            return val_make(type_prim(TY_FLOAT),
                            LLVMConstReal(g->dbl, 3.141592653589793));
        if (strcmp(n->as.var.name, "e") == 0)
            return val_make(type_prim(TY_FLOAT),
                            LLVMConstReal(g->dbl, 2.718281828459045));
        ERRV(g, "line %zu: unknown variable '%s'", n->line, n->as.var.name);
    }
    if (!ty_of(g, a->ty))
        ERRV(g, "line %zu: variable '%s' has no codegen type", n->line, n->as.var.name);

    /* A *named* struct is always *referenced*: the slot holds its address.
     * A list or a runtime map is a heap object behind an opaque pointer, so
     * the slot holds the pointer itself and has to be loaded -- passing the
     * slot would make the runtime read its struct out of the stack frame.
     * A parameter of one of those opaque kinds is the exception: its slot IS
     * the incoming value (see ptr_like_param / the param flag), with no stack
     * cell behind it, so loading would dereference the map pointer itself
     * (P12: `load ptr, ptr %p0` reads a LumeMap header as a pointer).
     * Captures keep their existing load path: their slot is a *typed pointer*
     * materialized from the capture array, not the value itself. */
    if (a->ty->kind == TY_STRUCT && a->ty->name) return val_make(a->ty, a->slot);
    if (a->slot && a->param) return val_make(a->ty, a->slot);

    AT(g);
    return val_make(a->ty, LLVMBuildLoad2(g->ab, ty_of(g, a->ty), a->slot, "v"));
}

static Val cg_unary(CG *g, Node *n)
{
    AT(g);
    Val o = cg_expr(g, n->as.unary.operand);
    if (!o.v) ERRV(g, "line %zu: bad unary operand", n->line);

    if (n->as.unary.op == OP_NOT) {
        /* !x is type-dependent: bool is i1 (bitwise not); an int slot from
         * get(m,k,0) needs `x == 0`, a float `x == 0.0`, a pointer `isNull`. */
        TypeKind k = o.ty ? o.ty->kind : TY_ANY;
        LLVMValueRef r;
        if (k == TY_BOOL)
            r = LLVMBuildNot(g->ab, o.v, "n");
        else if (k == TY_INT)
            r = LLVMBuildICmp(g->ab, LLVMIntEQ, o.v, LLVMConstInt(g->i64, 0, 0), "n");
        else if (k == TY_FLOAT)
            r = LLVMBuildFCmp(g->ab, LLVMRealOEQ, o.v, LLVMConstReal(g->dbl, 0.0), "n");
        else
            r = LLVMBuildIsNull(g->ab, o.v, "n");
        return val_make(type_prim(TY_BOOL), r);
    }

    if (!o.ty || (o.ty->kind != TY_INT && o.ty->kind != TY_FLOAT))
        ERRV(g, "line %zu: unary '-' needs a numeric operand", n->line);

    if (o.ty->kind == TY_FLOAT) return val_make(o.ty, LLVMBuildFNeg(g->ab, o.v, "n"));
    return val_make(o.ty, LLVMBuildNeg(g->ab, o.v, "n"));
}
