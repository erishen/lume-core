/* ============================================================================
 * interp_c_eval.inc — expressions (eval_expr dispatch)
 *
 * A fragment of interp.c, not a translation unit: it is #included by
 * interp.c in section order, so editing here is editing interp.c. Anything
 * that rebuilds build/interp.o must therefore depend on these fragments --
 * see INTERP_INCS in the Makefile.
 * ========================================================================== */

/* ---------- expressions ---------- */

/* Zero value of a statically-known member type. Used when a typed map member
 * (a tool handler's `arg.<field>`) is absent, so callers get a usable default
 * rather than a runtime error. `any`/aggregate types fall back to null. */
static Value vm_zero_value(VM *vm, Type *t) {
    switch (t->kind) {
        case TY_INT:
        case TY_FLOAT:
            return val_num(0.0);
        case TY_STRING:
            return make_string_cstr(vm, "");
        case TY_BOOL:
            return val_bool(false);
        default:
            return val_null();
    }
}

static void eval_expr(VM *vm, Node *n, Env *env) {
    if (vm->error) return;
    switch (n->type) {
        case N_LITERAL:
            eval_expr_literal(vm, n);
            return;
        case N_VAR: {
            int found = 0;
            Value v = env_get(env, n->as.var.name, &found);
            if (!found) {
                vm_set_error(vm, "line %zu: undefined variable '%s'", n->line, n->as.var.name);
                return;
            }
            vm_push(vm, v);
            return;
        }
        case N_ASSIGN: {
            eval_expr(vm, n->as.assign.value, env);
            if (vm->error) return;
            Value v = vm_peek(vm, 0); /* keep rooted on the stack */
            /* `=` reuses the nearest visible binding inside the current
             * function/module frame — the typechecker models it that way
             * ("外层已有同名时复用") and the native backends store straight
             * into that variable's slot. The walk stops at the first
             * boundary env (function frame / module), which is what keeps
             * "assigning a top-level name inside a function defines a
             * local" intact. Without the walk, an assignment inside a
             * match arm or if-let body (both run in a child env) would
             * silently shadow the outer variable instead of updating it,
             * diverging from the other two backends. */
            for (Env *e = env; e; e = e->parent) {
                for (int i = 0; i < e->vars.count; i++) {
                    if (strcmp(e->vars.keys[i], n->as.assign.name) == 0) {
                        env_set(vm, e, n->as.assign.name, v);
                        return; /* result: assigned value, already on stack */
                    }
                }
                if (e->is_boundary) break;
            }
            env_set(vm, env, n->as.assign.name, v);
            return; /* result: assigned value, already on stack */
        }
        case N_ASSIGN_MEMBER: {
            eval_expr(vm, n->as.assign_mem.obj, env);
            if (vm->error) return;
            eval_expr(vm, n->as.assign_mem.value, env);
            if (vm->error) return;
            Value val = vm_peek(vm, 0);
            Value objv = vm_peek(vm, 1);
            if (!IS_OBJ(objv) || AS_OBJ(objv)->type != OBJ_MAP) {
                vm_set_error(vm, "line %zu: cannot assign member on non-map", n->line);
                return;
            }
            map_set(vm, AS_OBJ(objv), n->as.assign_mem.name, val);
            vm_pop(vm); /* val */
            vm_pop(vm); /* obj */
            vm_push(vm, val);
            return;
        }
        case N_MAP_LIT: {
            Obj *m = AS_OBJ(make_map(vm));
            vm_push(vm, val_obj(m)); /* root during construction */
            for (int i = 0; i < n->as.map.count; i++) {
                eval_expr(vm, n->as.map.vals[i], env);
                if (vm->error) return;
                Value v = vm_pop(vm);
                map_set(vm, m, n->as.map.keys[i], v);
            }
            return; /* map stays on stack */
        }
        case N_STRUCT_UPDATE: {
            /* `{ base with k: v, ... }`: copy the base, then overwrite. The
             * base stays on the stack across the copy — map_shallow_copy's
             * single gc_alloc can trigger a collection, and an unrooted base
             * would be swept out from under the copy loop. */
            eval_expr(vm, n->as.supd.base, env);
            if (vm->error) return;
            Value base = vm_peek(vm, 0);
            if (!IS_OBJ(base) || AS_OBJ(base)->type != OBJ_MAP) {
                vm_set_error(vm, "line %zu: 'with' update requires a map or "
                                 "struct base", n->line);
                return;
            }
            Obj *m = map_shallow_copy(vm, AS_OBJ(base));
            vm_pop(vm);              /* drop the base */
            vm_push(vm, val_obj(m)); /* root the copy during the overrides */
            for (int i = 0; i < n->as.supd.count; i++) {
                eval_expr(vm, n->as.supd.vals[i], env);
                if (vm->error) return;
                Value v = vm_pop(vm);
                map_set(vm, m, n->as.supd.keys[i], v);
            }
            return; /* the updated map stays on stack */
        }
        case N_LIST_LIT: {
            Obj *list = AS_OBJ(make_list(vm));
            vm_push(vm, val_obj(list)); /* root during construction */
            for (int i = 0; i < n->as.list.count; i++) {
                eval_expr(vm, n->as.list.items[i], env);
                if (vm->error) return;
                Value v = vm_pop(vm);
                vm_push(vm, v); /* root while the array grows */
                if (list->as.list.count == list->as.list.cap) {
                    list->as.list.cap = list->as.list.cap ? list->as.list.cap * 2 : 8;
                    list->as.list.items = realloc(list->as.list.items,
                                                  sizeof(Value) * (size_t)list->as.list.cap);
                }
                list->as.list.items[list->as.list.count++] = v;
                vm_pop(vm);
            }
            return;
        }
        case N_FUNC_LIT: {
            Value f = make_func(vm, "(anonymous)", n->as.funclit.names,
                                n->as.funclit.arity, n->as.funclit.required,
                                (void **)n->as.funclit.defaults, n->as.funclit.body, env);
            vm_push(vm, f);
            return;
        }
        case N_MEMBER:
            eval_expr_member(vm, n, env);
            return;
        case N_INDEX:
            eval_expr_index(vm, n, env);
            return;
        case N_BINARY:
            eval_expr_binary(vm, n, env);
            return;
        case N_TERNARY:
            /* 只求值选中分支——`flag ? 1 : 1/0` 在 flag 为真时不得除零。 */
            eval_expr(vm, n->as.ternary.cond, env);
            if (vm->error) return;
            {
                Value c = vm_pop(vm);
                eval_expr(vm, value_truthy(c) ? n->as.ternary.then
                                              : n->as.ternary.els, env);
            }
            return;
        case N_LET_EXPR: {
            /* `let x = e1 in e2` — e1 evaluates once, the binding lands in
             * a child env that lives exactly as long as e2, and e2's value
             * is the expression's. The child env is what makes the binding
             * invisible after the expression and what lets it shadow an
             * outer same-name binding for the body only — the same scope
             * the native backends spell as an emit-time slot push plus a
             * truncate. Assignments inside the body still reach through:
             * the env-chain walk in N_ASSIGN stops at the first boundary,
             * and this child is not one. */
            eval_expr(vm, n->as.letx.init, env);
            if (vm->error) return;
            Value v = vm_pop(vm);
            /* Keep the named struct type on the object when a map literal
             * is bound to it (same stamp a statement let applies, so `.len`
             * reads the declared field here too). */
            Type *at = n->as.letx.annot;
            if (at && at->kind == TY_STRUCT && at->name &&
                IS_OBJ(v) && AS_OBJ(v)->type == OBJ_MAP)
                AS_OBJ(v)->sname = at->name;
            Value envv = make_env(vm, env);
            Env *benv = (Env *)AS_OBJ(envv);
            env_set(vm, benv, n->as.letx.name, v);
            benv->next_active = vm->active_envs;
            vm->active_envs = benv;
            eval_expr(vm, n->as.letx.body, benv);
            vm->active_envs = benv->next_active;
            return; /* e2's value is already on the stack */
        }
        case N_CTOR: {
            /* 构造值 = 带 "$" 标签的 map：`{ "$": V, f1: a1, ... }`。字段名
             * 由 parser.c 的 resolve_ctors 盖戳（借用 enum decl），这里无需
             * 查任何表。 */
            Obj *m = AS_OBJ(make_map(vm));
            vm_push(vm, val_obj(m)); /* root during construction */
            Value tag = make_string_cstr(vm, n->as.ctor.name);
            map_set(vm, m, "$", tag);
            for (int i = 0; i < n->as.ctor.argc; i++) {
                eval_expr(vm, n->as.ctor.args[i], env);
                if (vm->error) return;
                Value v = vm_pop(vm);
                map_set(vm, m, n->as.ctor.fields[i], v);
            }
            return; /* map stays on stack */
        }
        case N_MATCH: {
            /* 标签分发：读 "$"，逐臂逐模式比对（或通配），臂内绑定进子作用域。
             * typecheck 已保证穷尽；未命中的运行时形状（伪造 map）报错。
             * GC 纪律：scrutinee pop 后重新压根——make_env/env_set 可能触发
             * 回收，而 sv 在臂环境建好前不被任何根引用（ctor 直传值时它只在
             * 栈上）。根在求值臂体前一刻才弹，臂体结果于是干净地留在栈顶。 */
            eval_expr(vm, n->as.matchn.scrutinee, env);
            if (vm->error) return;
            Value sv = vm_pop(vm);
            vm_push(vm, sv); /* re-root the scrutinee across the arm setup */
            if (!IS_OBJ(sv) || AS_OBJ(sv)->type != OBJ_MAP) {
                vm_set_error(vm, "line %zu: match needs an enum value",
                             n->line);
                return;
            }
            int found = 0;
            Value tagv = map_get(vm, AS_OBJ(sv), "$", &found);
            if (!found || !IS_OBJ(tagv) ||
                AS_OBJ(tagv)->type != OBJ_STRING) {
                vm_set_error(vm,
                        "line %zu: match needs an enum value (a map with a "
                        "'$' variant tag)", n->line);
                return;
            }
            const char *tag = obj_string(AS_OBJ(tagv));
            for (int i = 0; i < n->as.matchn.armc; i++) {
                MatchArm *arm = &n->as.matchn.arms[i];
                for (int pi = 0; pi < arm->patc; pi++) {
                    MatchPat *pat = &arm->pats[pi];
                    bool hit = strcmp(pat->vname, "_") == 0 ||
                               strcmp(pat->vname, tag) == 0;
                    if (!hit) continue;
                    Value envv = make_env(vm, env);
                    vm_push(vm, envv); /* root the fresh frame until activated */
                    Env *arm_env = (Env *)AS_OBJ(envv);
                    for (int k = 0; k < pat->bindc; k++) {
                        int f2 = 0;
                        Value pv = map_get(vm, AS_OBJ(sv), pat->vfields[k], &f2);
                        env_set(vm, arm_env, pat->binds[k],
                                f2 ? pv : val_null());
                    }
                    /* Same dynamic-root dance as a call frame: hand the arm env
                     * to vm->active_envs (the GC marks that chain), drop the
                     * explicit stack root, and only then evaluate — the value
                     * the body pushes must be the thing this eval leaves on
                     * top of the stack. */
                    arm_env->next_active = vm->active_envs;
                    vm->active_envs = arm_env;
                    vm_pop(vm); /* drop the env root; active_envs holds it */
                    if (arm->guard) {
                        /* The guard runs in the arm env — it may read the
                         * binds. False falls through to the next pattern. */
                        eval_expr(vm, arm->guard, arm_env);
                        if (vm->error) {
                            vm->active_envs = arm_env->next_active;
                            return;
                        }
                        bool ok = value_truthy(vm_pop(vm));
                        if (!ok) {
                            vm->active_envs = arm_env->next_active;
                            break; /* next pattern of this arm */
                        }
                    }
                    vm_pop(vm); /* drop the scrutinee root; body is next */
                    eval_expr(vm, arm->body, arm_env);
                    vm->active_envs = arm_env->next_active;
                    return;
                }
            }
            vm_set_error(vm, "line %zu: no match arm for variant '%s'",
                         n->line, tag);
            return;
        }
        case N_CALL:
            eval_expr_call(vm, n, env);
            return;
        case N_UNARY: {
            eval_expr(vm, n->as.unary.operand, env);
            if (vm->error) return;
            Value v = vm_pop(vm);
            if (n->as.unary.op == OP_NOT) {
                vm_push(vm, val_bool(!value_truthy(v)));
            } else { /* OP_NEG */
                if (!IS_NUM(v)) { vm_set_error(vm, "cannot negate a non-number"); return; }
                /* Keep int an int. val_num(-AS_NUM(v)) widened every negation
                 * to float, so `let a = -7; a % 3` was rejected with "'%' does
                 * not apply to floats" — the type checker calls `-7` an int, so
                 * the runtime disagreed with it. Negate in i64 for int. */
                if (IS_INT(v)) vm_push(vm, val_int(-AS_INT(v)));
                else          vm_push(vm, val_float(-AS_NUM(v)));
            }
            return;
        }
        default:
            vm_set_error(vm, "line %zu: internal error (expr node %d)", n->line, (int)n->type);
            return;
    }
}
