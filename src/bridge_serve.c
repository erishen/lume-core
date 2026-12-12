/* bridge_serve.c — in-tree HTTP server for the standalone lume-core.
 *
 * The host tree (lume) serves routes through agent-httpd;
 * this tree has no agent-httpd, so bridge_run() implements a minimal
 * single-threaded HTTP server directly on sockets and dispatches requests
 * through vm->routes, exactly like the host bridge's shape:
 *
 *   server { host = "..."; port = N; }   -> vm->server_config
 *   get "/p", handler                    -> vm->routes
 *   run()                                -> bridge_run(vm)
 *
 * Responses: string -> text/html, map -> application/json, null -> 204,
 * unmatched -> 404, handler error -> 500. req carries path (query
 * stripped), method, query, query_params (URL-decoded), body, label.
 *
 * POSIX edition. The Windows/mingw port compiles this file through
 * net_compat.h so the two platforms share one bridge_run() body.
 *
 * Layout: the body lives in seven fragments, #included at the bottom of the
 * includes below. This file keeps the banner comment and the platform
 * includes only.
 *
 *  1. platform socket glue, clock and small helpers                 bridge_serve_a_plat.inc
 *  2. JSON emission (json_escape, value_to_json)                    bridge_serve_b_json.inc
 *  3. request object (dynamic route match, req map)                 bridge_serve_c_req.inc
 *  4. HTTP plumbing (status text, responses, SSE frames)            bridge_serve_d_resp.inc
 *  5. SSE exports (builtins_http.c), header helpers, parsing        bridge_serve_e_parse.inc
 *  6. docroot: static files, RFC 7232 validators, serve_static      bridge_serve_f_static.inc
 *  7. entry point (config read, bridge_run, server loop)            bridge_serve_g_entry.inc
 */

#include "lume.h"
#include "server.h"   /* lume_http_serve 的唯一声明处 */
#include "sbuf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

#if defined(_WIN32)
/* winnt.h's _TOKEN_INFORMATION_CLASS has an enum member TokenType, which
 * clashes with lume.h's typedef name; shim it away for the windows headers. */
#define TokenType LumeWinTokTypeShim
#include <winsock2.h>
#include <ws2tcpip.h>
#undef TokenType
#include <process.h>
#else
#include <errno.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <unistd.h>
#include <sys/time.h>
#endif

/* 正文按原 ---- 分节横幅拆成七段，单 TU 文本包含；改片段等同改本文件。 */
#include "bridge_serve_a_plat.inc"
#include "bridge_serve_b_json.inc"
#include "bridge_serve_c_req.inc"
#include "bridge_serve_d_resp.inc"
#include "bridge_serve_e_parse.inc"
#include "bridge_serve_f_static.inc"
#include "bridge_serve_g_entry.inc"
