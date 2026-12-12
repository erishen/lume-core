/* ============================================================================
 * interp_d_expr.inc — expression cases, one function each
 *
 * A fragment of interp.c, not a translation unit: it is #included by
 * interp.c in section order, so editing here is editing interp.c. Anything
 * that rebuilds build/interp.o must therefore depend on these fragments --
 * see INTERP_INCS in the Makefile.
 * ========================================================================== */

/* ---------- expression cases, one function each ---------- */

static void eval_expr_literal(VM *vm, Node *n) {
    switch (n->as.lit.kind) {
        case LIT_NUM:
            /* Integers keep their i64 (docs/SPEC.md); only float literals take
             * the double slot. Pushing both through val_num() is what used to
             * round every int past 2^53. */
            if (n->as.lit.is_float) vm_push(vm, val_float(n->as.lit.num));
            else                   vm_push(vm, val_int(n->as.lit.inum));
            return;
        case LIT_TRUE: vm_push(vm, val_bool(true)); return;
        case LIT_FALSE: vm_push(vm, val_bool(false)); return;
        case LIT_NULL: vm_push(vm, val_null()); return;
        case LIT_STR: {
            int len = 0;
            char *txt = unescape_literal(n->as.lit.text, n->as.lit.len, &len);
            vm_push(vm, make_string(vm, txt, (size_t)len));
            free(txt);
            return;
        }
    }
    return;
}

/* `m["k"]` / `l[0]`. The index expression is evaluated first and left on the
 * stack, then the container, so this reads like the two-argument `get()` it
 * replaces -- but strictly: a missing key or an out-of-range index is an
 * error, where `get()` returns null and `el()` takes a default. The strictness
 * is the point of having the syntax (SPEC 6.2).
 *
 * A negative index counts from the end, so `l[-1]` is the last element. That
 * is resolved here, once, rather than in every accessor the two native backends
 * end up calling -- they normalise the same way. */
static void eval_expr_index(VM *vm, Node *n, Env *env) {
    eval_expr(vm, n->as.index.index, env);
    if (vm->error) return;
    eval_expr(vm, n->as.index.obj, env);
    if (vm->error) return;

    Value objv = vm_pop(vm);      /* container */
    Value ixv  = vm_pop(vm);      /* index */
    Value out  = val_null();

    if (!IS_OBJ(objv)) {
        vm_set_error(vm, "cannot index into a non-container value");
        return;
    }
    Obj *o = AS_OBJ(objv);

    if (o->type == OBJ_MAP) {
        if (!IS_OBJ(ixv) || AS_OBJ(ixv)->type != OBJ_STRING) {
            vm_set_error(vm, "a map key must be a string");
            return;
        }
        const char *key = obj_string(AS_OBJ(ixv));
        int found = 0;
        Value v = map_get(vm, o, key, &found);
        if (!found) {
            /* One shared message across backends: the native emitters report
             * "index read failed" (codegen_expr.c), so try() captures an
             * identical string everywhere. The interpreter used to name the
             * key here; the detail stays in the map for diagnostics. */
            vm_set_error(vm, "index read failed");
            return;
        }
        out = v;
    } else if (o->type == OBJ_LIST) {
        if (!IS_NUM(ixv)) {
            vm_set_error(vm, "a list index must be an int");
            return;
        }
        long i = (long)AS_NUM(ixv);
        if (i < 0) i += o->as.list.count;   /* -1 is the last element */
        if (i < 0 || i >= o->as.list.count) {
            vm_set_error(vm, "index read failed");
            return;
        }
        out = o->as.list.items[i];
    } else {
        vm_set_error(vm, "cannot index into this value");
        return;
    }
    vm_push(vm, out);
}

static void eval_expr_member(VM *vm, Node *n, Env *env) {
    eval_expr(vm, n->as.member.obj, env);
    if (vm->error) return;
    Value objv = vm_peek(vm, 0);
    if (IS_OBJ(objv)) {
        Obj *o = AS_OBJ(objv);
        if (o->type == OBJ_MAP) {
            /* An anonymous map answers `.len` / `.length` with its key count.
             * The list and the string below do the same, and both native
             * backends already route `.len` to lume_map_len — the interpreter
             * must not be the one leg that refuses it. */
            if (!o->sname &&
                (strcmp(n->as.member.name, "len") == 0 ||
                 strcmp(n->as.member.name, "length") == 0)) {
                vm_pop(vm);
                vm_push(vm, val_int((long long)o->as.map.count));
                return;
            }
            /* A map carrying a static struct name (sname, set when a literal
             * is bound to a named type) is not a bare bag of keys: `.len` is
             * the field the user declared, which is what both native backends
             * read. The lookup below answers it, and a struct with no such
             * field fails the way the compiler fails — it must not quietly
             * hand back a member count. */
            int found = 0;
            Value v = map_get(vm, o, n->as.member.name, &found);
            if (!found) {
                /* Member type is known statically (tool handler args
                 * typed by the schema): a missing key reads as the
                 * type's zero value instead of failing. */
                if (n->as.member.type) {
                    Value z = vm_zero_value(vm, n->as.member.type);
                    vm_pop(vm);
                    vm_push(vm, z);
                    return;
                }
                vm_set_error(vm, "line %zu: map has no field '%s'", n->line, n->as.member.name);
                return;
            }
            vm_pop(vm);
            vm_push(vm, v);
            return;
        }
        if (o->type == OBJ_STRING &&
            (strcmp(n->as.member.name, "len") == 0 ||
             strcmp(n->as.member.name, "length") == 0)) {
            vm_pop(vm);
            vm_push(vm, val_int((long long)o->as.str.len));
            return;
        }
        if (o->type == OBJ_LIST &&
            (strcmp(n->as.member.name, "len") == 0 ||
             strcmp(n->as.member.name, "length") == 0)) {
            vm_pop(vm);
            vm_push(vm, val_int(o->as.list.count));
            return;
        }
        if (o->type == OBJ_ENV) {
            /* `import "x" as ns` — read a module export */
            Env *e = (Env *)o;
            int found = 0;
            Value v = env_get(e, n->as.member.name, &found);
            if (!found) {
                vm_set_error(vm, "line %zu: module has no export '%s'",
                             n->line, n->as.member.name);
                return;
            }
            vm_pop(vm);
            vm_push(vm, v);
            return;
        }
    }
    vm_set_error(vm, "line %zu: cannot read field '%s' on this value",
                 n->line, n->as.member.name);
    return;
}

static void eval_expr_binary(VM *vm, Node *n, Env *env) {
    Op op = n->as.binary.op;
    if (op == OP_AND || op == OP_OR) {
        /* short-circuit: never evaluate the right operand unless the
         * left decides the result (b != 0 and a / b > 1 must not
         * divide by zero when b == 0) */
        eval_expr(vm, n->as.binary.left, env);
        if (vm->error) return;
        bool lt = value_truthy(vm_pop(vm));
        if ((op == OP_AND && !lt) || (op == OP_OR && lt)) {
            vm_push(vm, val_bool(lt));
            return;
        }
        eval_expr(vm, n->as.binary.right, env);
        if (vm->error) return;
        bool rt = value_truthy(vm_pop(vm));
        vm_push(vm, val_bool(op == OP_AND ? (lt && rt) : (lt || rt)));
        return;
    }
    eval_expr(vm, n->as.binary.left, env);
    if (vm->error) return;
    eval_expr(vm, n->as.binary.right, env);
    if (vm->error) return;
    Value r = vm_pop(vm);
    Value l = vm_pop(vm);

    if (n->as.binary.op == OP_EQ || n->as.binary.op == OP_NE) {
        bool eq = values_equal(l, r);
        vm_push(vm, val_bool(n->as.binary.op == OP_EQ ? eq : !eq));
        return;
    }

    /* string concatenation with + */
    if (n->as.binary.op == OP_ADD &&
        IS_OBJ(l) && AS_OBJ(l)->type == OBJ_STRING &&
        IS_OBJ(r) && AS_OBJ(r)->type == OBJ_STRING) {
        Obj *a = AS_OBJ(l), *b = AS_OBJ(r);
        size_t total = a->as.str.len + b->as.str.len;
        char *buf = malloc(total + 1);
        /* malloc is unchecked two lines below this; on a NULL return the
         * terminator write would land on NULL. */
        if (!buf) { vm_set_error(vm, "out of memory"); return; }
        if (total) {
            memcpy(buf, obj_string(a), a->as.str.len);
            memcpy(buf + a->as.str.len, obj_string(b), b->as.str.len);
        }
        buf[total] = '\0';
        Value s = make_string(vm, buf, total);
        free(buf);
        vm_push(vm, s);
        return;
    }

    if (!IS_NUM(l) || !IS_NUM(r)) {
        vm_set_error(vm, "line %zu: operator needs numbers", n->line);
        return;
    }
    /* int op int is i64 arithmetic, wrapping like the native backends'
     * unadorned `add i64` (docs/SPEC.md §integers). Everything else promotes
     * to double. This must not be reordered into a single double path: doing
     * so is what made `m + 1` saturate in the interpreter while the native
     * backends wrapped, i.e. the same program meant two different numbers.
     * `/` and `%` promote even for two ints, because `/` is documented as
     * floating-point division (7 / 2 == 3.5) and codegen widens to match. */
    if (IS_INT(l) && IS_INT(r) &&
        n->as.binary.op != OP_DIV && n->as.binary.op != OP_MOD) {
        long long a = AS_INT(l), b = AS_INT(r);
        switch (n->as.binary.op) {
            case OP_ADD: vm_push(vm, val_int((long long)((unsigned long long)a + (unsigned long long)b))); return;
            case OP_SUB: vm_push(vm, val_int((long long)((unsigned long long)a - (unsigned long long)b))); return;
            case OP_MUL: vm_push(vm, val_int((long long)((unsigned long long)a * (unsigned long long)b))); return;
            case OP_BITAND: vm_push(vm, val_int(a & b)); return;
            case OP_BITOR:  vm_push(vm, val_int(a | b)); return;
            case OP_BITXOR: vm_push(vm, val_int(a ^ b)); return;
            /* 移位中缀（2026-11-04 自 lume e75d836 移植）：移位数掩 0..63 防 UB；
             * `<<` 逻辑左移、`>>` 逻辑右移（无符号），与 shl/shr builtin 语义统一。 */
            case OP_SHL: vm_push(vm, val_int((long long)((unsigned long long)a << (b & 63)))); return;
            case OP_SHR: vm_push(vm, val_int((long long)((unsigned long long)a >> (b & 63)))); return;
            case OP_LT:  vm_push(vm, val_bool(a <  b)); return;
            case OP_LE:  vm_push(vm, val_bool(a <= b)); return;
            case OP_GT:  vm_push(vm, val_bool(a >  b)); return;
            case OP_GE:  vm_push(vm, val_bool(a >= b)); return;
            default: vm_push(vm, val_null()); return;
        }
    }
    double a = AS_NUM(l), b = AS_NUM(r);
    switch (n->as.binary.op) {
        case OP_ADD: vm_push(vm, val_float(a + b)); return;
        case OP_SUB: vm_push(vm, val_float(a - b)); return;
        case OP_MUL: vm_push(vm, val_float(a * b)); return;
        case OP_DIV:
            if (b == 0) { vm_set_error(vm, "division by zero"); return; }
            vm_push(vm, val_float(a / b));
            return;
        case OP_MOD:
            if (b == 0) { vm_set_error(vm, "modulo by zero"); return; }
            /* Integer modulo stays integer (and keeps C's sign convention:
             * the result takes the dividend's sign) so that `n % 2` on a large
             * int is not routed through fmod's double. Computed from AS_INT,
             * not the widened a/b — a % b on doubles would be UB for values
             * that are not exactly representable.
             *
             * Both emitters reject `%` on floats outright
             * ("'%' does not apply to floats", codegen_expr.c / llvm_codegen.c),
             * so the interpreter must refuse it too rather than answer with
             * fmod: the three have to agree byte-for-byte (docs/SPEC.md §6). */
            if (IS_INT(l) && IS_INT(r)) {
                long long ia = AS_INT(l), ib = AS_INT(r);
                vm_push(vm, val_int(ia % ib));
            } else {
                vm_set_error(vm, "line %zu: '%%' does not apply to floats",
                             n->line);
                return;
            }
            return;
        case OP_LT: vm_push(vm, val_bool(a < b)); return;
        case OP_LE: vm_push(vm, val_bool(a <= b)); return;
        case OP_GT: vm_push(vm, val_bool(a > b)); return;
        case OP_GE: vm_push(vm, val_bool(a >= b)); return;
        default: vm_push(vm, val_null()); return;
    }
}

static void eval_expr_call(VM *vm, Node *n, Env *env) {
    eval_expr(vm, n->as.call.callee, env);
    if (vm->error) return;
    for (int i = 0; i < n->as.call.argc; i++) {
        eval_expr(vm, n->as.call.args[i], env);
        if (vm->error) return;
    }
    /* stack now: [callee, a0..an-1] */
    Value callee = vm_peek(vm, n->as.call.argc);
    if (!IS_OBJ(callee) ||
        (AS_OBJ(callee)->type != OBJ_FUNC && AS_OBJ(callee)->type != OBJ_NATIVE)) {
        vm_set_error(vm, "line %zu: trying to call a non-function", n->line);
        return;
    }
    call_function(vm, callee, n->as.call.argc);
    if (vm->error) return;
    if (!n->as.call.propagate) return;
    /* `?` — unwrap a Result: `{ err: e }` propagates up like a
     * return; `{ ok: v }` becomes the expression's value. */
    Value r = vm_peek(vm, 0);
    if (IS_OBJ(r) && AS_OBJ(r)->type == OBJ_MAP) {
        Obj *res = AS_OBJ(r);
        int found = 0;
        map_get(vm, res, "err", &found);
        if (found) {
            if (vm->jump_depth <= 0) {
                vm_set_error(vm,
                    "line %zu: '?' with an error outside a function",
                    n->line);
                return;
            }
            vm->call_result = r;
            longjmp(vm->jump_bufs[vm->jump_depth - 1], 1);
        }
        Value o = map_get(vm, res, "ok", &found);
        if (found) {
            vm_pop(vm);
            vm_push(vm, o);
        }
        /* neither key: not a Result — no-op (loose callee) */
    }
    return;
}
