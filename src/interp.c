/* ============================================================================
 * interp.c — Table of Contents
 *
 * Tree-walk interpreter (the "Runtime"). See the prose block just below for
 * the value-stack / longjmp / bridge contract. The body lives in eight
 * fragments, #included here in order; this file keeps the TOC, the includes
 * and the forward declarations that the fragments need to reference each
 * other in both directions.
 *
 *  1. VM plumbing and string literal unescaping          interp_a_vm.inc
 *  2. function call engine                               interp_b_calls.inc
 *  3. expressions (eval_expr dispatch)                   interp_c_eval.inc
 *  4. expression cases, one function each                interp_d_expr.inc
 *  5. statements (exec_statement dispatch)               interp_e_stmt.inc
 *  6. statement cases, one function each                 interp_f_stmtcases.inc
 *  7. VM setup: seeding (verbs, stubs, bridge builtins)  interp_g_seed.inc
 *  8. VM setup: entry points (vm_init, exec_program)     interp_h_entry.inc
 * ========================================================================== */

#include "lume.h"
#include "builtins.h"
#include <math.h>
#include <stdarg.h>

/* Tree-walk interpreter (the "Runtime"). Every expression evaluation leaves
 * exactly ONE value on the VM's value stack, so partial results are always
 * GC roots. User-function calls push a jmp_buf; `return` longjmps to it.
 * The bridge (bridge.c) reuses the same call machinery for HTTP routes and
 * agent tool callbacks. */

/* Statements and expressions are dispatched by a single big switch; the heavy
 * cases live in their own functions so the dispatcher stays readable. */
static void exec_statement(VM *vm, Node *n, Env *env);
static void exec_block_walk(VM *vm, Node *block, Env *env);
static void exec_statement_for(VM *vm, Node *n, Env *env);
static void exec_statement_route(VM *vm, Node *n, Env *env);
static void exec_statement_verbs(VM *vm, Node *n, Env *env);
static void exec_statement_tool(VM *vm, Node *n, Env *env);
static void eval_expr(VM *vm, Node *n, Env *env);
static void eval_expr_literal(VM *vm, Node *n);
static void eval_expr_member(VM *vm, Node *n, Env *env);
static void eval_expr_index(VM *vm, Node *n, Env *env);
static void eval_expr_binary(VM *vm, Node *n, Env *env);
static void eval_expr_call(VM *vm, Node *n, Env *env);

#include "interp_a_vm.inc"
#include "interp_b_calls.inc"
#include "interp_c_eval.inc"
#include "interp_d_expr.inc"
#include "interp_e_stmt.inc"
#include "interp_f_stmtcases.inc"
#include "interp_g_seed.inc"
#include "interp_h_entry.inc"
