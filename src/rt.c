/* ===================== rt.c — table of contents =====================
 *
 *  The body of this translation unit lives in ordered fragments under
 *  src/rt_*.inc (included below in this order; one TU, so every static
 *  symbol keeps its position and the ABI is unchanged):
 *
 *    src/rt_01_print_str_math.inc   §1-3  print helpers, string ABI, statistical math (CDF/quantile)
 *    src/rt_02_values_render.inc    §4-10 value types, list runtime, argv, rendering, map, errors, indexing
 *    src/rt_03_map_eq_json.inc      §11-15 map put/get, equality, map helpers, JSON parser, case builtins
 *    src/rt_04_builtins.inc         §15  contains / log / parse / bool dispatch helpers
 *    src/rt_05_stats_tests.inc      §16a descriptive stats, Black-Scholes, z/t/chi-square tests
 *    src/rt_06_risk_metrics.inc     §16b variance, quantiles, correlation, VaR/ES, Sharpe, drawdown
 *    src/rt_07_perf_ratios.inc      §16c Calmar/Treynor/Omega, annualisation, semivariance, param VaR
 *    src/rt_08_crypt.inc            §17-18 password verification, hash/signature bridges
 *
 *  Fragments are listed in src/rt_parts.h as well; backend.c reads that
 *  list to decide whether build/rt.o is stale (a fragment newer than the
 *  object forces a rebuild). tests/check-rt-parts.sh keeps the two lists
 *  identical, so adding a fragment in one place only fails the build.
 *
 *  Compiled standalone by backend.c (LUME_RT_SRC) and linted via LINT_SRCS.
 *  No rt.h: this TU is self-contained; native/LLVM emit code links it.
 * ==================================================================== */


/* lume runtime (native backend) — non-variadic print helpers.
 *
 * Why this file exists: on macOS/arm64, `va_start` reads an argument save area
 * that the *caller* is required to build — that is why the C compiler emits a
 * `str x8, [sp]` sequence before `bl _printf`. A hand-written .ll that simply
 * leaves a value in x1 prints garbage (the callee re-reads whatever the stack
 * happens to hold). Declaring printf with a fixed prototype does not help,
 * because the broken part is the caller-side save area, not the signature.
 *
 * These helpers are compiled *from C*, so the compiler emits a correctly set
 * up call; the IR backend only issues ordinary non-variadic calls to them,
 * which pass arguments in plain integer registers.
 */

#include "lume_str_abi.h"
#include "regex_nul.h"

#include <math.h>
#include <regex.h>
#include <dirent.h>  /* files(): directory walking, like builtins_fs.c */
#include <sys/stat.h>   /* stat()/S_ISDIR for files(), like builtins_fs.c */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__linux__)
#include <sys/syscall.h>
#include <unistd.h>
#endif

/* Windows CRT defaults stdout/stderr to text mode, translating a '\n' written
 * by the C runtime into '\r\n'. That makes program output redirected to a file
 * differ from the LF-terminated expected files the test suite diffs against (and
 * from POSIX output), so native-text / native-consistency / ai-verify fail on
 * Windows while the same binaries pass on macOS/Linux. Put redirect/piped
 * streams into binary mode so output is byte-identical across platforms. This
 * mirrors the per-entry _setmode calls already in bridge_mcp.c / bridge_lsp.c,
 * lifted to the shared runtime so the interpreter and every native-compiled
 * program (both link rt.o) are covered from one place. Guarded to Windows: the
 * functions and macros below do not exist elsewhere. */
#if defined(_WIN32)
#include <io.h>
#include <fcntl.h>
static void lume_stdio_binary_init(void) __attribute__((constructor));
static void lume_stdio_binary_init(void) {
    if (!_isatty(_fileno(stdout))) _setmode(_fileno(stdout), _O_BINARY);
    if (!_isatty(_fileno(stderr))) _setmode(_fileno(stderr), _O_BINARY);
}
#endif

/* 片段顺序即原 rt.c 的顺序 —— 不要重排, static 定义有先后依赖。 */
#include "rt_01_print_str_math.inc"
#include "rt_02_values_render.inc"
#include "rt_03_map_eq_json.inc"
#include "rt_04_builtins.inc"
#include "rt_04b_strftime.inc"
#include "rt_05_stats_tests.inc"
#include "rt_06_risk_metrics.inc"
#include "rt_07_perf_ratios.inc"
#include "rt_08_crypt.inc"
#include "rt_09_sys.inc"
