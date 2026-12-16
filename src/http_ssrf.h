/* http_ssrf.h — the private/loopback/metadata address gate, in one place.
 *
 * The gate decides whether an outbound HTTP request may target a host:
 * literal IPv4/IPv6 addresses are checked directly, names are resolved and
 * *every* answer must be public (a single private A record is enough to
 * refuse — checking only the first answer lets round-robin DNS walk around
 * the gate). It lives here as `static inline` so both users can share it
 * without a link dependency:
 *
 *   - src/builtins_http.c      the interpreter's http_get/http_post/... and
 *                              the inbound SSE builtin (via
 *                              builtins_http_a_ssrf.inc, which is now only
 *                              wrappers over these helpers)
 *   - src/bridge_native.c      the compiled backends' http_get bridge
 *                              (bridge_native_g_sql_http.inc)
 *
 * Both are compiled with the platform socket headers already in scope, so this
 * header includes them itself only where that is harmless; every function is
 * static inline and prefixed `lume_ssrf_` so a translation unit that has its
 * own older copies keeps compiling.
 *
 * Why it matters that this is shared: the compiled `http_get` used to read the
 * `allow_private` option and then ignore it -- a natively compiled program
 * reached 127.0.0.1 and 169.254.169.254 with no gate at all, while the same
 * program under the interpreter was refused. The two lanes disagreed on a
 * security boundary, not on an output byte.
 */
#ifndef LUME_HTTP_SSRF_H
#define LUME_HTTP_SSRF_H

#include <stdbool.h>
#include <string.h>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#endif

/* RFC1918 + loopback + link-local + CGNAT + the reserved ranges a service
 * must never be talked into reaching. true = "do not dial this". */
static inline bool lume_ssrf_ipv4_private(const unsigned char b[4])
{
    if (b[0] == 0) return true;                               /* 0/8 "this network", incl. 0.0.0.0 */
    if (b[0] == 10) return true;                              /* 10/8       */
    if (b[0] == 127) return true;                             /* 127/8      */
    if (b[0] == 169 && b[1] == 254) return true;              /* link-local/metadata */
    if (b[0] == 172 && b[1] >= 16 && b[1] <= 31) return true; /* 172.16/12  */
    if (b[0] == 192 && b[1] == 168) return true;              /* 192.168/16 */
    if (b[0] == 100 && (b[1] & 0xc0) == 64) return true;      /* CGNAT 100.64/10 */
    if (b[0] == 192 && b[1] == 0 && b[2] == 0) return true;   /* IETF protocol block */
    if (b[0] == 198 && (b[1] & 0xfe) == 18) return true;      /* 198.18/15  */
    if ((b[0] & 0xf0) == 0xe0) return true;                   /* multicast + reserved */
    if (b[0] == 255 && b[1] == 255 && b[2] == 255 && b[3] == 255) return true;
    return false;
}

static inline bool lume_ssrf_ip_private(const char *ip)
{
    struct in_addr a4;
    if (inet_pton(AF_INET, ip, &a4) == 1)
        return lume_ssrf_ipv4_private((const unsigned char *)&a4);
    struct in6_addr a6;
    if (inet_pton(AF_INET6, ip, &a6) == 1) {
        const unsigned char *p = (const unsigned char *)&a6;
        bool all_zero = true;
        for (int i = 0; i < 8; i++) if (p[i]) { all_zero = false; break; }
        if (all_zero) return true;                             /* ::         */
        if (p[0] == 0x00 && p[1] == 0x01) return true;         /* ::1        */
        if ((p[0] & 0xfe) == 0xfc) return true;                /* fc00::/7 ULA */
        if ((p[0] & 0xfe) == 0xfe) return true;                /* fe80::/10, ff00::/8 */
        /* IPv4-mapped (::ffff:10.0.0.1): the embedded four octets are the truth. */
        if (p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 0 &&
            p[5] == 0xff && p[6] == 0xff)
            return lume_ssrf_ipv4_private(p + 12);
        return false;
    }
    return true;  /* unparseable: fail closed */
}

/* Resolve, then judge every answer. A name that does not resolve is *not*
 * treated as private: the gate blocks "private", not "unreachable" -- doing
 * otherwise would turn every offline build into a false SSRF report. The
 * caller will fail to connect and report that instead. A resolution that
 * yields no address at all is refused (fail closed). */
static inline bool lume_ssrf_host_resolves_private(const char *host)
{
    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_ADDRCONFIG;
    struct addrinfo *res = NULL;
    /* The service string must be non-empty: with node set and service NULL,
     * getaddrinfo answers EAI_NONAME for some literal forms, and hosts here
     * are often literals (a 127.0.0.1 proxy). */
    if (getaddrinfo(host, "0", &hints, &res) != 0 || !res) return false;
    bool hit = false;
    for (struct addrinfo *r = res; r; r = r->ai_next) {
        char buf[INET6_ADDRSTRLEN];
        if (!r->ai_addr) continue;
        if (r->ai_family == AF_INET) {
            hit = true;
            if (inet_ntop(AF_INET, &((struct sockaddr_in *)r->ai_addr)->sin_addr, buf,
                          sizeof buf))
                if (lume_ssrf_ip_private(buf)) { freeaddrinfo(res); return true; }
        } else if (r->ai_family == AF_INET6) {
            hit = true;
            if (inet_ntop(AF_INET6, &((struct sockaddr_in6 *)r->ai_addr)->sin6_addr, buf,
                          sizeof buf))
                if (lume_ssrf_ip_private(buf)) { freeaddrinfo(res); return true; }
        }
    }
    freeaddrinfo(res);
    return !hit;
}

/* The one entry point both callers use: is this host forbidden without
 * allow_private? Literal addresses are judged directly, names by resolution. */
static inline bool lume_ssrf_host_blocked(const char *host)
{
    struct in_addr a4;
    struct in6_addr a6;
    if (!host) return false;
    if (inet_pton(AF_INET, host, &a4) == 1) return lume_ssrf_ip_private(host);
    if (inet_pton(AF_INET6, host, &a6) == 1) return lume_ssrf_ip_private(host);
    return lume_ssrf_host_resolves_private(host);
}

#endif /* LUME_HTTP_SSRF_H */