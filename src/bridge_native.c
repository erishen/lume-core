/* bridge_native.c — VM-free HTTP server runtime for the native backend.
 *
 * The interpreter serves routes through bridge_run() (bridge_serve.c),
 * which drives the whole VM. A natively-compiled program has no VM, so the
 * codegen lowers `server {}` / `get "..", handler` / `run()` onto this file:
 *
 *   lume_srv_init(host, port)         — server { host=..; port=.. }
 *   lume_srv_route(method, path, fn)  — get/post/... "path", handler
 *   lume_srv_run()                    — run(): blocking accept loop
 *
 * A handler is compiled by the codegen with a fixed FFI signature
 * (see codegen_stmt.c): void h(const SrvReq *req, char **out,
 * size_t *out_len, int *is_json). The codegen serialises string returns as
 * plain text (is_json=0) and map returns as JSON (is_json=1) by emitting
 * calls to the lume_srv_json_* helpers below; query params are looked up
 * through lume_srv_qp().
 *
 * SrvReq's field layout is a contract with the IR-side struct definition:
 * four i8* pointers (method, path, query, body), one i64 (body_len), then an
 * i8* user slot for the authenticated subject. The native server does not
 * authenticate yet, so user stays NULL; the slot exists so a handler that
 * reads req.user (abac.lume's route handlers do) compiles and runs the same
 * shape the interpreter gives it — an unauthenticated request is a NULL
 * subject, which the policy rejects by default.
 *
 * 正文按原有 ---- / ==== 横幅拆成七段，本文件只留头注释与 include：
 *
 *   a_lock       文件锁 shim（flock / LockFileEx 两条实现）
 *   b_sock       平台 socket 胶水：SockFd 与 accept/send/recv 别名、poll deadline
 *   c_url        URL 解码与 query 参数解析
 *   d_file       文件类内建（SPEC §6.2，与 builtins_fs.c 对位）
 *   e_json       把 handler 返回值累积进 *out 的 JSON 拼装器
 *   f_http       HTTP 管道：请求行/头解析、路由匹配、响应写出、阻塞 accept 循环
 *   g_sql_http   SQLite 内建（P6 三后端对位）与 native http_get() 桥，合为一段：
 *                两者同处同一个 #if LUME_HAS_SQLITE 守卫区：开在片段首、收在片段尾，
 *                再切一刀就会让某个片段带着半截 #if，故不再细分。
 *
 * 片段先决条件见 Makefile 的 BNATIVE_INCS。
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lume_str_abi.h"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <fcntl.h>
#include <io.h>
#include <direct.h>  /* _mkdir on Windows (mkdir takes one arg there) */
#include <process.h>
#include <sys/stat.h>
#else
#include <errno.h>
#include <fcntl.h>    /* O_CREAT/O_RDWR for lock file (musl 需显式) */
#include <sys/time.h> /* struct timeval for http_get socket timeouts */
#include <sys/file.h>
#include <sys/types.h>
#include <sys/stat.h> /* stat/S_ISREG for lume_bi_unlink/rename */
#include <sys/socket.h>
#include <netdb.h>
#include <netinet/in.h>
#include <unistd.h>
#endif

#include "bridge_native_a_lock.inc"
#include "bridge_native_b_sock.inc"
#include "bridge_native_c_url.inc"
#include "bridge_native_d_file.inc"
#include "bridge_native_e_json.inc"
#include "bridge_native_f_http.inc"
#include "bridge_native_g_sql_http.inc"
