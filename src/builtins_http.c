/* 出站 HTTP(S) 内建 —— http_get / http_post / http_put / http_patch / http_delete()。
 *
 * 本树是脱离 agent-httpd 的独立编译器,只链 libc(+ 可选 libLLVM),既没有
 * libcurl,也用不了 agent-httpd 那份 fork-curl 的 fetch_url(它落在子模块
 * 里、跨不过来)。所以传输层是裸 socket + 手写 HTTP/1.1:
 *
 *   http_get(url,    {headers?, timeout?, max_bytes?, allow_private?})
 *   http_post(url,   {headers?, body?, timeout?, max_bytes?, allow_private?})
 *   http_put(url,    ... 同 post,带 body)
 *   http_patch(url,  ... 同 post,带 body)
 *   http_delete(url, ... 同 get,不接受 body(给了也忽略))
 *     -> {ok: bool, status: int, body: string, err: string}
 *
 * 安全模型,与 agent 侧 fetch_url 同款(本树自己实现一遍,因为原版在子模块):
 *   - scheme 白名单 http/https;
 *   - 剥 userinfo,避免 http://evil@169.254.169.254/ 把真实目标藏在 '@' 后面;
 *   - 字面 IP 与 getaddrinfo 之后**每一个**解析结果都要过私有地址闸门
 *     (命中任意一个即拒 —— 只查"第一个"的话,Round-Robin DNS 换个答案
 *     就绕过去了);
 *   - 重定向逐跳再校验(最多 5 跳),代理隧道和 TLS 都不能跳过这一步;
 *     301/302/303 会把带 body 的方法降级成 GET 并丢掉 Content-Length
 *     (RFC 7231 §6.4.4),307/308 保持原方法与 body;
 *   - body 上限(默认 16 KiB,与 fetch_url 一致)、整体超时(默认 10 s)。
 *
 * 默认**拒绝**私有/回环/链路本地/云元数据地址。allow_private 只给测试与
 * 内网脚本用,开了它本内建就挡不住指向本机的请求。
 *
 * 代理:跟随 https_proxy / http_proxy(大小写都认),LUME_HTTP_PROXY 强制覆盖
 * —— 直连 api.github.com 在国内基本不可用,这不是可选功能。http 走绝对 URI
 * 的 GET,https 走 CONNECT 隧道再开 TLS。
 * 绕过:跟随 NO_PROXY / no_proxy(逗号/空格分隔,支持 .domain 后缀、* 通配、
 * 可选 :port),LUME_NO_PROXY 优先级最高且无论是否设了 LUME_HTTP_PROXY 都生效
 * —— 内网地址必须能绕过代理直连。
 *
 * TLS 依赖可选的 libssl(Makefile 用 pkg-config openssl 探测)。没装时
 * http_get 仍可用,但对 https:// 直接报 "needs libssl",不静默降明文。
 *
 * 正文按原 ---- 分节横幅拆成八段，本文件只留头注释、include 与可调常量：
 *  1. SSRF 闸门：私有 / 回环 / 链路本地 / 云元数据地址判定
 *  2. URL 解析、主机闸门、重定向解析
 *  3. 连接助手：非阻塞 fd + poll deadline、TLS attach
 *  4. NO_PROXY 匹配、代理选择、open_conn
 *  5. 请求报文拼装与响应读取
 *  6. http_* 五个内建（都走 http_call）
 *  7. 入站 SSE：slot 表、行解析器、http_stream_open
 *  8. 服务端 SSE 推送、http_stream_read、http_stream_close
 *
 * 片段先决条件见 Makefile 的 HTTP_INCS。
 */
#include "builtins_internal.h"
#include "server.h"   /* P18: lume_serve_sse_head / _send / _close 声明 */
#include <ctype.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <strings.h>
#include <time.h>

#if defined(HAVE_OPENSSL)
/* err.h 必须和 ssl.h 一起在守卫内：握手失败要用 ERR_get_error 的码。
 * 原来它写在守卫之外，于是「探测失败就降级」并不成立，而是编译期直接
 * 找不到头文件——debian 里不装 libssl-dev/pkg-config 就整个编不过。 */
#include <openssl/ssl.h>
#include <openssl/err.h>
#else
/* 没装 libssl 时把 SSL 声明成不透明类型，Conn.ssl 那个字段才编译得过。
 * 这个构建里它恒为 NULL（tls_attach 走 #if 分支直接返回 1），
 * 下面所有 SSL_* 调用都由 #if defined(HAVE_OPENSSL) 剔除。 */
typedef struct ssl_st SSL;
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdarg.h>
#include <stdbool.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

/* opts.timeout 以秒为单位(脚本里写 30 表示 30 s),内部一律转毫秒。
 * 别把秒当毫秒用:那样 { timeout: 5 } 会在代理握手前就超时。 */
#define HTTP_DFLT_TIMEOUT_MS 10000L /* 与 fetch_url 的 10 s 窗口一致 */
#define HTTP_SEC_TO_MS(s)    ((long)((s) * 1000.0))
#define HTTP_TLS_TIMEOUT_MS  15000L /* 单次 TLS 握手的上限 */
/* 60s 曾把慢上游(构建统计刷新、重导出类任务)挡死在 502;放宽到 10 min,
 * 调用方仍可用 opts.timeout 收紧。/socket 读循环有独立窗口,不受此影响。 */
#define HTTP_MAX_TIMEOUT_MS  600000L
#define HTTP_DFLT_MAX_BYTES  (16u * 1024u)
#define HTTP_MAX_MAX_BYTES   (8u << 20) /* 上限本身也要封顶 */
#define HTTP_MAX_REDIRECTS   5
#define HTTP_MAX_BODY_BYTES  (1u << 20) /* 请求体上限,与 fetch_url 的 16 KiB 读取上限同量级 */
#define HTTP_MAX_HEADER_SZ   (8u * 1024u)

#include "builtins_http_a_ssrf.inc"
#include "builtins_http_b_url.inc"
#include "builtins_http_c_conn.inc"
#include "builtins_http_d_proxy.inc"
#include "builtins_http_e_msg.inc"
#include "builtins_http_f_call.inc"
#include "builtins_http_g_stream.inc"
#include "builtins_http_h_tail.inc"
