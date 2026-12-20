/* ============================================================================
 * interp_h_entry.inc — VM setup: entry points (vm_init, exec_program, exec_module_top)
 *
 * A fragment of interp.c, not a translation unit: it is #included by
 * interp.c in section order, so editing here is editing interp.c. Anything
 * that rebuilds build/interp.o must therefore depend on these fragments --
 * see INTERP_INCS in the Makefile.
 * ========================================================================== */

void vm_init(VM *vm) {
    memset(vm, 0, sizeof(*vm));
    vm->gc_threshold = 2 * 1024 * 1024;
    /* 请求边界的强制回收阈值，和宿主的 LUME_GC_REQUEST_BYTES 同名同义
     * （默认 2MB，0 = 关）。只在 serve 循环里有请求边界，见 lume.h 的字段注释。 */
    vm->gc_request_bytes = lume_env_size("LUME_GC_REQUEST_BYTES", 2 * 1024 * 1024);
    vm->globals = (Env *)AS_OBJ(make_env(vm, NULL));
    bridge_seed_builtins(vm);
}

/* Is this statement an *expression statement* that calls `main`? Only such a
 * statement is a program's status: the two native backends read main()'s value
 * off the same kind of call when they build their C entry point, so the
 * interpreter records it from the same place. */
static bool is_top_level_main_call(Node *n) {
    Node *e = n && n->type == N_EXPR_STMT ? n->as.expr_stmt.expr : NULL;
    if (!e || e->type != N_CALL || !e->as.call.callee ||
        e->as.call.callee->type != N_VAR)
        return false;
    const char *nm = e->as.call.callee->as.var.name;
    return nm && strcmp(nm, "main") == 0;
}

/* Evaluate a top-level `main()` and keep its value as the process status —
 * the statement itself would only pop it. TRUE when the statement was one, so
 * the caller can skip the ordinary statement path. */
static bool exec_top_main(VM *vm, Node *n, Env *env) {
    if (!is_top_level_main_call(n)) return false;
    eval_expr(vm, n->as.expr_stmt.expr, env);
    if (vm->error) return true;
    Value v = vm_pop(vm);
    vm->main_status = IS_NUM(v) ? (int)AS_NUM(v) : 0;
    return true;
}

void exec_program(VM *vm, Node *prog) {
    if (!prog || prog->type != N_PROGRAM) {
        vm_set_error(vm, "no program to run");
        return;
    }
    for (int i = 0; i < prog->as.program.count && !vm->error; i++) {
        Node *n = prog->as.program.stmts[i];
        if (exec_top_main(vm, n, vm->globals)) continue;
        exec_statement(vm, n, vm->globals);
    }
}

/* Execute one module's top level (loader.c calls this in dependency order,
 * exactly once per module). The module's own Env is temporarily the globals
 * (route/tool/server registrations and builtins all key off vm->globals), and
 * exported bindings also land in the module's export table. Restores the
 * caller's globals afterwards; the entry module's env stays as vm->globals. */
void exec_module_top(VM *vm, Module *m) {
    Env *saved_globals = vm->globals;
    Env *saved_exports = vm->export_env;
    vm->globals = m->env;
    vm->export_env = m->exports;
    for (int i = 0; i < m->prog->as.program.count && !vm->error; i++) {
        Node *n = m->prog->as.program.stmts[i];
        /* Only the entry module's main() is the process status; an imported
         * module that happens to call one is an ordinary call like any
         * other, and its value belongs to nobody. */
        if (m->is_entry && exec_top_main(vm, n, m->env)) continue;
        exec_statement(vm, n, m->env);
    }
    vm->export_env = saved_exports;
    vm->globals = saved_globals;
}
