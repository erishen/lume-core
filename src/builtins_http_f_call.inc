/* ============================================================================
 * builtins_http_f_call.inc — the http_* builtins over http_call()
 *
 * A fragment of builtins_http.c, not a translation unit: it is #included by
 * builtins_http.c in section order, and that whole file is left out of SRCS
 * when HTTP support is opted out (see the Makefile). Anything that rebuilds
 * build/builtins_http.o must depend on these fragments -- see HTTP_INCS.
 * ========================================================================== */

/* ---- 内建 ---- */

/* 五个谓词共用一份实现。复制五遍只会让「哪天补一条 307 的语义」这类改动
 * 漏掉其中四个 —— curl 的坑几乎都长在报文拼装上。
 *   name          脚本里看到的名字,也用作错误前缀
 *   method        HTTP 方法
 *   carries_body  是否读 opts.body(GET/DELETE 不给,传了也当没传) */
static void http_call(VM *vm, int argc, Value *args, Value *out,
                      const char *name, const char *method, int carries_body) {
    if (vm->no_net) {
        vm_set_error(vm, "%s(): network access is disabled in this run "
                         "(--no-net / LUME_NO_NET=1)", name);
        return;
    }
    if (argc < 1) { vm_set_error(vm, "%s() needs a url", name); return; }
    const char *url0 = NULL;
    if (!arg_string(vm, args[0], &url0)) return;

    long timeout_ms = HTTP_DFLT_TIMEOUT_MS;
    size_t max_bytes = HTTP_DFLT_MAX_BYTES;
    int allow_private = 0;
    Obj *hdrs = NULL;
    sbuf body = {0}; /* 请求体;GET/DELETE 恒为空 */
    if (argc >= 2 && IS_OBJ(args[1]) && AS_OBJ(args[1])->type == OBJ_MAP) {
        Obj *o = AS_OBJ(args[1]);
        int f = 0;
        Value v;
        /* timeout 单位是秒;60 s 封顶。 */
        v = map_get(vm, o, "timeout", &f);       if (f && IS_NUM(v)) { double d = AS_NUM(v); if (d > 0) timeout_ms = HTTP_SEC_TO_MS(d) < HTTP_MAX_TIMEOUT_MS ? HTTP_SEC_TO_MS(d) : HTTP_MAX_TIMEOUT_MS; }
        v = map_get(vm, o, "max_bytes", &f);     if (f && IS_NUM(v)) { double d = AS_NUM(v); if (d > 0) max_bytes = (size_t)(d < (double)HTTP_MAX_MAX_BYTES ? d : (double)HTTP_MAX_MAX_BYTES); }
        v = map_get(vm, o, "allow_private", &f); if (f && IS_BOOL(v)) allow_private = AS_BOOL(v) ? 1 : 0;
        v = map_get(vm, o, "headers", &f);
        if (f && IS_OBJ(v) && AS_OBJ(v)->type == OBJ_MAP) hdrs = AS_OBJ(v);
        if (carries_body) {
            v = map_get(vm, o, "body", &f);
            if (f && IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) {
                Obj *s = AS_OBJ(v);
                size_t n = s->as.str.len;
                if (n > HTTP_MAX_BODY_BYTES) {
                    vm_set_error(vm, "%s(): body too large (%zu bytes, cap %u)",
                                 name, n, (unsigned)HTTP_MAX_BODY_BYTES);
                    return;
                }
                if (n > 0) {
                    /* 拷一份而不是借字符串对象的指针:opts 的解析过程会分配,
                     * 借指针就得赌 args[1] 在整个调用期间一直被栈扎根。 */
                    body.p = malloc(n);
                    if (!body.p) { vm_set_error(vm, "%s(): out of memory for body", name); return; }
                    /* 字符串体是内联在 Obj 后面的(obj_string() == obj + 1),
                     * as.str.data 恒为 NULL —— 拿它当源指针就是空指针解引用。 */
                    memcpy(body.p, obj_string(s), n);
                    body.len = n;
                    body.cap = n;
                }
            }
        }
    }

    char cur[1024];
    snprintf(cur, sizeof cur, "%s", url0);
    /* cur_method 会被 301/302/303 降级成 GET;skip_hdr 是降级后要挡掉的头。 */
    const char *cur_method = method;
    const char *skip_hdr = NULL;
    char hostbuf[512];
    char next[1024];
    char hdr[HTTP_MAX_HEADER_SZ];
    int status = 0;
    bool ok = false;
    bool truncated = false;
    char err[256] = "";
    sbuf resp = {0}; /* 跨循环复用:结果 map 要读最后一跳的 body */

    for (int hop = 0; hop <= HTTP_MAX_REDIRECTS; hop++) {
        Url u;
        memset(&u, 0, sizeof u);
        if (url_parse(cur, hostbuf, sizeof hostbuf, &u) != 0) {
            snprintf(err, sizeof err, "%s(): unsupported url: %s", name, cur);
            break;
        }
        if (!allow_private && host_blocked(u.host)) {
            snprintf(err, sizeof err, "%s(): refused — %s resolves to a "
                                      "private/reserved address", name, u.host);
            break;
        }
        Conn c = { -1, NULL, { 0 } };
        long deadline = now_ms() + timeout_ms;
        const char *px = effective_proxy(&u); /* 命中 NO_PROXY 时为 NULL => 直连 */
        int rc = open_conn(&u, px, &c, deadline);
        if (rc != 0) {
            conn_close(&c);
            if (rc == 1) snprintf(err, sizeof err, "%s(): https:// needs "
                                                   "libssl (rebuild with openssl)", name);
            else snprintf(err, sizeof err, "%s(): cannot reach %s (%s)",
                          name, u.host, c.why[0] ? c.why : "connection refused");
            break;
        }
        sbuf req = {0};
        int brc = build_request(&req, &u, px, hdrs,
                                cur_method, &body, skip_hdr, 0);
        if (brc == 0) brc = conn_write(&c, req.p, req.len, deadline);
        free(req.p);
        if (brc != 0) {
            conn_close(&c);
            snprintf(err, sizeof err, brc == -2
                     ? "%s(): request timed out after %ld ms"
                     : "%s(): send failed", name, timeout_ms);
            break;
        }
        memset(hdr, 0, sizeof hdr);
        int rrc = read_head(&c, hdr, sizeof hdr, &status, deadline);
        if (rrc != 0) {
            conn_close(&c);
            snprintf(err, sizeof err, rrc == -2
                     ? "%s(): response timed out after %ld ms"
                     : "%s(): malformed response head", name, timeout_ms);
            break;
        }
        int drc = read_body(&c, &resp, max_bytes, hdr, deadline);
        if (drc == -2) {
            body_done(&resp);
            conn_close(&c);
            snprintf(err, sizeof err, "%s(): body timed out after %ld ms", name, timeout_ms);
            break;
        }
        if (resp.len >= max_bytes && max_bytes > 0) truncated = true;

        /* 3xx 且给了 Location:逐跳再校验后继续(循环开头会再走一遍闸门)。 */
        const char *loc = strstr(hdr, "\r\nLocation:");
        if (head_has(hdr, "HTTP/") && status >= 300 && status < 400 && loc) {
            loc += strlen("\r\nLocation:");
            while (*loc == ' ' || *loc == '\t') loc++;
            char lb[512];
            snprintf(lb, sizeof lb, "%s", loc);
            char *cr = strpbrk(lb, "\r\n");
            if (cr) *cr = '\0';
            conn_close(&c);
            body_done(&resp); /* 这一跳作废:不带着上一跳的缓冲进下一跳 */
            /* RFC 7231 §6.4.4:301/302/303 对带 body 的请求应当改成 GET 重发;
             * 307/308 原样保留(§6.4.7)。降级时必须连 Content-Length 一起丢 ——
             * 留着一个「后面还有 N 字节」的头却不再发 body,服务端会一直读到超时。 */
            if ((status == 301 || status == 302 || status == 303) &&
                strcmp(cur_method, "GET") != 0) {
                cur_method = "GET";
                skip_hdr = "Content-Length";
                body.len = 0;
            }
            if (resolve_redirect(cur, lb, next, sizeof next)) {
                snprintf(cur, sizeof cur, "%s", next);
                continue;
            }
            snprintf(err, sizeof err, "%s(): unsupported redirect target: %s", name, lb);
            break;
        }
        conn_close(&c);
        ok = true;
        break;
    }

    if (truncated && !err[0])
        snprintf(err, sizeof err, "%s(): body truncated at %zu bytes", name, max_bytes);

    free(body.p);
    body.p = NULL; body.len = 0; body.cap = 0;

    /* 结果 map 要先 vm_push 再 make_string:make_string 可能触发 GC,
     * 没扎根的话 r 会在这一瞬间被回收。 */
    Obj *r = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(r));
    map_set(vm, r, "ok", val_bool(ok));
    map_set(vm, r, "status", val_int((long long)status));
    /* 顺序要紧:make_string 已经把 body 拷成字符串对象了(body 可能是二进制,
     * length 用 resp.len 而非 strlen),这之后才能释放并复位缓冲区。 */
    map_set(vm, r, "body", make_string(vm, resp.p ? resp.p : "", resp.len));
    map_set(vm, r, "err", make_string_cstr(vm, err[0] ? err : ""));
    body_done(&resp);
    *out = vm_pop(vm);
}

void native_http_get(VM *vm, int argc, Value *args, Value *out) {
    http_call(vm, argc, args, out, "http_get", "GET", 0);
}

void native_http_post(VM *vm, int argc, Value *args, Value *out) {
    http_call(vm, argc, args, out, "http_post", "POST", 1);
}

void native_http_put(VM *vm, int argc, Value *args, Value *out) {
    http_call(vm, argc, args, out, "http_put", "PUT", 1);
}

void native_http_patch(VM *vm, int argc, Value *args, Value *out) {
    http_call(vm, argc, args, out, "http_patch", "PATCH", 1);
}

void native_http_delete(VM *vm, int argc, Value *args, Value *out) {
    http_call(vm, argc, args, out, "http_delete", "DELETE", 0);
}
