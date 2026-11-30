/* P13 native string ABI — shared by rt.c and both IR emitters.
 *
 * A runtime string pointer points at DATA. The 32 bytes immediately before
 * it are this header, so `lume_str_len(s)` reads `s[-32].len`. Keeping the
 * data pointer (not the header pointer) as the ABI value preserves rt.c's
 * +16 tag probe in ctr_kind()/ptr_is_slot(): short strings still have zeroed
 * padding past their data, exactly as under the old LUME_STR_MIN scheme.
 *
 * The header is emitted as literal bytes into the IR string global, so a
 * string constant needs no runtime allocation or registration step. */
#ifndef LUME_STR_ABI_H
#define LUME_STR_ABI_H

#include <stdint.h>

#define LUME_STR_HDR   32
#define LUME_STR_MAGIC ((int64_t)0x4c554d4553545231LL)  /* "LUMESTR1" */

typedef struct {
    int64_t len;        /* byte count, embedded NUL included */
    int64_t cap;        /* allocated data bytes (>= len+1, >= LUME_STR_HDR) */
    int64_t magic;      /* LUME_STR_MAGIC */
    int64_t reserved;
} LumeStrHdr;

#endif /* LUME_STR_ABI_H */
