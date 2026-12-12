/* ============================================================================
 * builtins_http_e_msg.inc — request serialisation and response reading
 *
 * A fragment of builtins_http.c, not a translation unit: it is #included by
 * builtins_http.c in section order, and that whole file is left out of SRCS
 * when HTTP support is opted out (see the Makefile). Anything that rebuilds
 * build/builtins_http.o must depend on these fragments -- see HTTP_INCS.
 * ========================================================================== */

/* ---- 请求报文 ---- */

/* Host 头:默认端口不带 ':port';IPv6 字面量要加方括号。 */
static void append_host_header(sbuf *b, Url *u) {
    char host[600];
    unsigned dflt = u->https ? 443u : 80u;
    if (strchr(u->host, ':'))
        snprintf(host, sizeof host, "[%s]:%u", u->host, u->port);
    else if (u->port != dflt)
        snprintf(host, sizeof host, "%s:%u", u->host, u->port);
    else
        snprintf(host, sizeof host, "%s", u->host);
    sb_str(b, "Host: ");
    sb_str(b, host);
    sb_str(b, "\r\n");
}

/* headers 里有没有这个头(忽略大小写)。 */
static bool hdrs_has(Obj *hdrs, const char *key) {
    if (!hdrs || hdrs->type != OBJ_MAP) return false;
    for (int i = 0; i < hdrs->as.map.count; i++) {
        const char *k = hdrs->as.map.keys[i];
        if (k && k[0] && strcasecmp(k, key) == 0) return true;
    }
    return false;
}

/* 拼一个请求报文。method 是 "GET"/"POST"/… ,body 是带 body 的方法的请求体
 * (GET/DELETE 传 NULL)。skip_hdr 用来在降级成 GET 之后挡掉
 * Content-Length —— 留着一个说「后面还有 N 字节」的头而实际不发,服务端会
 * 一直读到超时。 */
/* keep_alive: SSE streams must NOT send `Connection: close` — the response is
 * read incrementally after the headers. The one-shot http_call passes 0. */
static int build_request(sbuf *b, Url *u, const char *proxy, Obj *hdrs,
                         const char *method, sbuf *body, const char *skip_hdr,
                         int keep_alive) {
    int via_proxy = (proxy && proxy[0] && !u->https) ? 1 : 0;
    if (via_proxy) { sb_str(b, method); sb_str(b, " "); sb_str(b, "http://"); sb_str(b, u->host); sb_str(b, u->path); }
    else           { sb_str(b, method); sb_str(b, " "); sb_str(b, u->path); }
    sb_str(b, " HTTP/1.1\r\n");

    append_host_header(b, u);
    sb_str(b, "User-Agent: lume-http/0.1\r\n");
    sb_str(b, "Accept: */*\r\n");
    /* 本实现不做解压,明确要 identity:否则中间代理(或服务端)回 gzip,
     * body 里就是一串二进制,脚本侧拿到的是乱码而非内容。 */
    sb_str(b, "Accept-Encoding: identity\r\n");
    sb_str(b, keep_alive ? "Connection: keep-alive\r\n"
                          : "Connection: close\r\n"); /* 无 keep-alive:响应读完即收工 */
    /* 带 body 的方法必须带 Content-Length:靠 Connection: close 结尾收尾的
     * 隐式长度对 POST/PUT/PATCH 不成立,服务端会当请求还没发完。
     * 但用户自己在 headers 里给了就别再补一个 —— 报文里出现两个
     * Content-Length 是请求走私的经典诱饵,合规的客户端只会报错。 */
    if (body && body->len > 0 && !hdrs_has(hdrs, "Content-Length")) {
        char cl[64];
        int n = snprintf(cl, sizeof cl, "Content-Length: %zu\r\n", body->len);
        if (n > 0 && (size_t)n < sizeof cl) sb_mem(b, cl, (size_t)n);
    }

    if (hdrs && hdrs->type == OBJ_MAP) {
        for (int i = 0; i < hdrs->as.map.count; i++) {
            const char *k = hdrs->as.map.keys[i];
            if (!k || !k[0]) continue;
            if (skip_hdr && strcasecmp(k, skip_hdr) == 0) continue;
            Value v = hdrs->as.map.vals[i];
            char line[1024];
            if (IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) {
                int n = snprintf(line, sizeof line, "%s: %s\r\n", k, obj_string(AS_OBJ(v)));
                if (n > 0 && (size_t)n < sizeof line) sb_mem(b, line, (size_t)n);
            } else if (IS_NUM(v)) {
                int n = snprintf(line, sizeof line, "%s: %g\r\n", k, AS_NUM(v));
                if (n > 0 && (size_t)n < sizeof line) sb_mem(b, line, (size_t)n);
            } else if (IS_BOOL(v)) {
                int n = snprintf(line, sizeof line, "%s: %s\r\n", k, AS_BOOL(v) ? "true" : "false");
                if (n > 0 && (size_t)n < sizeof line) sb_mem(b, line, (size_t)n);
            }
        }
    }
    sb_str(b, "\r\n");
    /* body 跟在空行之后 —— 顺序错了就是「头部里混着正文」。 */
    if (body && body->len > 0) sb_mem(b, body->p, body->len);
    return b->oom ? -1 : 0;
}

/* ---- 响应读取 ---- */

/* 读头部到 \r\n\r\n 为止,解析状态码。返回 0 成功,-1 失败,-2 超时。 */
static int read_head(Conn *c, char *hdr, size_t hdrsz, int *status, long deadline) {
    size_t off = 0, got = 0;
    for (;;) {
        if (conn_read_exact(c, hdr + off, 1, &got, deadline) != 0) return -2;
        off += got;
        if (off >= 4 && memcmp(hdr + off - 4, "\r\n\r\n", 4) == 0) break;
        if (off + 1 >= hdrsz) return -1; /* 头太大:当作畸形响应 */
    }
    /* 状态行 "HTTP/1.1 200 OK":'HTTP/' 占 0..4,'1' 5,'.' 6,'1' 7,' ' 8,
     * 状态码第一位在下标 9 —— atoi 会自动吃到末尾空白,直接整段解析即可。 */
    if (isdigit((unsigned char)hdr[9])) *status = atoi(hdr + 9);
    else *status = 0;
    return 0;
}

static bool head_has(const char *hdr, const char *key) {
    return strncasecmp(hdr, key, strlen(key)) == 0;
}

/* 按 Content-Length / chunked / EOF 三种方式读 body,总计不超过 max_bytes。 */
static int read_body(Conn *c, sbuf *b, size_t max_bytes, const char *hdr,
                     long deadline) {
    const char *cl = strstr(hdr, "Content-Length:");
    if (cl) {
        cl += strlen("Content-Length:");
        while (*cl == ' ' || *cl == '\t') cl++;
        long long want = strtoll(cl, NULL, 10);
        if (want > 0) {
            if ((size_t)want > max_bytes) want = (long long)max_bytes;
            char *chunk = malloc((size_t)want + 1);
            if (!chunk) return -1;
            size_t got = 0;
            int r = conn_read_exact(c, chunk, (size_t)want, &got, deadline);
            (void)got;
            if (r == 0) sb_mem(b, chunk, (size_t)want);
            free(chunk);
            return r;
        }
        return 0;
    }
    if (strstr(hdr, "Transfer-Encoding:") && strstr(hdr, "chunked")) {
        /* 逐块:行数 + 十六进制长度 + 数据 + CRLF,遇到 0 长度结束。 */
        for (;;) {
            char line[256];
            size_t n = 0, got = 0;
            for (; n + 1 < sizeof line;) {
                if (conn_read_exact(c, line + n, 1, &got, deadline) != 0) return -2;
                if (got == 0) return -1;
                n += got;
                if (line[n - 1] == '\n') break;
            }
            line[n > 0 ? n - 1 : 0] = '\0';
            long len = strtol(line, NULL, 16); /* hex */
            if (len <= 0) return 0;
            if (b->len + (size_t)len > max_bytes) return 0;
            char *chunk = malloc((size_t)len);
            if (!chunk) return -1;
            size_t g = 0;
            int r = conn_read_exact(c, chunk, (size_t)len, &g, deadline);
            if (r == 0) sb_mem(b, chunk, g);
            free(chunk);
            if (r != 0) return r;
            char crlf[2];
            size_t g2 = 0;
            conn_read_exact(c, crlf, 2, &g2, deadline); /* 吃掉 CRLF */
        }
    }
    /* 没有 Content-Length:读到 EOF 为止(Connection: close 的常规响应)。 */
    for (;;) {
        char buf[16384];
        size_t g = 0;
        int r = conn_read_some(c, buf, sizeof buf, &g, deadline);
        if (r != 0) return r;
        if (g == 0) return 0;
        if (b->len + g > max_bytes) { sb_mem(b, buf, max_bytes - b->len); return 0; }
        sb_mem(b, buf, g);
    }
}
