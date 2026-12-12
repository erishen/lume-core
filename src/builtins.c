/* Native builtin functions for Lume — split out of interp.c
 * (2026-09-25 refactor; behavior unchanged). The b_* wrappers are the
 * function pointers bridge_seed_builtins() registers; native_* are the
 * implementations. VM plumbing lives in interp.c.
 *
 * 2026-09-27: 按职责拆为 builtins_sql.c / builtins_fs.c /
 * builtins_catalog.c / builtins_hof.c;本文件保留基础 helper(去掉 static,
 * 见 builtins_internal.h)、通用原生函数与全部 b_* 导出包装。
 *
 * 2026-12-12: 正文拆成七段 builtins_*.inc，这里只留头注释与 include：
 *
 *   a_conv       arg_string / str_of_value / value_from_map，print 与累加器默认值
 *   b_scalar     str / int / float / bool 四个标量转换内建
 *   c_lookup     len / keys / get / default_route / resolve / json
 *   d_seq        num_str、push、try、stringify、typeof、error、now、sort
 *   e_multipart  RFC 7578 解析器（mp_* 助手）与 multipart() 内建
 *   f_regex      regex_slice 与 str_match（POSIX ERE，NUL 安全）
 *   g_wrap       vm_native 与全部 b_* 导出包装（含 spawn/proc_* 四个）
 *
 * 片段先决条件见 Makefile 的 BUILTINS_INCS。
 */

#include "builtins_internal.h"
#include "regex_nul.h"  /* str_match: NUL-safe POSIX ERE input */
#include <time.h>   /* native_now: time() */
#include <string.h> /* strcmp: sort comparator */
#include <regex.h>  /* str_match: POSIX extended regular expressions */

#include "builtins_a_conv.inc"
#include "builtins_b_scalar.inc"
#include "builtins_c_lookup.inc"
#include "builtins_d_seq.inc"
#include "builtins_e_multipart.inc"
#include "builtins_f_regex.inc"
#include "builtins_g_wrap.inc"
