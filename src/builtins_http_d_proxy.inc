/* ============================================================================
 * builtins_http_d_proxy.inc — NO_PROXY matching, proxy selection, open_conn
 *
 * A fragment of builtins_http.c, not a translation unit: it is #included by
 * builtins_http.c in section order, and that whole file is left out of SRCS
 * when HTTP support is opted out (see the Makefile). Anything that rebuilds
 * build/builtins_http.o must depend on these fragments -- see HTTP_INCS.
 * ========================================================================== */

/* ---- NO_PROXY / no_proxy 绕过(与 curl/wget 同语义) ----
 * 命中即不走代理、直连目标。支持:
 *   - 域名后缀(.example.com 与 example.com 都匹配 www.example.com / example.com)
 *   - 精确主机 / 字面 IP(localhost、127.0.0.1)
 *   - 通配 * 表示全部绕过
 *   - 可选 :port 约束(http://h:8080 仅该端口命中时绕过;IPv6 字面量跳过端口判定)
 * 优先级: LUME_NO_PROXY > NO_PROXY > no_proxy。即便显式设了 LUME_HTTP_PROXY,
 * 命中 NO_PROXY 也强制直连 —— 内网地址绕过是安全诉求,不应被强制代理覆盖。 */

/* 单条 token 与 host 是否匹配。host 是 URL 解析后的裸主机(IPv6 带方括号)。 */
static bool no_proxy_match_host(const char *host, const char *tok) {
    if (!host || !tok || !*tok) return false;
    if (tok[0] == '*') return true;                       /* 通配:全部绕过 */
    const char *dom = tok;
    if (dom[0] == '.') dom++;                             /* 去前缀点,二者等价 */
    size_t hl = strlen(host), dl = strlen(dom);
    if (dl == 0 || hl < dl) return false;
    if (hl == dl) return strcmp(host, dom) == 0;          /* 精确 */
    /* 比域名长:必须 ".dom" 结尾,避免 ample.com 误中 example.com */
    if (host[hl - dl - 1] == '.' && strcmp(host + hl - dl, dom) == 0) return true;
    return false;
}

static bool proxy_should_bypass(const Url *u) {
    const char *np = getenv("LUME_NO_PROXY");
    if (!np || !np[0]) np = getenv("NO_PROXY");
    if (!np || !np[0]) np = getenv("no_proxy");
    if (!np || !np[0]) return false;
    char buf[1024];
    size_t n = strlen(np);
    if (n >= sizeof buf) n = sizeof buf - 1;   /* 测试规模内不会截到有意义处 */
    memcpy(buf, np, n);
    buf[n] = '\0';
    char *tok = strtok(buf, ", \t\r\n");
    while (tok) {
        size_t tl = strlen(tok);
        while (tl && (tok[tl - 1] == ' ' || tok[tl - 1] == '\t')) tok[--tl] = '\0';
        if (*tok) {
            /* 可选 :port;IPv6 字面量([..])跳过端口判定 */
            if (tok[0] != '[') {
                char *colon = strrchr(tok, ':');
                if (colon && colon != tok &&
                    strspn(colon + 1, "0123456789") == strlen(colon + 1)) {
                    *colon = '\0';
                    unsigned p = (unsigned)strtoul(colon + 1, NULL, 10);
                    if (no_proxy_match_host(u->host, tok) && p == u->port) return true;
                } else if (no_proxy_match_host(u->host, tok)) {
                    return true;
                }
            } else if (no_proxy_match_host(u->host, tok)) {
                return true;
            }
        }
        tok = strtok(NULL, ", \t\r\n");
    }
    return false;
}

/* 综合代理解析:命中 NO_PROXY 时强制直连(NULL),否则走 proxy_for。 */
static const char *effective_proxy(Url *u) {
    if (proxy_should_bypass(u)) return NULL;
    return proxy_for(u->https);
}

/* 连上(必要时先开 CONNECT 隧道)。返回 0 成功,1 = 需要 libssl,-1 = 连不上。 */
static int open_conn(Url *u, const char *proxy, Conn *c, long deadline) {
    c->fd = -1;
    c->ssl = NULL;

    const char *chost = u->host;
    /* phost 必须活到函数结束:chost 会指向它,而 getaddrinfo / 失败原因 /
     * CONNECT 出错分支全都在下面的 if 块之外使用 chost。把缓冲留在块内
     * 就是出作用域后读栈(GCC -Wdangling-pointer 会报),不是无害告警。 */
    char phost[512];
    unsigned cport = u->port;
    int via_proxy = 0;
    if (proxy && proxy[0]) {
        /* 代理可能写成 host:port 或 http://host:port */
        const char *p = proxy;
        if (strncasecmp(proxy, "http://", 7) == 0) p = proxy + 7;
        else if (strncasecmp(proxy, "https://", 8) == 0) p = proxy + 8;
        snprintf(phost, sizeof phost, "%s", p);
        char *colon = strchr(phost, ':');
        if (colon) {
            *colon = '\0';
            unsigned q = parse_port(colon + 1, 8080);
            if (q) cport = q;
        }
        chost = phost;
        if (!cport) cport = 8080;
        via_proxy = 1;
    }

    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    /* service 必须给真实端口号:① node=NULL 时 service 也不能为空,否则 IP
     * 字面量(如代理 127.0.0.1)会 EAI_NONAME;② 若图省事填 "0",getaddrinfo
     * 返回的 sockaddr 里 sin_port 就是 0,connect 到端口 0 直接 EADDRNOTAVAIL。 */
    char portbuf[16];
    snprintf(portbuf, sizeof portbuf, "%u", cport);
    if (getaddrinfo(chost, portbuf, &hints, &res) != 0) {
        set_why(c->why, sizeof c->why, "name lookup failed for %s", chost);
        return -1;
    }
    int fd = -1;
    for (struct addrinfo *r = res; r; r = r->ai_next) {
        fd = socket(r->ai_family, SOCK_STREAM, 0);
        if (fd < 0) { fd = -1; continue; }
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        if (connect_with_deadline(fd, r->ai_addr, r->ai_addrlen, deadline) != 0) {
            /* No debug print here: every caller already reports the failure
             * ("http_get(): cannot reach ..."), and an -O2 build carries no
             * NDEBUG, so an unconditional fprintf(stderr) reached users. */
            close(fd);
            fd = -1;
            continue;
        }
        break;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        /* 带出原因:否则「连不上」永远只剩一句没信息的 cannot reach。 */
        set_why(c->why, sizeof c->why, "%s", strerror(errno));
        return -1;
    }
    c->fd = fd;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    if (via_proxy && u->https) {
        /* CONNECT 隧道:读头部直到 \r\n\r\n,2xx/3xx 才算开成。 */
        char req[1024];
        int n = snprintf(req, sizeof req,
                         "CONNECT %s:%u HTTP/1.1\r\nHost: %s:%u\r\n\r\n",
                         u->host, u->port, u->host, u->port);
        if (n < 0 || (size_t)n >= sizeof req) { conn_close(c); return -1; }
        if (conn_write(c, req, (size_t)n, deadline) != 0) {
            set_why(c->why, sizeof c->why, "proxy %s:%u unreachable for CONNECT", chost, cport);
            conn_close(c); return -1;
        }
        char hdr[2048];
        size_t off = 0, got = 0;
        for (;;) {
            if (conn_read_exact(c, hdr + off, 1, &got, deadline) != 0) {
                set_why(c->why, sizeof c->why, "proxy %s:%u sent no CONNECT reply", chost, cport);
                conn_close(c); return -1;
            }
            off += got;
            if (off >= 4 && memcmp(hdr + off - 4, "\r\n\r\n", 4) == 0) break;
            if (off + 1 >= sizeof hdr) {
                hdr[sizeof hdr - 1] = '\0';
                set_why(c->why, sizeof c->why, "proxy CONNECT reply: %s", hdr);
                conn_close(c); return -1;
            }
        }
        /* 代理回 407/403 时不能当成隧道建好往下走。
         * 不能硬编码状态码下标:状态行 "HTTP/1.1 200 OK" 里状态码第一位在
         * 下标 8(HTTP/ 占 0..4,'1' 5,'.' 6,' ' 7);定位第一个空格后取三位
         * 数字,顺带兼容 HTTP/1.0 与多余空格。 */
        int rc = 0;
        const char *sp = strstr(hdr, "HTTP/");
        if (sp && (sp = strchr(sp, ' ')) != NULL &&
            isdigit((unsigned char)sp[1]) && isdigit((unsigned char)sp[2]) &&
            isdigit((unsigned char)sp[3]))
            rc = (sp[1] - '0') * 100 + (sp[2] - '0') * 10 + (sp[3] - '0');
        if (rc < 200 || rc > 399) {
            hdr[off < sizeof hdr ? off : sizeof hdr - 1] = '\0';
            set_why(c->why, sizeof c->why, "proxy refused CONNECT (%d): %s", rc, hdr);
            conn_close(c); return -1;
        }
    }
    if (u->https) {
        int r = tls_attach(c, u->host, deadline);
        if (r == 1) { conn_close(c); return 1; }
        if (r != 0) {
            if (!c->why[0]) set_why(c->why, sizeof c->why, "TLS handshake failed");
            conn_close(c); return -1;
        }
    }
    return 0;
}
