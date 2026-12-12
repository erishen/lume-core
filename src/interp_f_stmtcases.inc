/* ============================================================================
 * interp_f_stmtcases.inc — statement cases, one function each
 *
 * A fragment of interp.c, not a translation unit: it is #included by
 * interp.c in section order, so editing here is editing interp.c. Anything
 * that rebuilds build/interp.o must therefore depend on these fragments --
 * see INTERP_INCS in the Makefile.
 * ========================================================================== */

/* ---------- statement cases, one function each ---------- */

static void exec_statement_for(VM *vm, Node *n, Env *env) {
    bool saved_brk = vm->loop_break, saved_cont = vm->loop_continue;
    vm->loop_break = vm->loop_continue = false;
    /* P1-3: the classic for's init binding is loop-private (C99 scope).
     * Restored at `done:` so every exit path — including errors — undoes it. */
    const char *init_name = NULL;
    Value init_old = val_null();
    int init_existed = 0;
    if (n->as.fors.is_in) {
        /* for (x in xs) — iterate a list's items or a map's keys.
         * The iterable value stays ON the VM stack for the whole loop:
         * the stack is a GC root and the iterable is the loop's only
         * reference to the list/map object. The old code popped it
         * right after eval, so any allocation inside the body that
         * tripped a collection freed the object under the C-level
         * pointer — use-after-free on the next round (the inline-temp
         * shape behind TODO chinese/server.lume's crashes; a `let`
         * binding is safe because env keeps the object rooted).
         * Body statements are stack-balanced, so the slot stays valid. */
        eval_expr(vm, n->as.fors.iterable, env);
        if (vm->error) goto done;
        int it_slot = vm->stack_count - 1;   /* rooted under the body */
        Value it = vm->stack[it_slot];
        if (!IS_OBJ(it)) {
            vm_pop(vm);
            vm_set_error(vm, "line %zu: for-in expects a list or map", n->line);
            goto done;
        }
        Obj *o = AS_OBJ(it);
        int n_items = -1;
        if (o->type == OBJ_LIST) n_items = o->as.list.count;
        else if (o->type == OBJ_MAP) n_items = o->as.map.count;
        if (n_items < 0) {
            vm_pop(vm);
            vm_set_error(vm, "line %zu: for-in expects a list or map", n->line);
            goto done;
        }
        for (int i = 0; i < n_items && !vm->error; i++) {
            /* Defensive: bodies must be balanced, so stack[it_slot] is
             * the iterable. If a body ever leaks stack depth (an
             * interpreter bug), drop the surplus rather than reading a
             * shifted slot as the iterable. */
            if (vm->stack_count > it_slot + 1) vm->stack_count = it_slot + 1;
            Value item = (o->type == OBJ_LIST)
                             ? o->as.list.items[i]
                             : make_string_cstr(vm, o->as.map.keys[i]);
            env_set(vm, env, n->as.fors.var, item);
            exec_statement(vm, n->as.fors.body, env);
            if (vm->error) break;
            if (vm->loop_break) { vm->loop_break = false; break; }
            if (vm->loop_continue) vm->loop_continue = false;
        }
        vm_pop(vm);   /* drop the rooted iterable */
    } else {
        /* for (init; cond; incr) — C-style, all three optional */
        /* P1-3: the typechecker puts the whole for in a child scope and the
         * native backends resolve the init name to a line-bounded slot, so
         * the interpreter must not leave that binding behind either. At top
         * level `env` is vm->globals: without save/restore, a
         * `for (let pi = ...)` overwrote the builtin pi for the rest of the
         * script while the native backends kept the loop variable private —
         * an observable interpreter/text drift. Same save/restore shape as
         * P1-9 block scoping in exec_statement (N_BLOCK). */
        if (n->as.fors.init && n->as.fors.init->type == N_LET) {
            init_name = n->as.fors.init->as.let.name;
            init_old = env_get(env, init_name, &init_existed);
            /* GC root: once init shadows the slot, this is the only
             * reference to the old value until we restore it. */
            vm_push(vm, init_old);
        }
        if (n->as.fors.init) {
            exec_statement(vm, n->as.fors.init, env);
            if (vm->error) goto done;
        }
        while (!vm->error) {
            if (n->as.fors.cond) {
                eval_expr(vm, n->as.fors.cond, env);
                if (vm->error) goto done;
                if (!value_truthy(vm_pop(vm))) break;
            }
            exec_statement(vm, n->as.fors.body, env);
            if (vm->error) goto done;
            if (vm->loop_break) { vm->loop_break = false; break; }
            if (vm->loop_continue) vm->loop_continue = false;
            if (n->as.fors.incr) {
                exec_statement(vm, n->as.fors.incr, env);
                if (vm->error) goto done;
            }
        }
    }
done:
    if (init_name) {
        if (init_existed)
            env_set(vm, env, init_name, init_old);
        else
            env_del(env, init_name);
        vm_pop(vm);   /* drop the GC root pinned before the loop */
    }
    vm->loop_break = saved_brk;
    vm->loop_continue = saved_cont;
}

static void exec_statement_route(VM *vm, Node *n, Env *env) {
    Value handler;
    if (n->as.route.handler) {
        eval_expr(vm, n->as.route.handler, env);
        if (vm->error) return;
        handler = vm_pop(vm);
    } else {
        handler = vm->default_handler; /* handler-less route */
    }
    if (n->as.route.alias) {
        /* `group "path", handler;` -> one route per method in the
         * group, all sharing the same handler. A list group registers
         * bare methods; a map group (method -> label) also attaches a
         * label that the shim exposes as req.label. */
        int found = 0;
        Value group = env_get(env, n->as.route.alias, &found);
        if (!found || !IS_OBJ(group) ||
            (AS_OBJ(group)->type != OBJ_LIST &&
             AS_OBJ(group)->type != OBJ_MAP)) {
            vm_set_error(vm, "line %zu: unknown verb group '%s' "
                         "(declare it with `verbs %s = [...];` first)",
                         n->line, n->as.route.alias, n->as.route.alias);
            return;
        }
        Obj *g = AS_OBJ(group);
        if (g->type == OBJ_LIST) {
            for (int i = 0; i < g->as.list.count; i++) {
                Value mv = g->as.list.items[i];
                if (!IS_OBJ(mv) || AS_OBJ(mv)->type != OBJ_STRING) {
                    vm_set_error(vm, "line %zu: verb group '%s' must contain "
                                 "only method strings",
                                 n->line, n->as.route.alias);
                    return;
                }
                const char *m = obj_string(AS_OBJ(mv));
                int rc = bridge_define_route(vm, m, n->as.route.path, handler,
                                             NULL);
                if (rc != 0) {
                    if (rc == -2)
                        vm_set_error(vm, "route table full (%d routes, max %d): "
                                     "cannot register %s %s",
                                     vm->route_count, MAX_AL_ROUTES, m,
                                     n->as.route.path);
                    else
                        vm_set_error(vm, "failed to register route %s %s", m,
                                     n->as.route.path);
                    return;
                }
            }
        } else {
            for (int i = 0; i < g->as.map.count; i++) {
                const char *m = g->as.map.keys[i];
                Value lv = g->as.map.vals[i];
                const char *label = NULL;
                if (IS_OBJ(lv) && AS_OBJ(lv)->type == OBJ_STRING) {
                    label = obj_string(AS_OBJ(lv));
                } else if (!IS_NULL(lv)) {
                    vm_set_error(vm, "line %zu: verb group '%s' label for "
                                 "%s must be a string",
                                 n->line, n->as.route.alias, m);
                    return;
                }
                int rc = bridge_define_route(vm, m, n->as.route.path, handler,
                                             label);
                if (rc != 0) {
                    if (rc == -2)
                        vm_set_error(vm, "route table full (%d routes, max %d): "
                                     "cannot register %s %s",
                                     vm->route_count, MAX_AL_ROUTES, m,
                                     n->as.route.path);
                    else
                        vm_set_error(vm, "failed to register route %s %s", m,
                                     n->as.route.path);
                    return;
                }
            }
        }
        return;
    }
    int rc = bridge_define_route(vm, n->as.route.method, n->as.route.path,
                                 handler, NULL);
    if (rc != 0) {
        if (rc == -2)
            vm_set_error(vm, "route table full (%d routes, max %d): cannot "
                         "register %s %s", vm->route_count, MAX_AL_ROUTES,
                         n->as.route.method, n->as.route.path);
        else
            vm_set_error(vm, "failed to register route %s %s",
                         n->as.route.method, n->as.route.path);
    }
}

static void exec_statement_verbs(VM *vm, Node *n, Env *env) {
    eval_expr(vm, n->as.verbs.methods, env);
    if (vm->error) return;
    Value methods = vm_pop(vm);
    if (!IS_OBJ(methods) ||
        (AS_OBJ(methods)->type != OBJ_LIST &&
         AS_OBJ(methods)->type != OBJ_MAP)) {
        vm_set_error(vm, "line %zu: `verbs %s` needs a list of methods or "
                     "a map of method -> label", n->line, n->as.verbs.name);
        return;
    }
    Obj *g = AS_OBJ(methods);
    if (g->type == OBJ_LIST) {
        for (int i = 0; i < g->as.list.count; i++) {
            Value mv = g->as.list.items[i];
            if (!IS_OBJ(mv) || AS_OBJ(mv)->type != OBJ_STRING) {
                vm_set_error(vm, "line %zu: `verbs %s` items must be strings",
                             n->line, n->as.verbs.name);
                return;
            }
        }
    } else {
        for (int i = 0; i < g->as.map.count; i++) {
            Value lv = g->as.map.vals[i];
            if (!IS_NULL(lv) &&
                !(IS_OBJ(lv) && AS_OBJ(lv)->type == OBJ_STRING)) {
                vm_set_error(vm, "line %zu: `verbs %s` label for %s must be "
                             "a string", n->line, n->as.verbs.name,
                             g->as.map.keys[i]);
                return;
            }
        }
    }
    env_set(vm, env, n->as.verbs.name, methods);
}

static void exec_statement_tool(VM *vm, Node *n, Env *env) {
    eval_expr(vm, n->as.tool.params, env);
    if (vm->error) return;
    Value params = vm_pop(vm);
    sbuf b = {0};
    if (IS_OBJ(params) && AS_OBJ(params)->type == OBJ_MAP) {
        /* { a: int } — a bare type keyword evaluates to the seeded
         * native/function; rewrite such values to their name string so
         * the schema serializes as { a: "int" }. */
        vm_push(vm, params);
        Obj *m = AS_OBJ(params);
        for (int i = 0; i < m->as.map.count; i++) {
            Value v = m->as.map.vals[i];
            if (IS_OBJ(v) && (AS_OBJ(v)->type == OBJ_NATIVE ||
                              AS_OBJ(v)->type == OBJ_FUNC)) {
                const char *nm = (AS_OBJ(v)->type == OBJ_NATIVE)
                                     ? AS_OBJ(v)->as.native.name
                                     : AS_OBJ(v)->as.fn.name;
                m->as.map.vals[i] = make_string_cstr(vm, nm ? nm : "");
            }
        }
        json_append_value(vm, &b, params);
        vm_pop(vm);
    } else {
        json_append_value(vm, &b, params);
    }
    eval_expr(vm, n->as.tool.handler, env);
    if (vm->error) { free(b.p); return; }
    Value handler = vm_pop(vm);
    if (bridge_define_tool(vm, n->as.tool.name, n->as.tool.desc,
                           b.p ? b.p : "", handler) != 0)
        vm_set_error(vm, "failed to register tool '%s'", n->as.tool.name);
    free(b.p); /* bridge_define_tool only snprintf'd a copy into ToolRec */
}
