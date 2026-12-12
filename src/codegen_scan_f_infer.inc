    case N_INDEX: {
        /* `m["k"]` / `l[0]`. A list yields its element type; a runtime map holds
         * whatever was put in, so the result is the same opaque type a map
         * literal produces -- there is nothing written down to be more precise
         * about. That is what makes a chained `m["p"][1]` an opaque i8*, which
         * cg_index() hands to the runtime to resolve. */
        Type *ot = infer_node_type(g, n->as.index.obj);
        if (ot && ot->kind == TY_LIST)
            return ot->elem && ot->elem->kind != TY_ANY ? ot->elem : any_type();
        return type_anon_struct();
    }
    case N_MAP_LIT: {
        /* Keep the literal's key -> value-type shape, mirroring the checker's
         * copy: get(m, "k") dispatches its runtime getter on the value type,
         * and a map literal is the only place that type is recoverable. A
         * value whose own type cannot be inferred lands as `any`. */
        Type *at = type_anon_struct();
        for (int i = 0; i < n->as.map.count; i++) {
            Type *vt = infer_node_type(g, n->as.map.vals[i]);
            type_add_member(at, n->as.map.keys[i], vt ? vt : any_type());
        }
        return at;
    }
    case N_STRUCT_UPDATE: {
        /* `{ base with k: v, ... }` — the result type mirrors the base's
         * shape for slot typing: a named struct keeps its declared schema, a
         * map becomes a fresh anonymous struct (like N_MAP_LIT). The typecheck
         * pass already validated the overrides, so only the slot type matters
         * here. */
        Type *bt = infer_node_type(g, n->as.supd.base);
        if (bt && bt->kind == TY_STRUCT && bt->name)
            return bt;
        return type_anon_struct();
    }
    case N_MEMBER:  return member_field_type(g, n);
    case N_LIST_LIT: {
        /* The element type of a list literal is read off the literal itself:
         * a value's own type is only ever spelled `i8*`, so without this a
         * `for (x in xs)` would see list<any> — and `any` has no spelling, so
         * the iteration variable would be rejected as untypable. */
        Type *et = infer_list_elem(g, n);
        return type_list(et ? et : any_type());
    }
    case N_BINARY: {
        /* `/` is float division even on two integers (the interpreter agrees),
         * so it widens both operands — the emitter does the same. Comparisons
         * and the two logical operators are the only bool producers here. */
        Op op = n->as.binary.op;
        switch (op) {
        case OP_EQ: case OP_NE: case OP_LT: case OP_LE:
        case OP_GT: case OP_GE: case OP_AND: case OP_OR:
            return type_prim(TY_BOOL);
        /* `/` widens to float even on two integers — the emitter converts both
         * operands with sitofp and divides as double. */
        case OP_DIV: return type_prim(TY_FLOAT);
        case OP_MOD: {
            Type *l = infer_node_type(g, n->as.binary.left);
            return l ? l : infer_node_type(g, n->as.binary.right);
        }
        /* Bitwise operators — P1-7, shift 中缀 2026-11-04 自 lume e75d836
         * 移植。Both operands are int and the result is int, regardless of any
         * any-typed operand on either side. */
        case OP_SHL: case OP_SHR: case OP_BITAND: case OP_BITOR: case OP_BITXOR:
            return type_prim(TY_INT);
        default: {
            Type *l = infer_node_type(g, n->as.binary.left);
            Type *r = infer_node_type(g, n->as.binary.right);
            if (l && r && (l->kind == TY_FLOAT || r->kind == TY_FLOAT))
                return type_prim(TY_FLOAT);
            if (l && r && (l->kind == TY_STRING || r->kind == TY_STRING))
                return type_prim(TY_STRING);
            return (l ? l : r);
        }
        }
    }
    case N_UNARY:
        /* `!x` is bool; `-x` keeps its operand's type. */
        return n->as.unary.op == OP_NOT ? type_prim(TY_BOOL)
                                        : infer_node_type(g, n->as.unary.operand);
    case N_TERNARY: {
        /* 与 typecheck_expr.c 同一套统一规则：同型→它，int/float 混合→
         * float，任一 any/未知→any。文本与 libLLVM 两后端都拿它给结果
         * alloca 定型，所以这里必须能答出来。 */
        Type *tt = infer_node_type(g, n->as.ternary.then);
        Type *et = infer_node_type(g, n->as.ternary.els);
        if (!tt || !et || tt->kind == TY_ANY || et->kind == TY_ANY)
            return any_type();
        if (tt->kind == et->kind)
            return tt;
        bool t_num = tt->kind == TY_INT || tt->kind == TY_FLOAT;
        bool e_num = et->kind == TY_INT || et->kind == TY_FLOAT;
        if (t_num && e_num)
            return type_prim(TY_FLOAT);
        return NULL;
    }
    case N_CTOR:
        /* 构造值的类型 = 它的 enum（resolve_ctors 盖了 ename）。 TY_ENUM
         * 的 IR 拼写是 i8*（值即标签 map），见 codegen_types.c。 */
        return n->as.ctor.ename ? type_enum(n->as.ctor.ename) : NULL;
    case N_MATCH: {
        /* 臂体按三元的统一规则收拢——scrutinee 的类型不影响结果槽。臂内
         * 绑定只在它自己的臂里可见：推断窗口内压进 arm_scope，臂与臂之间
         * 截断回 saved（嵌套 match 因此仍能看见外层臂的绑定），最外层
         * match 收尾时统一释放。 */
        int saved = g->arm_scope.n;
        Type *result = NULL;
        for (int i = 0; i < n->as.matchn.armc; i++) {
            MatchArm *arm = &n->as.matchn.arms[i];
            arm_scope_truncate(g, saved);   /* drop the previous arm's binds */
            /* the arm's single binding set: the checker guarantees every
             * alternative binds the same names with the same types, so the
             * first pattern's stamps describe them all */
            MatchPat *p0 = &arm->pats[0];
            for (int b = 0; b < p0->bindc; b++)
                arm_scope_push(g, p0->binds[b],
                               p0->vfield_types ? p0->vfield_types[b] : NULL);
            Type *bt = infer_node_type(g, arm->body);
            /* An arm whose type cannot be read statically (a builtin call
             * like str(n), say) is skipped, not fatal: the arm's real type
             * exists at emit time, and one concrete arm among them still
             * fixes the result slot. Only an explicit `any` arm (a value
             * that IS untyped) widens the whole match. */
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
    case N_ASSIGN:
        /* An assignment expression yields the *target*, which is what `for
         * (i = 0; ...)` and `a = b` want to carry. */
        return infer_node_type(g, n->as.assign.value);
    case N_ASSIGN_MEMBER:
        return infer_node_type(g, n->as.assign_mem.value);
    default:
        return NULL;
    }
}

