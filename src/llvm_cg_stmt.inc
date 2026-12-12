/* llvm_cg_stmt.inc - LLVM backend stmt functions.
 * Textually included by llvm_codegen.c (single translation unit).
 *
 * 2026-12-12: 正文拆成七段 llvm_cg_stmt_*.inc（本文件只留头注释与 include）：
 *
 *   a_arm     匹配臂 bind 作用域原语 + for-in 元素类型
 *   b_loop    br_to / while / for-in / for
 *   c_branch  cg_if、语句分派 cg_stmt、cg_block
 *   d_def     cg_def（参数、返回槽、体，最长的一段）
 *   e_fn      cg_function / cg_closure / cg_route_handler
 *   f_json    handler 里把 struct 字段搬进 JSON 的两位助手
 *   g_ret     cg_handler_ret：handler return 的三种响应形态
 *
 * 片段清单见 Makefile 的 LLVM_INCS（src/llvm_cg_*.inc）。
 * Do not compile this file on its own. */

/* ptr_like_param moved to llvm_codegen_internal.h — cg_funclit (llvm_cg_lit.inc,
 * included before this file) boxes ptr-like parameters on capture. */

#include "llvm_cg_stmt_a_arm.inc"
#include "llvm_cg_stmt_b_loop.inc"
#include "llvm_cg_stmt_c_branch.inc"
#include "llvm_cg_stmt_d_def.inc"
#include "llvm_cg_stmt_e_fn.inc"
#include "llvm_cg_stmt_f_json.inc"
#include "llvm_cg_stmt_g_ret.inc"
