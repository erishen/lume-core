/* ============================================================================
 * builtins_http_h_tail.inc — server-side SSE push, http_stream_read, http_stream_close
 *
 * A fragment of builtins_http.c, not a translation unit: it is #included by
 * builtins_http.c in section order, and that whole file is left out of SRCS
 * when HTTP support is opted out (see the Makefile). Anything that rebuilds
 * build/builtins_http.o must depend on these fragments -- see HTTP_INCS.
 * ========================================================================== */

/* ---- P18: server-side SSE push --------------------------------------
 * 与 http_stream_* 一样是 interpreter-only: 这些 builtin 直接驱动当前请求的
 * 实时连接(bridge_serve.c 里的 vm->sse_fd), native 发射器不注册它们——编译
 * 后的程序无法在一次调用之间保持连接打开。三个函数都返回
 * { ok, status, err } 形状(map), 与 stream_open_result 对齐, 便于脚本判断
 * 推送是否成功(客户端中途断开时 ok=false)。
 *
 * 典型用法:
 *   get "/progress", (req) => {
 *     let r = sse_open();
 *     if (!r.ok) return { error: r.err };   // 客户端没要流, 退回普通响应
 *     for (let i in 0..10) {
 *       if (sse_send({ step: i }).ok) { sleep(0.1); } else { break; }
 *     }
 *     sse_close();
 *   };
 * 注意: 真正开始服务需在顶层显式 run()。 */

void native_sse_open(VM *vm, int argc, Value *args, Value *out) {
    (void)argc; (void)args;
    /* 客户端没声明接受 text/event-stream: 不要发头(否则不期望流的客户端会
     * 卡在永远读不满的 body)。把错误交给脚本, 让它自行退回普通返回。 */
    if (!vm->sse_accept) {
        *out = stream_open_result(vm, false, 0, 0,
            "sse_open(): client did not request text/event-stream — "
            "send `Accept: text/event-stream`, or fall back to returning a map");
        return;
    }
    if (lume_serve_sse_head(vm) != 0) {
        *out = stream_open_result(vm, false, 0, 0,
            "sse_open(): failed to begin stream (connection gone)");
        return;
    }
    *out = stream_open_result(vm, true, 0, 200, "");
}

void native_sse_send(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) {
        *out = stream_open_result(vm, false, 0, 0, "sse_send(): data is required");
        return;
    }
    const char *data;
    size_t len;
    sbuf jb = {0};
    if (IS_OBJ(args[0]) && AS_OBJ(args[0])->type == OBJ_STRING) {
        Obj *s = AS_OBJ(args[0]);
        data = obj_string(s);
        len = obj_string_len(s);
    } else {
        /* 非字符串: JSON 序列化(与批量 { sse: [...] } 路径一致)。 */
        value_to_json(vm, &jb, args[0]);
        data = jb.p ? jb.p : "null";
        len  = jb.p ? jb.len : 4;
    }
    int rc = lume_serve_sse_send(vm, data, len);
    free(jb.p);
    if (rc != 0) {
        *out = stream_open_result(vm, false, 0, 0,
            "sse_send(): stream not open or connection lost");
        return;
    }
    *out = stream_open_result(vm, true, 0, 0, "");
}

void native_sse_close(VM *vm, int argc, Value *args, Value *out) {
    (void)argc; (void)args;
    /* 仅逻辑关闭: 真正的 sock_close 由 serve 主循环在 handler 返回后统一做,
     * 避免重复关闭。即使没调用 sse_close, 循环也会在 sse_streamed 分支收尾。 */
    lume_serve_sse_close(vm);
    *out = stream_open_result(vm, true, 0, 0, "");
}

void native_http_stream_read(VM *vm, int argc, Value *args, Value *out) {
    *out = stream_read_result(vm, false, "", "", 0, "", false, "");
    if (vm->no_net) {
        *out = stream_read_result(vm, false, "", "", 0, "", false,
            "http_stream_read(): network access is disabled in this run");
        return;
    }
    if (argc < 1) {
        *out = stream_read_result(vm, false, "", "", 0, "", false,
                                  "http_stream_read(): handle is required");
        return;
    }
    long long h = IS_INT(args[0]) ? AS_INT(args[0]) : 0;
    long long gen = h / LUME_STREAM_SLOTS;
    int idx = (int)(h % LUME_STREAM_SLOTS);
    if (gen < 1 || idx < 1 || !g_stream[idx].active ||
        g_stream[idx].gen != (unsigned long long)gen) {
        *out = stream_read_result(vm, false, "", "", 0, "", false,
                                  "http_stream_read(): unknown or closed stream handle");
        return;
    }
    HttpStreamSlot *s = &g_stream[idx];

    /* After EOF the socket is gone; short-circuit so repeated reads don't poll
     * a closed fd. The slot stays active until an explicit http_stream_close. */
    if (s->eof_seen) {
        *out = stream_read_result(vm, true, "", "", 0, "", true, "");
        return;
    }

    long long timeout = HTTP_STREAM_DFLT_TIMEOUT_MS;
    if (argc >= 2 && IS_INT(args[1]) && AS_INT(args[1]) >= 0) timeout = AS_INT(args[1]);
    if (timeout > 60000) timeout = 60000;

    /* A complete event may already be buffered from a previous read that
     * returned early (sse_feed leaves the remainder in rbuf). Don't block on
     * poll for it — feed the empty buffer to finish parsing. */
    if (s->rbuf.len > 0 && sse_feed(s, NULL, 0)) {
        *out = stream_read_result(vm, true, s->out_event,
                                  s->out_data.p ? s->out_data.p : "",
                                  s->out_data.len, s->out_id, false, "");
        s->ev_ready = false; s->out_event[0] = '\0'; s->out_id[0] = '\0';
        sbuf_free(&s->out_data);
        return;
    }

    struct pollfd p = { .fd = s->c.fd, .events = POLLIN | POLLHUP };
    int pr = poll(&p, 1, (int)timeout);
    if (pr < 0) {
        if (errno == EINTR) {
            *out = stream_read_result(vm, true, "", "", 0, "", false, "");
            return;
        }
        *out = stream_read_result(vm, false, "", "", 0, "", false,
                                  "http_stream_read(): poll() failed");
        return;
    }
    if (pr == 0) {
        *out = stream_read_result(vm, true, "", "", 0, "", false, ""); /* idle */
        return;
    }

    long deadline = now_ms() + timeout;
    char buf[HTTP_STREAM_READ_MAX];
    size_t got = 0;
    int r = conn_read_some(&s->c, buf, sizeof buf, &got, deadline);
    if (r == -2) {
        *out = stream_read_result(vm, false, "", "", 0, "", false,
                                  "http_stream_read(): read timed out");
        return;
    }
    if (r != 0) {
        stream_slot_clear(s); s->active = false;
        *out = stream_read_result(vm, false, "", "", 0, "", false,
                                  "http_stream_read(): read failed");
        return;
    }
    if (got == 0) {
        bool fired = sse_flush(s);
        if (fired) {
            *out = stream_read_result(vm, true, s->out_event,
                                      s->out_data.p ? s->out_data.p : "",
                                      s->out_data.len, s->out_id, true, "");
            s->ev_ready = false; s->out_event[0] = '\0'; s->out_id[0] = '\0';
            sbuf_free(&s->out_data);
        } else {
            *out = stream_read_result(vm, true, "", "", 0, "", true, "");
        }
        conn_close(&s->c);     /* socket already drained; idempotent */
        s->eof_seen = true;   /* slot stays active until explicit close */
        return;
    }
    if (sse_feed(s, buf, got)) {
        *out = stream_read_result(vm, true, s->out_event,
                                  s->out_data.p ? s->out_data.p : "",
                                  s->out_data.len, s->out_id, false, "");
        s->ev_ready = false; s->out_event[0] = '\0'; s->out_id[0] = '\0';
        sbuf_free(&s->out_data);
        return;
    }
    *out = stream_read_result(vm, true, "", "", 0, "", false, ""); /* open, no event yet */
}

void native_http_stream_close(VM *vm, int argc, Value *args, Value *out) {
    (void)vm;
    *out = val_bool(false);
    if (argc < 1 || !IS_INT(args[0])) return;
    long long h = AS_INT(args[0]);
    long long gen = h / LUME_STREAM_SLOTS;
    int idx = (int)(h % LUME_STREAM_SLOTS);
    if (gen < 1 || idx < 1 || !g_stream[idx].active ||
        g_stream[idx].gen != (unsigned long long)gen) return;
    stream_slot_clear(&g_stream[idx]);
    g_stream[idx].active = false;
    g_stream[idx].gen = ++g_stream_gen; /* invalidate stale handles */
    *out = val_bool(true);
}
