/* ============================================================================
 * bridge_serve_f_static.inc — docroot: static files, RFC 7232 validators, serve_static
 *
 * A fragment of bridge_serve.c, not a translation unit: it is #included by
 * bridge_serve.c in section order, so editing here is editing
 * bridge_serve.c. Anything that rebuilds build/bridge_serve.o must depend on
 * these fragments -- see BSERVE_INCS in the Makefile.
 * ========================================================================== */

/* ---- static files (docroot) ---- */

/* extension compare, case-insensitive, no strcasecmp (mingw availability) */
static int ext_eq(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == *b;
}

static const char *mime_of(const char *path)
{
    static const struct { const char *ext, *mime; } tab[] = {
        {".html", "text/html; charset=utf-8"},
        {".htm",  "text/html; charset=utf-8"},
        {".css",  "text/css; charset=utf-8"},
        {".js",   "text/javascript; charset=utf-8"},
        {".mjs",  "text/javascript; charset=utf-8"},
        {".json", "application/json; charset=utf-8"},
        {".svg",  "image/svg+xml"},
        {".png",  "image/png"},
        {".jpg",  "image/jpeg"},
        {".jpeg", "image/jpeg"},
        {".gif",  "image/gif"},
        {".ico",  "image/x-icon"},
        {".txt",  "text/plain; charset=utf-8"},
        {".xml",  "application/xml"},
        {".pdf",  "application/pdf"},
        {".woff", "font/woff"},
        {".woff2","font/woff2"},
        {".wasm", "application/wasm"},
        {NULL, NULL},
    };
    const char *dot = strrchr(path, '.');
    if (!dot) return "application/octet-stream";
    for (int i = 0; tab[i].ext; i++)
        if (ext_eq(dot, tab[i].ext)) return tab[i].mime;
    return "application/octet-stream";
}

#define STATIC_MAX (64 * 1024 * 1024)

/* ---- RFC 7232 validators for the docroot path (P16.2) -------------------
 * Parity with agent-httpd's src/http/static.c: weak ETag W/"<size>-<mtime>"
 * (hex), Last-Modified as IMF-fixdate, If-None-Match taking precedence over
 * If-Modified-Since. A reload then costs the header block instead of the
 * whole bundle.
 *
 * Cache-Control is path-aware: Vite content-hashes the /assets/ files (the
 * filename is the content address), so those are served `immutable`;
 * index.html and other non-hashed files keep `no-cache` (store, but
 * revalidate). A precompressed `.gz` sibling (emitted by the build) is served
 * when the client accepts gzip, with `Content-Encoding: gzip` +
 * `Vary: Accept-Encoding`.
 *
 * Deliberately NOT emitted: an `Accept-Ranges` value of "bytes".
 * agent-httpd implements single-range 206 responses and can honestly
 * advertise it; this bridge has no Range handling at all, so it declares
 * `none` instead. Ignoring Range while claiming byte support makes clients
 * retry and re-download behind our back. */

#define STATIC_CACHE_CONTROL "no-cache"

/* Vite content-hashes /assets/ (index-<8hex>.js|css): the name is the
 * content address, so an immutable cache is safe. Everything else (index.html
 * and friends) must revalidate. */
static const char *static_cache_control(const char *rel)
{
    if (rel && strncmp(rel, "/assets/", 8) == 0)
        return "public, max-age=31536000, immutable";
    return STATIC_CACHE_CONTROL;
}

/* Client accepts gzip? Conservative token check: "gzip" present and not
 * explicitly rejected with ;q=0 (browsers send `gzip, deflate, br`). */
static int accepts_gzip(const char *h)
{
    if (!h || !h[0]) return 0;
    if (!strstr(h, "gzip")) return 0;
    if (strstr(h, "gzip;q=0")) return 0;
    return 1;
}

/* Convert Unix time_t to proleptic-Gregorian UTC fields (Howard Hinnant's
 * civil_from_days). Pure integer arithmetic: no gmtime_r/gmtime_s signature
 * divergence between POSIX and UCRT, no locale-dependent %a/%b, and no
 * timegm() (absent on Windows). Both sides of an If-Modified-Since compare
 * are UTC, so comparing these field tuples is a genuine time comparison. */
static void gm_parts(time_t t, int *year, unsigned *mon, unsigned *day,
                     unsigned *hour, unsigned *min, unsigned *sec,
                     unsigned *wday)
{
    time_t days = t / 86400;
    time_t rem = t % 86400;
    if (rem < 0) { rem += 86400; days--; }
    *hour = (unsigned)(rem / 3600);
    *min  = (unsigned)((rem % 3600) / 60);
    *sec  = (unsigned)(rem % 60);
    long w = (long)((days + 4) % 7);       /* 1970-01-01 was a Thursday */
    if (w < 0) w += 7;
    *wday = (unsigned)w;

    time_t z = days + 719468;
    time_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long y = (long)yoe + (long)era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = (mp < 10) ? mp + 3 : mp - 9;
    y += (m <= 2);
    *year = (int)y; *mon = m; *day = d;
}

static const char *const k_month[12] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
};
static const char *const k_wday[7] = {
    "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"
};

static void format_http_date(char *out, size_t outsz, time_t t)
{
    int y; unsigned mo, d, h, mi, s, wd;
    gm_parts(t, &y, &mo, &d, &h, &mi, &s, &wd);
    if (mo < 1 || mo > 12) mo = 1;
    if (wd > 6) wd = 0;
    snprintf(out, outsz, "%s, %02u %s %04d %02u:%02u:%02u GMT",
             k_wday[wd], d, k_month[mo - 1], y, h, mi, s);
}

static void compute_etag(const LUME_STAT_T *st, char *out, size_t outsz)
{
    snprintf(out, outsz, "W/\"%zx-%zx\"",
             (size_t)st->st_size, (size_t)st->st_mtime);
}

/* If-None-Match: "*" matches any current representation; a comma-separated
 * list matches when any member equals our validator (weak comparison — the
 * W/ prefix is ignored on both sides). */
static int etag_matches(const char *header, const char *etag)
{
    if (!header || !header[0]) return 0;
    if (strcmp(header, "*") == 0) return 1;
    const char *q = etag;
    if (q[0] == 'W' && q[1] == '/') q += 2;
    size_t qlen = strlen(q);
    const char *p = header;
    while (*p) {
        while (*p == ' ' || *p == ',') p++;
        const char *start = p;
        while (*p && *p != ',') p++;
        const char *stop = p;
        while (stop > start && (stop[-1] == ' ' || stop[-1] == '\r')) stop--;
        size_t len = (size_t)(stop - start);
        if (len > 2 && start[0] == 'W' && start[1] == '/') {
            start += 2; len -= 2;
        }
        if (len == qlen && strncmp(start, q, len) == 0) return 1;
    }
    return 0;
}

typedef struct { int y; unsigned mo, d, h, mi, s; } HttpDate;

/* Parse IMF-fixdate ("Sun, 06 Nov 1994 08:49:37 GMT") or a bare date. The
 * time of day matters: a client replaying our Last-Modified is asking about
 * the exact second the file changed, and "equal" counts as unmodified. */
static int parse_http_date(const char *s, HttpDate *o)
{
    if (!s || !*s) return 0;
    char mon[16] = "";
    int day = 0, year = 0, h = 0, mi = 0, sec = 0;
    const char *p = strchr(s, ',');
    p = p ? p + 1 : s;
    while (*p == ' ' || *p == '\t') p++;
    int got = sscanf(p, "%d %15[A-Za-z] %d %d:%d:%d",
                     &day, mon, &year, &h, &mi, &sec);
    if (got != 3 && got != 6) return 0;
    int mo = -1;
    if (strlen(mon) >= 3) {
        for (int i = 0; i < 12; i++)
            if (ci_eq_n(mon, k_month[i], 3)) { mo = i + 1; break; }
    }
    if (mo < 0 || day < 1 || day > 31 || year < 0) return 0;
    if (h > 23 || mi > 59 || sec > 60) return 0;
    if (year < 100) year += (year < 50) ? 2000 : 1900;  /* RFC 850 form */
    if (year < 1970) return 0;
    o->y = year; o->mo = (unsigned)mo; o->d = (unsigned)day;
    o->h = (unsigned)h; o->mi = (unsigned)mi; o->s = (unsigned)sec;
    return 1;
}

static int date_leq(const HttpDate *a, const HttpDate *b)
{
    if (a->y != b->y) return a->y < b->y;
    if (a->mo != b->mo) return a->mo < b->mo;
    if (a->d != b->d) return a->d < b->d;
    if (a->h != b->h) return a->h < b->h;
    if (a->mi != b->mi) return a->mi < b->mi;
    return a->s <= b->s;
}

static int not_modified_since(const char *header, time_t mtime)
{
    HttpDate since, changed;
    if (!parse_http_date(header, &since)) return 0;
    int y; unsigned mo, d, h, mi, s, wd;
    gm_parts(mtime, &y, &mo, &d, &h, &mi, &s, &wd);
    changed.y = y; changed.mo = mo; changed.d = d;
    changed.h = h; changed.mi = mi; changed.s = s;
    return date_leq(&changed, &since);   /* mtime <= validator time */
}

/* Answer a route-miss GET/HEAD from docroot. Returns 1 when the request has
 * been answered (200/304 with the file, or a 404: traversal / missing),
 * 0 when docroot is unset so the caller can emit its plain route 404.
 * The request path is URL-decoded BEFORE the ".." check, so %2e%2e cannot
 * slip past the traversal guard. Directory-shaped paths (trailing '/') map
 * to index.html inside that directory.
 *
 * P16.2: the validators are derived from stat() BEFORE the file is opened,
 * so a conditional hit answers 304 without reading a single body byte.
 * HEAD shares exactly the GET headers (including Content-Length) but sends
 * no body. HEAD still reads the file: that keeps Content-Length honest about
 * the bytes a GET would actually have served. */
static int serve_static(SockFd fd, const char *docroot, const char *path,
                        const HttpReq *req)
{
    if (!docroot || !docroot[0]) return 0;
    int head_only = (strcmp(req->method, "HEAD") == 0);

    char rel[1024];
    url_decode(path, rel, sizeof rel);
    if (strstr(rel, "..")) { /* traversal: hard 404, never resolved */
        send_resp_full(fd, 404, "text/plain; charset=utf-8", "not found", 9,
                       NULL, NULL, head_only);
        return 1;
    }
    size_t rlen = strlen(rel);
    if (rlen > 0 && rel[rlen - 1] == '/' && rlen + 11 < sizeof rel)
        strcpy(rel + rlen, "index.html");
    if (strcmp(rel, "/") == 0)
        snprintf(rel, sizeof rel, "/index.html");

    char full[2048];
    snprintf(full, sizeof full, "%s%s", docroot, rel);

    LUME_STAT_T st;
    if (LUME_STAT(full, &st) != 0 || !LUME_ISREG(st.st_mode) ||
        st.st_size < 0 || (size_t)st.st_size > (size_t)STATIC_MAX) {
        send_resp_full(fd, 404, "text/plain; charset=utf-8", "not found", 9,
                       NULL, NULL, head_only);
        return 1;
    }

    /* Precompressed `.gz` sibling: serve it (with Content-Encoding: gzip)
     * when the client accepts gzip. Validators come from the file actually
     * served, so the gzip and identity representations have distinct ETags. */
    char serve[2048];
    snprintf(serve, sizeof serve, "%s", full);
    int gz = 0;
    if (accepts_gzip(req->accept_encoding)) {
        char gzfull[2048];
        snprintf(gzfull, sizeof gzfull, "%s.gz", full);
        LUME_STAT_T gzst;
        if (LUME_STAT(gzfull, &gzst) == 0 && LUME_ISREG(gzst.st_mode) &&
            gzst.st_size >= 0 && (size_t)gzst.st_size <= (size_t)STATIC_MAX) {
            st = gzst;
            snprintf(serve, sizeof serve, "%s", gzfull);
            gz = 1;
        }
    }

    char etag[80], lm[64];
    compute_etag(&st, etag, sizeof etag);
    format_http_date(lm, sizeof lm, (time_t)st.st_mtime);

    /* RFC 9110 13.2.2: If-None-Match is authoritative. When it is present
     * but does not match, If-Modified-Since MUST be ignored. */
    int not_modified = req->inm[0]
        ? etag_matches(req->inm, etag)
        : not_modified_since(req->ims, (time_t)st.st_mtime);

    /* Both validators ride on 304 too (RFC 9111 4.3.4 wants the cache
     * directives the 200 would have carried). Accept-Ranges is a 200-only
     * entity header, and "none" is the honest value: no Range support here.
     * Vary: Accept-Encoding is always present (both representations exist);
     * Content-Encoding only when a .gz sibling is served. */
    char extra[256];
    snprintf(extra, sizeof extra,
             "ETag: %s\r\n"
             "Cache-Control: %s\r\n"
             "Last-Modified: %s\r\n"
             "Vary: Accept-Encoding\r\n"
             "%s"
             "%s",
             etag, static_cache_control(rel), lm,
             gz ? "Content-Encoding: gzip\r\n" : "",
             not_modified ? "" : "Accept-Ranges: none\r\n");

    if (not_modified) {
        send_resp_full(fd, 304, mime_of(full), NULL, 0, NULL, extra, 1);
        return 1;
    }

    FILE *fp = fopen(serve, "rb");
    if (!fp) {
        send_resp_full(fd, 404, "text/plain; charset=utf-8", "not found", 9,
                       NULL, NULL, head_only);
        return 1;
    }
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return 1; }
    long sz = ftell(fp);
    if (sz < 0 || sz > STATIC_MAX || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        send_resp_full(fd, 404, "text/plain; charset=utf-8", "not found", 9,
                       NULL, NULL, head_only);
        return 1;
    }
    char *buf = malloc(sz > 0 ? (size_t)sz : 1);
    if (!buf) {
        fclose(fp);
        send_resp_full(fd, 500, "text/plain; charset=utf-8",
                       "out of memory", 13, NULL, NULL, head_only);
        return 1;
    }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (got != (size_t)sz) {
        free(buf);
        send_resp_full(fd, 404, "text/plain; charset=utf-8", "not found", 9,
                       NULL, NULL, head_only);
        return 1;
    }
    send_resp_full(fd, 200, mime_of(full), buf, got, NULL, extra, head_only);
    free(buf);
    return 1;
}
