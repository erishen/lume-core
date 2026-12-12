static void native_len(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "len() needs an argument"); return; }
    if (IS_OBJ(args[0])) {
        Obj *o = AS_OBJ(args[0]);
        if (o->type == OBJ_STRING) { *out = val_int((long long)o->as.str.len); return; }
        if (o->type == OBJ_LIST)   { *out = val_int(o->as.list.count); return; }
        if (o->type == OBJ_MAP)    { *out = val_int(o->as.map.count); return; }
    }
    *out = val_num(0);
}

static void native_keys(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1 || !IS_OBJ(args[0]) || AS_OBJ(args[0])->type != OBJ_MAP) {
        vm_set_error(vm, "keys() expects a map");
        return;
    }
    Obj *m = AS_OBJ(args[0]);
    Obj *list = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj((Obj *)list)); /* root during construction */
    for (int i = 0; i < m->as.map.count; i++) {
        Value s = make_string_cstr(vm, m->as.map.keys[i]);
        vm_push(vm, s);
        if (list->as.list.count == list->as.list.cap) {
            list->as.list.cap = list->as.list.cap ? list->as.list.cap * 2 : 8;
            list->as.list.items = realloc(list->as.list.items,
                                          sizeof(Value) * (size_t)list->as.list.cap);
        }
        list->as.list.items[list->as.list.count++] = s;
        vm_pop(vm);
    }
    vm_pop(vm);
    *out = val_obj((Obj *)list);
}

static void native_get(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 2 || !IS_OBJ(args[0])) {
        vm_set_error(vm, "get() expects a map or list and a key");
        return;
    }
    Obj *o = AS_OBJ(args[0]);
    if (o->type == OBJ_MAP) {
        const char *key = NULL;
        if (!arg_string(vm, args[1], &key)) return;
        int found = 0;
        Value v = map_get(vm, o, key, &found);
        *out = found ? v : (argc >= 3 ? args[2] : val_null());
    } else if (o->type == OBJ_LIST) {
        if (!IS_NUM(args[1])) {
            vm_set_error(vm, "list index must be a number");
            return;
        }
        int i = (int)AS_NUM(args[1]);
        *out = (i >= 0 && i < o->as.list.count) ? o->as.list.items[i]
                                                : (argc >= 3 ? args[2] : val_null());
    } else {
        vm_set_error(vm, "get() expects a map or list and a key");
    }
}

/* Default handler for handler-less routes (`write "/items";`): acknowledge the
 * request as { action: <label>, method: <method>, got: <body> }. `action` is
 * null for a route whose group carries no label. */
static void native_default_route(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1 || !IS_OBJ(args[0]) || AS_OBJ(args[0])->type != OBJ_MAP) {
        vm_set_error(vm, "default route handler expects a request map");
        return;
    }
    Obj *req = AS_OBJ(args[0]);
    Obj *m = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(m)); /* root while filling */
    int found = 0;
    map_set(vm, m, "action", map_get(vm, req, "label", &found));
    map_set(vm, m, "method", map_get(vm, req, "method", &found));
    map_set(vm, m, "got", map_get(vm, req, "body", &found));
    *out = vm_pop(vm);
}

/* route params for server{} apps that want explicit captures (nsbp-lume uses
 * React router for pages, so this is only a helper the server runtime can wire
 * into a future DSL route shape). */
static void native_resolve(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 2 || !IS_OBJ(args[0]) || AS_OBJ(args[0])->type != OBJ_STRING) {
        vm_set_error(vm, "resolve() expects (req, path)");
        return;
    }
    if (argc < 3 || !IS_OBJ(args[2]) || AS_OBJ(args[2])->type != OBJ_MAP) {
        vm_set_error(vm, "resolve() expects (req, path, params)");
        return;
    }
    const char *base = obj_string(AS_OBJ(args[0]));
    const char *path = obj_string(AS_OBJ(args[1]));
    Obj *params = AS_OBJ(args[2]);
    Obj *m = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(m)); /* root while filling */
    map_set(vm, m, "path", make_string_cstr(vm, path));
    map_set(vm, m, "params", val_obj(params));
    if (base && base[0]) {
        /* Keep the same prefix semantics nsbp-lume used on the React side:
         * /about stays /about, /lume/scatter stays /lume/scatter. */
        const char *slash = strchr(path, '/');
        if (slash) {
            size_t plen = (size_t)(slash - path);
            char buf[1024];
            if (plen < sizeof buf) {
                memcpy(buf, path, plen);
                buf[plen] = '\0';
                map_set(vm, m, "matched", make_string_cstr(vm, buf));
            }
        } else {
            map_set(vm, m, "matched", make_string_cstr(vm, path));
        }
    }
    *out = vm_pop(vm);
}

static void native_json(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "json() needs an argument"); return; }
    /* Two directions, JS-style duality: a string argument is parsed (the
     * established semantics), any other value is serialized to a JSON
     * string — the same output stringify() produces. Serializing a string
     * is still spelled stringify(str) (it quotes it); json(str) keeps
     * meaning "parse". */
    if (!(IS_OBJ(args[0]) && AS_OBJ(args[0])->type == OBJ_STRING)) {
        sbuf b = {0};
        json_append_value(vm, &b, args[0]);
        *out = make_string(vm, b.p ? b.p : "", b.len);
        free(b.p); /* make_string copied out; the builder owns nothing */
        return;
    }
    const char *s = obj_string(AS_OBJ(args[0]));
    char err[256] = {0};
    json_parse(vm, s, err, sizeof(err));
    if (vm->error) {
        if (err[0]) vm_set_error(vm, "%s", err);
        *out = val_null();
        return;
    }
    *out = vm_pop(vm); /* json_parse pushed the result above the args */
}

