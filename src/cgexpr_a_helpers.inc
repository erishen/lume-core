/* cgexpr_a_helpers.inc — codegen_expr.c 的片段：Val / 指令发射助手：val_make、emit_instrf、rt_call、node_type_name、bad
 *
 *  codegen_expr.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_expr.c, build/codegen_expr.o 要重建 —— 见
 *  Makefile 的 CGEXPR_INCS。
 */

Val val_make(Type *ty, const char *v)
{
    Val r;
    r.ty  = ty;
    r.v   = xstrdup(v);
    r.agg = 0;
    return r;
}

Val val_take(Type *ty, char *owned)
{
    Val r;
    r.ty  = ty;
    r.v   = owned;
    r.agg = 0;
    return r;
}

Val val_make_agg(Type *ty, const char *v)
{
    Val r = val_make(ty, v);
    r.agg = 1;
    return r;
}

void struct_addr(CG *g, Val *o)
{
    if (!o->agg || !o->v) return;
    const char *st = llvm_type_of(o->ty);
    if (!st) return;

    char slot[64];
    snprintf(slot, sizeof slot, "%%sa%d", g->tid++);
    EMIT(g, "  %s = alloca %s\n", slot, st);
    EMIT(g, "  store %s %s, %s* %s\n", st, o->v, st, slot);

    free(o->v);
    o->v   = xstrdup(slot);
    o->agg = 0;
}

char *emit_instrf(CG *g, Type *ty, const char *fmt, ...)
{
    const char *lt = llvm_type_of(ty);
    if (!lt) return NULL;

    char name[48];
    snprintf(name, sizeof name, "%%t%d", g->tid++);

    char body[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);

    /* Instruction form is `%r = <opcode> <type> <operands>` — the LLVM type
     * appears exactly once, so `body` carries it and we must not repeat it. */
    EMIT(g, "  %s = %s\n", name, body);
    return xstrdup(name);
}

Val rt_call(CG *g, Type *rty, const char *fn, const char *fmt, ...)
{
    const char *lt = llvm_type_of(rty);
    if (!lt) return (Val){ NULL, NULL, 0 };

    char args[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(args, sizeof args, fmt, ap);
    va_end(ap);

    char body[640];
    snprintf(body, sizeof body, "call %s @%s(%s)", lt, fn, args);

    char *r = emit_instrf(g, rty, "%s", body);
    if (!r) return (Val){ NULL, NULL, 0 };
    return val_take(rty, r);
}

char *emit_instrf_agg(CG *g, const char *fmt, ...)
{
    char name[48];
    snprintf(name, sizeof name, "%%t%d", g->tid++);

    char body[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);

    EMIT(g, "  %s = %s\n", name, body);
    return xstrdup(name);
}

static const char *node_type_name(NodeType t)
{
    switch (t) {
    case N_PROGRAM: return "program";           case N_BLOCK:  return "block";
    case N_LET:     return "let";               case N_IF:     return "if";
    case N_WHILE:   return "while";             case N_FOR:    return "for";
    case N_BREAK:   return "break";             case N_CONTINUE: return "continue";
    case N_RETURN:  return "return";            case N_EXPR_STMT: return "expression statement";
    case N_SERVER:  return "server";            case N_ROUTE:  return "route";
    case N_TOOL:    return "tool";              case N_VERBS:  return "verbs";
    case N_FUNC_DECL: return "func";            case N_TYPE_DECL: return "type";
    case N_ENUM_DECL: return "enum";
    case N_VAR:     return "variable";          case N_ASSIGN: return "assign";
    case N_ASSIGN_MEMBER: return "member assign";              case N_LITERAL: return "literal";
    case N_MAP_LIT: return "struct literal";    case N_LIST_LIT: return "list literal";
    case N_FUNC_LIT: return "closure";          case N_CALL:   return "call";
    case N_MEMBER:  return "field access";      case N_UNARY:  return "unary";
    case N_BINARY:  return "binary";            case N_TERNARY: return "ternary";
    case N_MATCH:   return "match";             case N_CTOR:   return "constructor";
    case N_INDEX:   return "index";             case N_IMPORT: return "import";
    case N_IF_LET: return "if-let";
    case N_LET_PAT: return "let-pattern";
    case N_LET_EXPR: return "let-expression";
    case N_STRUCT_UPDATE: return "struct update";
    }
    return "node";
}

const char *bad(Node *n, const char *what)
{
    /* Short-lived description of an unsupported construct. Must NOT write
     * into g->err: both callers pass the result straight to ERRV/ERRX, whose
     * ERR_SET would then snprintf over a source and destination that overlap
     * (-Wrestrict). A small ring keeps the string alive for that one
     * expression; ty_str in typecheck.c uses the same pattern. */
    static char bufs[4][160];
    static unsigned next;
    char *buf = bufs[next++ % 4];
    snprintf(buf, sizeof bufs[0],
             "line %zu: %s (%s) is not supported by the native backend yet",
             n ? n->line : 0, node_type_name(n->type), what);
    return buf;
}
