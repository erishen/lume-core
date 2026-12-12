/* ---- platform socket glue: one SockFd type and a few macros so the accept
 * loop below reads the same on POSIX and winsock. winsock wants int buffer
 * lengths (our buffers are far below INT_MAX), reports errors through
 * WSAGetLastError(), and needs one WSAStartup before anything. ---- */
#if defined(_WIN32)
typedef SOCKET SockFd;
#define SOCK_BADP(f) ((f) == INVALID_SOCKET)
#define sock_close(f) closesocket(f)
#define sock_err() WSAGetLastError()
#define SOCK_EINTR WSAEINTR
#define sock_send(f, b, n) send((f), (const char *)(b), (int)(n), 0)
#define sock_recv(f, b, n) recv((f), (char *)(b), (int)(n), 0)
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
#else
typedef int SockFd;
#define SOCK_BADP(f) ((f) < 0)
#define sock_close(f) close(f)
#define sock_err() errno
#define SOCK_EINTR EINTR
/* Keep the compiled-backend serve() in lockstep with bridge_serve.c: a
 * response is sent as header + body, so an aborted client used to raise
 * SIGPIPE on the second write and kill the generated server. Linux uses
 * MSG_NOSIGNAL per send; BSD/macOS sets SO_NOSIGPIPE on each accepted
 * socket below. Windows has no SIGPIPE. See the 2026-11-09 CI note. */
#if defined(MSG_NOSIGNAL)
#define LUME_SEND_FLAGS MSG_NOSIGNAL
#elif defined(__linux__)
/* backend_build_native() compiles this TU with plain `cc -O2` and no
 * -D_GNU_SOURCE, so feature macros may hide MSG_NOSIGNAL on glibc. The
 * kernel ABI value 0x4000 is stable; without the fallback this file would
 * silently fall back to flags=0 and keep the SIGPIPE bug. */
#define LUME_SEND_FLAGS 0x4000
#else
#define LUME_SEND_FLAGS 0
#endif
#define sock_send(f, b, n) send((f), (b), (n), LUME_SEND_FLAGS)
#define sock_recv(f, b, n) recv((f), (b), (n), 0)
#endif

/* Compiled-backend route cap. Kept in lockstep with the interpreter's
 * MAX_AL_ROUTES (lume.h): a generated app that registers fine interpreted but
 * silently loses routes once compiled is the worst version of this bug. */
#define NATIVE_ROUTES_MAX 128
#define REQ_BUF_MAX (1 << 20)
#define HEAD_BUF_MAX 16384
#define SERVE_BACKLOG 16

typedef struct {
    const char *method;
    const char *path;
    const char *query;
    const char *body;
    size_t body_len;
    const char *user;   /* authenticated subject, NULL until native auth exists */
} SrvReq;

typedef void (*SrvHandler)(const SrvReq *req, char **out, size_t *out_len,
                           int *is_json);

typedef struct {
    char *method;
    char *path;
    SrvHandler handler;
} NativeRoute;

static NativeRoute g_routes[NATIVE_ROUTES_MAX];
static int g_route_count = 0;
static char g_host[256] = "127.0.0.1";
static long g_port = 8082;

void lume_srv_init(const char *host, long long port)
{
    if (host) {
        snprintf(g_host, sizeof g_host, "%s", host);
    }
    g_port = (long)port;
}

void lume_srv_route(const char *method, const char *path, SrvHandler h)
{
    /* Overflow used to be a silent drop: the route simply never matched, and
     * the only symptom was a 404 on a handler that plainly exists in source.
     * Warn on stderr instead — registration happens before the accept loop,
     * so this surfaces at startup, not mid-request. */
    if (g_route_count >= NATIVE_ROUTES_MAX) {
        fprintf(stderr,
                "lume: route table full (%d routes, NATIVE_ROUTES_MAX=%d); "
                "dropping %s %s\n",
                g_route_count, NATIVE_ROUTES_MAX,
                method ? method : "?", path ? path : "?");
        return;
    }
    if (!method || !path) return;
    g_routes[g_route_count].method = strdup(method);
    g_routes[g_route_count].path = strdup(path);
    g_routes[g_route_count].handler = h;
    g_route_count++;
}

