/* codegen_sig.c — fill in the signatures the source left unannotated.

 * A lume function may leave `ret` and some `params[i]` unwritten; they are
 * inferred from the call sites and the `return` statements, written back onto
 * the AST, and then both native backends emit from the same agreed shape.
 * `codegen_infer_signatures()` is exported (codegen.h); the driver runs it
 * once before picking a backend, and re-runs it as a guard.
 *
 * The LTys table is the scratch list of bindings this pass builds; it exists
 * only while the pass runs, which is why it lives here and not in CG.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arena.h"

#include "codegen.h"
#include "lume.h"
#include "irbuf.h"
#include "codegen_internal.h"

/* forward: same tu, defined below this point. */
static void collect_known(CG *g, Node *n, LTys *t);

/* forward: same tu, defined below this point. */
static Type *infer_arg_type(CG *g, Node *a, LTys *t);

/* forward: same tu, defined below this point. */
static void infer_one_sig(CG *g, Sig *s);

/* forward: same tu, defined below this point. */
static void infer_sigs(CG *g, int check_unresolved_params);

/* forward: same tu, defined below this point. */
static void lt_free(LTys *t);

/* forward: same tu, defined below this point. */
static void lt_push(LTys *t, const char *name, Type *ty);

/* forward: same tu, defined below this point. */
static void type_desc(Type *t, char *buf, size_t n);

/* forward: same tu, defined below this point. */
static int types_eq(Type *a, Type *b);
/* forward: same tu, defined below this point. */
static int walk_sigs(CG *g, Node *n, LTys *t, Sig *s);

/* forward: same tu, defined below this point. */
static int pin_slot(CG *g, Sig *ls, int slot, Type *et, int placeholder,
                    size_t line);

/* forward: same tu, defined below this point. */
static void ensure_lambda_registered(CG *g, Node *lambda);

/* forward: same tu, defined below this point. */
static void preregister_lambdas(CG *g, Node *n, int in_handler);

/* forward: same tu, defined below this point. */
static void lt_copy(LTys *dst, const LTys *src);

/* Grow-on-push node list (shared with the local-function passes below) and
 * the resolver context. Both must be declared before the forward prototypes
 * reference them: a struct tag first seen inside a prototype has prototype
 * scope only, and the later definition would become a different type. */

typedef struct NodeVec { Node **v; int n, cap; } NodeVec;

typedef struct LfCtx {
    int    counter;                 /* synthetic-name source */
    int    mod_idx;                 /* module index (multi-file build): local-function
                                     * cnames carry it so __lume_lf_* never collides
                                     * across files (0 = entry / single file, which
                                     * keeps the historic __lume_lf_N spelling) */
    bool   failed;
    char  *err;
    size_t err_size;
} LfCtx;

/* forward: same tu, defined below this point. */
static void lf_walk_fn_body(LfCtx *c, Node *body);

/* forward: same tu, defined below this point. */
static void lf_scan_locals(Node *n, NodeVec *out);

/* forward: same tu, defined below this point. */
static void lf_rename_calls(Node *n, const char *from, const char *to);

/* forward: same tu, defined below this point. */
static void fn_collect_walk(Node *n, NodeVec *out);


/* Types already known for the names one function body can see. The pass below
 * has to type an argument like `f(n)` before the body is emitted, and `n` may
 * be one of that function's own parameters (whose type is the thing being
 * worked out) or a local declared with an annotated `let`. */

/* 正文按主题拆在五个片段里, 顺序即原文件顺序 (单 TU, static 不变式
 * 不受影响)。片段清单由 Makefile 的 CSIG_INCS 通配持有 —— 加/删片段
 * 时那份通配自动跟着变, 所以唯一的清单就是下面这几行。 */
#include "csig_01_ltys.inc"
#include "csig_02_localfn.inc"
#include "csig_03_types.inc"
#include "csig_04_walksigs.inc"
#include "csig_05_infer.inc"
