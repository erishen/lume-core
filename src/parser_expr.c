/* 表达式解析:parse_primary → parse_expression 的优先级链——
 * 从 parser.c 拆出(2026-09-27)。入口 parse_expression 供语句/路由尾
 * 调用;链内各层(primary/postfix/unary/factor/term/comparison/equality/
 * and/or)仅本文件内部使用。
 *
 * 2026-12-12: 正文按优先级链分成六段 parser_expr_*.inc。本树只留头注释与
 * include, 六段按序拼回即原正文 —— 不是改写, 只是排版。
 *
 *   a_istr     s!"..." 插值的单段子解析、istr_build, 以及结构体更新字面量
 *   b_primary  parse_primary 与其实现: 字面量/标识符/分组/闭包/容器字面量
 *   c_postfix  三元前瞻 ternary_colon_ahead、尾随闭包、parse_postfix(+impl)
 *   d_unary    unary → factor(* / %) → term(+ / -) → comparison → equality
 *   e_bits     shift → bitand → bitxor → bitor  (整数位运算层)
 *   f_logic    and → or → 三元 → parse_expression 入口
 *
 * 片段先决条件见 Makefile 的 PEXPR_INCS。注释里的“本文件”均指这个翻译单元
 * (本树是索引 + 片段, 单文件布局的宿主树是拼回来的那一份)。
 */

#include "parser_internal.h"
#include "arena.h"
#include <limits.h>


#include "parser_expr_a_istr.inc"
#include "parser_expr_b_primary.inc"
#include "parser_expr_c_postfix.inc"
#include "parser_expr_d_unary.inc"
#include "parser_expr_e_bits.inc"
#include "parser_expr_f_logic.inc"
