/* csig_03_types.inc — codegen_sig.c 的片段：类型比较与描述：types_eq / ret_shape_eq / type_desc / pin_slot
 *
 *  codegen_sig.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_sig.c, build/codegen_sig.o 要重建 —— 见
 *  Makefile 的 CSIG_INCS。
 */

static int types_eq(Type *a, Type *b)
{
    if (a == b) return 1;
    if (!a || !b || a->kind != b->kind) return 0;
    if (a->kind == TY_STRUCT) {
        /* A struct literal is anonymous and still fills a named parameter:
         * `sq_dist({ x: 3, y: 4 }, ..)` against `Point` is the normal way to
         * call it, so an unnamed struct matches any named one. */
        if (!a->name || !b->name) return 1;
        return strcmp(a->name, b->name) == 0;
    }
    if (a->kind == TY_ENUM) {
        /* Two enums with different names are different types even though
         * both travel as i8*: `describe(c: Color)` must not silently accept
         * a `Tag` value. Unnamed shells match anything named, as structs
         * do. */
        if (!a->name || !b->name) return 1;
        return strcmp(a->name, b->name) == 0;
    }
    if (a->kind == TY_LIST) return types_eq(a->elem, b->elem);
    return 1;                     /* every remaining kind is a primitive */
}

/* Strict return-shape equality for the multi-shape widening in N_RETURN.
 * types_eq treats an anonymous struct as compatible with any named one (a
 * map literal fills a named parameter — the normal call shape), but two
 * returns that differ in field count/names cannot share one return slot, so
 * the looser rule would keep respond()'s Decision and { status, type, body }
 * returns "equal" and the emitter would demand a 5-field Decision from a
 * 3-field literal. */
static int ret_shape_eq(CG *g, Type *a, Type *b)
{
    if (a == b) return 1;
    if (!a || !b || a->kind != b->kind) return 0;
    if (a->kind == TY_STRUCT) {
        if (a->name && b->name) return strcmp(a->name, b->name) == 0;
        if (!a->name && !b->name) {
            /* two anonymous shapes: field-for-field */
            if (a->count != b->count) return 0;
            for (int i = 0; i < a->count; i++) {
                int j = -1;
                for (int k = 0; k < b->count; k++)
                    if (strcmp(a->names[i], b->names[k]) == 0) { j = k; break; }
                if (j < 0) return 0;
                if (!types_eq(a->types[i], b->types[j])) return 0;
            }
            return 1;
        }
        /* one named, one anonymous: the named shape's declared field set
         * must match the literal's, so they are the same runtime shape. */
        const char *nm = a->name ? a->name : b->name;
        Type *anon = a->name ? b : a;
        SDef *sd = sdef_find(&g->structs, nm);
        if (!sd || sd->count != anon->count) return 0;
        for (int i = 0; i < sd->count; i++) {
            int j = -1;
            for (int k = 0; k < anon->count; k++)
                if (strcmp(sd->names[i], anon->names[k]) == 0) { j = k; break; }
            if (j < 0) return 0;
        }
        return 1;
    }
    if (a->kind == TY_LIST) return ret_shape_eq(g, a->elem, b->elem);
    return 1;                     /* every remaining kind is a primitive */
}

/* A name for a type, for diagnostics. */

static void type_desc(Type *t, char *buf, size_t n)
{
    switch (t ? t->kind : TY_NULL) {
    case TY_INT:    snprintf(buf, n, "int"); break;
    case TY_FLOAT:  snprintf(buf, n, "float"); break;
    case TY_STRING: snprintf(buf, n, "string"); break;
    case TY_BOOL:   snprintf(buf, n, "bool"); break;
    case TY_LIST:   { type_desc(t->elem, buf, n);
                      size_t len = strlen(buf);
                      if (len + 2 < n) { buf[len] = '['; buf[len + 1] = ']'; buf[len + 2] = '\0'; }
                      break; }
    case TY_STRUCT: snprintf(buf, n, "%s", t->name ? t->name : "struct"); break;
    case TY_ENUM:   snprintf(buf, n, "%s", t->name ? t->name : "enum"); break;
    default:        snprintf(buf, n, "?"); break;
    }
}

/* Pin lambda parameter `slot` to `et`. `placeholder` marks a type pinned
 * only because the list's element type was not knowable yet (an empty/any
 * list pins INT as a spellable stand-in — the loop never reads such a list,
 * len == 0), so a later fixed-point round that resolves the real element
 * type upgrades it; a real pin meeting a different type is a
 * one-shape-per-lambda conflict, reported like every other signature
 * clash. Without the placeholder, a first round that only sees list(any)
 * would freeze the item parameter at INT and read a double list by its
 * i64 slots, with no way for the fixed point to correct it. */

static int pin_slot(CG *g, Sig *ls, int slot, Type *et, int placeholder,
                    size_t line)
{
    if (!et || slot >= ls->arity) return 0;
    Type *cur = ls->params[slot];
    if (!cur) {
        ls->params[slot] = et;
        if (placeholder) ls->phmask |= (1u << slot);
        else             ls->phmask &= ~(1u << slot);
        return 1;
    }
    if (types_eq(cur, et)) return 0;
    if (ls->phmask & (1u << slot)) {
        /* Placeholder (INT from an any/empty list) → the real element
         * type: upgrade and forget the placeholder. */
        ls->params[slot] = et;
        ls->phmask &= ~(1u << slot);
        return 1;
    }
    char want[32], got[32];
    type_desc(cur, want, sizeof want);
    type_desc(et, got, sizeof got);
    ERR_SET(g, "line %zu: the closure's parameter %d was already resolved "
               "as a %s, but this call resolves it as a %s — one closure "
               "shape per lambda", line, slot + 1, want, got);
    return 0;
}

/* Walk a function body: type every argument whose parameter is still unknown,
 * and take the return type from the first `return` that has an inferable
 * expression. Returns the number of slots it filled, which is what drives the
 * fixed-point loop below. ERRX on the first thing it cannot name. */
