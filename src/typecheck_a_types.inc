/* ===================== type representation ===================== */

static Type ANY_TYPE = {.kind = TY_ANY};

Type *any_type(void) { return &ANY_TYPE; }

/* Every Type this file allocates lands on one reclaim list (see
 * type_release_all). The parser builds them too, through the same
 * constructors, which is why the list is file-wide rather than per-Checker:
 * a Type produced while parsing is still a Type nobody owns in turn. */
static Type *ty_allocs;

static void ty_keep(Type *t) {
    t->tnext = ty_allocs;
    ty_allocs = t;
}

Type *type_prim(TypeKind kind) {
    Type *t = calloc(1, sizeof(Type));
    t->kind = kind;
    ty_keep(t);
    return t;
}

Type *type_list(Type *elem) {
    Type *t = calloc(1, sizeof(Type));
    t->kind = TY_LIST;
    t->elem = elem;
    ty_keep(t);
    return t;
}

Type *type_struct(const char *name) {
    Type *t = calloc(1, sizeof(Type));
    t->kind = TY_STRUCT;
    t->name = strdup(name);
    ty_keep(t);
    return t;
}

Type *type_anon_struct(void) {
    Type *t = calloc(1, sizeof(Type));
    t->kind = TY_STRUCT;
    t->name = NULL;
    ty_keep(t);
    return t;
}

Type *type_enum(const char *name) {
    Type *t = calloc(1, sizeof(Type));
    t->kind = TY_ENUM;
    t->name = strdup(name);
    ty_keep(t);
    return t;
}

Type *type_func(int arity, Type **params, Type *ret) {
    return type_func_arity(arity, 0, arity, params, ret);
}

Type *type_func_arity(int min_arity, int variadic, int max_args, Type **params, Type *ret) {
    Type *t = calloc(1, sizeof(Type));
    t->kind = TY_FUNC;
    t->variadic = variadic ? 1 : 0;
    t->max_args = max_args;
    t->count = min_arity;
    /* Own the param vector: copy it out of the caller (the parser's and the
     * emitters' vectors are arena memory, TODO.md P2 — storing the pointer
     * made type_release_all's free depend on who handed the array in, which
     * the arena deleted the way to tell). The Type graph stays malloc'd and
     * type_release_all frees every t->types unconditionally.
     * calloc, not malloc: the builtin arity table seeds every entry with
     * params == NULL, and a fixed-arity callee's N_CALL branch reads
     * types[i] for expect_compat — an uninitialised slot there is a
     * misaligned-load UB under UBSan (ASan's 0xbe fill makes it fire).
     * NULL means "no static constraint", which expect_compat already
     * treats as loose, exactly like the old TY_ANY seeding. */
    /* Copy out every param slot the type can be called with: for a defaulted
     * parameter list max_args is the total arity and count is the required
     * minimum, and the call checker reads types[i] for i < argc (a call
     * supplying the defaulted params too). A variadic's unbounded tail
     * (max_args == -1) is checked loosely and never indexes types. */
    int ntypes = (max_args > min_arity) ? max_args : min_arity;
    t->types = ntypes > 0 ? calloc((size_t)ntypes, sizeof(Type *)) : NULL;
    if (t->types && params)
        memcpy(t->types, params, (size_t)ntypes * sizeof(Type *));
    t->ret = ret;
    ty_keep(t);
    return t;
}

Type *type_result(void) {
    Type *t = calloc(1, sizeof(Type));
    t->kind = TY_RESULT;
    ty_keep(t);
    return t;
}

/* Record what a `return { ok: X }` unwraps to.
 *
 * `?` needs the payload type statically: the emitters cannot read a map field
 * whose layout they do not know, and they refuse to compile rather than guess
 * (SPEC 8.1 #6). The payload is written onto the *enclosing function's*
 * declared Result type -- c->cur_ret -- not onto the fresh object the literal
 * itself produced. That object is what `callee_t->ret` points at for every
 * call of that function, so a payload recorded there is the one a `?` at any
 * call site reads back.
 *
 * Two `return { ok: X }` in one function that disagree are a type error rather
 * than something to paper over: the function has no single payload type, and
 * picking the first would silently mistype whichever call site read the other.
 * Reported only once per function, on the second and later disagreements, so a
 * function with a consistent payload stays quiet. */
void record_ok_payload(Checker *c, Type *lit_result, Type *payload, size_t line) {
    Type *target = (c->cur_ret && c->cur_ret->kind == TY_RESULT) ? c->cur_ret
                                                                 : lit_result;
    if (!target->elem) {
        target->elem = payload;
        return;
    }
    if (target->elem->kind == TY_ANY || payload->kind == TY_ANY) {
        target->elem = any_type();
        return;
    }
    if (target->elem->kind == payload->kind &&
        (!target->elem->name || !payload->name ||
         strcmp(target->elem->name, payload->name) == 0))
        return;   /* the same payload type, said twice */

    if (c->cur_ret == target)
        ck_fail(c, line, "this function returns { ok: ... } of two different "
                         "types (%s and %s), so '?' has no single payload type",
                ty_str(target->elem), ty_str(payload));
    else
        target->elem = any_type();   /* not in a Result function: stay permissive */
}

void type_release_all(void) {
    Type *t = ty_allocs;
    ty_allocs = NULL; /* so a second call is a no-op, not a double free */
    while (t) {
        Type *next = t->tnext;
        free(t->name);
        if (t->names) {
            for (int i = 0; i < t->count; i++) free(t->names[i]);
            free(t->names);
        }
        /* types[] holds Type* (members or params) that are part of this same
         * graph -- the param vector calloc'd by the checker's Pass C and the
         * copies type_func() makes of caller vectors alike -- so the whole
         * shell goes here, not block by block. Since type_func() copies the
         * caller's array (TODO.md P2: the parser's vectors are arena memory
         * now), every t->types is owned by this graph and freed here. */
        free(t->types);
        free(t);
        t = next;
    }
}

void type_add_member(Type *t, const char *name, Type *ty) {
    if (!t || t->kind != TY_STRUCT) return;
    if (t->count == t->cap) {
        t->cap = t->cap ? t->cap * 2 : 4;
        t->names = realloc(t->names, sizeof(char *) * (size_t)t->cap);
        t->types = realloc(t->types, sizeof(Type *) * (size_t)t->cap);
    }
    t->names[t->count] = strdup(name);
    t->types[t->count] = ty;
    t->count++;
}

static void tp_inner(Type *t) {
    switch (t->kind) {
        case TY_NULL:   printf("null"); break;
        case TY_INT:    printf("int"); break;
        case TY_FLOAT:  printf("float"); break;
        case TY_STRING: printf("string"); break;
        case TY_BOOL:   printf("bool"); break;
        case TY_ANY:    printf("any"); break;
        case TY_RESULT: printf("Result"); break;
        case TY_ENUM:
            printf("%s", t->name ? t->name : "enum");
            break;
        case TY_NS:
            printf("module");
            break;
        case TY_LIST:
            tp_inner(t->elem);
            printf("[]");
            break;
        case TY_FUNC:
            printf("func(");
            for (int i = 0; i < t->count; i++) {
                if (i) printf(", ");
                tp_inner(t->types[i]);
            }
            printf(")");
            if (t->ret) { printf(": "); tp_inner(t->ret); }
            break;
        case TY_STRUCT:
            if (t->name) {
                printf("%s", t->name);
            } else {
                printf("{ ");
                for (int i = 0; i < t->count; i++) {
                    if (i) printf(", ");
                    printf("%s: ", t->names[i]);
                    tp_inner(t->types[i]);
                }
                printf(" }");
            }
            break;
    }
}

void type_print(Type *t) {
    if (!t) { printf("?"); return; }
    tp_inner(t);
}


/* vm_stats() 的返回形状(SPEC §6.2): 7 个数值字段的 map。
 *
 * 解释器里它只是个 map, 检查器本可以按 any 放过去; 但两个编译后端要静态
 * 说出字段类型 —— 否则 s["pid"] 只能落到不透明的 map 读法 (i8*), 一参与
 * 比较就是 icmp ptr vs i64, IR 直接编不过。json() 保持 any: 它的形状是
 * 运行期才知道的, vm_stats 的不是。 */
Type *tc_vm_stats_type(void) {
    static const char *fields[] = {
        "pid", "rss_bytes", "gc_pending_bytes", "gc_threshold_bytes",
        "gc_ceiling_bytes", "gc_request_bytes", "gc_collections",
    };
    Type *t = type_anon_struct();
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; i++)
        type_add_member(t, fields[i], type_prim(TY_FLOAT));
    return t;
}
