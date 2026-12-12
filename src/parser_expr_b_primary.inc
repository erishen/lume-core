static Node *parse_ternary(Parser *p);

static Node *parse_primary_impl(Parser *p);

Node *parse_primary(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_primary_impl(p);
    p->depth--;
    return n;
}

static Node *parse_primary_impl(Parser *p) {
    Token t = peek(p);

    if (t.type == TOK_NUMBER) {
        advance(p);
        Node *n = nalloc(N_LITERAL, t.line);
        n->as.lit.kind = LIT_NUM;
        /* The lexer already classified the literal (it had to, to pick
         * strtoll over strtod) and carries the i64 value intact, so this no
         * longer re-derives floatness from the text nor squeezes the integer
         * through a double. */
        n->as.lit.is_float = t.is_int == 0;
        n->as.lit.inum = t.inum;
        n->as.lit.num = t.num;
        n->as.lit.neg_min = t.neg_min;
        return n;
    }
    if (t.type == TOK_STRING) {
        advance(p);
        /* JS-style adjacent string literals: "a" "b" is "ab". Merge the
         * quote-inclusive spans here; the combined literal unescapes at
         * eval time like any other, so \" and \\n inside either part keep
         * their meaning across the join. */
        size_t mlen = (size_t)t.length;
        char *merged = arena_strndup(t.start, mlen);
        while (peek(p).type == TOK_STRING) {
            Token u = peek(p);
            advance(p);
            size_t inner = (size_t)u.length - 2; /* drop u's quotes */
            size_t nlen = mlen - 1 + inner + 1;
            merged = arena_grow(merged, mlen, nlen + 1);
            memcpy(merged + mlen - 1, u.start + 1, inner); /* overwrite our closing quote */
            mlen = nlen;
            merged[mlen - 1] = '"';
            merged[mlen] = '\0';
        }
        Node *n = nalloc(N_LITERAL, t.line);
        n->as.lit.kind = LIT_STR;
        n->as.lit.text = merged; /* includes quotes; unescaped at eval */
        n->as.lit.len = mlen;
        return n;
    }
    if (t.type == TOK_ISTR) {
        /* s!"..." — the lexer scanned the segments; desugar to str()+concat.
         * The token's payload stays owned by the token sweep (parse_program
         * frees every token's istr), so nothing is released here. */
        advance(p);
        return istr_build(p, t);
    }
    if (t.type == TOK_TRUE || t.type == TOK_FALSE || t.type == TOK_NULL) {
        advance(p);
        Node *n = nalloc(N_LITERAL, t.line);
        n->as.lit.kind = (t.type == TOK_TRUE) ? LIT_TRUE
                       : (t.type == TOK_FALSE) ? LIT_FALSE : LIT_NULL;
        return n;
    }
    if (t.type == TOK_LPAREN) {
        /* `(a, b) => { ... }`: arrow-function params. Probe parse_params and
         * roll back to a plain grouped expression when the next token isn't
         * `=>` (e.g. `(a) * 3` or `if ((a))`). */
        size_t save_pos = p->pos;
        bool err_was_empty = !p->errbuf[0];
        char **arrow_names = NULL;
        Type **arrow_types = NULL;
        Node **arrow_defaults = NULL;
        int arrow_arity = 0;
        int arrow_required = 0;
        if (parse_params(p, &arrow_names, &arrow_types, &arrow_defaults,
                         &arrow_arity, &arrow_required) &&
            check(p, TOK_ARROW)) {
            advance(p); /* consume `=>` */
            Node *n = nalloc(N_FUNC_LIT, t.line);
            n->as.funclit.names = arrow_names;
            n->as.funclit.param_types = arrow_types;
            n->as.funclit.defaults = arrow_defaults;
            n->as.funclit.arity = arrow_arity;
            n->as.funclit.required = arrow_required;
            n->as.funclit.ret = NULL;    /* arrows carry no return annotation */
            if (check(p, TOK_LBRACE)) {
                n->as.funclit.body = parse_block(p);  /* `=> { ... }` 块体 */
            } else {
                /* `=> expr` 表达式体: 隐式 return, 合成 { return expr; }。
                 * 注意 `=> {` 一律按块体(与 map 字面量体的歧义按 block 优先,
                 * 想返回 map 字面量写 `=> ({...})` 即可)。 */
                Node *expr = parse_expression(p);
                if (!expr) return NULL;
                Node *ret = nalloc(N_RETURN, expr->line);
                ret->as.ret.expr = expr;
                n->as.funclit.body = nalloc(N_BLOCK, expr->line);
                n->as.funclit.body->as.block.stmts =
                    arena_alloc(sizeof(Node *));
                n->as.funclit.body->as.block.stmts[0] = ret;
                n->as.funclit.body->as.block.count = 1;
            }
            if (!n->as.funclit.body) return NULL;
            return n;
        }
        /* Not an arrow function: abandon the probe (arena memory) and
         * re-parse as grouping. */
        p->pos = save_pos;
        if (err_was_empty) p->errbuf[0] = '\0';
        advance(p);
        Node *e = parse_expression(p);
        if (!e) return NULL;
        if (check(p, TOK_COMMA)) {
            /* Tuple literal `(a, b, ...)`: an anonymous struct with
             * positional fields `_0`, `_1`, ... A struct in lume is just a
             * map literal whose keys are identifiers (see N_LET_PAT's
             * tuple destructuring and the destructuring tests), so we build
             * an N_MAP_LIT with auto-numbered identifier keys. `(a)` with no
             * comma stays a plain grouped expression; `(a,)` is a 1-tuple. */
            Node **items = NULL;
            int count = 0;
            items = arena_grow(items, 0, sizeof(Node *));
            items[count++] = e;
            for (;;) {
                if (!match(p, TOK_COMMA)) break;
                if (check(p, TOK_RPAREN)) break;   /* trailing comma */
                Node *it = parse_expression(p);
                if (!it) return NULL;
                items = arena_grow(items, sizeof(Node *) * (size_t)count,
                                   sizeof(Node *) * ((size_t)count + 1));
                items[count++] = it;
            }
            if (!expect(p, TOK_RPAREN)) return NULL;
            Node *n = nalloc(N_MAP_LIT, t.line);
            n->as.map.keys = arena_alloc(sizeof(char *) * (size_t)count);
            n->as.map.vals = arena_alloc(sizeof(Node *) * (size_t)count);
            n->as.map.count = count;
            n->as.map.is_tuple = true;
            for (int i = 0; i < count; i++) {
                char fbuf[16];
                snprintf(fbuf, sizeof fbuf, "_%d", i);
                n->as.map.keys[i] = dupcstr(fbuf);
                n->as.map.vals[i] = items[i];
            }
            return n;
        }
        if (!expect(p, TOK_RPAREN)) return NULL;
        return e;
    }
    if (t.type == TOK_LBRACE) {
        /* `{ ... }` is a map literal or a structure update, decided by pure
         * lookahead (no rollback, so no abandoned nodes): a map's first token
         * is a key (ident or string), and a key is never followed by `with`,
         * `(`, `.` or `[`. `{ p with ... }` / `{ f(x) with ... }` /
         * `{ {..} with ... }` therefore take the update path, while every map
         * spelling — including bare-ident keys — keeps the literal path and
         * its existing diagnostics. */
        Token t1 = p->toks[p->pos + 1]; /* first token after `{`; the array is
                                         * EOF-terminated, so this is in range */
        Token t2 = t1.type != TOK_EOF ? p->toks[p->pos + 2] : t1;
        bool is_update;
        if (t1.type == TOK_RBRACE)
            is_update = false;                       /* {} empty map literal */
        else if (t1.type == TOK_STRING)
            is_update = false;                       /* {"k": v} */
        else if (t1.type == TOK_IDENT && t2.type == TOK_IDENT &&
                 t2.length == 4 && strncmp(t2.start, "with", 4) == 0)
            is_update = true;                        /* { p with ... } */
        else if (t1.type == TOK_IDENT && t2.type == TOK_COLON)
            is_update = false;                       /* { k: v } bare key */
        else if (t1.type == TOK_IDENT &&
                 (t2.type == TOK_LPAREN || t2.type == TOK_DOT ||
                  t2.type == TOK_LBRACKET))
            is_update = true;                        /* { f(x) with ... } */
        else if (is_field_token(t1.type))
            is_update = false;                       /* map: { k, ... } error */
        else
            is_update = true;                        /* { (e) with ... } etc */

        if (is_update) {
            advance(p); /* consume `{` */
            Node *base = parse_expression(p);
            if (!base) return NULL;
            return parse_struct_update(p, base, t.line);
        }

        /* map literal */
        advance(p);
        Node *n = nalloc(N_MAP_LIT, t.line);
        n->as.map.keys = NULL;
        n->as.map.vals = NULL;
        n->as.map.count = 0;
        while (!check(p, TOK_RBRACE) && !at_end(p)) {
            if (!is_field_token(peek(p).type)) {
                perror_at(p, peek(p).line, "expected map key (name or string)", NULL);
                return NULL;
            }
            Token k = peek(p);
            advance(p);
            if (!expect(p, TOK_COLON)) return NULL;
            Node *v = parse_expression(p);
            if (!v) return NULL;
            n->as.map.keys = arena_grow(n->as.map.keys,
                                        sizeof(char *) * (size_t)n->as.map.count,
                                        sizeof(char *) * ((size_t)n->as.map.count + 1));
            n->as.map.vals = arena_grow(n->as.map.vals,
                                        sizeof(Node *) * (size_t)n->as.map.count,
                                        sizeof(Node *) * ((size_t)n->as.map.count + 1));
            n->as.map.keys[n->as.map.count] = ident_name(p, k);
            n->as.map.vals[n->as.map.count] = v;
            n->as.map.count++;
            if (!match(p, TOK_COMMA)) break;
            if (check(p, TOK_RBRACE)) break; /* trailing comma */
        }
        if (!expect(p, TOK_RBRACE)) return NULL;
        return n;
    }
    if (t.type == TOK_LBRACKET) {
        advance(p);
        Node *n = nalloc(N_LIST_LIT, t.line);
        n->as.list.items = NULL;
        n->as.list.count = 0;
        while (!check(p, TOK_RBRACKET) && !at_end(p)) {
            Node *e = parse_expression(p);
            if (!e) return NULL;
            n->as.list.items = arena_grow(n->as.list.items,
                                          sizeof(Node *) * (size_t)n->as.list.count,
                                          sizeof(Node *) * ((size_t)n->as.list.count + 1));
            n->as.list.items[n->as.list.count++] = e;
            if (!match(p, TOK_COMMA)) break;
            if (check(p, TOK_RBRACKET)) break;
        }
        if (!expect(p, TOK_RBRACKET)) return NULL;
        return n;
    }
    if (t.type == TOK_FUNC) {
        size_t line = t.line;
        advance(p);
        return parse_func_literal(p, line);
    }
    if (t.type == TOK_MATCH) {
        /* match (scrutinee) { Pattern [| Pattern] [if guard] => expr, ... }
         * An expression, not a statement — it carries a value like the
         * ternary does. Arms are comma-separated; the trailing comma is
         * allowed. `_` is the catch-all pattern (binds forbidden). */
        advance(p);
        if (!expect(p, TOK_LPAREN)) return NULL;
        Node *scrutinee = parse_expression(p);
        if (!scrutinee) return NULL;
        if (!expect(p, TOK_RPAREN)) return NULL;
        if (!expect(p, TOK_LBRACE)) return NULL;
        Node *n = nalloc(N_MATCH, t.line);
        n->as.matchn.scrutinee = scrutinee;
        n->as.matchn.arms = NULL;
        n->as.matchn.armc = 0;
        if (check(p, TOK_RBRACE)) {
            perror_at(p, peek(p).line, "match needs at least one arm", NULL);
            return NULL;
        }
        while (!check(p, TOK_RBRACE) && !at_end(p)) {
            size_t pline = peek(p).line;
            MatchPat *pats = NULL;
            int patc = 0;
            if (!parse_patterns(p, &pats, &patc)) return NULL;
            /* Optional guard: `if cond` after the pattern list, before `=>`.
             * The expression parser stops at `=>` (not a binary operator),
             * so no lookahead games are needed. */
            Node *guard = NULL;
            if (match(p, TOK_IF)) {
                guard = parse_expression(p);
                if (!guard) return NULL;
            }
            if (!expect(p, TOK_ARROW)) return NULL;
            Node *body = parse_expression(p);
            if (!body) return NULL;
            n->as.matchn.arms = arena_grow(n->as.matchn.arms,
                    sizeof(MatchArm) * (size_t)n->as.matchn.armc,
                    sizeof(MatchArm) * ((size_t)n->as.matchn.armc + 1));
            MatchArm *arm = &n->as.matchn.arms[n->as.matchn.armc];
            memset(arm, 0, sizeof *arm);
            arm->pats = pats;
            arm->patc = patc;
            arm->guard = guard;
            arm->body = body;
            arm->line = pline;
            n->as.matchn.armc++;
            if (!match(p, TOK_COMMA)) break;
            if (check(p, TOK_RBRACE)) break; /* trailing comma */
        }
        if (!expect(p, TOK_RBRACE)) return NULL;   /* no live pats: the last
                                                    * arm was already attached */
        return n;
    }
    if (t.type == TOK_IF) {
        /* `if (cond) expr else expr` in expression position — the Lean
         * if-then-else. Folded onto the very same N_TERNARY the `? :`
         * operator builds, so the checker and all three emitters reuse the
         * ternary path verbatim: only the taken branch is evaluated, and the
         * branch types unify under the ternary rules (same type -> that type;
         * int/float mix -> float; anything else is a type error).
         *
         * The else is required: without it the false branch has no value, the
         * same reason a bare `c ? a` is not a ternary. else-if chains fold to
         * the right exactly like `a ? b : c ? d : e`.
         *
         * No braces: `{` already means a map literal / structure update in
         * expression position, so `if (c) { 1 } else { 2 }` would be ambiguous.
         * The statement form `if (cond) { ... }` in parse_statement() keeps
         * its braces and stays a statement (it needs no else either). */
        advance(p);
        if (!expect(p, TOK_LPAREN)) return NULL;
        Node *cond = parse_expression(p);
        if (!cond) return NULL;
        if (!expect(p, TOK_RPAREN)) return NULL;
        Node *then_e = parse_expression(p);
        if (!then_e) return NULL;
        if (!check(p, TOK_ELSE)) {
            perror_at(p, peek(p).line,
                      "an if-expression needs an else branch", NULL);
            return NULL;
        }
        advance(p); /* consume `else` */
        Node *els_e = parse_ternary(p);   /* right-assoc: else-if chains */
        if (!els_e) return NULL;
        Node *n = nalloc(N_TERNARY, t.line);
        n->as.ternary.cond = cond;
        n->as.ternary.then = then_e;
        n->as.ternary.els  = els_e;
        return n;
    }
    if (t.type == TOK_LET) {
        /* `let x = e1 in e2` in expression position — Lean's let-in. The
         * binding is visible only inside e2, and e2 is the expression's
         * value. Statement position never reaches here (parse_statement
         * claims a leading `let` first and ends a plain binding with `;`);
         * this path fires where an expression may start, e.g. call
         * arguments, return values, match-arm bodies, grouped operands.
         * The body is a full expression, so it extends as far right as
         * possible: `let x = 1 in x + f(x)` puts both operands inside. */
        advance(p);
        if (!check(p, TOK_IDENT)) {
            perror_at(p, peek(p).line, "expected a name after 'let'", NULL);
            return NULL;
        }
        Token name = peek(p);
        advance(p);
        Type *annot = NULL;
        if (match(p, TOK_COLON)) {
            annot = parse_type(p);
            if (!annot) return NULL;
        }
        if (!expect(p, TOK_EQ)) return NULL;
        Node *init = parse_expression(p);
        if (!init) return NULL;
        if (!check(p, TOK_IN)) {
            perror_at(p, peek(p).line,
                      "a let-expression needs 'in' (a statement let ends with ';')",
                      NULL);
            return NULL;
        }
        advance(p); /* consume `in` */
        Node *body = parse_expression(p);
        if (!body) return NULL;
        Node *n = nalloc(N_LET_EXPR, t.line);
        n->as.letx.name = ident_name(p, name);
        n->as.letx.annot = annot;
        n->as.letx.init = init;
        n->as.letx.body = body;
        return n;
    }
    if (t.type == TOK_IDENT || t.type == TOK_TYPE || t.type == TOK_INT ||
        t.type == TOK_FLOAT || t.type == TOK_KW_STRING || t.type == TOK_BOOL ||
        t.type == TOK_RESULT || is_method_keyword(t.type)) {
        advance(p);
        Node *n = nalloc(N_VAR, t.line);
        n->as.var.name = ident_name(p, t);
        return n;
    }

    perror_at(p, t.line, "unexpected token '%s' in expression",
              token_type_name(t.type));
    return NULL;
}

