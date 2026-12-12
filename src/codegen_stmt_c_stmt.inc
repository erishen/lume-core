void cg_stmt(CG *g, Node *n)
{
    if (!n) return;

    switch (n->type) {
    case N_LET: {
        /* Hand the annotation to struct literals before evaluating them. */
        Type *prev = g->expect;
        g->expect = n->as.let.annot;
        Val v = cg_expr(g, n->as.let.init);
        g->expect = prev;

        /* Prefer the annotation so the stored value matches the slot that was
         * allocated for it (and gets converted when the two types differ). */
        Type *ty = n->as.let.annot ? n->as.let.annot : v.ty;
        v = coerce(g, ty, v, n->line);
        if (g->err[0]) { free(v.v); break; }  /* coerce refused the conversion */
        const char *lt = llvm_type_of(ty);
        if (!lt) ERRX(g, "line %zu: cannot store '%s' into a typed local",
                     n->line, n->as.let.name);
        /* A named struct may arrive as an address (a variable read or a field
         * load — v.agg == 0) rather than an aggregate value (a call or a
         * literal — v.agg == 1), but a let's slot holds the aggregate. Load
         * it first, exactly as a struct literal's field does (codegen_lit.c);
         * without this, `let inner = o.inner` and `let o2 = o` store a pointer
         * where a %Inner is expected and clang rejects the whole module. */
        if (ty->kind == TY_STRUCT && ty->name && !v.agg) {
            const char *stf = llvm_type_of(ty);
            char *ld = emit_instrf(g, ty, "load %s, %s* %s", stf, stf, v.v);
            free(v.v);
            if (!ld) ERRX(g, "line %zu: cannot load '%s'",
                          n->line, n->as.let.name);
            v = val_make_agg(ty, ld);
            free(ld);
        }
        Asg *a = asg_find(&g->locals, n->as.let.name, n->line);
        if (!a) { free(v.v); ERRX(g, "line %zu: unknown variable '%s'", n->line, n->as.let.name); }
        EMIT(g, "  store %s %s, %s* %s\n", lt, v.v, lt, a->slot);
        free(v.v);
        break;
    }

    case N_ASSIGN:
        free(cg_assign_expr(g, n).v);
        break;

    case N_LET_PAT:  cg_let_pat(g, n); break;

    case N_ASSIGN_MEMBER:
        (void)cg_assign_mem(g, n);
        break;

    case N_RETURN:
        if (g->in_handler) { cg_handler_ret(g, n); break; }
        {
        if (!n->as.ret.expr) { EMIT(g, "  ret void\n"); break; }
        /* Phase-2 escape guard: a closure that captured this function's
         * locals must not leave the frame — the cap array is a stack alloca
         * that dies with it, while the interpreter keeps the env chain alive
         * (SPEC §8.1 #10, one-phase boundary). Only a direct return of the
         * lambda literal or of a closure variable is caught here; a closure
         * smuggled out through a list/field/call result is out of scope. */
        if (g->cur && returning_capturing_closure(g, n->as.ret.expr))
            ERRX(g, "line %zu: returning a closure that captures this "
                    "function's locals is not supported yet (the captured "
                    "slots die with the frame)", n->line);
        /* `return { .. }` needs the function's declared return type. */
        Type *prev = g->expect;
        g->expect = g->cur ? g->cur->ret : NULL;
        Val v = cg_expr(g, n->as.ret.expr);
        g->expect = prev;
        const char *rty = g->cur ? llvm_type_of(g->cur->ret) : NULL;
        if (!rty) rty = llvm_type_of(v.ty);
        if (!rty) ERRX(g, "line %zu: cannot return this value", n->line);
        /* An int in a double slot is not IR (`ret double 1` reads as an
         * integer constant, `ret double %t0` names an i64), so it is widened
         * here. coerce materialises the sitofp as its own instruction: writing
         * `ret double sitofp i64 %t0 to double` is rejected outright — LLVM
         * dropped constexpr operands. */
        {
            Type *want = g->cur ? g->cur->ret : NULL;
            if (want && v.ty && v.ty->kind == TY_INT && want->kind == TY_FLOAT)
                v = coerce(g, want, v, n->line);
            if (g->err[0]) { free(v.v); break; }
        }
        EMIT(g, "  ret %s %s\n", rty, v.v);
        free(v.v);
        break;
    }

    case N_IF:      cg_if(g, n); break;
    case N_IF_LET:  cg_if_let(g, n); break;
    case N_WHILE:   cg_while(g, n); break;
    case N_FOR:     cg_for(g, n); break;

    case N_BREAK:
        if (g->nbrk == 0) ERRX(g, "line %zu: 'break' outside a loop", n->line);
        EMIT(g, "  br label %%L%d\n", g->brk[g->nbrk - 1]);
        break;

    case N_CONTINUE:
        if (g->ncnt == 0) ERRX(g, "line %zu: 'continue' outside a loop", n->line);
        EMIT(g, "  br label %%L%d\n", g->cnt[g->ncnt - 1]);
        break;

    case N_EXPR_STMT: {
        Val v = cg_expr(g, n->as.expr_stmt.expr);
        free(v.v);
        break;
    }

    case N_BLOCK:
        cg_block(g, n);
        break;

    case N_SERVER: {
        /* server { host = ".."; port = N; } -> lume_srv_init */
        const char *host = "127.0.0.1";
        long long port = 8082;
        char hostbuf[256];
        for (int i = 0; i < n->as.server.count; i++) {
            Node *a = n->as.server.assigns[i];
            if (!a || a->type != N_ASSIGN) continue;
            Node *v = a->as.assign.value;
            if (strcmp(a->as.assign.name, "host") == 0 && v &&
                v->type == N_LITERAL && v->as.lit.kind == LIT_STR) {
                const char *t = v->as.lit.text;
                size_t l = (size_t)v->as.lit.len;
                if (l >= 2 && t[0] == '"' && t[l - 1] == '"') { t++; l -= 2; }
                if (l >= sizeof hostbuf) l = sizeof hostbuf - 1;
                memcpy(hostbuf, t, l);
                hostbuf[l] = '\0';
                host = hostbuf;
            } else if (strcmp(a->as.assign.name, "port") == 0 && v &&
                       v->type == N_LITERAL && v->as.lit.kind == LIT_NUM &&
                       !v->as.lit.is_float) {
                port = v->as.lit.inum;
            }
        }
        char *hc = cg_string_val(g, host, strlen(host));
        EMIT(g, "  call void @lume_srv_init(i8* %s, i64 %lld)\n", hc, port);
        free(hc);
        break;
    }

    case N_ROUTE: {
        /* `write "/path";` / `get "/x", handler;` — a route. An alias
         * (verb group) expands to one registration per method: the built-in
         * groups write (POST/PUT/PATCH/DELETE) and read (GET/HEAD) — the
         * native mirror of interp.c's seed_verb_groups. A handler-less
         * route registers lume_srv_default_handler, which acknowledges the
         * request as { action, method, got } (builtins.c's
         * native_default_route). */
        Node *h = n->as.route.handler;
        if (h && h->type != N_FUNC_LIT)
            ERRX(g, "line %zu: native server: route handler must be a "
                    "function literal", n->line);
        int rid = -1;
        if (h) {
            rid = g->hrid++;
            cg_route_handler(g, h, rid);
        }
        const char *methods[4];
        int nmethods = 0;
        if (n->as.route.alias) {
            if (strcmp(n->as.route.alias, "write") == 0) {
                methods[0] = "POST"; methods[1] = "PUT";
                methods[2] = "PATCH"; methods[3] = "DELETE"; nmethods = 4;
            } else if (strcmp(n->as.route.alias, "read") == 0) {
                methods[0] = "GET"; methods[1] = "HEAD"; nmethods = 2;
            } else {
                ERRX(g, "line %zu: unknown verb group '%s' (the native "
                        "backend has only the built-in write/read groups; "
                        "declare `verbs ...` in the interpreter)",
                     n->line, n->as.route.alias);
            }
        } else {
            methods[0] = n->as.route.method; nmethods = 1;
        }
        char *pc = cg_string_val(g, n->as.route.path,
                                strlen(n->as.route.path));
        for (int i = 0; i < nmethods; i++) {
            char *mc = cg_string_val(g, methods[i], strlen(methods[i]));
            if (h)
                EMIT(g, "  call void @lume_srv_route(i8* %s, i8* %s, void "
                        "(%%struct.SrvReq*, i8**, i64*, i32*)* @L_route_%d)\n",
                     mc, pc, rid);
            else
                EMIT(g, "  call void @lume_srv_route(i8* %s, i8* %s, void "
                        "(%%struct.SrvReq*, i8**, i64*, i32*)* "
                        "@lume_srv_default_handler)\n", mc, pc);
            free(mc);
        }
        free(pc);
        break;
    }

    case N_FUNC_DECL:
        /* A local function: hoisted by lume_resolve_localfns into its own
         * module-level define (emitted from the collected function set), so
         * the declaration site itself contributes no code. Top-level
         * declarations never reach cg_stmt — they are collected into the
         * same set and excluded from L_top. */
        break;

    default:
        ERRX(g, "%s", bad(n, "this construct"));
    }
}

static void cg_block(CG *g, Node *blk)
{
    if (!blk) return;
    for (int i = 0; i < blk->as.block.count; i++) cg_stmt(g, blk->as.block.stmts[i]);
}

