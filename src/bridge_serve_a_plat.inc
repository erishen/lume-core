/* ============================================================================
 * bridge_serve_a_plat.inc — platform socket glue, clock and small helpers
 *
 * A fragment of bridge_serve.c, not a translation unit: it is #included by
 * bridge_serve.c in section order, so editing here is editing
 * bridge_serve.c. Anything that rebuilds build/bridge_serve.o must depend on
 * these fragments -- see BSERVE_INCS in the Makefile.
 * ========================================================================== */

/* ---- platform socket glue (shared shape with bridge_native.c) ---- */
#if defined(_WIN32)
typedef SOCKET SockFd;
#define SOCK_BADP(f) ((f) == INVALID_SOCKET)
#define sock_close(f) closesocket(f)
#define sock_err() WSAGetLastError()
#define SOCK_EINTR WSAEINTR
#define sock_send(f, b, n) send((f), (const char *)(b), (int)(n), 0)
#define sock_recv(f, b, n) recv((f), (char *)(b), (int)(n), 0)
#define lume_getpid() _getpid()
static int g_wsock_started = 0;
static int wsock_start(void)
{
    if (!g_wsock_started) {
        WSADATA wd;
        if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) return 0;
        g_wsock_started = 1;
    }
    return 1;
}

/* gettimeofday is not in the windows CRT; the only use is a monotonic-ish
 * timestamp, _ftime covers it. */
#include <sys/timeb.h>
static int lume_gettimeofday(struct timeval *tv, void *tz)
{
    struct _timeb tb;
    (void)tz;
    _ftime(&tb);
    tv->tv_sec = (long)tb.time;
    tv->tv_usec = tb.millitm * 1000;
    return 0;
}
#define gettimeofday lume_gettimeofday
#else
typedef int SockFd;
#define SOCK_BADP(f) ((f) < 0)
#define sock_close(f) close(f)
#define sock_err() errno
#define SOCK_EINTR EINTR
/* A peer that hangs up before the response is written (a readiness probe,
 * an aborted SSE stream, a curl timeout) must not take this single-threaded
 * server down with it. send_resp_full() writes the header and the body in
 * two separate sends, so a bare send(..., 0) on the second write raises
 * SIGPIPE with the default disposition and kills the process. Linux opts
 * out per send via MSG_NOSIGNAL; BSD/macOS has no such flag and instead
 * gets SO_NOSIGPIPE on each accepted socket below. Windows has no SIGPIPE.
 * Found 2026-11-09: tests/wait_port.py opens a TCP connection and closes it
 * without sending a request; the 400 response's body write was killing the
 * route-cap server in the gcc:13-bookworm CI lane (curl saw code=000). */
#if defined(MSG_NOSIGNAL)
#define LUME_SEND_FLAGS MSG_NOSIGNAL
#elif defined(__linux__)
/* glibc/musl hide MSG_NOSIGNAL behind feature macros in strict-ANSI TUs.
 * The kernel ABI value is stable (0x4000), so keep a fallback: otherwise
 * a build with the macro hidden would silently get flags=0 and this bug
 * would come back. BSD/macOS take the SO_NOSIGPIPE path below instead. */
#define LUME_SEND_FLAGS 0x4000
#else
#define LUME_SEND_FLAGS 0
#endif
#define sock_send(f, b, n) send((f), (b), (n), LUME_SEND_FLAGS)
#define sock_recv(f, b, n) recv((f), (b), (n), 0)
#define lume_getpid() getpid()
#endif

/* Best-effort peer address for req.remote_addr. Wrong family/unavailable
 * socket leaves an empty string; callers treat empty as "unknown". */
static void fill_peer_addr(SockFd fd, char *out, size_t cap)
{
    out[0] = '\0';
    struct sockaddr_storage ss;
    memset(&ss, 0, sizeof ss);
#if defined(_WIN32)
    int len = (int)sizeof ss;
#else
    socklen_t len = sizeof ss;
#endif
    if (getpeername(fd, (struct sockaddr *)&ss, &len) != 0) return;
    if (ss.ss_family == AF_INET) {
        const struct sockaddr_in *sin = (const struct sockaddr_in *)&ss;
        inet_ntop(AF_INET, &sin->sin_addr, out, (int)cap);
    } else if (ss.ss_family == AF_INET6) {
        const struct sockaddr_in6 *sin6 = (const struct sockaddr_in6 *)&ss;
        inet_ntop(AF_INET6, &sin6->sin6_addr, out, (int)cap);
    }
}

/* Static validators (P16.2) need mtime + size. MSVCRT/UCRT spell these
 * _stat / struct _stat and expose _S_IFREG rather than S_ISREG; keep the
 * difference in one place so serve_static() stays platform-neutral. */
#if defined(_WIN32)
#define LUME_STAT(p, s)  _stat((p), (s))
#define LUME_STAT_T      struct _stat
#define LUME_ISREG(m)    (((m) & _S_IFMT) == _S_IFREG)
#else
#define LUME_STAT(p, s)  stat((p), (s))
#define LUME_STAT_T      struct stat
#define LUME_ISREG(m)    S_ISREG(m)
#endif

#define SERVE_BACKLOG 16
#define HEAD_BUF_MAX 16384
#define REQ_BUF_MAX (1 << 20)

typedef struct {
    char method[16];
    char path[1024];       /* path only, query stripped (URL-encoded) */
    char query[1024];      /* raw query string without '?' */
    char cookie[512];      /* raw Cookie header value (lume_sid=...), or "" */
    /* SSE: 路由可以返回 { sse: [...] } 走流式; 但只有客户端 Accept 里明确
     * 接受 text/event-stream 时才这么回 —— 否则同样的路由给浏览器(过代理、
     * 中间层会缓冲)会卡住不显示。 */
    char accept[256];      /* raw Accept header value, or "" */
    char accept_encoding[256]; /* raw Accept-Encoding header value, or "" */
    /* Client address: peer socket plus the two proxy headers nginx writes.
     * Routes get these as remote_addr / x_real_ip / x_forwarded_for so
     * visitor stats can record a real IP instead of an empty string. */
    char remote_addr[64];
    char x_real_ip[256];
    char x_forwarded_for[1024];
    /* RFC 7232 conditional headers for the static-file path only. Route
     * responses are dynamic and have no validator, so they ignore these. */
    char inm[256];         /* raw If-None-Match value, or "" */
    char ims[128];         /* raw If-Modified-Since value, or "" */
    char body[REQ_BUF_MAX];
    size_t body_len;
    const char *label;     /* route label, or NULL */
} HttpReq;

static long serve_now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(const char *src, char *dst, size_t cap)
{
    size_t o = 0;
    for (const char *p = src; *p && o + 1 < cap; p++) {
        if (*p == '+') {
            dst[o++] = ' ';
        } else if (*p == '%' && p[1] && p[2]) {
            int hi = hexval((unsigned char)p[1]);
            int lo = hexval((unsigned char)p[2]);
            if (hi >= 0 && lo >= 0) {
                dst[o++] = (char)(hi * 16 + lo);
                p += 2;
            } else {
                dst[o++] = *p;
            }
        } else {
            dst[o++] = *p;
        }
    }
    dst[o] = '\0';
}
