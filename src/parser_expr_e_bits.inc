static Node *parse_shift_impl(Parser *p);
static Node *parse_bitand_impl(Parser *p);
static Node *parse_bitxor_impl(Parser *p);
static Node *parse_bitor_impl(Parser *p);

Node *parse_shift(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_shift_impl(p);
    p->depth--;
    return n;
}

static Node *parse_shift_impl(Parser *p) {
    Node *left = parse_term(p);
    if (!left) return NULL;
    while (check(p, TOK_SHL) || check(p, TOK_SHR)) {
        Token t = peek(p);
        advance(p);
        Node *right = parse_term(p);
        if (!right) return NULL;
        Node *n = nalloc(N_BINARY, t.line);
        n->as.binary.op = (t.type == TOK_SHL) ? OP_SHL : OP_SHR;
        n->as.binary.left = left;
        n->as.binary.right = right;
        left = n;
    }
    return left;
}

Node *parse_bitand(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_bitand_impl(p);
    p->depth--;
    return n;
}

static Node *parse_bitand_impl(Parser *p) {
    Node *left = parse_shift(p);
    if (!left) return NULL;
    while (check(p, TOK_AMP)) {
        Token t = peek(p);
        advance(p);
        Node *right = parse_shift(p);
        if (!right) return NULL;
        Node *n = nalloc(N_BINARY, t.line);
        n->as.binary.op = OP_BITAND;
        n->as.binary.left = left;
        n->as.binary.right = right;
        left = n;
    }
    return left;
}

Node *parse_bitxor(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_bitxor_impl(p);
    p->depth--;
    return n;
}

static Node *parse_bitxor_impl(Parser *p) {
    Node *left = parse_bitand(p);
    if (!left) return NULL;
    while (check(p, TOK_CARET)) {
        Token t = peek(p);
        advance(p);
        Node *right = parse_bitand(p);
        if (!right) return NULL;
        Node *n = nalloc(N_BINARY, t.line);
        n->as.binary.op = OP_BITXOR;
        n->as.binary.left = left;
        n->as.binary.right = right;
        left = n;
    }
    return left;
}

Node *parse_bitor(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_bitor_impl(p);
    p->depth--;
    return n;
}

static Node *parse_bitor_impl(Parser *p) {
    Node *left = parse_bitxor(p);
    if (!left) return NULL;
    while (check(p, TOK_PIPE)) {
        Token t = peek(p);
        advance(p);
        Node *right = parse_bitxor(p);
        if (!right) return NULL;
        Node *n = nalloc(N_BINARY, t.line);
        n->as.binary.op = OP_BITOR;
        n->as.binary.left = left;
        n->as.binary.right = right;
        left = n;
    }
    return left;
}

