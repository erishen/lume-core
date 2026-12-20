/* ============================================================================
 * bridge_serve_g_entry.inc — entry point (config read, bridge_run, server loop)
 *
 * A fragment of bridge_serve.c, not a translation unit: it is #included by
 * bridge_serve.c in section order, so editing here is editing
 * bridge_serve.c. Anything that rebuilds build/bridge_serve.o must depend on
 * these fragments -- see BSERVE_INCS in the Makefile.
 * ========================================================================== */

/* ---- entry point ---- */
static void bridge_run_read_config(VM *vm, const char **host, long *port, const char **docroot)
{
    *host = "127.0.0.1";
    *port = 8082;
    *docroot = NULL;

    if (vm->server_config) {
        Obj *cfg = vm->server_config;
        for (int i = 0; i < cfg->as.map.count; i++) {
            const char *k = cfg->as.map.keys[i];
            Value v = cfg->as.map.vals[i];
            if (strcmp(k, "host") == 0 && IS_OBJ(v) &&
                AS_OBJ(v)->type == OBJ_STRING)
                *host = obj_string(AS_OBJ(v));
            else if (strcmp(k, "port") == 0 && IS_INT(v))
                *port = (long)v.as.i;
            else if (strcmp(k, "docroot") == 0 && IS_OBJ(v) &&
                     AS_OBJ(v)->type == OBJ_STRING)
                *docroot = obj_string(AS_OBJ(v));
            else if (strcmp(k, "csp") == 0 && IS_OBJ(v) &&
                     AS_OBJ(v)->type == OBJ_STRING) {
                const char *c = obj_string(AS_OBJ(v));
                if (c[0] && !strpbrk(c, "\r\n"))
                    snprintf(g_serve_csp, sizeof g_serve_csp, "%s", c);
            }
        }
    }
}

void bridge_run(VM *vm)
{
    const char *host = NULL;
    long port = 0;
    const char *docroot = NULL;
    bridge_run_read_config(vm, &host, &port, &docroot);
    lume_http_serve(host, port, SERVE_BACKLOG, vm);
}

static void lume_http_serve_internal(const char *host, long port, int backlog, VM *vm)
{
    (void)backlog;
    char portstr[16];
    const char *g_docroot = NULL;
    if (vm->server_config) {
        Obj *cfg = vm->server_config;
        for (int i = 0; i < cfg->as.map.count; i++) {
            const char *k = cfg->as.map.keys[i];
            Value v = cfg->as.map.vals[i];
            if (strcmp(k, "docroot") == 0 && IS_OBJ(v) &&
                AS_OBJ(v)->type == OBJ_STRING)
                g_docroot = obj_string(AS_OBJ(v));
        }
    }
    struct addrinfo hints, *res = NULL;
    snprintf(portstr, sizeof portstr, "%ld", port);

    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
#if defined(_WIN32)
    if (!wsock_start()) {
        fprintf(stderr, "lume: serve(): WSAStartup failed\n");
        exit(1);
    }
#endif

    if (getaddrinfo(host, portstr, &hints, &res) != 0 || !res) {
        fprintf(stderr, "lume: serve(): cannot resolve %s:%s\n", host, portstr);
        exit(1);
    }
    const char *docroot = g_docroot;

#if defined(_WIN32)
    SockFd listener = INVALID_SOCKET;
#else
    SockFd listener = -1;
#endif
    for (struct addrinfo *r = res; r; r = r->ai_next) {
        listener = socket(r->ai_family, r->ai_socktype, r->ai_protocol);
        if (SOCK_BADP(listener)) continue;
        int one = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR,
                   (const char *)&one, sizeof one);
#if defined(_WIN32)
        if (bind(listener, r->ai_addr, (int)r->ai_addrlen) == 0 &&
#else
        if (bind(listener, r->ai_addr, (socklen_t)r->ai_addrlen) == 0 &&
#endif
            listen(listener, SERVE_BACKLOG) == 0)
            break;
        sock_close(listener);
#if defined(_WIN32)
        listener = INVALID_SOCKET;
#else
        listener = -1;
#endif
    }
    freeaddrinfo(res);

    if (SOCK_BADP(listener)) {
        fprintf(stderr, "lume: serve(): cannot listen on %s:%ld (errno %d)\n",
                host, port, sock_err());
        exit(1);
    }
    fprintf(stderr, "lume: serving http://%s:%ld (pid %ld)\n",
            host, port, (long)lume_getpid());

    for (;;) {
        /* 请求边界回收（LUME_GC_REQUEST_BYTES，默认 2MB，0 = 关）：上一个请求
         * 已经回完、连接已关，栈是空的，这是唯一「没有半截请求」的时刻。放在
         * accept 之前而不是响应之后，是因为请求有多个出口（SSE 流式、500、
         * 正常响应）各自 continue，只有这里能保证每条出口都兜到。
         * 语义与宿主的 lang/bridge.c 一致：攒下超过阈值的堆就立刻收一次，把
         * 峰值压在「一个请求的开销」而不是「积到 gc_threshold 的开销」。 */
        if (vm->gc_request_bytes > 0 && vm->bytes_allocated > vm->gc_request_bytes)
            gc_collect(vm);
        SockFd cfd = accept(listener, NULL, NULL);
        if (SOCK_BADP(cfd)) {
            if (sock_err() == SOCK_EINTR) continue;
            break;
        }
#if defined(SO_NOSIGPIPE)
        /* BSD/macOS counterpart of MSG_NOSIGNAL above: no SIGPIPE from this
         * socket, so a client that aborts mid-response cannot kill serve(). */
        {
            int nosig = 1;
            setsockopt(cfd, SOL_SOCKET, SO_NOSIGPIPE,
                       (const void *)&nosig, sizeof nosig);
        }
#endif

        HttpReq req;
        memset(&req, 0, sizeof req);
        fill_peer_addr(cfd, req.remote_addr, sizeof req.remote_addr);
        vm->session_new = false; /* stale flag must not leak across requests */

        char head[HEAD_BUF_MAX];
        size_t hlen = 0;
        size_t scanned = 0;          /* bytes already checked for the terminator */
        int hdr_done = 0;
        while (hlen + 1 < sizeof head) {
            int n = sock_recv(cfd, head + hlen, sizeof head - hlen - 1);
            if (n <= 0) break;
            hlen += (size_t)n;
            head[hlen] = '\0';
            /* scan the new region for the header terminator; the marker may
             * sit in the middle of the buffer when a body follows it */
            size_t i = scanned;
            for (; i + 3 < hlen; i++) {
                if (head[i] == '\r' && head[i + 1] == '\n' &&
                    head[i + 2] == '\r' && head[i + 3] == '\n') {
                    hdr_done = 1;
                    break;
                }
            }
            scanned = hlen > 3 ? hlen - 3 : 0;
            if (hdr_done) break;
        }

        if (!hdr_done || parse_request(head, hlen, &req) != 0) {
            send_resp(cfd, 400, "text/plain; charset=utf-8",
                      "bad request", 11, NULL);
            sock_close(cfd);
            continue;
        }

        /* finish reading body if Content-Length exceeds what we already have */
        {
            long clen = -1;
            const char *cl = ci_find(head, hlen, "content-length:");
            if (cl) {
                cl += 15;
                while (*cl == ' ' || *cl == '\t') cl++;
                clen = strtol(cl, NULL, 10);
            }
            if (clen > 0 && req.body_len < (size_t)clen &&
                (size_t)clen <= sizeof req.body) {
                while (req.body_len < (size_t)clen) {
                    int n = sock_recv(cfd, req.body + req.body_len,
                                     REQ_BUF_MAX - req.body_len);
                    if (n <= 0) break;
                    req.body_len += (size_t)n;
                }
            }
        }

        RouteRec *match = NULL;
        for (int i = 0; i < vm->route_count && !match; i++) {
            RouteRec *r = &vm->routes[i];
            if (strcmp(r->method, req.method) == 0 &&
                strcmp(r->path, req.path) == 0)
                match = r;
        }

        /* Literal miss: retry with dynamic patterns ("/api/u/:id"). Exact
         * matches above always win; patterns are tried in registration
         * order, agent-httpd style. */
        Value route_params = val_null();
        if (!match) {
            for (int i = 0; i < vm->route_count && !match; i++) {
                RouteRec *r = &vm->routes[i];
                if (strcmp(r->method, req.method) != 0) continue;
                if (strchr(r->path, ':') == NULL) continue;
                Value pm = match_dynamic_route(vm, r->path, req.path);
                if (!IS_NULL(pm)) {
                    match = r;
                    route_params = pm;
                }
            }
        }

        if (!match) {
            /* Route miss: fall back to docroot static files for GET/HEAD
             * (the host's agent-httpd docroot behaviour, now in-tree).
             * HEAD has to reach the same validator path — curl -I and
             * browser header checks expect the GET headers with no body. */
            if ((strcmp(req.method, "GET") == 0 ||
                 strcmp(req.method, "HEAD") == 0) &&
                serve_static(cfd, docroot, req.path, &req)) {
                sock_close(cfd);
                continue;
            }
            send_resp(cfd, 404, "text/plain; charset=utf-8",
                      "not found", 9, NULL);
            sock_close(cfd);
            continue;
        }

        req.label = match->label;
        Value reqv = make_req_map(vm, &req, route_params);

        /* P18: 为每个匹配的请求种好 SSE 状态。sse_fd 指向当前客户端连接;
         * sse_accept 标记客户端是否声明接受 text/event-stream(决定
         * sse_open 能否真正发头); 其余标志清零。handler 通过
         * sse_open/sse_send/sse_close 在这些字段上驱动增量推送。 */
        {
            int wants_sse = 0;
            for (const char *p2 = req.accept; *p2; p2++) {
                if (ci_find(p2, strlen(p2), "text/event-stream")) { wants_sse = 1; break; }
            }
            vm->sse_fd = (intptr_t)cfd;
            vm->sse_accept = wants_sse ? true : false;
            vm->sse_open = false;
            vm->sse_broken = false;
            vm->sse_streamed = false;
        }

        vm->error = false;
        vm->error_msg[0] = '\0';
        vm_push(vm, match->handler);
        vm_push(vm, reqv);
        call_function(vm, match->handler, 1);
        Value resp = vm_pop(vm);

        /* P18: handler 若在运行中通过 sse_open()/sse_send() 把响应以增量方式
         * 写给客户端, 连接就已按 200 + text/event-stream 提交, 无论是否报错
         * 都不能再回头发 500 或普通序列化(会双重写 / 双重关)。直接收尾。 */
        if (vm->sse_streamed) {
            vm->error = false;
            if (vm->sse_fd >= 0) sock_close(cfd);
            vm->sse_fd = -1;
            vm->sse_accept = false;
            vm->sse_open = false;
            vm->sse_broken = false;
            vm->sse_streamed = false;
            continue;
        }


        if (vm->error) {
            send_resp(cfd, 500, "text/plain; charset=utf-8",
                      vm->error_msg[0] ? vm->error_msg : "internal error",
                      strlen(vm->error_msg[0] ? vm->error_msg : "internal error"),
                      NULL);
            vm->error = false;
            sock_close(cfd);
            continue;
        }

        /* A fresh session created by make_req_map must be handed to the
         * browser: Set-Cookie carries the new id so the next request can
         * present it and resume the session map. */
        const char *set_cookie = NULL;
        if (vm->session_new && vm->session_id[0]) {
            static char ckbuf[160];
            snprintf(ckbuf, sizeof ckbuf, "lume_sid=%s; Path=/; HttpOnly; SameSite=Lax",
                     vm->session_id);
            set_cookie = ckbuf;
        }

        /* ---- SSE: 路由返回 { sse: [...] } 且客户端接受 text/event-stream ----
         * 形状: { sse: [ "data-one", {k:v}, ... ] }
         *   - 数组每一项是一个事件; 字符串原样作为 data, 其它值 JSON 序列化
         *   - 框架逐条发送, 全部发完即关闭连接(SSE 靠关闭表示结束)
         *
         * 为什么要有前提条件: 同样的路由给浏览器(不带 Accept)或过会缓冲的
         * 中间层时, 流式反而会让页面"一直空白到结束"。所以只在客户端明确
         * 声明接受 text/event-stream 时才流; 否则退回普通 JSON 一次性返回,
         * 让调用方至少拿到完整数据而不是半个流。
         */
        /* Accept 标志已在调用 handler 前种入 vm->sse_accept, 这里直接复用,
         * 不再重复扫描请求头。 */
        int wants_sse = vm->sse_accept ? 1 : 0;
        Value sse_items = val_null();
        int has_sse = 0;
        if (IS_OBJ(resp) && AS_OBJ(resp)->type == OBJ_MAP) {
            int found = 0;
            sse_items = map_get(vm, AS_OBJ(resp), "sse", &found);
            if (found && IS_OBJ(sse_items) && AS_OBJ(sse_items)->type == OBJ_LIST)
                has_sse = 1;
        }

        /* 流式分支: 发头 -> 逐条写事件 -> 关闭。之后不再走普通序列化。 */
        if (has_sse && wants_sse) {
            Obj *list = AS_OBJ(sse_items);
            send_sse_head(cfd, set_cookie);
            for (int i = 0; i < list->as.list.count; i++) {
                Value item = list->as.list.items[i];
                if (IS_OBJ(item) && AS_OBJ(item)->type == OBJ_STRING) {
                    Obj *it = AS_OBJ(item);
                    send_sse_event(cfd, obj_string(it), obj_string_len(it));
                } else {
                    sbuf jb = {0};
                    value_to_json(vm, &jb, item);
                    send_sse_event(cfd, jb.p ? jb.p : "null",
                                   jb.p ? jb.len : 4);
                    free(jb.p);
                }
            }
            sock_close(cfd);
            (void)g_serve_csp;
            continue;
        }

        sbuf b = {0};
        if (IS_OBJ(resp) && AS_OBJ(resp)->type == OBJ_STRING) {
            Obj *s = AS_OBJ(resp);
            send_resp(cfd, 200, "text/html; charset=utf-8",
                      obj_string(s), obj_string_len(s), set_cookie);
        } else if (IS_NULL(resp)) {
            send_resp(cfd, 204, "text/plain; charset=utf-8", NULL, 0, set_cookie);
        } else {
            value_to_json(vm, &b, resp);
            send_resp(cfd, 200, "application/json; charset=utf-8",
                      b.p ? b.p : "null", b.len ? b.len : 4, set_cookie);
            free(b.p);
        }
        sock_close(cfd);
    }

    sock_close(listener);
}

void lume_http_serve(const char *host, long port, int backlog, VM *vm)
{
    lume_http_serve_internal(host, port, backlog, vm);
}
