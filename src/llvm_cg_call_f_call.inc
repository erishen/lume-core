
/* Refusals after the argument arrays exist must release them first. `avs` and
 * `ats` are scratch: LLVMBuildCall2 reads them and the IR keeps its own
 * references to the values, so a call that never gets built owns nothing.
 * Plain ERRVs returned over the top and leaked both arrays — the libLLVM fuzz
 * leg caught 8 + 8 bytes on a call whose argument type had no codegen type,
 * which is the routine "bad argument type" refusal, not a crash. */
#define ERRV_CALL(...)                                                        \
    do {                                                                      \
        free(ats); free(avs);                                                 \
        ERRV(g, __VA_ARGS__);                                                 \
    } while (0)

static Val cg_call(CG *g, Node *n)
{
    AT(g);

    /* run(): hand control to the native server loop (blocking; mirrors
     * codegen_call.c). */
    if (n->as.call.callee && n->as.call.callee->type == N_VAR &&
        strcmp(n->as.call.callee->as.var.name, "run") == 0) {
        if (n->as.call.argc != 0)
            ERRV(g, "line %zu: run() takes no arguments", n->line);
        LLVMBuildCall2(g->ab,
                       LLVMFunctionType(g->void_ty, NULL, 0, 0),
                       rt_decl(g, "lume_srv_run", g->void_ty, NULL, 0),
                       NULL, 0, "");
        return val_make(type_prim(TY_NULL), LLVMConstNull(g->i8ptr));
    }

    /* print() is variadic (see cg_call's print route in cgcall_e_call.inc):
     * one helper call per argument, lume_print_space() between arguments and a
     * single lume_print_nl() at the end -- the interpreter's exact layout. */
    if (n->as.call.callee && n->as.call.callee->type == N_VAR &&
        strcmp(n->as.call.callee->as.var.name, "print") == 0) {
        for (int i = 0; i < n->as.call.argc; i++) {
            if (i) {
                LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, NULL, 0, 0),
                               rt_decl(g, "lume_print_space", g->i64, NULL, 0),
                               NULL, 0, "");
            }
            Val a = cg_expr(g, n->as.call.args[i]);
            if (!a.v) return a;
            cg_print(g, n, a);
        }
        return val_make(type_prim(TY_INT),
                        LLVMBuildCall2(g->ab, LLVMFunctionType(g->i64, NULL, 0, 0),
                                       rt_decl(g, "lume_print_nl", g->i64, NULL, 0),
                                       NULL, 0, ""));
    }

    /* Native server handler: get(req.query_params, key, default?) lowers to
     * lume_srv_qp with the handler's query FFI argument (mirrors
     * codegen_call.c's in-handler branch). */
    if (g->in_handler && n->as.call.callee &&
        n->as.call.callee->type == N_VAR &&
        strcmp(n->as.call.callee->as.var.name, "get") == 0) {
        Node *a0 = n->as.call.argc >= 1 ? n->as.call.args[0] : NULL;
        int qp = a0 && a0->type == N_MEMBER && a0->as.member.obj &&
                 a0->as.member.obj->type == N_VAR &&
                 strcmp(a0->as.member.obj->as.var.name, g->hreq) == 0 &&
                 strcmp(a0->as.member.name, "query_params") == 0;
        if (!qp)
            ERRV(g, "line %zu: native server: get() must be called on "
                    "req.query_params", n->line);
        if (n->as.call.argc < 2 || n->as.call.argc > 3)
            ERRV(g, "line %zu: get() takes (query_params, key, default?)",
                 n->line);
        Node *a1 = n->as.call.args[1];
        if (!(a1->type == N_LITERAL && a1->as.lit.kind == LIT_STR))
            ERRV(g, "line %zu: native server: get() key must be a string "
                    "literal", n->line);
        const char *kt = a1->as.lit.text;
        size_t kl = (size_t)a1->as.lit.len;
        if (kl >= 2 && kt[0] == '"' && kt[kl - 1] == '"') { kt++; kl -= 2; }
        LLVMValueRef key = cg_string_val(g, kt, (int)kl);
        LLVMValueRef dflt;
        if (n->as.call.argc == 3) {
            Node *a2 = n->as.call.args[2];
            if (!(a2->type == N_LITERAL && a2->as.lit.kind == LIT_STR))
                ERRV(g, "line %zu: native server: get() default must be a "
                        "string literal", n->line);
            const char *dt = a2->as.lit.text;
            size_t dl = (size_t)a2->as.lit.len;
            if (dl >= 2 && dt[0] == '"' && dt[dl - 1] == '"') { dt++; dl -= 2; }
            dflt = cg_string_val(g, dt, (int)dl);
        } else {
            dflt = LLVMConstNull(g->i8ptr);
        }
        /* query string = SrvReq field 2; reuse the struct registration from
         * cg_handler_req_field. */
        LLVMTypeRef srv = LLVMGetTypeByName(g->mod, "struct.SrvReq");
        if (!srv) {
            srv = LLVMStructCreateNamed(g->ctx, "struct.SrvReq");
            LLVMTypeRef els[6] = { g->i8ptr, g->i8ptr, g->i8ptr, g->i8ptr,
                                   g->i64, g->i8ptr };
            LLVMStructSetBody(srv, els, 6, 0);
        }
        Asg *req = asg_find(&g->locals, g->hreq, n->line);
        if (!req || !req->slot)
            ERRV(g, "line %zu: internal: req parameter missing", n->line);
        LLVMValueRef rp = LLVMBuildBitCast(g->ab, req->slot,
                                           LLVMPointerType(srv, 0), "rp");
        LLVMValueRef idxv[2] = { LLVMConstInt(g->i32, 0, 0),
                                 LLVMConstInt(g->i32, 2, 0) };
        LLVMValueRef gp = LLVMBuildInBoundsGEP2(g->ab, srv, rp, idxv, 2, "rq");
        LLVMValueRef q = LLVMBuildLoad2(g->ab, g->i8ptr, gp, "rqv");
        LLVMTypeRef qpt[3] = { g->i8ptr, g->i8ptr, g->i8ptr };
        LLVMValueRef qa[3] = { q, key, dflt };
        LLVMValueRef call = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i8ptr, qpt, 3, 0),
                rt_decl(g, "lume_srv_qp", g->i8ptr, qpt, 3),
                qa, 3, "qp");
        return val_make(type_prim(TY_STRING), call);
    }

    /* Native server handler: int(...) — string/number to i64 via atoi
     * (mirrors codegen_call.c's in-handler branch). */
    if (g->in_handler && n->as.call.callee &&
        n->as.call.callee->type == N_VAR &&
        strcmp(n->as.call.callee->as.var.name, "int") == 0) {
        if (n->as.call.argc != 1)
            ERRV(g, "line %zu: int() takes one argument", n->line);
        Val a = cg_expr(g, n->as.call.args[0]);
        if (!a.v) ERRV(g, "line %zu: bad int() operand", n->line);
        if (a.ty && a.ty->kind == TY_INT) return a;
        /* Truncate, do not parse: kept in step with the text backend
         * (cgcall_e_call.inc). vm_stats() fields are doubles in the value
         * model, so `int(vm_stats().gc_collections)` handed a double to
         * lume_srv_atoi, whose parameter is i8*. */
        if (a.ty && a.ty->kind == TY_FLOAT)
            return val_make(type_prim(TY_INT),
                            LLVMBuildFPToSI(g->ab, a.v, g->i64, "trunc"));
        LLVMValueRef call = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, &g->i8ptr, 1, 0),
                rt_decl(g, "lume_srv_atoi", g->i64, &g->i8ptr, 1),
                &a.v, 1, "atoi");
        return val_make(type_prim(TY_INT), call);
    }

    Sig *s = NULL;
    const char *name = NULL;
    Node *callee = n->as.call.callee;
    if (callee && callee->type == N_MEMBER && callee->as.member.obj &&
        callee->as.member.obj->type == N_VAR) {
        /* ns member call: policy.decide(...) — the module signature injected
         * by codegen_infer_signatures_multi resolves under "<ns>.<name>"; the
         * call emits against the module function's own symbol (@L_<fname>),
         * which cg_function defines under its source name. */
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
            /* fn-annotated value without a lambda back-pointer — a fn-typed
             * parameter or return. Indirect call driven by the annotation's
             * own signature (语言演进提案 P0-1, 2026-11-01); the interpreter
             * already accepted these. */
            if (ct && ct->kind == TY_FUNC && !ct->func)
                return cg_annotated_fn_call(g, n, ct);
        }

        name = callee->as.var.name;
        s = NULL;
        if (g->cur_ns) {
            /* Inside a module function, a plain call spells the bare name but
             * the multi-file signature table registered it under "<ns>.<name>"
             * (see llvm_cg_emit_ir_multi pass 1); resolve the module key first,
             * then fall back to the bare name (entry functions / builtins). */
            char qname[512];
            snprintf(qname, sizeof qname, "%s.%s", g->cur_ns, name);
            s = sig_find(&g->sigs, qname);
        }
        if (!s) s = sig_find(&g->sigs, name);
        if (!s) {
            /* Only after sig_find: a script that shadows a builtin with its own
             * function must still call the script's. */
            Val bv = cg_builtin(g, n);
            if (bv.v) return bv;
            ERRV(g, "line %zu: call to unknown function '%s'", n->line, name);
        }
    }
    /* pass 1.6 stamps a module-qualified cname (m<idx>_<name>) onto imported
     * module top-level functions; definitions emit under that cname, so a bare
     * call inside a module body targets the same symbol (mirrors
     * codegen_call.c). Entry functions keep their source name (cname NULL). */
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

    LLVMTypeRef rty = ty_of(g, s->ret);
    /* Named struct returns need their aggregate defined; anonymous ones are
     * heap maps (i8*) and need nothing (mirrors codegen_call.c). */
    if (s->ret && s->ret->kind == TY_STRUCT && s->ret->name &&
        !sdef_find(&g->structs, s->ret->name))
        ERRV(g, "line %zu: '%s' returns a struct this backend cannot build", n->line, name);

    /* A call needs the callee's *symbol* to exist, and bodies are emitted in
     * source order: IR text declares by name the moment it sees a call, but
     * through the C API a forward call (the usual shape — main calling a
     * helper defined below it) has to create it here. cg_function adds the
     * same name and signature later, which returns this symbol and attaches
     * the body to it. */
    {
        char fname[160];
        if (snprintf(fname, sizeof fname, "L_%s", name) >= (int)sizeof fname)
            ERRV(g, "line %zu: function name too long for symbol: '%s'", n->line, name);
        if (!LLVMGetNamedFunction(g->mod, fname)) {
            LLVMTypeRef *pts = (LLVMTypeRef *)xmalloc(
                sizeof(LLVMTypeRef) * (s->arity > 0 ? (size_t)s->arity : 1));
            for (int i = 0; i < s->arity; i++)
                pts[i] = ptr_of(g, s->params ? s->params[i] : NULL);
            LLVMTypeRef ft = LLVMFunctionType(rty ? rty : g->void_ty,
                                              s->arity > 0 ? pts : NULL,
                                              (unsigned)s->arity, 0);
            LLVMAddFunction(g->mod, fname, ft);
            free(pts);
        }
    }

    /* Arguments are evaluated first, so a type error cannot leave a half-built
     * call behind. */
    int argc = n->as.call.argc;
    LLVMValueRef *avs = (LLVMValueRef *)xmalloc(sizeof(LLVMValueRef) * (argc > 0 ? argc : 1));
    LLVMTypeRef *ats = (LLVMTypeRef *)xmalloc(sizeof(LLVMTypeRef) * (argc > 0 ? argc : 1));
    for (int i = 0; i < argc; i++) {
        /* Pin each argument's expected type to the parameter's, so a
         * struct/tuple literal in argument position resolves to the
         * parameter's declared type — the same rule the type checker applies
         * (ck_expr(arg, callee_t->types[i]) in typecheck_expr.c) and the same
         * pinning codegen_call.c's copy of this loop makes. Without this an
         * unannotated `(7, 9)` passed to a `T2` parameter would stay an
         * anonymous runtime map while the callee's body reads declared fields
         * off a %T2 aggregate. */
        Type *prev = g->expect;
        g->expect = s->params ? s->params[i] : NULL;
        Val a = cg_expr(g, n->as.call.args[i]);
        g->expect = prev;
        avs[i] = a.v;
        if (a.ty && a.ty->kind == TY_STRUCT && !struct_is_addr(a.v)) {
            /* An aggregate (an insertvalue chain) has to be materialised into
             * a stack slot before it can travel as a pointer. An address that
             * already is one — a struct variable — is passed straight through:
             * storing it into a slot again would build a `%Point**` and the
             * callee would read the pointer instead of the struct. */
            LLVMValueRef slot = LLVMBuildAlloca(g->ab, ty_of(g, a.ty), "sa");
            LLVMBuildStore(g->ab, a.v, slot);
            a.v    = slot;
            ats[i] = ptr_of(g, a.ty);
        } else {
            ats[i] = ptr_of(g, a.ty);
        }
        avs[i] = a.v;
        if (!ats[i]) ERRV_CALL("line %zu: bad argument type for '%s'", n->line, name);
    }

    /* Defaults: fill the omitted trailing params so the fixed-arity callee
     * gets every argument. On error g->err already holds the message. */
    int total_args = llvm_fill_defaults(g, s, n->as.call.argc, &avs, &ats,
                                        name, n->line);
    if (total_args < 0) {
        free(ats); free(avs);
        return (Val){ NULL, NULL };
    }

    char fname[160];
    if (snprintf(fname, sizeof fname, "L_%s", name) >= (int)sizeof fname)
        ERRV_CALL("line %zu: function name too long for symbol: '%s'", n->line, name);
    LLVMValueRef fcallee = LLVMGetNamedFunction(g->mod, fname);
    if (!fcallee) ERRV_CALL("line %zu: '%s' was never defined", n->line, name);

    /* The call type is rebuilt from the signature rather than read back off the
     * callee: LLVMGetElementType(LLVMTypeOf(callee)) no longer yields the
     * function type on LLVM ≥ 20 (opaque pointers), and a wrong call type is
     * reported by the verifier as "Incorrect number of arguments", which
     * points nowhere near the real mistake. Going through the same helpers
     * cg_function used guarantees the two agree. */
    if (s->arity > 64)
        ERRV_CALL("line %zu: '%s' has too many parameters", n->line, name);
    LLVMTypeRef pt[65];
    for (int i = 0; i < s->arity; i++)
        pt[i] = ptr_of(g, s->params ? s->params[i] : NULL);
    LLVMTypeRef ft = LLVMFunctionType(rty ? rty : g->void_ty,
                                      s->arity > 0 ? pt : NULL,
                                      (unsigned)s->arity, 0);

    /* The result, not an undef: handing back an undef placeholder here is what
     * turns `n * fact(n - 1)` into `mul i64 %v, undef` and quietly produces
     * wrong numbers instead of a failed build. A void call still has a value
     * (the call instruction); its type is what tells callers to ignore it. */
    /* A void call must stay anonymous (the verifier rejects a call with a name
     * that returns nothing) and the name slot must not be NULL (this libLLVM
     * segfaults on it), so an empty string is the only safe spelling — see the
     * L_top call in llvm_codegen_module. */
    LLVMValueRef res = LLVMBuildCall2(g->ab, ft, fcallee, avs,
                                      (unsigned)total_args, s->ret ? "c" : "");
    free(ats); free(avs);
    if (!res) ERRV(g, "line %zu: failed to emit the call to '%s'", n->line, name);
    /* Only the captured call survives past cg_function: it is the value the
     * synthetic top body returns, and from there the entry's exit status. */
    if (g->capture_main && rty && strcmp(name, "main") == 0)
        g->exit_val = res;

    /* `f()?` — see the matching block in cg_call() in codegen_expr.c for why
     * this has to branch rather than read `ok` directly. Kept in step with that
     * copy deliberately: the two emitters are separate implementations of one
     * lowering, and a change made to only one of them shows up as a backend
     * that accepts what the other rejects. */
    if (n->as.call.propagate) {
        Type *payload = s->ret ? s->ret->elem : NULL;
        if (!payload || payload->kind == TY_ANY)
            ERRV(g, "line %zu: '?' needs '%s' to return at least one "
                    "{ ok: <value> } whose type is known", n->line, name);
        const char *get_fn = map_get_fn(payload);
        if (!get_fn)
            ERRV(g, "line %zu: '?' cannot unwrap a payload of type '%s'",
                 n->line, src_type_name(payload));

        /* Same three-block shape the short-circuit and/or lowering uses: park
         * the payload in an alloca rather than a phi, which is what the rest of
         * this emitter does for every local. The `err` block returns the Result
         * unchanged -- `?` moves the failure out of this function, it does not
         * rewrite it -- and the join block reads the payload back. */
        Type *ety = map_get_ty(payload);   /* a TY_NULL payload boxes into any */
        LLVMTypeRef pty   = ty_of(g, ety);
        LLVMValueRef slot = LLVMBuildAlloca(g->ab, pty, "prop");

        LLVMBasicBlockRef bb_err = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "prop_err");
        LLVMBasicBlockRef bb_ok  = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "prop_ok");
        LLVMBasicBlockRef bb_end = LLVMAppendBasicBlockInContext(g->ctx, g->fn, "prop_end");

        LLVMValueRef errk = cg_string_val(g, "err", 3);
        LLVMValueRef has  = LLVMBuildCall2(g->ab,
                LLVMFunctionType(g->i64, (LLVMTypeRef[]){ g->i8ptr, g->i8ptr }, 2, 0),
                rt_decl(g, "lume_map_has", g->i64,
                        (LLVMTypeRef[]){ g->i8ptr, g->i8ptr }, 2),
                (LLVMValueRef[]){ res, errk }, 2, "has");
        LLVMValueRef cond = LLVMBuildICmp(g->ab, LLVMIntNE, has,
                                          LLVMConstInt(g->i64, 0, 0), "iserr");
        if (!DONE(g->cur)) LLVMBuildCondBr(g->ab, cond, bb_err, bb_ok);

        g->cur = bb_err; AT(g);
        if (!DONE(g->cur)) LLVMBuildRet(g->ab, res);
        if (!DONE(g->cur)) LLVMBuildBr(g->ab, bb_end);

        g->cur = bb_ok; AT(g);
        LLVMTypeRef ats[3] = { g->i8ptr, g->i8ptr, pty };
        LLVMValueRef dflt = ety->kind == TY_FLOAT ? LLVMConstReal(pty, 0.0)
                            : pty == g->i8ptr         ? LLVMConstNull(g->i8ptr)
                                                     : LLVMConstInt(pty, 0, 0);
        LLVMValueRef okk = cg_string_val(g, "ok", 2);
        LLVMValueRef pay = LLVMBuildCall2(g->ab,
                LLVMFunctionType(pty, ats, 3, 0),
                rt_decl(g, get_fn, pty, ats, 3),
                (LLVMValueRef[]){ res, okk, dflt }, 3, "p");
        if (!DONE(g->cur)) LLVMBuildStore(g->ab, pay, slot);
        if (!DONE(g->cur)) LLVMBuildBr(g->ab, bb_end);

        g->cur = bb_end; AT(g);
        return val_make(ety, LLVMBuildLoad2(g->ab, pty, slot, "pv"));
    }

    /* A call to a function with no return type yields null when its result
     * is used as a value (the interpreter's answer, and the text emitter's
     * — see cg_clo_call above). */
    if (!s->ret)
        return val_make(type_prim(TY_NULL), LLVMConstNull(g->i8ptr));
    return val_make(s->ret, res);
}

#undef ERRV_CALL

