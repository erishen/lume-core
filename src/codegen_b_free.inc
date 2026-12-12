/* Everything the emit loop owns. Both exits of codegen_emit_ir() run this.
 *
 * The vector shells were freed by hand before; what was easy to miss is that
 * each Sig and SDef owns an xstrdup'd copy of its name — sig_push() and
 * sdef_push() copy the identifier out of the AST, and the AST is the loader's
 * to free, so these copies are the only reference to that string.
 *
 * `ir` is deliberately not touched: the caller takes ir.data and this function
 * returns it. `locals` is not touched either — asgs_free() hands the table
 * back to the enclosing scope (see cg_function). */

static void cg_free(CG *cg)
{
    for (int i = 0; i < cg->sigs.n; i++)
        free(cg->sigs.v[i].name);
    for (int i = 0; i < cg->structs.n; i++)
        free(cg->structs.v[i].name);
    free(cg->sigs.v);
    free(cg->structs.v);
    free(cg->gs.data);
    asgs_free(&cg->gvars);
    /* Route handlers are buffered until every function has closed (see
     * codegen_emit_ir), and codegen_emit_ir frees them once it has appended
     * them to the module. Releasing them here as well is what makes the
     * empty case safe: a program with no route handler never enters that
     * `if`, so the append-and-free never runs, and the buffer leaked on every
     * single compile -- 256 bytes that LeakSanitizer reported as
     * `Direct leak ... irbuf_init src/irbuf.c:14 <- codegen_emit_ir`, and
     * which failed `make asan` on Linux. Members freed twice are not a
     * concern: irbuf_free zeroes the buffer it frees, and the memset below
     * covers the rest. */
    irbuf_free(&cg->handlers);
    free(cg->brk);
    free(cg->cnt);
    /* while-shadow scope marks (N_WHILE scan, codegen_scan.c): first while
     * xreallocs 16 ints (64 B) and nothing after it owned the array — LSan
     * reported it as a Direct leak on every program with a while loop
     * (tests/native-consistency.lume, which has one, vs native-fact, which
     * has none). The llvm emitter's copy shares the fix. */
    free(cg->wh_saved);
    memset(&cg->sigs, 0, sizeof cg->sigs);
    memset(&cg->structs, 0, sizeof cg->structs);
    memset(&cg->gs, 0, sizeof cg->gs);
    memset(&cg->handlers, 0, sizeof cg->handlers);
    cg->brk = cg->cnt = NULL;
    cg->nbrk = cg->ncnt = cg->cbrk = cg->ccnt = 0;
    cg->wh_saved = NULL; cg->wh_cap = cg->wh_idx = 0;
}

