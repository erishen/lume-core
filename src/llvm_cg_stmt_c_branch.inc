static void cg_if(CG *g, Node *n)
{
    AT(g);
    LLVMBasicBlockRef t = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "if.then");
    LLVMBasicBlockRef f = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "if.else");
    LLVMBasicBlockRef e = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "if.end");

    LLVMValueRef cond = cg_expr(g, n->as.ifs.cond).v;
    if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, cond, t, f);

    g->cur = t; AT(g);
    cg_stmt(g, n->as.ifs.then);
    br_to(g, e);

    g->cur = f; AT(g);
    if (n->as.ifs.els) cg_stmt(g, n->as.ifs.els);
    br_to(g, e);

    g->cur = e; AT(g);
}

static void cg_stmt(CG *g, Node *n)
{
    if (!n) return;

    switch (n->type) {
    case N_LET: {
        AT(g);
        /* Hand the annotation to struct literals before evaluating them. */
        Type *prev = g->expect;
        g->expect = n->as.let.annot;
        Val v = cg_expr(g, n->as.let.init);
        g->expect = prev;

        /* Prefer the annotation so the stored value matches the slot. */
        Type *ty = n->as.let.annot ? n->as.let.annot : v.ty;
        v = coerce(g, ty, v, n->line);
        if (g->err[0]) break;   /* coerce refused (e.g. null into a scalar) */
        if (!ty_of(g, ty))
            ERRX(g, "line %zu: cannot store this into a typed local", n->line);

        /* A named struct may arrive as an address (a variable read or a field
         * load) rather than an aggregate value (a call or a literal), but the
         * slot holds the aggregate — load it first, exactly as a struct
         * literal's field does (llvm_cg_lit.c's struct_is_addr test). Without
         * this, `let inner = o.inner` and `let o2 = o` store pointer bits
         * into a struct slot and the next read sees garbage. */
        if (ty->kind == TY_STRUCT && ty->name && struct_is_addr(v.v))
            v.v = LLVMBuildLoad2(g->ab, ty_of(g, ty), v.v, "ld");

        Asg *a = asg_find(&g->locals, n->as.let.name, n->line);
        if (!a) ERRX(g, "internal: '%s' was not allocated by the scan pass",
                     n->as.let.name);
        if (!a->slot) a->slot = LLVMBuildAlloca(g->ab, ty_of(g, ty), "lv");
        LLVMBuildStore(g->ab, v.v, a->slot);
        break;
    }

    case N_ASSIGN:
        (void)cg_assign_expr(g, n);
        break;

    case N_LET_PAT:  cg_let_pat(g, n); break;

    case N_ASSIGN_MEMBER:
        (void)cg_assign_mem(g, n);
        break;

    case N_RETURN: {
        AT(g);
        /* Native server route handler: `return` serialises into the FFI
         * response pointers instead of returning a value (mirrors
         * codegen_stmt.c's cg_handler_ret). */
        if (g->in_handler) { cg_handler_ret(g, n); break; }
        if (!n->as.ret.expr) {
            if (!DONE(g->cur)) LLVMBuildRetVoid(g->ab);
            break;
        }
        /* `return { .. }` needs the function's declared return type. Pin the
         * expect type the way the text emitter's copy (codegen_stmt.c) and the
         * checker (ck_stmt's return pass) both do, so a struct/tuple literal
         * in return position resolves to the declared return type instead of
         * staying anonymous. */
        Type *prev_exp = g->expect;
        g->expect = g->cur_ret;
        Val v = cg_expr(g, n->as.ret.expr);
        g->expect = prev_exp;
        LLVMTypeRef rty = ty_of(g, g->cur_ret);
        if (!rty) rty = ty_of(g, v.ty);
        if (!rty) ERRX(g, "line %zu: cannot return this value", n->line);
        if (rty == g->void_ty) { if (!DONE(g->cur)) LLVMBuildRetVoid(g->ab); break; }
        LLVMValueRef val = v.v;
        if (v.ty && g->cur_ret && v.ty != g->cur_ret) {
            val = coerce(g, g->cur_ret, v, n->line).v;
            if (!val) ERRX(g, "line %zu: cannot return this value", n->line);
        }
        if (!DONE(g->cur)) LLVMBuildRet(g->ab, val);
        break;
    }

    case N_IF:      cg_if(g, n); break;
    case N_IF_LET:  cg_if_let(g, n); break;
    case N_WHILE:   cg_while(g, n); break;
    case N_FOR:     cg_for(g, n); break;

    case N_BREAK:
        if (g->nbrk == 0) ERRX(g, "line %zu: 'break' outside a loop", n->line);
        br_to(g, g->brk[g->nbrk - 1]);
        break;

    case N_CONTINUE:
        if (g->ncnt == 0) ERRX(g, "line %zu: 'continue' outside a loop", n->line);
        br_to(g, g->cnt[g->ncnt - 1]);
        break;

    case N_EXPR_STMT:
        (void)cg_expr(g, n->as.expr_stmt.expr);
        break;

    case N_BLOCK:
        cg_block(g, n);
        break;

    case N_FUNC_DECL:
        /* A local function: hoisted by lume_resolve_localfns into its own
         * module-level define (emitted from the collected function set), so
         * the declaration site itself contributes no code. Same rule as the
         * text backend's cg_stmt. */
        break;

    case N_SERVER: {
        /* server { host=..; port=N; } -> lume_srv_init(host, port) (mirrors
         * codegen_stmt.c's N_SERVER: only literal host/port are read, the
         * serve-env shape feeds env() values through let bindings that the
         * runtime resolves at lume_srv_init time). */
        AT(g);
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
        LLVMValueRef hs = LLVMBuildGlobalStringPtr(g->ab, host, "srvhost");
        LLVMTypeRef p2[2] = { g->i8ptr, g->i64 };
        LLVMValueRef v2[2] = { hs, LLVMConstInt(g->i64,
                              (unsigned long long)port, 0) };
        LLVMBuildCall2(g->ab, LLVMFunctionType(g->void_ty, p2, 2, 0),
                       rt_decl(g, "lume_srv_init", g->void_ty, p2, 2),
                       v2, 2, "");
        break;
    }

    case N_ROUTE: {
        /* get/post/... "path", (req) => { .. } -> lume_srv_route(method,
         * path, L_route_N). The handler compiles to a module-level define
         * with the fixed FFI signature the runtime expects. An alias (verb
         * group) expands to one registration per method — built-in groups
         * write (POST/PUT/PATCH/DELETE) and read (GET/HEAD), the native
         * mirror of interp.c's seed_verb_groups; a handler-less route
         * registers lume_srv_default_handler ({ action, method, got },
         * mirroring builtins.c's native_default_route). */
        AT(g);
        Node *h = n->as.route.handler;
        if (h && h->type != N_FUNC_LIT)
            ERRX(g, "line %zu: native server: route handler must be a "
                    "function literal", n->line);
        int rid = -1;
        if (h) {
            rid = g->hrid++;
            /* cg_route_handler emits a separate define: it moves g->fn and
             * g->cur inside, so the caller's block must be recovered before
             * the route-registration calls below. */
            LLVMBasicBlockRef rcur = g->cur;
            cg_route_handler(g, h, rid);
            g->cur = rcur;
            AT(g);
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
        LLVMValueRef pc = LLVMBuildGlobalStringPtr(g->ab,
                                                   n->as.route.path, "rtp");
        LLVMTypeRef hpt[4] = { g->i8ptr, LLVMPointerType(g->i8ptr, 0),
                               LLVMPointerType(g->i64, 0),
                               LLVMPointerType(g->i32, 0) };
        LLVMTypeRef hfty = LLVMFunctionType(g->void_ty, hpt, 4, 0);
        LLVMValueRef dhf = rt_decl(g, "lume_srv_default_handler",
                                   g->void_ty, hpt, 4);
        for (int i = 0; i < nmethods; i++) {
            LLVMValueRef mc = LLVMBuildGlobalStringPtr(g->ab, methods[i],
                                                       "rtm");
            LLVMValueRef hf;
            if (h) {
                char fn[48];
                snprintf(fn, sizeof fn, "L_route_%d", rid);
                hf = LLVMGetNamedFunction(g->mod, fn);
            } else {
                hf = dhf;
            }
            LLVMValueRef hp = LLVMBuildBitCast(g->ab, hf,
                                               LLVMPointerType(hfty, 0), "hfn");
            LLVMTypeRef p3[3] = { g->i8ptr, g->i8ptr,
                                  LLVMPointerType(hfty, 0) };
            LLVMValueRef v3[3] = { mc, pc, hp };
            LLVMBuildCall2(g->ab,
                           LLVMFunctionType(g->void_ty, p3, 3, 0),
                           rt_decl(g, "lume_srv_route", g->void_ty, p3, 3),
                           v3, 3, "");
        }
        break;
    }

    default:
        ERRX(g, "%s", bad(g, n, "this construct"));
    }
}

static void cg_block(CG *g, Node *blk)
{
    if (!blk) return;
    for (int i = 0; i < blk->as.block.count; i++) cg_stmt(g, blk->as.block.stmts[i]);
}

