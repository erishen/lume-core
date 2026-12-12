/* Static type checker for Lume. Runs once after parsing, before execution.
 *
 * 2026-09-27: 表达式检查(ck_expr)与语句/函数体检查(ck_stmt/ck_blk/ck_fn)
 * 分别拆到 typecheck_expr.c / typecheck_stmt.c;Checker 与 scope 结构、
 * 跨片共享函数见 typecheck_internal.h。
 *
 * Design:
 *   - int / float / string / bool / null / Result are primitives (TY_*).
 *   - `T[]` is a list type; `type Name = { f: T, ... }` declares structs.
 *   - Unannotated parameters/returns/handlers are TY_ANY ("loose") and are
 *     never constrained; this is what lets route/tool callbacks accept the
 *     framework's request objects.
 *   - All types are nullable: null is assignable everywhere.
 *   - `{ ok: ... }` / `{ err: ... }` single-key maps are Result literals.
 *   - `call()?` needs the callee to be Result-typed and the enclosing
 *     function to return Result (or be untyped), and never at top level.
 *   - int -> float widens implicitly; nothing else does.
 *   - `if`/`while`/`and`/`or`/`not` require bool (strict, no JS truthiness).
 *
 * It stops at the first error (errbuf holds a readable message, like the
 * lexer/parser do).
 *
 * 2026-12-12: 正文按类型/渲染/释放/符号表/声明/规则/入口拆成七段 typecheck_*.inc，
 * 这里只留头注释与 include：
 *
 *   a_types    类型表示：TY_* 构造器、list/struct/enum/func、成员表、type_print
 *   b_report   类型渲染 ty_str()、ck_fail() 报错、export_add()、scope_new()
 *   c_free     ck_free()：checker 自己的账本（scope/struct/enum）一并释放
 *   d_scope    scope_put/scope_get 等符号表原语，以及 LUME_BUILTIN_NAMES 与
 *              LUME_BUILTIN_SIG 两张内置签名表（builtin_sig / is_builtin_name）
 *   e_decls    声明入口 scope_decl（同层重名检查）、命名空间/结构体/枚举登记、
 *              模式匹配与构造器的辅助函数
 *   f_rules    类型规则：resolve、type_compat、is_bool_ok、expect_compat、arith_result
 *   g_entry    程序入口：type_check_module（Pass A/B）与 type_check_program
 *
 * 片段先决条件见 Makefile 的 TYPECHECK_INCS。
 */

#include "typecheck_internal.h"
#include "arena.h"


#include "typecheck_a_types.inc"
#include "typecheck_b_report.inc"
#include "typecheck_c_free.inc"
#include "typecheck_d_scope.inc"
#include "typecheck_e_decls.inc"
#include "typecheck_f_rules.inc"
#include "typecheck_g_entry.inc"
