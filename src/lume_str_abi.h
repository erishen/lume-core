/* P13 native string ABI — shared by rt.c, bridge_native.c and both emitters.
 *
 * A runtime string pointer points at DATA. The 32 bytes immediately before
 * it are this header, so `lume_str_len(s)` reads `s[-32].len`. Keeping the
 * data pointer (not the header pointer) as the ABI value preserves rt.c's
 * +16 tag probe in ctr_kind()/ptr_is_slot(): short strings still have zeroed
 * padding past their data, exactly as under the old LUME_STR_MIN scheme.
 *
 * The header is emitted as literal bytes into the IR string global, so a
 * string constant needs no runtime allocation or registration step. These
 * helpers are `static inline` because bridge_native.c is also compiled into
 * the interpreter, where rt.o is deliberately not linked.
 */
#ifndef LUME_STR_ABI_H
#define LUME_STR_ABI_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define LUME_STR_HDR   32
#define LUME_STR_MAGIC ((int64_t)0x4c554d4553545231LL)  /* "LUMESTR1" */

typedef struct {
    int64_t len;        /* byte count, embedded NUL included */
    int64_t cap;        /* allocated data bytes (>= len+1, >= LUME_STR_HDR) */
    int64_t magic;      /* LUME_STR_MAGIC */
    int64_t reserved;
} LumeStrHdr;

static inline char *lume_alloc_str(const void *src, size_t len)
{
    size_t cap = len + 1 < LUME_STR_HDR ? LUME_STR_HDR : len + 1;
    char *p = (char *)calloc(1, LUME_STR_HDR + cap);
    if (!p) return NULL;
    LumeStrHdr *h = (LumeStrHdr *)(void *)p;
    h->len = (int64_t)len;
    h->cap = (int64_t)cap;
    h->magic = LUME_STR_MAGIC;
    if (src && len) memcpy(p + LUME_STR_HDR, src, len);
    return p + LUME_STR_HDR;
}

/* Magic check keeps the helper usable on the few plain C strings that never
 * cross the IR boundary (error text, printf formats). Every value produced
 * for or by a compiled program carries the header. */
static inline int64_t lume_str_len(const char *s)
{
    if (!s) return 0;
    const LumeStrHdr *h = (const LumeStrHdr *)(void *)(s - LUME_STR_HDR);
    return h->magic == LUME_STR_MAGIC ? h->len : (int64_t)strlen(s);
}

/* Fix up the header when a caller allocates with an upper-bound capacity and
 * writes fewer bytes (base64 padding, JSON escape buffers). */
static inline void lume_str_set_len(char *s, int64_t n)
{
    if (s) ((LumeStrHdr *)(void *)(s - LUME_STR_HDR))->len = n;
}

/* P13 strings hand out the DATA pointer, so free() must step back over the
 * header. Calling free() on the data pointer corrupts the heap. */
static inline void lume_str_free(char *s)
{
    if (s) free((void *)(s - LUME_STR_HDR));
}

/* Duplicate a RUNTIME string, preserving embedded NULs. Use lume_cstr_dup()
 * for plain C literals such as error messages. */
static inline char *lume_dup_str(const char *s)
{
    if (!s) return lume_alloc_str(NULL, 0);
    return lume_alloc_str(s, (size_t)lume_str_len(s));
}

static inline char *lume_cstr_dup(const char *s)
{
    if (!s) return lume_alloc_str(NULL, 0);
    return lume_alloc_str(s, strlen(s));
}

#endif /* LUME_STR_ABI_H */
