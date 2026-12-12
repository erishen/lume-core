/* codegen_expr.c — every expression form the text backend emits.

 * A `Val` is a (type, value-string) pair; nothing here runs. The helpers at
 * the top (val_make / emit_instrf / rt_call) are what the rest of the file and
 * the statement emitters share.
 *
 * Type inference for the sub-expressions lives in codegen_scan.c, and the
 * whole-program signature pass in codegen_sig.c; both are asked for through
 * codegen_internal.h.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codegen.h"
#include "lume.h"
#include "irbuf.h"
#include "codegen_internal.h"
#include "lume_str_abi.h"

static Val cg_binary(CG *g, Node *n);
static char *cg_val_eq(CG *g, Val a, Val b, bool ne, size_t line);
static char *cg_struct_eq(CG *g, Val a, Val b, bool ne, size_t line);
static Val cg_literal(CG *g, Node *n);
static Val cg_member(CG *g, Node *n);
static Val cg_member_load(CG *g, Val obj, const char *name, Type *vt,
                          size_t line);
static Val cg_index(CG *g, Node *n);
char *cg_string_val(CG *g, const char *text, size_t len);
static Val cg_unary(CG *g, Node *n);
static Val cg_var(CG *g, Node *n);
char *emit_instrf_agg(CG *g, const char *fmt, ...);
static const char *node_type_name(NodeType t);
Val val_make(Type *ty, const char *v);
Val val_make_agg(Type *ty, const char *v);
Val val_take(Type *ty, char *owned);

char *cg_string_val(CG *g, const char *text, size_t len)
{
    int id = g->sid++;

    /* P13: the IR global carries the string header AND its bytes, so a
     * literal has a provable byte length at runtime without any allocation
     * or registration. The returned pointer is the DATA pointer (offset 32),
     * matching every heap string produced by rt.c's lume_alloc_str(). */
    size_t cap = len + 1 < LUME_STR_HDR ? LUME_STR_HDR : len + 1;
    size_t total = LUME_STR_HDR + cap;
    unsigned char *raw = (unsigned char *)calloc(1, total);
    if (!raw) ERR(g, "internal: string global allocation failed");
    LumeStrHdr sh;
    sh.len = (int64_t)len;
    sh.cap = (int64_t)cap;
    sh.magic = LUME_STR_MAGIC;
    sh.reserved = 0;
    memcpy(raw, &sh, sizeof sh);
    if (len) memcpy(raw + LUME_STR_HDR, text, len);

    /* Escape into a scratch buffer first: header bytes include NULs and
     * control bytes, so the `[N x i8]` size depends on the escaped form. */
    IrBuf esc;
    irbuf_init(&esc);
    size_t esclen = irbuf_emit_ir_string(&esc, (const char *)raw, total);
    free(raw);
    if (esclen != total)
        ERR(g, "internal: string escape length mismatch (%zu != %zu)", esclen, total);

    /* The global belongs to the module-globals section, never to the function
     * body that first mentions it. Text goes through irbuf_puts because it
     * holds `%` (format strings) verbatim and must not hit printf's fmt. */
    char hdr[160];
    snprintf(hdr, sizeof hdr,
             "@.str%d = private unnamed_addr constant [%zu x i8] c\"", id, esclen + 1);
    irbuf_puts(&g->gs, hdr);
    irbuf_puts(&g->gs, esc.data);
    irbuf_puts(&g->gs, "\\00\"\n");
    irbuf_free(&esc);

    char name[48];
    snprintf(name, sizeof name, "%%s%d", id);
    EMIT(g, "  %s = getelementptr inbounds [%zu x i8], [%zu x i8]* @.str%d, i64 0, i64 %d\n",
         name, esclen + 1, esclen + 1, id, LUME_STR_HDR);
    return xstrdup(name);
}

/* 正文按主题拆在六个片段里, 顺序即原文件顺序 (单 TU, static 不变式
 * 不受影响)。片段清单由 Makefile 的 CGEXPR_INCS 通配持有。 */
#include "cgexpr_a_helpers.inc"
#include "cgexpr_b_leaves.inc"
#include "cgexpr_c_equality.inc"
#include "cgexpr_d_binary.inc"
#include "cgexpr_e_access.inc"
#include "cgexpr_f_tail.inc"
