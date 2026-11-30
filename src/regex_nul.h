/* NUL-safe POSIX ERE input preparation (str_match / regex).
 *
 * regcomp/regexec are C-string APIs: a byte 0 truncates both the pattern and
 * the subject, so a length-carrying Lume string loses everything past the
 * first embedded NUL. Instead of replacing the regex engine, we transliterate
 * NUL to a single "spare" byte that appears in NEITHER input and is not an
 * ERE metacharacter. Because the substitution is one byte for one byte, all
 * regexec offsets stay valid and the matched slices can be mapped back by
 * replacing the spare byte with 0 again. `.` / negated classes / anchors /
 * quantifiers keep their normal POSIX meaning: the spare byte is an ordinary
 * literal character, exactly as NUL is in the byte-oriented VM.
 *
 * If pattern+subject between them use every non-meta byte (pathological),
 * preparation fails and the builtin reports an error instead of silently
 * truncating. Both interpreter (builtins.c) and native runtime (rt.c) share
 * this header so the two legs agree byte-for-byte.
 */
#ifndef LUME_REGEX_NUL_H
#define LUME_REGEX_NUL_H

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *pat;        /* NUL-terminated input for regcomp  */
    const char *txt;        /* NUL-terminated input for regexec  */
    char *owned_pat;        /* malloc'd copy, or NULL            */
    char *owned_txt;        /* malloc'd copy, or NULL            */
    unsigned char spare;    /* 0 when no substitution was needed */
} LumeRegexInput;

static inline int lume_regex_meta(unsigned char c)
{
    switch (c) {
    case '.': case '^': case '$': case '*': case '+': case '?':
    case '(': case ')': case '[': case ']': case '{': case '}':
    case '|': case '\\': case '-':
        return 1;
    default:
        return 0;
    }
}

/* 0 = inputs had no NUL (no copies), 1 = transliterated, -1 = cannot encode. */
static inline int lume_regex_prepare(const char *pat, size_t patlen,
                                     const char *txt, size_t txtlen,
                                     LumeRegexInput *in)
{
    memset(in, 0, sizeof *in);
    in->pat = pat ? pat : "";
    in->txt = txt ? txt : "";
    if (!pat) patlen = 0;
    if (!txt) txtlen = 0;

    if (!memchr(in->pat, '\0', patlen) && !memchr(in->txt, '\0', txtlen))
        return 0;

    unsigned char used[256] = { 0 };
    for (size_t i = 0; i < patlen; i++) used[(unsigned char)in->pat[i]] = 1;
    for (size_t i = 0; i < txtlen; i++) used[(unsigned char)in->txt[i]] = 1;

    int spare = -1;
    for (int c = 1; c < 256; c++) {
        if (!used[c] && !lume_regex_meta((unsigned char)c)) { spare = c; break; }
    }
    if (spare < 0) return -1;

    char *p = (char *)malloc(patlen + 1);
    char *t = (char *)malloc(txtlen + 1);
    if (!p || !t) { free(p); free(t); return -1; }
    for (size_t i = 0; i < patlen; i++)
        p[i] = in->pat[i] == '\0' ? (char)spare : in->pat[i];
    for (size_t i = 0; i < txtlen; i++)
        t[i] = in->txt[i] == '\0' ? (char)spare : in->txt[i];
    p[patlen] = '\0';
    t[txtlen] = '\0';

    in->owned_pat = p;
    in->owned_txt = t;
    in->pat = p;
    in->txt = t;
    in->spare = (unsigned char)spare;
    return 1;
}

static inline void lume_regex_release(LumeRegexInput *in)
{
    free(in->owned_pat);
    free(in->owned_txt);
    in->owned_pat = in->owned_txt = NULL;
}

/* Restore NULs in a freshly copied match slice. Safe on a P13 string's data
 * pointer or a plain malloc'd buffer; the spare byte never occurs in the
 * original inputs, so every occurrence really was an embedded NUL. */
static inline void lume_regex_restore(char *s, size_t n, unsigned char spare)
{
    if (!spare) return;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)s[i] == spare) s[i] = '\0';
}

#endif /* LUME_REGEX_NUL_H */
