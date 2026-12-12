/* ============================================================================
 * builtins_http_a_ssrf.inc — SSRF gate: private/loopback/metadata address checks
 *
 * A fragment of builtins_http.c, not a translation unit: it is #included by
 * builtins_http.c in section order, and that whole file is left out of SRCS
 * when HTTP support is opted out (see the Makefile). Anything that rebuilds
 * build/builtins_http.o must depend on these fragments -- see HTTP_INCS.
 * ========================================================================== */

/* ---- 私有地址判定(SSRF 闸门的地基) ---- */

/* RFC1918 + 回环 + 链路本地 + CGNAT + 保留段。true = 不该从服务端主动打过去。 */
static bool ipv4_is_private(const unsigned char b[4]) {
    if (b[0] == 10) return true;                                  /* 10/8      */
    if (b[0] == 127) return true;                                 /* 127/8     */
    if (b[0] == 169 && b[1] == 254) return true;                  /* 链路本地/元数据 */
    if (b[0] == 172 && b[1] >= 16 && b[1] <= 31) return true;     /* 172.16/12 */
    if (b[0] == 192 && b[1] == 168) return true;                  /* 192.168/16 */
    if (b[0] == 100 && (b[1] & 0xc0) == 64) return true;          /* CGNAT 100.64/10 */
    if (b[0] == 192 && b[1] == 0 && b[2] == 0) return true;       /* IETF 协议预留 */
    if (b[0] == 198 && (b[1] & 0xfe) == 18) return true;          /* 198.18/15 */
    if ((b[0] & 0xf0) == 0xe0) return true;                       /* 组播 + 保留 */
    if (b[0] == 255 && b[1] == 255 && b[2] == 255 && b[3] == 255) return true;
    return false;
}

static bool ip_is_private(const char *ip) {
    struct in_addr a4;
    if (inet_pton(AF_INET, ip, &a4) == 1)
        return ipv4_is_private((const unsigned char *)&a4);
    struct in6_addr a6;
    if (inet_pton(AF_INET6, ip, &a6) == 1) {
        const unsigned char *p = (const unsigned char *)&a6;
        bool all_zero = true;
        for (int i = 0; i < 8; i++) if (p[i]) { all_zero = false; break; }
        if (all_zero) return true;                                /* ::        */
        if (p[0] == 0x00 && p[1] == 0x01) return true;            /* ::1       */
        if ((p[0] & 0xfe) == 0xfc) return true;                   /* fc00::/7 ULA */
        if ((p[0] & 0xfe) == 0xfe) return true;                   /* fe80::/10、ff00::/8 */
        /* IPv4-mapped (::ffff:10.0.0.1): 内嵌的四段才是真相。 */
        if (p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 0 &&
            p[5] == 0xff && p[6] == 0xff)
            return ipv4_is_private(p + 12);
        return false;
    }
    return true; /* 认不出来的形式一律按危险处理(fail closed) */
}

/* 解析后逐个 IP 判;任一个命中私有即拒绝。 */
static bool host_resolves_private(const char *host) {
    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_ADDRCONFIG;
    struct addrinfo *res = NULL;
    /* 解析失败 = 打不出去,直接放行(调用方会去连、连不上自然报错);
     * 拿到 0 条目同样放行(连不出去,不等于目标私有)——闸门只拦「私有」,
     * 不拦「不可达」,否则离线环境里所有公网请求都会被误杀成 SSRF。
     * service 必须给非空串:node=NULL 时 getaddrinfo 会 EAI_NONAME,
     * 而 host 常常是 IP 字面量(如代理 127.0.0.1),不能只当域名走。 */
    if (getaddrinfo(host, "0", &hints, &res) != 0 || !res) return false;
    bool hit = false;
    for (struct addrinfo *r = res; r; r = r->ai_next) {
        char buf[INET6_ADDRSTRLEN];
        if (!r->ai_addr) continue;
        if (r->ai_family == AF_INET) {
            hit = true;
            if (inet_ntop(AF_INET, &((struct sockaddr_in *)r->ai_addr)->sin_addr, buf,
                          sizeof buf))
                if (ip_is_private(buf)) { freeaddrinfo(res); return true; }
        } else if (r->ai_family == AF_INET6) {
            hit = true;
            if (inet_ntop(AF_INET6, &((struct sockaddr_in6 *)r->ai_addr)->sin6_addr, buf,
                          sizeof buf))
                if (ip_is_private(buf)) { freeaddrinfo(res); return true; }
        }
    }
    freeaddrinfo(res);
    /* 逐条都看过且都不私有 => 放行;只有一条地址都没拿到(极端情况)才拒。 */
    return !hit;
}
