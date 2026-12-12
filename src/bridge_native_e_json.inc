/* ---------------- JSON accumulation into *out ---------------- */

/* Guarantee *out has room for `need` more bytes plus a NUL, i.e. that
 * *cap - *len - 1 >= need. Returns 1 when guaranteed and 0 when it is not.
 *
 * The return value is load-bearing: every writer here appends at *out + *len,
 * so writing after a *failed* grow is a heap overflow rather than a mere
 * truncation. The old `if (!np) return;` kept a comment claiming that was
 * "leak-safe enough for a demo server" — realloc failure does indeed leave the
 * original block intact (nothing leaks), but the caller then appended into a
 * buffer that was never enlarged. Degrading the response instead of corrupting
 * the heap matches how the rest of this file treats a failed allocation
 * (see lume_srv_json_begin's `if (*out)`). */
static int json_buf_grow(char **out, size_t *len, size_t *cap, size_t need)
{
    if (*cap && *cap - *len - 1 >= need) return 1;
    /* `*len + 1 + need` must not wrap a size_t, or `want` comes out tiny and
     * the realloc hands back a buffer smaller than the copy that follows. */
    if (need > (size_t)-1 - *len - 1) return 0;
    size_t want = *len + 1 + need;
    size_t nc = *cap ? *cap : 64;
    while (nc < want) {
        if (nc > (size_t)-1 / 2) { nc = want; break; }  /* stop doubling at the ceiling */
        nc *= 2;
    }
    char *np = (char *)realloc(*out, nc);
    if (!np) return 0;
    *out = np;
    *cap = nc;
    return 1;
}

static void json_raw(char **out, size_t *len, size_t *cap,
                     const char *s, size_t n)
{
    if (!json_buf_grow(out, len, cap, n)) return;
    memcpy(*out + *len, s, n);
    *len += n;
    (*out)[*len] = '\0';
}

/* Append `s` as a JSON string literal.
 *
 * The reservation must cover the WORST case, not the input length: a control
 * character costs six bytes (`\u00xx`) and every other escape costs two, so
 * `strlen(s) + 2` — what this used to ask for — is short by one byte for a
 * single escaped character and by five for each control character. Measured
 * with this TU linked into an ASan harness (2026-12-05): a 20-character value
 * of plain `"` gave "heap-buffer-overflow ... WRITE of size 1" at the closing
 * `*p++ = '"'` of the escape pair, and 20 control bytes gave "WRITE of size 7"
 * at the `\u` store. Both are ordinary JSON payloads, i.e. this was reachable
 * from any native (compiled) handler that stringifies a struct or map field
 * holding user text — the codegen path is @lume_srv_json_str, declared in
 * cgcall_b_declares.inc and llvm_cg_stmt.inc. json_esc in bridge_mcp.c, which the MCP and LSP
 * bridges share, never had this bug because it grows per character; this copy
 * grows once, so it has to ask for the ceiling. */
static void json_esc(char **out, size_t *len, size_t *cap, const char *s)
{
    size_t n = strlen(s);
    /* n*6 + 2 must not wrap; an absurd length drops the field outright. */
    if (n > ((size_t)-1 - 2) / 6) return;
    /* +1 for the NUL that json_buf_grow reserves alongside `need` is already
     * accounted for there, so 6n + 2 covers quotes plus worst-case escapes. */
    if (!json_buf_grow(out, len, cap, n * 6 + 2)) return;
    char *p = *out + *len;
    *p++ = '"';
    for (const char *q = s; *q; q++) {
        unsigned char c = (unsigned char)*q;
        switch (c) {
        case '"':  *p++ = '\\'; *p++ = '"';  break;
        case '\\': *p++ = '\\'; *p++ = '\\'; break;
        case '\n': *p++ = '\\'; *p++ = 'n';  break;
        case '\r': *p++ = '\\'; *p++ = 'r';  break;
        case '\t': *p++ = '\\'; *p++ = 't';  break;
        default:
            if (c < 0x20) {
                /* Bounded, and it removes the last sprintf in this file —
                 * Apple's SDK marks sprintf deprecated, and the warning was
                 * hiding the overflow above. Same shape as bridge_mcp.c:39,
                 * so the two copies now agree byte for byte. */
                char esc[7];
                snprintf(esc, sizeof esc, "\\u%04x", c);
                memcpy(p, esc, 6);
                p += 6;
            } else {
                *p++ = (char)c;
            }
        }
    }
    *p++ = '"';
    *len = (size_t)(p - *out);
    (*out)[*len] = '\0';
}

/* State lives in *out and *out_len; *cap is the grow bookkeeping. */
void lume_srv_json_begin(char **out, size_t *out_len)
{
    *out = (char *)malloc(2);
    if (*out) {
        (*out)[0] = '{';
        (*out)[1] = '\0';
    }
    *out_len = *out ? 1 : 0;
}

void lume_srv_json_key(char **out, size_t *out_len, const char *key)
{
    size_t cap = *out ? *out_len + 1 : 0;
    size_t len = *out_len;
    if (*out && len > 0 && (*out)[len - 1] != '{') {
        json_raw(out, &len, &cap, ",", 1);
    }
    json_esc(out, &len, &cap, key);
    json_raw(out, &len, &cap, ":", 1);
    *out_len = len;
    (void)out; (void)out_len;
}

void lume_srv_json_str(char **out, size_t *out_len, const char *v)
{
    size_t cap = *out ? *out_len + 1 : 0;
    size_t len = *out_len;
    json_esc(out, &len, &cap, v ? v : "");
    *out_len = len;
}

void lume_srv_json_int(char **out, size_t *out_len, long long v)
{
    size_t cap = *out ? *out_len + 1 : 0;
    size_t len = *out_len;
    char buf[32];
    int n = snprintf(buf, sizeof buf, "%lld", v);
    json_raw(out, &len, &cap, buf, (size_t)n);
    *out_len = len;
}

void lume_srv_json_float(char **out, size_t *out_len, double v)
{
    size_t cap = *out ? *out_len + 1 : 0;
    size_t len = *out_len;
    char buf[64];
    int n = snprintf(buf, sizeof buf, "%g", v);
    json_raw(out, &len, &cap, buf, (size_t)n);
    *out_len = len;
}

void lume_srv_json_bool(char **out, size_t *out_len, int v)
{
    size_t cap = *out ? *out_len + 1 : 0;
    size_t len = *out_len;
    json_raw(out, &len, &cap, v ? "true" : "false", v ? 4 : 5);
    *out_len = len;
}

void lume_srv_json_end(char **out, size_t *out_len)
{
    size_t cap = *out ? *out_len + 1 : 0;
    size_t len = *out_len;
    json_raw(out, &len, &cap, "}", 1);
    *out_len = len;
}

/* JSON array framing: the DSL emits lume_srv_json_arr_sep before each
 * element and the separator decides commas by an element counter. The
 * single-threaded server writes one response at a time; nested arrays
 * (depth > 1) are not produced by the DSL yet, so a plain counter is
 * enough. */
static int g_arr_items = 0;

void lume_srv_json_arr_begin(char **out, size_t *out_len)
{
    size_t cap = *out ? *out_len + 1 : 0;
    size_t len = *out_len;
    json_raw(out, &len, &cap, "[", 1);
    *out_len = len;
    g_arr_items = 0;
}

void lume_srv_json_arr_sep(char **out, size_t *out_len)
{
    if (g_arr_items++ == 0) return;     /* first element: nothing before it */
    size_t cap = *out ? *out_len + 1 : 0;
    size_t len = *out_len;
    json_raw(out, &len, &cap, ",", 1);
    *out_len = len;
}

void lume_srv_json_arr_end(char **out, size_t *out_len)
{
    size_t cap = *out ? *out_len + 1 : 0;
    size_t len = *out_len;
    json_raw(out, &len, &cap, "]", 1);
    *out_len = len;
    g_arr_items = 0;
}

/* Handler-less routes (`write "/items";`, `get "/x";`) acknowledge the
 * request as { action, method, got } — the native mirror of builtins.c's
 * native_default_route. action follows the write-group labels; a route
 * whose group carries no label (read) yields null. The native backends
 * reference this symbol directly when a route has no handler. */
void lume_srv_default_handler(const SrvReq *req, char **out, size_t *out_len,
                              int *is_json)
{
    const char *method = req && req->method ? req->method : "GET";
    const char *body = req && req->body ? req->body : "";
    const char *label = NULL;
    if (strcmp(method, "POST") == 0) label = "created";
    else if (strcmp(method, "PUT") == 0) label = "replaced";
    else if (strcmp(method, "PATCH") == 0) label = "patched";
    else if (strcmp(method, "DELETE") == 0) label = "deleted";

    *is_json = 1;
    lume_srv_json_begin(out, out_len);
    lume_srv_json_key(out, out_len, "action");
    if (label) {
        lume_srv_json_str(out, out_len, label);
    } else {
        /* No json helper for null; append it directly. */
        size_t cap = *out ? *out_len + 1 : 0;
        size_t len = *out_len;
        json_raw(out, &len, &cap, "null", 4);
        *out_len = len;
    }
    lume_srv_json_key(out, out_len, "method");
    lume_srv_json_str(out, out_len, method);
    lume_srv_json_key(out, out_len, "got");
    lume_srv_json_str(out, out_len, body);
    lume_srv_json_end(out, out_len);
}

