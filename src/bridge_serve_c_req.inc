/* ============================================================================
 * bridge_serve_c_req.inc — request object (dynamic route match, req map)
 *
 * A fragment of bridge_serve.c, not a translation unit: it is #included by
 * bridge_serve.c in section order, so editing here is editing
 * bridge_serve.c. Anything that rebuilds build/bridge_serve.o must depend on
 * these fragments -- see BSERVE_INCS in the Makefile.
 * ========================================================================== */

/* ---- request object ---- */

/* Match a route pattern against a request path, agent-httpd style: literal
 * segments compare exactly, a ":name" segment captures the corresponding
 * request segment (URL-decoded). Returns a params map ({id: "1"} for
 * "/api/user/:id" vs "/api/user/1") or VAL_NULL when the pattern does not
 * match. The map is rooted while being filled. */
static Value match_dynamic_route(VM *vm, const char *pattern, const char *path)
{
    char pc[1024], qc[1024];
    snprintf(pc, sizeof pc, "%s", pattern);
    snprintf(qc, sizeof qc, "%s", path);

    Value pm = make_map(vm);
    vm_push(vm, pm);
    Obj *po = AS_OBJ(pm);
    int ok = 1;

    char *psave = NULL, *qsave = NULL;
#if defined(_WIN32)
    char *pt = strtok_s(pc, "/", &psave);
    char *qt = strtok_s(qc, "/", &qsave);
#else
    char *pt = strtok_r(pc, "/", &psave);
    char *qt = strtok_r(qc, "/", &qsave);
#endif
    while (ok) {
        if (!pt && !qt) break;              /* both exhausted: match */
        if (!pt || !qt) { ok = 0; break; }  /* segment count differs */
        if (pt[0] == ':') {
            char decoded[512];
            url_decode(qt, decoded, sizeof decoded);
            map_set(vm, po, pt + 1, make_string_cstr(vm, decoded));
        } else if (strcmp(pt, qt) != 0) {
            ok = 0;
            break;
        }
#if defined(_WIN32)
        pt = strtok_s(NULL, "/", &psave);
        qt = strtok_s(NULL, "/", &qsave);
#else
        pt = strtok_r(NULL, "/", &psave);
        qt = strtok_r(NULL, "/", &qsave);
#endif
    }
    vm_pop(vm);
    if (!ok) return val_null();
    return pm;
}

static Value make_req_map(VM *vm, const HttpReq *r, Value route_params)
{
    Value m = make_map(vm);
    Obj *o = AS_OBJ(m);
    map_set(vm, o, "method", make_string_cstr(vm, r->method));
    map_set(vm, o, "path", make_string_cstr(vm, r->path));
    map_set(vm, o, "query", make_string_cstr(vm, r->query));
    map_set(vm, o, "remote_addr", make_string_cstr(vm, r->remote_addr));
    map_set(vm, o, "x_real_ip", make_string_cstr(vm, r->x_real_ip));
    map_set(vm, o, "x_forwarded_for", make_string_cstr(vm, r->x_forwarded_for));

    Value qp = make_map(vm);
    Obj *qpo = AS_OBJ(qp);
    if (r->query[0]) {
        char *copy = strdup(r->query);
        char *save = NULL;
#if defined(_WIN32)
        for (char *tok = strtok_s(copy, "&", &save); tok;
             tok = strtok_s(NULL, "&", &save)) {
#else
        for (char *tok = strtok_r(copy, "&", &save); tok;
             tok = strtok_r(NULL, "&", &save)) {
#endif
            char kb[1024], vb[1024];
            char *eq = strchr(tok, '=');
            if (eq) {
                *eq = '\0';
                url_decode(tok, kb, sizeof kb);
                url_decode(eq + 1, vb, sizeof vb);
            } else {
                url_decode(tok, kb, sizeof kb);
                vb[0] = '\0';
            }
            map_set(vm, qpo, kb, make_string_cstr(vm, vb));
        }
        free(copy);
    }
    map_set(vm, o, "query_params", qp);

    /* Dynamic route captures (:id etc.); an empty map on literal routes so
     * req.params always exists, mirroring the host bridge's shape. */
    if (IS_OBJ(route_params) && AS_OBJ(route_params)->type == OBJ_MAP)
        map_set(vm, o, "params", route_params);
    else {
        Value empty = make_map(vm);
        map_set(vm, o, "params", empty);
    }

    if (r->body_len)
        map_set(vm, o, "body", make_string(vm, r->body, r->body_len));
    if (r->label)
        map_set(vm, o, "label", make_string_cstr(vm, r->label));

    /* ---- sessions ----
     * Every request gets a session: reuse the one named by `lume_sid=<id>`
     * in the Cookie header when it exists in the table, otherwise create a
     * fresh id + empty session map. A fresh session sets vm->session_new so
     * the response can carry Set-Cookie. The table is VM-owned, so session
     * data persists across requests (and is GC-rooted via vm->session_table). */
    {
        const char *sid = NULL;
        char sidbuf[64] = {0};
        if (r->cookie[0]) {
            const char *p = strstr(r->cookie, "lume_sid=");
            if (p) {
                p += 9; /* "lume_sid=" */
                size_t n = strcspn(p, ";");
                if (n > 0 && n < sizeof sidbuf) {
                    memcpy(sidbuf, p, n);
                    sidbuf[n] = '\0';
                    sid = sidbuf;
                }
            }
        }

        if (sid && vm->session_table) {
            int found = 0;
            Value existing = map_get(vm, vm->session_table, sid, &found);
            if (found && IS_OBJ(existing) && AS_OBJ(existing)->type == OBJ_MAP) {
                map_set(vm, o, "session_id", make_string_cstr(vm, sid));
                map_set(vm, o, "session", existing);
                vm->session_new = false;
                snprintf(vm->session_id, sizeof vm->session_id, "%s", sid);
                return m;
            }
        }

        /* fresh session */
        if (!vm->session_table) {
            Value t = make_map(vm);
            vm_push(vm, t);
            vm->session_table = AS_OBJ(t);
            vm_pop(vm);
        }
        static long s_sess_counter;
        snprintf(vm->session_id, sizeof vm->session_id, "ls%lx%ld",
                 (unsigned long)serve_now_ms(),
                 (long)++s_sess_counter);
        Value fresh = make_map(vm);
        vm_push(vm, fresh);
        map_set(vm, vm->session_table, vm->session_id, fresh);
        vm_pop(vm);
        map_set(vm, o, "session_id", make_string_cstr(vm, vm->session_id));
        map_set(vm, o, "session", fresh);
        vm->session_new = true;
    }

    return m;
}
