/* get(m, k[, default]) emission — the shared core of the get() branch in
 * cg_builtin and of the str()/int()/float()/stringify()/json() accessor
 * shorthand: the interpreter spells str(m, k[, d]) as str(get(m, k[, d]))
 * (builtins.c value_from_map), so the casts desugar to a get() read here
 * too. dnode == NULL is the two-argument form. Kept in step with the text
 * emitter's copy in codegen_call.c. */
static Val emit_get_call(CG *g, Node *mnode, Node *knode, Node *dnode,
                         size_t line)
{
    Val m = cg_expr(g, mnode);
    Val k = cg_expr(g, knode);
    Val d = dnode ? cg_expr(g, dnode) : (Val){ NULL, NULL };
    if (!m.v || !k.v)
        ERRV(g, "line %zu: get() needs a map, a key and a scalar default", line);

    /* The key's value shape, resolved while the receiver still carries its
     * declared field list: boxing a named struct into a map below keeps the
     * field names only at runtime, so the shape has to be read off the SDef
     * first. NULL for an any/list receiver (map_key_shape needs a struct). */
    Type *shape = map_key_shape(g, &m, knode);

    /* A named struct is a raw GEP struct with no runtime map header, so the
     * lume_map_get_* getters would read its first field as the header — a
     * type confusion that segfaulted both native backends on get(p, "f")
     * while the interpreter answered correctly. Box it into a real map
     * first, the conversion print()/str() already use for named structs. */
    if (m.ty && m.ty->name) {
        struct_addr(g, &m);
        Val mm = emit_struct_to_map(g, m.v, m.ty);
        if (!mm.v)
            ERRV(g, "line %zu: get() cannot read struct '%s'",
                 line, m.ty->name);
        m.v = mm.v;
        m.ty = mm.ty;
    }

    /* The flavour follows the *shape* of the key when the map's static
     * type declares it: the value at that key is always the declared
     * type. A default of a different type could only ever fire for an
     * absent key, so it is refused here rather than silently reading the
     * slot through the wrong getter. Without a shape the flavour follows
     * the *default*, and the int read when neither says. */
    const char *fn = "lume_map_get_i";
    Type    *rty = type_prim(TY_INT);
    /* A bool-typed read answers i1 (see the text emitter's copy): the getters
     * are the integer ones, so the result is narrowed to i1 after the call --
     * rty itself stays INT, because the default operand is typed from rty and
     * the helper takes an i64 default. */
    int want_bool = 0;
    if (m.ty && m.ty->kind == TY_ANY &&
        knode && knode->type == N_LITERAL && knode->as.lit.kind == LIT_NUM &&
        !knode->as.lit.is_float) {
        /* An any receiver with an integer key is a list-element read —
         * get(j, 0) on a json array, a str_match list. lume_slot_at takes
         * (slot, i64) and returns a boxed slot, so the read is always
         * `any`; the three-argument form is refused (the slot helper has
         * no absent-key fallback). Mirrors the text emitter's copy. */
        if (d.v)
            ERRV(g, "line %zu: get() on an any list with a default is not "
                    "supported on the native backends", line);
        LLVMTypeRef patA[2] = { g->i8ptr, g->i64 };
        LLVMValueRef rvA = LLVMBuildCall2(g->ab,
                            LLVMFunctionType(g->i8ptr, patA, 2, 0),
                            rt_decl(g, "lume_slot_at", g->i8ptr, patA, 2),
                            (LLVMValueRef[]){ m.v, k.v }, 2, "gl");
        return val_make(type_prim(TY_ANY), rvA);
    }
    /* Key typing, gated before any call is built: a map read takes a string
     * key, a list read an int index (a float index truncates, as the
     * interpreter's does). Without this the operand's own width went into a
     * fixed helper signature and LLVM's verifier rejected the module with an
     * IR fragment instead of a lume: line message. Mirrors the text
     * emitter's gate. */
    {
        int list_recv = m.ty && m.ty->kind == TY_LIST;
        if (list_recv && k.ty && k.ty->kind == TY_FLOAT)
            k = coerce(g, type_prim(TY_INT), k, line);
        if (!k.ty || k.ty->kind != (list_recv ? TY_INT : TY_STRING))
            ERRV(g, "line %zu: get() needs %s", line,
                 list_recv ? "an int index" : "a string key");
    }
    if (m.ty && m.ty->kind == TY_ANY) {
        /* A tagged-any value (a json() parse): the runtime shape is only
         * known at runtime, so the read goes through the slot getters
         * (src/rt.c), chosen by the default's type -- the same mapping
         * the text emitter's copy uses. The result keeps the default's
         * own type where codegen has one: a [] default reads a json
         * array back as a list, a {} default an anonymous map, a string
         * default a string. BOOL keeps the get_flavour mapping (an int
         * read), matching get() on a typed map. */
        if (d.v && d.ty && d.ty->kind != TY_ANY) {
            const char *sfn; Type *srty;
            if (!get_flavour(d.ty, &sfn, &srty))
                ERRV(g, "line %zu: get() cannot read a %s off an any value",
                     line, ty_str(d.ty));
            if (strcmp(sfn, "lume_map_get_i") == 0)      fn = "lume_slot_get_i";
            else if (strcmp(sfn, "lume_map_get_f") == 0) fn = "lume_slot_get_f";
            else if (strcmp(sfn, "lume_map_get_s") == 0) fn = "lume_slot_get_s";
            else if (strcmp(sfn, "lume_map_get_obj") == 0) fn = "lume_slot_get_obj";
            else
                ERRV(g, "line %zu: get() cannot read a %s off an any value",
                     line, ty_str(d.ty));
            rty = d.ty->kind != TY_BOOL ? d.ty : srty;
            if (d.ty->kind == TY_BOOL) want_bool = 1;
        } else {
            /* No default (or an any default): read the cell back boxed
             * as its own tag — the interpreter's dynamic read. Kept in
             * step with the text emitter's copy. */
            fn = "lume_slot_get_any";
            rty = type_prim(TY_ANY);
        }
    } else if (m.ty && m.ty->kind == TY_LIST) {
        /* get(list, i[, default]): an index read — mirrors the text
         * emitter's branch. The element type drives the accessor. */
        Type *et = m.ty->elem;
        /* A bare `list` annotation carries no element type: the read is
         * the dynamic slot path (lume_list_at_slot / any). The default
         * check below still sees the raw et (NULL skips it, as before). */
        const char *atfn = et ? list_at_fn(et) : "lume_list_at_slot";
        if (!atfn)
            ERRV(g, "line %zu: get() cannot index a list of %s",
                 line, et ? ty_str(et) : "unknown");
        if (d.v && d.ty && d.ty->kind != TY_ANY &&
            !(et && d.ty->kind == et->kind) &&
            !(d.ty->kind == TY_BOOL && et && et->kind == TY_INT))
            ERRV(g, "line %zu: get() default is %s but the list holds %s",
                 line, ty_str(d.ty), et ? ty_str(et) : "unknown");
        LLVMTypeRef rty_t = et && et->kind == TY_STRING ? g->i8ptr :
                            et && et->kind == TY_FLOAT ? g->dbl :
                            (!et || et->kind == TY_ANY) ? g->i8ptr : g->i64;
        Type *rty = et && et->kind != TY_ANY ? et : any_type();
        LLVMTypeRef pat[2] = { g->i8ptr, g->i64 };
        /* A bool element reads through the integer accessor and is narrowed
         * to i1 afterwards; declaring the call itself as i1 mismatched the
         * helper's i64 return (mirror of the text emitter's fix). */
        int narrow = et && et->kind == TY_BOOL;
        LLVMValueRef rv = LLVMBuildCall2(g->ab,
                            LLVMFunctionType(narrow ? g->i64 : rty_t, pat, 2, 0),
                            rt_decl(g, atfn, narrow ? g->i64 : rty_t, pat, 2),
                            (LLVMValueRef[]){ m.v, k.v }, 2, "gl");
        if (narrow)
            return val_make(rty, LLVMBuildICmp(g->ab, LLVMIntNE, rv,
                                               LLVMConstInt(g->i64, 0, 0), "gb"));
        return val_make(rty, rv);
    } else {
        if (shape && shape->kind != TY_ANY) {
            const char *sfn; Type *srty;
            if (shape->kind == TY_NULL) {
                /* try()'s err member is exactly this shape: a string when
                 * the lambda failed, a null obj when it did not. Boxed any
                 * read, mirror of codegen_call.c (map_get_ty). */
                sfn = "lume_map_get_slot"; srty = type_prim(TY_ANY);
            } else if (!get_flavour(shape, &sfn, &srty))
                ERRV(g, "line %zu: get() cannot read a value of type %s",
                     line, ty_str(shape));
            if (d.v && d.ty && d.ty->kind != TY_ANY && d.ty->kind != shape->kind &&
                !(d.ty->kind == TY_BOOL && shape->kind == TY_INT) &&
                !(d.ty->kind == TY_INT && shape->kind == TY_BOOL))
                ERRV(g, "line %zu: get() default is %s but key %s holds %s",
                     line, ty_str(d.ty), knode->as.lit.text, ty_str(shape));
            fn = sfn; rty = srty;
            if (shape->kind == TY_BOOL) want_bool = 1;
        } else if (m.ty && m.ty->kind == TY_STRUCT && !m.ty->name &&
                   struct_common_shape(m.ty) == NULL && !d.v) {
            /* Undeclared struct receiver (a list-of-maps literal element,
             * a str_match row, a json-parsed row) with no default: no static
             * field the typed getters could read and no default to infer the
             * flavour from, so this is the interpreter's dynamic read. Hand
             * back a boxed slot (any) -- lume_map_get_slot -- the same boxed
             * representation for-in and get-on-any use. When a default IS
             * present the next branch picks the typed getter by the default's
             * type, which is the correct (and verifier-clean) path for a
             * literal struct like `{ "count": 7 }` whose anon type carries no
             * field names natively. */
            fn = "lume_map_get_slot";
            rty = type_prim(TY_ANY);
        } else if (d.v && d.ty && d.ty->kind != TY_ANY) {
            const char *dfn; Type *drty;
            if (d.ty->kind == TY_NULL) {
                /* Same try()-err rule as the shape path above: a null
                 * default reads the cell as a boxed any. */
                fn = "lume_map_get_slot"; rty = type_prim(TY_ANY);
            } else if (get_flavour(d.ty, &dfn, &drty)) {
                fn = dfn; rty = drty;
                if (d.ty->kind == TY_BOOL) want_bool = 1;
            }
        }
    }
    if (d.v && d.ty && d.ty->kind == TY_BOOL)
        d = coerce(g, type_prim(TY_INT), d, line);

    /* Always three operands: the runtime getters are declared with the
     * default parameter, and a two-operand call against that declaration
     * left the default reading stack garbage — an absent key then handed
     * that garbage back (printed as, e.g., 73896). */
    LLVMTypeRef ats[3] = { g->i8ptr, g->i8ptr, ty_of(g, rty) };
    LLVMValueRef vs[3] = { m.v, k.v,
                           d.v ? d.v : get_zero_default(g, rty) };
    Val r = rt_call(g, rty, fn, 3, ats, vs);
    if (!r.v) ERRV(g, "line %zu: get() failed", line);
    if (want_bool)
        return val_make(type_prim(TY_BOOL),
                        LLVMBuildICmp(g->ab, LLVMIntNE, r.v,
                                      LLVMConstInt(g->i64, 0, 0), "gb"));
    return r;
}

/* Convert an accessor's default expression to the cast's own type —
 * the same lowerings the direct casts build below (int("12x") parses a
 * leading number, float(3) widens, str(3) renders). The interpreter
 * hands the default back verbatim — whatever type it has — but the
 * static accessor answers in the cast's type, so the default crosses
 * the same bridge the cast would build. A bool default widens
 * numerically (the getters' bool defaults always did); a null default
 * is treated as absent, since null is not representable in a scalar
 * cast type and the two-argument form's absent-key answer is the
 * closest static answer. Kept in step with the text emitter's copy. */
static Val acc_default(CG *g, Type *rty, Val d, size_t line)
{
    if (!d.v) return d;
    if (d.ty && d.ty->kind == TY_NULL) return (Val){ NULL, NULL };
    /* A bool default travels as the interpreter's bool representation,
     * i64 — widen it before the same-kind shortcut below can pass an
     * i1 through to a helper that takes i64. */
    if (d.ty && d.ty->kind == TY_BOOL && rty->kind == TY_BOOL)
        return coerce(g, type_prim(TY_INT), d, line);
    if (!d.ty || d.ty->kind == rty->kind) return d;

    if (d.ty->kind == TY_BOOL &&
        (rty->kind == TY_INT || rty->kind == TY_FLOAT || rty->kind == TY_BOOL)) {
        Val i = coerce(g, type_prim(TY_INT), d, line);
        if (!i.v || rty->kind != TY_FLOAT) return i;
        return coerce(g, type_prim(TY_FLOAT), i, line);
    }

    const char *name = NULL;
    LLVMTypeRef pty = NULL, rt = NULL;
    switch (rty->kind) {
    case TY_INT:
        if (d.ty->kind == TY_STRING)     { name = "lume_bi_parse_i64";    pty = g->i8ptr; rt = g->i64; }
        else if (d.ty->kind == TY_FLOAT) { name = "lume_bi_int";          pty = g->dbl;   rt = g->i64; }
        break;
    case TY_FLOAT:
        if (d.ty->kind == TY_STRING)     { name = "lume_bi_parse_double"; pty = g->i8ptr; rt = g->dbl; }
        else if (d.ty->kind == TY_INT)   { name = "lume_bi_float";        pty = g->i64;   rt = g->dbl; }
        break;
    case TY_STRING:
        if (d.ty->kind == TY_INT)        { name = "lume_bi_str_i64";      pty = g->i64;   rt = g->i8ptr; }
        else if (d.ty->kind == TY_FLOAT) { name = "lume_bi_str_double";   pty = g->dbl;   rt = g->i8ptr; }
        else if (d.ty->kind == TY_BOOL)  { name = "lume_bi_str_bool";     pty = g->i64;   rt = g->i8ptr; }
        else if (d.ty->kind == TY_ANY)   { name = "lume_slot_str_scalar"; pty = g->i8ptr; rt = g->i8ptr; }
        else if (d.ty->kind == TY_LIST ||
                 (d.ty->kind == TY_STRUCT && !d.ty->name))
                                        { name = "lume_rt_to_json_obj";  pty = g->i8ptr; rt = g->i8ptr; }
        break;
    case TY_BOOL:
        /* A bool accessor's default crosses by its own truthiness — the
         * same helpers the direct bool() cast dispatches to (value.c
         * value_truthy), answering in the interpreter's bool
         * representation (i64). */
        if (d.ty->kind == TY_INT)        { name = "lume_bi_bool_i";      pty = g->i64;   rt = g->i64; }
        else if (d.ty->kind == TY_STRING){ name = "lume_bi_bool_s";      pty = g->i8ptr; rt = g->i64; }
        else if (d.ty->kind == TY_FLOAT) { name = "lume_bi_bool_f";      pty = g->dbl;   rt = g->i64; }
        else if (d.ty->kind == TY_ANY)   { name = "lume_bi_bool_slot";   pty = g->i8ptr; rt = g->i64; }
        else if (d.ty->kind == TY_LIST ||
                 (d.ty->kind == TY_STRUCT && !d.ty->name))
                                        { name = "lume_bi_bool_obj";    pty = g->i8ptr; rt = g->i64; }
        break;
    default: break;
    }
    if (!name)
        ERRV(g, "line %zu: accessor default cannot convert to %s",
             line, src_type_name(rty));

    LLVMValueRef v[1] = { d.v };
    if (d.ty->kind == TY_BOOL && pty == g->i64)
        v[0] = LLVMBuildZExt(g->ab, d.v, g->i64, "boolarg");
    LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(rt, &pty, 1, 0),
                                    rt_decl(g, name, rt, &pty, 1), v, 1, "b");
    if (!r) ERRV(g, "line %zu: accessor default failed to lower", line);
    return val_make(rty, r);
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
 * type picks the flavour here. Kept in step with the text emitter's
 * copy in codegen_call.c. */
static Val emit_acc_call(CG *g, Node *mnode, Node *knode, Node *dnode,
                         bool is_str, bool is_float, bool is_bool,
                         bool is_any, size_t line)
{
    Val m = cg_expr(g, mnode);
    Val k = cg_expr(g, knode);
    Val d = dnode ? cg_expr(g, dnode) : (Val){ NULL, NULL };
    if (!m.v || !k.v)
        ERRV(g, "line %zu: accessor needs a map and a key", line);

    /* A named struct is a raw GEP struct with no runtime map header, so
     * the helper would read its first field as the header — the same
     * boxing get() does before its getters run. An any receiver is
     * already the boxed slot the slot helpers unpack. */
    if (!is_any && m.ty && m.ty->name) {
        struct_addr(g, &m);
        Val mm = emit_struct_to_map(g, m.v, m.ty);
        if (!mm.v)
            ERRV(g, "line %zu: accessor cannot read struct '%s'",
                 line, m.ty->name);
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

    if (d.v) d = acc_default(g, is_bool ? type_prim(TY_BOOL) : rty, d, line);
    if (g->err[0]) return (Val){ NULL, NULL };

    LLVMTypeRef ats[3] = { g->i8ptr, g->i8ptr, ty_of(g, rty) };
    LLVMValueRef vs[3] = { m.v, k.v, d.v ? d.v : get_zero_default(g, rty) };
    Val r = rt_call(g, rty, fn, 3, ats, vs);
    if (!r.v) ERRV(g, "line %zu: accessor failed", line);
    if (is_bool) {
        LLVMValueRef b = LLVMBuildICmp(g->ab, LLVMIntNE, r.v,
                                       LLVMConstInt(g->i64, 0, 0), "accb");
        if (!b) ERRV(g, "line %zu: accessor failed", line);
        return val_make(type_prim(TY_BOOL), b);
    }
    return r;
}

