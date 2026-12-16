/* ============================================================================
 * builtins_http_b_url.inc — URL parsing, host gate, redirect resolution
 *
 * A fragment of builtins_http.c, not a translation unit: it is #included by
 * builtins_http.c in section order, and that whole file is left out of SRCS
 * when HTTP support is opted out (see the Makefile). Anything that rebuilds
 * build/builtins_http.o must depend on these fragments -- see HTTP_INCS.
 * ========================================================================== */

/* ---- URL 解析 ---- */

typedef struct {
    const char *host;   /* 指向 hostbuf */
    const char *path;   /* 指向原串,以 '/' 开头 */
    unsigned port;
    int https;
} Url;

static unsigned parse_port(const char *s, unsigned dflt) {
    if (!s || !*s) return dflt;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s || v <= 0 || v > 65535) return 0;
    return (unsigned)v;
}

/* 0 成功,-1 不可解析。host 写进调用方的 hostbuf。 */
static int url_parse(const char *url, char *hostbuf, size_t hostsz, Url *u) {
    const char *rest;
    if (strncasecmp(url, "http://", 7) == 0)       { u->https = 0; u->port = 80;  rest = url + 7; }
    else if (strncasecmp(url, "https://", 8) == 0) { u->https = 1; u->port = 443; rest = url + 8; }
    else return -1;

    size_t seg = 0;
    while (rest[seg] && rest[seg] != '/' && rest[seg] != '?' && rest[seg] != '#') seg++;
    const char *auth = rest, *auth_end = rest + seg;
    for (const char *p = auth; p < auth_end; p++)
        if (*p == '@') { auth = p + 1; break; } /* 剥 userinfo */
    const size_t alen = (size_t)(auth_end - auth);
    u->path = auth_end;
    if (*u->path == '\0') u->path = "/"; /* 裸主机名 => 根路径 */

    if (auth[0] == '[') { /* IPv6 字面量:']' 之前都是 host */
        const char *cb = memchr(auth, ']', alen);
        if (!cb) return -1;
        /* The brackets are URL syntax, not part of the address: keep them and
         * inet_pton/getaddrinfo both fail, which silently walked around the
         * private-address gate ([::1] is not "private" if nothing can parse
         * it) and then reported "name lookup failed for [::1]". Store the bare
         * literal; error messages then name the address the user typed into
         * the brackets, and the gate and the resolver both see a real IPv6
         * address. */
        size_t hlen = (size_t)(cb - auth - 1);
        if (hlen == 0 || hlen + 1 >= hostsz) return -1;
        memcpy(hostbuf, auth + 1, hlen);
        hostbuf[hlen] = '\0';
        u->host = hostbuf;
        if (cb[1] == ':') {
            u->port = parse_port(cb + 2, u->port);
            if (!u->port) return -1;
        }
        return 0;
    }
    size_t i = 0;
    while (i < alen && auth[i] != ':') i++;
    if (i == 0 || i >= hostsz) return -1;
    memcpy(hostbuf, auth, i);
    hostbuf[i] = '\0';
    u->host = hostbuf;
    if (i < alen) {
        u->port = parse_port(auth + i + 1, u->port);
        if (!u->port) return -1;
    }
    return 0;
}

static bool host_blocked(const char *host) {
    struct in_addr a4;
    struct in6_addr a6;
    if (inet_pton(AF_INET, host, &a4) == 1) return ip_is_private(host);
    if (inet_pton(AF_INET6, host, &a6) == 1) return ip_is_private(host);
    return host_resolves_private(host); /* 域名:解析后逐个判 */
}

/* 把 Location 解析成绝对 URL(只处理绝对 URL、"//host/x"、"/x" 三种);
 * 命中返回 1,其余返回 0(调用方据此报错,不做猜测式拼接)。 */
static int resolve_redirect(const char *base, const char *loc, char *out, size_t outsz) {
    if (strncasecmp(loc, "http://", 7) == 0 || strncasecmp(loc, "https://", 8) == 0) {
        size_t n = strlen(loc);
        if (n == 0 || n >= outsz) return 0;
        memcpy(out, loc, n + 1);
        return 1;
    }
    Url b;
    char host[512];
    if (url_parse(base, host, sizeof host, &b) != 0) return 0;
    const char *scheme = b.https ? "https:" : "http:";
    if (loc[0] == '/' && loc[1] == '/') { /* "//host/path" */
        const char *slash = strchr(loc + 2, '/');
        size_t hl = slash ? (size_t)(slash - loc) : strlen(loc);
        if (hl == 0 || strlen(scheme) + hl >= outsz) return 0;
        memcpy(out, scheme, strlen(scheme));
        memcpy(out + strlen(scheme), loc, hl);
        out[strlen(scheme) + hl] = '\0';
        return 1;
    }
    if (loc[0] == '/') { /* 只换路径:保住 scheme://host,别把 '//' 里的斜杠当分隔符 */
        /* 早先这里写的是 strchr(base, '/'),命中的是 "http://" 的第二个
         * 斜杠(下标 5),于是 blen=5、拼出 "http:/final" —— 结果任何
         * Location: /xxx 形式的重定向都解析不出来,静默变成一次失败。 */
        const char *slash = strstr(base, "//");
        if (!slash) return 0;
        const char *after = slash + 2;
        const char *host_end = strchr(after, '/');
        if (!host_end) host_end = base + strlen(base);
        size_t blen = (size_t)(host_end - base); /* "http://host" 的长度 */
        if (blen + strlen(loc) >= outsz) return 0;
        memcpy(out, base, blen);
        memcpy(out + blen, loc, strlen(loc) + 1);
        return 1;
    }
    return 0;
}

/* 释放并复位:只 free 不复位,下一跳/收尾时会再 free 一次(双重释放直接 abort)。 */
static void body_done(sbuf *b) {
    free(b->p);
    b->p = NULL; b->len = 0; b->cap = 0;
}
