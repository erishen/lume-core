/* llvm_cg_call.inc - LLVM backend call functions.
 * Textually included by llvm_codegen.c (single translation unit).
 * Do not compile this file on its own.
 *
 * 2026-12-12: 正文拆成七段 llvm_cg_call_*.inc（本文件只留头注释与两条前向声明）：
 *
 *   a_rt     rt_call / rt_decl：运行时函数声明的两个薄壳
 *   b_get    map 键形状、get 的取值风味与零值默认、内建查表
 *   c_clo    闭包调用四条路径（invoke/invoke_sig/clo_call/annotated）与 hof_lambda
 *   d_get    get(m,k[,default]) 与 acc 的发射（emit_get_call/acc_default/emit_acc_call）
 *   e_bi     crypt 参数强转、cg_builtin（含 llvm_cg_call_bi_* 五段）、struct 取址与默认参数填充
 *   f_call   cg_call 的五条分派主线
 *   g_mem    cg_assign_mem：`p.x = e` 的 store
 *
 * 片段清单见 Makefile 的 LLVM_INCS（src/llvm_cg_*.inc）。 */

static int llvm_fill_defaults(CG *g, Sig *s, int argc, LLVMValueRef **avs,
                              LLVMTypeRef **ats, const char *name, size_t line);


#include "llvm_cg_call_a_rt.inc"
#include "llvm_cg_call_b_get.inc"
#include "llvm_cg_call_c_clo.inc"
#include "llvm_cg_call_d_get.inc"
#include "llvm_cg_call_e_bi.inc"
#include "llvm_cg_call_f_call.inc"
#include "llvm_cg_call_g_mem.inc"
