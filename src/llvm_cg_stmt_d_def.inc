/* A refusal inside cg_def must still release what this function owns: `pts`
 * (the LLVMFunctionType input type array) and, once allocated, `pv` (the
 * LLVMGetParams output array). LLVMFunctionType and LLVMBuildStore only read
 * them and the IR keeps its own references, so nothing about the function
 * definition survives the scratch arrays. A plain ERRX returned straight out
 * and leaked both — the libLLVM fuzz leg caught 8 bytes per refused function
 * on a parameter whose type the checker never inferred, which is a normal
 * refusal (the CLI reports "has no known type"), not a crash. Jumping to
 * def_fail runs the same teardown the success path uses, so a refusal also
 * leaves g->locals, g->fn and the break/continue stacks pointing where the
 * caller expects. */
#define ERRX_DEF(...)                                                          \
    do {                                                                       \
        if (g->err[0] == '\0')                                                \
            snprintf(g->err, sizeof g->err, __VA_ARGS__);                      \
        goto def_fail;                                                         \
    } while (0)

static void cg_def(CG *g, const char *sym, char **names, Type **params,
                   int arity, Type *ret, Node *body, int has_cap,
                   Node *capfn, size_t line)
{
    int np = arity + (has_cap ? 1 : 0);
    LLVMTypeRef *pts = NULL;
    if (np > 0) {
        pts = (LLVMTypeRef *)xmalloc(sizeof(LLVMTypeRef) * (size_t)np);
        if (has_cap) pts[0] = g->i8ptr;
        for (int i = 0; i < arity; i++) {
            pts[i + (has_cap ? 1 : 0)] = params ? ptr_of(g, params[i]) : NULL;
            if (!pts[i + (has_cap ? 1 : 0)]) {
                /* def_fail would tear down a locals table this call has not
                 * built yet, so the scratch array goes here. */
                free(pts);
                ERRX(g, "line %zu: parameter '%s' has no codegen type",
                     line, names ? names[i] : "?");
            }
        }
    }

    LLVMTypeRef rty = ty_of(g, ret);
    LLVMTypeRef fty = LLVMFunctionType(rty ? rty : g->void_ty,
                                       np > 0 ? pts : NULL, (unsigned)np, 0);

    /* LLVMAddFunction always creates and then *uniques* the name (L_g.1, ...)
     * — the get-or-insert semantics live in the C++ helper a call goes
     * through, not in this API. A forward call (or the boxing call a lambda
     * literal emits) already declared this symbol, so it is reused instead;
     * otherwise the body would land on a copy. */
    LLVMValueRef prev = LLVMGetNamedFunction(g->mod, sym);
    g->fn = prev ? prev : LLVMAddFunction(g->mod, sym, fty);

    /* Locals move aside: a variable of the caller must not be visible here.
     * The loop-label stacks too: a `break` inside this body can never target
     * a loop outside it, and with the stacks cleared the emitter reports
     * "'break' outside a loop" instead of branching into another function.
     * L_top is the one body that arrives with its locals already scanned
     * (the driver's pre-scan, which lifted the top-level bindings into
     * module globals) — reuse that table instead of scanning a second time. */
    Asgs saved = g->locals;
    int preset = g->scanning_top && g->preset_locals;
    if (preset)
        g->locals = *g->preset_locals;
    else
        memset(&g->locals, 0, sizeof g->locals);
    /* While-statement scope marks pair up per function: the scan below
     * pushes saved entries from the current global while-count on; reset
     * the emit counter to the same base so this function's cg_while reads
     * its own entries (L_top's pre-scan happened in the driver, so its
     * base is whatever the pre-scan advanced the counter to). Preset mode
     * (L_top) is special: pass 1.7 recorded L_top's while marks from
     * counter 0, while every named function re-uses the post-pre-scan
     * counter as its own base — so preset mode must read from 0 or it
     * picks up the last emitted function's marks and truncates the locals
     * table to a foreign size (reading uninitialized Asg entries). */
    int wh_base = g->wh_idx;
    if (preset) wh_base = 0;
    LLVMBasicBlockRef *saved_brk = g->brk; int snbrk = g->nbrk, scbrk = g->cbrk;
    LLVMBasicBlockRef *saved_cnt = g->cnt; int sncnt = g->ncnt, sccnt = g->ccnt;
    g->brk = g->cnt = NULL; g->nbrk = g->ncnt = g->cbrk = g->ccnt = 0;
    Type *saved_ret = g->cur_ret;
    g->cur_ret = ret;

    /* Parameters first, so their slots exist before the body is scanned. A
     * struct parameter is *already* a pointer, so it keeps the parameter value
     * as its slot. With a capture context the closure's own parameters start
     * at LLVM param index 1. */
    LLVMValueRef *pv = NULL;
    if (np > 0) {
        pv = (LLVMValueRef *)xmalloc(sizeof(LLVMValueRef) * (size_t)np);
        /* LLVMGetParams fills one entry per function parameter, the capture
         * context first when has_cap — so the readback below indexes
         * pv[i + 1] for a closure's own parameters. */
        LLVMGetParams(g->fn, pv);
        for (int i = 0; i < arity; i++) {
            /* Both struct kinds arrive as a pointer argument and keep it as
             * their slot: a *named* struct's slot is its address (that is
             * what a callee dereferences), while an *anonymous* struct / list
             * / enum / result / func (all i8* at the ABI level) is ALREADY
             * the value — the same rule llvm_ptr_type_of applies to the
             * signature. Storing the latter into an alloca and loading it
             * back works, but marking it here keeps the read path identical
             * to the text backend's `%pN` arm and avoids the extra
             * indirection that caused P12's crash on the text leg. */
            int ptrlike = ptr_like_param(params[i]);
            /* A *named* struct keeps the original rule too: its slot is the
             * incoming pointer, which a callee dereferences for its fields. */
            int is_struct = params[i] && params[i]->kind == TY_STRUCT;
            asg_push(&g->locals, names[i], params[i],
                     (is_struct || ptrlike) ? pv[i + (has_cap ? 1 : 0)] : NULL,
                     0);
            /* Only the opaque-pointer kinds get the "slot IS the value" flag;
             * a named struct's slot is an address and must stay loadable for
             * field access, which struct_addr/aggregate paths rely on. */
            if (ptrlike)
                g->locals.v[g->locals.n - 1].param = 1;
        }
    }

    /* Phase-2 captures (mirrors codegen_stmt.c): each captured name gets a
     * binding whose slot is a typed pointer into the closure's capture
     * array, materialized in the entry block below. Registering them
     * before scan_block keeps the body scan from re-declaring a free
     * variable as a fresh local. */
    int ncap = capfn ? capfn->as.funclit.cap_count : 0;
    for (int i = 0; i < ncap; i++)
        asg_push_cap(&g->locals, capfn->as.funclit.cap_names[i],
                     capfn->as.funclit.cap_types[i], NULL, 0);

    if (!preset) scan_block(g, body);
    g->wh_idx = wh_base;   /* emit reads this function's saved entries */

    /* Entry: one alloca per local, then seed the non-struct parameters. */
    LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "entry");
    g->cur = entry;
    LLVMPositionBuilderAtEnd(g->ab, entry);

    for (int i = 0; i < g->locals.n; i++) {
        Asg *a = &g->locals.v[i];
        if (a->slot) continue;   /* a struct / opaque-pointer parameter */
        if (a->cap) continue;  /* a capture: the slot is the capture-array
                                * pointer materialized below, no stack cell
                                * — the %cap-prefix skip of the text alloca
                                * pass */
        /* A local whose type the frontend could not infer has no IR type to
         * allocate, and NULL is not something libLLVM survives: this used to
         * SIGSEGV the compiler on `for (x in [])`, where the loop variable is
         * registered with an element type there is none to find. Reporting it
         * is the whole point — llvm_codegen_module turns g->err into a clean
         * exit 1 at the failure cleanup below, which is what --compile-text
         * already did for the same input. */
        if (!ty_of(g, a->ty))
            ERRX_DEF("line %zu: variable '%s' has no codegen type "
                    "(its type could not be inferred, e.g. an empty list)",
                 line, a->name);
        a->slot = LLVMBuildAlloca(g->ab, ty_of(g, a->ty), "lv");
    }

    /* Seed the globals-shadowing locals the scan's N_ASSIGN arm registered:
     * the interpreter's env lookup hands a body the top-level name's current
     * value, so an unseeded alloca first-reads stack garbage (mirrors
     * codegen_stmt.c). Named structs are reference-shaped at their global
     * and stay skipped. */
    for (int i = 0; i < g->locals.n; i++) {
        Asg *a = &g->locals.v[i];
        if (!a->shadow || a->cap) continue;
        if (a->ty && a->ty->kind == TY_STRUCT && a->ty->name) continue;
        Asg *gv = gvar_find(&g->gvars, a->name);
        if (!gv || !gv->slot || !a->slot) continue;
        LLVMValueRef cur = LLVMBuildLoad2(g->ab, ty_of(g, a->ty), gv->slot, "gvseed");
        if (!cur) continue;
        LLVMBuildStore(g->ab, cur, a->slot);
    }

    /* Capture slots: the i8* context parameter points at the creation
     * site's array of slot addresses (cg_funclit builds it). A
     * captured binding enters the alloca pass with slot NULL and cap 1,
     * so here its entry is loaded and bitcast to the typed pointer the
     * body's loads/stores use directly — the text backend's
     * bitcast-gep-load-%cap<i> chain, resolved once per name. */
    if (ncap > 0 && has_cap) {
        LLVMValueRef capp = LLVMBuildBitCast(g->ab, pv[0],
                                             LLVMPointerType(g->i8ptr, 0), "capv");
        for (int i = 0; i < g->locals.n; i++) {
            Asg *a = &g->locals.v[i];
            if (!a->cap || a->slot) continue;
            size_t idx = 0;
            int found = 0;
            for (int j = 0; j < ncap; j++)
                if (strcmp(capfn->as.funclit.cap_names[j], a->name) == 0
                    && capfn->as.funclit.cap_types[j] == a->ty) {
                    idx = (size_t)j; found = 1; break;
                }
            if (!found)
                ERRX_DEF("line %zu: internal: captured '%s' missing from the "
                        "signature pass list", line, a->name);
            LLVMValueRef idxv = LLVMConstInt(g->i64, idx, 0);
            LLVMValueRef el = LLVMBuildGEP2(g->ab, g->i8ptr, capp,
                                            &idxv, 1, "cape");
            if (!el)
                ERRX_DEF("line %zu: cannot address captured '%s'", line, a->name);
            LLVMValueRef raw = LLVMBuildLoad2(g->ab, g->i8ptr, el, "capl");
            if (!raw)
                ERRX_DEF("line %zu: cannot load captured '%s'", line, a->name);
            LLVMTypeRef vt = ptr_of(g, a->ty);
            LLVMTypeRef pt = vt ? LLVMPointerType(vt, 0) : NULL;
            if (!pt)
                ERRX_DEF("line %zu: captured variable '%s' has no codegen type",
                     line, a->name);
            LLVMValueRef tp = LLVMBuildBitCast(g->ab, raw, pt, "cap");
            if (!tp)
                ERRX_DEF("line %zu: cannot capture '%s'", line, a->name);
            a->slot = tp;
        }
    }
    if (pv) {
        for (int i = 0; i < arity; i++) {
            /* Struct and opaque-pointer parameters already carry their value
             * in the slot (ptr_like_param arm above): nothing to seed. */
            if (params[i] && params[i]->kind == TY_STRUCT) continue;
            if (ptr_like_param(params[i])) continue;
            LLVMBuildStore(g->ab, pv[i + (has_cap ? 1 : 0)],
                           asg_find(&g->locals, names[i], 0)->slot);
        }
    }

    if (body) cg_block(g, body);

    /* Close the function: any block the body left open still needs exactly one
     * terminator. A struct return has no zeroinitialiser to hand back — such a
     * body is expected to have returned already. */
    if (!DONE(g->cur)) {
        /* The synthetic top body carries whatever main() gave back, not a
         * zero: translating the interpreter's exit code is the whole point. */
        if (g->exit_val)                       LLVMBuildRet(g->ab, g->exit_val);
        else if (!rty || rty == g->void_ty)    LLVMBuildRetVoid(g->ab);
        else                                   LLVMBuildRet(g->ab, LLVMConstNull(rty));
    }

def_fail:
    if (preset) {
        /* The pre-scanned table stays owned by the driver and the copy here is
         * shallow, so the driver's `v` is the same block. Emit-time binds push
         * onto this table, and asg_push's xrealloc can then MOVE it: the driver
         * would keep the old block and free it at the end (a double free — the
         * text backend hit exactly that on a fuzzed top-level let expression).
         * Publish the live vector back before dropping the copy. */
        *g->preset_locals = g->locals;
        memset(&g->locals, 0, sizeof g->locals);
    } else {
        asgs_free(&g->locals);
    }
    g->locals = saved;
    /* The body ran with its own break/continue stacks (cg_def NULLs them on
     * the way in); they were grown by push_bb inside this function, so free
     * them before the outer pointers come back -- restoring over them used
     * to drop the blocks and CI's asan leg caught exactly that (a top-level
     * for-in makes L_top itself a body that grows both stacks). */
    free(g->brk); free(g->cnt);
    g->brk = saved_brk; g->nbrk = snbrk; g->cbrk = scbrk;
    g->cnt = saved_cnt; g->ncnt = sncnt; g->ccnt = sccnt;
    g->cur_ret = saved_ret;
    g->fn = NULL;
    /* The two scratch vectors: LLVMFunctionType and LLVMGetParams only read
     * them, the IR owns the values, so nothing survives past this point. */
    free(pts);
    free(pv);
}

#undef ERRX_DEF

