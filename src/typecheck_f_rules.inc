/* Resolve a named struct reference to its definition (or TY_ANY). */
Type *resolve(Checker *c, Type *t, size_t line) {
    if (!t) return any_type();
    if (t->kind == TY_STRUCT && t->name) {
        StructDef *d = find_struct(c, t->name);
        if (!d) {
            EnumDef *e = find_enum(c, t->name);
            if (e) return e->type;
            /* Types exported by an imported module are already fully formed
             * (the dependency is type-checked before the importer), so they
             * are usable directly even though they are not registered in
             * this file's struct table. */
            if (t->count > 0) return t;
            ck_fail(c, line, "unknown type '%s'", t->name);
            return any_type();
        }
        return d->type;
    }
    return t;
}

/* Is a value of type `src` assignable to a slot of type `dst`? */
bool type_compat(Checker *c, Type *src, Type *dst, size_t line) {
    if (!src || src->kind == TY_ANY) return true;
    if (!dst || dst->kind == TY_ANY) return true;
    if (src->kind == TY_NULL) return true;          /* all types nullable */
    if (src->kind == TY_INT && dst->kind == TY_FLOAT) return true; /* widen */
    if (src->kind != dst->kind) {
        /* A TY_STRUCT shell is what the parser produces for every ident
         * type; after resolve() the enum side is TY_ENUM. If the kinds
         * disagree but the names agree, one of the two is an unresolved
         * shell spelling the same declared type — accept it by name. */
        bool s_named = (src->kind == TY_ENUM || src->kind == TY_STRUCT) && src->name;
        bool d_named = (dst->kind == TY_ENUM || dst->kind == TY_STRUCT) && dst->name;
        if (s_named && d_named && strcmp(src->name, dst->name) == 0)
            return true;
        return false;
    }

    switch (src->kind) {
        case TY_LIST:
            return type_compat(c, src->elem, dst->elem, line);
        case TY_ENUM:
            return src->name && dst->name &&
                   strcmp(src->name, dst->name) == 0;
        case TY_STRUCT: {
            if (src->name && dst->name)
                return strcmp(src->name, dst->name) == 0;
            /* A bare `map` annotation is an empty anonymous struct
             * (type_anon_struct, see parser.c): it names the dynamic map
             * container, whose fields only exist at runtime, so any
             * *anonymous* struct — a map literal or a map-returning
             * builtin — satisfies it. A named struct stays strict: it has
             * a declared shape, not a runtime one. */
            if (!dst->name && dst->count == 0 && !src->name) return true;
            /* need field shape comparison */
            if (src->count != dst->count) return false;
            for (int i = 0; i < src->count; i++) {
                int j = -1;
                for (int k = 0; k < dst->count; k++)
                    if (strcmp(src->names[i], dst->names[k]) == 0) { j = k; break; }
                if (j < 0 || !type_compat(c, src->types[i], dst->types[j], line))
                    return false;
            }
            return true;
        }
        case TY_FUNC: {
            if (src->count != dst->count) return false;
            for (int i = 0; i < src->count; i++)
                if (!type_compat(c, src->types[i], dst->types[i], line))
                    return false;
            return type_compat(c, src->ret, dst->ret, line);
        }
        default:
            return true; /* equal primitive kinds */
    }
}

/* Does an expression evaluate in a boolean context? */
bool is_bool_ok(Checker *c, Type *t, size_t line) {
    if (!t || t->kind == TY_ANY) return true;
    if (t->kind == TY_BOOL) return true;
    ck_fail(c, line, "expected bool, got %s", ty_str(t));
    return false;
}

/* Wire `expected` into the returned type: a value of type `actual` must be
 * assignable to an `expected` slot. Same rule as N_LET/N_ASSIGN/N_RETURN,
 * so call args, list elements and struct fields get static guarantees too
 * instead of a generic runtime error. ANY on either side stays loose. */
void expect_compat(Checker *c, Type *actual, Type *expected,
                          size_t line, const char *what) {
    if (c->failed) return;
    if (!expected || expected->kind == TY_ANY) return;
    if (!actual || actual->kind == TY_ANY) return;
    if (!type_compat(c, actual, expected, line))
        ck_fail(c, line,
                "%s: cannot use a value of type %s where %s is expected",
                what, ty_str(actual), ty_str(expected));
}

/* Static statement in a type; combines ARITH with the widening rule so
 * `1 + 2` is int but `1 + 2.5` is float. */
Type *arith_result(Type *a, Type *b) {
    if (!a || a->kind == TY_ANY || !b || b->kind == TY_ANY) return any_type();
    if (a->kind == TY_FLOAT || b->kind == TY_FLOAT) {
        Type *f = type_prim(TY_FLOAT);
        return f;
    }
    Type *i = type_prim(TY_INT);
    return i;
}
