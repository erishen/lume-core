/* csig_04_walksigs.inc — codegen_sig.c 的片段：walk_sigs — 沿函数体走一遍，把推断结果写回 AST
 *
 *  codegen_sig.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_sig.c, build/codegen_sig.o 要重建 —— 见
 *  Makefile 的 CSIG_INCS。
 */

static int walk_sigs(CG *g, Node *n, LTys *t, Sig *s)
{
    if (!n) return 0;
    int changed = 0;

    switch (n->type) {
    case N_CALL: {
        Node *c = n->as.call.callee;
        int argc = n->as.call.argc;

        /* Closure-valued variable call: `f(3)` where f : func. Pin the lambda's
         * parameters from the call arguments (the same fixed-point game as a
         * named function), then keep walking. The lambda node is reached
         * through the variable's TY_FUNC type, which carries a back-pointer to
         * the N_FUNC_LIT it was spelled from. */
        if (c && c->type == N_VAR) {
            Type *ct = infer_node_type(g, c);
            if (ct && ct->kind == TY_FUNC && ct->func &&
                ct->func->type == N_FUNC_LIT) {
                Node *lambda = ct->func;
                ensure_lambda_registered(g, lambda);
                Sig *ls = sig_find(&g->sigs, lambda->as.funclit.cname);
                if (ls) {
                    for (int i = 0; i < argc && i < ls->arity; i++) {
                        Type *at = infer_arg_type(g, n->as.call.args[i], t);
                        if (!at) continue;
                        if (ls->params[i] && !types_eq(ls->params[i], at)) {
                            char want[32], got[32];
                            type_desc(ls->params[i], want, sizeof want);
                            type_desc(at, got, sizeof got);
                            ERR_SET(g, "line %zu: argument %d of the closure is a "
                                       "%s, but the parameter was already resolved "
                                       "as a %s", n->line, i + 1, got, want);
                            return changed;
                        }
                        if (ls->params[i]) continue;
                        ls->params[i] = at;
                        changed++;
                    }
                }
                changed += walk_sigs(g, c, t, s);
                for (int i = 0; i < argc; i++)
                    changed += walk_sigs(g, n->as.call.args[i], t, s);
                return changed;
            }
        }

        /* Higher-order builtins that consume a closure: map/filter/reduce.
         * Pin the lambda's parameter(s) from the list / accumulator argument
         * — `map(f, list)` pins param[0] from the list element type,
         * `reduce(f, list, init)` pins param[0] from the init (acc) type and
         * param[1] from the list element type. */
        if (c && c->type == N_VAR) {
            const char *bn = c->as.var.name;
            if (strcmp(bn, "map") == 0 || strcmp(bn, "filter") == 0 ||
                strcmp(bn, "reduce") == 0) {
                Node *clo = argc > 0 ? n->as.call.args[0] : NULL;
                Node *lambda = NULL;
                if (clo && clo->type == N_FUNC_LIT) lambda = clo;
                else if (clo && clo->type == N_VAR) {
                    Type *ct = infer_node_type(g, clo);
                    if (ct && ct->kind == TY_FUNC && ct->func &&
                        ct->func->type == N_FUNC_LIT)
                        lambda = ct->func;
                }
                if (lambda) {
                    ensure_lambda_registered(g, lambda);
                    Sig *ls = sig_find(&g->sigs, lambda->as.funclit.cname);
                    if (ls) {
                        if (strcmp(bn, "reduce") == 0) {
                            Type *init_t = argc >= 3
                                ? infer_arg_type(g, n->as.call.args[2], t) : NULL;
                            Type *list_t = argc >= 2
                                ? infer_arg_type(g, n->as.call.args[1], t) : NULL;
                            /* A list whose element type the pass knows pins
                             * the item parameter to it. An empty/any list
                             * never calls the lambda (len == 0), so INT is a
                             * safe spellable element type — but only as a
                             * placeholder: pin_slot upgrades it if a later
                             * round resolves the real element type, where a
                             * mis-pinned INT would read a double list by its
                             * i64 slots. */
                            Type *elem = (list_t && list_t->kind == TY_LIST &&
                                          list_t->elem &&
                                          list_t->elem->kind != TY_ANY)
                                ? list_t->elem : NULL;
                            if (init_t && !ls->params[0])
                                { ls->params[0] = init_t; changed++; }
                            if (elem)
                                changed += pin_slot(g, ls, 1, elem, 0, n->line);
                            else
                                changed += pin_slot(g, ls, 1,
                                                    type_prim(TY_INT), 1,
                                                    n->line);
                        } else {
                            Type *list_t = argc >= 2
                                ? infer_arg_type(g, n->as.call.args[1], t) : NULL;
                            Type *elem = (list_t && list_t->kind == TY_LIST &&
                                          list_t->elem &&
                                          list_t->elem->kind != TY_ANY)
                                ? list_t->elem : NULL;
                            if (elem)
                                changed += pin_slot(g, ls, 0, elem, 0, n->line);
                            else
                                changed += pin_slot(g, ls, 0,
                                                    type_prim(TY_INT), 1,
                                                    n->line);
                        }
                    }
                }
                changed += walk_sigs(g, c, t, s);
                for (int i = 0; i < argc; i++)
                    changed += walk_sigs(g, n->as.call.args[i], t, s);
                return changed;
            }
        }

        Sig *cs = NULL;
        if (c && c->type == N_VAR) {
            cs = sig_find(&g->sigs, c->as.var.name);
        } else if (c && c->type == N_MEMBER && c->as.member.obj &&
                   c->as.member.obj->type == N_VAR) {
            /* ns member call: policy.decide(...) — the module signature was
             * injected under "<ns>.<name>" by codegen_infer_signatures_multi,
             * so an untyped parameter of an imported function is filled from
             * the entry's call sites exactly like a local one. */
            char qname[512];
            snprintf(qname, sizeof qname, "%s.%s",
                     c->as.member.obj->as.var.name, c->as.member.name);
            cs = sig_find(&g->sigs, qname);
        }
        if (cs) {
            /* One argument at a time: filling a parameter's type makes that
             * name known for the *arguments after* it in the same call. */
            for (int i = 0; i < argc && i < cs->arity; i++) {
                /* The argument's own type is always asked for: a parameter
                 * that is already resolved can only be checked against it. */
                Type *at = infer_arg_type(g, n->as.call.args[i], t);
                if (!at) continue;
                /* An `any` argument carries no information: it can neither
                 * contradict a resolved parameter nor fill an empty slot
                 * (filling it would freeze the parameter at "untypable" and
                 * reject the very call that would have resolved it — the
                 * checker itself accepts `any` wherever the resolved type
                 * is accepted). `describe(xs[0])` on a list the scanner
                 * could not type is the everyday case. */
                if (at->kind == TY_ANY) continue;
                Type *seen = cs->params[i];
                if (seen && !types_eq(seen, at)) {
                    /* One name, one signature: a second call contradicting the
                     * inferred type is not an overload. Without this the
                     * emitter would coerce the string to the inferred int and
                     * print pointer garbage at run time, where nothing points
                     * back at the source. */
                    char want[32], got[32];
                    type_desc(seen, want, sizeof want);
                    type_desc(at, got, sizeof got);
                    ERR_SET(g, "line %zu: argument %d of '%s' is a %s, but the "
                               "parameter was already resolved as a %s — one "
                               "function name has one signature",
                            n->line, i + 1, cs->name, got, want);
                    return changed;
                }
                /* Only ever fill a slot that is still empty: writing back an
                 * equal-but-different Type here would hand the emitter the
                 * argument's anon-struct type in place of the parameter's
                 * declared one, and every later `a.x` would look at a struct
                 * with no name and report itself as a non-struct value. */
                if (seen) continue;
                cs->params[i] = at;
                changed++;
            }
        }
        changed += walk_sigs(g, c, t, s);
        for (int i = 0; i < argc; i++) changed += walk_sigs(g, n->as.call.args[i], t, s);
        return changed;
    }
    case N_RETURN:
        /* A bare `return;` emits `ret void`, which would not match a return
         * type the pass already worked out from another `return`. */
        if (s && !n->as.ret.expr && s->ret) {
            ERR_SET(g, "line %zu: 'return' with no value in '%s', which returns "
                       "a value — every 'return' must agree", n->line, s->name);
            return changed;
        }
        if (s && n->as.ret.expr) {
            Type *rt = infer_node_type(g, n->as.ret.expr);
            if (s->ret && s->ret->kind != TY_ANY) {
                /* A second return whose type disagrees with the one already
                 * pinned widens the function's return type to any: the native
                 * backends emit one return slot, and refusing multi-shape
                 * functions (abac's respond returns either a Decision or a
                 * { status, type, body } map) would reject programs the
                 * interpreter runs. any is terminal — a later, resolved
                 * return must not re-widen it, or the fixed point would spin. */
                if (rt && !ret_shape_eq(g, s->ret, rt)) {
                    s->ret = any_type();
                    changed++;
                }
            } else if (!s->ret) {
                if (!rt) {
                    /* The return expression's type may still resolve once the
                     * signature pass back-fills untyped parameters from call
                     * sites (the N_CALL branch above) — `func respond(d) {
                     * return d; ... }` is inferred from a later call
                     * respond(policy.decide(...)) in a subsequent fixed-point
                     * iteration. Skip rather than ERR_SET: failing here would
                     * reject programs the fixed point would resolve. A
                     * genuinely untypable function still fails later, when the
                     * emitter needs the return type. */
                    return changed + walk_sigs(g, n->as.ret.expr, t, s);
                }
                s->ret = rt;
                changed++;
            }
        }
        return changed + walk_sigs(g, n->as.ret.expr, t, s);
    case N_ASSIGN:
        /* A closure variable keeps the first lambda it was bound to as its
         * type's back pointer; every call through the variable lowers
         * against THAT signature while the runtime box holds whatever was
         * assigned last. Reassigning with a lambda of the SAME shape is
         * safe — both spell the same signature, so the lowering cannot go
         * wrong — and is now supported. A shape change is still refused:
         * the call would lower against the old signature while the box
         * holds the new lambda, silently wrong. (The interpreter, being
         * dynamically typed, accepts both.)
         *
         * The second lambda has no call site of its own (every call through
         * the variable pins the FIRST lambda), so its parameter types are
         * unknown until this branch propagates the old signature into it —
         * which is exactly what makes its body inferable and the two
         * signatures comparable. A parameter that is still NULL on either
         * side skips the comparison (undecided) and the fixed point walks
         * this statement again. */
        {
            Type *vt = lt_find(t, n->as.assign.name);
            if (vt && vt->kind == TY_FUNC && n->as.assign.value &&
                n->as.assign.value->type == N_FUNC_LIT) {
                Node *old = vt->func;
                Node *new_ = n->as.assign.value;
                if (old && old->type == N_FUNC_LIT &&
                    old->as.funclit.arity == new_->as.funclit.arity) {
                    /* Propagate the old lambda's parameter types into the new
                     * one (funclit slots AND its Sig) so its body can infer a
                     * return type and the comparison below is decidable. */
                    Sig *ns = sig_find(&g->sigs, new_->as.funclit.cname);
                    for (int k = 0; k < old->as.funclit.arity; k++) {
                        if (!new_->as.funclit.param_types[k] &&
                            old->as.funclit.param_types[k]) {
                            new_->as.funclit.param_types[k] =
                                old->as.funclit.param_types[k];
                            if (ns) ns->params[k] =
                                old->as.funclit.param_types[k];
                            changed++;
                        }
                    }
                }
                int same = 1, undecided = 0;
                if (!old || old->type != N_FUNC_LIT ||
                    old->as.funclit.arity != new_->as.funclit.arity) {
                    same = 0;       /* shape differs, or first binding unknown */
                } else {
                    for (int k = 0; k < old->as.funclit.arity && same; k++) {
                        Type *a = old->as.funclit.param_types[k];
                        Type *b = new_->as.funclit.param_types[k];
                        if (!a || !b) { undecided = 1; same = 0; break; }
                        if (!types_eq(a, b)) same = 0;
                    }
                    if (same) {
                        if (!old->as.funclit.ret || !new_->as.funclit.ret) {
                            undecided = 1;
                            same = 0;
                        } else if (!types_eq(old->as.funclit.ret,
                                             new_->as.funclit.ret)) {
                            same = 0;
                        }
                    }
                }
                if (!undecided && !same) {
                    ERR_SET(g, "line %zu: reassigning a closure variable is not "
                               "supported on the native backends when the new "
                               "lambda has a different signature — the variable "
                               "keeps the first lambda's signature", n->line);
                    return changed;
                }
            }
        }
        changed += walk_sigs(g, n->as.assign.value, t, s);
        return changed;
    case N_ASSIGN_MEMBER:
        changed += walk_sigs(g, n->as.assign_mem.obj, t, s);
        return changed + walk_sigs(g, n->as.assign_mem.value, t, s);
    case N_EXPR_STMT:   return walk_sigs(g, n->as.expr_stmt.expr, t, s);
    case N_UNARY:       return walk_sigs(g, n->as.unary.operand, t, s);
    case N_BINARY:
        changed += walk_sigs(g, n->as.binary.left, t, s);
        return changed + walk_sigs(g, n->as.binary.right, t, s);
    case N_TERNARY:
        changed += walk_sigs(g, n->as.ternary.cond, t, s);
        changed += walk_sigs(g, n->as.ternary.then, t, s);
        return changed + walk_sigs(g, n->as.ternary.els, t, s);
    case N_MATCH: {
        changed += walk_sigs(g, n->as.matchn.scrutinee, t, s);
        for (int i = 0; i < n->as.matchn.armc; i++)
            changed += walk_sigs(g, n->as.matchn.arms[i].body, t, s);
        return changed;
    }
    case N_CTOR:
        for (int i = 0; i < n->as.ctor.argc; i++)
            changed += walk_sigs(g, n->as.ctor.args[i], t, s);
        return changed;
    case N_MEMBER:      return walk_sigs(g, n->as.member.obj, t, s);
    case N_LET: {
        /* `let f: fn(int) => int = (x) => x * 2;` (SPEC §4.8): the fn
         * annotation spells the lambda's parameter types. Pin them into the
         * lambda's signature so an unannotated `(x)` parameter is typed even
         * before any call site shapes it. */
        if (n->as.let.annot && n->as.let.annot->kind == TY_FUNC &&
            n->as.let.init && n->as.let.init->type == N_FUNC_LIT) {
            Node *lit = n->as.let.init;
            ensure_lambda_registered(g, lit);
            Sig *ls = sig_find(&g->sigs, lit->as.funclit.cname);
            Type *ft = n->as.let.annot;
            if (ls) {
                for (int i = 0; i < ls->arity && i < ft->count; i++)
                    if (!ls->params[i] && ft->types[i]) {
                        ls->params[i] = ft->types[i];
                        changed++;
                    }
            }
        }
        return changed + walk_sigs(g, n->as.let.init, t, s);
    }
    case N_LET_PAT:     return walk_sigs(g, n->as.letpat.init, t, s);
    case N_LIST_LIT:
        for (int i = 0; i < n->as.list.count; i++)
            changed += walk_sigs(g, n->as.list.items[i], t, s);
        return changed;
    case N_MAP_LIT:
        for (int i = 0; i < n->as.map.count; i++)
            changed += walk_sigs(g, n->as.map.vals[i], t, s);
        return changed;
    case N_IF:
        changed += walk_sigs(g, n->as.ifs.cond, t, s);
        changed += walk_sigs(g, n->as.ifs.then, t, s);
        return changed + walk_sigs(g, n->as.ifs.els, t, s);
    case N_WHILE:
        changed += walk_sigs(g, n->as.whiles.cond, t, s);
        return changed + walk_sigs(g, n->as.whiles.body, t, s);
    case N_FOR:
        changed += walk_sigs(g, n->as.fors.init, t, s);
        changed += walk_sigs(g, n->as.fors.cond, t, s);
        changed += walk_sigs(g, n->as.fors.incr, t, s);
        changed += walk_sigs(g, n->as.fors.iterable, t, s);
        return changed + walk_sigs(g, n->as.fors.body, t, s);
    case N_FUNC_LIT: {
        /* Walk into a nested lambda so its own HOF calls (`map((xs) =>
         * reduce(...), ...)`) get their parameter hints and its body's
         * returns fill ITS signature, not the enclosing function's. The
         * scope is the lambda's: params, phase-2 captures, then body locals. */
        if (!n->as.funclit.cname) return 0;
        Sig *ls = sig_find(&g->sigs, n->as.funclit.cname);
        /* Only walk the body once its parameters are pinned: a body whose
         * return depends on a not-yet-hinted parameter would set the error
         * slot in the N_RETURN walk — ERR_SET is one-shot, the fixed point
         * never retries it. Named functions dodge this because their bodies
         * are only walked by infer_one_sig, after the top-level pass has
         * already hinted the parameters. A lambda written inline as a HOF
         * argument is hinted by its enclosing N_CALL branch before this
         * recursion, so it is ready here. */
        if (ls) {
            int ready = 1;
            for (int i = 0; i < ls->arity; i++)
                if (!ls->params[i]) { ready = 0; break; }
            if (!ready) return 0;
        }
        LTys lt2 = {0};
        lt_copy(&lt2, t);
        /* Parameter types come from the lambda's Sig first: the AST's own
         * param_types are only written back at the end of the fixed point,
         * so mid-walk a just-hinted parameter is still NULL on the node. */
        for (int i = 0; i < n->as.funclit.arity; i++) {
            Type *pt = (ls && ls->params[i]) ? ls->params[i]
                : (i < n->as.funclit.arity ? n->as.funclit.param_types[i] : NULL);
            if (n->as.funclit.names[i]) {
                lt_remove(&lt2, n->as.funclit.names[i]);
                if (pt) lt_push(&lt2, n->as.funclit.names[i], pt);
            }
        }
        for (int i = 0; i < n->as.funclit.cap_count; i++)
            if (n->as.funclit.cap_names[i] && n->as.funclit.cap_types[i])
                lt_push(&lt2, n->as.funclit.cap_names[i],
                        n->as.funclit.cap_types[i]);
        collect_known(g, n->as.funclit.body, &lt2);
        g->scope = lt2;
        int ch = walk_sigs(g, n->as.funclit.body, &lt2, ls ? ls : s);
        g->scope = *t;          /* restore the enclosing scope, not empty */
        lt_free(&lt2);
        return ch;
    }
    case N_BLOCK: case N_PROGRAM:
        for (int i = 0; i < n->as.block.count; i++)
            changed += walk_sigs(g, n->as.block.stmts[i], t, s);
        return changed;
    case N_ROUTE: {
        /* A route handler is emitted through its own path (cg_route_handler)
         * and its lambda is never cname-stamped, so the N_FUNC_LIT branch
         * above would skip its body — yet the handler's calls (policy.decide
         * in abac.lume) are exactly the member-call sites that must fill the
         * module function's parameters. Walk the body directly under the
         * same FFI window the emitters use: g->in_handler + g->hreq make
         * req.<field> and req.query_params.<key> resolve through the SrvReq
         * contract (member_field_type), so decide's parameters get typed
         * from the handler's arguments. */
        Node *h = n->as.route.handler;
        if (h && h->type == N_FUNC_LIT) {
            int saved_ih = g->in_handler;
            const char *saved_hreq = g->hreq;
            g->in_handler = 1;
            g->hreq = h->as.funclit.names ? h->as.funclit.names[0] : "req";
            changed += walk_sigs(g, h->as.funclit.body, t, s);
            g->in_handler = saved_ih;
            g->hreq = saved_hreq;
        }
        return changed;
    }
    default: return 0;
    }
}

/* Fill one signature in place. ERRX when a slot could not be filled at all. */
