/* cgcall_c_acc.inc — acc_default / emit_acc_call
 *
 *  codegen_call.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_call.c, build/codegen_call.o 要重建 —— 见
 *  Makefile 的 CG_CALL_INCS。
 */

static Val acc_default(CG *g, Type *rty, Val d, size_t line)
{
    if (!d.v) return d;
    if (d.ty && d.ty->kind == TY_NULL) { free(d.v); return (Val){ NULL, NULL, 0 }; }
    /* A bool default travels as the interpreter's bool representation,
     * i64 — widen it before the same-kind shortcut below can pass an
     * i1 through to a helper that takes i64. */
    if (d.ty && d.ty->kind == TY_BOOL && rty->kind == TY_BOOL)
        return coerce(g, type_prim(TY_INT), d, line);
    if (!d.ty || d.ty->kind == rty->kind) return d;

    /* A bool default widens numerically — the widening the getters'
     * bool defaults always used (the interpreter hands the bool itself
     * back; the static accessor answers in the cast's type). For a bool
     * accessor the helper's answer IS the interpreter's bool
     * representation (i64), so the widening is the whole conversion. */
    if (d.ty->kind == TY_BOOL &&
        (rty->kind == TY_INT || rty->kind == TY_FLOAT || rty->kind == TY_BOOL)) {
        Val i = coerce(g, type_prim(TY_INT), d, line);
        if (!i.v) return i;
        if (rty->kind != TY_FLOAT) return i;
        /* coerce() already freed i.v on its way out (val_take semantics) —
         * freeing it again here is the double free the float leg hit. */
        return coerce(g, type_prim(TY_FLOAT), i, line);
    }

    const char *fn = NULL, *pty = NULL, *rs = NULL;
    switch (rty->kind) {
    case TY_INT:
        if (d.ty->kind == TY_STRING)      { fn = "@lume_bi_parse_i64";  pty = "i8*";   rs = "i64"; }
        else if (d.ty->kind == TY_FLOAT)  { fn = "@lume_bi_int";        pty = "double"; rs = "i64"; }
        break;
    case TY_FLOAT:
        if (d.ty->kind == TY_STRING)      { fn = "@lume_bi_parse_double"; pty = "i8*"; rs = "double"; }
        else if (d.ty->kind == TY_INT)    { fn = "@lume_bi_float";      pty = "i64";   rs = "double"; }
        break;
    case TY_STRING:
        if (d.ty->kind == TY_INT)         { fn = "@lume_bi_str_i64";    pty = "i64";   rs = "i8*"; }
        else if (d.ty->kind == TY_FLOAT)  { fn = "@lume_bi_str_double"; pty = "double"; rs = "i8*"; }
        else if (d.ty->kind == TY_BOOL)   { fn = "@lume_bi_str_bool";   pty = "i64";   rs = "i8*"; }
        else if (d.ty->kind == TY_ANY)    { fn = "@lume_slot_str_scalar"; pty = "i8*"; rs = "i8*"; }
        else if (d.ty->kind == TY_LIST ||
                 (d.ty->kind == TY_STRUCT && !d.ty->name))
                                          { fn = "@lume_rt_to_json_obj"; pty = "i8*"; rs = "i8*"; }
        break;
    case TY_BOOL:
        /* A bool accessor's default crosses by its own truthiness — the
         * same helpers the direct bool() cast dispatches to (value.c
         * value_truthy), answering in the interpreter's bool
         * representation (i64). */
        if (d.ty->kind == TY_INT)         { fn = "@lume_bi_bool_i";    pty = "i64";    rs = "i64"; }
        else if (d.ty->kind == TY_STRING) { fn = "@lume_bi_bool_s";    pty = "i8*";    rs = "i64"; }
        else if (d.ty->kind == TY_FLOAT)  { fn = "@lume_bi_bool_f";    pty = "double"; rs = "i64"; }
        else if (d.ty->kind == TY_ANY)    { fn = "@lume_bi_bool_slot"; pty = "i8*";    rs = "i64"; }
        else if (d.ty->kind == TY_LIST ||
                 (d.ty->kind == TY_STRUCT && !d.ty->name))
                                          { fn = "@lume_bi_bool_obj";  pty = "i8*";    rs = "i64"; }
        break;
    default: break;
    }
    if (!fn) {
        free(d.v);
        ERRV(g, "line %zu: accessor default cannot convert to %s",
             line, ty_str(rty));
    }

    /* The runtime's bool builtins take the interpreter's bool
     * representation (i64), so an i1 default widens before the call. */
    if (d.ty->kind == TY_BOOL && strcmp(pty, "i64") == 0) {
        char *w = emit_instrf(g, type_prim(TY_BOOL), "zext i1 %s to i64", d.v);
        free(d.v);
        if (!w) return (Val){ NULL, NULL, 0 };
        d.v = w;
    }
    char tmp[48];
    snprintf(tmp, sizeof tmp, "%%c%d", g->tid++);
    EMIT(g, "  %s = call %s %s(%s %s)\n", tmp, rs, fn, pty, d.v);
    free(d.v);
    return val_make(rty, tmp);
}

/* str/int/float/bool accessor emission: int(m, "k"[, d]) and friends —
 * the interpreter's value_from_map + native_int/native_float/
 * native_str/native_bool (src/builtins.c), where the answer is ALWAYS
 * the cast's own type no matter what the field holds or what the
 * default is. That is why this exists next to emit_get_call instead of
 * routing through it: there, a default whose type differs from the
 * key's declared shape is refused (a get() default of the wrong type
 * would read the slot through the wrong getter), but for an accessor a
 * mismatched default is the normal case — `int(acc, "n", 0)` reading
 * the string "42" is the point of the sugar. The runtime helpers
 * lume_map_acc_* / lume_slot_acc_* (src/rt.c) carry the interpreter's
 * whole table, so neither the field's static type nor the default's
 * type picks the flavour here. Kept in step with the llvm emitter's
 * copy. */
static Val emit_acc_call(CG *g, Node *mnode, Node *knode, Node *dnode,
                         bool is_str, bool is_float, bool is_bool,
                         bool is_any, size_t line)
{
    Val m = cg_expr(g, mnode);
    Val k = cg_expr(g, knode);
    Val d = dnode ? cg_expr(g, dnode) : (Val){ NULL, NULL, 0 };
    if (!m.v || !k.v) {
        drop_vals(&m, &k, &d);
        ERRV(g, "line %zu: accessor needs a map and a key", line);
    }

    /* A named struct is a raw GEP struct with no runtime map header, so
     * the helper would read its first field as the header — the same
     * boxing get() does before its getters run. An any receiver is
     * already the boxed slot the slot helpers unpack. */
    if (!is_any && m.ty && m.ty->name) {
        struct_addr(g, &m);
        Val mm = emit_struct_to_map(g, m.v, m.ty);
        if (!mm.v) {
            free(m.v); free(k.v); free(d.v);
            ERRV(g, "line %zu: accessor cannot read struct '%s'",
                 line, m.ty->name);
        }
        free(m.v);
        m.v = mm.v;
        m.ty = mm.ty;
    }

    /* The helpers answer the cast's own type; bool answers the
     * interpreter's bool representation (i64), narrowed to i1 below
     * like the direct bool() cast does. */
    Type *rty = is_str ? type_prim(TY_STRING)
             : is_float ? type_prim(TY_FLOAT)
                        : type_prim(TY_INT);
    const char *fn = is_str ? (is_any ? "lume_slot_acc_s" : "lume_map_acc_s")
                   : is_float ? (is_any ? "lume_slot_acc_f" : "lume_map_acc_f")
                   : is_bool ? (is_any ? "lume_slot_acc_b" : "lume_map_acc_b")
                             : (is_any ? "lume_slot_acc_i" : "lume_map_acc_i");

    if (d.v) {
        d = acc_default(g, is_bool ? type_prim(TY_BOOL) : rty, d, line);
        if (g->err[0]) {
            free(m.v); free(k.v);
            return (Val){ NULL, NULL, 0 };
        }
    }

    char dflt[96];
    const char *darg;
    if (d.v) {
        snprintf(dflt, sizeof dflt, "%s %s", rt_arg_type(rty), d.v);
        darg = dflt;
        free(d.v);
    } else if (rty->kind == TY_STRING) {
        /* The two-argument form's absent-key answer is the interpreter's
         * str_of_value(null): the runtime renders that word for a NULL
         * default. */
        darg = "i8* null";
    } else if (rty->kind == TY_FLOAT) {
        darg = "double 0.0";
    } else {
        /* int, float and bool all answer the flavour's zero (the
         * interpreter's val_num(0) / value_truthy(null)). */
        darg = "i64 0";
    }
    Val r = rt_call(g, rty, fn, "i8* %s, i8* %s, %s", m.v, k.v, darg);
    free(m.v); free(k.v);
    if (!r.v) ERRV(g, "line %zu: accessor failed", line);
    if (is_bool) {
        char *bv = emit_instrf(g, type_prim(TY_BOOL), "trunc i64 %s to i1", r.v);
        free(r.v);
        if (!bv) ERRV(g, "line %zu: accessor failed", line);
        return val_take(type_prim(TY_BOOL), bv);
    }
    return r;
}

/* Crypt bridge argument coercion (2026-11-30). The interpreter reports a
 * wrong-typed argument at runtime (vm_set_error → try captures it); the
 * native emitters must do the same rather than reject at compile time, or
 * `try(() => sha256(42))` would never compile. Returns an i8* string value
 * suitable for a bridge call: a real string argument passes through, any
 * other type emits lume_error_set(msg) and yields an empty string so try()
 * sees the error while the IR stays well-typed. */
static char *cg_crypt_arg(CG *g, Node *arg, const char *errmsg)
{
    Val v = cg_expr(g, arg);
    if (v.v && v.ty && v.ty->kind == TY_STRING) return v.v;
    free(v.v);
    char *m = cg_string_val(g, errmsg, strlen(errmsg));
    EMIT(g, "  call void @lume_error_set(i8* %s)\n", m);
    free(m);
    return cg_string_val(g, "", 0);
}
