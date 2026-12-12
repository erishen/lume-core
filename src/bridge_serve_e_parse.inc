/* ============================================================================
 * bridge_serve_e_parse.inc — SSE exports for builtins_http.c, header helpers, request parsing
 *
 * A fragment of bridge_serve.c, not a translation unit: it is #included by
 * bridge_serve.c in section order, so editing here is editing
 * bridge_serve.c. Anything that rebuilds build/bridge_serve.o must depend on
 * these fragments -- see BSERVE_INCS in the Makefile.
 * ========================================================================== */

/* ---- P18: 导出给 builtins_http.c 的 SSE 助手 -------------------------
 * 这些函数直接操作 vm 上的 per-request SSE 字段。serve 主循环在每个匹配的
 * 请求调用 handler 之前会先种好 sse_fd / sse_accept 并清零其余标志; handler
 * 运行中通过 sse_open/sse_send/sse_close 间接调用这里。 */

int lume_serve_sse_head(VM *vm)
{
    /* 客户端没声明接受 text/event-stream 时绝不发头 —— 否则一个不期望流的
     * 客户端会收到永远读不满的 body。调用方(builtin)会据此返回错误 handle。 */
    if (vm->sse_fd < 0 || !vm->sse_accept) return -1;
    send_sse_head((SockFd)vm->sse_fd, NULL);
    vm->sse_open = true;
    vm->sse_streamed = true;
    return 0;
}

int lume_serve_sse_send(VM *vm, const char *data, size_t len)
{
    if (vm->sse_fd < 0 || !vm->sse_open || vm->sse_broken) return -1;
    if (send_sse_event((SockFd)vm->sse_fd, data, len) < 0) {
        vm->sse_broken = true;
        return -1;
    }
    return 0;
}

void lume_serve_sse_close(VM *vm)
{
    /* 仅作逻辑关闭: 真正的 sock_close 由 serve 主循环在 handler 返回后统一
     * 做一次, 避免 sse_close 先关、循环又关造成重复 close。 */
    vm->sse_open = false;
}

/* case-insensitive substring search (Content-Length lookup) */
static const char *ci_find(const char *hay, size_t hlen, const char *needle)
{
    size_t nlen = strlen(needle);
    if (nlen == 0 || hlen < nlen) return NULL;
    for (size_t i = 0; i + nlen <= hlen; i++) {
        size_t j = 0;
        while (j < nlen) {
            char a = hay[i + j], b = needle[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) break;
            j++;
        }
        if (j == nlen) return hay + i;
    }
    return NULL;
}

/* ASCII case-insensitive prefix compare; no strncasecmp (mingw spelling
 * differs) and no locale dependency. */
static int ci_eq_n(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char ca = a[i], cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
    }
    return 1;
}

/* Strict header-line lookup. ci_find() above is a plain substring search,
 * which is fine for an Accept/Content-Length scan of the header block but
 * wrong for conditional request headers: "X-If-None-Match: ..." or a value
 * containing "If-Modified-Since:" would otherwise be read as a validator.
 * Only a name at the START of a header line followed by ':' is accepted.
 * `hdr_len` must end at the CRLFCRLF terminator (parse_request's body_off),
 * so no request body can ever be mistaken for headers. */
static int header_value(const char *head, size_t hdr_len, const char *name,
                        char *out, size_t cap)
{
    if (!out || cap == 0) return 0;
    out[0] = '\0';
    size_t nlen = strlen(name);
    size_t i = 0;
    while (i < hdr_len && head[i] != '\n') i++;   /* skip request line */
    if (i < hdr_len) i++;
    while (i < hdr_len) {
        size_t e = i;
        while (e < hdr_len && head[e] != '\n') e++;
        const char *line = head + i;
        size_t len = e - i;
        if (len > nlen && line[nlen] == ':' &&
            ci_eq_n(line, name, nlen)) {
            const char *v = line + nlen + 1;
            const char *vend = line + len;
            while (v < vend && (*v == ' ' || *v == '\t')) v++;
            while (vend > v && (vend[-1] == ' ' || vend[-1] == '\t' ||
                                vend[-1] == '\r')) vend--;
            size_t vlen = (size_t)(vend - v);
            if (vlen >= cap) vlen = cap - 1;
            memcpy(out, v, vlen);
            out[vlen] = '\0';
            return 1;
        }
        i = e + 1;
    }
    return 0;
}

/* returns 0 on success; fills req. head may already contain part of body. */
static int parse_request(const char *head, size_t hlen, HttpReq *req)
{
    /* request line: METHOD SP PATH SP HTTP/1.1 CRLF */
    const char *sp1 = strchr(head, ' ');
    if (!sp1 || sp1 - head >= (long)sizeof req->method) return -1;
    size_t mlen = (size_t)(sp1 - head);
    memcpy(req->method, head, mlen);
    req->method[mlen] = '\0';

    const char *sp2 = strchr(sp1 + 1, ' ');
    if (!sp2) return -1;
    size_t plen = (size_t)(sp2 - (sp1 + 1));
    if (plen >= sizeof req->path) plen = sizeof req->path - 1;
    memcpy(req->path, sp1 + 1, plen);
    req->path[plen] = '\0';

    char *q = strchr(req->path, '?');
    if (q) {
        strncpy(req->query, q + 1, sizeof req->query - 1);
        req->query[sizeof req->query - 1] = '\0';
        *q = '\0';
    }

    /* Content-Length (headers end at the CRLFCRLF inside hlen) */
    const char *hdr_end = NULL;
    for (size_t i = 0; i + 3 < hlen; i++) {
        if (head[i] == '\r' && head[i + 1] == '\n' &&
            head[i + 2] == '\r' && head[i + 3] == '\n') {
            hdr_end = head + i;
            break;
        }
    }
    if (!hdr_end) return -1;
    size_t body_off = (size_t)(hdr_end - head) + 4;

    /* Accept header: 只用于判断能否回 SSE。取前 255 字节足够判前缀。 */
    const char *acc = ci_find(head, body_off, "accept:");
    if (acc) {
        acc += 7;
        while (*acc == ' ' || *acc == '\t') acc++;
        size_t alen = strcspn(acc, "\r\n");
        if (alen >= sizeof req->accept) alen = sizeof req->accept - 1;
        memcpy(req->accept, acc, alen);
        req->accept[alen] = '\0';
    } else {
        req->accept[0] = '\0';
    }

    /* Accept-Encoding header: only used to serve a precompressed `.gz`
     * sibling from the docroot (see accepts_gzip() in the static path). */
    const char *ae = ci_find(head, body_off, "accept-encoding:");
    if (ae) {
        ae += 16;
        while (*ae == ' ' || *ae == '\t') ae++;
        size_t alen = strcspn(ae, "\r\n");
        if (alen >= sizeof req->accept_encoding) alen = sizeof req->accept_encoding - 1;
        memcpy(req->accept_encoding, ae, alen);
        req->accept_encoding[alen] = '\0';
    } else {
        req->accept_encoding[0] = '\0';
    }

    /* Proxy headers for client IP: exact header-line lookup, not substring. */
    header_value(head, body_off, "x-real-ip",
                 req->x_real_ip, sizeof req->x_real_ip);
    header_value(head, body_off, "x-forwarded-for",
                 req->x_forwarded_for, sizeof req->x_forwarded_for);

    /* Cookie header: raw value, capped (only lume_sid= is consumed later). */
    const char *ck = ci_find(head, body_off, "cookie:");
    if (ck) {
        ck += 7;
        while (*ck == ' ' || *ck == '\t') ck++;
        size_t cklen = strcspn(ck, "\r\n");
        if (cklen >= sizeof req->cookie) cklen = sizeof req->cookie - 1;
        memcpy(req->cookie, ck, cklen);
        req->cookie[cklen] = '\0';
    }

    const char *cl = ci_find(head, body_off, "content-length:");
    long clen = -1;
    if (cl) {
        cl += 15;
        while (*cl == ' ' || *cl == '\t') cl++;
        clen = strtol(cl, NULL, 10);
        if (clen < 0 || clen > (long)REQ_BUF_MAX) return -1;
    }
    if (clen > 0) {
        size_t have = hlen > body_off ? hlen - body_off : 0;
        if (have > (size_t)clen) have = (size_t)clen;
        memcpy(req->body, head + body_off, have);
        req->body_len = have;
    }

    /* Conditional request headers (RFC 7232), consumed only by the static
     * docroot path. Captured here because the raw `head` buffer and its
     * CRLFCRLF boundary are not available to serve_static(). */
    req->inm[0] = '\0';
    req->ims[0] = '\0';
    header_value(head, body_off, "If-None-Match", req->inm,
                 sizeof req->inm);
    header_value(head, body_off, "If-Modified-Since", req->ims,
                 sizeof req->ims);
    return 0;
}
