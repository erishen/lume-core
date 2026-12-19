/* rt_04_builtins.inc — §15  contains / log / parse / bool dispatch helpers
 *
 *  rt.c 的正文片段, 由 rt.c 按顺序 #include (单 TU: static 符号与
 *  include 顺序不变)。改这里等同于改 rt.c, build/rt.o 要重建 —— 见
 *  src/rt_parts.h 与 backend.c 的 backend_build_rt()。
 */

/* ============ 15. Builtins: contains / log / parse / bool ============ */
static const char *rt_memstr(const char *h, size_t n, const char *nd, size_t m)
{
    if (!m || n < m) return NULL;
    for (size_t i = 0; i + m <= n; i++)
        if (memcmp(h + i, nd, m) == 0) return h + i;
    return NULL;
}

int64_t lume_bi_contains(const char *s, const char *sub)
{
    if (!sub) return 1;
    size_t sn = (size_t)lume_str_len(sub);
    if (!sn) return 1;
    if (!s) return 0;
    return rt_memstr(s, (size_t)lume_str_len(s), sub, sn) != NULL;
}

/* split(s, sep): byte-based, strstr-driven. An empty sep yields [s]
 * (the interpreter's rule), and a trailing separator leaves a final
 * empty piece ("a," -> ["a", ""]). */
LumeList *lume_bi_split(const char *s, const char *sep)
{
    LumeList *out = lume_list_new();
    if (!out) return NULL;
    if (!s) s = "";
    size_t flen = sep ? (size_t)lume_str_len(sep) : 0;
    if (flen == 0) {
        lume_list_push_s(out, lume_dup_str(s));
        return out;
    }
    const char *p = s, *end = s + lume_str_len(s);
    for (;;) {
        const char *hit = rt_memstr(p, (size_t)(end - p), sep, flen);
        if (!hit) {
            lume_list_push_s(out, lume_dup_str(p));
            return out;
        }
        size_t n = (size_t)(hit - p);
        lume_list_push_s(out, lume_alloc_str(p, n));
        p = hit + flen;
        if (p > end) p = end;
    }
}

/* join(list, sep): the interpreter's str_of_value per element — strings
 * verbatim, ints %lld, floats %g, bools true/false, containers as the
 * same compact JSON print() renders. Same 16 MiB ceiling. */
char *lume_bi_join(const LumeList *l, const char *sep)
{
    JsonBuf b = { 0, 0, 0 };
    if (!l) return dup_str("");
    size_t flen = sep ? (size_t)lume_str_len(sep) : 0;
    for (int64_t i = 0; i < l->len; i++) {
        if (i && flen) {
            if (b.len + flen > LUME_STR_CAP) goto too_big;
            jb_putn(&b, sep, flen);
        }
        LumeSlot s = l->items[i];
        switch (s.tag) {
        case LUME_SLOT_STR:
            if (s.str) {
                size_t n = (size_t)lume_str_len(s.str);
                if (b.len + n > LUME_STR_CAP) goto too_big;
                jb_putn(&b, s.str, n);
            }
            break;
        case LUME_SLOT_FLOAT:
        case LUME_SLOT_BOOL:
        case LUME_SLOT_OBJ:
        case LUME_SLOT_INT:
        default:
            /* Scalars render exactly like the interpreter's str_of_value
             * (%g for floats, true/false for bools, %lld for ints), and a
             * container as compact JSON. slot_to_json quotes a string, so
             * the STR tag is handled above instead. */
            slot_to_json(&b, s);
            break;
        }
    }
    jb_putc(&b, '\0');
    return jb_take(&b);
too_big:
    free(b.p);
    lume_error_set("join() result too large");
    return dup_str("");
}

/* replace(s, from, to): literal global replace, byte-exact like the
 * interpreter's native_replace. An empty `from` returns s unchanged. */
char *lume_bi_replace(const char *s, const char *from, const char *to)
{
    if (!s) s = "";
    /* Empty `from` must be judged by the header length: a payload whose
     * first byte is NUL is a real 1+ byte search string, not "" (that
     * misjudgment made replace() return the haystack verbatim). */
    if (!from || lume_str_len(from) == 0) return lume_dup_str(s);
    if (!to) to = "";
    size_t slen = (size_t)lume_str_len(s);
    size_t flen = (size_t)lume_str_len(from);
    size_t tlen = (size_t)lume_str_len(to);
    JsonBuf b = { 0, 0, 0 };
    const char *p = s, *end = s + slen;
    int matched = 0;
    while (p < end) {
        if ((size_t)(end - p) >= flen && memcmp(p, from, flen) == 0) {
            if (b.len + tlen > LUME_STR_CAP) goto too_big;
            jb_putn(&b, to, tlen);
            p += flen;
            matched = 1;
        } else {
            if (b.len + 1 > LUME_STR_CAP) goto too_big;
            jb_putc(&b, *p);
            p++;
        }
    }
    if (!matched) { free(b.p); return lume_dup_str(s); }
    jb_putc(&b, '\0');
    return jb_take(&b);
too_big:
    free(b.p);
    lume_error_set("replace() result too large");
    return lume_dup_str(s);
}

/* substr(s, start, len): byte-based; a negative start counts from the
 * end and both bounds clamp. len < 0 means "to the end of the string"
 * — the spelling the emitters use for the two-argument form, where the
 * interpreter defaults len to n - start. */
char *lume_bi_substr(const char *s, int64_t start, int64_t len)
{
    if (!s) return dup_str("");
    int64_t n = lume_str_len(s);
    if (start < 0) start = n + start;
    if (start < 0) start = 0;
    if (start > n) start = n;
    if (len < 0 || start + len > n) len = n - start;
    return lume_alloc_str(s + start, (size_t)len);
}

/* len_chars / substr_chars (2026-12-19): code-point view of the same
 * strings. len()/substr() count bytes, so len("中文") is 6 and
 * substr("中文",0,1) yields half a character; these two answer in
 * characters for UI copy. Invalid UTF-8 is never fatal: each bad lead
 * byte advances 1 byte, so the offsets always land on byte boundaries
 * and nothing is dropped. */
static size_t utf8_seq_len(unsigned char c)
{
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

static size_t utf8_char_count(const char *s, size_t n)
{
    size_t count = 0;
    for (size_t i = 0; i < n; count++) {
        size_t step = utf8_seq_len((unsigned char)s[i]);
        i += (i + step <= n) ? step : n - i;
    }
    return count;
}

static size_t utf8_byte_offset(const char *s, size_t n, size_t idx)
{
    size_t i = 0;
    for (size_t k = 0; k < idx && i < n; k++) {
        size_t step = utf8_seq_len((unsigned char)s[i]);
        i += (i + step <= n) ? step : n - i;
    }
    return i;
}

double lume_bi_len_chars(const char *s)
{
    if (!s) return 0.0;
    return (double)utf8_char_count(s, lume_str_len(s));
}

char *lume_bi_substr_chars(const char *s, int64_t start, int64_t len)
{
    if (!s) return dup_str("");
    size_t n = lume_str_len(s);
    int64_t total = (int64_t)utf8_char_count(s, n);
    if (start < 0) start = total + start;
    if (start < 0) start = 0;
    if (start > total) start = total;
    if (len < 0 || start + len > total) len = total - start;
    size_t b0 = utf8_byte_offset(s, n, (size_t)start);
    size_t b1 = utf8_byte_offset(s, n, (size_t)(start + len));
    return lume_alloc_str(s + b0, b1 - b0);
}

/* fmt_cents(cents, decimals): integer cents -> fixed-decimal string
 * (lume-core TODO P20-1, 2026-12-05, oscar-paypal-lume feedback). All
 * digit work stays in the i64/unsigned domain — sign, zero-pad, split —
 * so no float value ever enters the money path (printf %.2f of
 * LLONG_MAX/100.0 drifts 2 cents). LLONG_MIN's magnitude is taken in the
 * unsigned domain (naive -(INT64_MIN) is UB). Kept byte-for-byte in step
 * with the interpreter's native_fmt_cents (builtins_str.c) — rt.c is a
 * self-contained TU, so the small core is duplicated per the multipart
 * precedent; tests/native-consistency.lume diffs all three backends on
 * the same fixture. Semantics pre-validated by scratch/fmt_cents_proto.c
 * (17/17 edge cases, incl. LLONG_MAX/MIN and decimals bounds). */
char *lume_bi_fmt_cents(int64_t cents, int64_t decimals)
{
    if (decimals < 0 || decimals > 6) {
        lume_error_set("fmt_cents(): decimals must be 0..6");
        return dup_str("");
    }
    uint64_t mag = (cents < 0) ? (uint64_t)(-(cents + 1)) + 1
                               : (uint64_t)cents;
    int neg = cents < 0;
    char digits[24];
    int n = 0;
    if (mag == 0) digits[n++] = '0';
    while (mag > 0) { digits[n++] = (char)('0' + (int)(mag % 10)); mag /= 10; }
    int total = n;
    if (decimals > 0 && total <= decimals) total = decimals + 1;
    char buf[40];
    int o = 0, emitted = 0;
    if (neg) buf[o++] = '-';
    for (int i = total - 1; i >= 0; i--) {
        if (decimals > 0 && emitted == total - decimals) buf[o++] = '.';
        buf[o++] = (i < n) ? digits[i] : '0';
        emitted++;
    }
    return lume_alloc_str(buf, (size_t)o);
}

/* ================= multipart(body, content_type) — RFC 7578 =================
 * This parser block is kept byte-for-byte in step across three build sites:
 *   lume-core/src/builtins.c   (interpreter)
 *   lume-core/src/rt.c         (both native emitters)
 *   lume/lang/builtins.c       (host mirror)
 * rt.c is a self-contained TU compiled on its own by backend.c, so a shared
 * header would have to ship with every packed build; duplicating this small
 * parser follows the native_str_match / lume_bi_str_match precedent instead.
 * The multipart legs of tests/native_backends.sh diff all three backends on
 * the same fixture, so a copy that drifts turns make test red.
 *
 * Input is (buf, len), not a C string: both the interpreter and the P13
 * native ABI carry an explicit byte length, so a part body containing NUL
 * survives on every backend.
 */

#define MP_MAX_PARTS     4096
#define MP_BOUNDARY_MAX  200
#define MP_FIELD_MAX     1024

typedef struct { const char *p; size_t n; } MPSlice;
typedef struct {
    MPSlice name, filename, type, body;
} MPPart;

static int mp_space(int c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int mp_ieq(const char *a, size_t an, const char *b)
{
    size_t i, bn = strlen(b);
    if (an != bn) return 0;
    for (i = 0; i < an; i++) {
        int x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return 1;
}

static MPSlice mp_trim(MPSlice s)
{
    while (s.n && mp_space((unsigned char)s.p[0])) { s.p++; s.n--; }
    while (s.n && mp_space((unsigned char)s.p[s.n - 1])) s.n--;
    return s;
}

/* Copy a header slice into dst, folding the backslash escapes RFC 7578
 * permits inside quoted parameters. Header values are text, so the result
 * is a NUL-terminated C string. */
static size_t mp_copy(MPSlice s, char *dst, size_t cap)
{
    size_t k = 0, w = 0;
    while (k < s.n && w + 1 < cap) {
        if (s.p[k] == '\\' && k + 1 < s.n) k++;
        dst[w++] = s.p[k++];
    }
    dst[w] = '\0';
    return w;
}

/* memmem() is a GNU extension; MinGW/apple libc do not agree on it. */
static const char *mp_memmem(const char *h, size_t n, const char *nd, size_t m)
{
    const char *end, *p;
    if (!m || n < m) return NULL;
    end = h + n - m;
    p = h;
    while (p <= end) {
        p = (const char *)memchr(p, nd[0], (size_t)(end - p) + 1);
        if (!p) return NULL;
        if (memcmp(p, nd, m) == 0) return p;
        p++;
    }
    return NULL;
}

/* Slice of the line at *pos without its EOL, then advance past the EOL.
 * Accepts CRLF (RFC 2046) and bare LF (some clients). */
static int mp_line(const char *buf, size_t len, size_t *pos, MPSlice *out)
{
    size_t s, e;
    if (*pos >= len) return 0;
    s = *pos;
    e = s;
    while (e < len && buf[e] != '\n') e++;
    out->p = buf + s;
    out->n = e - s;
    if (out->n && buf[e - 1] == '\r') out->n--;
    *pos = (e < len) ? e + 1 : e;
    return 1;
}

/* Next occurrence of "--boundary" that starts a line, at or after `from`. */
static const char *mp_next_delim(const char *buf, size_t len,
                                 const char *mark, size_t marklen, size_t from)
{
    size_t i = from;
    while (i + marklen <= len) {
        const char *p = mp_memmem(buf + i, len - i, mark, marklen);
        size_t off;
        if (!p) return NULL;
        off = (size_t)(p - buf);
        if (off == 0 || buf[off - 1] == '\n') return p;
        i = off + 1;
    }
    return NULL;
}

/* Pull `boundary=` out of a Content-Type header. Quoted values and
 * whitespace around the token are accepted (browsers emit both). */
static int mp_boundary(MPSlice ct, char *out, size_t cap, const char **err)
{
    size_t semi = 0;
    MPSlice main;
    main.p = ct.p;
    main.n = 0;
    while (semi < ct.n && ct.p[semi] != ';') semi++;
    main.n = semi;
    main = mp_trim(main);
    if (!mp_ieq(main.p, main.n, "multipart/form-data")) {
        *err = "multipart(): content_type is not multipart/form-data";
        return 0;
    }
    while (semi < ct.n) {
        size_t ks, ke, i = semi + 1;        /* step over ';' */
        MPSlice v;
        int quoted;
        while (i < ct.n && mp_space((unsigned char)ct.p[i])) i++;
        ks = i;
        while (i < ct.n && ct.p[i] != '=' && ct.p[i] != ';') i++;
        ke = i;
        while (ke > ks && mp_space((unsigned char)ct.p[ke - 1])) ke--;
        if (i >= ct.n || ct.p[i] != '=') {
            while (i < ct.n && ct.p[i] != ';') i++;
            semi = i;
            continue;
        }
        i++;
        while (i < ct.n && mp_space((unsigned char)ct.p[i])) i++;
        v.p = ct.p + i;
        v.n = 0;
        quoted = (i < ct.n && ct.p[i] == '"');
        if (quoted) {
            i++;
            v.p = ct.p + i;
            while (i < ct.n && ct.p[i] != '"') {
                if (ct.p[i] == '\\' && i + 1 < ct.n) i++;
                i++;
            }
            v.n = (size_t)(ct.p + i - v.p);
            if (i < ct.n) i++;
        } else {
            while (i < ct.n && ct.p[i] != ';') i++;
            v.n = (size_t)(ct.p + i - v.p);
            v = mp_trim(v);
        }
        if (mp_ieq(ct.p + ks, ke - ks, "boundary")) {
            size_t w = mp_copy(v, out, cap);
            if (!w) { *err = "multipart(): empty boundary"; return 0; }
            if (w > MP_BOUNDARY_MAX) {
                *err = "multipart(): boundary too long";
                return 0;
            }
            return 1;
        }
        while (i < ct.n && ct.p[i] != ';') i++;
        semi = i;
    }
    *err = "multipart(): missing boundary in content_type";
    return 0;
}

/* Read a `name="..."` / `filename="..."` parameter from a
 * Content-Disposition header value. The returned slice still points into
 * the body and may carry backslash escapes; mp_copy() folds them. */
static MPSlice mp_param(MPSlice hv, const char *key)
{
    size_t i = 0;
    MPSlice empty;
    empty.p = NULL;
    empty.n = 0;
    while (i < hv.n && hv.p[i] != ';') i++;   /* disposition type token */
    while (i < hv.n) {
        size_t ks, ke;
        MPSlice v;
        int quoted;
        i++;                                   /* step over ';' */
        while (i < hv.n && mp_space((unsigned char)hv.p[i])) i++;
        ks = i;
        while (i < hv.n && hv.p[i] != '=' && hv.p[i] != ';') i++;
        ke = i;
        while (ke > ks && mp_space((unsigned char)hv.p[ke - 1])) ke--;
        if (i >= hv.n || hv.p[i] != '=') {
            while (i < hv.n && hv.p[i] != ';') i++;
            continue;
        }
        i++;
        while (i < hv.n && mp_space((unsigned char)hv.p[i])) i++;
        v.p = hv.p + i;
        v.n = 0;
        quoted = (i < hv.n && hv.p[i] == '"');
        if (quoted) {
            i++;
            v.p = hv.p + i;
            while (i < hv.n && hv.p[i] != '"') {
                if (hv.p[i] == '\\' && i + 1 < hv.n) i++;
                i++;
            }
            v.n = (size_t)(hv.p + i - v.p);
            if (i < hv.n) i++;
        } else {
            while (i < hv.n && hv.p[i] != ';') i++;
            v.n = (size_t)(hv.p + i - v.p);
            v = mp_trim(v);
        }
        if (mp_ieq(hv.p + ks, ke - ks, key)) return v;
        while (i < hv.n && hv.p[i] != ';') i++;
    }
    return empty;
}

/* Returns a malloc'd array of part descriptors (slices into buf); the
 * caller frees it. NULL + *err means malformed input. Header parsing adds
 * no allocations, so an error never leaves half-built VM containers. */
static MPPart *mp_parse(const char *buf, size_t len, MPSlice ct,
                        size_t *count, const char **err)
{
    char bnd[MP_BOUNDARY_MAX + 2];
    char mark[MP_BOUNDARY_MAX + 4];
    size_t marklen, pos, used = 0, cap = 8;
    MPPart *parts;
    const char *d;

    *count = 0;
    *err = NULL;
    if (!mp_boundary(ct, bnd, sizeof bnd, err)) return NULL;
    mark[0] = '-';
    mark[1] = '-';
    marklen = strlen(bnd);
    memcpy(mark + 2, bnd, marklen);
    marklen += 2;

    parts = (MPPart *)malloc(sizeof(MPPart) * cap);
    if (!parts) { *err = "multipart(): out of memory"; return NULL; }
    if (!len) return parts;                 /* empty body -> empty list */

    d = mp_next_delim(buf, len, mark, marklen, 0);
    if (!d) { *err = "multipart(): no boundary delimiter in body"; goto fail; }
    pos = (size_t)(d - buf);               /* the first delimiter line */

    for (;;) {
        MPSlice line;
        MPPart part;
        size_t body_start, body_end;
        const char *next;
        int closing, saw_blank = 0;

        if (!mp_line(buf, len, &pos, &line)) {
            *err = "multipart(): truncated boundary";
            goto fail;
        }
        if (line.n < marklen || memcmp(line.p, mark, marklen) != 0) {
            *err = "multipart(): malformed boundary line";
            goto fail;
        }
        closing = (line.n >= marklen + 2 &&
                   line.p[marklen] == '-' && line.p[marklen + 1] == '-');
        if (closing) break;
        {
            size_t k = marklen;
            while (k < line.n && mp_space((unsigned char)line.p[k])) k++;
            if (k != line.n) {
                *err = "multipart(): malformed boundary line";
                goto fail;
            }
        }

        memset(&part, 0, sizeof part);
        while (mp_line(buf, len, &pos, &line)) {
            size_t colon;
            MPSlice hn, hv;
            if (!line.n) { saw_blank = 1; break; }
            colon = 0;
            while (colon < line.n && line.p[colon] != ':') colon++;
            if (colon == line.n) continue;  /* ignore a header without ':' */
            hn.p = line.p;
            hn.n = colon;
            hv.p = line.p + colon + 1;
            hv.n = line.n - colon - 1;
            hv = mp_trim(hv);
            if (mp_ieq(hn.p, hn.n, "content-disposition")) {
                MPSlice nm = mp_param(hv, "name");
                MPSlice fn = mp_param(hv, "filename");
                if (nm.p) part.name = nm;
                if (fn.p) part.filename = fn;
            } else if (mp_ieq(hn.p, hn.n, "content-type")) {
                part.type = hv;
            }
        }
        if (!saw_blank) {
            *err = "multipart(): unterminated part headers";
            goto fail;
        }

        body_start = pos;
        next = mp_next_delim(buf, len, mark, marklen, body_start);
        if (!next) { *err = "multipart(): missing closing boundary"; goto fail; }
        body_end = (size_t)(next - buf);
        /* The CRLF just before the delimiter belongs to the delimiter, not
         * to the part body (RFC 2046 §5.1.1). Guard the empty-body case:
         * then `next == body_start` and the preceding LF is the blank
         * header line, which must not be subtracted. */
        if (body_end > body_start) {
            if (body_end >= body_start + 2 &&
                buf[body_end - 2] == '\r' && buf[body_end - 1] == '\n')
                body_end -= 2;
            else if (buf[body_end - 1] == '\n')
                body_end -= 1;
        }
        part.body.p = buf + body_start;
        part.body.n = body_end - body_start;

        if (used == cap) {
            MPPart *np;
            if (cap >= MP_MAX_PARTS) {
                *err = "multipart(): too many parts";
                goto fail;
            }
            cap = cap * 2 > MP_MAX_PARTS ? MP_MAX_PARTS : cap * 2;
            np = (MPPart *)realloc(parts, sizeof(MPPart) * cap);
            if (!np) { *err = "multipart(): out of memory"; goto fail; }
            parts = np;
        }
        parts[used++] = part;
        pos = (size_t)(next - buf);        /* consume that delimiter line next */
    }
    *count = used;
    return parts;
fail:
    free(parts);
    return NULL;
}

/* multipart(body, content_type) -> list of {name, filename, type, body}.
 * Native mirror of native_multipart (builtins.c). P13 strings carry their
 * byte length, so the native parser owns the full body including NULs. */
LumeList *lume_bi_multipart(const char *body, const char *content_type)
{
    LumeList *out = lume_list_new();
    MPPart *parts;
    MPSlice cts;
    size_t n = 0, i;
    const char *err = NULL;
    if (!out) return NULL;
    if (!body) body = "";
    if (!content_type) content_type = "";
    cts.p = content_type;
    cts.n = (size_t)lume_str_len(content_type);
    parts = mp_parse(body, (size_t)lume_str_len(body), cts, &n, &err);
    if (!parts) {
        lume_error_set(err ? err : "multipart(): parse failed");
        return out;
    }
    for (i = 0; i < n; i++) {
        char name[MP_FIELD_MAX], filename[MP_FIELD_MAX], type[MP_FIELD_MAX];
        char *b;
        LumeMap *m = lume_map_new();
        if (!m) break;
        mp_copy(parts[i].name, name, sizeof name);
        mp_copy(parts[i].filename, filename, sizeof filename);
        mp_copy(parts[i].type, type, sizeof type);
        lume_map_put_s(m, "name", dup_str(name));
        /* "" (not a null OBJ slot) for absent optional headers — see the
         * interpreter's native_multipart for the parity reason. */
        lume_map_put_s(m, "filename", dup_str(filename));
        lume_map_put_s(m, "type", dup_str(type));
        b = lume_alloc_str(parts[i].body.p, parts[i].body.n);
        lume_map_put_s(m, "body", b ? b : dup_str(""));
        lume_list_push_obj(out, m);
    }
    free(parts);
    return out;
}

/* str_match(pattern, text) / regex(pattern, text): POSIX ERE findall.
 * Each hit becomes {text, index, groups} — groups is the list of
 * capture groups 1..9, cut at the first unmatched one, exactly like the
 * interpreter's native_str_match (builtins.c). A zero-width match ends
 * the scan; an invalid pattern goes through the error channel so
 * try(str_match, ...) reports it like the interpreter's VM error.
 * P13 strings carry lengths, and regex_nul.h keeps embedded NULs from
 * truncating regcomp/regexec input. */
LumeList *lume_bi_str_match(const char *pat, const char *txt)
{
    LumeList *out = lume_list_new();
    if (!out) return NULL;
    size_t patlen = (size_t)lume_str_len(pat);
    size_t txtlen = (size_t)lume_str_len(txt);

    LumeRegexInput ri;
    if (lume_regex_prepare(pat, patlen, txt, txtlen, &ri) < 0) {
        lume_error_set("str_match(): no spare byte for NUL-safe regex");
        return out;
    }
    regex_t re;
    if (regcomp(&re, ri.pat, REG_EXTENDED) != 0) {
        lume_error_set("str_match(): invalid regex pattern");
        lume_regex_release(&ri);
        return out;
    }
    const char *p = ri.txt;
    regmatch_t m[10];               /* m[0] = whole match, m[1..9] = groups */
    while (regexec(&re, p, 10, m, 0) == 0) {
        int so = m[0].rm_so, eo = m[0].rm_eo;
        if (eo <= so) break;        /* zero-width match: stop, like the interpreter */
        size_t start = (size_t)(p - ri.txt) + (size_t)so;
        size_t mlen = (size_t)eo - (size_t)so;
        LumeMap *mo = lume_map_new();
        char *text = lume_alloc_str(ri.txt + start, mlen);
        lume_regex_restore(text, mlen, ri.spare);
        if (!mo || !text) { if (mo) free(mo); break; }
        lume_map_put_s(mo, "text", text);
        lume_map_put_i(mo, "index", (int64_t)start);
        LumeList *gs = lume_list_new();
        for (int gi = 1; gi < 10; gi++) {
            if (m[gi].rm_so == -1) break;
            int gso = m[gi].rm_so, geo = m[gi].rm_eo;
            size_t glen = (size_t)geo - (size_t)gso;
            char *g = lume_alloc_str(p + gso, glen);
            lume_regex_restore(g, glen, ri.spare);
            if (!g) break;
            lume_list_push_s(gs, g);
        }
        lume_map_put_obj(mo, "groups", gs);
        lume_list_push_obj(out, mo);
        p += eo;
        if ((size_t)(p - ri.txt) >= txtlen) break;
    }
    regfree(&re);
    lume_regex_release(&ri);
    return out;
}

double lume_bi_exp(double x) { return exp(x); }

/* log(x) / ln(x): the interpreter refuses a non-positive argument with
 * a VM error, so the native flavour goes through the error channel —
 * inside try() it fills { err: ... }, outside it prints and exits. */
double lume_bi_log(double x)
{
    if (x <= 0.0) {
        lume_error_set("log(): argument must be positive");
        return 0.0;
    }
    return log(x);
}

/* int("42") / float("1.5"): the interpreter's direct (non-accessor) cast
 * path is atoll/atof — a leading number parses, anything else reads as
 * 0 ("12x" -> 12, "abc" -> 0, "  7 " -> 7). The accessor path
 * int(m, "k", d) is stricter (whole-string parse, else the default) and
 * stays on the get() desugar, where the default is applied by
 * lume_map_get_* instead. */
int64_t lume_bi_parse_i64(const char *s)
{
    return s ? (int64_t)strtoll(s, NULL, 10) : 0;
}

double lume_bi_parse_double(const char *s)
{
    return s ? strtod(s, NULL) : 0.0;
}

/* bool(x) — value_truthy per static type, so the emitters pick the
 * flavour from the operand's type the way len() does. The slot flavour
 * dispatches on the runtime tag for an `any` (json()) value. */
int64_t lume_bi_bool_s(const char *s) { return s && lume_str_len(s) > 0; }
int64_t lume_bi_bool_i(int64_t v) { return v != 0; }
int64_t lume_bi_bool_f(double v) { return v != 0.0; }
int64_t lume_bi_bool_obj(const void *p)
{
    if (!p) return 0;
    return ((const LumeList *)p)->len > 0;
}
int64_t lume_bi_bool_slot(const LumeSlot *s)
{
    if (!s) return 0;
    switch (s->tag) {
    case LUME_SLOT_STR:   return s->str && *s->str;
    case LUME_SLOT_BOOL:  return s->num != 0;
    case LUME_SLOT_OBJ:   return lume_bi_bool_obj((const void *)(intptr_t)s->num);
    case LUME_SLOT_FLOAT: {
        double d = 0;
        memcpy(&d, &s->num, sizeof d);
        return d != 0.0;
    }
    case LUME_SLOT_INT:
    default:              return s->num != 0;
    }
}

/* The string tools take a `string` in the source, but an `any` argument
 * is legal there (the interpreter's native_upper accepts a dynamic
 * string value — `upper(get(j, "k"))` works), and an any is either a
 * boxed LumeSlot* or the raw char* an index read hands back. This is the
 * one place that knows the difference: a string slot (or a raw pointer,
 * which can only be a string) passes through, and anything else — a
 * number, a container, a null — goes through the error channel with the
 * interpreter's wording, so `upper(5)` fails the same way on both paths
 * instead of silently reading slot bytes as text. */
const char *lume_bi_str_unwrap(const void *v)
{
    if (!v) {
        lume_error_set("expected string argument");
        return "";
    }
    if (ptr_is_slot(v)) {
        const LumeSlot *s = (const LumeSlot *)v;
        if (s->tag == LUME_SLOT_STR) return s->str ? s->str : "";
        lume_error_set("expected string argument");
        return "";
    }
    return (const char *)v;
}

/* ------------------------------------------------------------------ *
 * Field/element access on a tagged-any slot (the json()/for-in value).
 * An any value is a boxed LumeSlot*, so get(j, k, d) on one has to
 * unpack the slot before the map lookup — a non-map slot reads the
 * default, matching get()'s absent-key semantics. Codegen picks the
 * flavour from the default's static type, exactly like lume_map_get_*.
 * ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ *
 * 15.1 url_encode / hex_decode / strftime — the three string helpers the
 * interpreter has carried since 2026-11-28 (hex_decode, SigV4 key
 * derivation) and 2026-12-12 (url_encode, sitemap/canonical normalisation),
 * plus strftime, which SPEC §6.1 documents as a plain builtin with no
 * interpreter-only caveat. Both native backends refused all three with
 * "call to unknown function", so a script that percent-encoded a Chinese
 * slug or turned an HMAC hex digest back into raw key bytes ran interpreted
 * and would not compile. The semantics below are the interpreter's, byte
 * for byte (builtins_str.c native_url_encode, builtins_crypt.c
 * native_hex_decode, builtins_fs.c native_strftime).
 * ------------------------------------------------------------------ */

/* Unreserved (RFC 3986 §2.3) plus the URL structural/sub-delimiter set the
 * interpreter passes through unchanged: those are legal delimiters, and
 * percent-encoding them only hurts readability. */
static int rt_url_safe(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') ||
           c == '-' || c == '.' || c == '_' || c == '~' ||
           c == '/' || c == ':' || c == '?' || c == '#' || c == '@' ||
           c == '!' || c == '$' || c == '&' || c == '\'' || c == '(' ||
           c == ')' || c == '*' || c == '+' || c == ',' || c == ';' ||
           c == '=';
}

char *lume_bi_url_encode(const char *s)
{
    if (!s) {
        lume_error_set("url_encode(): expects 1 argument (string)");
        return dup_str("");
    }
    static const char *hex = "0123456789ABCDEF";
    size_t n = (size_t)lume_str_len(s);
    size_t cap = n * 3 + 1;
    char *buf = (char *)malloc(cap);
    if (!buf) {
        lume_error_set("url_encode(): out of memory");
        return dup_str("");
    }
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (o + 3 > LUME_STR_CAP) {
            free(buf);
            lume_error_set("url_encode() result too large");
            return dup_str("");
        }
        if (rt_url_safe(c)) {
            buf[o++] = (char)c;
        } else {
            buf[o++] = '%';
            buf[o++] = hex[c >> 4];
            buf[o++] = hex[c & 0x0F];
        }
    }
    char *r = lume_alloc_str(buf, o);   /* binary-safe: o has no NUL by construction */
    free(buf);
    if (!r) {
        lume_error_set("url_encode(): out of memory");
        return dup_str("");
    }
    return r;
}

/* One hex digit's value, or -1. hex_decode's length check happens first, so
 * this only ever decides "valid digit or not". */
static int rt_hex_val(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* hex_decode(s) -> raw bytes. A compiled program needs this to close the
 * SigV4 chain: hmac_sha256 answers hex, and the next round's key is those
 * raw bytes. Odd length or a non-hex digit is an error, exactly as the
 * interpreter reports it. */
char *lume_bi_hex_decode(const char *s)
{
    if (!s) {
        lume_error_set("hex_decode(): expects 1 argument (hex string)");
        return dup_str("");
    }
    size_t n = (size_t)lume_str_len(s);
    if (n % 2 != 0) {
        lume_error_set("hex_decode(): odd-length hex string");
        return dup_str("");
    }
    size_t bytes = n / 2;
    char *r = lume_alloc_str(NULL, bytes);
    if (!r) {
        lume_error_set("hex_decode(): out of memory");
        return dup_str("");
    }
    for (size_t i = 0; i < bytes; i++) {
        int hi = rt_hex_val((unsigned char)s[i * 2]);
        int lo = rt_hex_val((unsigned char)s[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            lume_str_free(r);
            lume_error_set("hex_decode(): invalid hex string");
            return dup_str("");
        }
        r[i] = (char)((hi << 4) | lo);
    }
    return r;
}

/* strftime(fmt, unix_seconds) -> the local-time formatting of that instant.
 * The interpreter's 160-byte buffer is kept: a format that overflows it
 * answers "" there, so it answers "" here too rather than a partial string.
 * NOTE the argument order is (format, timestamp) — SPEC §6.1 warns about it. */
char *lume_bi_strftime(const char *fmt, int64_t ts)
{
    if (!fmt) {
        lume_error_set("strftime() needs a format and a unix timestamp");
        return dup_str("");
    }
    time_t t = (time_t)ts;
    struct tm tm;
#ifdef _WIN32
    if (localtime_s(&tm, &t) != 0) return dup_str("");
#else
    if (!localtime_r(&t, &tm)) return dup_str("");
#endif
    if (fmt[0] == '\0') return dup_str("");
    /* 与解释器 native_strftime 同一策略：按需扩容；4 KiB 仍放不下就当作该平台
     * 不支持这个格式（MSVCRT 没有 POSIX 扩展 %s）返回空串。旧的固定 char[160]
     * 会把 200 字节模板静默变成空串 —— a3939af 只改了解释器侧，编译后端因此与
     * 解释器不一致。 */
    size_t cap = 256;
    char *buf = NULL;
    for (;;) {
        buf = (char *)malloc(cap);
        if (!buf) return dup_str("");
        if (strftime(buf, cap, fmt, &tm) > 0) break;
        free(buf);
        buf = NULL;
        if (cap >= 4096) return dup_str("");
        cap *= 2;
    }
    {
        char *res = dup_str(buf);
        free(buf);
        return res;
    }
}

/* ------------------------------------------------------------------ *
 * 15.2 files(dir[, recurse]) — sorted directory listing
 *
 * The interpreter has had files() since the catalog work (builtins_fs.c
 * native_files), and SPEC §6.2 documents it as a plain builtin with no
 * interpreter-only caveat. Both native backends nevertheless refused it with
 * "call to unknown function 'files'", so a compiled skill/catalog walker
 * could not list a directory at all — the sweep over examples/ and tests/
 * caught it on tests/test-fs-root.lume.
 *
 * Same contract as the interpreter, byte for byte: names sorted by strcmp,
 * directories carry a trailing "/", dot entries skipped, and a missing or
 * unreadable directory answers an empty list (a discovery page must degrade,
 * not fail). files(dir, 1) walks depth-first and answers paths relative to
 * dir ("sub/a.txt", "sub/dir/"), capped at 64 levels and 1024 entries per
 * directory so a hostile tree cannot blow the stack or the list.
 *
 * Deliberately absent: the interpreter's LUME_FS_ROOT allowlist (it lives on
 * the VM; a compiled binary has none — the same trade-off lume_bi_read_file
 * and lume_bi_unlink already make). Entries are allocated with lume_alloc_str
 * because lume_list_push_s stores the pointer as-is and print()/str() read the
 * length out of that header.
 * ------------------------------------------------------------------ */

static int rt_files_cmp(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void rt_files_walk(LumeList *list, const char *dir, const char *prefix,
                          int depth, int recurse)
{
    DIR *d = opendir(dir);
    if (!d) return;
    char *names[1024];
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && n < 1024) {
        size_t len;
        if (e->d_name[0] == '.') continue;
        len = strlen(e->d_name);
        names[n] = (char *)malloc(len + 1);
        if (!names[n]) break;
        memcpy(names[n], e->d_name, len + 1);
        n++;
    }
    closedir(d);
    qsort(names, (size_t)n, sizeof names[0], rt_files_cmp);
    for (int i = 0; i < n; i++) {
        char full[4096];
        size_t pl = strlen(prefix), nl = strlen(names[i]);
        int is_dir = 0;
        struct stat st;
        if (snprintf(full, sizeof full, "%s/%s", dir, names[i]) <
            (int)sizeof full)
            is_dir = stat(full, &st) == 0 && S_ISDIR(st.st_mode);
        char *entry = (char *)malloc(pl + nl + 2);
        if (entry) {
            memcpy(entry, prefix, pl);
            memcpy(entry + pl, names[i], nl);
            if (is_dir) entry[pl + nl] = '/';
            entry[pl + nl + (is_dir ? 1 : 0)] = '\0';
            lume_list_push_s(list, lume_alloc_str(entry,
                                                 pl + nl + (is_dir ? 1u : 0u)));
            if (recurse && is_dir && depth < 64)
                rt_files_walk(list, full, entry, depth + 1, recurse);
            free(entry);
        }
        free(names[i]);
    }
}

void *lume_bi_files(const char *dir, long long recurse)
{
    LumeList *list = lume_list_new();
    if (!list || !dir) return list;
    rt_files_walk(list, dir, "", 0, recurse != 0);
    return list;
}

/* Length of a header-carrying lume string, exported because the emit sites
 * cannot call the static inline lume_str_len directly. files() is the one
 * builtin whose truthy argument is a string ("len > 0" in value_truthy). */
long long lume_bi_str_len(const char *s)
{
    return (long long)lume_str_len(s);
}
