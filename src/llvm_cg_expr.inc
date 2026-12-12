/* llvm_cg_expr.inc — LLVM backend expression surface (index).
 *
 * Textually included by llvm_codegen.c (single translation unit); do not
 * compile this file on its own. The body lives in six fragments, included
 * in order below:
 *
 *   1. node names, error helper, literal / var / unary leaves                llvm_cg_expr_a_leaves.inc
 *   2. equality (cg_val_eq, cg_struct_eq)                                    llvm_cg_expr_b_eq.inc
 *   3. binary operators, len_of, handler req fields                          llvm_cg_expr_c_binary.inc
 *   4. member access and bindings (let_pat/member/member_load/let_expr/expr) llvm_cg_expr_d_member.inc
 *   5. index, ctor and match                                                 llvm_cg_expr_e_collections.inc
 *   6. if-let, member field typing, coerce, list_at                          llvm_cg_expr_f_tail.inc
 *
 * The comments in these files reference each other by name, so a rename
 * here has to be followed through the fragments.
 */

#include "llvm_cg_expr_a_leaves.inc"
#include "llvm_cg_expr_b_eq.inc"
#include "llvm_cg_expr_c_binary.inc"
#include "llvm_cg_expr_d_member.inc"
#include "llvm_cg_expr_e_collections.inc"
#include "llvm_cg_expr_f_tail.inc"
