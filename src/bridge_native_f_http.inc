/* ---------------- HTTP plumbing ---------------- */

static const char *status_text(int code)
{
    switch (code) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    default:  return "OK";
    }
}

static void send_resp(SockFd fd, int status, const char *ctype,
                      const char *body, size_t blen)
{
    char hdr[512];
    int n = snprintf(hdr, sizeof hdr,
                     "HTTP/1.1 %d %s\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %zu\r\n"
                     "Connection: close\r\n"
                     "\r\n",
                     status, status_text(status), ctype, blen);
    if (n > 0) sock_send(fd, hdr, (size_t)n);
    if (body && blen) sock_send(fd, body, blen);
}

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

#if LUME_HAS_SQLITE
void lume_bi_sql_tx_cleanup(void);
#endif

void lume_srv_run(void)
{
#if defined(_WIN32)
    if (!wsock_start()) {
        fprintf(stderr, "lume: run(): WSAStartup failed\n");
        exit(1);
    }
#endif

    char portstr[16];
    snprintf(portstr, sizeof portstr, "%ld", g_port);

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    /* AF_INET, not AF_UNSPEC: on Windows, getaddrinfo with AI_PASSIVE +
     * AF_UNSPEC can hand back an IPv6 socket first, and binding the
     * IPv4 127.0.0.1 against it fails with WSAENOTSOCK (errno 10038).
     * IPv4-only keeps the accept loop's SrvReq contract unchanged. */
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    if (getaddrinfo(g_host, portstr, &hints, &res) != 0 || !res) {
        fprintf(stderr, "lume: run(): cannot resolve %s:%s\n", g_host, portstr);
        exit(1);
    }

#if defined(_WIN32)
    SockFd listener = INVALID_SOCKET;
#else
    SockFd listener = -1;
#endif
    for (struct addrinfo *r = res; r; r = r->ai_next) {
        listener = socket(r->ai_family, r->ai_socktype, r->ai_protocol);
        if (SOCK_BADP(listener)) continue;
        int one = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR,
                   (const char *)&one, sizeof one);
#if defined(_WIN32)
        if (bind(listener, r->ai_addr, (int)r->ai_addrlen) == 0 &&
#else
        if (bind(listener, r->ai_addr, (socklen_t)r->ai_addrlen) == 0 &&
#endif
            listen(listener, SERVE_BACKLOG) == 0)
            break;
        sock_close(listener);
#if defined(_WIN32)
        listener = INVALID_SOCKET;
#else
        listener = -1;
#endif
    }
    freeaddrinfo(res);

    if (SOCK_BADP(listener)) {
        fprintf(stderr, "lume: run(): cannot listen on %s:%ld (errno %d)\n",
                g_host, g_port, sock_err());
        exit(1);
    }
    fprintf(stderr, "lume: serving http://%s:%ld (native)\n", g_host, g_port);

    for (;;) {
        SockFd cfd = accept(listener, NULL, NULL);
        if (SOCK_BADP(cfd)) {
            if (sock_err() == SOCK_EINTR) continue;
            break;
        }
#if defined(SO_NOSIGPIPE)
        /* BSD/macOS counterpart of MSG_NOSIGNAL above. */
        {
            int nosig = 1;
            setsockopt(cfd, SOL_SOCKET, SO_NOSIGPIPE,
                       (const void *)&nosig, sizeof nosig);
        }
#endif

        char head[HEAD_BUF_MAX];
        size_t hlen = 0;
        size_t scanned = 0;
        int hdr_done = 0;
        while (hlen + 1 < sizeof head) {
            int n = sock_recv(cfd, head + hlen, sizeof head - hlen - 1);
            if (n <= 0) break;
            hlen += (size_t)n;
            head[hlen] = '\0';
            size_t i = scanned;
            for (; i + 3 < hlen; i++) {
                if (head[i] == '\r' && head[i + 1] == '\n' &&
                    head[i + 2] == '\r' && head[i + 3] == '\n') {
                    hdr_done = 1;
                    break;
                }
            }
            scanned = hlen > 3 ? hlen - 3 : 0;
            if (hdr_done) break;
        }
        if (!hdr_done) {
            send_resp(cfd, 400, "text/plain; charset=utf-8", "bad request", 11);
            sock_close(cfd);
            continue;
        }

        /* request line: METHOD SP PATH SP HTTP/1.1 */
        char method[16] = {0}, path[1024] = {0}, query[1024] = {0};
        const char *sp1 = strchr(head, ' ');
        const char *sp2 = sp1 ? strchr(sp1 + 1, ' ') : NULL;
        if (!sp1 || !sp2) {
            send_resp(cfd, 400, "text/plain; charset=utf-8", "bad request", 11);
            sock_close(cfd);
            continue;
        }
        size_t mlen = (size_t)(sp1 - head);
        if (mlen >= sizeof method) mlen = sizeof method - 1;
        memcpy(method, head, mlen);
        method[mlen] = '\0';
        size_t plen = (size_t)(sp2 - (sp1 + 1));
        if (plen >= sizeof path) plen = sizeof path - 1;
        memcpy(path, sp1 + 1, plen);
        path[plen] = '\0';
        char *q = strchr(path, '?');
        if (q) {
            strncpy(query, q + 1, sizeof query - 1);
            query[sizeof query - 1] = '\0';
            *q = '\0';
        }

        /* body per Content-Length */
        static char body[REQ_BUF_MAX];
        size_t body_len = 0;
        size_t body_off = 0;
        for (size_t i = 0; i + 3 < hlen; i++) {
            if (head[i] == '\r' && head[i + 1] == '\n' &&
                head[i + 2] == '\r' && head[i + 3] == '\n') {
                body_off = i + 4;
                break;
            }
        }
        const char *cl = ci_find(head, body_off, "content-length:");
        long clen = -1;
        if (cl) {
            cl += 15;
            while (*cl == ' ' || *cl == '\t') cl++;
            clen = strtol(cl, NULL, 10);
            if (clen < 0 || clen > (long)REQ_BUF_MAX) clen = -1;
        }
        if (clen > 0) {
            size_t have = hlen > body_off ? hlen - body_off : 0;
            if (have > (size_t)clen) have = (size_t)clen;
            memcpy(body, head + body_off, have);
            body_len = have;
            while (body_len < (size_t)clen) {
                int n = sock_recv(cfd, body + body_len,
                                  (size_t)clen - body_len);
                if (n <= 0) break;
                body_len += (size_t)n;
            }
        }

        /* route match */
        SrvHandler h = NULL;
        for (int i = 0; i < g_route_count && !h; i++) {
            if (strcmp(g_routes[i].method, method) == 0 &&
                strcmp(g_routes[i].path, path) == 0)
                h = g_routes[i].handler;
        }
        if (!h) {
            send_resp(cfd, 404, "text/plain; charset=utf-8", "not found", 9);
            sock_close(cfd);
            continue;
        }

        SrvReq req;
        req.method = method;
        req.path = path;
        req.query = query;
        req.body = body;
        req.body_len = body_len;
        req.user = NULL;   /* no native auth yet: an unauthenticated subject */

        char *out = NULL;
        size_t out_len = 0;
        int is_json = 0;
        h(&req, &out, &out_len, &is_json);

#if LUME_HAS_SQLITE
        /* A handler that dropped its sql_tx handle (never committed or
         * rolled back) must not pin the connection — and the BEGIN lock —
         * for the life of the process: roll back and close at the request
         * boundary (the native twin of the interpreter's GC finalizer;
         * TODO.md P6). */
        lume_bi_sql_tx_cleanup();
#endif

        if (out) {
            size_t blen = out_len;
            if (out_len == (size_t)-1) {
                /* text return: codegen leaves the length to the runtime */
                blen = strlen(out);
                is_json = 0;
            }
            send_resp(cfd, 200,
                      is_json ? "application/json; charset=utf-8"
                              : "text/html; charset=utf-8",
                      out, blen);
            /* out is heap-allocated only for JSON buffers; text returns point
             * at string constants in the binary. */
            if (is_json) free(out);
        } else {
            send_resp(cfd, 204, "text/plain; charset=utf-8", NULL, 0);
        }
        sock_close(cfd);
    }

    sock_close(listener);
}

