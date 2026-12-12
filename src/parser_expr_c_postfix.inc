/* 三元前瞻：当前位置是 `?`（call 后缀处的传播/三元歧义）。向后扫描——
 * 在遇到 `;`/EOF、深度回落到 0 以下的闭括号、或 depth 0 的 `,` 之前，
 * 存在 depth 0 的配对 `:` 则这是三元运算符（条件 ?: 结果）。`?` 后紧跟
 * `:` 也按传播处理（三元中段不能为空）。
 *
 * 消歧主规则是**贴邻**：`f()?` 紧贴（无空白）一律传播；`f() ? a : b`
 * 空格分隔时再看冒号前瞻。token 流上 `f()? - 1` 与 `f() ? -1 : x` 本征
 * 不可区分，贴邻给了确定解，也让传播与三元自由连用
 * （`divide(8,2)? > 3 ? "big" : "small"`）。已知极限：空格分隔且无配对
 * 冒号的 `f() ? - 1` 会按传播兜底（本就不是合法三元）。 */
static bool ternary_colon_ahead(Parser *p)
{
    size_t save = p->pos; /* 指向 '?' */
    advance(p);           /* 跳过 '?' */
    if (check(p, TOK_COLON)) { p->pos = save; return false; }
    int depth = 0;
    bool found = false;
    while (!at_end(p)) {
        Token t = peek(p);
        if (t.type == TOK_SEMI) break;
        if (t.type == TOK_LPAREN || t.type == TOK_LBRACE ||
            t.type == TOK_LBRACKET) {
            depth++;
        } else if (t.type == TOK_RPAREN || t.type == TOK_RBRACE ||
                   t.type == TOK_RBRACKET) {
            if (depth == 0) break;
            depth--;
        } else if (t.type == TOK_COMMA && depth == 0) {
            break;
        } else if (t.type == TOK_COLON && depth == 0) {
            found = true;
            break;
        }
        advance(p);
    }
    p->pos = save;
    return found;
}

/* `{ |a, b| body }` — the trailing-closure form, reached only when the
 * caller proved by lookahead that `{` is followed by `|`. The body is a
 * statement sequence whose final expression (the one with no trailing
 * `;`) becomes the closure's value, exactly like a Rust block: a trailing
 * `;` discards it. Parameters are plain names — types come from inference,
 * exactly as in the arrow form. Folds into an ordinary N_FUNC_LIT, so the
 * checker and both emitters never learn that trailing closures exist. */
static Node *parse_trailing_closure(Parser *p) {
    size_t line = peek(p).line;
    char **names = NULL;
    Type **types = NULL;
    int arity = 0;
    advance(p);                       /* { */
    if (check(p, TOK_OR)) {
        /* `{ || body }` — zero parameters. The lexer fused the two pipes
         * into one `||` (TOK_OR) token, so this is both the opening and
         * the closing delimiter at once. */
        advance(p);
    } else {
        if (!expect(p, TOK_PIPE)) goto fail;
        if (!check(p, TOK_PIPE)) {
            for (;;) {
                if (!check(p, TOK_IDENT)) {
                    perror_at(p, peek(p).line,
                              "trailing closure parameters must be plain names "
                              "('{ |a, b| body }')", NULL);
                    goto fail;
                }
                Token nm = peek(p);
                advance(p);
                names = arena_grow(names, sizeof(char *) * (size_t)arity,
                                   sizeof(char *) * ((size_t)arity + 1));
                types = arena_grow(types, sizeof(Type *) * (size_t)arity,
                                   sizeof(Type *) * ((size_t)arity + 1));
                names[arity] = ident_name(p, nm);
                types[arity] = NULL;
                /* Optional `: type`, same as the arrow form — the native
                 * backends need a known element type when the callee's own
                 * signature left the lambda's parameters unconstrained. */
                if (match(p, TOK_COLON)) {
                    types[arity] = parse_type(p);
                    if (!types[arity]) return NULL;
                }
                arity++;
                if (!match(p, TOK_COMMA)) break;
                if (check(p, TOK_PIPE)) break;   /* trailing comma */
            }
        }
        if (!expect(p, TOK_PIPE)) goto fail;
    }

    Node *blk = nalloc(N_BLOCK, line);
    blk->as.block.stmts = NULL;
    blk->as.block.count = 0;
    while (!check(p, TOK_RBRACE) && !at_end(p)) {
        /* Dispatch on the first token instead of probing with save/restore:
         * an abandoned probe subtree would be dead arena weight until the
         * next arena_reset. Only tokens that can *only*
         * start an expression take the expression path; every statement
         * keyword (let/if/while/for/return/func/...) goes to parse_statement,
         * so the body accepts the same statements a plain block does. */
        TokenType t = peek(p).type;
        bool expr_only = t == TOK_IDENT || t == TOK_NUMBER ||
                         t == TOK_STRING || t == TOK_ISTR ||
                         t == TOK_TRUE || t == TOK_FALSE || t == TOK_NULL ||
                         t == TOK_LPAREN || t == TOK_LBRACKET ||
                         t == TOK_MINUS || t == TOK_NOT || t == TOK_MATCH;
        if (expr_only) {
            Node *e = parse_expression(p);
            if (!e) goto fail;
            if (match(p, TOK_SEMI)) {
                /* statement position: `e;` runs for effect */
                Node *es = nalloc(N_EXPR_STMT, e->line);
                es->as.expr_stmt.expr = e;
                blk->as.block.stmts = arena_grow(blk->as.block.stmts,
                        sizeof(Node *) * (size_t)blk->as.block.count,
                        sizeof(Node *) * ((size_t)blk->as.block.count + 1));
                blk->as.block.stmts[blk->as.block.count++] = es;
                continue;
            }
            /* no `;` — the closure's value: an implicit return */
            Node *ret = nalloc(N_RETURN, e->line);
            ret->as.ret.expr = e;
            blk->as.block.stmts = arena_grow(blk->as.block.stmts,
                    sizeof(Node *) * (size_t)blk->as.block.count,
                    sizeof(Node *) * ((size_t)blk->as.block.count + 1));
            blk->as.block.stmts[blk->as.block.count++] = ret;
            break;
        }
        Node *s = parse_statement(p);
        if (!s) goto fail;
        blk->as.block.stmts = arena_grow(blk->as.block.stmts,
                sizeof(Node *) * (size_t)blk->as.block.count,
                sizeof(Node *) * ((size_t)blk->as.block.count + 1));
        blk->as.block.stmts[blk->as.block.count++] = s;
    }
    if (!expect(p, TOK_RBRACE)) goto fail;

    Node *n = nalloc(N_FUNC_LIT, line);
    n->as.funclit.names = names;
    n->as.funclit.param_types = types;
    n->as.funclit.arity = arity;
    n->as.funclit.ret = NULL;
    n->as.funclit.body = blk;
    return n;
fail:
    /* the partial closure is arena memory — abandoned, not freed */
    return NULL;
}

static Node *parse_postfix_impl(Parser *p);

Node *parse_postfix(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_postfix_impl(p);
    p->depth--;
    return n;
}

static Node *parse_postfix_impl(Parser *p) {
    Node *n = parse_primary(p);
    if (!n) return NULL;
    while (true) {
        if (match(p, TOK_LPAREN)) {
            Node *args = nalloc(N_LIST_LIT, previous_line(p));
            args->as.list.items = NULL;
            args->as.list.count = 0;
            if (!check(p, TOK_RPAREN)) {
                for (;;) {
                    Node *e = parse_expression(p);
                    if (!e) return NULL;
                    args->as.list.items = arena_grow(args->as.list.items,
                                                  sizeof(Node *) * (size_t)args->as.list.count,
                                                  sizeof(Node *) * ((size_t)args->as.list.count + 1));
                    args->as.list.items[args->as.list.count++] = e;
                    if (!match(p, TOK_COMMA)) break;
                    if (check(p, TOK_RPAREN)) break; /* trailing comma */
                }
            }
            if (!expect(p, TOK_RPAREN)) return NULL;
            Node *call = nalloc(N_CALL, previous_line(p));
            call->as.call.callee = n;
            call->as.call.args = args->as.list.items;
            call->as.call.argc = args->as.list.count;
            call->as.call.propagate = false;
            /* The items array now belongs to call; the list shell stays —
             * arena memory is never freed individually. */
            /* `?` 歧义裁决（贴邻优先）：`f()?` 紧贴 → Result 传播；空格
             * 分隔时做冒号前瞻——有配对冒号 → 三元，`?` 不消费、留给
             * parse_ternary（此处的 `?` 后不可能跟 `(`/`.`/`[` 链，提前
             * 返回安全）；无配对冒号 → 兜底按传播。 */
            if (check(p, TOK_QUESTION)) {
                Token qtok = peek(p);
                Token prev = p->toks[p->pos - 1];
                bool adjacent = qtok.line == prev.line &&
                                qtok.start == prev.start + prev.length;
                if (adjacent) {
                    advance(p);
                    call->as.call.propagate = true;
                } else if (ternary_colon_ahead(p)) {
                    n = call;
                    return n;
                } else {
                    advance(p);
                    call->as.call.propagate = true;
                }
            }
            /* Trailing closure: `f(args) { |x| body }` — sugar for passing
             * the closure as one more argument. Recognised by pure lookahead
             * (`{` followed by `|`, or by `||` which the lexer fuses into one
             * TOK_OR token for the zero-parameter form), which no other
             * construct can produce: a map literal's first token is a key, a
             * struct update starts with the base name, and no statement or
             * match arm starts with `|`. That is what keeps `if (f()) { ... }`
             * and `match (f()) { ... }` intact — their braces are followed by
             * a statement or a pattern, never `|`. */
            if (check(p, TOK_LBRACE) &&
                (peek2(p).type == TOK_PIPE || peek2(p).type == TOK_OR)) {
                Node *clo = parse_trailing_closure(p);
                if (!clo) return NULL;
                call->as.call.args = arena_grow(call->as.call.args,
                        sizeof(Node *) * (size_t)call->as.call.argc,
                        sizeof(Node *) * ((size_t)call->as.call.argc + 1));
                call->as.call.args[call->as.call.argc++] = clo;
            }
            n = call;
        } else if (match(p, TOK_DOT)) {
            Token f = peek(p);
            bool is_int_idx = (f.type == TOK_NUMBER && f.is_int);
            if (!is_field_token(f.type) && !is_int_idx) {
                perror_at(p, f.line, "expected field name after '.'", NULL);
                return NULL;
            }
            advance(p);
            char *fname;
            if (is_int_idx) {
                /* tuple index: `p.0` / `p.1` read the positional fields
                 * `_0` / `_1` of the struct a tuple is (numbers are
                 * TOK_NUMBER with is_int, not a dedicated TOK_INT). */
                size_t need = (size_t)f.length + 2;
                fname = arena_alloc(need);
                fname[0] = '_';
                memcpy(fname + 1, f.start, (size_t)f.length);
                fname[f.length + 1] = '\0';
            } else {
                fname = ident_name(p, f);
            }
            Node *member = nalloc(N_MEMBER, f.line);
            member->as.member.obj = n;
            member->as.member.name = fname;
            n = member;
        } else if (check(p, TOK_LBRACKET)) {
            /* `m["k"]` / `l[0]`. A postfix loop rather than part of parse_primary
             * so it chains: `m["a"][0]`, `rows[i]["name"]`. The index is a full
             * expression, not a literal, because the key is usually a variable
             * and `m[k]` is the case worth having. */
            Token br = peek(p);
            advance(p);
            Node *ix = parse_expression(p);
            if (!ix) return NULL;
            if (!expect(p, TOK_RBRACKET)) return NULL;
            Node *index = nalloc(N_INDEX, br.line);
            index->as.index.obj = n;
            index->as.index.index = ix;
            n = index;
        } else {
            break;
        }
    }
    return n;
}

