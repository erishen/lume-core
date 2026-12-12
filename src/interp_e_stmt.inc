/* ============================================================================
 * interp_e_stmt.inc — statements (exec_statement dispatch)
 *
 * A fragment of interp.c, not a translation unit: it is #included by
 * interp.c in section order, so editing here is editing interp.c. Anything
 * that rebuilds build/interp.o must therefore depend on these fragments --
 * see INTERP_INCS in the Makefile.
 * ========================================================================== */

/* ---------- statements ---------- */

static void exec_statement(VM *vm, Node *n, Env *env) {
    if (vm->error) return;
    switch (n->type) {
        case N_BLOCK: {
            /* Block scoping (P1-9): a `let` inside a block is the block's
             * OWN binding — it shadows an outer same-name binding for the
             * body and disappears at the closing brace. The checker's
             * ck_blk has given lets block scope all along; this restores
             * the same semantics at runtime, where env_set used to
             * clobber the outer binding for good. Only the block's DIRECT
             * lets participate (a nested block saves its own), and a
             * duplicate name in one block keeps the FIRST saved outer
             * value — the second `let` overwrites the first, exactly as
             * env_set always did. An `x = e` without `let` is a plain
             * assignment: it rebinds through to whatever is in scope and
             * survives the block (matches the native backends, where an
             * assignment-defined cell has no end line). */
            typedef struct { const char *name; Value old; int existed; } BSaved;
            BSaved *saved = NULL;
            int nsaved = 0, scap = 0;
            for (int i = 0; i < n->as.block.count; i++) {
                Node *s = n->as.block.stmts[i];
                if (!s) continue;
                int names = 0;
                if (s->type == N_LET) names = 1;
                else if (s->type == N_LET_PAT) names = s->as.letpat.count;
                for (int k = 0; k < names; k++) {
                    const char *nm = (s->type == N_LET)
                                         ? s->as.let.name
                                         : s->as.letpat.names[k];
                    int dup = 0;
                    for (int j = 0; j < nsaved; j++)
                        if (strcmp(saved[j].name, nm) == 0) { dup = 1; break; }
                    if (dup) continue;
                    if (nsaved == scap) {
                        scap = scap ? scap * 2 : 4;
                        saved = (BSaved *)realloc(saved,
                                sizeof(BSaved) * (size_t)scap);
                    }
                    saved[nsaved].name = nm;
                    saved[nsaved].old = env_get(env, nm,
                                                &saved[nsaved].existed);
                    /* The VM value stack is a gc_collect root: once the
                     * block's `let` overwrites the env slot, this saved old
                     * value is the ONLY remaining reference, and a
                     * collection triggered inside the body would free it
                     * before we restore it (observed: a shadowed string
                     * came back as null). env_set uses the same idiom. */
                    vm_push(vm, saved[nsaved].old);
                    nsaved++;
                }
            }
            for (int i = 0; i < n->as.block.count && !vm->error; i++) {
                exec_statement(vm, n->as.block.stmts[i], env);
                if (vm->loop_break || vm->loop_continue) break;
            }
            /* A `return` inside the block longjmps past this loop — fine:
             * the whole frame is being torn down, so its bindings die with
             * it (the small saved[] allocation is leaked on that path; the
             * block-exit path below is the hot one and stays clean). */
            for (int j = 0; j < nsaved; j++) {
                if (saved[j].existed)
                    env_set(vm, env, saved[j].name, saved[j].old);
                else
                    env_del(env, saved[j].name);
            }
            /* Drop our GC root pinning (the pushes from the save phase).
             * A `return` longjmps past this — fine: the call frame resets
             * stack_count to its slot base, discarding them with it. */
            for (int j = 0; j < nsaved; j++) vm_pop(vm);
            free(saved);
            return;
        }
        case N_LET: {
            Value v;
            if (n->as.let.init) {
                eval_expr(vm, n->as.let.init, env);
                if (vm->error) return;
                v = vm_pop(vm);
            } else {
                v = val_null();
            }
            /* Keep the named struct type on the object when a map literal is
             * bound to it: `.len` then reads the declared field (which is
             * what the compiler emits) instead of answering with the key
             * count, so the interpreter and the native backends agree. */
            Type *at = n->as.let.annot;
            if (at && at->kind == TY_STRUCT && at->name &&
                IS_OBJ(v) && AS_OBJ(v)->type == OBJ_MAP)
                AS_OBJ(v)->sname = at->name;
            env_set(vm, env, n->as.let.name, v);
            if (n->is_export && vm->export_env)
                env_set(vm, vm->export_env, n->as.let.name, v);
            return;
        }
        case N_LET_PAT: {
            /* `let { a, b } = e;` — one evaluation of e, then every name
             * bound to e's like-named key in the CURRENT env (if-let's
             * binds live in a child env; this is a let, so it stays).
             * A missing key reads as the stamped type's zero value when
             * the checker knew the shape — the same fallback m.x uses,
             * and the same value the native getters' zero default gives —
             * and fails on a dynamic map, where nothing is known. */
            eval_expr(vm, n->as.letpat.init, env);
            if (vm->error) return;
            Value v = vm_pop(vm);
            if (!IS_OBJ(v) || AS_OBJ(v)->type != OBJ_MAP) {
                vm_set_error(vm, "line %zu: destructuring needs a map value",
                             n->line);
                return;
            }
            Obj *m = AS_OBJ(v);
            /* Root the map across the loop: env_set (and a zero value's
             * allocation) can collect, and every bound value either lives
             * inside m or is kept on the stack around its own env_set. */
            vm_push(vm, v);
            for (int i = 0; i < n->as.letpat.count; i++) {
                int found = 0;
                Value fv = map_get(vm, m, n->as.letpat.fields[i], &found);
                if (!found) {
                    Type *vt = n->as.letpat.types[i];
                    if (!vt) {
                        vm_set_error(vm, "line %zu: map has no field '%s'",
                                     n->line, n->as.letpat.fields[i]);
                        return;
                    }
                    fv = vm_zero_value(vm, vt);
                    vm_push(vm, fv);   /* root the fresh zero value */
                }
                env_set(vm, env, n->as.letpat.names[i], fv);
                if (n->is_export && vm->export_env)
                    env_set(vm, vm->export_env, n->as.letpat.names[i], fv);
                if (!found) vm_pop(vm);
            }
            vm_pop(vm);
            return;
        }
        case N_IF: {
            eval_expr(vm, n->as.ifs.cond, env);
            if (vm->error) return;
            if (value_truthy(vm_pop(vm))) exec_statement(vm, n->as.ifs.then, env);
            else if (n->as.ifs.els) exec_statement(vm, n->as.ifs.els, env);
            return;
        }
        case N_IF_LET: {
            /* `if let P [| P] = value { then } [else ...]` — a match with one
             * arm and no exhaustiveness requirement. Binds live in a child
             * env around the then-branch only (same scoping as a match arm);
             * the value stays rooted on the stack while the env is built. */
            eval_expr(vm, n->as.iflet.value, env);
            if (vm->error) return;
            Value vv = vm_pop(vm);
            vm_push(vm, vv);
            for (int pi = 0; pi < n->as.iflet.patc; pi++) {
                MatchPat *pat = &n->as.iflet.pats[pi];
                const char *tag = NULL;
                if (IS_OBJ(vv) && AS_OBJ(vv)->type == OBJ_MAP) {
                    int found = 0;
                    Value tagv = map_get(vm, AS_OBJ(vv), "$", &found);
                    if (found && IS_OBJ(tagv) &&
                        AS_OBJ(tagv)->type == OBJ_STRING)
                        tag = obj_string(AS_OBJ(tagv));
                }
                bool hit = tag && (strcmp(pat->vname, "_") == 0 ||
                                   strcmp(pat->vname, tag) == 0);
                if (!hit) continue;
                Value envv = make_env(vm, env);
                Env *benv = (Env *)AS_OBJ(envv);
                for (int k = 0; k < pat->bindc; k++) {
                    int f2 = 0;
                    Value pv = map_get(vm, AS_OBJ(vv), pat->vfields[k], &f2);
                    env_set(vm, benv, pat->binds[k], f2 ? pv : val_null());
                }
                benv->next_active = vm->active_envs;
                vm->active_envs = benv;
                vm_pop(vm); /* drop the value root; the binds hold their own */
                exec_statement(vm, n->as.iflet.then, benv);
                vm->active_envs = benv->next_active;
                return;
            }
            vm_pop(vm); /* no pattern matched: drop the value root */
            if (n->as.iflet.els) exec_statement(vm, n->as.iflet.els, env);
            return;
        }
        case N_WHILE: {
            bool saved_brk = vm->loop_break, saved_cont = vm->loop_continue;
            vm->loop_break = vm->loop_continue = false;
            while (!vm->error) {
                eval_expr(vm, n->as.whiles.cond, env);
                if (vm->error) break;
                if (!value_truthy(vm_pop(vm))) break;
                exec_statement(vm, n->as.whiles.body, env);
                if (vm->error) break;
                if (vm->loop_break) { vm->loop_break = false; break; }
                if (vm->loop_continue) vm->loop_continue = false;
            }
            vm->loop_break = saved_brk;
            vm->loop_continue = saved_cont;
            return;
        }
        case N_FOR:
            exec_statement_for(vm, n, env);
            return;
        case N_BREAK:
            vm->loop_break = true;
            return;
        case N_CONTINUE:
            vm->loop_continue = true;
            return;
        case N_EXPR_STMT:
            eval_expr(vm, n->as.expr_stmt.expr, env);
            if (!vm->error) vm_pop(vm);
            return;
        case N_RETURN: {
            if (n->as.ret.expr) {
                eval_expr(vm, n->as.ret.expr, env);
                if (vm->error) return;
                vm->call_result = vm_pop(vm);
            } else {
                vm->call_result = val_null();
            }
            if (vm->jump_depth <= 0) {
                vm_set_error(vm, "line %zu: return outside a function", n->line);
                return;
            }
            longjmp(vm->jump_bufs[vm->jump_depth - 1], 1);
            break; /* unreachable */
        }
        case N_FUNC_DECL: {
            /* A local function was hoisted by lume_resolve_localfns: its call
             * sites inside the enclosing function spell the synthetic cname,
             * so the binding must land under the same name (and the frame
             * hoist has usually bound it already — this re-set is harmless).
             * A local is never exported, so the export path only fires for
             * top-level declarations, whose cname is NULL. */
            const char *fname = n->as.func.cname ? n->as.func.cname
                                                 : n->as.func.name;
            Value f = make_func(vm, fname, n->as.func.names,
                                n->as.func.arity, n->as.func.required,
                                (void **)n->as.func.defaults, n->as.func.body, env);
            env_set(vm, env, fname, f);
            if (n->is_export && vm->export_env)
                env_set(vm, vm->export_env, fname, f);
            return;
        }
        case N_TYPE_DECL:
        case N_ENUM_DECL:
            /* type/enum declarations are checked statically, then vanish */
            return;
        case N_SERVER: {
            if (!vm->server_config)
                vm->server_config = AS_OBJ(make_map(vm));
            Obj *cfg = vm->server_config;
            for (int i = 0; i < n->as.server.count; i++) {
                Node *a = n->as.server.assigns[i];
                eval_expr(vm, a->as.assign.value, env);
                if (vm->error) return;
                Value v = vm_pop(vm);
                map_set(vm, cfg, a->as.assign.name, v);
            }
            return;
        }
        case N_ROUTE:
            exec_statement_route(vm, n, env);
            return;
        case N_VERBS:
            exec_statement_verbs(vm, n, env);
            return;
        case N_TOOL:
            exec_statement_tool(vm, n, env);
            return;
        case N_IMPORT: {
            /* `import "x.lume" as ns;` — the loader has already executed this
             * module's dependencies and rewritten the path to the canonical
             * form; bind ns to the dependency's export table. */
            Module *m = loader_find(vm, n->as.imp.path);
            if (!m || !m->exports) {
                vm_set_error(vm, "line %zu: module '%s' not loaded",
                             n->line, n->as.imp.path);
                return;
            }
            env_set(vm, env, n->as.imp.ns, val_obj((Obj *)m->exports));
            return;
        }
        default:
            vm_set_error(vm, "line %zu: internal error (stmt node %d)", n->line, (int)n->type);
            return;
    }
}
