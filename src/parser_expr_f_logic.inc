static Node *parse_and_impl(Parser *p);

Node *parse_and(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_and_impl(p);
    p->depth--;
    return n;
}

static Node *parse_and_impl(Parser *p) {
    Node *left = parse_equality(p);
    if (!left) return NULL;
    while (check(p, TOK_AND)) {
        Token t = peek(p);
        advance(p);
        Node *right = parse_equality(p);
        if (!right) return NULL;
        Node *n = nalloc(N_BINARY, t.line);
        n->as.binary.op = OP_AND;
        n->as.binary.left = left;
        n->as.binary.right = right;
        left = n;
    }
    return left;
}

static Node *parse_or_impl(Parser *p);

Node *parse_or(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_or_impl(p);
    p->depth--;
    return n;
}

static Node *parse_or_impl(Parser *p) {
    Node *left = parse_and(p);
    if (!left) return NULL;
    while (check(p, TOK_OR)) {
        Token t = peek(p);
        advance(p);
        Node *right = parse_and(p);
        if (!right) return NULL;
        Node *n = nalloc(N_BINARY, t.line);
        n->as.binary.op = OP_OR;
        n->as.binary.left = left;
        n->as.binary.right = right;
        left = n;
    }
    return left;
}

/* 三元 `cond ? then : els`：介于逻辑或与赋值之间，右结合。中段是完整
 * 表达式（允许再套三元/赋值），else 分支递归 parse_ternary 实现
 * `a ? b : c ? d : e` 的右折叠。postfix 的 `f()?` 传播已由
 * ternary_colon_ahead 前瞻让位，这里看到的 `?` 一律是三元。 */
static Node *parse_ternary_impl(Parser *p);

Node *parse_ternary(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_ternary_impl(p);
    p->depth--;
    return n;
}

static Node *parse_ternary_impl(Parser *p) {
    Node *cond = parse_or(p);
    if (!cond) return NULL;
    if (!check(p, TOK_QUESTION)) return cond;
    size_t line = peek(p).line;
    advance(p);
    Node *then_e = parse_expression(p);
    if (!then_e) return NULL;
    if (!expect(p, TOK_COLON)) return NULL;
    Node *else_e = parse_ternary(p);
    if (!else_e) return NULL;
    Node *n = nalloc(N_TERNARY, line);
    n->as.ternary.cond = cond;
    n->as.ternary.then = then_e;
    n->as.ternary.els  = else_e;
    return n;
}

static Node *parse_expression_impl(Parser *p);

Node *parse_expression(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_expression_impl(p);
    p->depth--;
    return n;
}

static Node *parse_expression_impl(Parser *p) {
    Node *expr = parse_ternary(p);
    if (!expr) return NULL;
    /* assignment: lhs must be a variable or a member access. */
    if (match(p, TOK_EQ)) {
        Node *value = parse_expression(p);
        if (!value) return NULL;
        if (expr->type == N_VAR) {
            Node *n = nalloc(N_ASSIGN, previous_line(p));
            n->as.assign.name = expr->as.var.name;
            n->as.assign.value = value;
            /* the var shell stays: arena memory is never freed individually */
            return n;
        }
        if (expr->type == N_MEMBER) {
            Node *n = nalloc(N_ASSIGN_MEMBER, previous_line(p));
            n->as.assign_mem.obj = expr->as.member.obj;
            n->as.assign_mem.name = expr->as.member.name;
            n->as.assign_mem.value = value;
            return n;
        }
        perror_at(p, previous_line(p), "invalid assignment target", NULL);
        return NULL;
    }
    return expr;
}
