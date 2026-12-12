/* codegen_stmt.c — statements and function bodies.

 * Control flow (while / for / for-in / if) and the function prologue, i.e.
 * the alloca of every local the scanning pass registered. Expressions come
 * from codegen_expr.c.
 *
 * 2026-12-12: 正文拆成六段 codegen_stmt_*.inc，这里只留头注释与 include：
 *
 *   a_assign   返回捕获闭包的逃逸检查(§8.1 #10) 与成员赋值的 store
 *   b_loops    while / for-in / for / if，以及 List 取下标与元素类型的助手
 *   c_stmt     cg_stmt 的语句分派与 cg_block
 *   d_route    native server：路由 handler 的 FFI 签名、JSON 字段与结构体封装
 *   e_ret      cg_handler_ret：handler 的 return（string -> 纯文本，map -> JSON）
 *   f_fn       cg_def / cg_function / cg_closure：函数前言与每个局部量的 alloca
 *
 * 片段先决条件见 Makefile 的 CGSTMT_INCS。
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

/* forward: same tu, defined below this point. */
static void cg_block(CG *g, Node *blk);
static void cg_handler_ret(CG *g, Node *n);
static void cg_route_handler(CG *g, Node *fn, int rid);

/* forward: same tu, defined below this point. */
static void cg_for(CG *g, Node *n);

/* forward: same tu, defined below this point. */
static void cg_for_in(CG *g, Node *n);

/* forward: same tu, defined below this point. */
static void cg_if(CG *g, Node *n);

/* forward: same tu, defined below this point. Non-static now that
 * codegen_expr.c's cg_if_let calls into it — the declaration lives in
 * codegen_internal.h. */
void cg_stmt(CG *g, Node *n);

/* forward: same tu, defined below this point. */
static void cg_while(CG *g, Node *n);

/* forward: same tu, defined below this point. */
Type *elem_rty(Type *ty);

/* forward: same tu, defined below this point. */
const char *list_at_fn(Type *ty);


#include "codegen_stmt_a_assign.inc"
#include "codegen_stmt_b_loops.inc"
#include "codegen_stmt_c_stmt.inc"
#include "codegen_stmt_d_route.inc"
#include "codegen_stmt_e_ret.inc"
#include "codegen_stmt_f_fn.inc"
