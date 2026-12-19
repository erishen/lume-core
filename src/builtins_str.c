/* 字符串内建——replace 等（2026-09-27 新增，builtins_str.c）。
 * 归属：字符串变换类函数后续都放这里（lower/upper/trim/split/join…）。 */

#include "builtins_internal.h"
#include <string.h>

/* arg_string_len: like arg_string but also yields the object's STORED byte
 * length. Interpreter strings carry explicit lengths (binary payloads contain
 * NULs), so string builtins must never fall back to strlen — that truncation
 * was exactly the class of bug nul-binary-safe.lume pins. */
static bool arg_string_len(VM *vm, Value v, const char **out, size_t *outlen) {
    if (!IS_OBJ(v) || AS_OBJ(v)->type != OBJ_STRING) {
        vm_set_error(vm, "expected string argument");
        return false;
    }
    Obj *o = AS_OBJ(v);
    *out = obj_string(o);
    *outlen = obj_string_len(o);
    return true;
}

/* NUL-safe substring search over explicit lengths (strstr would stop at the
 * first embedded NUL in either argument). */
static const char *str_memstr(const char *h, size_t n, const char *nd, size_t m)
{
    if (!m || n < m) return NULL;
    for (size_t i = 0; i + m <= n; i++)
        if (memcmp(h + i, nd, m) == 0) return h + i;
    return NULL;
}

/* replace(s, from, to)：字面量全局替换。
 * - from 为空 → 返回原串（不做字符间插入）
 * - 无匹配 → 返回原串
 * - 结果上限 16 MiB（与 read_file 一致）；UTF-8 按字节序列匹配，
 *   中文等非 ASCII 替换照常生效 */
void native_replace(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 3) { vm_set_error(vm, "replace() needs (s, from, to)"); return; }
    const char *s = NULL, *from = NULL, *to = NULL;
    size_t slen = 0, flen = 0, tlen = 0;
    if (!arg_string_len(vm, args[0], &s, &slen)) return;
    if (!arg_string_len(vm, args[1], &from, &flen)) return;
    if (!arg_string_len(vm, args[2], &to, &tlen)) return;
    if (flen == 0) { *out = make_string(vm, s, slen); return; }
    sbuf b = {0};
    const char *p = s, *end = s + slen;
    int matched = 0;
    while (p < end) {
        if ((size_t)(end - p) >= flen && memcmp(p, from, flen) == 0) {
            if (b.len + tlen > (16u << 20)) {
                free(b.p);
                vm_set_error(vm, "replace() result too large");
                *out = val_null();
                return;
            }
            sb_mem(&b, to, tlen);
            p += flen;
            matched = 1;
        } else {
            sb_chr(&b, *p);
            p++;
        }
    }
    if (!matched) { free(b.p); *out = make_string(vm, s, slen); return; }
    if (b.oom) { free(b.p); *out = val_null(); return; }
    if (!b.p) { *out = make_string(vm, "", 0); return; }
    *out = make_string(vm, b.p, b.len);
    free(b.p);
}

Value b_replace(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_replace); }

/* ---- string tools (2026-10-08, P4a: nsgm codegen needs) ----
 * upper/lower/capitalize/trim are ASCII-only (non-ASCII bytes pass through
 * unchanged, like replace()); split/substr are byte-based. */

/* upper(s) — ASCII uppercase. */
static void native_upper(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "upper() needs a string"); return; }
    const char *s = NULL;
    size_t n = 0;
    if (!arg_string_len(vm, args[0], &s, &n)) return;
    char *p = malloc(n + 1);
    if (!p) { vm_set_error(vm, "upper() out of memory"); *out = val_null(); return; }
    for (size_t i = 0; i < n; i++) p[i] = (s[i] >= 'a' && s[i] <= 'z') ? (char)(s[i] - 32) : s[i];
    /* make_string with the explicit length: make_string_cstr would strlen()
     * the result and truncate at the first embedded NUL. */
    *out = make_string(vm, p, n);
    free(p);
}

/* lower(s) — ASCII lowercase. */
static void native_lower(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "lower() needs a string"); return; }
    const char *s = NULL;
    size_t n = 0;
    if (!arg_string_len(vm, args[0], &s, &n)) return;
    char *p = malloc(n + 1);
    if (!p) { vm_set_error(vm, "lower() out of memory"); *out = val_null(); return; }
    for (size_t i = 0; i < n; i++) p[i] = (s[i] >= 'A' && s[i] <= 'Z') ? (char)(s[i] + 32) : s[i];
    *out = make_string(vm, p, n);
    free(p);
}

/* capitalize(s) — first ASCII char uppercased, rest unchanged. */
static void native_capitalize(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "capitalize() needs a string"); return; }
    const char *s = NULL;
    size_t n = 0;
    if (!arg_string_len(vm, args[0], &s, &n)) return;
    char *p = malloc(n + 1);
    if (!p) { vm_set_error(vm, "capitalize() out of memory"); *out = val_null(); return; }
    for (size_t i = 0; i < n; i++) p[i] = s[i];
    if (n > 0 && p[0] >= 'a' && p[0] <= 'z') p[0] = (char)(p[0] - 32);
    *out = make_string(vm, p, n);
    free(p);
}

/* trim(s) — strip ASCII whitespace from both ends. */
static void native_trim(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "trim() needs a string"); return; }
    const char *s = NULL;
    size_t n = 0;
    if (!arg_string_len(vm, args[0], &s, &n)) return;
    size_t start = 0;
    while (start < n && (s[start] == ' ' || s[start] == '\t' || s[start] == '\n' ||
                         s[start] == '\r' || s[start] == '\f' || s[start] == '\v'))
        start++;
    while (n > start && (s[n-1] == ' ' || s[n-1] == '\t' || s[n-1] == '\n' ||
                         s[n-1] == '\r' || s[n-1] == '\f' || s[n-1] == '\v'))
        n--;
    *out = make_string(vm, s + start, n - start);
}

/* contains(s, sub) — substring test (empty sub → true). */
static void native_contains(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 2) { vm_set_error(vm, "contains() needs (s, sub)"); return; }
    const char *s = NULL, *sub = NULL;
    size_t sn = 0, subn = 0;
    if (!arg_string_len(vm, args[0], &s, &sn)) return;
    if (!arg_string_len(vm, args[1], &sub, &subn)) return;
    *out = val_bool(subn == 0 || str_memstr(s, sn, sub, subn) != NULL);
}

/* split(s, sep) — byte-based split into a list. Empty sep yields [s]. */
static void native_split(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 2) { vm_set_error(vm, "split() needs (s, sep)"); return; }
    const char *s = NULL, *sep = NULL;
    size_t slen = 0, flen = 0;
    if (!arg_string_len(vm, args[0], &s, &slen)) return;
    if (!arg_string_len(vm, args[1], &sep, &flen)) return;
    Obj *list = AS_OBJ(make_list(vm));
    /* Root the list for the whole fill: every make_string below can cross
     * gc_threshold and collect, and an unrooted list was swept mid-loop
     * (list_push then read freed count/cap — heap-use-after-free, ASan-
     * confirmed via nsgm's template renderer on large CJK templates). */
    vm_push(vm, val_obj(list));
    if (flen == 0) {
        list_push(vm, list, make_string(vm, s, slen));
        vm_pop(vm);
        *out = val_obj(list);
        return;
    }
    const char *p = s, *end = s + slen;
    for (;;) {
        const char *hit = str_memstr(p, (size_t)(end - p), sep, flen);
        if (!hit) { list_push(vm, list, make_string(vm, p, (size_t)(end - p))); break; }
        list_push(vm, list, make_string(vm, p, (size_t)(hit - p)));
        p = hit + flen;
    }
    vm_pop(vm);
    *out = val_obj(list);
}

/* join(list, sep) — concatenate element strings with sep. Result capped at
 * 16 MiB like replace(). */
static void native_join(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 2) { vm_set_error(vm, "join() needs (list, sep)"); return; }
    if (!IS_OBJ(args[0]) || AS_OBJ(args[0])->type != OBJ_LIST) {
        vm_set_error(vm, "join() first argument must be a list");
        return;
    }
    const char *sep = NULL;
    size_t flen = 0;
    if (!arg_string_len(vm, args[1], &sep, &flen)) return;
    Obj *list = AS_OBJ(args[0]);
    sbuf b = {0};
    for (int i = 0; i < list->as.list.count; i++) {
        if (i && flen) sb_mem(&b, sep, flen);
        Value v = list->as.list.items[i];
        /* strings join verbatim; non-strings go through str_of_value */
        if (IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) {
            const char *ps = obj_string(AS_OBJ(v));
            size_t psn = obj_string_len(AS_OBJ(v));
            if (b.len + psn > (16u << 20)) {
                free(b.p);
                vm_set_error(vm, "join() result too large");
                *out = val_null();
                return;
            }
            sb_mem(&b, ps, psn);
        } else {
            Value sv;
            str_of_value(vm, v, &sv);
            if (IS_OBJ(sv) && AS_OBJ(sv)->type == OBJ_STRING) {
                const char *ps = obj_string(AS_OBJ(sv));
                size_t psn = obj_string_len(AS_OBJ(sv));
                if (b.len + psn > (16u << 20)) {
                    free(b.p);
                    vm_set_error(vm, "join() result too large");
                    *out = val_null();
                    return;
                }
                sb_mem(&b, ps, psn);
            }
        }
    }
    if (b.oom) { free(b.p); *out = val_null(); return; }
    if (!b.p) { *out = make_string(vm, "", 0); return; }
    *out = make_string(vm, b.p, b.len);
    free(b.p);
}

/* substr(s, start, len?) — byte-based substring. Negative start counts from
 * the end; len clamps to the string end. Length comes from the object's
 * stored byte length, NOT strlen: binary payloads (JPEG/VRM) contain NUL
 * bytes, and strlen would truncate every slice at the first one. */
static void native_substr(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 2) { vm_set_error(vm, "substr() needs (s, start)"); return; }
    if (!IS_OBJ(args[0]) || AS_OBJ(args[0])->type != OBJ_STRING) {
        vm_set_error(vm, "substr() needs a string");
        return;
    }
    Obj *so = AS_OBJ(args[0]);
    const char *s = obj_string(so);
    if (!IS_NUM(args[1])) { vm_set_error(vm, "substr() start must be a number"); return; }
    long n = (long)obj_string_len(so);
    long start = (long)AS_NUM(args[1]);
    if (start < 0) start = n + start;
    if (start < 0) start = 0;
    if (start > n) start = n;
    long len = n - start;
    if (argc >= 3) {
        if (!IS_NUM(args[2])) { vm_set_error(vm, "substr() len must be a number"); return; }
        len = (long)AS_NUM(args[2]);
        if (len < 0) len = 0;
        if (start + len > n) len = n - start;
    }
    *out = make_string(vm, s + start, (size_t)len);
}

Value b_upper(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_upper); }
Value b_lower(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_lower); }
Value b_capitalize(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_capitalize); }
Value b_trim(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_trim); }
Value b_contains(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_contains); }
Value b_split(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_split); }
Value b_join(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_join); }
Value b_substr(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_substr); }

/* ---- 码点视角（2026-12-19）：len_chars / substr_chars -------------------
 * len()/substr() 走字节：len("中文")=6，substr("中文",0,1) 会切出半个字符
 * （非法 UTF-8）。这两个内建按码点算，给“按字数”的界面文案用。
 * 非法 UTF-8 不报错：坏字节各自算一个字符，切片时不吞字节。 */
static size_t utf8_char_len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1; /* 孤立续字节/非法首字节：按 1 字节前进，绝不越界 */
}

static size_t utf8_count(const char *s, size_t n) {
    size_t count = 0;
    for (size_t i = 0; i < n; count++) {
        size_t step = utf8_char_len((unsigned char)s[i]);
        i += (i + step <= n) ? step : n - i;
    }
    return count;
}

/* 第 idx 个码点的字节偏移；idx 越界返回 n。 */
static size_t utf8_off(const char *s, size_t n, size_t idx) {
    size_t i = 0;
    for (size_t k = 0; k < idx && i < n; k++) {
        size_t step = utf8_char_len((unsigned char)s[i]);
        i += (i + step <= n) ? step : n - i;
    }
    return i;
}

static void native_len_chars(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "len_chars() needs a string"); return; }
    const char *s = NULL; size_t n = 0;
    if (!arg_string_len(vm, args[0], &s, &n)) return;
    *out = val_int((long long)utf8_count(s, n));
}

static void native_substr_chars(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 2) { vm_set_error(vm, "substr_chars() needs (s, start)"); return; }
    const char *s = NULL; size_t n = 0;
    if (!arg_string_len(vm, args[0], &s, &n)) return;
    if (!IS_NUM(args[1])) { vm_set_error(vm, "substr_chars() start must be a number"); return; }
    long total = (long)utf8_count(s, n);
    long start = (long)AS_NUM(args[1]);
    if (start < 0) start = total + start;
    if (start < 0) start = 0;
    if (start > total) start = total;
    long len = total - start;
    if (argc >= 3) {
        if (!IS_NUM(args[2])) { vm_set_error(vm, "substr_chars() len must be a number"); return; }
        len = (long)AS_NUM(args[2]);
        if (len < 0) len = 0;
        if (start + len > total) len = total - start;
    }
    size_t b0 = utf8_off(s, n, (size_t)start);
    size_t b1 = utf8_off(s, n, (size_t)(start + len));
    *out = make_string(vm, s + b0, b1 - b0);
}

Value b_len_chars(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_len_chars); }
Value b_substr_chars(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_substr_chars); }

/* url_encode(s) —— RFC 3986 percent-encoding（2026-12-12，sitemap/canonical 非
 * ASCII URL 规范化支撑）。
 * 保留（原样通过）两类字节：
 *   - 非保留字符 unreserved：A-Z a-z 0-9 - . _ ~
 *   - 路径/结构字符：/ : ? # @ 以及子分隔符 ! $ & ' ( ) * + , ; =
 *     （这些是合法 URL 的定界符，浏览器与爬虫均原样接受，编码反而降低可读性）
 * 其余一律按 UTF-8 字节转义为 %XX（大写十六进制）：空格、非 ASCII（中文等）、
 * % " < > { } | \ ^ ` 以及控制字节。
 * 对纯 ASCII 的安全 URL 是恒等操作；对含中文的 slug 输出可被爬虫直接消费的
 * percent-encoded 形态（如 /nginx-%E9%85%8D%E7%BD%AE...）。 */
void native_url_encode(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "url_encode() needs (s)"); return; }
    const char *s = NULL;
    size_t slen = 0;
    if (!arg_string_len(vm, args[0], &s, &slen)) return;
    sbuf b = {0};
    static const char *hex = "0123456789ABCDEF";
    for (size_t i = 0; i < slen; i++) {
        unsigned char c = (unsigned char)s[i];
        int safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
                || (c >= '0' && c <= '9')
                || c == '-' || c == '.' || c == '_' || c == '~'
                || c == '/' || c == ':' || c == '?' || c == '#' || c == '@'
                || c == '!' || c == '$' || c == '&' || c == '\'' || c == '('
                || c == ')' || c == '*' || c == '+' || c == ',' || c == ';'
                || c == '=';
        if (safe) {
            sb_chr(&b, (char)c);
        } else {
            if (b.len + 3 > (16u << 20)) {
                free(b.p);
                vm_set_error(vm, "url_encode() result too large");
                *out = val_null();
                return;
            }
            char esc[3] = { '%', hex[c >> 4], hex[c & 0x0F] };
            sb_mem(&b, esc, 3);
        }
    }
    if (b.oom) { free(b.p); *out = val_null(); return; }
    if (!b.p) { *out = make_string(vm, "", 0); free(b.p); return; }
    *out = make_string(vm, b.p, b.len);
    free(b.p);
}

Value b_url_encode(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_url_encode); }

/* fmt_cents(cents, decimals) — integer cents -> fixed-decimal string
 * (lume-core TODO P20-1, 2026-12-05, oscar-paypal-lume feedback). The whole
 * computation stays in the integer domain: sign, zero-pad and the decimal
 * split are done on i64 digits, so no float value ever enters the money
 * path (printf %.2f of LLONG_MAX/100.0 drifts 2 cents). LLONG_MIN's
 * magnitude is taken in the unsigned domain — the naive -(INT64_MIN) is UB.
 * The core is kept byte-for-byte in step with rt.c's lume_bi_fmt_cents
 * (both native emitters link that one); rt.c is a self-contained TU, so a
 * shared header would have to ship with every packed build — duplication
 * follows the multipart precedent, and tests/native-consistency.lume diffs
 * all three backends on the same fixture. Semantics validated pre-landing
 * by scratch/fmt_cents_proto.c (17/17 edge cases, incl. LLONG_MAX/MIN). */
static void native_fmt_cents(VM *vm, int argc, Value *args, Value *out) {
    if (argc != 2 || !IS_INT(args[0]) || !IS_INT(args[1])) {
        vm_set_error(vm, "fmt_cents(): needs (int cents, int decimals)");
        return;
    }
    long long cents = AS_INT(args[0]);
    long long decimals = AS_INT(args[1]);
    if (decimals < 0 || decimals > 6) {
        vm_set_error(vm, "fmt_cents(): decimals must be 0..6");
        return;
    }
    unsigned long long mag =
        (cents < 0) ? (unsigned long long)(-(cents + 1)) + 1
                    : (unsigned long long)cents;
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
    *out = make_string(vm, buf, (size_t)o);
}

Value b_fmt_cents(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_fmt_cents); }
