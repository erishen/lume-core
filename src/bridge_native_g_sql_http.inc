#include "http_ssrf.h"   /* shared SSRF gate with builtins_http_a_ssrf.inc */

/* ---------------- SQLite (P6 three-backend parity, 2026-10-20) ----------------
 *
 * Native sql_query / sql_write / sql_tx_* — compiled only when the lume-core
 * build probed libsqlite3 (backend.c passes -DLUME_HAS_SQLITE=1 and the
 * SQLITE_PREFIX include path). Same semantics as the interpreter's
 * builtins_sql.c: query returns a list of row maps (rows capped at 200);
 * write goes through the same single-statement whitelist (sql_guard_internal.h,
 * shared with the interpreter) and returns the affected count; tx_begin
 * opens READWRITE|CREATE + BEGIN and returns an opaque handle.
 *
 * Differences that are structural, not bugs: the handle is a plain heap
 * struct (no GC finalizer on the native side — commit/rollback free it; an
 * abandoned open transaction leaks until process exit, documented in
 * TODO.md P6). Errors flow through lume_error_set, the native twin of
 * vm_set_error: inside try() they become {ok: null, err: "..."} and the
 * sql builtin returns null/-1; outside try() they print and exit. */

/* rt.c container/error helpers, needed by the VM-free http_get bridge below
 * (which lives outside the SQLITE block). The SQLITE block repeats these
 * declarations; C permits identical compatible extern redeclarations. */
extern void *lume_map_new(void);
extern int64_t lume_map_put_b(void *m, const char *k, int64_t v);
extern int64_t lume_map_put_i(void *m, const char *k, int64_t v);
extern int64_t lume_map_put_s(void *m, const char *k, const char *v);
extern int64_t lume_map_get_i(const void *m, const char *k, int64_t dflt);

#if LUME_HAS_SQLITE
#include <sqlite3.h>
#include <errno.h>   /* strerror(errno) in the connect-failure message */
#include <stdarg.h>
#include <stdint.h>
#include "sql_guard_internal.h"

/* rt.c container/error helpers referenced by the native sql builtins. */
extern int64_t lume_list_len(const void *l);
extern int64_t lume_list_push_i(void *l, int64_t v);
extern int64_t lume_list_push_s(void *l, const char *v);
extern int64_t lume_list_push_f(void *l, double v);
extern int64_t lume_list_push_obj(void *l, void *v);
extern void *lume_list_new(void);
extern void *lume_map_new(void);
extern int64_t lume_map_put_i(void *m, const char *k, int64_t v);
extern int64_t lume_map_put_s(void *m, const char *k, const char *v);
extern int64_t lume_map_put_f(void *m, const char *k, double v);
extern int64_t lume_map_put_obj(void *m, const char *k, void *v);
extern const char *lume_list_param_cstr(const void *l, int64_t i);
extern void lume_error_set(const char *msg);

/* lume_error_set takes one plain string; the sql builtins want formatted
 * messages (the interpreter's vm_set_error does the formatting). */
static void lume_sql_errf(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    lume_error_set(buf);
}

#define SQL_ROW_CAP 200

typedef struct {
    sqlite3 *db;
    char *path;
    int state;   /* 0 open, 1 committed, 2 rolled back */
} LumeSqlTx;

/* Open-handle registry — the native twin of the interpreter's OBJ_SQLTX
 * GC finalizer. The interpreter reclaims a transaction the script drops
 * (uncommitted/un-rolled-back) when the GC collects its Obj; the native
 * handle is a plain heap struct with no such hook, so an abandoned open
 * transaction pinned its sqlite connection (and the BEGIN lock) until
 * process exit — a real leak in long-running server{} deployments
 * (TODO.md P6). Registration lets the serve loop reclaim every
 * still-open handle at the request boundary. */
#define SQL_TX_MAX_OPEN 64
static LumeSqlTx *g_open_tx[SQL_TX_MAX_OPEN];
static int g_open_tx_n = 0;

static void sql_tx_register(LumeSqlTx *t)
{
    if (g_open_tx_n < SQL_TX_MAX_OPEN) g_open_tx[g_open_tx_n++] = t;
}

static void sql_tx_unregister(LumeSqlTx *t)
{
    for (int i = 0; i < g_open_tx_n; i++) {
        if (g_open_tx[i] == t) {
            g_open_tx[i] = g_open_tx[--g_open_tx_n];
            return;
        }
    }
}

/* Busy timeout: same environment knob and defaults as the interpreter's
 * builtins_sql.c. */
static int lume_sql_busy_timeout_ms(void)
{
    const char *e = getenv("LUME_SQLITE_BUSY_TIMEOUT_MS");
    if (!e || !e[0]) return 5000;
    char *end = NULL;
    long v = strtol(e, &end, 10);
    if (!end || *end != '\0' || v < 0) return 5000;
    if (v > 60000) v = 60000;
    return (int)v;
}

/* DSN semantics identical to the interpreter: bare path wins; empty/NULL
 * falls back to env SQLITE_DB. */
static const char *lume_sql_db_path(const char *db)
{
    if (db && db[0]) return db;
    const char *p = getenv("SQLITE_DB");
    return (p && p[0]) ? p : NULL;
}

/* One row -> one LumeMap; SQL NULL becomes a null OBJ slot (prints "null",
 * get() answers null — same as the interpreter's JSON round-trip). */
static void sql_row_to_map(sqlite3_stmt *st, void *m)
{
    int ncol = sqlite3_column_count(st);
    for (int i = 0; i < ncol; i++) {
        const char *key = sqlite3_column_name(st, i);
        if (!key) key = "col";
        switch (sqlite3_column_type(st, i)) {
        case SQLITE_INTEGER:
            lume_map_put_i(m, key, sqlite3_column_int64(st, i));
            break;
        case SQLITE_FLOAT:
            lume_map_put_f(m, key, sqlite3_column_double(st, i));
            break;
        case SQLITE_NULL:
            lume_map_put_obj(m, key, NULL);
            break;
        default: {
            /* sqlite3_column_text is a pointer into the statement's own
             * buffer: the next sqlite3_step (or finalize) reuses it, so the
             * map must take its own copy. map_put_s stores the pointer
             * verbatim (rt.c map_put), which is fine for literals but fatal
             * for volatile column text. */
            const char *txt = (const char *)sqlite3_column_text(st, i);
            lume_map_put_s(m, key, txt ? strdup(txt) : "");
            break;
        }
    }
    }
}

/* Bind a params LumeList to a prepared statement; the interpreter binds the
 * same values as text (SQLite affinity converts numbers). */
static void sql_bind_params(sqlite3_stmt *st, const void *params)
{
    int64_t n = params ? lume_list_len(params) : 0;
    for (int64_t i = 0; i < n; i++) {
        const char *v = lume_list_param_cstr(params, i);
        if (v)
            sqlite3_bind_text(st, (int)(i + 1), v, -1, SQLITE_TRANSIENT);
        else
            sqlite3_bind_null(st, (int)(i + 1));
    }
}

void *lume_bi_sql_query(const char *db, const char *sql, void *params)
{
    const char *path = lume_sql_db_path(db);
    if (!path) {
        lume_sql_errf("sql_query: no database (set SQLITE_DB or pass a path)");
        return NULL;
    }
    if (!sql || !sql[0]) { lume_error_set("sql_query: empty SQL"); return NULL; }
    char body[SQL_MAX];
    const char *verr = sql_validate_read(sql, body, sizeof body);
    if (verr) {
        lume_sql_errf("sql_query: %s", verr);
        return NULL;
    }
    sqlite3 *sq = NULL;
    if (sqlite3_open_v2(path, &sq, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        lume_sql_errf("sql_query: cannot open '%s' read-only", path);
        if (sq) sqlite3_close(sq);
        return NULL;
    }
    sqlite3_busy_timeout(sq, lume_sql_busy_timeout_ms());
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(sq, body, -1, &st, NULL) != SQLITE_OK) {
        lume_sql_errf("sql_query: %s", sqlite3_errmsg(sq));
        sqlite3_close(sq);
        return NULL;
    }
    sql_bind_params(st, params);
    void *out = lume_list_new();
    while (lume_list_len(out) < SQL_ROW_CAP &&
           sqlite3_step(st) == SQLITE_ROW) {
        void *row = lume_map_new();
        sql_row_to_map(st, row);
        lume_list_push_obj(out, row);
    }
    sqlite3_finalize(st);
    sqlite3_close(sq);
    return out;
}

long long lume_bi_sql_write(const char *db, const char *sql, void *params)
{
    const char *path = lume_sql_db_path(db);
    if (!path) {
        lume_sql_errf("sql_write: no database (set SQLITE_DB or pass a path)");
        return -1;
    }
    if (!sql || !sql[0]) { lume_error_set("sql_write: empty SQL"); return -1; }
    char body[SQL_MAX];
    const char *verr = sql_validate_write(sql, body, sizeof body);
    if (verr) {
        lume_sql_errf("sql_write: %s", verr);
        return -1;
    }
    sqlite3 *sq = NULL;
    if (sqlite3_open_v2(path, &sq, SQLITE_OPEN_READWRITE, NULL) != SQLITE_OK) {
        lume_sql_errf("sql_write: cannot open '%s' for writing", path);
        if (sq) sqlite3_close(sq);
        return -1;
    }
    sqlite3_busy_timeout(sq, lume_sql_busy_timeout_ms());
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(sq, body, -1, &st, NULL) != SQLITE_OK) {
        lume_sql_errf("sql_write: %s", sqlite3_errmsg(sq));
        sqlite3_close(sq);
        return -1;
    }
    sql_bind_params(st, params);
    /* RETURNING drain (mirrors lume_bi_sql_write): a top-level RETURNING
     * clause answers SQLITE_ROW on the first step; the write has already
     * happened, so drain the rows and require DONE afterwards. */
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) { /* drain RETURNING */ }
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        lume_sql_errf("sql_write: %s", sqlite3_errmsg(sq));
        sqlite3_close(sq);
        return -1;
    }
    long long affected = sqlite3_changes(sq);
    sqlite3_close(sq);
    return affected;
}

void *lume_bi_sql_tx_begin(const char *path)
{
    const char *p = lume_sql_db_path(path);
    if (!p) {
        lume_sql_errf("sql_tx_begin: no database (set SQLITE_DB or pass a path)");
        return NULL;
    }
    sqlite3 *sq = NULL;
    if (sqlite3_open_v2(p, &sq,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL)
        != SQLITE_OK) {
        lume_sql_errf("sql_tx_begin: cannot open '%s'", p);
        if (sq) sqlite3_close(sq);
        return NULL;
    }
    sqlite3_busy_timeout(sq, lume_sql_busy_timeout_ms());
    char *m = NULL;
    if (sqlite3_exec(sq, "BEGIN", NULL, NULL, &m) != SQLITE_OK) {
        lume_sql_errf("sql_tx_begin: BEGIN: %s", m ? m : sqlite3_errmsg(sq));
        sqlite3_free(m);
        sqlite3_close(sq);
        return NULL;
    }
    LumeSqlTx *tx = (LumeSqlTx *)calloc(1, sizeof *tx);
    if (!tx) { sqlite3_close(sq); lume_error_set("sql_tx_begin: out of memory"); return NULL; }
    tx->db = sq;
    tx->path = strdup(p);
    tx->state = 0;
    sql_tx_register(tx);
    return tx;
}

long long lume_bi_sql_tx_exec(void *tx, const char *sql, void *params)
{
    LumeSqlTx *t = (LumeSqlTx *)tx;
    if (!t || !t->db || t->state != 0) {
        lume_sql_errf("sql_tx_exec: transaction is already closed");
        return -1;
    }
    if (!sql || !sql[0]) { lume_error_set("sql_tx_exec: empty SQL"); return -1; }
    char body[SQL_MAX];
    const char *verr = sql_validate_write(sql, body, sizeof body);
    if (verr) {
        lume_sql_errf("sql_tx_exec: %s", verr);
        return -1;
    }
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(t->db, body, -1, &st, NULL) != SQLITE_OK) {
        lume_sql_errf("sql_tx_exec: %s", sqlite3_errmsg(t->db));
        return -1;
    }
    sql_bind_params(st, params);
    /* Same RETURNING drain as lume_bi_sql_write. */
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) { /* drain RETURNING */ }
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        /* Transaction stays open; the caller decides commit vs rollback. */
        lume_sql_errf("sql_tx_exec: %s", sqlite3_errmsg(t->db));
        return -1;
    }
    return sqlite3_changes(t->db);
}

void *lume_bi_sql_tx_query(void *tx, const char *sql, void *params)
{
    LumeSqlTx *t = (LumeSqlTx *)tx;
    if (!t || !t->db || t->state != 0) {
        lume_sql_errf("sql_tx_query: transaction is already closed");
        return NULL;
    }
    if (!sql || !sql[0]) { lume_error_set("sql_tx_query: empty SQL"); return NULL; }
    char body[SQL_MAX];
    const char *verr = sql_validate_read(sql, body, sizeof body);
    if (verr) {
        lume_sql_errf("sql_tx_query: %s", verr);
        return NULL;
    }
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(t->db, body, -1, &st, NULL) != SQLITE_OK) {
        lume_sql_errf("sql_tx_query: %s", sqlite3_errmsg(t->db));
        return NULL;
    }
    sql_bind_params(st, params);
    void *out = lume_list_new();
    while (lume_list_len(out) < SQL_ROW_CAP &&
           sqlite3_step(st) == SQLITE_ROW) {
        void *row = lume_map_new();
        sql_row_to_map(st, row);
        lume_list_push_obj(out, row);
    }
    sqlite3_finalize(st);
    return out;
}

static long long sql_tx_end(void *tx, int commit)
{
    LumeSqlTx *t = (LumeSqlTx *)tx;
    if (!t || !t->db || t->state != 0) {
        lume_sql_errf("sql_tx_%s: transaction is already closed",
                       commit ? "commit" : "rollback");
        return 0;
    }
    char *m = NULL;
    if (sqlite3_exec(t->db, commit ? "COMMIT" : "ROLLBACK", NULL, NULL, &m)
        != SQLITE_OK) {
        lume_sql_errf("sql_tx_%s: %s", commit ? "commit" : "rollback",
                       m ? m : sqlite3_errmsg(t->db));
        sqlite3_free(m);
        return 0;
    }
    sqlite3_close(t->db);
    t->db = NULL;
    t->state = commit ? 1 : 2;
    sql_tx_unregister(t);
    free(t->path);
    free(t);
    return 1;
}

long long lume_bi_sql_tx_commit(void *tx) { return sql_tx_end(tx, 1); }
long long lume_bi_sql_tx_rollback(void *tx) { return sql_tx_end(tx, 0); }

/* Reclaim every still-open handle: ROLLBACK (so the transaction lock is
 * released and the journal cleaned) then close + free. Called after each
 * native serve request — a handler that dropped its handle cannot pin the
 * connection until process exit. A CLI binary that abandons a handle is
 * covered by process exit (OS closes the fd and sqlite rolls back). */
void lume_bi_sql_tx_cleanup(void)
{
    for (int i = 0; i < g_open_tx_n; i++) {
        LumeSqlTx *t = g_open_tx[i];
        if (t && t->db && t->state == 0) {
            char *m = NULL;
            if (sqlite3_exec(t->db, "ROLLBACK", NULL, NULL, &m) != SQLITE_OK)
                sqlite3_free(m);
            sqlite3_close(t->db);
            t->db = NULL;
            t->state = 2;
        }
        free(t->path);
        free(t);
    }
    g_open_tx_n = 0;
}
/* (http_get bridge below stays inside this guarded native-runtime
 * section: LUME_HAS_SQLITE=1 marks the backend link that also provides rt.o;
 * the interpreter's bridge_native.o deliberately compiles neither block.) */

/* ============ Native http_get() bridge (2026-11-30) ============
 * VM-free twin of builtins_http.c's http_get for the native backends. The
 * test this unlocks (builtins-http-noproxy.lume) only needs plain http://
 * against a local server with allow_private, and specifically checks that
 * NO_PROXY bypasses a dead HTTP_PROXY. This implements that path in full:
 * URL parsing, NO_PROXY/LUME_NO_PROXY precedence, a bounded connect + GET,
 * and the {ok,status,body,err} map the interpreter returns. TLS (https://)
 * is explicitly refused — lume-core's native link has no libssl, like the
 * rest of the native runtime; failing closed beats a silent downgrade.
 */

static void lume_http_result(void *m, int ok, long status,
                             const char *body, const char *err)
{
    lume_map_put_b(m, "ok", ok);
    lume_map_put_i(m, "status", status);
    lume_map_put_s(m, "body", body ? body : "");
    lume_map_put_s(m, "err", err ? err : "");
}

/* NO_PROXY matching, mirroring builtins_http.c: proxy_should_bypass().
 * Precedence LUME_NO_PROXY > NO_PROXY > no_proxy; comma/space separated
 * tokens, optional ':port', leading '.' or '*' wildcards. */
static int lume_http_no_proxy(const char *host, int port)
{
    const char *np = getenv("LUME_NO_PROXY");
    if (!np || !*np) np = getenv("NO_PROXY");
    if (!np || !*np) np = getenv("no_proxy");
    if (!np || !*np) return 0;
    char *buf = (char *)malloc(strlen(np) + 1);
    if (!buf) return 0;
    strcpy(buf, np);
    char *tok = strtok(buf, ", \t\r\n");
    int bypass = 0;
    while (tok && !bypass) {
        char *colon = strrchr(tok, ':');
        char *th = tok;
        if (colon && colon != tok && strspn(colon + 1, "0123456789") == strlen(colon + 1)) {
            *colon = '\0';
            if ((int)strtoul(colon + 1, NULL, 10) != port) { tok = strtok(NULL, ", \t\r\n"); continue; }
        }
        if (*th == '*') { bypass = 1; break; }
        if (*th == '.') th++;
        size_t hl = strlen(host), tl = strlen(th);
        if (tl && hl >= tl && strcmp(host + hl - tl, th) == 0 &&
            (hl == tl || host[hl - tl - 1] == '.'))
            bypass = 1;
        tok = strtok(NULL, ", \t\r\n");
    }
    free(buf);
    return bypass;
}

void *lume_bi_http_get(const char *url, const void *opts)
{
    void *m = lume_map_new();
    if (!url || !*url) {
        lume_http_result(m, 0, 0, "", "http_get(): url is required");
        return m;
    }
    if (strncmp(url, "https://", 8) == 0) {
        /* Word for word what the interpreter answers for the same url
         * (builtins_http_f_call.inc) -- examples/http-get.lume prints these. */
        lume_http_result(m, 0, 0, "",
                         "http_get(): https:// needs libssl (rebuild with openssl)");
        return m;
    }
    if (strncmp(url, "http://", 7) != 0) {
        char umsg[512];
        snprintf(umsg, sizeof umsg, "http_get(): unsupported url: %s", url);
        lume_http_result(m, 0, 0, "", lume_alloc_str(umsg, strlen(umsg)));
        return m;
    }
    const char *start = url + 7;
    const char *slash = strchr(start, '/');
    size_t hlen = slash ? (size_t)(slash - start) : strlen(start);
    if (hlen == 0 || hlen > 255) {
        lume_http_result(m, 0, 0, "", "http_get(): invalid host");
        return m;
    }
    char authority[256];
    memcpy(authority, start, hlen);
    authority[hlen] = '\0';
    /* Userinfo is not part of the host. `http://evil@169.254.169.254/` must be
     * gated on 169.254.169.254 exactly as the interpreter gates it
     * (builtins_http_b_url.inc strips at the first '@'). Left in, the gate saw
     * the literal name "evil@169.254.169.254", its lookup failed, and a failed
     * lookup is deliberately fail-open for names -- so the refusal came out as
     * "DNS resolution failed" instead of the private-address message, and the
     * guard leaned on the connect step failing for an unrelated reason. The
     * Host header and the proxy request line read `authority` too, so dropping
     * the userinfo there is also what those fields are supposed to carry. */
    {
        char *at = strchr(authority, '@');
        if (at) memmove(authority, at + 1, strlen(at + 1) + 1);
    }
    char host[256];
    int port = 80;
    if (authority[0] == '[') {
        /* Bracketed IPv6 literal: the brackets are URL syntax, so they must
         * not reach the gate or getaddrinfo (see the same note in
         * builtins_http_b_url.inc's url_parse). */
        char *rb = strchr(authority, ']');
        if (!rb) {
            lume_http_result(m, 0, 0, "", "http_get(): invalid host");
            return m;
        }
        *rb = '\0';
        snprintf(host, sizeof host, "%s", authority + 1);
        if (rb[1] == ':') {
            long v = strtol(rb + 2, NULL, 10);
            if (v > 0 && v <= 65535) port = (int)v;
        }
        goto host_ready;
    }
    char *colon = strrchr(authority, ':');
    if (colon && strspn(colon + 1, "0123456789") == strlen(colon + 1)) {
        size_t hl = (size_t)(colon - authority);
        memcpy(host, authority, hl); host[hl] = '\0';
        port = (int)strtoul(colon + 1, NULL, 10);
    } else {
        strcpy(host, authority);
    }
host_ready: /* C11: a label cannot be followed by a declaration */
    ;
    const char *path = slash ? slash : "/";
    int allow_private = opts ? (int)lume_map_get_i(opts, "allow_private", 0) : 0;

    /* The SSRF gate the interpreter applies (builtins_http_f_call.c's
     * host_blocked): literal addresses and every resolved answer must be
     * public unless the caller opted in. This bridge used to read
     * allow_private and ignore it -- a compiled program reached 127.0.0.1 and
     * 169.254.169.254 with no gate at all, while the same program interpreted
     * was refused. One implementation, src/http_ssrf.h, shared by both lanes. */
    if (!allow_private && lume_ssrf_host_blocked(host)) {
        /* Same wording the interpreter prints (builtins_http_f_call.inc), host
         * included, so a refused request reads the same in either lane. */
        char rmsg[512];
        snprintf(rmsg, sizeof rmsg,
                 "http_get(): refused — %s resolves to a private/reserved address",
                 host);
        /* lume_map_put_s stores the pointer it is handed (it dups the key, not
         * the value), so the message has to own its bytes: rmsg is a stack
         * frame that dies on return, and the compiled script read "" back
         * instead of the refusal. Every other err/body here is a literal or a
         * heap buffer; this was the first one to hand over a local. */
        lume_http_result(m, 0, 0, "",
                         lume_alloc_str(rmsg, strlen(rmsg)));
        return m;
    }

    /* Proxy: mirror the interpreter's dead-proxy control. When a proxy is
     * configured and NO_PROXY does not bypass, route through it. */
    const char *proxy = NULL;
    if (!lume_http_no_proxy(host, port)) {
        const char *e = getenv("LUME_HTTP_PROXY");
        if (!e || !*e) e = getenv("HTTP_PROXY");
        if (!e || !*e) e = getenv("http_proxy");
        proxy = e;
    }
    const char *target_host = proxy ? proxy : host;
    int target_port = proxy ? 80 : port;
    char phost[256];
    if (proxy) {
        const char *ps = strncmp(proxy, "http://", 7) == 0 ? proxy + 7 : proxy;
        const char *pslash = strchr(ps, '/');
        size_t pl = pslash ? (size_t)(pslash - ps) : strlen(ps);
        if (pl == 0 || pl >= sizeof phost) {
            lume_http_result(m, 0, 0, "", "http_get(): invalid proxy");
            return m;
        }
        memcpy(phost, ps, pl); phost[pl] = '\0';
        char *pc = strrchr(phost, ':');
        if (pc && strspn(pc + 1, "0123456789") == strlen(pc + 1)) {
            target_port = (int)strtoul(pc + 1, NULL, 10);
            *pc = '\0';
        }
        target_host = phost;
    }

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    char portbuf[16];
    snprintf(portbuf, sizeof portbuf, "%d", target_port);
    if (getaddrinfo(target_host, portbuf, &hints, &res) != 0 || !res) {
        /* builtins_http_d_proxy.inc's set_why, byte for byte: a program that
         * prints err must read the same in either lane. */
        char dmsg[512];
        snprintf(dmsg, sizeof dmsg,
                 "http_get(): cannot reach %s (name lookup failed for %s)",
                 target_host, target_host);
        lume_http_result(m, 0, 0, "", lume_alloc_str(dmsg, strlen(dmsg)));
        return m;
    }
    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        lume_http_result(m, 0, 0, "", "http_get(): socket failed");
        return m;
    }
#ifdef _WIN32
    /* winsock2 的 setsockopt 要 const char *optval,而且 SO_RCVTIMEO/SO_SNDTIMEO
     * 在 Windows 上按毫秒的 DWORD 解释 —— 传 struct timeval 既类型不匹配,
     * 语义也是错的(5 秒会被当成 5 毫秒)。这里换算成毫秒再传。 */
    {
        const int timeout_ms = 5 * 1000;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout_ms, sizeof timeout_ms);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&timeout_ms, sizeof timeout_ms);
    }
#else
    struct timeval tv = { 5, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#endif
    if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        int err = errno;
        close(fd); freeaddrinfo(res);
        char cmsg[512];
        snprintf(cmsg, sizeof cmsg, "http_get(): cannot reach %s (%s)",
                 target_host, strerror(err));
        lume_http_result(m, 0, 0, "", lume_alloc_str(cmsg, strlen(cmsg)));
        return m;
    }
    freeaddrinfo(res);

    char req[2048];
    if (proxy)
        snprintf(req, sizeof req,
                 "GET http://%s%s HTTP/1.1\r\nHost: %s\r\nUser-Agent: lume-native\r\nConnection: close\r\n\r\n",
                 authority, path, authority);
    else
        snprintf(req, sizeof req,
                 "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: lume-native\r\nConnection: close\r\n\r\n",
                 path, authority);
    size_t rl = strlen(req);
    size_t sent = 0;
    while (sent < rl) {
        ssize_t n = send(fd, req + sent, rl - sent, 0);
        if (n <= 0) break;
        sent += (size_t)n;
    }

    /* Read the whole response (Connection: close) with a hard cap. */
    size_t cap = 1 << 20, len = 0;
    char *resp = (char *)malloc(cap + 1);
    if (!resp) { close(fd); lume_http_result(m, 0, 0, "", "http_get(): out of memory"); return m; }
    char chunk[8192];
    for (;;) {
        ssize_t n = recv(fd, chunk, sizeof chunk, 0);
        if (n <= 0) break;
        if (len + (size_t)n > cap) n = (ssize_t)(cap - len);
        if (n <= 0) break;
        memcpy(resp + len, chunk, (size_t)n);
        len += (size_t)n;
        if (len >= cap) break;
    }
    resp[len] = '\0';
    close(fd);
    (void)allow_private;  /* the gate above already ran for this hop; redirects are not
                           * followed by this bridge (it is a single-shot GET) */

    /* Parse status line + skip headers. */
    long status = 0;
    if (sscanf(resp, "HTTP/1.%*d %ld", &status) != 1) status = 0;
    const char *body = strstr(resp, "\r\n\r\n");
    body = body ? body + 4 : resp;
    /* The body has to be copied into the runtime's own allocator before resp
     * is freed: lume_map_put_s stores the pointer it is handed (it dups the
     * key, not the value), so handing it a view into resp left the result map
     * pointing at freed heap. On macOS the allocation usually survived long
     * enough to print; on Linux every compiled http_get() returned a body that
     * segfaulted on first read (tests/ssrf-parity.sh's allow_private leg). The
     * length comes from the buffer, so a body containing NULs stays intact. */
    size_t blen = len - (size_t)(body - resp);
    char *bcopy = lume_alloc_str(body, blen);
    lume_http_result(m, status >= 200 && status < 300, status,
                     bcopy ? bcopy : "",
                     status ? "" : "http_get(): malformed response");
    free(resp);
    return m;
}

#endif /* LUME_HAS_SQLITE (end: sql_tx cleanup + http_get bridge) */
