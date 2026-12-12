/* ---------------- URL decoding / query params ---------------- */

static int hexv(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void urldecode(const char *src, char *dst, size_t cap)
{
    size_t o = 0;
    for (const char *p = src; *p && o + 1 < cap; p++) {
        if (*p == '+') {
            dst[o++] = ' ';
        } else if (*p == '%' && p[1] && p[2]) {
            int hi = hexv((unsigned char)p[1]);
            int lo = hexv((unsigned char)p[2]);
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

static char g_qpbuf[4096];
static char g_qpval[4096];

/* atoi for native handlers: parse an i8* as a base-10 integer. */
long long lume_srv_atoi(const char *s)
{
    if (!s) return 0;
    return (long long)strtoll(s, NULL, 10);
}

/* now(): epoch seconds, matching the interpreter's native_now (builtins.c).
 * The native backends emit this as an i64 — SPEC §6.2 spells now() as the
 * current time in seconds since the epoch, and abac's policy computes a
 * Beijing-hour gate from it. */
long long lume_bi_now(void)
{
    return (long long)time(NULL);
}

/* env(): host environment variable as a string; unset or credential-masked
 * names read as NULL. The masking promise mirrors the interpreter's
 * native_env (builtins_fs.c) so all three backends agree — kept in lockstep
 * with that file's keyword list. */
static int native_env_is_sensitive(const char *k) {
    static const char *const KW[] = {
        "API_KEY", "SECRET", "PASSWORD", "PASSWD", "TOKEN", "CREDENTIAL",
    };
    for (size_t i = 0; i < sizeof KW / sizeof KW[0]; i++) {
        size_t hn = strlen(k), nn = strlen(KW[i]);
        if (nn > hn) continue;
        for (size_t j = 0; j + nn <= hn; j++) {
            if (j > 0 && isalnum((unsigned char)k[j - 1])) continue;
            size_t m = 0;
            for (; m < nn; m++)
                if (tolower((unsigned char)k[j + m]) !=
                    tolower((unsigned char)KW[i][m]))
                    break;
            if (m == nn && (j + nn >= hn || !isalnum((unsigned char)k[j + nn])))
                return 1;
        }
    }
    return 0;
}

const char *lume_bi_env(const char *key)
{
    if (!key) return NULL;
    if (native_env_is_sensitive(key)) return NULL;
    return getenv(key);
}

