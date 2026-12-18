char *codegen_emit_ir(const char *mod_name, Node *prog, char *err, size_t err_size)
{
    if (err && err_size) err[0] = '\0';
    if (!prog || prog->type != N_PROGRAM) return NULL;

    CG cg;
    memset(&cg, 0, sizeof cg);

    IrBuf ir;
    irbuf_init(&ir);
    cg.ir = &ir;
    /* Declared here, not next to their allocation, because the failure path
     * below has to free them: ERR() inside the emit loops returns from this
     * function immediately (see the `fail:` label). */
    Node **fns = NULL;
    Node **tops = NULL;
    Node *top_fn = NULL;
    irbuf_init(&cg.gs);
    irbuf_init(&cg.handlers);

    Node **top  = prog->as.program.stmts;
    int    ntop = prog->as.program.count;

    /* Local functions first: stamp cnames and rewrite call sites before any
     * signature table is built (idempotent — the checker already ran this;
     * this is the guard for paths that compile without checking). */
    if (!lume_resolve_localfns(prog, 0, err, err_size)) {
        cg_free(&cg);
        irbuf_free(&ir);   /* the module text, if any */
        return NULL;
    }

    /* ---- pass 1: signatures and structs, so calls can be resolved in any order ---- */
    /* Local functions ride the same table under their cname (stamped and
     * call-rewritten by lume_resolve_localfns above), so a call inside the
     * enclosing function resolves and the emit loop below defines them. */
    {
        int nfn = lume_collect_funcs(prog, NULL, 0);
        Node **allfns = nfn > 0 ? xmalloc(sizeof(Node *) * (size_t)nfn) : NULL;
        if (nfn > 0) lume_collect_funcs(prog, allfns, nfn);
        for (int i = 0; i < nfn; i++) {
            Node *n = allfns[i];
            const char *fname = n->as.func.cname ? n->as.func.cname
                                                 : n->as.func.name;
            sig_push(&cg.sigs, fname, n->as.func.ret,
                     n->as.func.param_types, n->as.func.arity);
            /* The body and the parameter names are what let the pass below
             * infer an unannotated return type, and match arguments to the
             * parameters whose type is still unknown. */
            cg.sigs.v[cg.sigs.n - 1].body   = n->as.func.body;
            cg.sigs.v[cg.sigs.n - 1].pnames = n->as.func.names;
            cg.sigs.v[cg.sigs.n - 1].node   = n;
            cg.sigs.v[cg.sigs.n - 1].required = n->as.func.required;
            cg.sigs.v[cg.sigs.n - 1].defaults = n->as.func.defaults;
        }
        free(allfns);
    }
    for (int i = 0; i < ntop; i++) {
        Node *n = top[i];
        if (n->type == N_TYPE_DECL)
            sdef_push(&cg.structs, n->as.type_decl.name, n->as.type_decl.field_names,
                      n->as.type_decl.field_types, n->as.type_decl.count);
        /* An enum has no runtime presence of its own: every variant value is
         * built at its construction site (a tagged map), the constructor
         * rewrite happened in the parser, and the type rules live in the
         * checker. Nothing to emit, nothing to skip silently. */
        else if (n->type == N_ENUM_DECL)
            continue;
    }

    /* ---- pass 1.5: infer the parameters and return types the source left out ----
     * Idempotent, and shared with the libLLVM backend (the driver runs the same
     * pass before it picks an emitter), so both see one signature per name. */
    codegen_infer_signatures(prog, cg.err, sizeof cg.err);
    if (cg.err[0]) {
        if (err && err_size) snprintf(err, err_size, "%s", cg.err);
        cg_free(&cg);
        irbuf_free(&ir);   /* the module text, if any */
        return NULL;
    }
    /* The pass rewrote the AST; this table still holds the copies pass 1 took
     * while every one of those slots was NULL, so a call would resolve a
     * return type the function no longer has. */
    for (int i = 0; i < cg.sigs.n; i++) {
        Sig *s = &cg.sigs.v[i];
        if (!s->node) continue;
        s->ret    = s->node->as.func.ret;
        s->params = s->node->as.func.param_types;
    }

    /* ---- pass 1.7: lift the top-level bindings into module globals ----
     *
     * A function body may read a top-level `let` (the interpreter resolves it
     * through the global env at call time), but the emitter compiles each
     * function in isolation, so the name has to resolve to storage that every
     * define can reach: one `@lv_<name>` global per top-level binding. The
     * pre-scan walks the top-level statements once — the same scan_stmt a
     * function body gets — and every top-level `let` / for-in variable is
     * registered twice: into `gvars` (the cross-function table, @lv_ slot)
     * and into what will become L_top's own locals table, so L_top's stores
     * land in the very same global a function reads. A top-level mutation
     * made after a function is defined is therefore visible when the function
     * runs, exactly as in the interpreter. The scanned table is handed to
     * cg_def through preset_locals further down, so L_top is never scanned
     * twice. */
    int nfns = 0, ntops = 0;
    /* Every function gets a define: top-level ones and hoisted locals alike.
     * The collector returns the full count first so one allocation fits. */
    nfns = lume_collect_funcs(prog, NULL, 0);
    fns = nfns > 0 ? xmalloc(sizeof(Node *) * (size_t)nfns) : NULL;
    if (nfns > 0) lume_collect_funcs(prog, fns, nfns);
    tops = ntop > 0 ? xmalloc(sizeof(Node *) * ntop) : NULL;
    /* Does the top level actually call `main`? Only then is `main` a thing the
     * process can take its status from — a `main` nobody runs is an ordinary
     * function and the status stays 0. */
    int tops_main = 0;
    for (int i = 0; i < ntop; i++) {
        Node *n = top[i];
        if (n->type == N_FUNC_DECL)      continue;    /* collected above */
        else if (n->type == N_TYPE_DECL) continue;   /* already emitted */
        else if (n->type == N_ENUM_DECL) continue;   /* no runtime presence */
        else if (n->type == N_IMPORT)    continue;   /* resolved by the loader */
        else {
            tops[ntops++] = n;
            if (n->type == N_EXPR_STMT && n->as.expr_stmt.expr &&
                n->as.expr_stmt.expr->type == N_CALL &&
                n->as.expr_stmt.expr->as.call.callee &&
                n->as.expr_stmt.expr->as.call.callee->type == N_VAR &&
                strcmp(n->as.expr_stmt.expr->as.call.callee->as.var.name,
                       "main") == 0)
                tops_main = 1;
        }
    }

    Asgs top_locals;
    memset(&top_locals, 0, sizeof top_locals);
    if (ntops > 0) {
        Node body;
        memset(&body, 0, sizeof body);
        body.type = N_BLOCK;
        body.as.block.stmts = tops;
        body.as.block.count = ntops;

        cg.scanning_top = 1;
        scan_block(&cg, &body);      /* fills cg.locals AND cg.gvars */
        cg.scanning_top = 0;
        top_locals = cg.locals;      /* steal the scanned table */
        memset(&cg.locals, 0, sizeof cg.locals);
    }

    /* ---- header ---- */
    EMIT(&cg, "; ModuleID = \"%s\"\n", mod_name ? mod_name : "lume");
    EMIT(&cg, "; generated by lume (native backend: Lume -> LLVM IR text)\n");
    EMIT(&cg, "\n");
    /* Without a target triple LLVM assumes a generic target and lowers with the
     * wrong ABI, so even `printf("%ld", 42)` prints garbage. The triple comes
     * from the host toolchain at build time (see TARGET_TRIPLE in the Makefile).
     * The datalayout is intentionally omitted: LLVM infers it from the triple. */
#ifdef TARGET_TRIPLE
    EMIT(&cg, "target triple = \"%s\"\n", TARGET_TRIPLE);
#endif
    EMIT(&cg, "\n");
    /* Non-variadic runtime helpers — see src/rt.c for why printf is avoided. */
    EMIT(&cg, "declare i64 @lume_print_i64(i64)\n");
    EMIT(&cg, "declare i64 @lume_print_double(double)\n");
    EMIT(&cg, "declare i64 @lume_print_bool(i64)\n");
    EMIT(&cg, "declare i64 @lume_print_str(i8*)\n");
    EMIT(&cg, "declare i64 @lume_print_null()\n");
    EMIT(&cg, "declare i64 @lume_print_space()\n");
    EMIT(&cg, "declare i64 @lume_print_nl()\n");
    EMIT(&cg, "declare i64 @lume_print_slot(i8*)\n");
    emit_builtin_declares(&cg);

    for (int i = 0; i < cg.structs.n; i++) {
        SDef *sd = &cg.structs.v[i];
        EMIT(&cg, "%%%s = type {", sd->name);
        for (int j = 0; j < sd->count; j++) {
            const char *ft = sd->types[j] ? llvm_type_of(sd->types[j]) : NULL;
            if (!ft) {
                ERR_SET(&cg, "field '%s' of struct '%s' has no codegen type",
                        sd->names[j], sd->name);
                goto fail;
            }
            /* Aggregate field lists are comma-separated: `type { i64, i64 }`. */
            EMIT(&cg, "%s%s", j ? ", " : "", ft);
        }
        EMIT(&cg, " }\n");
    }
    EMIT(&cg, "\n");

    /* ---- module globals: one @lv_ slot per top-level binding (SPEC 8.1 #10)
     * All of them zero-start; L_top stores the real initializer in source
     * order before any use can run (the typechecker rejects a use of a name
     * before its declaration, and a function is only ever *called* from
     * statements that follow its initialization). A named struct is stored
     * directly in the global — the same by-address model its locals use; a
     * runtime map is a heap pointer, so its global is the i8* itself, which
     * is also what llvm_type_of spells for it. */
    for (int i = 0; i < cg.gvars.n; i++) {
        Asg *gv = &cg.gvars.v[i];
        const char *lt = llvm_type_of(gv->ty);
        if (!lt) {
            ERR_SET(&cg, "line %zu: top-level variable '%s' has no codegen type",
                    gv->line, gv->name);
            goto fail;
        }
        EMIT(&cg, "%s = global %s zeroinitializer\n", gv->slot, lt);
    }
    if (cg.gvars.n)
        EMIT(&cg, "\n");

    /* ---- pass 2: one LLVM function per Lume function ----
     *
     * Top-level statements (a `let`, a bare `print`, ...) live outside every
     * function, but lume runs them in source order, so they are collected
     * here and emitted as one synthetic `L_top` body through exactly the same
     * path a real function takes. Without this they would silently vanish and
     * the link would fail on a missing `_main` — an error that points at the
     * linker instead of the construct actually unsupported. The collection
     * itself happened in pass 1.7 above (the pre-scan needs the same split);
     * what is left here is emission. */

    for (int i = 0; i < nfns; i++) cg_function(&cg, fns[i]);

    /* A synthetic function node: only the fields cg_function reads matter. */
    if (ntops > 0) {
        Node body;
        memset(&body, 0, sizeof body);
        body.type = N_BLOCK;
        body.as.block.stmts = tops;
        body.as.block.count = ntops;

        top_fn = xmalloc(sizeof(Node));
        memset(top_fn, 0, sizeof(Node));
        top_fn->type = N_FUNC_DECL;
        top_fn->line = top[0] ? top[0]->line : 0;
        top_fn->as.func.name = "top";   /* cg_function prefixes it with L_ */
        top_fn->as.func.body = &body;
        /* `main()` is the program's status in the interpreter too, so it is
         * the interpreter that decides here: the value is read back by the
         * fallback terminator in cg_function, which is why this is set before
         * the body runs and cleared right after. */
        if (tops_main) {
            top_fn->as.func.ret = type_prim(TY_INT);
            cg.capture_main = 1;
        }
        /* The table pass 1.7 scanned IS L_top's locals: the entries carry the
         * @lv_ slots, so every store the top level makes lands in the same
         * global a function body reads. cg_def reuses it instead of scanning
         * the body a second time. */
        cg.preset_locals = &top_locals;
        cg.scanning_top = 1;
        cg_function(&cg, top_fn);
        cg.scanning_top = 0;
        cg.preset_locals = NULL;
        asgs_free(&top_locals);
        cg.capture_main = 0;
        cg.exit_tmp[0] = '\0';
    }
    /* Route handlers were buffered (they cannot be defined inside L_top);
     * now that every function has closed, append them to the module. */
    if (cg.handlers.len) {
        irbuf_puts(&ir, cg.handlers.data);
        irbuf_free(&cg.handlers);
    }
    /* Closures: every lambda the signature pass named gets its own define.
     * They are emitted here, at module scope after the named functions, so
     * nothing inside them can sit inside another body — a `define` is only
     * legal at the top level of a module. */
    {
        Node **clos = NULL;
        int nclos = 0, capc = 0;
        collect_lambdas(prog, &clos, &nclos, &capc);
        for (int i = 0; i < nclos; i++) cg_closure(&cg, clos[i]);
        free(clos);
    }
    /* top_fn borrows `tops` as its body, so it goes out with the array; its
     * name is the literal "top" rather than a copy, and `body` is a stack
     * frame, so there is nothing else here to release. The node itself outlives
     * this loop: the entry point below reads it to decide whether the program
     * had top-level statements to run. */
    free(fns);
    free(tops);
    fns = NULL;   /* the failure path below frees both as well */
    tops = NULL;

    /* Anything that failed above leaves a truncated module behind, so refuse
     * to hand out IR the caller would happily write to disk — the driver then
     * reports the real cause instead of a syntax error from clang. */
    if (cg.err[0])
        goto fail;   /* the message is already in cg.err */

    /* String globals are flushed *here*, not before pass 2: printing code is
     * emitted inside function bodies, so constants created during pass 2 would
     * otherwise land after the flush. Anywhere at module scope is legal IR.
     * irbuf_puts, not EMIT — the text holds `%` (format strings) verbatim. */
    if (cg.gs.data)
        irbuf_puts(&ir, cg.gs.data);
    if (cg.gs.len)
        EMIT(&cg, "\n");

    /* ---- entry point: wrap the program's top level as the C entry ----
     * L_top (the module's own statements) is all the entry runs. `main` is an
     * ordinary function here, exactly as it is in the interpreter: the entry
     * used to call L_main as well, which ran it a second time whenever the
     * top level called it too, and never ran it when the interpreter would
     * have (the interpreter only ever executes top-level statements). A
     * program that wants main() to run calls it from the top level, in source
     * order, like anything else.
     *
     * And L_top — not the entry — is what carries the status: the interpreter
     * reads main()'s value off the same top-level call, so forwarding it from
     * here keeps the two paths reporting the same exit code. */
    EMIT(&cg, "\n; --- C entry point ---\n");
    /* argv() support: the entry receives the process arguments and stashes
     * them (lume_cli_init in src/rt.c) before any top-level statement runs. */
    EMIT(&cg, "declare void @lume_cli_init(i32, i8**)\n");
    EMIT(&cg, "define i32 @main(i32 %%argc, i8** %%argv) {\nentry:\n");
    EMIT(&cg, "  call void @lume_cli_init(i32 %%argc, i8** %%argv)\n");
    if (top_fn) {
        if (tops_main) {
            /* L_top carries an i64, like every other lume int: the status is
             * the low eight bits of it, which is what a process reports. */
            EMIT(&cg, "  %%r = call i64 @L_top()\n");
            EMIT(&cg, "  %%t = trunc i64 %%r to i32\n");
            EMIT(&cg, "  ret i32 %%t\n");
        } else
            EMIT(&cg, "  call void @L_top()\n");
    }
    if (!top_fn || !tops_main) EMIT(&cg, "  ret i32 0\n");
    EMIT(&cg, "}\n");

    /* Only now is top_fn done being read — the entry above is the last field
     * of it any code touches. Releasing it here rather than with `fns`/`tops`
     * is what keeps the emission order the entry point depends on intact. */
    free(top_fn);
    top_fn = NULL;

    /* ---- cleanup ---- */
    cg_free(&cg);

    return ir.data;

fail:
    /* One exit for every refusal in this function. ERR() is a bare
     * `return NULL` (see codegen_internal.h), so the two emit loops above
     * spell `ERR_SET(...); goto fail;` instead: returning in place stranded
     * the module buffer, the globals table and the two node arrays. The fuzzer
     * found it as one 16 KB `Direct leak ... irbuf_reserve ...
     * emit_builtin_declares` for a program that refused on `! len(x)` as the
     * second argument of range() (artifact leak-1a67f0c, tests/fuzz-bad/).
     *
     * The message matters as much as the leak: without the copy into `err`
     * this path reported the useless "code generation failed". */
    if (err && err_size) snprintf(err, err_size, "%s", cg.err);
    free(top_fn);
    free(fns);
    free(tops);
    asgs_free(&top_locals);   /* the scanned top-level table, if we got that far */
    cg_free(&cg);
    irbuf_free(&ir);   /* the module text, if any */
    return NULL;
}

