        /* json()/stringify() serialize to a JSON string. json(str) means
         * parse: the result is a tagged-any tree (a boxed LumeSlot*, see
         * src/rt.c), readable through get/len/str/for-in. Kept in step
         * with llvm_cg_scan.inc's copy. */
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
         * NULL — the explicit-annotation path then applies. */
        if (strcmp(name, "get") == 0 && n->as.call.argc >= 2) {
            Type *mt = infer_node_type(g, n->as.call.args[0]);
            /* A tagged-any receiver (a json() parse) has no static shape:
             * the result follows the default, or is `any` without one.
             * Kept in step with llvm_cg_scan.inc. */
            if (mt && mt->kind == TY_ANY) {
                if (n->as.call.argc == 3)
                    return infer_node_type(g, n->as.call.args[2]);
                return any_type();
            }
            if (mt && mt->kind == TY_LIST) {
                /* get(list, idx): a list read yields its element type. An
                 * `any` element (a str_match / json row) stays any — the
                 * runtime read is a boxed slot. Kept in step with
                 * llvm_cg_scan.inc. */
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
            return NULL;
        }

        Sig *s = sig_find(&g->sigs, name);
        if (s) {
            /* `f()?` is not a Result -- it is the `ok` payload, so the slot
             * has to be typed from that. Reading the callee's declared return
             * type instead alloca'd an i8* for an int payload, and the
             * store/load pair disagreed on the type: `store i64 %c10, i64*
             * %lv_v` into an `i8*` slot, which clang assembles and the program
             * then segfaults on. */
            if (n->as.call.propagate) return s->ret ? s->ret->elem : NULL;
            return s->ret;
        }
        /* Native builtin (cos / sqrt / abs / min / ...): its return type is
         * known from the Bi table, so `let x = cos(...)` infers without an
         * annotation — 语言演进提案 P1-1. Local / imported functions are
         * handled by the sig_find above; this only fills the gap the
         * hardcoded builtin list in this function leaves (trig / hyperbolic /
         * polymorphic abs/min/max). Falls back to NULL (annotation required)
         * when the first argument's type is unknown. */
        return builtin_infer_ret(name, n->as.call.argc >= 1
                                     ? infer_node_type(g, n->as.call.args[0])
                                     : NULL);
    }
