/* ============================================================================
 * interp_b_calls.inc — function call engine
 *
 * A fragment of interp.c, not a translation unit: it is #included by
 * interp.c in section order, so editing here is editing interp.c. Anything
 * that rebuilds build/interp.o must therefore depend on these fragments --
 * see INTERP_INCS in the Makefile.
 * ========================================================================== */

/* ---------- function call engine ---------- */

/* Bind one function declaration into `env`, under the name its call sites
 * spell: the synthetic cname for a hoisted local function, the source name
 * for a top-level one. Shared by the statement executor and the frame hoist
 * below. */
static void bind_func_decl(VM *vm, Env *env, Node *n)
{
    const char *fname = n->as.func.cname ? n->as.func.cname
                                         : n->as.func.name;
    Value f = make_func(vm, fname, n->as.func.names,
                        n->as.func.arity, n->as.func.required,
                        (void **)n->as.func.defaults, n->as.func.body, env);
    env_set(vm, env, fname, f);
}

/* Pre-bind every local function declared inside `body` into the frame env
 * before the body runs. The native backends resolve a local through a
 * signature table built before any code executes, so a call that textually
 * precedes the declaration works there; hoisting at frame setup gives the
 * interpreter the same reach, recursion included. The walk mirrors the
 * resolver's scan: statement level, control-flow blocks and lambda bodies —
 * but never a nested function's own body, whose locals bind when that
 * function's own frame is set up (through this same hoist). */
static void hoist_local_fns(VM *vm, Env *env, Node *n)
{
    if (!n || vm->error) return;
    switch (n->type) {
    case N_FUNC_DECL:
        bind_func_decl(vm, env, n);
        return;
    case N_FUNC_LIT:
        hoist_local_fns(vm, env, n->as.funclit.body);
        return;
    case N_PROGRAM: case N_BLOCK:
        for (int i = 0; i < n->as.block.count; i++)
            hoist_local_fns(vm, env, n->as.block.stmts[i]);
        return;
    case N_LET:        hoist_local_fns(vm, env, n->as.let.init); return;
    case N_LET_PAT:    hoist_local_fns(vm, env, n->as.letpat.init); return;
    case N_IF:
        hoist_local_fns(vm, env, n->as.ifs.cond);
        hoist_local_fns(vm, env, n->as.ifs.then);
        hoist_local_fns(vm, env, n->as.ifs.els);
        return;
    case N_WHILE:
        hoist_local_fns(vm, env, n->as.whiles.cond);
        hoist_local_fns(vm, env, n->as.whiles.body);
        return;
    case N_FOR:
        hoist_local_fns(vm, env, n->as.fors.init);
        hoist_local_fns(vm, env, n->as.fors.cond);
        hoist_local_fns(vm, env, n->as.fors.incr);
        hoist_local_fns(vm, env, n->as.fors.iterable);
        hoist_local_fns(vm, env, n->as.fors.body);
        return;
    case N_RETURN:     hoist_local_fns(vm, env, n->as.ret.expr); return;
    case N_EXPR_STMT:  hoist_local_fns(vm, env, n->as.expr_stmt.expr); return;
    case N_ASSIGN:     hoist_local_fns(vm, env, n->as.assign.value); return;
    case N_ASSIGN_MEMBER:
        hoist_local_fns(vm, env, n->as.assign_mem.obj);
        hoist_local_fns(vm, env, n->as.assign_mem.value);
        return;
    case N_CALL:
        hoist_local_fns(vm, env, n->as.call.callee);
        for (int i = 0; i < n->as.call.argc; i++)
            hoist_local_fns(vm, env, n->as.call.args[i]);
        return;
    case N_MEMBER:     hoist_local_fns(vm, env, n->as.member.obj); return;
    case N_INDEX:
        hoist_local_fns(vm, env, n->as.index.obj);
        hoist_local_fns(vm, env, n->as.index.index);
        return;
    case N_UNARY:      hoist_local_fns(vm, env, n->as.unary.operand); return;
    case N_BINARY:
        hoist_local_fns(vm, env, n->as.binary.left);
        hoist_local_fns(vm, env, n->as.binary.right);
        return;
    case N_TERNARY:
        hoist_local_fns(vm, env, n->as.ternary.cond);
        hoist_local_fns(vm, env, n->as.ternary.then);
        hoist_local_fns(vm, env, n->as.ternary.els);
        return;
    case N_MATCH:
        hoist_local_fns(vm, env, n->as.matchn.scrutinee);
        for (int i = 0; i < n->as.matchn.armc; i++) {
            hoist_local_fns(vm, env, n->as.matchn.arms[i].guard);
            hoist_local_fns(vm, env, n->as.matchn.arms[i].body);
        }
        return;
    case N_LET_EXPR:
        hoist_local_fns(vm, env, n->as.letx.init);
        hoist_local_fns(vm, env, n->as.letx.body);
        return;
    default: return;
    }
}

/* Contract: the caller has already pushed the callee and its args onto the
 * value stack (callee first, then the args for a total of argc+1 slots).
 * call_function replaces that region with a single result value. */
void call_function(VM *vm, Value callee, int argc) {
    if (vm->error) return;

    /* Loop flags are lexical to the caller; a call must not leak a
     * break/continue set inside the callee (a `return` longjmps past the
     * loop's save/restore, so the flag would otherwise stay set). */
    bool saved_brk = vm->loop_break, saved_cont = vm->loop_continue;

    int slot = vm->stack_count - argc - 1; /* callee slot */

    Obj *f = IS_OBJ(callee) ? AS_OBJ(callee) : NULL;
    if (!f || (f->type != OBJ_NATIVE && f->type != OBJ_FUNC)) {
        vm_set_error(vm, "calling a non-function value");
        vm->stack_count = slot;
        vm_push(vm, val_null());
        vm->loop_break = saved_brk;
        vm->loop_continue = saved_cont;
        return;
    }

    if (f->type == OBJ_NATIVE) {
        Value result = f->as.native.fn(vm, argc, &vm->stack[slot + 1]);
        vm->stack_count = slot;
        vm_push(vm, vm->error ? val_null() : result);
        vm->loop_break = saved_brk;
        vm->loop_continue = saved_cont;
        return;
    }

    /* user function — accept `required..arity` args; missing trailing args
     * (the defaulted params) are filled from their default expressions. */
    if (argc < f->as.fn.required || argc > f->as.fn.arity) {
        if (f->as.fn.required == f->as.fn.arity)
            vm_set_error(vm, "function '%s' expects %d arguments, got %d",
                         f->as.fn.name, f->as.fn.arity, argc);
        else
            vm_set_error(vm, "function '%s' expects %d to %d arguments, got %d",
                         f->as.fn.name, f->as.fn.required, f->as.fn.arity, argc);
        vm->stack_count = slot;
        vm_push(vm, val_null());
        vm->loop_break = saved_brk;
        vm->loop_continue = saved_cont;
        return;
    }

    Value envv = make_env(vm, f->as.fn.closure);
    vm_push(vm, envv); /* root the fresh frame until activated */
    Env *frame = (Env *)AS_OBJ(envv);
    frame->is_boundary = true; /* assignment resolves no further out */

    for (int i = 0; i < argc; i++)
        env_set(vm, frame, f->as.fn.params[i], vm->stack[slot + 1 + i]);
    if (vm->error) goto user_done;

    /* Fill defaulted trailing params not supplied by the caller. Defaults are
     * evaluated in the call frame (parent = closure), so they can read outer
     * locals and earlier params. */
    for (int i = argc; i < f->as.fn.arity; i++) {
        Node *d = f->as.fn.defaults ? (Node *)f->as.fn.defaults[i] : NULL;
        if (!d) {
            vm_set_error(vm, "function '%s' missing argument '%s'",
                         f->as.fn.name, f->as.fn.params[i]);
            goto user_done;
        }
        eval_expr(vm, d, frame);
        if (vm->error) goto user_done;
        env_set(vm, frame, f->as.fn.params[i], vm_pop(vm));
        if (vm->error) goto user_done;
    }

    /* Locals of this body bind before the body runs, matching the native
     * backends' pre-built signature tables (forward calls and recursion). */
    hoist_local_fns(vm, frame, (Node *)f->as.fn.body);
    if (vm->error) goto user_done;

    frame->next_active = vm->active_envs;
    vm->active_envs = frame;
    vm->call_result = val_null();

    int index = vm->jump_depth;
    if (index >= AL_FRAME_MAX) {
        vm_set_error(vm, "call depth exceeded (%d)", AL_FRAME_MAX);
        goto user_done;
    }
    if (setjmp(vm->jump_bufs[index]) == 0) {
        vm->jump_depth++;
        exec_block_walk(vm, (Node *)f->as.fn.body, frame);
    }
    /* both the normal and the longjmp paths pop the frame */
    vm->jump_depth--;

user_done:
    /* deactivate the frame in both normal and jump paths */
    vm->active_envs = frame->next_active;
    vm->stack_count = slot;
    vm_pop(vm); /* drop the env root */
    vm->stack_count = slot;
    vm_push(vm, vm->error ? val_null() : vm->call_result);
    vm->loop_break = saved_brk;
    vm->loop_continue = saved_cont;
}

static void exec_block_walk(VM *vm, Node *block, Env *env) {
    if (!block) return;
    if (block->type == N_BLOCK) {
        for (int i = 0; i < block->as.block.count && !vm->error; i++) {
            exec_statement(vm, block->as.block.stmts[i], env);
            if (vm->loop_break || vm->loop_continue) break;
        }
        return;
    }
    exec_statement(vm, block, env);
}
