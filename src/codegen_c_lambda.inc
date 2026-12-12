/* Collect every lambda the signature pass named, in one pass over the tree.
 *
 * The pass registers each N_FUNC_LIT it can reach from a call site and stamps
 * its mangled name onto the node (funclit.cname); this walk afterwards is what
 * turns that registry into `define`s. Only nodes with a cname are collected —
 * a route handler is a function literal too, but it is emitted through the
 * FFI path and never gets a cname, so the gate keeps the two apart. The walk
 * descends into lambda bodies as well, so a lambda nested in a lambda is
 * found from the outer one's own entry. */

static void collect_lambdas(Node *n, Node ***out, int *cnt, int *cap)
{
    if (!n) return;
    switch (n->type) {
    case N_FUNC_LIT:
        if (n->as.funclit.cname) {
            if (*cnt == *cap) {
                *cap = *cap ? *cap * 2 : 8;
                *out = (Node **)xrealloc(*out, (size_t)*cap * sizeof **out);
            }
            (*out)[(*cnt)++] = n;
        }
        collect_lambdas(n->as.funclit.body, out, cnt, cap);
        return;
    case N_PROGRAM: case N_BLOCK:
        for (int i = 0; i < n->as.block.count; i++)
            collect_lambdas(n->as.block.stmts[i], out, cnt, cap);
        return;
    case N_FUNC_DECL:
        collect_lambdas(n->as.func.body, out, cnt, cap);
        return;
    case N_LET:        collect_lambdas(n->as.let.init, out, cnt, cap); return;
    case N_LET_PAT:    collect_lambdas(n->as.letpat.init, out, cnt, cap); return;
    case N_IF:
        collect_lambdas(n->as.ifs.cond, out, cnt, cap);
        collect_lambdas(n->as.ifs.then, out, cnt, cap);
        collect_lambdas(n->as.ifs.els,  out, cnt, cap);
        return;
    case N_WHILE:
        collect_lambdas(n->as.whiles.cond, out, cnt, cap);
        collect_lambdas(n->as.whiles.body, out, cnt, cap);
        return;
    case N_FOR:
        collect_lambdas(n->as.fors.init,     out, cnt, cap);
        collect_lambdas(n->as.fors.cond,     out, cnt, cap);
        collect_lambdas(n->as.fors.incr,     out, cnt, cap);
        collect_lambdas(n->as.fors.iterable, out, cnt, cap);
        collect_lambdas(n->as.fors.body,     out, cnt, cap);
        return;
    case N_RETURN:     collect_lambdas(n->as.ret.expr, out, cnt, cap); return;
    case N_EXPR_STMT:  collect_lambdas(n->as.expr_stmt.expr, out, cnt, cap); return;
    case N_ASSIGN:     collect_lambdas(n->as.assign.value, out, cnt, cap); return;
    case N_ASSIGN_MEMBER:
        collect_lambdas(n->as.assign_mem.obj,   out, cnt, cap);
        collect_lambdas(n->as.assign_mem.value, out, cnt, cap);
        return;
    case N_CALL:
        collect_lambdas(n->as.call.callee, out, cnt, cap);
        for (int i = 0; i < n->as.call.argc; i++)
            collect_lambdas(n->as.call.args[i], out, cnt, cap);
        return;
    case N_MEMBER:     collect_lambdas(n->as.member.obj, out, cnt, cap); return;
    case N_INDEX:
        collect_lambdas(n->as.index.obj,   out, cnt, cap);
        collect_lambdas(n->as.index.index, out, cnt, cap);
        return;
    case N_UNARY:      collect_lambdas(n->as.unary.operand, out, cnt, cap); return;
    case N_BINARY:
        collect_lambdas(n->as.binary.left,  out, cnt, cap);
        collect_lambdas(n->as.binary.right, out, cnt, cap);
        return;
    case N_TERNARY:
        collect_lambdas(n->as.ternary.cond, out, cnt, cap);
        collect_lambdas(n->as.ternary.then, out, cnt, cap);
        collect_lambdas(n->as.ternary.els,  out, cnt, cap);
        return;
    case N_MATCH:
        collect_lambdas(n->as.matchn.scrutinee, out, cnt, cap);
        for (int i = 0; i < n->as.matchn.armc; i++) {
            collect_lambdas(n->as.matchn.arms[i].guard, out, cnt, cap);
            collect_lambdas(n->as.matchn.arms[i].body, out, cnt, cap);
        }
        return;
    case N_IF_LET:
        collect_lambdas(n->as.iflet.value, out, cnt, cap);
        collect_lambdas(n->as.iflet.then, out, cnt, cap);
        collect_lambdas(n->as.iflet.els, out, cnt, cap);
        return;
    case N_CTOR:
        for (int i = 0; i < n->as.ctor.argc; i++)
            collect_lambdas(n->as.ctor.args[i], out, cnt, cap);
        return;
    case N_LIST_LIT:
        for (int i = 0; i < n->as.list.count; i++)
            collect_lambdas(n->as.list.items[i], out, cnt, cap);
        return;
    case N_MAP_LIT:
        for (int i = 0; i < n->as.map.count; i++)
            collect_lambdas(n->as.map.vals[i], out, cnt, cap);
        return;
    case N_SERVER:
        for (int i = 0; i < n->as.server.count; i++)
            collect_lambdas(n->as.server.assigns[i], out, cnt, cap);
        return;
    case N_ROUTE:      collect_lambdas(n->as.route.handler, out, cnt, cap); return;
    case N_TOOL:
        collect_lambdas(n->as.tool.params,  out, cnt, cap);
        collect_lambdas(n->as.tool.handler, out, cnt, cap);
        return;
    case N_VERBS:      collect_lambdas(n->as.verbs.methods, out, cnt, cap); return;
    default: return;   /* literals, imports, type decls, break/continue */
    }
}

