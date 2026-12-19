/* cgcall_d_random.inc — host queries and the seeded RNG
 *
 *  codegen_call.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_call.c, build/codegen_call.o 要重建 —— 见
 *  Makefile 的 CG_CALL_INCS。
 */

static Val cg_bi_random(CG *g, Node *n)
{
    /* 以下分支逐字取自原 cg_builtin 的 if 链; 各族名字不相交。 */
    const char *bname = n->as.call.callee->as.var.name;
    int argc = n->as.call.argc;

    /* now(): epoch seconds (SPEC §6.2, matching the interpreter's now()) —
     * no arguments, so the table path below (which requires argc >= 1)
     * cannot serve it. */
    if (strcmp(bname, "now") == 0) {
        if (argc != 0)
            ERRV(g, "line %zu: now() takes no arguments", n->line);
        return val_take(type_prim(TY_INT),
                        emit_instrf(g, type_prim(TY_INT),
                                    "call i64 @lume_bi_now()"));
    }
    /* argv(): the script's trailing CLI arguments as a string list. Also zero
     * arguments, so the table path — which requires argc >= 1 — cannot serve
     * it; the list the runtime hands back is stashed by lume_cli_init in the
     * generated entry point. */
    if (strcmp(bname, "argv") == 0) {
        if (argc != 0)
            ERRV(g, "line %zu: argv() takes no arguments", n->line);
        /* string[] (not list<any>): argv() carries strings, and the scan
         * table already says so. Typing it any made `let root = argv()[0]`
         * store a boxed slot into a local the checker had typed string, and
         * every later read of it printed "" (the index emitter only falls
         * back to lume_index_slot when the element type is any). */
        return val_take(type_list(type_prim(TY_STRING)),
                        emit_instrf(g, type_list(type_prim(TY_STRING)),
                                    "call i8* @lume_bi_argv()"));
    }
    /* env(name): a host environment variable as a string; unset or masked
     * (credential) names read as null — same promise as the interpreter's
     * native_env (builtins_fs.c), kept by lume_bi_env (bridge_native.c). */
    if (strcmp(bname, "env") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: env() takes exactly one argument", n->line);
        Val key = cg_expr(g, n->as.call.args[0]);
        if (!key.v) return (Val){ NULL, NULL, 0 };
        Val r = val_take(type_prim(TY_STRING),
                         emit_instrf(g, type_prim(TY_STRING),
                                     "call i8* @lume_bi_env(i8* %s)",
                                     key.v));
        free(key.v);
        return r;
    }
    /* vm_stats(): this process's VM/GC snapshot as a map (0 args). A map is
     * an opaque i8* here, and type_anon_struct() is exactly the type a map
     * literal gets (cgcall_d_collections.inc lume_map_new) — so m["pid"]
     * keeps lowering onto lume_map_get_* instead of the tagged-any slot
     * accessors, which would misread a LumeMap*. The compiled backends have
     * no GC, so the gc_* counters answer 0; pid/rss are real (rt.c
     * lume_bi_vm_stats, same platform sources as the interpreter). */
    if (strcmp(bname, "vm_stats") == 0) {
        if (argc != 0)
            ERRV(g, "line %zu: vm_stats() takes no arguments", n->line);
        return val_take(tc_vm_stats_type(),
                        emit_instrf(g, tc_vm_stats_type(),
                                    "call i8* @lume_bi_vm_stats()"));
    }
    /* Monte Carlo RNG (2026-10-24, rt.c lume_bi_*): rand() takes no
     * arguments; the others take numbers — an int passes straight through,
     * a float widens/truncates through lume_bi_float / lume_bi_ftoi (the
     * same conversions the interpreter applies to its double arguments). */
    if (strcmp(bname, "seed") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: seed() takes exactly one argument", n->line);
        Val s = cg_expr(g, n->as.call.args[0]);
        if (!s.v || !s.ty || (s.ty->kind != TY_INT && s.ty->kind != TY_FLOAT)) {
            free(s.v);
            ERRV(g, "line %zu: seed() needs a number", n->line);
        }
        if (s.ty->kind == TY_FLOAT) {
            char *si = emit_instrf(g, type_prim(TY_INT),
                                   "call i64 @lume_bi_ftoi(double %s)", s.v);
            free(s.v);
            s.v = si;
        }
        char *t = emit_instrf(g, type_prim(TY_INT),
                              "call i64 @lume_bi_seed(i64 %s)", s.v);
        free(s.v);
        return val_take(type_prim(TY_INT), t);
    }
    if (strcmp(bname, "rand") == 0) {
        if (argc != 0)
            ERRV(g, "line %zu: rand() takes no arguments", n->line);
        return val_take(type_prim(TY_FLOAT),
                        emit_instrf(g, type_prim(TY_FLOAT),
                                    "call double @lume_bi_rand()"));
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
            !b.v || !b.ty || (b.ty->kind != TY_INT && b.ty->kind != TY_FLOAT)) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: %s() needs two numbers", n->line, bname);
        }
        if (a.ty->kind == TY_INT) {
            char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                  "call double @lume_bi_float(i64 %s)", a.v);
            free(a.v);
            a.v = w;
        }
        if (b.ty->kind == TY_INT) {
            char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                  "call double @lume_bi_float(i64 %s)", b.v);
            free(b.v);
            b.v = w;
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
        char *t = emit_instrf(g, type_prim(TY_FLOAT),
                              "call double @%s(double %s, double %s)", fn, a.v, b.v);
        free(a.v); free(b.v);
        return val_take(type_prim(TY_FLOAT), t);
    }
    if (strcmp(bname, "rand_int") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: rand_int() takes (lo, hi)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !a.ty || (a.ty->kind != TY_INT && a.ty->kind != TY_FLOAT) ||
            !b.v || !b.ty || (b.ty->kind != TY_INT && b.ty->kind != TY_FLOAT)) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: rand_int() needs two numbers", n->line);
        }
        if (a.ty->kind == TY_FLOAT) {
            char *w = emit_instrf(g, type_prim(TY_INT),
                                  "call i64 @lume_bi_ftoi(double %s)", a.v);
            free(a.v);
            a.v = w;
        }
        if (b.ty->kind == TY_FLOAT) {
            char *w = emit_instrf(g, type_prim(TY_INT),
                                  "call i64 @lume_bi_ftoi(double %s)", b.v);
            free(b.v);
            b.v = w;
        }
        char *t = emit_instrf(g, type_prim(TY_INT),
                              "call i64 @lume_bi_rand_int(i64 %s, i64 %s)", a.v, b.v);
        free(a.v); free(b.v);
        return val_take(type_prim(TY_INT), t);
    }
    /* rand_binomial(n, p) (2026-10-27): mixed arity — n is an i64 count
     * (float truncates through lume_bi_ftoi), p a double probability (int
     * widens through lume_bi_float), matching the interpreter's casts.
     * rand_zipf / rand_negative_binomial / rand_erlang (2026-10-28) share
     * the same (i64, double) signature — n truncates, the shape/rate/
     * probability widens — erlang answering a double, the other three an
     * i64. */
    if (strcmp(bname, "rand_binomial") == 0 || strcmp(bname, "rand_zipf") == 0 ||
        strcmp(bname, "rand_negative_binomial") == 0 || strcmp(bname, "rand_erlang") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: %s() takes (n, p)", n->line, bname);
        Val a = cg_expr(g, n->as.call.args[0]);
        Val b = cg_expr(g, n->as.call.args[1]);
        if (!a.v || !a.ty || (a.ty->kind != TY_INT && a.ty->kind != TY_FLOAT) ||
            !b.v || !b.ty || (b.ty->kind != TY_INT && b.ty->kind != TY_FLOAT)) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: %s() needs (n, p)", n->line, bname);
        }
        if (a.ty->kind == TY_FLOAT) {
            char *w = emit_instrf(g, type_prim(TY_INT),
                                  "call i64 @lume_bi_ftoi(double %s)", a.v);
            free(a.v);
            a.v = w;
        }
        if (b.ty->kind == TY_INT) {
            char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                  "call double @lume_bi_float(i64 %s)", b.v);
            free(b.v);
            b.v = w;
        }
        const char *fn;
        Type *rt;
        if (strcmp(bname, "rand_binomial") == 0) { fn = "lume_bi_rand_binomial"; rt = type_prim(TY_INT); }
        else if (strcmp(bname, "rand_zipf") == 0) { fn = "lume_bi_rand_zipf"; rt = type_prim(TY_INT); }
        else if (strcmp(bname, "rand_negative_binomial") == 0) { fn = "lume_bi_rand_negative_binomial"; rt = type_prim(TY_INT); }
        else { fn = "lume_bi_rand_erlang"; rt = type_prim(TY_FLOAT); }
        char *t = emit_instrf(g, rt, "call %s @%s(i64 %s, double %s)",
                              rt->kind == TY_FLOAT ? "double" : "i64",
                              fn, a.v, b.v);
        free(a.v); free(b.v);
        return val_take(rt, t);
    }
    /* Distribution family (2026-10-25): rand_bool(p) / rand_exponential(rate)
     * / rand_poisson(lambda) take one number — an int widens through
     * lume_bi_float exactly as the interpreter treats its double argument;
     * shuffle(list) returns a fresh list (Fisher-Yates on the same PCG32
     * stream). */
    if (strcmp(bname, "rand_bool") == 0 || strcmp(bname, "rand_exponential") == 0 ||
        strcmp(bname, "rand_poisson") == 0 || strcmp(bname, "rand_chisq") == 0 ||
        strcmp(bname, "rand_student_t") == 0 || strcmp(bname, "rand_geometric") == 0 ||
        strcmp(bname, "rand_rayleigh") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: %s() takes one number", n->line, bname);
        Val p = cg_expr(g, n->as.call.args[0]);
        if (!p.v || !p.ty || (p.ty->kind != TY_INT && p.ty->kind != TY_FLOAT)) {
            free(p.v);
            ERRV(g, "line %zu: %s() needs a number", n->line, bname);
        }
        if (p.ty->kind == TY_INT) {
            char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                  "call double @lume_bi_float(i64 %s)", p.v);
            free(p.v);
            p.v = w;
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
        Type *rt = is_float ? type_prim(TY_FLOAT) : type_prim(TY_INT);
        const char *pty = is_float ? "double" : "i64";
        char *t = emit_instrf(g, rt, "call %s @%s(double %s)", pty, fn, p.v);
        free(p.v);
        return val_take(rt, t);
    }
    if (strcmp(bname, "shuffle") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: shuffle() takes one list", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: shuffle() needs a list", n->line);
        }
        char *t = emit_instrf(g, type_list(type_prim(TY_FLOAT)),
                              "call i8* @lume_bi_shuffle(i8* %s)", a.v);
        free(a.v);
        return val_take(type_list(type_prim(TY_FLOAT)), t);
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
            !b.v || !b.ty || b.ty->kind != TY_LIST) {
            free(a.v); free(b.v);
            ERRV(g, "line %zu: rand_multinomial() needs (n, list)", n->line);
        }
        if (a.ty->kind == TY_FLOAT) {
            char *w = emit_instrf(g, type_prim(TY_INT),
                                  "call i64 @lume_bi_ftoi(double %s)", a.v);
            free(a.v);
            a.v = w;
        }
        char *t = emit_instrf(g, type_list(type_prim(TY_INT)),
                              "call i8* @lume_bi_rand_multinomial(i64 %s, i8* %s)", a.v, b.v);
        free(a.v); free(b.v);
        return val_take(type_list(type_prim(TY_INT)), t);
    }
    /* Financial path simulators (2026-10-28): all-scalar inputs answering
     * a fresh float list — the sim_* family. The last argument is the step
     * count (float truncates through lume_bi_ftoi, like rand_int), every
     * other argument is a double (int widens through lume_bi_float). The
     * interpreter's native_* validate the same way. */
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
                for (int j = 0; j <= i; j++) free(vs[j].v);
                free(vs);
                ERRV(g, "line %zu: %s() needs numbers", n->line, bname);
            }
        }
        char *nv = vs[argc - 1].v;
        if (vs[argc - 1].ty->kind == TY_FLOAT) {
            char *w = emit_instrf(g, type_prim(TY_INT),
                                  "call i64 @lume_bi_ftoi(double %s)", nv);
            free(nv);
            nv = w;
        }
        const char *fn;
        if (strcmp(bname, "sim_gbm") == 0) fn = "lume_bi_sim_gbm";
        else if (strcmp(bname, "sim_bridge") == 0) fn = "lume_bi_sim_bridge";
        else if (strcmp(bname, "sim_ou") == 0) fn = "lume_bi_sim_ou";
        else fn = "lume_bi_sim_merton";
        char *buf = NULL;
        size_t bl = 0;
        for (int i = 0; i < argc - 1; i++) {
            char *a = vs[i].v;
            if (vs[i].ty->kind == TY_INT) {
                char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                      "call double @lume_bi_float(i64 %s)", a);
                free(a);
                a = w;
            }
            if (i == 0) {
                size_t need = snprintf(NULL, 0, "call i8* @%s(double %s", fn, a) + 1;
                buf = (char *)malloc(need);
                bl = (size_t)snprintf(buf, need, "call i8* @%s(double %s", fn, a);
            } else {
                size_t need = bl + snprintf(NULL, 0, ", double %s", a) + 1;
                buf = (char *)realloc(buf, need);
                bl += (size_t)snprintf(buf + bl, need - bl, ", double %s", a);
            }
            free(a);
        }
        size_t need = bl + snprintf(NULL, 0, ", i64 %s)", nv) + 1;
        buf = (char *)realloc(buf, need);
        snprintf(buf + bl, need - bl, ", i64 %s)", nv);
        free(nv);
        free(vs);
        char *t = emit_instrf(g, type_list(type_prim(TY_FLOAT)), "%s", buf);
        free(buf);
        return val_take(type_list(type_prim(TY_FLOAT)), t);
    }
    /* sim_portfolio(paths, weights) (2026-11-01): two list arguments — a
     * list of equal-length price paths and one finite weight per path —
     * answering the portfolio-return series as a fresh float list. */
    if (strcmp(bname, "sim_portfolio") == 0) {
        if (argc != 2)
            ERRV(g, "line %zu: sim_portfolio() takes (paths, weights)", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: sim_portfolio() needs a list of paths", n->line);
        }
        Val w = cg_expr(g, n->as.call.args[1]);
        if (!w.v || !w.ty || w.ty->kind != TY_LIST) {
            free(a.v); free(w.v);
            ERRV(g, "line %zu: sim_portfolio() needs a list of weights", n->line);
        }
        char *t = emit_instrf(g, type_list(type_prim(TY_FLOAT)),
                              "call i8* @lume_bi_sim_portfolio(i8* %s, i8* %s)",
                              a.v, w.v);
        free(a.v); free(w.v);
        return val_take(type_list(type_prim(TY_FLOAT)), t);
    }
    /* rand_dirichlet(alphas) (2026-10-30): a fresh normalized probability
     * vector from iid Gamma(alpha_i, 1) samples; one list argument. */
    if (strcmp(bname, "rand_dirichlet") == 0) {
        if (argc != 1)
            ERRV(g, "line %zu: rand_dirichlet() takes one list", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v || !a.ty || a.ty->kind != TY_LIST) {
            free(a.v);
            ERRV(g, "line %zu: rand_dirichlet() needs a list", n->line);
        }
        char *t = emit_instrf(g, type_list(type_prim(TY_FLOAT)),
                              "call i8* @lume_bi_rand_dirichlet(i8* %s)", a.v);
        free(a.v);
        return val_take(type_list(type_prim(TY_FLOAT)), t);
    }
    /* Multivariate / copula samplers (2026-10-30): all-scalar inputs
     * answering a fresh float list. rand_binormal(mu1, mu2, sd1, sd2, rho,
     * n) takes six arguments, rand_gauss_copula(rho, n) two and
     * rand_t_copula(rho, df, n) three. The last argument is the sample
     * count (float truncates through lume_bi_ftoi), every other argument a
     * double (int widens through lume_bi_float). */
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
                for (int j = 0; j <= i; j++) free(vs[j].v);
                free(vs);
                ERRV(g, "line %zu: %s() needs numbers", n->line, bname);
            }
        }
        char *nv = vs[argc - 1].v;
        if (vs[argc - 1].ty->kind == TY_FLOAT) {
            char *w = emit_instrf(g, type_prim(TY_INT),
                                  "call i64 @lume_bi_ftoi(double %s)", nv);
            free(nv);
            nv = w;
        }
        const char *fn;
        if (strcmp(bname, "rand_binormal") == 0) fn = "lume_bi_rand_binormal";
        else if (strcmp(bname, "rand_gauss_copula") == 0) fn = "lume_bi_rand_gauss_copula";
        else fn = "lume_bi_rand_t_copula";
        char *buf = NULL;
        size_t bl = 0;
        for (int i = 0; i < argc - 1; i++) {
            char *a = vs[i].v;
            if (vs[i].ty->kind == TY_INT) {
                char *w = emit_instrf(g, type_prim(TY_FLOAT),
                                      "call double @lume_bi_float(i64 %s)", a);
                free(a);
                a = w;
            }
            if (i == 0) {
                size_t need = snprintf(NULL, 0, "call i8* @%s(double %s", fn, a) + 1;
                buf = (char *)malloc(need);
                bl = (size_t)snprintf(buf, need, "call i8* @%s(double %s", fn, a);
            } else {
                size_t need = bl + snprintf(NULL, 0, ", double %s", a) + 1;
                buf = (char *)realloc(buf, need);
                bl += (size_t)snprintf(buf + bl, need - bl, ", double %s", a);
            }
            free(a);
        }
        size_t need = bl + snprintf(NULL, 0, ", i64 %s)", nv) + 1;
        buf = (char *)realloc(buf, need);
        snprintf(buf + bl, need - bl, ", i64 %s)", nv);
        free(nv);
        free(vs);
        char *t = emit_instrf(g, type_list(type_prim(TY_FLOAT)), "%s", buf);
        free(buf);
        return val_take(type_list(type_prim(TY_FLOAT)), t);
    }

    return (Val){ NULL, NULL, 0 };
}
