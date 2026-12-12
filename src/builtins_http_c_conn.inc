/* ============================================================================
 * builtins_http_c_conn.inc — connection helpers: non-blocking fd + poll deadlines, TLS attach
 *
 * A fragment of builtins_http.c, not a translation unit: it is #included by
 * builtins_http.c in section order, and that whole file is left out of SRCS
 * when HTTP support is opted out (see the Makefile). Anything that rebuilds
 * build/builtins_http.o must depend on these fragments -- see HTTP_INCS.
 * ========================================================================== */

/* ---- 连接助手:非阻塞 fd + poll,整体 deadline ---- */

typedef struct {
    int fd;   /* 底层 socket;TLS 时它仍是真 fd */
    SSL *ssl; /* NULL => 明文 */
    char why[160]; /* 连接失败原因,给调用方拼错误信息 */
} Conn;

/* why 是 160B 的错误原因缓冲;外部 %s 参数(主机名、CONNECT 回复头)可能远长于
 * 它。经 va_list 转发后由 libc 负责 NUL 截断,gcc 无法静态推导参数长度,
 * 不再告 -Wformat-truncation。 */
static void set_why(char *why, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(why, cap, fmt, ap);
    va_end(ap);
}

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static int wait_writable(int fd, long deadline) {
    for (;;) {
        long left = deadline - now_ms();
        if (left <= 0) return -2; /* timeout */
        struct pollfd p = { .fd = fd, .events = POLLOUT };
        int r = poll(&p, 1, (int)(left < 500 ? left : 500));
        /* EINTR 是 poll 的常见返回(定时器/子进程信号):重算剩余时间继续等,
         * 别把它当成「连不上」。 */
        if (r < 0) { if (errno == EINTR) continue; return -1; }
        if (r == 0) continue;
        if (p.revents & (POLLERR | POLLNVAL)) return -1;
        if (p.revents & POLLOUT) return 0;
    }
}

static int wait_readable(int fd, long deadline) {
    for (;;) {
        long left = deadline - now_ms();
        if (left <= 0) return -2;
        struct pollfd p = { .fd = fd, .events = POLLIN };
        int r = poll(&p, 1, (int)(left < 500 ? left : 500));
        /* 同 wait_writable:EINTR 重来,不算超时。 */
        if (r < 0) { if (errno == EINTR) continue;
                     fprintf(stderr, "[dbg] wait_readable poll r=%d errno=%d (%s)\n", r, errno, strerror(errno));
                     return -1; }
        if (r == 0) continue;
        if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) return 0;
        if (p.revents & POLLIN) return 0;
    }
}

static int conn_write(Conn *c, const char *buf, size_t len, long deadline) {
    size_t off = 0;
    while (off < len) {
#if defined(HAVE_OPENSSL)
        if (c->ssl) {
            int w = SSL_write(c->ssl, buf + off, (int)(len - off));
            if (w < 0) {
                int e = SSL_get_error(c->ssl, w);
                if (e == SSL_ERROR_WANT_WRITE) { if (wait_writable(c->fd, deadline) != 0) return -2; continue; }
                if (e == SSL_ERROR_WANT_READ)  { if (wait_readable(c->fd, deadline) != 0) return -2; continue; }
                return -1;
            }
            if (w == 0) return -1;
            off += (size_t)w;
        } else
#endif
        {
            if (wait_writable(c->fd, deadline) != 0) return -2;
            ssize_t w = send(c->fd, buf + off, len - off, 0);
            if (w < 0) { if (errno == EINTR) continue; return -1; }
            if (w == 0) return -1;
            off += (size_t)w;
        }
    }
    return 0;
}

/* 读一次,got 为实际字节数(0 = EOF)。 */
static int conn_read_some(Conn *c, char *buf, size_t n, size_t *got, long deadline) {
    *got = 0;
    for (;;) {
#if defined(HAVE_OPENSSL)
        if (c->ssl) {
            int r = SSL_read(c->ssl, buf, (int)n);
            if (r > 0) { *got = (size_t)r; return 0; }
            int e = SSL_get_error(c->ssl, r);
            if (e == SSL_ERROR_WANT_READ)  { if (wait_readable(c->fd, deadline) != 0) return -2; continue; }
            if (e == SSL_ERROR_WANT_WRITE) { if (wait_writable(c->fd, deadline) != 0) return -2; continue; }
            return -1;
        }
#endif
        if (wait_readable(c->fd, deadline) != 0) return -2;
        ssize_t r = recv(c->fd, buf, n, 0);
        if (r > 0) { *got = (size_t)r; return 0; }
        if (r == 0) return 0; /* EOF */
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
        return -1;
    }
}

/* 读满 want 字节或 EOF;got 为已收到字节数。 */
static int conn_read_exact(Conn *c, char *buf, size_t want, size_t *got, long deadline) {
    size_t off = 0;
    *got = 0;
    while (off < want) {
        size_t g = 0;
        int r = conn_read_some(c, buf + off, want - off, &g, deadline);
        if (r != 0) return r;
        if (g == 0) break; /* EOF */
        off += g;
        *got = off;
    }
    return 0;
}

static void conn_close(Conn *c) {
#if defined(HAVE_OPENSSL)
    if (c->ssl) { SSL_free(c->ssl); c->ssl = NULL; }
#endif
    if (c->fd >= 0) { close(c->fd); c->fd = -1; }
}

#if defined(HAVE_OPENSSL)
/* 证书模式在 CTX 上只装配一次:VERIFY_PEER + 系统 CA 路径。
 * 不校验证书等于在 TLS 上再挖个坑 —— 谁都能做中间人。CA 缺失本来就该响,
 * 让 SSL_do_handshake 吵出来,而不是悄悄放行。 */
static SSL_CTX *g_ssl_ctx;
static int ssl_ctx_ready(void) {
    if (g_ssl_ctx) return 0;
    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) return -1;
    SSL_CTX_set_mode(ctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_AUTO_RETRY);
    SSL_CTX_set_default_verify_paths(ctx);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
    g_ssl_ctx = ctx;
    return 0;
}
#endif

/* 挂 TLS。返回 0 成功,1 = 本构建没有 libssl,-1 = 握手/证书失败。
 * SNI 必须设,否则证书校验拿不到对得上的名字。 */
/* deadline 是绝对时刻:等待函数都按「deadline - now_ms()」算剩余时间,
 * 传相对值(比如 15000)会立刻被判成超时。 */
static int tls_attach(Conn *c, const char *sni_host, long deadline) {
#if !defined(HAVE_OPENSSL)
    (void)c; (void)sni_host;
    return 1;
#else
    if (ssl_ctx_ready() != 0) return -1;
    SSL *ssl = SSL_new(g_ssl_ctx);
    if (!ssl) return -1;
    SSL_set_fd(ssl, c->fd);
    SSL_set_tlsext_host_name(ssl, sni_host);
    SSL_set_connect_state(ssl);
    for (;;) {
        int r = SSL_do_handshake(ssl);
        if (r == 1) break;
        /* 握手不能再超出整体 deadline,但也不让单步被掐死:取两者较小值。 */
        long left = deadline - now_ms();
        if (left <= 0) left = HTTP_TLS_TIMEOUT_MS;
        if (left > HTTP_TLS_TIMEOUT_MS) left = HTTP_TLS_TIMEOUT_MS;
        long step = now_ms() + left;
        int e = SSL_get_error(ssl, r);
        if (e == SSL_ERROR_WANT_READ)  { if (wait_readable(c->fd, step) != 0) { SSL_free(ssl); return -1; } continue; }
        if (e == SSL_ERROR_WANT_WRITE) { if (wait_writable(c->fd, step) != 0) { SSL_free(ssl); return -1; } continue; }
        { unsigned long le = ERR_get_error(); char es[256] = "";
          ERR_error_string(le, es);
#ifndef NDEBUG
          fprintf(stderr, "[dbg] tls handshake failed code=%d err=%lu (%s)\n", e, le, es);
#endif
        }
        SSL_free(ssl);
        return -1;
    }
    c->ssl = ssl;
    return 0;
#endif
}

static int connect_with_deadline(int fd, const struct sockaddr *sa, socklen_t len,
                                 long deadline) {
    if (connect(fd, sa, len) == 0) return 0;
    if (errno != EINPROGRESS) return -1;
    for (;;) {
        long left = deadline - now_ms();
        if (left <= 0) return -1;
        struct pollfd p = { .fd = fd, .events = POLLOUT };
        int r = poll(&p, 1, (int)(left < 500 ? left : 500));
        if (r < 0) return -1;
        if (r == 0) continue;
        int soerr = 0;
        socklen_t sl = sizeof soerr;
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl) != 0) return -1;
        if (soerr != 0) return -1;
        return 0;
    }
}

static const char *proxy_for(int https) {
    const char *p = getenv("LUME_HTTP_PROXY");
    if (!p || !p[0]) p = getenv(https ? "https_proxy" : "http_proxy");
    if (!p || !p[0]) p = getenv(https ? "HTTPS_PROXY" : "HTTP_PROXY");
    return p;
}
