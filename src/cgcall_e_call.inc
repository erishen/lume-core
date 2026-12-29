/* cgcall_e_call.inc — cg_call and the tail helpers
 *
 *  codegen_call.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_call.c, build/codegen_call.o 要重建 —— 见
 *  Makefile 的 CG_CALL_INCS。
 */


/* Evaluate the default expressions for the params a call omitted. The callee's
 * earlier params exist at the call site only as the already-evaluated argument
 * values, so each is bound into a temp slot under its parameter name for a
 * default expression to read (`h(a, b = a * 2)` binds `a` to the first
 * argument). Grows `args`/`ats` to hold the total (arity) values and returns
 * the total count, which the caller emits as the call's argument list. The
 * temp bindings are popped on return. */
static int cg_fill_defaults(CG *g, Sig *s, int argc, Val **args,
                            const char ***ats, const char *name, size_t line)
{
    if (argc >= s->arity || !s->defaults) return argc;
    int saved = g->locals.n;
    int total = argc;
#define DF_FAIL(fmt, ...) do { ERR_SET(g, fmt, ##__VA_ARGS__); \
                               g->locals.n = saved; return -1; } while (0)

    /* Bind the real arguments under the callee's parameter names. */
    for (int k = 0; k < argc; k++) {
        const char *vty = (*ats)[k];
        if (!vty || !(*args)[k].v)
            DF_FAIL("line %zu: bad argument for '%s'", line, name);
        if ((*args)[k].ty && (*args)[k].ty->kind == TY_STRUCT &&
            (*args)[k].ty->name) {
            /* Named struct: the slot IS the aggregate address (cg_var returns
             * it directly), so bind the pointer value as the slot. */
            char slot[64];
            snprintf(slot, sizeof slot, "%s", (*args)[k].v);
            asg_push(&g->locals, s->pnames[k], s->params[k], slot, 0);
        } else {
            char slot[64];
            snprintf(slot, sizeof slot, "%%dp%d", g->tid++);
            EMIT(g, "  %s = alloca %s\n", slot, vty);
            EMIT(g, "  store %s %s, %s* %s\n", vty, (*args)[k].v, vty, slot);
            asg_push(&g->locals, s->pnames[k], s->params[k], slot, 0);
        }
    }

    for (int i = argc; i < s->arity; i++) {
        if (!s->defaults[i])
            DF_FAIL("line %zu: '%s' missing argument '%s'", line, name,
                    s->pnames && s->pnames[i] ? s->pnames[i] : "?");
        Type *prev = g->expect;
        g->expect = s->params ? s->params[i] : NULL;
        Val dv = cg_expr(g, s->defaults[i]);
        g->expect = prev;
        if (s->params[i] && dv.v) dv = coerce(g, s->params[i], dv, line);
        if (!dv.v)
            DF_FAIL("line %zu: cannot evaluate the default for '%s'", line, name);
        if (dv.ty && dv.ty->kind == TY_STRUCT) struct_addr(g, &dv);
        const char *dvty = llvm_ptr_type_of(dv.ty);
        if (!dvty) { free(dv.v);
                     DF_FAIL("line %zu: bad default type for '%s'", line, name); }
        /* Grow the argument vectors by one. */
        *args = (Val *)xrealloc(*args, (size_t)(total + 1) * sizeof **args);
        *ats  = (const char **)xrealloc(*ats, (size_t)(total + 1) * sizeof **ats);
        (*args)[total] = dv;
        (*ats)[total]  = dvty;
        total++;
        /* Bind this param too: a later default may reference it. */
        if (dv.ty && dv.ty->kind == TY_STRUCT && dv.ty->name) {
            char slot[64];
            snprintf(slot, sizeof slot, "%s", dv.v);
            asg_push(&g->locals, s->pnames[i], s->params[i], slot, 0);
        } else {
            char slot[64];
            snprintf(slot, sizeof slot, "%%dp%d", g->tid++);
            EMIT(g, "  %s = alloca %s\n", slot, dvty);
            EMIT(g, "  store %s %s, %s* %s\n", dvty, dv.v, dvty, slot);
            asg_push(&g->locals, s->pnames[i], s->params[i], slot, 0);
        }
    }
    g->locals.n = saved;
    return total;
#undef DF_FAIL
}

Val cg_call(CG *g, Node *n)
{
    /* print() lowers to the runtime print helpers, one call per argument.
     *
     * print() is *variadic* in the interpreter (src/builtins_a_conv.inc
     * native_print): every argument is written in order, separated by a single
     * space, with one newline at the end -- `print("total", total)` writes
     * "total 42". The emitters used to insist on exactly one argument, which
     * made a program the interpreter accepts refuse to compile. The helpers
     * render values only (no line ending), so the separators and the single
     * trailing newline are emitted here: byte-for-byte the same output as the
     * interpreter for any argument count, including print(). */
    if (n->as.call.callee && n->as.call.callee->type == N_VAR &&
        strcmp(n->as.call.callee->as.var.name, "print") == 0) {
        Val last = { NULL, NULL, 0 };
        for (int i = 0; i < n->as.call.argc; i++) {
            if (i) {
                Val sep = rt_call(g, type_prim(TY_INT), "lume_print_space", "");
                if (!sep.v) { free(last.v); return sep; }
                free(sep.v);      /* the helper's count is not a lume value */
            }
            Val a = cg_expr(g, n->as.call.args[i]);
            if (!a.v) { free(last.v); return a; }
            free(last.v);
            last = cg_print(g, n, a);
            if (!last.v) return last;
        }
        free(last.v);
        return rt_call(g, type_prim(TY_INT), "lume_print_nl", "");
    }

    /* run(): hand control to the native server loop (blocking). */
    if (n->as.call.callee && n->as.call.callee->type == N_VAR &&
        strcmp(n->as.call.callee->as.var.name, "run") == 0) {
        if (n->as.call.argc != 0)
            ERRV(g, "line %zu: run() takes no arguments", n->line);
        EMIT(g, "  call void @lume_srv_run()\n");
        return val_make(type_prim(TY_NULL), "null");
    }

    /* Native server handler: get(req.query_params, key, default?) lowers to
     * lume_srv_qp with the handler's query FFI argument. */
    if (g->in_handler && n->as.call.callee &&
        n->as.call.callee->type == N_VAR &&
        strcmp(n->as.call.callee->as.var.name, "get") == 0) {
        Node *a0 = n->as.call.argc >= 1 ? n->as.call.args[0] : NULL;
        int qp = a0 && a0->type == N_MEMBER && a0->as.member.obj &&
                 a0->as.member.obj->type == N_VAR &&
                 strcmp(a0->as.member.obj->as.var.name, g->hreq) == 0 &&
                 strcmp(a0->as.member.name, "query_params") == 0;
        if (!qp)
            ERRV(g, "line %zu: native server: get() must be called on req.query_params",
                 n->line);
        if (n->as.call.argc < 2 || n->as.call.argc > 3)
            ERRV(g, "line %zu: get() takes (query_params, key, default?)", n->line);
        Node *a1 = n->as.call.args[1];
        if (!(a1->type == N_LITERAL && a1->as.lit.kind == LIT_STR))
            ERRV(g, "line %zu: native server: get() key must be a string literal",
                 n->line);
        const char *kt = a1->as.lit.text;
        size_t kl = (size_t)a1->as.lit.len;
        if (kl >= 2 && kt[0] == '"' && kt[kl - 1] == '"') { kt++; kl -= 2; }
        char *kc = cg_string_val(g, kt, kl);
        char *dc;
        if (n->as.call.argc == 3) {
            Node *a2 = n->as.call.args[2];
            if (!(a2->type == N_LITERAL && a2->as.lit.kind == LIT_STR))
                ERRV(g, "line %zu: native server: get() default must be a string literal",
                     n->line);
            const char *dt = a2->as.lit.text;
            size_t dl = (size_t)a2->as.lit.len;
            if (dl >= 2 && dt[0] == '"' && dt[dl - 1] == '"') { dt++; dl -= 2; }
            dc = cg_string_val(g, dt, dl);
        } else {
            dc = xstrdup("null");      /* i8* null */
        }
        Type *st = type_prim(TY_STRING);
        char *gt = emit_instrf(g, st,
            "getelementptr %%struct.SrvReq, %%struct.SrvReq* %%p0, i32 0, i32 2");
        char *q  = emit_instrf(g, st, "load i8*, i8** %s", gt);
        free(gt);
        char *r = emit_instrf(g, st,
            "call i8* @lume_srv_qp(i8* %s, i8* %s, i8* %s)", q, kc, dc);
        free(q); free(kc); free(dc);
        return val_take(st, r);
    }

    /* Native server handler: int(...) — string/number to i64 via atoi. */
    if (g->in_handler && n->as.call.callee &&
        n->as.call.callee->type == N_VAR &&
        strcmp(n->as.call.callee->as.var.name, "int") == 0) {
        if (n->as.call.argc != 1)
            ERRV(g, "line %zu: int() takes one argument", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v) { free(a.v); ERRV(g, "line %zu: bad int() operand", n->line); }
        if (a.ty && a.ty->kind == TY_INT) return a;
        /* A float operand truncates, it does not go through the string
         * parser: vm_stats() fields are doubles in the value model
         * (map_set(val_num)), so `int(vm_stats().gc_collections)` used to
         * emit `lume_srv_atoi(i8* %t7)` with an i8* parameter and a double
         * value — invalid IR, and text refused tests/gc-request-boundary.lume
         * until the CI sweep caught it. The interpreter has always truncated. */
        if (a.ty && a.ty->kind == TY_FLOAT) {
            char *r = emit_instrf(g, type_prim(TY_INT),
                "fptosi double %s to i64", a.v);
            free(a.v);
            if (!r) return (Val){ NULL, NULL, 0 };
            return val_take(type_prim(TY_INT), r);
        }
        char *r = emit_instrf(g, type_prim(TY_INT),
            "call i64 @lume_srv_atoi(i8* %s)", a.v);
        free(a.v);
        return val_take(type_prim(TY_INT), r);
    }

    Sig *s = NULL;
    const char *name = NULL;
    Node *callee = n->as.call.callee;
    if (callee && callee->type == N_MEMBER && callee->as.member.obj &&
        callee->as.member.obj->type == N_VAR) {
        /* ns member call: policy.decide(...) — the module signature injected
         * by codegen_infer_signatures_multi resolves under "<ns>.<name>"; the
         * call itself emits against the module function's own symbol
         * (@L_<fname>), which codegen_emit_ir_multi defines under its source
         * name. */
        char qname[512];
        snprintf(qname, sizeof qname, "%s.%s",
                 callee->as.member.obj->as.var.name, callee->as.member.name);
        s = sig_find(&g->sigs, qname);
        if (!s)
            ERRV(g, "line %zu: call to unknown function '%s'", n->line, qname);
        name = s->node ? (s->node->as.func.cname ? s->node->as.func.cname
                                                 : s->node->as.func.name)
                       : qname;
    } else {
        if (!callee || callee->type != N_VAR)
            ERRV(g, "line %zu: only direct calls to named functions are supported", n->line);

        /* A closure-valued variable: `f(3)` where f was bound to a lambda. The
         * variable's TY_FUNC type carries the back-pointer to the lambda node
         * the signature pass pinned; a plain named-function reference has no
         * back-pointer and falls through to the sig_find path below. */
        {
            Type *ct = infer_node_type(g, callee);
            if (ct && ct->kind == TY_FUNC && ct->func &&
                ct->func->type == N_FUNC_LIT)
                return cg_clo_call(g, n, ct->func);
            /* A fn-annotated value without a lambda back-pointer — a fn-typed
             * parameter or a fn-typed return (`let g = ident(lambda); g(5)`).
             * The annotation's own signature drives an indirect call
             * (语言演进提案 P0-1, 2026-11-01): the interpreter already
             * accepted these, the native backends rejected them with
             * "call to unknown function". */
            if (ct && ct->kind == TY_FUNC && !ct->func)
                return cg_annotated_fn_call(g, n, ct);
        }

        name = callee->as.var.name;
        s = NULL;
        if (g->cur_ns) {
            /* Inside a module function, a plain call spells the bare name but
             * the multi-file signature table registered it under "<ns>.<name>"
             * (see codegen_emit_ir_multi pass 1); resolve the module key first,
             * then fall back to the bare name (entry functions / builtins). */
            char qname[512];
            snprintf(qname, sizeof qname, "%s.%s", g->cur_ns, name);
            s = sig_find(&g->sigs, qname);
        }
        if (!s) s = sig_find(&g->sigs, name);
        if (!s) {
            /* Only after sig_find: a script that shadows a builtin name with its
             * own function must still call the script's. */
            Val bv = cg_builtin(g, n);
            if (bv.v) return bv;
            ERRV(g, "line %zu: call to unknown function '%s'", n->line, name);
        }
    }
    /* pass 1.6 stamps a module-qualified cname (m<idx>_<name>) onto imported
     * module top-level functions; definitions emit under that cname, so a bare
     * call inside a module body has to target the same symbol. Entry functions
     * keep their source name (cname NULL); local functions already carry their
     * "__lume_" cname through lf_rename_calls and re-resolve to themselves. */
    if (s->node && s->node->as.func.cname)
        name = s->node->as.func.cname;
    if (n->as.call.argc < s->required || n->as.call.argc > s->arity) {
        if (s->required == s->arity)
            ERRV(g, "line %zu: '%s' expects %d argument(s), got %d",
                 n->line, name, s->arity, n->as.call.argc);
        else
            ERRV(g, "line %zu: '%s' expects %d to %d argument(s), got %d",
                 n->line, name, s->required, s->arity, n->as.call.argc);
    }

    const char *rty = llvm_type_of(s->ret);
    /* A *named* struct return needs its aggregate defined before the call
     * can be typed; an anonymous one is a heap map (an i8*), which needs
     * nothing — respond() in abac.lume returns a 3-field map literal and the
     * handler serialises it. */
    if (s->ret && s->ret->kind == TY_STRUCT && s->ret->name &&
        !sdef_find(&g->structs, s->ret->name))
        ERRV(g, "line %zu: '%s' returns a struct this backend cannot build", n->line, name);

    /* Evaluate the arguments before emitting anything, so a type error cannot
     * leave a half-written call behind. */
    Val        *args = NULL;
    const char **ats = NULL;
    if (n->as.call.argc > 0) {
        args = (Val *)xmalloc((size_t)n->as.call.argc * sizeof *args);
        ats  = (const char **)xmalloc((size_t)n->as.call.argc * sizeof *ats);
        for (int i = 0; i < n->as.call.argc; i++) {
            /* Pin each argument's expected type to the parameter's, so a
             * struct/tuple literal in argument position resolves to the
             * parameter's declared type — the same rule the type checker
             * applies (ck_expr(arg, callee_t->types[i]) in typecheck_expr.c).
             * Without this an unannotated `(7, 9)` passed to a `T2` parameter
             * would stay an anonymous runtime map while the callee's body
             * reads declared fields off a %T2 aggregate. */
            Type *prev = g->expect;
            g->expect = s->params ? s->params[i] : NULL;
            args[i] = cg_expr(g, n->as.call.args[i]);
            g->expect = prev;
            /* Struct arguments travel as pointers: decay an aggregate value
             * (an insertvalue chain, or a call that returns one) into a stack
             * slot. An address is already what the callee wants. */
            if (args[i].ty && args[i].ty->kind == TY_STRUCT) {
                /* An untyped map value (anonymous struct: an i8* heap map)
                 * cannot be passed to a named struct parameter (a %Point
                 * aggregate): the two representations are incompatible, and
                 * the checker accepts the call on field-compatibility alone.
                 * Reject here with the fix spelled out — binding the value
                 * to the struct type makes the representations line up.
                 * Inline literals never reach this: g->expect pins them to
                 * the parameter type and they are built as aggregates. */
                Type *pt = s->params ? s->params[i] : NULL;
                if (!args[i].ty->name && pt && pt->kind == TY_STRUCT && pt->name) {
                    /* The arguments already evaluated own their IR names (and
                     * the two arrays are heap), so a refusal here has to let
                     * them go: the fuzzer caught this path leaking a whole
                     * call's worth of temporaries. */
                    for (int j = 0; j <= i; j++) free(args[j].v);
                    free(args); free((void *)ats);
                    ERRV(g, "line %zu: '%s' expects a '%s' struct, but argument "
                            "%d is an untyped map value — bind it to the struct "
                            "type first (`let v: %s = ...`)", n->line, name,
                         pt->name, i + 1, pt->name);
                }
                struct_addr(g, &args[i]);
            }
            ats[i] = llvm_ptr_type_of(args[i].ty);
            if (!ats[i]) {
                for (int j = 0; j <= i; j++) free(args[j].v);
                free(args); free((void *)ats);
                ERRV(g, "line %zu: bad argument type for '%s'", n->line, name);
            }
        }
    }

    /* Defaults: a call may omit the trailing params; evaluate their default
     * expressions here and append the values so the fixed-arity callee gets
     * every argument. On error the message is already in g->err. */
    int total_args = cg_fill_defaults(g, s, n->as.call.argc, &args, &ats,
                                      name, n->line);
    if (total_args < 0) {
        for (int i = 0; i < n->as.call.argc; i++) free(args[i].v);
        free(args);
        free((void *)ats);
        return (Val){ NULL, NULL, 0 };
    }

    char name_res[48];
    snprintf(name_res, sizeof name_res, "%%c%d", g->tid++);

    if (rty) EMIT(g, "  %s = call %s @L_%s(", name_res, rty, name);
    else     EMIT(g, "  call void @L_%s(", name);

    for (int i = 0; i < total_args; i++) {
        if (i) EMIT(g, ", ");
        EMIT(g, "%s %s", ats[i], args[i].v);
        free(args[i].v);
    }
    free(args);
    free((void *)ats);
    EMIT(g, ")\n");

    /* A top-level `main()` decides the process status, and the value has to
     * outlive the statement that produced it — hence the capture here rather
     * than a lookup at the end of the body. */
    if (g->capture_main && rty && strcmp(name, "main") == 0) {
        snprintf(g->exit_tmp, sizeof g->exit_tmp, "%s", name_res);
    }

    /* A call to a function with no return type yields null when its result
     * is used as a value (the interpreter's answer); "void" as a value
     * token is not IR — see the same fix in cg_clo_call. */
    if (!rty) return val_make(type_prim(TY_NULL), "null");

    /* `f()?` — the callee handed back a Result; the error has to travel out of
     * *this* function before the payload is read. The interpreter does exactly
     * this (interp.c's propagate branch): look for `err` first, and if it is
     * there return it from the enclosing function without touching `ok`.
     *
     * Both halves matter. Lowering `?` as a plain call would print the whole
     * Result instead of the payload *and* keep running the statements the error
     * was supposed to skip, which is a silent wrong answer rather than a
     * diagnostic.
     *
     * The returned value is the err slot's contents; the enclosing function's
     * own Result return type is what carries it out, and the type checker has
     * already established that this function returns Result.
     */
    if (n->as.call.propagate) {
        Type *payload = s->ret->elem;
        if (!payload || payload->kind == TY_ANY)
            ERRV(g, "line %zu: '?' needs '%s' to return at least one "
                    "{ ok: <value> } whose type is known", n->line, name);
        const char *get_fn = map_get_fn(payload);
        if (!get_fn)
            ERRV(g, "line %zu: '?' cannot unwrap a payload of type '%s'",
                 n->line, src_type_name(payload));

        char has[48], test[48], pay[48];
        snprintf(has,  sizeof has,  "%%c%d", g->tid++);
        snprintf(test, sizeof test, "%%c%d", g->tid++);
        snprintf(pay,  sizeof pay,  "%%c%d", g->tid++);
        int lerr = g->lid++, lok = g->lid++;

        /* if lume_map_has(result, "err") { return result; } -- the err slot's
         * contents are the Result itself here, which is what the enclosing
         * function hands back: `?` moves the failure out, it does not rewrite
         * it. That matches the interpreter, which stores the whole map as
         * vm->call_result and longjmps. */
        /* cg_string_val() returns xstrdup'd memory, so these two are owned and
         * must be freed once emitted. (name_res, next to them, is a stack
         * buffer and must NOT be freed -- mixing the two up is what made an
         * earlier version of this abort with "pointer being freed was not
         * allocated", and then leak 16 bytes under LSan when the free was
         * simply dropped instead.) */
        Val k_err = val_take(type_prim(TY_STRING), cg_string_val(g, "err", 3));
        EMIT(g, "  %s = call i64 @lume_map_has(i8* %s, i8* %s)\n",
             has, name_res, k_err.v);
        free(k_err.v);
        EMIT(g, "  %s = icmp ne i64 %s, 0\n", test, has);
        EMIT(g, "  br i1 %s, label %%L%d, label %%L%d\n", test, lerr, lok);
        EMIT(g, "L%d:\n", lerr);
        EMIT(g, "  ret i8* %s\n", name_res);
        EMIT(g, "L%d:\n", lok);

        /* Otherwise the payload, through the accessor its own type picks. An
         * absent `ok` cannot happen on this path -- lume_map_has said the map
         * has no `err` -- but the accessors still take a default, and passing
         * the zero of the right type keeps the call well-typed for all three. */
        Val k_ok = val_take(type_prim(TY_STRING), cg_string_val(g, "ok", 2));
        Type *ety = map_get_ty(payload);   /* a TY_NULL payload boxes into any */
        const char *pty = rt_arg_type(ety);
        const char *darg = strcmp(pty, "i8*") == 0   ? "i8* null"
                         : strcmp(pty, "double") == 0 ? "double 0.0"
                                                      : "i64 0";
        EMIT(g, "  %s = call %s @%s(i8* %s, i8* %s, %s)\n",
             pay, pty, get_fn, name_res, k_ok.v, darg);
        free(k_ok.v);
        return val_make(ety, pay);
    }

    /* A function that returns a struct hands back an aggregate value — the
     * caller's field access has to slot it first, hence agg. */
    return val_make_agg(s->ret, name_res);
}
