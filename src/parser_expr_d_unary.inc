static Node *parse_unary_impl(Parser *p);

Node *parse_unary(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_unary_impl(p);
    p->depth--;
    return n;
}

static Node *parse_unary_impl(Parser *p) {
    Token t = peek(p);
    if (t.type == TOK_NOT || t.type == TOK_MINUS) {
        advance(p);
        Node *operand = parse_unary(p);
        if (!operand) return NULL;
        Node *n = nalloc(N_UNARY, t.line);
        n->as.unary.op = (t.type == TOK_NOT) ? OP_NOT : OP_NEG;
        n->as.unary.operand = operand;
        /* `-9223372036854775808` is the one literal whose magnitude overflows
         * i64: the lexer kept the clamped 2^63 and flagged it, and this is the
         * only place that can supply the missing negation. Fold it here so the
         * AST holds LLONG_MIN exactly, and drop the OP_NEG wrapper since the
         * value is already correct — leaving it in would negate twice.
         *
         * The shell used to need an explicit release before returning: it
         * never becomes part of the tree (nothing holds a pointer to it), and
         * returning it without releasing stranded exactly one node per run,
         * which is what LeakSanitizer reported on Linux CI (80 bytes, one
         * object, constant regardless of how many statements the script
         * had). Under the arena the abandoned shell is reclaimed by the
         * reset at the tree's death. */
        if (n->as.unary.op == OP_NEG && operand->type == N_LITERAL &&
            operand->as.lit.kind == LIT_NUM && operand->as.lit.neg_min) {
            operand->as.lit.inum = LLONG_MIN;
            operand->as.lit.num = (double)LLONG_MIN;
            operand->as.lit.neg_min = 0;
            return operand;
        }
        return n;
    }
    return parse_postfix(p);
}

static Node *parse_factor_impl(Parser *p);

Node *parse_factor(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_factor_impl(p);
    p->depth--;
    return n;
}

static Node *parse_factor_impl(Parser *p) {
    Node *left = parse_unary(p);
    if (!left) return NULL;
    while (check(p, TOK_STAR) || check(p, TOK_SLASH) || check(p, TOK_PERCENT)) {
        Token t = peek(p);
        advance(p);
        Node *right = parse_unary(p);
        if (!right) return NULL;
        Node *n = nalloc(N_BINARY, t.line);
        n->as.binary.op = (t.type == TOK_STAR) ? OP_MUL
                        : (t.type == TOK_SLASH) ? OP_DIV : OP_MOD;
        n->as.binary.left = left;
        n->as.binary.right = right;
        left = n;
    }
    return left;
}

static Node *parse_term_impl(Parser *p);

Node *parse_term(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_term_impl(p);
    p->depth--;
    return n;
}

static Node *parse_term_impl(Parser *p) {
    Node *left = parse_factor(p);
    if (!left) return NULL;
    while (check(p, TOK_PLUS) || check(p, TOK_MINUS)) {
        Token t = peek(p);
        advance(p);
        Node *right = parse_factor(p);
        if (!right) return NULL;
        Node *n = nalloc(N_BINARY, t.line);
        n->as.binary.op = (t.type == TOK_PLUS) ? OP_ADD : OP_SUB;
        n->as.binary.left = left;
        n->as.binary.right = right;
        left = n;
    }
    return left;
}

static Node *parse_comparison_impl(Parser *p);
Node *parse_bitor(Parser *p);

Node *parse_comparison(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_comparison_impl(p);
    p->depth--;
    return n;
}

static Node *parse_comparison_impl(Parser *p) {
    /* Bitwise (P1-7) sits just below comparison: `(a & b) == c` without
     * parens, while `+ -` still bind tighter than any bitwise operator. */
    Node *left = parse_bitor(p);
    if (!left) return NULL;
    while (check(p, TOK_LT) || check(p, TOK_LE) || check(p, TOK_GT) || check(p, TOK_GE)) {
        Token t = peek(p);
        advance(p);
        Node *right = parse_term(p);
        if (!right) return NULL;
        Node *n = nalloc(N_BINARY, t.line);
        n->as.binary.op = (t.type == TOK_LT) ? OP_LT
                        : (t.type == TOK_LE) ? OP_LE
                        : (t.type == TOK_GT) ? OP_GT : OP_GE;
        n->as.binary.left = left;
        n->as.binary.right = right;
        left = n;
    }
    return left;
}

static Node *parse_equality_impl(Parser *p);

Node *parse_equality(Parser *p) {
    if (++p->depth > PARSER_MAX_DEPTH) { p->depth--; perror_at(p, peek(p).line,
                              "expression nests too deeply", NULL); return NULL; }
    Node *n = parse_equality_impl(p);
    p->depth--;
    return n;
}

static Node *parse_equality_impl(Parser *p) {
    Node *left = parse_comparison(p);
    if (!left) return NULL;
    while (check(p, TOK_EQEQ) || check(p, TOK_NEQ)) {
        Token t = peek(p);
        advance(p);
        Node *right = parse_comparison(p);
        if (!right) return NULL;
        Node *n = nalloc(N_BINARY, t.line);
        n->as.binary.op = (t.type == TOK_EQEQ) ? OP_EQ : OP_NE;
        n->as.binary.left = left;
        n->as.binary.right = right;
        left = n;
    }
    return left;
}

/* Bitwise operators — language evolution proposal P1-7 (2026-11-01). They sit
 * below the additive operators (`+ -`) and above the comparison/equality
 * operators (`a & b == c` parses as `(a & b) == c`), so bitwise results can be
 * compared without parens while `+` still binds tighter. Four levels: `<< >>`
 * bind tightest (shift — migrated from lume e75d836, 2026-11-04), then `&`,
 * then `^`, then `|`. The lone `|` token (TOK_PIPE) is shared
 * with enum-variant separation and trailing-closure delimiters, but those are
 * consumed in their own grammar positions (type-decl / postfix), so here it is
 * unambiguously the bitwise OR of two expressions. */

