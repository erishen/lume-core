    case N_CALL: {
        /* `let b = f(...)` takes the return type of f — struct returns included,
         * which is how `let b = scale(a, 5)` gets its %Rect slot. */
        Node *callee = n->as.call.callee;
        if (!callee) return NULL;
        if (callee->type == N_MEMBER && callee->as.member.obj &&
            callee->as.member.obj->type == N_VAR) {
            /* ns member call: policy.decide(...) — the module signature was
             * injected under "<ns>.<name>" by codegen_infer_signatures_multi. */
            char qname[512];
            snprintf(qname, sizeof qname, "%s.%s",
                     callee->as.member.obj->as.var.name, callee->as.member.name);
            Sig *cs = sig_find(&g->sigs, qname);
            if (cs && cs->ret) {
                for (int i = 0; i < n->as.call.argc; i++)
                    infer_node_type(g, n->as.call.args[i]);
                return cs->ret;
            }
            return NULL;
        }
        if (callee->type != N_VAR) return NULL;
        const char *name = callee->as.var.name;

        /* Closure-valued variable call: `f(3)` where f : func. The variable's
         * type carries a back-pointer to the lambda node. The Sig's return
         * type is read live: `funclit.ret` only receives the resolved value
         * after the inference fixed point exits, so a parameter typed from
         * this call (`twice(g(n))` where twice is a local function) would
         * never fill inside the loop if the AST slot were the source. The
         * member-call branch above already reads the Sig the same way. */
        {
            Type *ct = infer_node_type(g, n->as.call.callee);
            if (ct && ct->kind == TY_FUNC && ct->func &&
                ct->func->type == N_FUNC_LIT) {
                Sig *ls = ct->func->as.funclit.cname
                    ? sig_find(&g->sigs, ct->func->as.funclit.cname) : NULL;
                if (ls && ls->ret) return ls->ret;
                return ct->func->as.funclit.ret;
            }
        }

        /* Higher-order builtins that consume a closure: map/filter/reduce.
         * Their result type is shaped by the closure's own types. */
        if (strcmp(name, "map") == 0) {
            Node *clo = n->as.call.argc > 0 ? n->as.call.args[0] : NULL;
            Node *lambda = NULL;
            if (clo && clo->type == N_FUNC_LIT) lambda = clo;
            else if (clo && clo->type == N_VAR) {
                Type *ct = infer_node_type(g, clo);
                if (ct && ct->kind == TY_FUNC && ct->func &&
                    ct->func->type == N_FUNC_LIT)
                    lambda = ct->func;
            }
            if (lambda && lambda->as.funclit.ret)
                return type_list(lambda->as.funclit.ret);
            /* The signature pass pins a lambda's return in its Sig long
             * before the AST write-back at the end of the fixed point, so a
             * top-level `let d = map(...)` typed mid-loop would otherwise be
             * list(any) and every later reduce/map element read would degrade
             * to int — reading a double list by its i64 slots. Read the Sig
             * here as the live source. */
            if (lambda && lambda->as.funclit.cname) {
                for (int i = 0; i < g->sigs.n; i++)
                    if (g->sigs.v[i].node == lambda && g->sigs.v[i].ret)
                        return type_list(g->sigs.v[i].ret);
            }
            return type_list(any_type());
        }
        if (strcmp(name, "filter") == 0) {
            Type *lt = infer_node_type(g, n->as.call.args[1]);
            if (lt && lt->kind == TY_LIST) return lt;
            return type_list(any_type());
        }
        if (strcmp(name, "reduce") == 0)
            return infer_node_type(g, n->as.call.args[2]);

        /* len() is always an int, whoever it measures. */
        if (strcmp(name, "len") == 0 && n->as.call.argc == 1)
            return type_prim(TY_INT);

        /* env() reads a host environment variable: a string, or null when
         * unset / masked (SPEC §6.2). The native backends need this static
         * type before they can emit the getenv call. */
        if (strcmp(name, "env") == 0 && n->as.call.argc == 1)
            return type_prim(TY_STRING);

        /* argv() is the script's trailing CLI arguments as a string list.
         * The native backends need this static type before they can emit the
         * lume_bi_argv call (see codegen_call.c). */
        if (strcmp(name, "argv") == 0 && n->as.call.argc == 0)
            return type_list(type_prim(TY_STRING));

        /* now() is epoch seconds. int()/str()/float()/bool() and the
         * string tools answer their own kind whatever the argument's
         * static type — and the argument itself may not be inferable
         * (int((now() + 28800) % 86400 / 3600) in abac's policy: the
         * arithmetic sits on a builtin call). read_file() yields a
         * string, or null when the file is absent. The cast/string-tool
         * cases live with sort() below. */
        if (strcmp(name, "now") == 0 && n->as.call.argc == 0)
            return type_prim(TY_INT);
        /* ed25519_keypair() -> {sk, pk} map. Zero-argument, so it must live
         * beside the other argc==0 builtins (argv/now), not in the argc>=1
         * block below. Kept in step with llvm_cg_scan.inc. */
        if (strcmp(name, "ed25519_keypair") == 0 && n->as.call.argc == 0)
            return type_anon_struct();
        if (strcmp(name, "read_file") == 0 && n->as.call.argc == 1)
            return type_prim(TY_STRING);
        /* write_file/mkdir/unlink/rename/lock_file/unlock_file answer bool
         * (the interpreter returns val_bool and both native emitters narrow
         * the runtime's i64 to i1, so print() says "true"). They used to be
         * typed int here -- and mkdir/unlink/rename/lock_file had no entry at
         * all -- so `let w = write_file(...)` inside a lambda declared the
         * closure i64 while its body produced i1, and clang rejected the
         * whole module ("i1 but expected i64"). */
        if (strcmp(name, "write_file") == 0 && n->as.call.argc == 2)
            return type_prim(TY_BOOL);
        if (strcmp(name, "mkdir") == 0 && n->as.call.argc == 1)
            return type_prim(TY_BOOL);
        if (strcmp(name, "unlink") == 0 && n->as.call.argc == 1)
            return type_prim(TY_BOOL);
        if (strcmp(name, "rename") == 0 && n->as.call.argc == 2)
            return type_prim(TY_BOOL);
        if (strcmp(name, "lock_file") == 0 && n->as.call.argc == 2)
            return type_prim(TY_BOOL);
        if (strcmp(name, "unlock_file") == 0 && n->as.call.argc == 0)
            return type_prim(TY_BOOL);
        /* files(dir[, recurse]) answers a string list. Without this entry the
         * both-backend bridge is unreachable: `let f = files(".")` could not
         * infer, and `for (p in files("."))` had no element type. */
        if (strcmp(name, "files") == 0 &&
            n->as.call.argc >= 1 && n->as.call.argc <= 2)
            return type_list(type_prim(TY_STRING));

        /* SQLite (SPEC 6.4 / P6): sql_write answers the affected-row count,
         * sql_query a row list whose cell shape only exists at runtime — the
         * same boxed-any rows str_match/multipart return. The emitters in
         * codegen_call.c already produce these types; this is the inference
         * half, so `let i = sql_write(...)` / `let rows = sql_query(...)`
         * infer without an annotation. Kept in step with llvm_cg_scan.inc. */
        if (strcmp(name, "sql_write") == 0 &&
            n->as.call.argc >= 1 && n->as.call.argc <= 3)
            return type_prim(TY_INT);
        if (strcmp(name, "sql_query") == 0 &&
            n->as.call.argc >= 1 && n->as.call.argc <= 3)
            return type_list(any_type());
        /* Transaction handles are opaque i8* but typed as string so `if (tx)`
         * null-checks work; exec/query answer an affected-row count,
         * commit/rollback a bool. Mirrors the emitters in codegen_call.c. */
        if (strcmp(name, "sql_tx_begin") == 0 && n->as.call.argc == 1)
            return type_prim(TY_STRING);
        if (strcmp(name, "sql_tx_exec") == 0 &&
            n->as.call.argc >= 2 && n->as.call.argc <= 3)
            return type_prim(TY_INT);
        if (strcmp(name, "sql_tx_query") == 0 &&
            n->as.call.argc >= 2 && n->as.call.argc <= 3)
            return type_list(any_type());
        if ((strcmp(name, "sql_tx_commit") == 0 ||
             strcmp(name, "sql_tx_rollback") == 0) && n->as.call.argc == 1)
            return type_prim(TY_BOOL);

        /* Native server handler: int() / get(req.query_params, ...) lower to
         * lume_srv_atoi / lume_srv_qp. These must precede the generic
         * get(m, "k") branch below, which would otherwise swallow
         * get(req.query_params, "k", "d") — its receiver is a string (the
         * req.query_params member type), not a struct, so it returns NULL. */
        if (g->in_handler && strcmp(name, "int") == 0)
            return type_prim(TY_INT);
        if (g->in_handler && strcmp(name, "get") == 0)
            return type_prim(TY_STRING);

        /* try(fn) — { ok, err } where ok is the fn's return type and err is
         * null. Carrying the members here is what lets `r.ok` / `r.err` pick
         * the right getter (member_field_type reads this shape), exactly like
         * a map literal does. */
        if (strcmp(name, "try") == 0 && n->as.call.argc == 1) {
            Node *fn = n->as.call.args[0];
            Type *ft = NULL;
            if (fn->type == N_FUNC_LIT)
                ft = fn->as.funclit.ret;
            else if (fn->type == N_VAR) {
                Type *ct = infer_node_type(g, fn);
                if (ct && ct->kind == TY_FUNC) ft = ct->ret;
            }
            Type *at = type_anon_struct();
            type_add_member(at, "ok", ft ? ft : any_type());
            type_add_member(at, "err", type_prim(TY_NULL));
            return at;
        }

        /* range(...) builds a list of numbers: all-int arguments iterate as
         * ints, one float argument makes the whole range float (the helper's
         * whole-value rule keeps every element readable either way). An arg
         * without a static numeric type leaves the call untyped — the usual
         * explicit-annotation diagnostic explains. */
        if (strcmp(name, "range") == 0 &&
            n->as.call.argc >= 1 && n->as.call.argc <= 3) {
            Type *et = type_prim(TY_INT);
            for (int i = 0; i < n->as.call.argc; i++) {
                Type *at = infer_node_type(g, n->as.call.args[i]);
                if (!at || (at->kind != TY_INT && at->kind != TY_FLOAT))
                    return NULL;
                if (at->kind == TY_FLOAT) et = type_prim(TY_FLOAT);
            }
            return type_list(et);
        }

        /* sort(l) returns the same list it sorted, so the result keeps the
         * argument's element type. A non-list argument falls through to
         * NULL — the explicit-annotation path then explains. Kept in step
         * with llvm_cg_scan.inc. */
        if (strcmp(name, "sort") == 0 && n->as.call.argc == 1) {
            Type *lt = infer_node_type(g, n->as.call.args[0]);
            if (lt && lt->kind == TY_LIST) return lt;
            return NULL;
        }

