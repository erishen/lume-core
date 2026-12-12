/* codegen_scan.c — what a name is, before anything is emitted.

 * Two jobs that have to happen before the IR text:
 *
 *  - infer_node_type(): the static type of an expression, asked for long
 *    after cg_expr() would have wanted it (a member access needs the field
 *    type of its object).
 *  - scan_block(): register the variables a block introduces, so the entry
 *    block can allocate all of them before any statement is emitted — the IR
 *    buffer is appended in source order, so an alloca cannot appear late.
 *
 * 2026-12-12: 正文拆成七段 codegen_scan_*.inc，这里只留头注释、include 与两条前向声明：
 *
 *   a_shape  匹配臂 bind 作用域原语 + 结构体公共形状判断
 *   b_infer  infer_node_type 开头：switch 前四个 case（字面量 / let 表达式 / 变量 / lambda）
 *   c_call   同一个 switch 的 N_CALL：命名空间成员、闭包变量、HOF 与一批具名内建
 *   d_str    仍是 N_CALL：字符串工具与标量转换
 *   e_tail   仍是 N_CALL：json/stringify、get、原生内建回落与该 case 收尾
 *   f_infer  其余 case（索引/字面量/更新/成员/二元/一元/三元/ctor/match/赋值）与 default
 *   g_scan   for-in 元素类型、全局槽命名、提示串、scan_stmt、scan_block
 *
 * c_call/d_str/e_tail 切在同一个函数体内的语句边界上：片段是纯文本拼接、单 TU
 * 编译，case 体因此可以跨片段。片段清单见 Makefile 的 CSCAN_INCS。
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
static Type *for_in_elem_type(CG *g, Node *n);

/* forward: same tu, defined below this point. */
static void scan_stmt(CG *g, Node *n);

#include "codegen_scan_a_shape.inc"
#include "codegen_scan_b_infer.inc"
#include "codegen_scan_c_call.inc"
#include "codegen_scan_d_str.inc"
#include "codegen_scan_e_tail.inc"
#include "codegen_scan_f_infer.inc"
#include "codegen_scan_g_scan.inc"
