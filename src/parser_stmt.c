/* 语句级解析:parse_statement——从 parser.c 拆出(2026-09-27)。
 * 覆盖声明(export/import/let/verbs/return/server/route/tool/type/func)、
 * 控制流(if/while/for/break/continue)与方法简写路由(get/post/...)。 */

#include "parser_internal.h"
#include "arena.h"

/* Build an N_LET_PAT node from parallel fields[]/names[] arrays. The
 * arrays and every string in them are arena-owned (ident_name copies or
 * dupcstr); nothing is released individually anymore. */
static Node *make_let_pat(Parser *p, size_t line, char **fields,
                          char **names, int count, Node *init) {
    (void)p;
    Node *n = nalloc(N_LET_PAT, line);
    n->as.letpat.names = names;
    n->as.letpat.fields = fields;
    n->as.letpat.types = arena_alloc((size_t)count * sizeof(Type *));
    memset(n->as.letpat.types, 0, (size_t)count * sizeof(Type *));
    n->as.letpat.count = count;
    n->as.letpat.init = init;
    return n;
}

/* `let { a, b } = e;` — record destructuring (SPEC §4.12). The pattern is
 * a comma-separated name list; each name binds to the like-named key of
 * e (or to a renamed key via `{ field: bind }`, a Lean record-update-style
 * rename) in the current scope, with e evaluated once. `len`/`length` are
 * refused because on an anonymous map they name the container property, not
 * a key (the same footgun `.len` already is); a named struct that really
 * declares such a field is read through a plain `let` instead. */
static Node *parse_let_pattern(Parser *p, size_t line) {
    advance(p);                       /* { */
    char **names = NULL, **fields = NULL;
    int count = 0;
    if (check(p, TOK_RBRACE)) {
        perror_at(p, peek(p).line,
                  "a destructuring pattern needs at least one name", NULL);
        return NULL;
    }
    for (;;) {
        if (!check(p, TOK_IDENT)) {
            perror_at(p, peek(p).line,
                      "expected a name in the destructuring pattern", NULL);
            goto fail;
        }
        Token fld = peek(p);
        if ((fld.length == 3 && memcmp(fld.start, "len", 3) == 0) ||
            (fld.length == 6 && memcmp(fld.start, "length", 6) == 0)) {
            perror_at(p, fld.line,
                      "'len' is a container property, not a map key — "
                      "choose another name", NULL);
            goto fail;
        }
        advance(p);
        Token nm = fld;               /* bind name defaults to the field */
        if (match(p, TOK_COLON)) {    /* rename form: `field: bind` */
            if (!check(p, TOK_IDENT)) {
                perror_at(p, peek(p).line,
                          "expected a bind name after ':'", NULL);
                goto fail;
            }
            nm = peek(p);
            advance(p);
        }
        for (int i = 0; i < count; i++)
            if (strlen(names[i]) == (size_t)nm.length &&
                memcmp(names[i], nm.start, (size_t)nm.length) == 0) {
                perror_at(p, nm.line, "pattern binds '%s' twice", names[i]);
                goto fail;
            }
        names = arena_grow(names, sizeof(char *) * (size_t)count,
                           sizeof(char *) * ((size_t)count + 1));
        fields = arena_grow(fields, sizeof(char *) * (size_t)count,
                            sizeof(char *) * ((size_t)count + 1));
        names[count] = ident_name(p, nm);
        fields[count] = ident_name(p, fld);
        count++;
        if (!match(p, TOK_COMMA)) break;
    }
    if (!expect(p, TOK_RBRACE)) goto fail;
    if (!expect(p, TOK_EQ)) goto fail;
    Node *init = parse_expression(p);
    if (!init) goto fail;
    if (!expect(p, TOK_SEMI)) goto fail;
    return make_let_pat(p, line, fields, names, count, init);
fail:
    /* the partial pattern is arena memory — abandoned, not freed */
    return NULL;
}

/* `let (x, y) = e;` — tuple destructuring (SPEC §4.13). A tuple is an
 * anonymous struct with positional fields `_0`, `_1`, ... (see the tuple
 * literal in parser_expr.c), so this desugars to a rename N_LET_PAT that
 * binds field `_0` to x, `_1` to y, and so on. Requires >= 1 name. */
static Node *parse_tuple_pattern(Parser *p, size_t line) {
    advance(p);                       /* ( */
    char **names = NULL, **fields = NULL;
    int count = 0;
    for (;;) {
        if (!check(p, TOK_IDENT)) {
            perror_at(p, peek(p).line,
                      "expected a name in the tuple pattern", NULL);
            goto fail;
        }
        Token nm = peek(p);
        if ((nm.length == 3 && memcmp(nm.start, "len", 3) == 0) ||
            (nm.length == 6 && memcmp(nm.start, "length", 6) == 0)) {
            perror_at(p, nm.line,
                      "'len' is a container property, not a tuple slot", NULL);
            goto fail;
        }
        for (int i = 0; i < count; i++)
            if (strlen(names[i]) == (size_t)nm.length &&
                memcmp(names[i], nm.start, (size_t)nm.length) == 0) {
                perror_at(p, nm.line, "pattern binds '%s' twice", names[i]);
                goto fail;
            }
        advance(p);
        char fbuf[16];
        snprintf(fbuf, sizeof fbuf, "_%d", count);
        names = arena_grow(names, sizeof(char *) * (size_t)count,
                           sizeof(char *) * ((size_t)count + 1));
        fields = arena_grow(fields, sizeof(char *) * (size_t)count,
                            sizeof(char *) * ((size_t)count + 1));
        names[count] = ident_name(p, nm);
        fields[count] = dupcstr(fbuf);
        count++;
        if (!match(p, TOK_COMMA)) break;
        if (check(p, TOK_RPAREN)) break;   /* trailing comma */
    }
    if (!expect(p, TOK_RPAREN)) goto fail;
    if (!expect(p, TOK_EQ)) goto fail;
    Node *init = parse_expression(p);
    if (!init) goto fail;
    if (!expect(p, TOK_SEMI)) goto fail;
    return make_let_pat(p, line, fields, names, count, init);
fail:
    /* the partial pattern is arena memory — abandoned, not freed */
    return NULL;
}

Node *parse_statement(Parser *p) {
    Token t = peek(p);

    if (t.type == TOK_EXPORT) {
        /* `export let|func|type …` — parse the underlying declaration and
         * mark it; the checker/interp publish it into the module's export
         * table. (importers bind `import "x" as ns` to that table.) */
        advance(p);
        TokenType kt = peek(p).type;
        if (kt != TOK_LET && kt != TOK_FUNC && kt != TOK_TYPE) {
            perror_at(p, peek(p).line,
                      "expected 'let', 'func' or 'type' after 'export'", NULL);
            return NULL;
        }
        Node *n = parse_statement(p);
        if (n) n->is_export = true;
        return n;
    }
    if (t.type == TOK_IMPORT) {
        /* import "path/to/lib.lume" as ns;  — top-level only (the loader
         * rejects imports nested anywhere else). */
        advance(p);
        if (!check(p, TOK_STRING)) {
            perror_at(p, peek(p).line,
                      "expected a path string after 'import'", NULL);
            return NULL;
        }
        Token path = peek(p);
        advance(p);
        if (!expect(p, TOK_AS)) return NULL;
        if (!check(p, TOK_IDENT)) {
            perror_at(p, peek(p).line,
                      "expected a namespace name after 'as'", NULL);
            return NULL;
        }
        Token ns = peek(p);
        advance(p);
        if (!expect(p, TOK_SEMI)) return NULL;
        Node *n = nalloc(N_IMPORT, t.line);
        /* keep the raw quoted path (like N_LITERAL strings); the loader
         * unescapes it and resolves it against this file's directory */
        n->as.imp.path = arena_strndup(path.start, (size_t)path.length);
        n->as.imp.ns = ident_name(p, ns);
        return n;
    }
    if (t.type == TOK_LBRACE) {
        return parse_block(p);
    }
    if (t.type == TOK_IF) {
        advance(p);
        if (check(p, TOK_LET)) {
            /* if let Pattern [| Pattern] = expr { then } [else ...]
             * A statement (if is a statement; the ternary is the expression
             * form). Binds live in the then-branch only. No guard form —
             * write a match for that. */
            advance(p);
            size_t pline = peek(p).line;
            MatchPat *pats = NULL;
            int patc = 0;
            if (!parse_patterns(p, &pats, &patc)) return NULL;
            /* free_pat_array is gone with the node_free family: an
             * unattached pattern list is arena memory, abandoned. */
            if (!expect(p, TOK_EQ)) return NULL;
            Node *value = parse_expression(p);
            if (!value) return NULL;
            Node *then = parse_statement(p);
            if (!then) return NULL;
            Node *els = NULL;
            if (match(p, TOK_ELSE)) {
                els = parse_statement(p);
                if (!els) return NULL;
            }
            Node *n = nalloc(N_IF_LET, pline);
            n->as.iflet.pats = pats;
            n->as.iflet.patc = patc;
            n->as.iflet.value = value;
            n->as.iflet.then = then;
            n->as.iflet.els = els;
            return n;
        }
        if (!expect(p, TOK_LPAREN)) return NULL;
        Node *cond = parse_expression(p);
        if (!cond) return NULL;
        if (!expect(p, TOK_RPAREN)) return NULL;
        Node *then = parse_statement(p);
        if (!then) return NULL;
        Node *els = NULL;
        if (match(p, TOK_ELSE)) {
            els = parse_statement(p);
            if (!els) return NULL;
        }
        Node *n = nalloc(N_IF, t.line);
        n->as.ifs.cond = cond;
        n->as.ifs.then = then;
        n->as.ifs.els = els;
        return n;
    }
    if (t.type == TOK_WHILE) {
        advance(p);
        if (!expect(p, TOK_LPAREN)) return NULL;
        Node *cond = parse_expression(p);
        if (!cond) return NULL;
        if (!expect(p, TOK_RPAREN)) return NULL;
        Node *body = parse_statement(p);
        if (!body) return NULL;
        Node *n = nalloc(N_WHILE, t.line);
        n->as.whiles.cond = cond;
        n->as.whiles.body = body;
        return n;
    }
    if (t.type == TOK_FOR) {
        /* for (init; cond; incr) body  — C-style; init may be `let` or an
         * expression, cond/incr optional (`for (;;)`) — and the two for-in
         * forms: `for (x in xs)` / `for (let x in xs)`. */
        advance(p);
        if (!expect(p, TOK_LPAREN)) return NULL;
        Node *n = nalloc(N_FOR, t.line);
        if (check(p, TOK_LET)) {
            /* `let` head: either `let x in xs` (for-in) or `let i = e` (C) */
            advance(p);
            /* HTTP method keywords (head/get/post/...) are only keywords in
             * route-shorthand position (statement level, next tok is a
             * string); as a binding name they are ordinary identifiers
             * (语言演进提案 P0-3: graph 库 BFS 队列指针 let head 曾被误拒). */
            if (!check(p, TOK_IDENT) && !is_method_keyword(peek(p).type)) {
                perror_at(p, peek(p).line, "expected variable name after 'let'", NULL);
                return NULL;
            }
            Token vn = peek(p);
            advance(p);
            if (match(p, TOK_IN)) {
                n->as.fors.is_in = true;
                n->as.fors.var = ident_name(p, vn);
                n->as.fors.iterable = parse_expression(p);
                if (!n->as.fors.iterable) return NULL;
                if (!expect(p, TOK_RPAREN)) return NULL;
                n->as.fors.body = parse_statement(p);
                if (!n->as.fors.body) return NULL;
                return n;
            }
            Node *init = nalloc(N_LET, vn.line);
            init->as.let.name = ident_name(p, vn);
            if (match(p, TOK_COLON)) {
                init->as.let.annot = parse_type(p);
                if (!init->as.let.annot) return NULL;
            }
            if (!expect(p, TOK_EQ)) return NULL;
            init->as.let.init = parse_expression(p);
            if (!init->as.let.init) return NULL;
            n->as.fors.init = init;
            if (!expect(p, TOK_SEMI)) return NULL;
            if (!check(p, TOK_SEMI)) {
                n->as.fors.cond = parse_expression(p);
                if (!n->as.fors.cond) return NULL;
            }
            if (!expect(p, TOK_SEMI)) return NULL;
            if (!check(p, TOK_RPAREN)) {
                Node *incr = nalloc(N_EXPR_STMT, peek(p).line);
                incr->as.expr_stmt.expr = parse_expression(p);
                if (!incr->as.expr_stmt.expr) return NULL;
                n->as.fors.incr = incr;
            }
            if (!expect(p, TOK_RPAREN)) return NULL;
            n->as.fors.body = parse_statement(p);
            if (!n->as.fors.body) return NULL;
            /* P1-3: a classic for owns its init binding (C99 scope). Stamp
             * the init let with the loop's closing line so the native
             * backends' asg_find expires that name after the loop. Without
             * it, `for (let pi = ...)` inside a function kept capturing a
             * later read of the global pi. Same end_line mechanism
             * parse_block uses for P1-9 block scoping. */
            init->as.let.end_line = previous_line(p);
            return n;
        }
        if (check(p, TOK_IDENT) && peek2(p).type == TOK_IN) {
            Token vn = peek(p);
            advance(p);
            advance(p); /* in */
            n->as.fors.is_in = true;
            n->as.fors.var = ident_name(p, vn);
            n->as.fors.iterable = parse_expression(p);
            if (!n->as.fors.iterable) return NULL;
            if (!expect(p, TOK_RPAREN)) return NULL;
            n->as.fors.body = parse_statement(p);
            if (!n->as.fors.body) return NULL;
            return n;
        }
        /* C-style with an expression init (assignment / call / ...) */
        if (!check(p, TOK_SEMI)) {
            Node *init = nalloc(N_EXPR_STMT, peek(p).line);
            init->as.expr_stmt.expr = parse_expression(p);
            if (!init->as.expr_stmt.expr) return NULL;
            n->as.fors.init = init;
        }
        if (!expect(p, TOK_SEMI)) return NULL;
        if (!check(p, TOK_SEMI)) {
            n->as.fors.cond = parse_expression(p);
            if (!n->as.fors.cond) return NULL;
        }
        if (!expect(p, TOK_SEMI)) return NULL;
        if (!check(p, TOK_RPAREN)) {
            Node *incr = nalloc(N_EXPR_STMT, peek(p).line);
            incr->as.expr_stmt.expr = parse_expression(p);
            if (!incr->as.expr_stmt.expr) return NULL;
            n->as.fors.incr = incr;
        }
        if (!expect(p, TOK_RPAREN)) return NULL;
        n->as.fors.body = parse_statement(p);
        if (!n->as.fors.body) return NULL;
        return n;
    }
    if (t.type == TOK_BREAK || t.type == TOK_CONTINUE) {
        TokenType kt = t.type;
        advance(p);
        if (!expect(p, TOK_SEMI)) return NULL;
        return nalloc(kt == TOK_BREAK ? N_BREAK : N_CONTINUE, t.line);
    }
    if (t.type == TOK_LET) {
        advance(p);
        /* `let { a, b } = e;` — a `{` where the bound name would be is a
         * destructuring pattern, not a variable (the name path requires an
         * identifier). */
        if (check(p, TOK_LBRACE))
            return parse_let_pattern(p, t.line);
        if (check(p, TOK_LPAREN))
            return parse_tuple_pattern(p, t.line);
        /* HTTP method keywords are ordinary identifiers as binding names —
         * only the route shorthand (method keyword + string literal) claims
         * them (语言演进提案 P0-3, 2026-11-01). */
        if (!check(p, TOK_IDENT) && !is_method_keyword(peek(p).type)) {
            perror_at(p, peek(p).line, "expected variable name after 'let'", NULL);
            return NULL;
        }
        Token name = peek(p);
        advance(p);
        Type *annot = NULL;
        if (match(p, TOK_COLON)) {
            annot = parse_type(p);
            if (!annot) return NULL;
        }
        /* `let x;` / `let x: T;` — 无初始化声明(类型 any 或 annot, 运行时 null);
         * `let x = e;` 常规绑定; `let x = e1 in e2` 表达式形式需初始化。 */
        Node *init = NULL;
        if (match(p, TOK_EQ)) {
            init = parse_expression(p);
            if (!init) return NULL;
        }
        if (match(p, TOK_IN)) {
            /* `let x = e1 in e2;` — the expression form at statement
             * position: the binding lives only in e2 and the whole thing
             * is an expr-statement (its value is dropped). A plain `let
             * x = e1;` binding never sees this: it ends with `;`, not
             * `in`. */
            if (!init) {
                perror_at(p, peek(p).line, "expected '=' before 'in'", NULL);
                return NULL;
            }
            Node *body = parse_expression(p);
            if (!body) return NULL;
            if (!expect(p, TOK_SEMI)) return NULL;
            Node *le = nalloc(N_LET_EXPR, t.line);
            le->as.letx.name = ident_name(p, name);
            le->as.letx.annot = annot;
            le->as.letx.init = init;
            le->as.letx.body = body;
            Node *wrap = nalloc(N_EXPR_STMT, t.line);
            wrap->as.expr_stmt.expr = le;
            return wrap;
        }
        if (!expect(p, TOK_SEMI)) return NULL;
        Node *n = nalloc(N_LET, t.line);
        n->as.let.name = ident_name(p, name);
        n->as.let.annot = annot;
        n->as.let.init = init;
        return n;
    }
    if (t.type == TOK_VERBS) {
        /* verbs name = ["POST", "PUT", ...];  — a reusable method group that
         * `name "path", handler;` expands to (one route per method). */
        advance(p);
        if (!check(p, TOK_IDENT)) {
            perror_at(p, peek(p).line, "expected verb-group name after 'verbs'", NULL);
            return NULL;
        }
        Token name = peek(p);
        advance(p);
        if (!expect(p, TOK_EQ)) return NULL;
        Node *methods = parse_expression(p);
        if (!methods) return NULL;
        if (!expect(p, TOK_SEMI)) return NULL;
        Node *n = nalloc(N_VERBS, t.line);
        n->as.verbs.name = ident_name(p, name);
        n->as.verbs.methods = methods;
        return n;
    }
    if (t.type == TOK_RETURN) {
        advance(p);
        Node *expr = NULL;
        if (!check(p, TOK_SEMI)) {
            expr = parse_expression(p);
            if (!expr) return NULL;
        }
        if (!expect(p, TOK_SEMI)) return NULL;
        Node *n = nalloc(N_RETURN, t.line);
        n->as.ret.expr = expr;
        return n;
    }
    if (t.type == TOK_SERVER) {
        /* server { name = expr; ... } */
        advance(p);
        Node *n = nalloc(N_SERVER, t.line);
        n->as.server.assigns = NULL;
        n->as.server.count = 0;
        if (!expect(p, TOK_LBRACE)) return NULL;
        while (!check(p, TOK_RBRACE) && !at_end(p)) {
            if (!check(p, TOK_IDENT)) {
                perror_at(p, peek(p).line, "expected config field name", NULL);
                return NULL;
            }
            Token key = peek(p);
            advance(p);
            if (!expect(p, TOK_EQ)) return NULL;
            Node *value = parse_expression(p);
            if (!value) return NULL;
            if (!expect(p, TOK_SEMI)) return NULL;
            Node *a = nalloc(N_ASSIGN, key.line);
            a->as.assign.name = ident_name(p, key);
            a->as.assign.value = value;
            n->as.server.assigns = arena_grow(n->as.server.assigns,
                                           sizeof(Node *) * (size_t)n->as.server.count,
                                           sizeof(Node *) * ((size_t)n->as.server.count + 1));
            n->as.server.assigns[n->as.server.count++] = a;
        }
        if (!expect(p, TOK_RBRACE)) return NULL;
        return n;
    }
    if (t.type == TOK_ROUTE) {
        /* route "METHOD", "path|path*", handler; */
        advance(p);
        Node *n = nalloc(N_ROUTE, t.line);
        if (!check(p, TOK_STRING)) {
            perror_at(p, peek(p).line, "expected method string in route", NULL);
            return NULL;
        }
        Token m = peek(p);
        advance(p);
        n->as.route.method = arena_strndup(m.start + 1, (size_t)(m.length - 2));
        if (!expect(p, TOK_COMMA)) return NULL;
        return parse_route_tail(p, n);
    }
    if (is_method_keyword(t.type)) {
        /* get "path", handler;  ≡  route "GET", "path", handler;
         * Only when the *next* token is a string is this the route form;
         * otherwise it stays a plain expression statement (`get(m, key);`). */
        if (p->pos + 1 < p->count && p->toks[p->pos + 1].type == TOK_STRING) {
            advance(p); /* consume the method keyword */
            Node *n = nalloc(N_ROUTE, t.line);
            n->as.route.method = arena_strdup(method_keyword_name(t.type));
            return parse_route_tail(p, n);
        }
    }
    if (t.type == TOK_IDENT &&
        p->pos + 1 < p->count && p->toks[p->pos + 1].type == TOK_STRING) {
        /* name "path", handler;  — `name` must be a `verbs` group declared
         * earlier; the bridge resolves it to one route per method. A bare
         * identifier followed by a string is not a valid expression, so this
         * form is unambiguous. */
        advance(p); /* consume the group name */
        Node *n = nalloc(N_ROUTE, t.line);
        n->as.route.alias = ident_name(p, t);
        return parse_route_tail(p, n);
    }
    if (t.type == TOK_TOOL) {
        /* tool "name", "desc", {params}, handler; */
        advance(p);
        Node *n = nalloc(N_TOOL, t.line);
        if (!check(p, TOK_STRING)) {
            perror_at(p, peek(p).line, "expected name string in tool", NULL);
            return NULL;
        }
        Token nm = peek(p);
        advance(p);
        n->as.tool.name = arena_strndup(nm.start + 1, (size_t)(nm.length - 2));
        if (!expect(p, TOK_COMMA)) return NULL;
        if (!check(p, TOK_STRING)) {
            perror_at(p, peek(p).line, "expected description string in tool", NULL);
            return NULL;
        }
        Token ds = peek(p);
        advance(p);
        n->as.tool.desc = arena_strndup(ds.start + 1, (size_t)(ds.length - 2));
        if (!expect(p, TOK_COMMA)) return NULL;
        n->as.tool.params = parse_expression(p);
        if (!n->as.tool.params) return NULL;
        if (!expect(p, TOK_COMMA)) return NULL;
        n->as.tool.handler = parse_expression(p);
        if (!n->as.tool.handler) return NULL;
        if (!expect(p, TOK_SEMI)) return NULL;
        return n;
    }
    if (t.type == TOK_TYPE) {
        /* type Name = { field: type, ... }; */
        advance(p);
        if (!check(p, TOK_IDENT)) {
            perror_at(p, peek(p).line, "expected type name after 'type'", NULL);
            return NULL;
        }
        Token name = peek(p);
        advance(p);
        if (!expect(p, TOK_EQ)) return NULL;
        if (!expect(p, TOK_LBRACE)) return NULL;
        Node *n = nalloc(N_TYPE_DECL, t.line);
        n->as.type_decl.name = ident_name(p, name);
        n->as.type_decl.field_names = NULL;
        n->as.type_decl.field_types = NULL;
        n->as.type_decl.count = 0;
        while (!check(p, TOK_RBRACE) && !at_end(p)) {
            if (!is_field_token(peek(p).type)) {
                perror_at(p, peek(p).line, "expected field name in type", NULL);
                return NULL;
            }
            Token f = peek(p);
            advance(p);
            if (!expect(p, TOK_COLON)) return NULL;
            Type *ft = parse_type(p);
            if (!ft) return NULL;
            n->as.type_decl.field_names =
                arena_grow(n->as.type_decl.field_names,
                        sizeof(char *) * (size_t)n->as.type_decl.count,
                        sizeof(char *) * ((size_t)n->as.type_decl.count + 1));
            n->as.type_decl.field_types =
                arena_grow(n->as.type_decl.field_types,
                        sizeof(Type *) * (size_t)n->as.type_decl.count,
                        sizeof(Type *) * ((size_t)n->as.type_decl.count + 1));
            n->as.type_decl.field_names[n->as.type_decl.count] = ident_name(p, f);
            n->as.type_decl.field_types[n->as.type_decl.count] = ft;
            n->as.type_decl.count++;
            if (!match(p, TOK_COMMA)) break;
            if (check(p, TOK_RBRACE)) break; /* trailing comma */
        }
        if (!expect(p, TOK_RBRACE)) return NULL;
        return n;
    }
    if (t.type == TOK_ENUM) {
        /* enum Name { V | V(f: type) | V(f: t, g: t) } — variant payloads are
         * positional named fields; the `|` separators are required between
         * variants and optional around a trailing newline. A trailing `;`
         * is accepted like `type`'s. */
        advance(p);
        if (!check(p, TOK_IDENT)) {
            perror_at(p, peek(p).line, "expected enum name after 'enum'", NULL);
            return NULL;
        }
        Token name = peek(p);
        advance(p);
        if (!expect(p, TOK_LBRACE)) return NULL;
        Node *n = nalloc(N_ENUM_DECL, t.line);
        n->as.enum_decl.name = ident_name(p, name);
        n->as.enum_decl.vnames = NULL;
        n->as.enum_decl.vfields = NULL;
        n->as.enum_decl.vfield_types = NULL;
        n->as.enum_decl.vfield_counts = NULL;
        n->as.enum_decl.vcount = 0;
        if (check(p, TOK_RBRACE)) {
            perror_at(p, peek(p).line, "enum needs at least one variant", NULL);
            return NULL;
        }
        for (;;) {
            if (!is_field_token(peek(p).type)) {
                perror_at(p, peek(p).line, "expected variant name in enum", NULL);
                return NULL;
            }
            Token v = peek(p);
            advance(p);
            int vi = n->as.enum_decl.vcount;
            n->as.enum_decl.vnames = arena_grow(n->as.enum_decl.vnames,
                    sizeof(char *) * (size_t)vi,
                    sizeof(char *) * ((size_t)vi + 1));
            n->as.enum_decl.vfields = arena_grow(n->as.enum_decl.vfields,
                    sizeof(char **) * (size_t)vi,
                    sizeof(char **) * ((size_t)vi + 1));
            n->as.enum_decl.vfield_types = arena_grow(n->as.enum_decl.vfield_types,
                    sizeof(Type **) * (size_t)vi,
                    sizeof(Type **) * ((size_t)vi + 1));
            n->as.enum_decl.vfield_counts = arena_grow(n->as.enum_decl.vfield_counts,
                    sizeof(int) * (size_t)vi,
                    sizeof(int) * ((size_t)vi + 1));
            n->as.enum_decl.vnames[vi] = ident_name(p, v);
            n->as.enum_decl.vfields[vi] = NULL;
            n->as.enum_decl.vfield_types[vi] = NULL;
            n->as.enum_decl.vfield_counts[vi] = 0;
            /* Publish the slot BEFORE the payload loop: any failure below
             * leaves the in-flight variant's half-built vfields/vfield_types
             * arrays unreachable from vcount — arena reset reclaims them
             * wholesale (libFuzzer leak-5904f81's class). The loop tail no
             * longer re-increments: vi+1 IS the count until the next variant
             * publishes its own slot. */
            n->as.enum_decl.vcount = vi + 1;
            if (match(p, TOK_LPAREN)) {
                /* payload fields: `f: type, g: type` — commas between, and
                 * each field is `name : type` exactly like a struct field */
                do {
                    if (!is_field_token(peek(p).type)) {
                        perror_at(p, peek(p).line,
                                  "expected field name in enum variant", NULL);
                        return NULL;
                    }
                    Token f = peek(p);
                    advance(p);
                    if (!expect(p, TOK_COLON)) return NULL;
                    Type *ft = parse_type(p);
                    if (!ft) return NULL;
                    int fc = n->as.enum_decl.vfield_counts[vi];
                    n->as.enum_decl.vfields[vi] = arena_grow(
                            n->as.enum_decl.vfields[vi],
                            sizeof(char *) * (size_t)fc,
                            sizeof(char *) * ((size_t)fc + 1));
                    n->as.enum_decl.vfield_types[vi] = arena_grow(
                            n->as.enum_decl.vfield_types[vi],
                            sizeof(Type *) * (size_t)fc,
                            sizeof(Type *) * ((size_t)fc + 1));
                    n->as.enum_decl.vfields[vi][fc] = ident_name(p, f);
                    n->as.enum_decl.vfield_types[vi][fc] = ft;
                    n->as.enum_decl.vfield_counts[vi] = fc + 1;
                } while (match(p, TOK_COMMA));
                if (!expect(p, TOK_RPAREN)) return NULL;
            }
            if (!match(p, TOK_PIPE)) break;
            if (check(p, TOK_RBRACE)) break; /* trailing `|` before `}` */
        }
        if (!expect(p, TOK_RBRACE)) return NULL;
        match(p, TOK_SEMI); /* optional trailing semicolon */
        return n;
    }
    if (t.type == TOK_FUNC) {
        /* top-level named function declaration */
        advance(p);
        if (!check(p, TOK_IDENT)) {
            perror_at(p, peek(p).line, "expected function name after 'func'", NULL);
            return NULL;
        }
        Token name = peek(p);
        advance(p);
        Node *n = nalloc(N_FUNC_DECL, t.line);
        n->as.func.name = ident_name(p, name);
        if (!parse_params(p, &n->as.func.names, &n->as.func.param_types,
                          &n->as.func.defaults,
                          &n->as.func.arity, &n->as.func.required)) return NULL;
        n->as.func.ret = parse_optional_ret(p);
        n->as.func.body = parse_block(p);
        if (!n->as.func.body) return NULL;
        return n;
    }

    /* expression statement (run(); a = b; f(); ...) */
    Node *expr = parse_expression(p);
    if (!expr) return NULL;
    if (!expect(p, TOK_SEMI)) return NULL;
    Node *n = nalloc(N_EXPR_STMT, t.line);
    n->as.expr_stmt.expr = expr;
    return n;
}
