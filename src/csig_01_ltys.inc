/* csig_01_ltys.inc — codegen_sig.c 的片段：LTys 绑定表、可见名收集、闭包捕获（cap_* / capture_*）与 lambda 预注册
 *
 *  codegen_sig.c 的片段, 按顺序 #include (单 TU: static 符号不变)。
 *  改这里等同于改 codegen_sig.c, build/codegen_sig.o 要重建 —— 见
 *  Makefile 的 CSIG_INCS。
 */

static void lt_push(LTys *t, const char *name, Type *ty)
{
    if (!name) return;
    for (int i = 0; i < t->n; i++)              /* a later binding wins */
        if (strcmp(t->v[i].name, name) == 0) {
            /* A NULL type is a placeholder (an untyped lambda parameter that
             * must still shadow a same-named global); never let it clobber a
             * type that is already known. */
            if (ty) t->v[i].ty = ty;
            return;
        }
    if (t->n == t->cap) {
        t->cap = t->cap ? t->cap * 2 : 8;
        t->v = (LTyp *)xrealloc(t->v, (size_t)t->cap * sizeof *t->v);
    }
    t->v[t->n].name = xstrdup(name);
    t->v[t->n].ty   = ty;
    t->n++;
}

/* Drop every binding of `name`. Used so an untyped lambda parameter still
 * shadows a same-named top-level global during inference: without this the
 * body's type scan would inherit the global's type for the parameter and
 * freeze the lambda's return at it before the parameter is ever hinted
 * (`let a: float = 1.5;` then `(a, x) => a + x * k` inside a function). */
static void lt_remove(LTys *t, const char *name)
{
    if (!name) return;
    int w = 0;
    for (int i = 0; i < t->n; i++) {
        if (strcmp(t->v[i].name, name) == 0) {
            free(t->v[i].name);
        } else {
            if (w != i) t->v[w] = t->v[i];
            w++;
        }
    }
    t->n = w;
}

static void lt_free(LTys *t)
{
    for (int i = 0; i < t->n; i++) free(t->v[i].name);
    free(t->v);
}

/* A fresh, owning copy: every name is strdup'd again so the source table can
 * outlive the copy (infer_one_sig copies `globals` per body and frees the
 * copy when the body is done). */

static void lt_copy(LTys *dst, const LTys *src)
{
    for (int i = 0; i < src->n; i++)
        lt_push(dst, src->v[i].name, src->v[i].ty);
}

Type *lt_find(LTys *t, const char *name)
{
    for (int i = 0; i < t->n; i++)
        if (strcmp(t->v[i].name, name) == 0) return t->v[i].ty;
    return NULL;
}

/* Every name in scope with a type the backend can spell. An unannotated `let`
 * counts only when its initializer has an inferable type, which is the case
 * this whole section is here for. */
/* Only the statement shapes that can introduce a name are walked: a `let` can
 * appear inside blocks and the loop bodies, never inside an expression, so
 * descending into a literal's union fields would just read garbage pointers. */

static void collect_known(CG *g, Node *n, LTys *t)
{
    if (!n) return;

    if (n->type == N_LET) {
        /* Seed the scope with what collect_known has already gathered before
         * typing this initializer, so an init that references an earlier
         * top-level binding (`let s = sort(scores)`) can see that binding's
         * type. Without this the variable resolves to NULL here, the binding
         * is recorded with a NULL type, and an unannotated function
         * parameter fed the result stays "no known type" even though the
         * scan pass (pass 1.7) types the very same binding fine by walking
         * top-level lets in order with a live scope. Keeps the sig pass'
         * view of top-level bindings in step with the scan. */
        g->scope = *t;
        /* A higher-order initializer (`let d = map(f, xs)`) types its lambda
         * only when the HOF call is walked, but this binding's type is
         * recorded from infer_node_type before that walk — which sees the
         * lambda's return still NULL and falls back to list(any). Every later
         * reduce/map element read then degrades list(any) to int and reads a
         * double list by its i64 slots; the fixed point never upgrades a
         * parameter once pinned, so the mis-type would stick. Walk the HOF
         * call here (pins the lambda's params from the list/init argument,
         * then its body's return) so this binding is typed from the lambda's
         * real return instead. */
        Node *init = n->as.let.init;
        if (init && init->type == N_CALL && init->as.call.callee &&
            init->as.call.callee->type == N_VAR) {
            const char *bn = init->as.call.callee->as.var.name;
            if (strcmp(bn, "map") == 0 || strcmp(bn, "filter") == 0 ||
                strcmp(bn, "reduce") == 0)
                walk_sigs(g, init, t, NULL);
        }
        Type *ty = n->as.let.annot ? n->as.let.annot
                                   : infer_node_type(g, init);
        lt_push(t, n->as.let.name, ty);
        collect_known(g, n->as.let.init, t);
        return;
    }
    if (n->type == N_BLOCK || n->type == N_PROGRAM) {
        for (int i = 0; i < n->as.block.count; i++)
            collect_known(g, n->as.block.stmts[i], t);
    } else if (n->type == N_IF) {
        collect_known(g, n->as.ifs.cond, t);
        collect_known(g, n->as.ifs.then, t);
        collect_known(g, n->as.ifs.els, t);
    } else if (n->type == N_WHILE) {
        collect_known(g, n->as.whiles.cond, t);
        collect_known(g, n->as.whiles.body, t);
    } else if (n->type == N_FOR) {
        collect_known(g, n->as.fors.init, t);
        collect_known(g, n->as.fors.cond, t);
        collect_known(g, n->as.fors.incr, t);
        collect_known(g, n->as.fors.body, t);
        collect_known(g, n->as.fors.iterable, t);
    }
}

/* ---------- phase-2 free-variable capture ----------
 *
 * A lambda's body may read locals of its enclosing function (SPEC §4.7's
 * closure semantics). The interpreter shares one env chain, so a later write
 * to the captured variable is visible inside the closure; the native backend
 * reproduces that by storing the *address* of the outer slot into a capture
 * array on the closure record, and reading the variable back through it.
 *
 * This pass finds, for every named lambda, the outer locals its body reads
 * (name + type) and stores them on funclit.cap_*. It reruns each fixed-point
 * round of signature inference, so a capture type tracks the same iteration
 * that resolves the enclosing function's own returns. */

static void cap_reset(Node *lam)
{
    /* cap_* strings and arrays are arena-owned (TODO.md P2): the fixed-point
     * rerun just drops the counts and starts over. */
    lam->as.funclit.cap_names = NULL;
    lam->as.funclit.cap_types = NULL;
    lam->as.funclit.cap_count = 0;
}

static void cap_add(Node *lam, const char *name, Type *ty)
{
    for (int i = 0; i < lam->as.funclit.cap_count; i++)
        if (strcmp(lam->as.funclit.cap_names[i], name) == 0) return;
    int n = lam->as.funclit.cap_count;
    lam->as.funclit.cap_names =
        arena_grow(lam->as.funclit.cap_names, (size_t)n * sizeof(char *),
                   (size_t)(n + 1) * sizeof(char *));
    lam->as.funclit.cap_types =
        arena_grow(lam->as.funclit.cap_types, (size_t)n * sizeof(Type *),
                   (size_t)(n + 1) * sizeof(Type *));
    lam->as.funclit.cap_names[n] = arena_strdup(name);
    lam->as.funclit.cap_types[n] = ty;
    lam->as.funclit.cap_count = n + 1;
}

/* Walk one tree with the current lambda's own bindings (`self`: parameters
 * plus body locals) and the lexical outer bindings (`env`: globals + the
 * enclosing function's parameters and locals + outer lambda bindings). A free
 * N_VAR -- not a lambda-local, not a top-level global -- is a capture. */
static void cap_walk(CG *g, Node *n, LTys *self, LTys *env, Node *lam)
{
    if (!n) return;
    switch (n->type) {
    case N_VAR:
        if (!lam) return;
        /* Own param/local: a name match shadows regardless of whether the
         * parameter has a type yet (untyped params are pushed as NULL
         * placeholders so a same-named global is never captured). */
        for (int i = 0; i < self->n; i++)
            if (strcmp(self->v[i].name, n->as.var.name) == 0) return;
        /* Lexical outer bindings first: an enclosing function's local named
         * the same as a top-level global shadows it (`func f(){ let n = ...;
         * let g = () => n; }` with a top-level `let n` must capture the LOCAL,
         * not mistake n for the global and skip the capture). */
        {
            Type *ty = lt_find(env, n->as.var.name);
            if (ty) { cap_add(lam, n->as.var.name, ty); return; }
        }
        if (lt_find(&g->globals, n->as.var.name)) return;   /* top-level global */
        return;
    case N_FUNC_LIT: {
        if (!n->as.funclit.cname) return;   /* FFI-only literal: not compiled here */
        cap_reset(n);
        LTys cself = {0}, cenv = {0};
        for (int i = 0; i < n->as.funclit.arity; i++)
            if (n->as.funclit.names[i])
                lt_push(&cself, n->as.funclit.names[i],
                        i < n->as.funclit.arity ? n->as.funclit.param_types[i] : NULL);
        /* The child sees everything this walk sees (self ∪ env), so a lambda
         * nested inside a lambda can capture the outer lambda's own bindings
         * too. The body locals are collected against that full scope. */
        lt_copy(&cenv, env);
        for (int i = 0; i < self->n; i++)
            lt_push(&cenv, self->v[i].name, self->v[i].ty);
        g->scope = cenv;
        collect_known(g, n->as.funclit.body, &cself);
        cap_walk(g, n->as.funclit.body, &cself, &cenv, n);
        lt_free(&cenv);
        lt_free(&cself);
        g->scope = (LTys){0};
        return;
    }
    case N_PROGRAM: case N_BLOCK:
        for (int i = 0; i < n->as.block.count; i++)
            cap_walk(g, n->as.block.stmts[i], self, env, lam);
        return;
    case N_FUNC_DECL:
        cap_walk(g, n->as.func.body, self, env, lam);
        return;
    case N_LET:        cap_walk(g, n->as.let.init, self, env, lam); return;
    case N_LET_PAT:    cap_walk(g, n->as.letpat.init, self, env, lam); return;
    case N_LET_EXPR:
        cap_walk(g, n->as.letx.init, self, env, lam);
        cap_walk(g, n->as.letx.body, self, env, lam);
        return;
    case N_IF:
        cap_walk(g, n->as.ifs.cond, self, env, lam);
        cap_walk(g, n->as.ifs.then, self, env, lam);
        cap_walk(g, n->as.ifs.els,  self, env, lam);
        return;
    case N_IF_LET:
        cap_walk(g, n->as.iflet.then, self, env, lam);
        cap_walk(g, n->as.iflet.els,  self, env, lam);
        return;
    case N_WHILE:
        cap_walk(g, n->as.whiles.cond, self, env, lam);
        cap_walk(g, n->as.whiles.body, self, env, lam);
        return;
    case N_FOR:
        cap_walk(g, n->as.fors.init,     self, env, lam);
        cap_walk(g, n->as.fors.cond,     self, env, lam);
        cap_walk(g, n->as.fors.incr,     self, env, lam);
        cap_walk(g, n->as.fors.iterable, self, env, lam);
        cap_walk(g, n->as.fors.body,     self, env, lam);
        return;
    case N_RETURN:     cap_walk(g, n->as.ret.expr, self, env, lam); return;
    case N_EXPR_STMT:  cap_walk(g, n->as.expr_stmt.expr, self, env, lam); return;
    case N_ASSIGN:
        cap_walk(g, n->as.assign.value, self, env, lam);
        return;
    case N_ASSIGN_MEMBER:
        cap_walk(g, n->as.assign_mem.obj,   self, env, lam);
        cap_walk(g, n->as.assign_mem.value, self, env, lam);
        return;
    case N_CALL:
        cap_walk(g, n->as.call.callee, self, env, lam);
        for (int i = 0; i < n->as.call.argc; i++)
            cap_walk(g, n->as.call.args[i], self, env, lam);
        return;
    case N_MEMBER:     cap_walk(g, n->as.member.obj, self, env, lam); return;
    case N_INDEX:
        cap_walk(g, n->as.index.obj,   self, env, lam);
        cap_walk(g, n->as.index.index, self, env, lam);
        return;
    case N_UNARY:      cap_walk(g, n->as.unary.operand, self, env, lam); return;
    case N_BINARY:
        cap_walk(g, n->as.binary.left,  self, env, lam);
        cap_walk(g, n->as.binary.right, self, env, lam);
        return;
    case N_TERNARY:
        cap_walk(g, n->as.ternary.cond, self, env, lam);
        cap_walk(g, n->as.ternary.then, self, env, lam);
        cap_walk(g, n->as.ternary.els,  self, env, lam);
        return;
    case N_MATCH:
        cap_walk(g, n->as.matchn.scrutinee, self, env, lam);
        for (int i = 0; i < n->as.matchn.armc; i++) {
            cap_walk(g, n->as.matchn.arms[i].guard, self, env, lam);
            cap_walk(g, n->as.matchn.arms[i].body,  self, env, lam);
        }
        return;
    case N_CTOR:
        for (int i = 0; i < n->as.ctor.argc; i++)
            cap_walk(g, n->as.ctor.args[i], self, env, lam);
        return;
    case N_LIST_LIT:
        for (int i = 0; i < n->as.list.count; i++)
            cap_walk(g, n->as.list.items[i], self, env, lam);
        return;
    case N_MAP_LIT:
        for (int i = 0; i < n->as.map.count; i++)
            cap_walk(g, n->as.map.vals[i], self, env, lam);
        return;
    case N_STRUCT_UPDATE:
        cap_walk(g, n->as.supd.base, self, env, lam);
        for (int i = 0; i < n->as.supd.count; i++)
            cap_walk(g, n->as.supd.vals[i], self, env, lam);
        return;
    default: return;
    }
}

/* Run the capture walk over one function: its parameters and body locals are
 * `self` (not captured), everything lexical-outer is the capture source. */
static void capture_func(CG *g, Node *fn)
{
    LTys self = {0}, env = {0}, full = {0};
    for (int i = 0; i < fn->as.func.arity; i++)
        if (fn->as.func.names[i])
            lt_push(&self, fn->as.func.names[i],
                    i < fn->as.func.arity ? fn->as.func.param_types[i] : NULL);
    lt_copy(&env, &g->globals);
    lt_copy(&full, &g->globals);
    for (int i = 0; i < self.n; i++)
        lt_push(&full, self.v[i].name, self.v[i].ty);
    g->scope = full;
    collect_known(g, fn->as.func.body, &self);
    lt_free(&full);
    cap_walk(g, fn->as.func.body, &self, &env, NULL);
    lt_free(&env);
    lt_free(&self);
    g->scope = (LTys){0};
}

/* Refresh every lambda's capture table. Idempotent: it clears and refills, so
 * running it again after inference advanced the enclosing types is safe. */
static void capture_pass(CG *g)
{
    Node *prog = g->prog;
    if (!prog || prog->type != N_PROGRAM) return;
    for (int i = 0; i < prog->as.program.count; i++) {
        Node *n = prog->as.program.stmts[i];
        if (n && n->type == N_FUNC_DECL)
            capture_func(g, n);
    }
}

/* The type of one argument: a bare name first (the body's own bindings), then
 * the expression's own shape. */

static Type *infer_arg_type(CG *g, Node *a, LTys *t)
{
    if (a && a->type == N_VAR) {
        Type *ty = lt_find(t, a->as.var.name);
        if (ty) return ty;
    }
    return infer_node_type(g, a);
}

/* Assign a lambda its synthetic mangled name (once) and register a `Sig` for
 * it so the rest of the pass can pin its parameters and infer its return type
 * on the same fixed point as a named function. The name is written onto the
 * node (`funclit.cname`) so both native backends read the same spelling when
 * they later emit the closure's `define`. Idempotent: a lambda visited twice
 * (e.g. once as a let initializer, once via a call site) keeps its first name. */

static void ensure_lambda_registered(CG *g, Node *lambda)
{
    if (!lambda || lambda->type != N_FUNC_LIT) return;
    if (lambda->as.funclit.cname) return;

    char buf[32];
    if (g->mod_idx > 0)
        snprintf(buf, sizeof buf, "__lume_clo_%d_%d", g->mod_idx, g->nclo++);
    else
        snprintf(buf, sizeof buf, "__lume_clo_%d", g->nclo++);
    lambda->as.funclit.cname = arena_strdup(buf);

    sig_push(&g->sigs, buf, lambda->as.funclit.ret,
             lambda->as.funclit.param_types, lambda->as.funclit.arity);
    Sig *s = &g->sigs.v[g->sigs.n - 1];
    s->is_lambda = 1;
    s->body   = lambda->as.funclit.body;
    s->pnames = lambda->as.funclit.names;
    s->node   = lambda;
    s->required = lambda->as.funclit.required;
    s->defaults = lambda->as.funclit.defaults;
}

/* Register every lambda in the tree before inference starts.
 *
 * Registration used to happen only where a call site reached a lambda, which
 * misses the shapes that evaluate a lambda without calling it: an assignment
 * right-hand side (`f = (x) => ...`), a lambda body calling another lambda
 * (the callee is not a local of the body being walked, so the closure branch
 * never fires), a let whose variable is used later. Any of those reached the
 * emitter with a NULL cname and died on an "internal:" message. Registering
 * up front also removes a subtler hazard: mid-round registration pushes onto
 * `g->sigs`, whose realloc would dangle the `Sig *s` the walk is carrying.
 *
 * Route/tool/verb handler literals are skipped (`in_handler`): they are
 * emitted through the handler path, and stamping a cname on them would make
 * the emitters' cname-gated collection emit a second `define` for the same
 * literal. Lambdas nested *inside* a handler body are registered — only the
 * handler literal itself is skipped. */

static void preregister_lambdas(CG *g, Node *n, int in_handler)
{
    if (!n) return;
    switch (n->type) {
    case N_FUNC_LIT:
        if (!in_handler)
            ensure_lambda_registered(g, n);
        preregister_lambdas(g, n->as.funclit.body, 0);
        return;
    case N_PROGRAM: case N_BLOCK:
        for (int i = 0; i < n->as.block.count; i++)
            preregister_lambdas(g, n->as.block.stmts[i], in_handler);
        return;
    case N_FUNC_DECL:
        preregister_lambdas(g, n->as.func.body, 0);
        return;
    case N_LET:        preregister_lambdas(g, n->as.let.init, 0); return;
    case N_LET_PAT:    preregister_lambdas(g, n->as.letpat.init, 0); return;
    case N_LET_EXPR:
        preregister_lambdas(g, n->as.letx.init, 0);
        preregister_lambdas(g, n->as.letx.body, 0);
        return;
    case N_IF:
        preregister_lambdas(g, n->as.ifs.cond, 0);
        preregister_lambdas(g, n->as.ifs.then, 0);
        preregister_lambdas(g, n->as.ifs.els,  0);
        return;
    case N_WHILE:
        preregister_lambdas(g, n->as.whiles.cond, 0);
        preregister_lambdas(g, n->as.whiles.body, 0);
        return;
    case N_FOR:
        preregister_lambdas(g, n->as.fors.init,     0);
        preregister_lambdas(g, n->as.fors.cond,     0);
        preregister_lambdas(g, n->as.fors.incr,     0);
        preregister_lambdas(g, n->as.fors.iterable, 0);
        preregister_lambdas(g, n->as.fors.body,     0);
        return;
    case N_RETURN:     preregister_lambdas(g, n->as.ret.expr, 0); return;
    case N_EXPR_STMT:  preregister_lambdas(g, n->as.expr_stmt.expr, 0); return;
    case N_ASSIGN:
        preregister_lambdas(g, n->as.assign.value, 0);
        return;
    case N_ASSIGN_MEMBER:
        preregister_lambdas(g, n->as.assign_mem.obj,   0);
        preregister_lambdas(g, n->as.assign_mem.value, 0);
        return;
    case N_CALL:
        preregister_lambdas(g, n->as.call.callee, 0);
        for (int i = 0; i < n->as.call.argc; i++)
            preregister_lambdas(g, n->as.call.args[i], 0);
        return;
    case N_MEMBER:     preregister_lambdas(g, n->as.member.obj, 0); return;
    case N_INDEX:
        preregister_lambdas(g, n->as.index.obj,   0);
        preregister_lambdas(g, n->as.index.index, 0);
        return;
    case N_UNARY:      preregister_lambdas(g, n->as.unary.operand, 0); return;
    case N_BINARY:
        preregister_lambdas(g, n->as.binary.left,  0);
        preregister_lambdas(g, n->as.binary.right, 0);
        return;
    case N_TERNARY:
        preregister_lambdas(g, n->as.ternary.cond, 0);
        preregister_lambdas(g, n->as.ternary.then, 0);
        preregister_lambdas(g, n->as.ternary.els,  0);
        return;
    case N_MATCH:
        preregister_lambdas(g, n->as.matchn.scrutinee, 0);
        for (int i = 0; i < n->as.matchn.armc; i++)
            preregister_lambdas(g, n->as.matchn.arms[i].body, 0);
        return;
    case N_CTOR:
        for (int i = 0; i < n->as.ctor.argc; i++)
            preregister_lambdas(g, n->as.ctor.args[i], 0);
        return;
    case N_LIST_LIT:
        for (int i = 0; i < n->as.list.count; i++)
            preregister_lambdas(g, n->as.list.items[i], 0);
        return;
    case N_MAP_LIT:
        for (int i = 0; i < n->as.map.count; i++)
            preregister_lambdas(g, n->as.map.vals[i], 0);
        return;
    case N_SERVER:
        for (int i = 0; i < n->as.server.count; i++)
            preregister_lambdas(g, n->as.server.assigns[i], 0);
        return;
    case N_ROUTE:      preregister_lambdas(g, n->as.route.handler, 1); return;
    case N_TOOL:
        preregister_lambdas(g, n->as.tool.params,  0);
        preregister_lambdas(g, n->as.tool.handler, 1);
        return;
    case N_VERBS:      preregister_lambdas(g, n->as.verbs.methods, 1); return;
    default: return;   /* literals, imports, type decls, break/continue */
    }
}

/* ===================== local functions (SPEC §4.14) =====================
 *
 * A `func` declared inside a function body is a local function. It compiles
 * like any module function — locals do not capture — but it must resolve
 * nowhere except inside the function that declares it. The mechanism is a
 * rewrite run before the checker and again before native codegen:
 *
 *   1. every nested N_FUNC_DECL gets a synthetic module-level name (`cname`);
 *   2. every call inside the enclosing function that names the local is
 *      rewritten to that name.
 *
 * After the rewrite the source name exists in no scope at all: calls inside
 * the enclosing function carry the cname (which the checker registers and
 * the emitters define), while a call anywhere else still spells the source
 * name, which resolves to nothing — an undefined variable in all three
 * backends, which is exactly the scoping a local declaration should have.
 * The rename reaches into lambda bodies and nested local functions too, so
 * recursion and calls from inner scopes land on the same define. Two locals
 * in one enclosing function may not share a name: the blanket rename inside
 * that function would send both call sets to whichever cname was assigned
 * last, so it is diagnosed instead.
 */

/* Grow-on-push node list. Pointers only — nothing here owns a Node. (The
 * typedef itself lives above the forward prototypes at the top of the file;
 * see the note there.) */
