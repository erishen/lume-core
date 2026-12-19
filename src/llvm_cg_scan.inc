/* llvm_cg_scan.inc - LLVM backend scan functions.
 * Textually included by llvm_codegen.c (single translation unit).
 * Do not compile this file on its own. */

/* The element type of a list literal, read off its own elements. Only ever
 * asked about a list *literal*: a value is just an i8*, and what a for-in has
 * to know is which reader to call, which is a static question. A heterogeneous
 * literal (`[1.5, 2]`) yields `list<any>`, and iterating that natively would
 * read one slot through the wrong accessor, so it is reported as unknown. */
static Type *infer_list_elem(CG *g, Node *lit)
{
    if (!lit || lit->type != N_LIST_LIT) return NULL;

    Type *et = NULL;
    for (int i = 0; i < lit->as.list.count; i++) {
        Node *e = lit->as.list.items[i];
        Type *t = NULL;

        if (e->type == N_LITERAL) {
            switch (e->as.lit.kind) {
            case LIT_NUM:   t = type_prim(e->as.lit.is_float ? TY_FLOAT : TY_INT); break;
            case LIT_STR:   t = type_prim(TY_STRING); break;
            case LIT_TRUE:
            case LIT_FALSE: t = type_prim(TY_BOOL);   break;
            default: break;
            }
        }
        else if (e->type == N_UNARY && e->as.unary.op == OP_NEG &&
                 e->as.unary.operand && e->as.unary.operand->type == N_LITERAL) {
            /* `-3.2` / `-7`: a negated literal is still a literal (the parser
             * only folds the LLONG_MIN overflow case, everything else keeps
             * the OP_NEG wrapper). Without this a list like [-3.2, 1.5]
             * decays to list<any>, HOF dispatch falls back to INT slots, and
             * the double bit patterns print as i64 garbage — the exact drift
             * this pinning exists to prevent. Mirror of codegen_lit.c's copy;
             * a negated *variable* falls to the general fallback below. */
            Node *op = e->as.unary.operand;
            if (op && op->type == N_LITERAL) {
                switch (op->as.lit.kind) {
                case LIT_NUM:   t = type_prim(op->as.lit.is_float ? TY_FLOAT : TY_INT); break;
                case LIT_STR:   t = type_prim(TY_STRING); break;
                case LIT_TRUE:
                case LIT_FALSE: t = type_prim(TY_BOOL);   break;
                default: break;
                }
            }
        }
        else if (e->type == N_CTOR) {
            /* A bare constructor value (`[Red, Green]`): resolve_ctors
             * stamped the enum's name onto the node, so the element type is
             * statically spelled. Same branch as codegen_expr.c's shared
             * copy of this function. */
            t = e->as.ctor.ename ? type_enum(e->as.ctor.ename) : NULL;
        }
        else if (e->type == N_MAP_LIT && e->as.map.is_tuple && g) {
            /* A tuple element `(1, 2)` is a positional anonymous struct: its
             * shape is exactly what infer_node_type computes for it. This is
             * what keeps `ts[0].0` off the list<any> path, where a member read
             * has no static field type to dispatch a getter with. */
            t = infer_node_type(g, e);
        }
        else if (g) {
            /* P1-2（2026-11-01）：变量 / 调用 / 算术元素走通用 infer_node_type。
             * 镜像 codegen_lit.c 的同名函数——任何非字面量元素曾让整个字面量
             * 塌 list<any>（`f([big])` 传 float[] 参数报签名不匹配）。只接受
             * 可静态拼写的类型（prim/list/enum）；any/struct 维持旧塌缩。 */
            t = infer_node_type(g, e);
            if (t && t->kind != TY_INT && t->kind != TY_FLOAT &&
                t->kind != TY_BOOL && t->kind != TY_STRING &&
                t->kind != TY_LIST && t->kind != TY_ENUM)
                t = NULL;
        }
        if (!t) return NULL;          /* unresolvable element → list<any> */
        if (et && et->kind != t->kind) return NULL;
        /* Two anonymous shapes unify only field-for-field: `(1, 2)` and
         * `(3, "x")` are both TY_STRUCT but must not melt into one element
         * type — the checker's heterogeneous rule (ck_list) falls back to
         * any, and so does this. */
        if (et && et->kind == TY_STRUCT && !et->name && !t->name) {
            if (et->count != t->count) return NULL;
            for (int j = 0; j < et->count; j++)
                if (!et->types[j] || !t->types[j] ||
                    strcmp(et->names[j], t->names[j]) != 0 ||
                    et->types[j]->kind != t->types[j]->kind) return NULL;
        }
        et = t;
    }
    return et;   /* `[]` has no element kind; it iterates zero times anyway */
}

/* Same helper as codegen_scan.c: do two inferred types describe the same
 * runtime shape? A variable key over a statically-shaped map can only carry
 * one return type when every value shares one shape. */
static int value_shape_eq(Type *a, Type *b)
{
    if (a == b) return 1;
    if (!a || !b || a->kind != b->kind) return 0;
    if (a->kind == TY_STRUCT) {
        if (a->name && b->name) return strcmp(a->name, b->name) == 0;
        if (a->count != b->count) return 0;
        for (int i = 0; i < a->count; i++) {
            if (!a->names[i] || !b->names[i]) return 0;
            if (strcmp(a->names[i], b->names[i]) != 0) return 0;
        }
        return 1;
    }
    if (a->kind == TY_LIST) return value_shape_eq(a->elem, b->elem);
    return 1;                     /* every remaining kind is a primitive */
}

/* The one value shape every field of this struct type shares, or NULL when
 * they disagree (or it declares nothing at all -- a str_match row, a
 * json-parsed row). Kept in step with codegen_scan.c's copy: the get()
 * case below promises `any` exactly when this is NULL, and emit_get_call
 * (llvm_cg_call.inc) reads the same promise to pick between a typed map
 * getter and the dynamic slot read. Static because every caller lives in
 * this translation unit (the .inc files share one); the text backend's
 * copy is the exported one. */
static Type *struct_common_shape(Type *t)
{
    if (!t) return NULL;
    Type *first = NULL;
    for (int i = 0; i < t->count; i++) {
        if (!t->types[i] || t->types[i]->kind == TY_ANY) continue;
        if (!first) { first = t->types[i]; continue; }
        if (!value_shape_eq(first, t->types[i])) return NULL;
    }
    return first;
}

static Type *infer_node_type(CG *g, Node *n)
{
    if (!n) return NULL;
    switch (n->type) {
    case N_LITERAL:
        switch (n->as.lit.kind) {
        case LIT_NUM:   return type_prim(n->as.lit.is_float ? TY_FLOAT : TY_INT);
        case LIT_STR:   return type_prim(TY_STRING);
        case LIT_TRUE:
        case LIT_FALSE: return type_prim(TY_BOOL);
        case LIT_NULL:  return type_prim(TY_NULL);
        default:        return NULL;
        }
    case N_LET_EXPR:
        /* `let x = e1 in e2` — the expression's type is the body's (the
         * annotation wins when spelled). Prefer the checker's stamp, same
         * reason as codegen_scan.c: a scan-time descent into the body would
         * resolve the binding against the outer scope. */
        if (n->as.letx.annot) return n->as.letx.annot;
        if (n->as.letx.ty) return n->as.letx.ty;
        return infer_node_type(g, n->as.letx.body);
    case N_VAR: {
        Asg *a = asg_find(&g->locals, n->as.var.name, n->line);
        if (a) return a->ty;
        /* A top-level binding lifts to a module global (SPEC 8.1 #10). */
        a = gvar_find(&g->gvars, n->as.var.name);
        if (a) return a->ty;
        /* A match arm whose body is being type-inferred: its binds. */
        Type *at = lt_find(&g->arm_scope, n->as.var.name);
        if (at) return at;
        /* Built-in numeric constants read back as float (mirrors
         * codegen_scan.c / cg_var's fallback). Checked LAST: an arm bind
         * spelled `pi` must keep its own type. */
        if (strcmp(n->as.var.name, "pi") == 0 || strcmp(n->as.var.name, "e") == 0)
            return type_prim(TY_FLOAT);
        return NULL;
    }
    case N_FUNC_LIT: {
        /* A closure value; thread the node through Type.func (mirrors
         * codegen_scan.c). */
        Type *ft = type_func(n->as.funclit.arity, n->as.funclit.param_types,
                             n->as.funclit.ret);
        ft->func = n;
        return ft;
    }
    case N_CALL: {
        if (!n->as.call.callee) return NULL;
        if (n->as.call.callee->type == N_MEMBER &&
            n->as.call.callee->as.member.obj &&
            n->as.call.callee->as.member.obj->type == N_VAR) {
            /* ns member call: policy.decide(...) — the module signature was
             * injected under "<ns>.<name>" by
             * codegen_infer_signatures_multi. Mirrors codegen_scan.c. */
            char qname[512];
            snprintf(qname, sizeof qname, "%s.%s",
                     n->as.call.callee->as.member.obj->as.var.name,
                     n->as.call.callee->as.member.name);
            Sig *cs = sig_find(&g->sigs, qname);
            if (cs && cs->ret) {
                for (int i = 0; i < n->as.call.argc; i++)
                    infer_node_type(g, n->as.call.args[i]);
                return cs->ret;
            }
            return NULL;
        }
        if (n->as.call.callee->type != N_VAR) return NULL;
        const char *name = n->as.call.callee->as.var.name;

        /* Closure-valued variable call: `f(3)` where f : func. */
        {
            Type *ct = infer_node_type(g, n->as.call.callee);
            if (ct && ct->kind == TY_FUNC && ct->func &&
                ct->func->type == N_FUNC_LIT)
                return ct->func->as.funclit.ret;
        }

        /* Higher-order builtins that consume a closure. */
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
            /* Same as codegen_scan.c's shared copy: the sig pass pins the
             * lambda's return in its Sig before the AST write-back, so read
             * the Sig here or a mid-loop `let d = map(...)` stays list(any)
             * and later reduce/map element reads degrade to int.
             * Caveat on THIS leg: the LLVM backend registers no lambdas in
             * g->sigs (sig_push is called for top-level functions only, and
             * nothing writes funclit.ret back), so the loop never matches
             * today — the LLVM codegen re-derives element types at emit
             * time, which is why the three-way suite stays green without
             * the sig fixed point. Kept for structural parity with the text
             * backend; if the LLVM leg ever grows lambda registration, this
             * becomes live. */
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

        /* len() is always an int, whoever it measures. Same branch as
         * codegen_scan.c's shared copy. */
        if (strcmp(name, "len") == 0 && n->as.call.argc == 1)
            return type_prim(TY_INT);

        /* env() reads a host environment variable: a string, or null when
         * unset / masked (SPEC §6.2). Same branch as codegen_scan.c's
         * shared copy — the LLVM backend needs the static type before the
         * lume_bi_env call can be emitted. */
        if (strcmp(name, "env") == 0 && n->as.call.argc == 1)
            return type_prim(TY_STRING);

        /* argv() is the script's trailing CLI arguments as a string list.
         * The native backends need this static type before they can emit the
         * lume_bi_argv call (see llvm_cg_call.inc). */
        if (strcmp(name, "argv") == 0 && n->as.call.argc == 0)
            return type_list(type_prim(TY_STRING));

        /* now() is epoch seconds. int()/str()/float()/bool() and the
         * string tools answer their own kind whatever the argument's
         * static type; read_file() yields a string, or null when the file
         * is absent (mirrors codegen_scan.c). The cast/string-tool cases
         * live with sort() below. */
        if (strcmp(name, "now") == 0 && n->as.call.argc == 0)
            return type_prim(TY_INT);
        /* ed25519_keypair() -> {sk, pk} map; argc==0, kept beside argv/now
         * and in step with codegen_scan.c. */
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
        /* files(dir[, recurse]) -> string list; kept in step with
         * codegen_scan_c_call.inc. */
        if (strcmp(name, "files") == 0 &&
            n->as.call.argc >= 1 && n->as.call.argc <= 2)
            return type_list(type_prim(TY_STRING));

        /* SQLite (SPEC 6.4 / P6): sql_write answers the affected-row count,
         * sql_query a row list whose cell shape only exists at runtime — the
         * same boxed-any rows str_match/multipart return. The emitters in
         * llvm_cg_call.inc already produce these types; this is the inference
         * half, so `let i = sql_write(...)` / `let rows = sql_query(...)`
         * infer without an annotation. Kept in step with codegen_scan.c. */
        if (strcmp(name, "sql_write") == 0 &&
            n->as.call.argc >= 1 && n->as.call.argc <= 3)
            return type_prim(TY_INT);
        if (strcmp(name, "sql_query") == 0 &&
            n->as.call.argc >= 1 && n->as.call.argc <= 3)
            return type_list(any_type());
        /* Transaction handles are opaque i8* but typed as string so `if (tx)`
         * null-checks work; exec/query answer an affected-row count,
         * commit/rollback a bool. Mirrors the emitters in llvm_cg_call.inc. */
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
         * lume_srv_atoi / lume_srv_qp (mirrors codegen_scan.c's in-handler
         * branches — int -> int, get -> string). */
        if (g->in_handler && strcmp(name, "int") == 0)
            return type_prim(TY_INT);
        if (g->in_handler && strcmp(name, "get") == 0)
            return type_prim(TY_STRING);

        /* try(fn) — { ok, err } where ok is the fn's return type and err is
         * null. Carrying the members here is what lets `r.ok` / `r.err` pick
         * the right getter, exactly like a map literal does. Same branch as
         * codegen_scan.c's shared copy. */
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
         * explicit-annotation diagnostic explains. Same branch as
         * codegen_scan.c's shared copy. */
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
         * with codegen_scan.c's copy. */
        if (strcmp(name, "sort") == 0 && n->as.call.argc == 1) {
            Type *lt = infer_node_type(g, n->as.call.args[0]);
            if (lt && lt->kind == TY_LIST) return lt;
            return NULL;
        }

        /* vm_stats() -> the fixed 7-field map (SPEC §6.2); zero arguments, so
         * it sits before the argc >= 1 block. Shape from tc_vm_stats_type(),
         * shared with the checker and the sibling emitter. */
        if (strcmp(name, "vm_stats") == 0 && n->as.call.argc == 0)
            return tc_vm_stats_type();

        /* String tools (builtins_str.c interpreter parity) and the scalar
         * casts: the answer kind does not depend on the argument, so
         * `let parts = split(s, ",")` infers without an annotation the
         * way the interpreter's dynamic value already does. The accessor
         * forms str(m,"k") / int(m,"k") / float(m,"k") / bool(m,"k")
         * answer their own kind too (the field is resolved first, then
         * converted — builtins.c value_from_map). Kept in step with
         * codegen_scan.c's copy. */
        if (n->as.call.argc >= 1) {
            if ((strcmp(name, "upper") == 0 || strcmp(name, "lower") == 0 ||
                 strcmp(name, "capitalize") == 0 || strcmp(name, "trim") == 0 ||
                 strcmp(name, "str") == 0 || strcmp(name, "string") == 0))
                return type_prim(TY_STRING);
            if (strcmp(name, "int") == 0) return type_prim(TY_INT);
            if (strcmp(name, "float") == 0) return type_prim(TY_FLOAT);
            if (strcmp(name, "bool") == 0) return type_prim(TY_BOOL);
            if (strcmp(name, "join") == 0 && n->as.call.argc >= 2)
                return type_prim(TY_STRING);
            if (strcmp(name, "replace") == 0 && n->as.call.argc == 3)
                return type_prim(TY_STRING);
            if (strcmp(name, "substr") == 0 &&
                n->as.call.argc >= 2 && n->as.call.argc <= 3)
                return type_prim(TY_STRING);
            if (strcmp(name, "len_chars") == 0 && n->as.call.argc == 1)
                return type_prim(TY_FLOAT); /* 码点计数（2026-12-19） */
            if (strcmp(name, "substr_chars") == 0 &&
                n->as.call.argc >= 2 && n->as.call.argc <= 3)
                return type_prim(TY_STRING);
            if (strcmp(name, "fmt_cents") == 0 && n->as.call.argc == 2)
                return type_prim(TY_STRING); /* P20-1 (2026-12-05) */
            if (strcmp(name, "split") == 0 && n->as.call.argc == 2)
                return type_list(type_prim(TY_STRING));
            if ((strcmp(name, "str_match") == 0 || strcmp(name, "regex") == 0) &&
                n->as.call.argc == 2)
                /* rows are boxed OBJ slots whose shape only exists at
                 * runtime — list(any), same spelling as a json() array,
                 * so slot reads infer and emit on the native backends. */
                return type_list(any_type());
            /* multipart() rows are boxed OBJ slots with a runtime-only
             * shape, exactly like str_match / json() array rows. */
            if (strcmp(name, "multipart") == 0 && n->as.call.argc == 2)
                return type_list(any_type());
            if (strcmp(name, "contains") == 0 && n->as.call.argc == 2)
                return type_prim(TY_BOOL);
            /* crypt_verify / const_time_eq answer a bool (2026-11-04, P3):
             * same pinning the text emitter needs — an unpinned try() lambda
             * ret lowers to void while its body returns i1. Kept in step
             * with codegen_scan.c. */
            if ((strcmp(name, "crypt_verify") == 0 ||
                 strcmp(name, "const_time_eq") == 0) && n->as.call.argc == 2)
                return type_prim(TY_BOOL);
            /* Crypt hash/encoding/signature bridges (2026-11-30) — kept in
             * step with codegen_scan.c. String answers for the hex/encoding
             * family, bool for ed25519_verify, a {sk,pk} map for keypair. */
            if ((strcmp(name, "sha256") == 0 ||
                 strcmp(name, "hmac_sha256") == 0 ||
                 strcmp(name, "base64_encode") == 0 ||
                 strcmp(name, "base64_decode") == 0 ||
                 strcmp(name, "ed25519_pubkey") == 0 ||
                 strcmp(name, "ed25519_sign") == 0 ||
                 strcmp(name, "crypt_sha512") == 0))
                return type_prim(TY_STRING);
            /* url_encode / hex_decode / strftime answer a string, so
             * `let u = url_encode(slug)` and `try(() => hex_decode(h))` infer
             * without an annotation. Without this the try() result's `ok`
             * field has no codegen type and both backends refused the
             * documented catch-an-error pattern (2026-12-16). */
            if ((strcmp(name, "url_encode") == 0 ||
                 strcmp(name, "hex_decode") == 0 ||
                 strcmp(name, "strftime") == 0 ||
                 strcmp(name, "num_str") == 0))
                return type_prim(TY_STRING);
            if (strcmp(name, "ed25519_verify") == 0 && n->as.call.argc == 3)
                return type_prim(TY_BOOL);
            /* http_get -> {ok,status,body,err} map; kept in step with
             * codegen_scan.c (no emitter gate, unlike http_stream_*). */
            if (strcmp(name, "http_get") == 0 &&
                n->as.call.argc >= 1 && n->as.call.argc <= 2) {
                /* Shape kept in step with codegen_scan.c: ok bool, status
                 * int, body/err string. */
                Type *ht = type_anon_struct();
                type_add_member(ht, "ok", type_prim(TY_BOOL));
                type_add_member(ht, "status", type_prim(TY_INT));
                type_add_member(ht, "body", type_prim(TY_STRING));
                type_add_member(ht, "err", type_prim(TY_STRING));
                return ht;
            }
            if ((strcmp(name, "exp") == 0 || strcmp(name, "log") == 0 ||
                 strcmp(name, "ln") == 0))
                return type_prim(TY_FLOAT);
            /* Statistical CDFs / special functions — must stay in step with
             * codegen_scan.c: inferring these lets `let p = tdist_cdf(...)`
             * compile on the native backends without a `: float` annotation. */
            if ((strcmp(name, "normcdf") == 0 || strcmp(name, "norminv") == 0 ||
                 strcmp(name, "erf") == 0 ||
                 strcmp(name, "gamma") == 0 || strcmp(name, "lgamma") == 0 ||
                 strcmp(name, "igamma") == 0 || strcmp(name, "ibeta") == 0 ||
                 strcmp(name, "tdist_cdf") == 0 || strcmp(name, "chisq_cdf") == 0 ||
                 strcmp(name, "rand") == 0 || strcmp(name, "rand_range") == 0 ||
                 strcmp(name, "rand_normal") == 0 || strcmp(name, "rand_exponential") == 0 ||
                 strcmp(name, "rand_cauchy") == 0 || strcmp(name, "rand_gamma") == 0 ||
                 strcmp(name, "rand_beta") == 0 || strcmp(name, "rand_chisq") == 0 ||
                 strcmp(name, "rand_student_t") == 0 ||
                 strcmp(name, "rand_weibull") == 0 || strcmp(name, "rand_logistic") == 0 ||
                 strcmp(name, "rand_pareto") == 0 || strcmp(name, "rand_laplace") == 0 ||
                 strcmp(name, "rand_lognormal") == 0 || strcmp(name, "rand_gumbel") == 0 ||
                 strcmp(name, "rand_rayleigh") == 0 || strcmp(name, "rand_triangular") == 0 ||
                 strcmp(name, "rand_erlang") == 0 || strcmp(name, "rand_von_mises") == 0 ||
                 strcmp(name, "bs_call") == 0 || strcmp(name, "bs_put") == 0 ||
                 strcmp(name, "bs_delta_call") == 0 || strcmp(name, "bs_delta_put") == 0 ||
                 strcmp(name, "bs_gamma") == 0 || strcmp(name, "bs_vega") == 0 ||
                 strcmp(name, "z_test") == 0 || strcmp(name, "z_pvalue") == 0 ||
                 strcmp(name, "tstat") == 0 || strcmp(name, "ttest_p") == 0 ||
                 strcmp(name, "chisq_stat") == 0 || strcmp(name, "chisq_p") == 0 ||
                 strcmp(name, "f_stat") == 0 || strcmp(name, "f_pvalue") == 0))
                return type_prim(TY_FLOAT);
            /* Monte Carlo RNG integer flavours (2026-10-24): seed() returns
             * the seed it was given, rand_int() a bounded draw; the
             * distribution family (2026-10-25): rand_bool() answers 0/1,
             * rand_poisson() a count; inverse-transform (2026-10-26):
             * rand_geometric() a failure count; mixed (2026-10-27):
             * rand_binomial() a success count; advanced (2026-10-28):
             * rand_zipf() a Zipf draw, rand_negative_binomial() a failure
             * count. */
            if (strcmp(name, "seed") == 0 || strcmp(name, "rand_int") == 0 ||
                strcmp(name, "rand_bool") == 0 || strcmp(name, "rand_poisson") == 0 ||
                strcmp(name, "rand_geometric") == 0 || strcmp(name, "rand_binomial") == 0 ||
                strcmp(name, "rand_zipf") == 0 || strcmp(name, "rand_negative_binomial") == 0)
                return type_prim(TY_INT);
            /* Quant builtins (2026-10-24) — must stay in step with
             * codegen_scan.c: scalar statistics answer a float, the rolling
             * helpers / ewma fresh float lists, linreg() a struct map. */
            if ((strcmp(name, "mean") == 0 || strcmp(name, "variance") == 0 ||
                 strcmp(name, "stddev") == 0 || strcmp(name, "median") == 0 ||
                 strcmp(name, "percentile") == 0 || strcmp(name, "covariance") == 0 ||
                 strcmp(name, "correlation") == 0 || strcmp(name, "max_drawdown") == 0 ||
                 strcmp(name, "skew") == 0 || strcmp(name, "kurtosis") == 0 ||
                 strcmp(name, "bootstrap_se_mean") == 0 || strcmp(name, "value_at_risk") == 0 ||
                 strcmp(name, "expected_shortfall") == 0 || strcmp(name, "sharpe_ratio") == 0 ||
                 strcmp(name, "sortino_ratio") == 0 ||
                 strcmp(name, "information_ratio") == 0 || strcmp(name, "calmar_ratio") == 0 ||
                 strcmp(name, "autocorrelation") == 0 || strcmp(name, "treynor_ratio") == 0 ||
                 strcmp(name, "omega_ratio") == 0 ||
                 strcmp(name, "spearman") == 0 || strcmp(name, "ic") == 0 ||
                 strcmp(name, "annualized_return") == 0 ||
                 strcmp(name, "geometric_return") == 0 ||
                 strcmp(name, "annualized_volatility") == 0 ||
                 strcmp(name, "cumulative_return") == 0 ||
                 strcmp(name, "semivariance") == 0 ||
                 strcmp(name, "kelly_fraction") == 0 ||
                 strcmp(name, "profit_factor") == 0 || strcmp(name, "win_rate") == 0 ||
                 strcmp(name, "avg_win") == 0 || strcmp(name, "avg_loss") == 0 ||
                 strcmp(name, "max_consecutive_losses") == 0))
                return type_prim(TY_FLOAT);
            if (strcmp(name, "pct_change") == 0 || strcmp(name, "rolling_mean") == 0 ||
                strcmp(name, "rolling_stddev") == 0 || strcmp(name, "ewma") == 0 ||
                strcmp(name, "shuffle") == 0 || strcmp(name, "rank") == 0 ||
                strcmp(name, "sim_gbm") == 0 || strcmp(name, "sim_bridge") == 0 ||
                strcmp(name, "sim_ou") == 0 || strcmp(name, "sim_merton") == 0 ||
                strcmp(name, "sim_portfolio") == 0 ||
                strcmp(name, "rand_dirichlet") == 0 || strcmp(name, "rand_binormal") == 0 ||
                strcmp(name, "rand_gauss_copula") == 0 || strcmp(name, "rand_t_copula") == 0 ||
                strcmp(name, "bootstrap_mean_ci") == 0 || strcmp(name, "bootstrap_median_ci") == 0 ||
                strcmp(name, "bootstrap_stddev_ci") == 0 ||
                strcmp(name, "rolling_sharpe") == 0 || strcmp(name, "rolling_sortino") == 0 ||
                strcmp(name, "rolling_var") == 0 || strcmp(name, "rolling_cvar") == 0 ||
                strcmp(name, "rsi") == 0 || strcmp(name, "rolling_max") == 0 ||
                strcmp(name, "rolling_min") == 0 || strcmp(name, "williams_r") == 0 ||
                strcmp(name, "atr") == 0 || strcmp(name, "obv") == 0)
                return type_list(type_prim(TY_FLOAT));
            /* rand_multinomial (2026-10-28) builds a fresh int list: the
             * success counts per category. */
            if (strcmp(name, "rand_multinomial") == 0)
                return type_list(type_prim(TY_INT));
            if (strcmp(name, "linreg") == 0 || strcmp(name, "macd") == 0 ||
                strcmp(name, "bollinger") == 0 || strcmp(name, "alpha_beta") == 0 ||
                strcmp(name, "kdj") == 0)
                return type_anon_struct();
        }

        /* json()/stringify() serialize to a JSON string. json(str) means
         * parse, whose result type is dynamic — NULL here keeps the slot
         * opaque and lets the emit-time diagnostic do the explaining. */
        if ((strcmp(name, "stringify") == 0 || strcmp(name, "json") == 0) &&
            n->as.call.argc == 1) {
            Type *at = infer_node_type(g, n->as.call.args[0]);
            if (strcmp(name, "json") == 0 && at && at->kind == TY_STRING)
                return any_type();
            return type_prim(TY_STRING);
        }

        /* get(m, "k"): the value type the key's static shape declares, so
         * `let x = get(m, "n")` infers without an annotation the way the
         * interpreter's dynamic read already does. A key that is not a
         * literal, or that the shape does not declare, falls through to
         * NULL -- the explicit-annotation path then applies. Kept in step
         * with codegen_scan.c's copy. */
        if (strcmp(name, "get") == 0 && n->as.call.argc >= 2) {
            Type *mt = infer_node_type(g, n->as.call.args[0]);
            /* A tagged-any receiver (a json() parse) has no static shape:
             * the result follows the default, or is `any` without one.
             * Kept in step with codegen_scan.c. */
            if (mt && mt->kind == TY_ANY) {
                if (n->as.call.argc == 3)
                    return infer_node_type(g, n->as.call.args[2]);
                return any_type();
            }
            if (mt && mt->kind == TY_LIST) {
                /* get(list, idx): a list read yields its element type. An
                 * `any` element (a str_match / json row) stays any — the
                 * runtime read is a boxed slot. Kept in step with
                 * codegen_scan.c. */
                Type *et = mt->elem;
                if (et && et->kind != TY_ANY &&
                    et->kind != TY_STRUCT && et->kind != TY_LIST)
                    return et;
                return any_type();
            }
            Node *kn = n->as.call.args[1];
            if (kn->type == N_LITERAL && kn->as.lit.kind == LIT_STR) {
                if (mt && mt->kind == TY_STRUCT) {
                    /* A string literal's text keeps its quotes; keys do not. */
                    const char *kt = kn->as.lit.text;
                    size_t kl = (size_t)kn->as.lit.len;
                    if (kl >= 2 && kt[0] == '"' && kt[kl - 1] == '"') { kt++; kl -= 2; }
                    if (mt->name) {
                        char kb[128];
                        if (kl < sizeof kb) {
                            memcpy(kb, kt, kl);
                            kb[kl] = '\0';
                            int idx = struct_field_idx(g, mt->name, kb);
                            if (idx >= 0) {
                                Type *ft = struct_field_type(g, mt->name, idx);
                                if (ft && ft->kind != TY_ANY) return ft;
                            }
                        }
                    } else {
                        for (int i = 0; i < mt->count; i++)
                            if (strlen(mt->names[i]) == kl &&
                                strncmp(mt->names[i], kt, kl) == 0) {
                                Type *ft = mt->types[i];
                                if (ft->kind != TY_ANY) return ft;
                            }
                    }
                }
            }
            /* A variable key over a statically-shaped map: the read can hold
             * any value the map holds, so it types as the map's value type
             * when every value shares one shape (get(subjects, user, null)
             * in abac's policy), and as `any` when they disagree. */
            if (mt && mt->kind == TY_STRUCT) {
                Type *cs = struct_common_shape(mt);
                return cs ? cs : any_type();
            }
            /* A key that is not a literal, or that the shape does not
             * declare, falls through to NULL -- the explicit-annotation
             * path then applies (same tail as codegen_scan.c). */
            return NULL;
        }

        Sig *s = sig_find(&g->sigs, name);
        if (s) {
            /* `f()?` is the `ok` payload, not a Result -- see the same branch
             * in codegen_scan.c. Reading the declared return type here alloca'd
             * a pointer for an int payload and the emitter then printed the
             * integer through lume_map_print, which segfaulted. */
            if (n->as.call.propagate) return s->ret ? s->ret->elem : NULL;
            return s->ret;
        }
        /* Native builtin (cos / sqrt / abs / min / ...): 语言演进提案 P1-1 —
         * its return type is known from the Bi table, so `let x = cos(...)`
         * infers without an annotation. Mirrors codegen_scan.c. */
        return builtin_infer_ret(name, n->as.call.argc >= 1
                                     ? infer_node_type(g, n->as.call.args[0])
                                     : NULL);
    }
    case N_LIST_LIT: { Type *et = infer_list_elem(g, n); return type_list(et ? et : any_type()); }
    case N_INDEX: {
        /* Kept in step with codegen_scan.c's copy -- the two backends each carry
         * their own infer_node_type, and a kind handled in one but not the other
         * shows up as a backend that refuses what the other accepts. */
        Type *ot = infer_node_type(g, n->as.index.obj);
        if (ot && ot->kind == TY_LIST)
            return ot->elem && ot->elem->kind != TY_ANY ? ot->elem : any_type();
        return type_anon_struct();
    }
    case N_MAP_LIT: {
        /* Kept in step with codegen_scan.c's copy: the literal's key ->
         * value-type shape is what get(m, "k") dispatches its runtime getter
         * on. A value whose own type cannot be inferred lands as `any`. */
        Type *at = type_anon_struct();
        for (int i = 0; i < n->as.map.count; i++) {
            Type *vt = infer_node_type(g, n->as.map.vals[i]);
            type_add_member(at, n->as.map.keys[i], vt ? vt : any_type());
        }
        return at;
    }
    case N_STRUCT_UPDATE: {
        /* Kept in step with codegen_scan.c's copy: a `let` whose init is a
         * `with` update must infer a slot type. Named struct keeps its schema,
         * map becomes a fresh anonymous struct. */
        Type *bt = infer_node_type(g, n->as.supd.base);
        if (bt && bt->kind == TY_STRUCT && bt->name)
            return bt;
        return type_anon_struct();
    }
    case N_MEMBER:   return member_field_type(g, n);
    case N_ASSIGN:
        /* An assignment expression yields the *target*, which is what `for
         * (i = 0; ...)` and `a = b` want to carry. Mirrors codegen_scan.c;
         * without it the LLVM emitter answers "cannot infer a type" where
         * the text emitter (and the interpreter) accept the assignment. */
        return infer_node_type(g, n->as.assign.value);
    case N_ASSIGN_MEMBER:
        return infer_node_type(g, n->as.assign_mem.value);
    case N_UNARY: {
        /* `let neg = -7` / `let b = not flag` must infer a type so the
         * binding's alloca gets an IR type; otherwise the native backend
         * falls back to "cannot infer a type for 'neg'" while the
         * interpreter accepts it (§8.1 #2). */
        Type *ot = infer_node_type(g, n->as.unary.operand);
        if (n->as.unary.op == OP_NOT) return type_prim(TY_BOOL);
        if (!ot) return NULL;
        return type_prim(ot->kind == TY_FLOAT ? TY_FLOAT : TY_INT);
    }
    case N_BINARY: {
        int op = (int)n->as.binary.op;
        if (op == OP_AND || op == OP_OR) return type_prim(TY_BOOL);
        if (op >= OP_EQ && op <= OP_GE)  return type_prim(TY_BOOL);
        /* Bitwise operators — P1-7. Both operands are int and the result is
         * int; return it explicitly so a stray float-typed operand can never
         * widen the result to float (the checker rejects float bitwise). */
        if (op == OP_BITAND || op == OP_BITOR || op == OP_BITXOR)
            return type_prim(TY_INT);
        Type *lt = infer_node_type(g, n->as.binary.left);
        Type *rt = infer_node_type(g, n->as.binary.right);
        bool lf = lt && lt->kind == TY_FLOAT;
        bool rf = rt && rt->kind == TY_FLOAT;
        /* Catch float % at inference so the libLLVM backend rejects it with
         * the same "'%' does not apply to floats" the text backend and the
         * interpreter use, instead of a downstream "print() cannot print
         * this value" (§8.1 #1). */
        if (op == OP_MOD && (lf || rf))
            ERR(g, "line %zu: '%%' does not apply to floats", n->line);
        if (op == OP_ADD && lt && rt &&
            lt->kind == TY_STRING && rt->kind == TY_STRING)
            return type_prim(TY_STRING);
        if (lf || rf) return type_prim(TY_FLOAT);
        /* `/` is float division even on two integers (the interpreter and
         * the text backend agree), so the inferred type is float — a plain
         * int answer here made `let r = 7 / 2; str(r)` print the double's
         * bit pattern as an int. Mirrors codegen_scan.c's OP_DIV. */
        if (op == OP_DIV) return type_prim(TY_FLOAT);
        return type_prim(TY_INT);
    }
    case N_TERNARY: {
        /* 与 codegen_scan.c / typecheck_expr.c 同一套统一规则：同型→它，
         * int/float 混合→float，任一 any/未知→any。cg_ternary 拿它给
         * 结果 alloca 定型。 */
        Type *tt = infer_node_type(g, n->as.ternary.then);
        Type *et = infer_node_type(g, n->as.ternary.els);
        if (!tt || !et || tt->kind == TY_ANY || et->kind == TY_ANY)
            return any_type();
        if (tt->kind == et->kind)
            return tt;
        bool tf = tt->kind == TY_INT || tt->kind == TY_FLOAT;
        bool ef = et->kind == TY_INT || et->kind == TY_FLOAT;
        if (tf && ef)
            return type_prim(TY_FLOAT);
        return NULL;
    }
    case N_CTOR:
        /* 构造值的类型 = 它的 enum（resolve_ctors 盖了 ename）。 */
        return n->as.ctor.ename ? type_enum(n->as.ctor.ename) : NULL;
    case N_MATCH: {
        /* 臂体按三元的统一规则收拢——与 codegen_scan.c 同一套。臂内绑定
         * 只在它自己的臂里可见（arm_scope 推断窗口，嵌套 match 恢复外层
         * 视图，最外层收尾释放）。 */
        int saved = g->arm_scope.n;
        Type *result = NULL;
        for (int i = 0; i < n->as.matchn.armc; i++) {
            MatchArm *arm = &n->as.matchn.arms[i];
            arm_scope_truncate(g, saved);   /* drop the previous arm's binds */
            /* the arm's single binding set: the checker guarantees every
             * alternative binds the same names with the same types */
            MatchPat *p0 = &arm->pats[0];
            for (int b = 0; b < p0->bindc; b++)
                arm_scope_push(g, p0->binds[b],
                               p0->vfield_types ? p0->vfield_types[b] : NULL);
            Type *bt = infer_node_type(g, arm->body);
            /* Same rule as codegen_scan.c: an arm with no statically
             * readable type is skipped (its real type exists at emit time);
             * only an explicit `any` arm widens the match. */
            if (!bt) continue;
            if (bt->kind == TY_ANY) { result = any_type(); break; }
            if (!result) { result = bt; continue; }
            if (result->kind == bt->kind) continue;
            bool r_num = result->kind == TY_INT || result->kind == TY_FLOAT;
            bool b_num = bt->kind == TY_INT || bt->kind == TY_FLOAT;
            if (r_num && b_num) { result = type_prim(TY_FLOAT); continue; }
            result = NULL;
            break;
        }
        arm_scope_truncate(g, saved);
        if (saved == 0) arm_scope_clear(g);
        return result ? result : any_type();
    }
    default:
        return NULL;
    }
}

static LLVMValueRef gvar_make(CG *g, const char *name, Type *ty)
{
    static int s_uid = 0;
    char buf[128];
    snprintf(buf, sizeof buf, "lv_%s_%d", name, s_uid++);
    LLVMTypeRef lt = ty_of(g, ty);
    if (!lt) return NULL;
    LLVMValueRef gv = LLVMAddGlobal(g->mod, lt, buf);
    LLVMSetInitializer(gv, LLVMConstNull(lt));
    return gv;
}

static void scan_stmt(CG *g, Node *n)
{
    if (!n) return;

    switch (n->type) {
    case N_LET: {
        Type *ty = n->as.let.annot ? n->as.let.annot : infer_node_type(g, n->as.let.init);
        if (!ty)
            ERRX(g, "line %zu: cannot infer a type for '%s' (add an explicit annotation)",
                 n->line, n->as.let.name);
        /* `let f: fn(int) => int = (x) => x * 2;` (SPEC §4.8): the annotated
         * TY_FUNC carries no back-pointer of its own, but `f(3)` recovers the
         * lambda through Type.func — thread the literal through so the call
         * emitter can pin the parameter types. Mirrors codegen_scan.c's
         * N_LET; without it the llvm backend refuses what the text backend
         * accepts. */
        if (ty->kind == TY_FUNC && !ty->func && n->as.let.init &&
            n->as.let.init->type == N_FUNC_LIT)
            ty->func = n->as.let.init;
        /* Block scoping (P1-9): mirrors codegen_scan.c's N_LET — a block-owned
         * `let` (even at module top level) carries a non-zero end_line and must
         * stay local-only so it dies with its block instead of leaking through
         * gvars past the block. Only a genuine module-storage binding
         * (end_line == 0) takes the global path. */
        if (g->scanning_top && n->as.let.end_line == 0) {
            /* Module storage, registered twice (mirrors codegen_scan.c):
             * gvars for what function bodies resolve through, L_top's own
             * locals for what the top level's stores hit. */
            LLVMValueRef slot = gvar_make(g, n->as.let.name, ty);
            if (!slot)
                ERRX(g, "line %zu: top-level variable '%s' has no codegen type",
                     n->line, n->as.let.name);
            asg_push(&g->gvars, n->as.let.name, ty, slot, n->line);
            asg_push(&g->locals, n->as.let.name, ty, slot, n->line);
            break;
        }
        asg_push(&g->locals, n->as.let.name, ty, NULL, n->line);
        /* Block scoping (P1-9): stamp the let's live range (mirrors
         * codegen_scan.c). */
        g->locals.v[g->locals.n - 1].end_line = n->as.let.end_line;
        break;
    }
    case N_LET_PAT: {
        /* One binding per pattern name, registered exactly like a `let`
         * (mirrors codegen_scan.c): a top-level name becomes module
         * storage, a function-local name a plain local. The types were
         * stamped by the checker; a NULL stamp means the map's shape was
         * unknown, which has no codegen type — reported here because a
         * binding needs a slot. */
        for (int i = 0; i < n->as.letpat.count; i++) {
            Type *ty = n->as.letpat.types[i];
            const char *nm = n->as.letpat.names[i];
            if (!ty)
                ERRX(g, "line %zu: cannot infer a type for '%s' (the "
                        "destructured map has no known shape)",
                     n->line, nm);
            /* Block scoping (P1-9): mirrors the N_LET note above and
             * codegen_scan.c's N_LET_PAT — a block-owned destructured binding
             * (even at module top level) carries a non-zero end_line and must
             * stay local-only, not become module storage. Only a genuine
             * module-storage binding (end_line == 0) takes the global path. */
            if (g->scanning_top && n->as.letpat.end_line == 0) {
                LLVMValueRef slot = gvar_make(g, nm, ty);
                if (!slot)
                    ERRX(g, "line %zu: top-level variable '%s' has no "
                            "codegen type", n->line, nm);
                asg_push(&g->gvars, nm, ty, slot, n->line);
                asg_push(&g->locals, nm, ty, slot, n->line);
            } else {
                asg_push(&g->locals, nm, ty, NULL, n->line);
                /* Block scoping (P1-9): mirrors the N_LET stamp (and
                 * codegen_scan.c's N_LET_PAT) — a destructured shadow
                 * binding dies with its block. */
                g->locals.v[g->locals.n - 1].end_line = n->as.letpat.end_line;
            }
        }
        break;
    }
    case N_FOR: {
        /* `for (x in xs)` binds the loop variable — it is not a `let`, so
         * without registering it here the body's use of it dies in codegen.
         * It binds in the enclosing scope (mirrors codegen_scan.c). At the
         * top level that scope is the module: a function the top level calls
         * after the loop must see the rebound value. */
        if (n->as.fors.is_in) {
            Type *et = for_in_elem_type(g, n);
            if (g->scanning_top) {
                LLVMValueRef slot = gvar_make(g, n->as.fors.var, et);
                if (!slot)
                    ERRX(g, "line %zu: variable '%s' has no codegen type",
                         n->line, n->as.fors.var);
                asg_push(&g->gvars, n->as.fors.var, et, slot, n->line);
                asg_push(&g->locals, n->as.fors.var, et, slot, n->line);
            } else {
                asg_push(&g->locals, n->as.fors.var, for_in_elem_type(g, n), NULL,
                         n->line);
            }
            scan_stmt(g, n->as.fors.body);
            break;
        }
        Node *init = n->as.fors.init;
        if (init && init->type == N_LET) {
            Type *ty = init->as.let.annot ? init->as.let.annot
                                          : infer_node_type(g, init->as.let.init);
            if (!ty)
                ERRX(g, "line %zu: cannot infer a type for '%s' (add an explicit annotation)",
                     init->line, init->as.let.name);
            /* A C-style for's init `let` stays a plain local (mirrors
             * codegen_scan.c: the interpreter binds it for the loop).
             * P1-3: carry the loop's closing line stamped by the parser so
             * asg_find expires the binding after the loop. */
            asg_push(&g->locals, init->as.let.name, ty, NULL, init->line);
            if (init->as.let.end_line)
                g->locals.v[g->locals.n - 1].end_line = init->as.let.end_line;
        } else if (init) {
            scan_stmt(g, init);
        }
        if (n->as.fors.incr &&
            (n->as.fors.incr->type == N_ASSIGN ||
             n->as.fors.incr->type == N_EXPR_STMT))
            scan_stmt(g, n->as.fors.incr);
        scan_stmt(g, n->as.fors.body);
        break;
    }
    /* An assignment to a name that is not a local defines a fresh
     * function-local cell (the interpreter never assigns through to a
     * top-level binding) — register it so the alloca pass sees it. Mirrors
     * codegen_scan.c's N_ASSIGN case. */
    case N_ASSIGN: {
        if (!g->scanning_top &&
            !asg_find(&g->locals, n->as.assign.name, n->line)) {
            Asg *gv = gvar_find(&g->gvars, n->as.assign.name);
            if (gv) {
                Type *ty = infer_node_type(g, n->as.assign.value);
                /* shadow-marked: the entry block seeds this local from the
                 * module global, matching the interpreter's call-time env
                 * lookup (mirrors codegen_scan.c). */
                asg_push_shadow(&g->locals, n->as.assign.name,
                                ty ? ty : gv->ty, NULL, n->line);
            }
        }
        break;
    }
    /* A bare `x = e;` wraps its assignment in an expr-stmt: unwrap so the
     * registration above can fire (mirrors codegen_scan.c). */
    case N_EXPR_STMT: {
        Node *e = n->as.expr_stmt.expr;
        if (e && (e->type == N_ASSIGN || e->type == N_ASSIGN_MEMBER))
            scan_stmt(g, e);
        break;
    }
    /* A nested block is the body of if/while/for and any bare { } — its `let`s
     * have to be registered too, or every use of such a local dies in codegen
     * ("bad operands" on a read, "unknown variable" on an assignment). */
    case N_BLOCK:  scan_block(g, n); break;
    case N_IF:     scan_stmt(g, n->as.ifs.then); scan_stmt(g, n->as.ifs.els); break;
    /* if-let binds are registered at emit time (like match arms); the
     * branches still need walking for their lets/assignments. */
    case N_IF_LET: scan_stmt(g, n->as.iflet.then); scan_stmt(g, n->as.iflet.els); break;
    /* The condition is scanned BEFORE the body: it sits in the enclosing
     * scope, so its variable reads must bind to the outer slot — the body's
     * same-named `let` (a shadow) registers later and would otherwise
     * capture the condition's read (a read of an uninitialized shadow slot
     * on the native backends, where interp read the outer value). Emit
     * also re-hides the body's binds while generating the condition
     * (cg_while / wh_saved). Kept in step with codegen_scan.c. */
    case N_WHILE:
        if (g->wh_idx == g->wh_cap) {
            g->wh_cap = g->wh_cap ? g->wh_cap * 2 : 16;
            g->wh_saved = (int *)xrealloc(g->wh_saved,
                                          (size_t)g->wh_cap * sizeof *g->wh_saved);
        }
        g->wh_saved[g->wh_idx++] = g->locals.n;   /* before the body's lets */
        scan_stmt(g, n->as.whiles.cond);
        scan_stmt(g, n->as.whiles.body); break;
    default: break;
    }
}

static void scan_block(CG *g, Node *blk)
{
    if (!blk) return;
    for (int i = 0; i < blk->as.block.count; i++) scan_stmt(g, blk->as.block.stmts[i]);
}
