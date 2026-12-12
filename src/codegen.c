/* codegen.c — the text backend's entry point.

 * What stays here: the allocator helpers, the CG context (the IR buffers, the
 * collected signatures/structs, the current function's locals) and the shared
 * macros, plus codegen_emit_ir() itself.

 * The emitters that used to be in this one file now live next to it:

 *   codegen_types.c   Type -> LLVM spelling
 *   codegen_expr.c    every expression form
 *   codegen_scan.c    static types of expressions, block scanning
 *   codegen_sig.c     signature inference
 *   codegen_stmt.c    statements, loops, function bodies

 * They share the context through codegen_internal.h, so this file is the
 * entry, not the whole backend.
 *
 * 2026-12-12: 正文拆成五段 codegen_*.inc，这里只留头注释与 include：
 *
 *   a_util    xmalloc/xrealloc/xstrdup，以及 ASG/Sig/SDef 三张表和一个 int 栈的
 *              push/find/truncate 原语（emit 循环自己持有的全部容器）
 *   b_free    cg_free：emit 循环两条退出路径共用的收尾
 *   c_lambda  collect_lambdas：把签名扫描命名的 lambda 收集成 define
 *   d_emit    codegen_emit_ir：单文件路径的全部 pass 1 → pass 2 → 入口 → 收尾
 *   e_emitmulti codegen_emit_ir_multi：多文件变体，imported 模块 AST 一起发射
 *
 * 片段先决条件见 Makefile 的 CG_INCS。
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
#include "arena.h"

/* forward: same tu, defined below this point. */
static void cg_free(CG *cg);


#include "codegen_a_util.inc"
#include "codegen_b_free.inc"
#include "codegen_c_lambda.inc"
#include "codegen_d_emit.inc"
#include "codegen_e_emitmulti.inc"
