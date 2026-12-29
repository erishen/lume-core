/* llvm_cg_call_bi_random.inc — libLLVM 后端的宿主查询与带种子的 RNG
 *
 *  llvm_cg_call.inc 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 llvm_cg_call.inc, build/llvm_codegen.o 要重建 —— 见
 *  Makefile 的 LLVM_INCS。
 */

static Val lvcg_bi_random(CG *g, Node *n)
{
    const char *bname = n->as.call.callee->as.var.name;
    int argc = n->as.call.argc;
    const Bi *b = builtin_find(bname);
    AT(g);

    /* 本族不管的名字一律返回空 Val; 真正的错误由 ERR_SET 记在 g->err 上。 */
    /* argv(): the script's trailing CLI arguments as a string list. Zero
     * arguments, so the table path — which requires argc >= 1 — cannot serve
     * it; the list the runtime hands back is stashed by lume_cli_init in the
     * generated entry point (see llvm_codegen.c). Mirrors the text backend's
     * argv() handling in codegen_call.c. */
    if (strcmp(bname, "argv") == 0) {
        if (argc != 0)
            ERRV(g, "line %zu: argv() takes no arguments", n->line);
        LLVMTypeRef av_ft = LLVMFunctionType(g->i8ptr, NULL, 0, 0);
        LLVMValueRef r = LLVMBuildCall2(g->ab, av_ft,
                                        rt_decl(g, "lume_bi_argv", g->i8ptr, NULL, 0),
                                        NULL, 0, "b");
        /* string[], kept in step with the text backend (see
         * codegen_call.c): an any-typed argv() hid its elements behind boxed
         * slots, so `let root = argv()[0]` was typed string but held a box. */
        return val_make(type_list(type_prim(TY_STRING)), r);
    }

    if (b) {
        if (argc < 1)
            ERRV(g, "line %zu: '%s' takes at least one argument", n->line, bname);

        Val *av = (Val *)xmalloc((size_t)argc * sizeof *av);
        for (int i = 0; i < argc; i++) av[i] = cg_expr(g, n->as.call.args[i]);
        /* Three refusals below happen while `av` is live. `Val.v` here is an
         * LLVMValueRef (the IR owns it), so only the array itself goes back:
         * a plain ERRV returned over the top and leaked argc*8 bytes — the
         * libLLVM fuzz leg caught 32 bytes on a builtin whose operand type
         * had no flavour. */

        /* Same flavour rule as the text backend (cgcall_d_io.inc) and as
         * builtin_infer_ret: a float-only builtin has no int flavour and the
         * interpreter's arg_num accepts either kind, so an int operand takes
         * the float one. Without the second clause `igamma(2, 3)` compiled on
         * text and was refused here — the interpreter answered, so this was a
         * three-way split, found by the CI sweep (stats-numeric). */
        int isf = av[0].ty && b->fn_f &&
                  (av[0].ty->kind == TY_FLOAT ||
                   (b->fn_i == NULL && av[0].ty->kind == TY_INT));
        const char *fn  = isf ? b->fn_f  : b->fn_i;
        const char *pty = isf ? b->pty_f : b->pty_i;
        if (!fn || !pty) {
            free(av);
            ERRV(g, "line %zu: '%s' does not apply to this operand type", n->line, bname);
        }

        /* The helper's parameter type is not always the operand's: `min` has an
         * int and a float flavour and the operand picks one. */
        Type *want = isf ? type_prim(TY_FLOAT) : type_prim(TY_INT);
        for (int i = 0; i < argc; i++)
            if (av[i].ty && av[i].ty->kind != want->kind)
                av[i] = coerce(g, want, av[i], n->line);
        if (g->err[0]) { free(av); return (Val){ NULL, NULL }; }

        LLVMTypeRef pt = ty_from_spelling(g, pty);
        LLVMTypeRef rt = ty_from_spelling(g, isf ? b->rty_f : b->rty_i);
        if (!pt || !rt) {
            free(av);
            ERRV(g, "line %zu: bad helper signature for '%s'", n->line, bname);
        }

        LLVMTypeRef *pts = (LLVMTypeRef *)xmalloc(sizeof(LLVMTypeRef) * (argc > 0 ? argc : 1));
        LLVMValueRef *vv = (LLVMValueRef *)xmalloc(sizeof(LLVMValueRef) * (argc > 0 ? argc : 1));
        for (int i = 0; i < argc; i++) { pts[i] = pt; vv[i] = av[i].v; }
        LLVMValueRef r = LLVMBuildCall2(g->ab, LLVMFunctionType(rt, pts, (unsigned)argc, 0),
                                        rt_decl(g, fn, rt, pts, argc), vv, (unsigned)argc, "b");
        free(pts); free(vv); free(av);
        /* 结果类型跟随 rty 列而非 want：rand_float 是 int flavour 行、
         * double 返回（P1-4）——与 codegen_call.c 的 cg_builtin 同步。 */
        const char *rsp = isf ? b->rty_f : b->rty_i;
        Type *rvt = want;
        if (strcmp(rsp, "i64") == 0)        rvt = type_prim(TY_INT);
        else if (strcmp(rsp, "double") == 0) rvt = type_prim(TY_FLOAT);
        return val_make(rvt, r);
    }

    /* env(name): a host environment variable as a string; unset or masked
     * (credential) names read as null — same promise as the interpreter's
     * native_env (builtins_fs.c), kept by lume_bi_env (bridge_native.c). */
    if (strcmp(bname, "env") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: env() takes exactly one argument", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        LLVMTypeRef p1 = g->i8ptr;
        LLVMValueRef r = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(g->i8ptr, &p1, 1, 0),
                                        rt_decl(g, "lume_bi_env", g->i8ptr, &p1, 1),
                                        (LLVMValueRef[]){ a.v }, 1, "b");
        return val_make(type_prim(TY_STRING), r);
    }

    /* vm_stats(): this process's VM/GC snapshot as a map (0 args). A map is
     * an opaque i8* — type_anon_struct() is the same type a map literal
     * gets — so m["pid"] lowers onto lume_map_get_* (llvm_cg_call_b_get.inc)
     * instead of the tagged-any slot accessors, which would misread a
     * LumeMap*. This backend has no GC: the gc_* counters answer 0, pid/rss
     * are real (rt.c lume_bi_vm_stats). */
    if (strcmp(bname, "vm_stats") == 0) {
        if (argc != 0)
            ERRV(g, "line %zu: vm_stats() takes no arguments", n->line);
        LLVMValueRef r = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(g->i8ptr, NULL, 0, 0),
                                        rt_decl(g, "lume_bi_vm_stats", g->i8ptr, NULL, 0),
                                        NULL, 0, "vs");
        return val_make(tc_vm_stats_type(), r);
    }

    /* Monte Carlo RNG (2026-10-24, mirroring the text backend's branches):
     * deterministic PCG32 in rt.c; ints pass straight through, floats
     * widen/truncate through lume_bi_float / lume_bi_ftoi exactly as the
     * interpreter truncates its double arguments. */
    if (strcmp(bname, "seed") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: seed() takes exactly one argument", n->line);
        Val s = cg_expr(g, n->as.call.args[0]);
        if (!s.v || !s.ty || (s.ty->kind != TY_INT && s.ty->kind != TY_FLOAT))
            ERRV(g, "line %zu: seed() needs a number", n->line);
        if (s.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { s.v };
            s.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "si");
        }
        LLVMTypeRef p1[1] = { g->i64 };
        LLVMValueRef v1[1] = { s.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i64, p1, 1, 0),
            rt_decl(g, "lume_bi_seed", g->i64, p1, 1), v1, 1, "seed");
        return val_make(type_prim(TY_INT), r);
    }
    if (strcmp(bname, "rand") == 0) {
        if (argc != 0)
            ERRV(g, "line %zu: rand() takes no arguments", n->line);
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->dbl, NULL, 0, 0),
            rt_decl(g, "lume_bi_rand", g->dbl, NULL, 0), NULL, 0, "rnd");
        return val_make(type_prim(TY_FLOAT), r);
    }
    if (strcmp(bname, "rand_range") == 0 || strcmp(bname, "rand_normal") == 0 ||
        strcmp(bname, "rand_cauchy") == 0 || strcmp(bname, "rand_gamma") == 0 ||
        strcmp(bname, "rand_beta") == 0 || strcmp(bname, "rand_weibull") == 0 ||
        strcmp(bname, "rand_logistic") == 0 || strcmp(bname, "rand_pareto") == 0 ||
        strcmp(bname, "rand_laplace") == 0 || strcmp(bname, "rand_lognormal") == 0 ||
        strcmp(bname, "rand_gumbel") == 0 || strcmp(bname, "rand_triangular") == 0 ||
        strcmp(bname, "rand_von_mises") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes two numbers", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !a.ty || (a.ty->kind != TY_INT && a.ty->kind != TY_FLOAT) ||
            !b.v || !b.ty || (b.ty->kind != TY_INT && b.ty->kind != TY_FLOAT))
            ERRV(g, "line %zu: %s() needs two numbers", n->line, bname);
        if (a.ty->kind == TY_INT) {
            LLVMTypeRef p1[1] = { g->i64 };
            LLVMValueRef v1[1] = { a.v };
            a.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p1, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
        }
        if (b.ty->kind == TY_INT) {
            LLVMTypeRef p1[1] = { g->i64 };
            LLVMValueRef v1[1] = { b.v };
            b.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p1, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
        }
        const char *fn;
        if (strcmp(bname, "rand_range") == 0) fn = "lume_bi_rand_range";
        else if (strcmp(bname, "rand_normal") == 0) fn = "lume_bi_rand_normal";
        else if (strcmp(bname, "rand_cauchy") == 0) fn = "lume_bi_rand_cauchy";
        else if (strcmp(bname, "rand_gamma") == 0) fn = "lume_bi_rand_gamma";
        else if (strcmp(bname, "rand_beta") == 0) fn = "lume_bi_rand_beta";
        else if (strcmp(bname, "rand_weibull") == 0) fn = "lume_bi_rand_weibull";
        else if (strcmp(bname, "rand_logistic") == 0) fn = "lume_bi_rand_logistic";
        else if (strcmp(bname, "rand_pareto") == 0) fn = "lume_bi_rand_pareto";
        else if (strcmp(bname, "rand_laplace") == 0) fn = "lume_bi_rand_laplace";
        else if (strcmp(bname, "rand_lognormal") == 0) fn = "lume_bi_rand_lognormal";
        else if (strcmp(bname, "rand_gumbel") == 0) fn = "lume_bi_rand_gumbel";
        else if (strcmp(bname, "rand_von_mises") == 0) fn = "lume_bi_rand_von_mises";
        else fn = "lume_bi_rand_triangular";
        LLVMTypeRef p2[2] = { g->dbl, g->dbl };
        LLVMValueRef v2[2] = { a.v, b.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->dbl, p2, 2, 0),
            rt_decl(g, fn, g->dbl, p2, 2), v2, 2, "rnd");
        return val_make(type_prim(TY_FLOAT), r);
    }
    if (strcmp(bname, "rand_int") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: rand_int() takes two numbers", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !a.ty || (a.ty->kind != TY_INT && a.ty->kind != TY_FLOAT) ||
            !b.v || !b.ty || (b.ty->kind != TY_INT && b.ty->kind != TY_FLOAT))
            ERRV(g, "line %zu: rand_int() needs two numbers", n->line);
        if (a.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { a.v };
            a.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "ai");
        }
        if (b.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { b.v };
            b.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "bi");
        }
        LLVMTypeRef p2[2] = { g->i64, g->i64 };
        LLVMValueRef v2[2] = { a.v, b.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i64, p2, 2, 0),
            rt_decl(g, "lume_bi_rand_int", g->i64, p2, 2), v2, 2, "ri");
        return val_make(type_prim(TY_INT), r);
    }
    /* rand_binomial(n, p) (2026-10-27): mixed arity — n truncates to i64,
     * p widens to double, matching the interpreter's casts. rand_zipf /
     * rand_negative_binomial / rand_erlang (2026-10-28) share the same
     * (i64, double) signature; erlang answers a double, the rest an i64. */
    if (strcmp(bname, "rand_binomial") == 0 || strcmp(bname, "rand_zipf") == 0 ||
        strcmp(bname, "rand_negative_binomial") == 0 || strcmp(bname, "rand_erlang") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes (n, p)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !a.ty || (a.ty->kind != TY_INT && a.ty->kind != TY_FLOAT) ||
            !b.v || !b.ty || (b.ty->kind != TY_INT && b.ty->kind != TY_FLOAT))
            ERRV(g, "line %zu: %s() needs (n, p)", n->line, bname);
        if (a.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { a.v };
            a.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "ft");
        }
        if (b.ty->kind == TY_INT) {
            LLVMTypeRef p1[1] = { g->i64 };
            LLVMValueRef v1[1] = { b.v };
            b.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p1, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
        }
        const char *fn;
        int is_erlang = 0;
        if (strcmp(bname, "rand_binomial") == 0) fn = "lume_bi_rand_binomial";
        else if (strcmp(bname, "rand_zipf") == 0) fn = "lume_bi_rand_zipf";
        else if (strcmp(bname, "rand_negative_binomial") == 0) fn = "lume_bi_rand_negative_binomial";
        else { fn = "lume_bi_rand_erlang"; is_erlang = 1; }
        LLVMTypeRef pm[2] = { g->i64, g->dbl };
        LLVMValueRef vm2[2] = { a.v, b.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(is_erlang ? g->dbl : g->i64, pm, 2, 0),
            rt_decl(g, fn, is_erlang ? g->dbl : g->i64, pm, 2), vm2, 2, "ad");
        return val_make(is_erlang ? type_prim(TY_FLOAT) : type_prim(TY_INT), r);
    }
    /* Distribution family (2026-10-25, mirroring the text backend): the one
     * numeric builtins widen an int via lume_bi_float; shuffle passes the
     * list through as i8*. */
    if (strcmp(bname, "rand_bool") == 0 || strcmp(bname, "rand_exponential") == 0 ||
        strcmp(bname, "rand_poisson") == 0 || strcmp(bname, "rand_chisq") == 0 ||
        strcmp(bname, "rand_student_t") == 0 || strcmp(bname, "rand_geometric") == 0 ||
        strcmp(bname, "rand_rayleigh") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: %s() takes one number", n->line, bname);
        Val p = cg_expr(g, n->as.call.args[0]);
        if (!p.v || !p.ty || (p.ty->kind != TY_INT && p.ty->kind != TY_FLOAT))
            ERRV(g, "line %zu: %s() needs a number", n->line, bname);
        if (p.ty->kind == TY_INT) {
            LLVMTypeRef p1[1] = { g->i64 };
            LLVMValueRef v1[1] = { p.v };
            p.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p1, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
        }
        int is_float = strcmp(bname, "rand_exponential") == 0 ||
                       strcmp(bname, "rand_chisq") == 0 || strcmp(bname, "rand_student_t") == 0 ||
                       strcmp(bname, "rand_rayleigh") == 0;
        const char *fn;
        if (strcmp(bname, "rand_bool") == 0) fn = "lume_bi_rand_bool";
        else if (strcmp(bname, "rand_exponential") == 0) fn = "lume_bi_rand_exponential";
        else if (strcmp(bname, "rand_poisson") == 0) fn = "lume_bi_rand_poisson";
        else if (strcmp(bname, "rand_chisq") == 0) fn = "lume_bi_rand_chisq";
        else if (strcmp(bname, "rand_student_t") == 0) fn = "lume_bi_rand_student_t";
        else if (strcmp(bname, "rand_geometric") == 0) fn = "lume_bi_rand_geometric";
        else fn = "lume_bi_rand_rayleigh";
        LLVMTypeRef p1[1] = { g->dbl };
        LLVMValueRef v1[1] = { p.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(is_float ? g->dbl : g->i64, p1, 1, 0),
            rt_decl(g, fn, is_float ? g->dbl : g->i64, p1, 1), v1, 1, "rd");
        return val_make(is_float ? type_prim(TY_FLOAT) : type_prim(TY_INT), r);
    }
    if (strcmp(bname, "shuffle") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: shuffle() takes one list", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: shuffle() needs a list", n->line);
        LLVMTypeRef p1[1] = { g->i8ptr };
        LLVMValueRef v1[1] = { a.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, p1, 1, 0),
            rt_decl(g, "lume_bi_shuffle", g->i8ptr, p1, 1), v1, 1, "q");
        return val_make(type_list(type_prim(TY_FLOAT)), r);
    }
    /* rand_dirichlet(alphas) (2026-10-30): a fresh normalized probability
     * vector from iid Gamma(alpha_i, 1) samples; one list argument, a fresh
     * float list back. */
    if (strcmp(bname, "rand_dirichlet") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: rand_dirichlet() takes one list", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: rand_dirichlet() needs a list", n->line);
        LLVMTypeRef p1[1] = { g->i8ptr };
        LLVMValueRef v1[1] = { a.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, p1, 1, 0),
            rt_decl(g, "lume_bi_rand_dirichlet", g->i8ptr, p1, 1), v1, 1, "dir");
        return val_make(type_list(type_prim(TY_FLOAT)), r);
    }
    /* sim_portfolio(paths, weights) (2026-11-01): two list arguments — a
     * list of equal-length price paths and one finite weight per path —
     * answering the portfolio-return series as a fresh float list. */
    if (strcmp(bname, "sim_portfolio") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: sim_portfolio() takes (paths, weights)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST)
            ERRV(g, "line %zu: sim_portfolio() needs a list of paths", n->line);
        Val w = cg_expr(g, n->as.call.args[1]);
        if (!w.v || !w.ty || w.ty->kind != TY_LIST)
            ERRV(g, "line %zu: sim_portfolio() needs a list of weights", n->line);
        LLVMTypeRef pt[2] = { g->i8ptr, g->i8ptr };
        LLVMValueRef pv[2] = { a.v, w.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, pt, 2, 0),
            rt_decl(g, "lume_bi_sim_portfolio", g->i8ptr, pt, 2), pv, 2, "pf");
        return val_make(type_list(type_prim(TY_FLOAT)), r);
    }
    /* rand_multinomial(n, probs) (2026-10-28): n weighted draws against a
     * float list of category weights; answers a fresh int list. n
     * truncates through lume_bi_ftoi, probs passes as i8*. */
    if (strcmp(bname, "rand_multinomial") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: rand_multinomial() takes (n, probs)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !a.ty || (a.ty->kind != TY_INT && a.ty->kind != TY_FLOAT) ||
            !b.v || !b.ty || b.ty->kind != TY_LIST)
            ERRV(g, "line %zu: rand_multinomial() needs (n, list)", n->line);
        if (a.ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { a.v };
            a.v = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "ft");
        }
        LLVMTypeRef pm[2] = { g->i64, g->i8ptr };
        LLVMValueRef vm2[2] = { a.v, b.v };
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, pm, 2, 0),
            rt_decl(g, "lume_bi_rand_multinomial", g->i8ptr, pm, 2), vm2, 2, "mn");
        return val_make(type_list(type_prim(TY_INT)), r);
    }

    /* Financial path simulators (2026-10-28, mirroring the text backend's
     * branches): all-scalar inputs answering a fresh float list. The last
     * argument truncates through lume_bi_ftoi, every other argument widens
     * through lume_bi_float. */
    if (strcmp(bname, "sim_gbm") == 0 || strcmp(bname, "sim_bridge") == 0 ||
        strcmp(bname, "sim_ou") == 0 || strcmp(bname, "sim_merton") == 0) {
        int want = (strcmp(bname, "sim_gbm") == 0 || strcmp(bname, "sim_bridge") == 0) ? 5 :
                   (strcmp(bname, "sim_ou") == 0 ? 6 : 8);
        if (argc != want)
            ERRV(g, "line %zu: %s() takes %d arguments", n->line, bname, want);
        Val *vs = (Val *)calloc((size_t)argc, sizeof(Val));
        for (int i = 0; i < argc; i++) {
            vs[i] = cg_expr(g, n->as.call.args[i]);
            if (!vs[i].v || !vs[i].ty ||
                (vs[i].ty->kind != TY_INT && vs[i].ty->kind != TY_FLOAT)) {
                free(vs);
                ERRV(g, "line %zu: %s() needs numbers", n->line, bname);
            }
        }
        LLVMValueRef nv = vs[argc - 1].v;
        if (vs[argc - 1].ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { nv };
            nv = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "ft");
        }
        const char *fn;
        if (strcmp(bname, "sim_gbm") == 0) fn = "lume_bi_sim_gbm";
        else if (strcmp(bname, "sim_bridge") == 0) fn = "lume_bi_sim_bridge";
        else if (strcmp(bname, "sim_ou") == 0) fn = "lume_bi_sim_ou";
        else fn = "lume_bi_sim_merton";
        LLVMTypeRef *pt = (LLVMTypeRef *)calloc((size_t)argc, sizeof(LLVMTypeRef));
        LLVMValueRef *pv = (LLVMValueRef *)calloc((size_t)argc, sizeof(LLVMValueRef));
        pt[0] = g->dbl;
        pv[0] = vs[0].v;
        if (vs[0].ty->kind == TY_INT) {
            LLVMTypeRef p1[1] = { g->i64 };
            LLVMValueRef v1[1] = { vs[0].v };
            pv[0] = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->dbl, p1, 1, 0),
                rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
        }
        for (int i = 1; i < argc - 1; i++) {
            pt[i] = g->dbl;
            pv[i] = vs[i].v;
            if (vs[i].ty->kind == TY_INT) {
                LLVMTypeRef p1[1] = { g->i64 };
                LLVMValueRef v1[1] = { vs[i].v };
                pv[i] = LLVMBuildCall2(g->ab,
                    LLVMFunctionType(g->dbl, p1, 1, 0),
                    rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
            }
        }
        pt[argc - 1] = g->i64;
        pv[argc - 1] = nv;
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, pt, argc, 0),
            rt_decl(g, fn, g->i8ptr, pt, argc), pv, argc, "sim");
        /* Val.v is a live LLVMValueRef here (never heap-allocated by us):
         * free only the calloc'd carrier arrays, not the refs themselves. */
        free(vs);
        free(pt);
        free(pv);
        return val_make(type_list(type_prim(TY_FLOAT)), r);
    }

    /* Multivariate / copula samplers (2026-10-30, mirroring the text
     * backend's branches): all-scalar inputs answering a fresh float list.
     * rand_binormal(mu1, mu2, sd1, sd2, rho, n) takes six arguments,
     * rand_gauss_copula(rho, n) two and rand_t_copula(rho, df, n) three.
     * The last argument truncates through lume_bi_ftoi, every other
     * argument widens through lume_bi_float. */
    if (strcmp(bname, "rand_binormal") == 0 || strcmp(bname, "rand_gauss_copula") == 0 ||
        strcmp(bname, "rand_t_copula") == 0) {
        int want = (strcmp(bname, "rand_binormal") == 0) ? 6 :
                   (strcmp(bname, "rand_gauss_copula") == 0 ? 2 : 3);
        if (argc != want)
            ERRV(g, "line %zu: %s() takes %d arguments", n->line, bname, want);
        Val *vs = (Val *)calloc((size_t)argc, sizeof(Val));
        for (int i = 0; i < argc; i++) {
            vs[i] = cg_expr(g, n->as.call.args[i]);
            if (!vs[i].v || !vs[i].ty ||
                (vs[i].ty->kind != TY_INT && vs[i].ty->kind != TY_FLOAT)) {
                free(vs);
                ERRV(g, "line %zu: %s() needs numbers", n->line, bname);
            }
        }
        LLVMValueRef nv = vs[argc - 1].v;
        if (vs[argc - 1].ty->kind == TY_FLOAT) {
            LLVMTypeRef p1[1] = { g->dbl };
            LLVMValueRef v1[1] = { nv };
            nv = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, p1, 1, 0),
                rt_decl(g, "lume_bi_ftoi", g->i64, p1, 1), v1, 1, "ft");
        }
        const char *fn;
        if (strcmp(bname, "rand_binormal") == 0) fn = "lume_bi_rand_binormal";
        else if (strcmp(bname, "rand_gauss_copula") == 0) fn = "lume_bi_rand_gauss_copula";
        else fn = "lume_bi_rand_t_copula";
        LLVMTypeRef *pt = (LLVMTypeRef *)calloc((size_t)argc, sizeof(LLVMTypeRef));
        LLVMValueRef *pv = (LLVMValueRef *)calloc((size_t)argc, sizeof(LLVMValueRef));
        for (int i = 0; i < argc - 1; i++) {
            pt[i] = g->dbl;
            pv[i] = vs[i].v;
            if (vs[i].ty->kind == TY_INT) {
                LLVMTypeRef p1[1] = { g->i64 };
                LLVMValueRef v1[1] = { vs[i].v };
                pv[i] = LLVMBuildCall2(g->ab,
                    LLVMFunctionType(g->dbl, p1, 1, 0),
                    rt_decl(g, "lume_bi_float", g->dbl, p1, 1), v1, 1, "pf");
            }
        }
        pt[argc - 1] = g->i64;
        pv[argc - 1] = nv;
        LLVMValueRef r = LLVMBuildCall2(g->ab,
            LLVMFunctionType(g->i8ptr, pt, argc, 0),
            rt_decl(g, fn, g->i8ptr, pt, argc), pv, argc, "mv");
        /* Val.v is a live LLVMValueRef here (never heap-allocated by us):
         * free only the calloc'd carrier arrays, not the refs themselves. */
        free(vs);
        free(pt);
        free(pv);
        return val_make(type_list(type_prim(TY_FLOAT)), r);
    }

    /* now(): epoch seconds (SPEC §6.2, matching the interpreter's now() and
     * bridge_native's lume_bi_now). */
    if (strcmp(bname, "now") == 0) {
        if (argc != 0)
            ERRV(g, "line %zu: now() takes no arguments", n->line);
        LLVMValueRef r = LLVMBuildCall2(g->ab,
                                        LLVMFunctionType(g->i64, NULL, 0, 0),
                                        rt_decl(g, "lume_bi_now", g->i64, NULL, 0),
                                        NULL, 0, "now");
        return val_make(type_prim(TY_INT), r);
    }

    return (Val){ NULL, NULL };
}
