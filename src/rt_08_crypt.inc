/* rt_08_crypt.inc — §17-18 password verification, hash/signature bridges
 *
 *  rt.c 的正文片段, 由 rt.c 按顺序 #include (单 TU: static 符号与
 *  include 顺序不变)。改这里等同于改 rt.c, build/rt.o 要重建 —— 见
 *  src/rt_parts.h 与 backend.c 的 backend_build_rt()。
 */

/* ============ 17. Password verification (P3, 2026-11-04) ============
 *
 * Native twins of src/builtins_crypt.c's crypt_verify() / const_time_eq().
 * The VM and this standalone runtime cannot share a symbol: backend.c
 * compiles rt.c alone and links it into generated binaries without a single
 * VM object. So the verdict logic below is a verbatim mirror of
 * builtins_crypt.c's crypt_verify_impl() / ct_eq_bytes() — keep both in
 * lockstep. tests/native-consistency.lume pins the agreement across the
 * interpreter and both IR emitters, which is exactly the guard this
 * duplication needs.
 *
 * HAVE_CRYPT is undefined in lume-core (the VM TU is built the same way), so
 * glibc's $5$/$6$ crypt(3) is not linked in and a strong hash fails closed
 * here too. bcrypt ($2*) is the documented core limitation: the host links
 * agent-httpd's bcrypt via sync-lang. The error channel differs
 * (lume_error_set here, vm_set_error there) but the verdict must not.
 *
 * NUL handling: the emitters pass the unescaped byte length of a string
 * literal as an extra i64 arg (>=0, embedded NUL counted); non-literals pass
 * -2 so these bridges consult the runtime registry first (cat/substr/
 * base64_decode results carry their length), then fall back to strlen() for
 * every other value — the native C-string contract, TODO.md P13 boundary.
 */
#ifdef HAVE_CRYPT
/* Standalone TU: no <crypt.h> dependency unless a build opts in, and such a
 * build must also add -lcrypt to the backend link (backend.c / backend_llvm.c)
 * and define HAVE_CRYPT for the VM TU. lume-core itself does neither. */
extern char *crypt(const char *key, const char *salt);
#endif

static int rt_ct_eq_bytes(const char *a, const char *b, size_t n)
{
    unsigned char acc = 0;
    for (size_t i = 0; i < n; i++)
        acc |= (unsigned char)(a[i] ^ b[i]);
    return acc == 0;
}

/* -1 = hash family this build cannot verify ($2*), 0 = reject, 1 = ok */
static int rt_crypt_verify_impl(const char *hash, const char *pw)
{
    size_t hl = strlen(hash);
    if (hl < 4) return 0;
    if (strncmp(hash, "$5$", 3) == 0 || strncmp(hash, "$6$", 3) == 0) {
#ifdef HAVE_CRYPT
        char *got = crypt(pw, hash);
        if (!got || strlen(got) != hl) return 0;
        return rt_ct_eq_bytes(got, hash, hl) ? 1 : 0;
#else
        (void)pw;
        return 0;
#endif
    }
    if (strncmp(hash, "$2a$", 4) == 0 || strncmp(hash, "$2b$", 4) == 0 ||
        strncmp(hash, "$2y$", 4) == 0)
        return -1;   /* core has no bcrypt: documented limitation, host covers */
    return 0;
}

int64_t lume_bi_crypt_verify(const char *hash, const char *pw)
{
    if (!hash || !pw) {
        lume_error_set("crypt_verify(): expects 2 arguments (hash, password)");
        return 0;
    }
    int r = rt_crypt_verify_impl(hash, pw);
    if (r < 0) {
        lume_error_set("crypt_verify(): bcrypt ($2*) support lives in the host "
                       "build (lume links agent-httpd's bcrypt)");
        return 0;
    }
    return r == 1 ? 1 : 0;
}

int64_t lume_bi_const_time_eq(const char *a, const char *b)
{
    if (!a || !b) {
        lume_error_set("const_time_eq(): expects 2 arguments (a, b)");
        return 0;
    }
    size_t na = (size_t)lume_str_len(a), nb = (size_t)lume_str_len(b);
    if (na != nb) return 0;
    return rt_ct_eq_bytes(a, b, na) ? 1 : 0;
}

/* ============ 18. Crypt hash/signature bridges (2026-11-30) ============
 *
 * Native twins of src/builtins_crypt.c's sha256 / hmac_sha256 / base64_* /
 * ed25519_* / crypt_sha512. The pure-C cores live in src/compat/{sha256,
 * sha512,ed25519} and are linked into generated binaries by backend.c (the
 * CRYPTO_OBJS set); this TU supplies only the plain-C ABI the emitters call.
 * As with crypt_verify above, the verdict/encoding logic must stay in sync
 * with builtins_crypt.c — tests/native-consistency.lume is the guard.
 *
 * Error contract: a wrong-typed argument is reported through lume_error_set
 * so try() captures it, and the bridge returns an empty/safe value rather
 * than NULL — the native error channel records a message but does NOT unwind
 * the caller, so a lambda like `let h = sha256(42); len(h)` must keep running
 * without dereferencing NULL. This mirrors the interpreter, where vm_set_error
 * aborts the op but try() turns it into { ok: null, err: msg }.
 *
 * NUL handling: every string carries its byte length in the P13 header, so
 * vectors like "a\0b" and chained results encode/decode byte-exactly.
 */
#include "compat/sha256/sha256.h"
#include "compat/ed25519/ed25519.h"

static void rt_hash_hex(const uint8_t d[32], char out[65])
{
    static const char hexd[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2]     = hexd[d[i] >> 4];
        out[i * 2 + 1] = hexd[d[i] & 0x0f];
    }
    out[64] = '\0';
}

/* Safe fallback for a wrong-typed argument: record the error and return a
 * heap empty string so a caller that keeps executing cannot crash. */
static char *rt_crypt_badarg(const char *msg)
{
    lume_error_set(msg);
    return dup_str("");
}

static int64_t rt_crypt_badarg_bool(const char *msg)
{
    lume_error_set(msg);
    return 0;
}

char *lume_bi_sha256(const char *s)
{
    if (!s) return rt_crypt_badarg("sha256(): expects 1 argument (string)");
    uint8_t d[32]; char hex[65];
    sha256((const uint8_t *)s, (size_t)lume_str_len(s), d);
    rt_hash_hex(d, hex);
    return dup_str(hex);
}

char *lume_bi_hmac_sha256(const char *key, const char *msg)
{
    if (!key || !msg)
        return rt_crypt_badarg("hmac_sha256(): expects 2 arguments (key, message)");
    uint8_t d[32]; char hex[65];
    hmac_sha256((const uint8_t *)key, (size_t)lume_str_len(key),
                (const uint8_t *)msg, (size_t)lume_str_len(msg), d);
    rt_hash_hex(d, hex);
    return dup_str(hex);
}

static const char rt_b64_enc[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int rt_b64_index(char c)
{
    if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
    if (c >= 'a' && c <= 'z') return (int)(c - 'a' + 26);
    if (c >= '0' && c <= '9') return (int)(c - '0' + 52);
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

char *lume_bi_base64_encode(const char *s)
{
    if (!s) return rt_crypt_badarg("base64_encode(): expects 1 argument (string)");
    size_t n = (size_t)lume_str_len(s);
    if (n == 0) return dup_str("");
    size_t outlen = ((n + 2) / 3) * 4;
    char *buf = lume_alloc_str(NULL, outlen);
    if (!buf) return rt_crypt_badarg("base64_encode(): out of memory");
    size_t o = 0, i = 0;
    while (i < n) {
        unsigned int b0 = (unsigned char)s[i];
        unsigned int b1 = (i + 1 < n) ? (unsigned char)s[i + 1] : 0;
        unsigned int b2 = (i + 2 < n) ? (unsigned char)s[i + 2] : 0;
        unsigned int triple = (b0 << 16) | (b1 << 8) | b2;
        buf[o++] = rt_b64_enc[(triple >> 18) & 0x3f];
        buf[o++] = rt_b64_enc[(triple >> 12) & 0x3f];
        buf[o++] = (i + 1 < n) ? rt_b64_enc[(triple >> 6) & 0x3f] : '=';
        buf[o++] = (i + 2 < n) ? rt_b64_enc[triple & 0x3f] : '=';
        i += 3;
    }
    buf[o] = '\0';
    return buf;
}

char *lume_bi_base64_decode(const char *s)
{
    if (!s) return rt_crypt_badarg("base64_decode(): expects 1 argument (string)");
    size_t n = (size_t)lume_str_len(s);
    if (n == 0) return dup_str("");
    if (n % 4 != 0)
        return rt_crypt_badarg("base64_decode(): length must be a multiple of 4");
    size_t outcap = (n / 4) * 3;
    char *buf = lume_alloc_str(NULL, outcap);
    if (!buf) return rt_crypt_badarg("base64_decode(): out of memory");
    size_t o = 0;
    for (size_t g = 0; g < n; g += 4) {
        int v[4]; int pad = 0, pad_seen = 0;
        for (int k = 0; k < 4; k++) {
            char c = s[g + k];
            if (c == '=') { pad++; pad_seen = 1; v[k] = 0; }
            else {
                if (pad_seen) { lume_str_free(buf);
                    return rt_crypt_badarg("base64_decode(): misplaced padding"); }
                int idx = rt_b64_index(c);
                if (idx < 0) { lume_str_free(buf);
                    return rt_crypt_badarg("base64_decode(): invalid character"); }
                v[k] = idx;
            }
        }
        if (pad > 2) { lume_str_free(buf);
            return rt_crypt_badarg("base64_decode(): misplaced padding"); }
        unsigned int triple = ((unsigned)v[0] << 18) | ((unsigned)v[1] << 12)
                            | ((unsigned)v[2] << 6) | (unsigned)v[3];
        buf[o++] = (char)((triple >> 16) & 0xff);
        if (pad < 2) buf[o++] = (char)((triple >> 8) & 0xff);
        if (pad < 1) buf[o++] = (char)(triple & 0xff);
    }
    buf[o] = '\0';
    lume_str_set_len(buf, o);        /* padding makes o < outcap */
    return buf;
}

char *lume_bi_ed25519_pubkey(const char *sk_hex)
{
    if (!sk_hex)
        return rt_crypt_badarg("ed25519_pubkey(): expects 1 argument (string)");
    uint8_t sk[ED25519_SECRET_LEN], pk[ED25519_PUBLIC_LEN];
    if (ed25519_unhex(sk_hex, sk, ED25519_SECRET_LEN) != 0 ||
        ed25519_public_key(pk, sk) != 0)
        return rt_crypt_badarg("ed25519_pubkey(): invalid secret key");
    char *out = (char *)calloc(1, ED25519_PUBLIC_LEN * 2 + 1);
    if (!out) return rt_crypt_badarg("ed25519_pubkey(): out of memory");
    ed25519_hex(pk, ED25519_PUBLIC_LEN, out);
    return out;
}

char *lume_bi_ed25519_sign(const char *msg, const char *sk_hex)
{
    if (!msg || !sk_hex)
        return rt_crypt_badarg("ed25519_sign(): expects 2 arguments (message, secret key)");
    uint8_t sk[ED25519_SECRET_LEN], pk[ED25519_PUBLIC_LEN], sig[ED25519_SIGN_LEN];
    if (ed25519_unhex(sk_hex, sk, ED25519_SECRET_LEN) != 0 ||
        ed25519_public_key(pk, sk) != 0 ||
        ed25519_sign(sig, (const uint8_t *)msg, (size_t)lume_str_len(msg), pk, sk) != 0)
        return rt_crypt_badarg("ed25519_sign(): invalid key or signing failure");
    char *out = (char *)calloc(1, ED25519_SIGN_LEN * 2 + 1);
    if (!out) return rt_crypt_badarg("ed25519_sign(): out of memory");
    ed25519_hex(sig, ED25519_SIGN_LEN, out);
    return out;
}

int64_t lume_bi_ed25519_verify(const char *msg, const char *sig_hex,
                               const char *pk_hex)
{
    if (!msg || !sig_hex || !pk_hex)
        return rt_crypt_badarg_bool("ed25519_verify(): expects 3 arguments");
    uint8_t sig[ED25519_SIGN_LEN], pk[ED25519_PUBLIC_LEN];
    /* Malformed hex/signature must answer false, not error (test pins this). */
    if (ed25519_unhex(sig_hex, sig, ED25519_SIGN_LEN) != 0 ||
        ed25519_unhex(pk_hex, pk, ED25519_PUBLIC_LEN) != 0)
        return 0;
    return ed25519_verify(sig, (const uint8_t *)msg, (size_t)lume_str_len(msg), pk) == 1 ? 1 : 0;
}

/* CSPRNG for the keypair seed: mirrors builtins_crypt.c's read_urandom()
 * (Linux getrandom, macOS arc4random_buf, Windows lume_win32_random).
 * Returns 0 on success, -1 when no secure source is available. */
static int rt_crypt_random(uint8_t *dst, size_t n)
{
#if defined(_WIN32)
    extern int lume_win32_random(uint8_t *, size_t);
    return lume_win32_random(dst, n);
#elif defined(__APPLE__)
    arc4random_buf(dst, n);
    return 0;
#elif defined(__linux__)
    long r = syscall(SYS_getrandom, dst, n, 0);
    return (r == (long)n) ? 0 : -1;
#else
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) return -1;
    size_t got = fread(dst, 1, n, f);
    fclose(f);
    return (got == n) ? 0 : -1;
#endif
}

void *lume_bi_ed25519_keypair(void)
{
    uint8_t sk[ED25519_SECRET_LEN], pk[ED25519_PUBLIC_LEN];
    if (rt_crypt_random(sk, ED25519_SECRET_LEN) != 0) {
        lume_error_set("ed25519_keypair(): no secure random source available");
        return lume_map_new();
    }
    if (ed25519_public_key(pk, sk) != 0) {
        lume_error_set("ed25519_keypair(): failed");
        return lume_map_new();
    }
    char sk_hex[ED25519_SECRET_LEN * 2 + 1], pk_hex[ED25519_PUBLIC_LEN * 2 + 1];
    ed25519_hex(sk, ED25519_SECRET_LEN, sk_hex);
    ed25519_hex(pk, ED25519_PUBLIC_LEN, pk_hex);
    void *m = lume_map_new();
    lume_map_put_s(m, "sk", dup_str(sk_hex));
    lume_map_put_s(m, "pk", dup_str(pk_hex));
    return m;
}

/* crypt_sha512() is crypt(3)'s $6$ SHA-512-crypt, not the raw SHA-512 in
 * compat/. lume-core does not link crypt(3) (HAVE_CRYPT undefined), exactly
 * like the VM TU, so this reports the platform limitation through the error
 * channel. tests/test-crypt.lume treats "generated OR platform error" as PASS,
 * so the fail-closed verdict is the correct native behaviour here. */
char *lume_bi_crypt_sha512(const char *pw)
{
    (void)pw;
    lume_error_set("crypt_sha512(): SHA-512 crypt ($6$) is not available in this build");
    return dup_str("");
}
