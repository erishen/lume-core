/* ============================================================================
 * bridge_serve_d_resp.inc — HTTP plumbing (status text, response writers, SSE frames)
 *
 * A fragment of bridge_serve.c, not a translation unit: it is #included by
 * bridge_serve.c in section order, so editing here is editing
 * bridge_serve.c. Anything that rebuilds build/bridge_serve.o must depend on
 * these fragments -- see BSERVE_INCS in the Makefile.
 * ========================================================================== */

/* ---- HTTP plumbing ---- */

static const char *status_text(int code)
{
    switch (code) {
    case 200: return "OK";
    case 204: return "No Content";
    case 304: return "Not Modified";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 500: return "Internal Server Error";
    default:  return "OK";
    }
}

/* CSP policy from `server { csp = "..." }`, CR/LF-validated at ingest
 * (a newline would split the response header = injection). Empty string
 * = built-in default "default-src 'self'" (send_resp). */
static char g_serve_csp[256];

/* Full response writer. `extra_hdr` is a pre-validated block of CRLF-
 * terminated header lines (static validators only); `head_only` sends the
 * headers but suppresses the body, which is what HEAD needs while keeping
 * the Content-Length a matching GET would have had (RFC 9110 9.3.2).
 *
 * 304 (RFC 9110 15.4.5) deliberately omits Content-Type / Content-Length:
 * they describe a representation that is not being sent, and a zero
 * Content-Length only invites proxy ambiguity. Cache directives and the
 * security headers still ride on 304 (RFC 9111 4.3.4).
 *
 * send_resp() below keeps its original six-argument shape so the twelve
 * existing call sites (routes, errors, SSE fallback) are untouched. */
static void send_resp_full(SockFd fd, int status, const char *ctype,
                           const char *body, size_t blen,
                           const char *set_cookie, const char *extra_hdr,
                           int head_only)
{
    /* Default security headers on every response: serve() is a public-facing
     * HTTP surface, so nosniff / frame-deny / referrer-policy cost nothing
     * and harden every content type; CSP is harmless on API responses
     * (browsers only enforce it on documents) and right on HTML.
     * `server { csp = "..." }` replaces the CSP line (the host's
     * agent-httpd has the same knob on its agenthttpd_config; both reject
     * CR/LF at ingest so the value cannot split the header). */
    char hdr[4096];
    const char *csp = g_serve_csp[0] ? g_serve_csp : "default-src 'self'";
    int n;
    if (status == 304) {
        n = snprintf(hdr, sizeof hdr,
                     "HTTP/1.1 304 Not Modified\r\n"
                     "Connection: close\r\n"
                     "X-Content-Type-Options: nosniff\r\n"
                     "X-Frame-Options: DENY\r\n"
                     "Referrer-Policy: no-referrer\r\n"
                     "Content-Security-Policy: %s\r\n", csp);
    } else {
        n = snprintf(hdr, sizeof hdr,
                     "HTTP/1.1 %d %s\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %zu\r\n"
                     "Connection: close\r\n"
                     "X-Content-Type-Options: nosniff\r\n"
                     "X-Frame-Options: DENY\r\n"
                     "Referrer-Policy: no-referrer\r\n"
                     "Content-Security-Policy: %s\r\n",
                     status, status_text(status), ctype, blen, csp);
    }
    /* snprintf returns the would-be length; refusing a truncated header is
     * fail-closed (never send a header whose Content-Length disagrees). */
    if (n <= 0 || (size_t)n + 3 >= sizeof hdr) return;
    size_t used = (size_t)n;

    if (extra_hdr && extra_hdr[0]) {
        size_t elen = strlen(extra_hdr);
        if (used + 3 >= sizeof hdr || elen > sizeof hdr - used - 3) return;
        memcpy(hdr + used, extra_hdr, elen);
        used += elen;
    }
    if (set_cookie && set_cookie[0]) {
        int n2 = snprintf(hdr + used, sizeof hdr - used,
                          "Set-Cookie: %s\r\n", set_cookie);
        if (n2 <= 0 || (size_t)n2 >= sizeof hdr - used) return;
        used += (size_t)n2;
    }
    if (used + 2 > sizeof hdr) return;
    memcpy(hdr + used, "\r\n", 2);
    used += 2;
    sock_send(fd, hdr, used);
    if (!head_only && status != 304 && body && blen)
        sock_send(fd, body, blen);
}

static void send_resp(SockFd fd, int status, const char *ctype,
                      const char *body, size_t blen, const char *set_cookie)
{
    send_resp_full(fd, status, ctype, body, blen, set_cookie, NULL, 0);
}

/* ---- SSE (text/event-stream) -----------------------------------------
 * 为什么单独一个函数: SSE **不能有 Content-Length** —— 长度未知, 连接靠
 * "服务端写完后关闭" 或客户端断开结束。send_resp 写死了 Content-Length 与
 * Connection: close, 直接复用它会让客户端一直等一个永远读不满的 body。
 *
 * 这里发头之后立刻返回, 由调用方逐块写入(每块一次 send, 即一次 flush ——
 * TCP 上小包会被 Nagle 合并, 但 Nagle 最多延迟 40ms, 对"看到进度"足够了)。
 *
 * 安全头与 send_resp 保持一致: nosniff / frame-deny / referrer-policy。
 * 不设 CSP —— 事件流不是文档, CSP 对它无意义。
 * 额外加 X-Accel-Buffering: no, 让 nginx 不缓冲(否则整个流会被攒起来,
 * 等于没流式)。 */
static void send_sse_head(SockFd fd, const char *set_cookie)
{
    char hdr[1024];
    int n = snprintf(hdr, sizeof hdr,
                     "HTTP/1.1 200 OK\r\n"
                     "Content-Type: text/event-stream; charset=utf-8\r\n"
                     "Cache-Control: no-cache\r\n"
                     "X-Accel-Buffering: no\r\n"
                     "Connection: close\r\n"
                     "X-Content-Type-Options: nosniff\r\n"
                     "X-Frame-Options: DENY\r\n"
                     "Referrer-Policy: no-referrer\r\n");
    if (n > 0 && set_cookie && set_cookie[0]) {
        int n2 = snprintf(hdr + n, (size_t)sizeof hdr - (size_t)n,
                          "Set-Cookie: %s\r\n", set_cookie);
        if (n2 > 0) n += n2;
    }
    if (n > 0 && (size_t)n + 2 < sizeof hdr) {
        memcpy(hdr + n, "\r\n", 3);
        n += 2;
    }
    if (n > 0) sock_send(fd, hdr, (size_t)n);
}

/* 发一个 SSE 事件: "data: <json>\n\n"。json 里的换行必须已被序列化器转义
 * (
 变成两个字符), 否则一个事件会被拆成多行 —— 客户端解析出错。
 * 这里再做一次防御: 若真的含裸换行, 拆成多个 data: 行(RFC 允许)。
 * 返回 0 表示全部 sock_send 成功; 任一段 < 0(连接断开)返回 -1, 供调用方
 * 标记 sse_broken。 */
static int send_sse_event(SockFd fd, const char *data, size_t len)
{
    static const char prefix[] = "data: ";
    static const char nl = '\n';
    size_t start = 0;
    int worst = 0;
    while (start <= len) {
        size_t end = start;
        while (end < len && data[end] != '\n') end++;
        if (sock_send(fd, prefix, sizeof prefix - 1) < 0) worst = -1;
        if (end > start && sock_send(fd, data + start, end - start) < 0) worst = -1;
        if (sock_send(fd, &nl, 1) < 0) worst = -1;
        if (sock_send(fd, &nl, 1) < 0) worst = -1;
        if (end >= len) break;
        start = end + 1;
    }
    return worst;
}
