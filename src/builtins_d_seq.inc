/* num_str(x) — 全精度往返数字格式化。str()/json() 保持紧凑 %g 拼写（展示档,
 * ~6 位有效数字）;把数字交给另一个消费者（Dart 宿主、JSON 管道）时需要
 * float64 逐位往返。整数保留精确 i64 拼写;浮点按 %.15g→%.16g→%.17g 逐档
 * 试探,取第一个 strtod() 能位级还原的拼写。 */
static void native_num_str(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1 || !IS_NUM(args[0])) {
        vm_set_error(vm, "num_str() needs a number");
        return;
    }
    char buf[64];
    if (IS_INT(args[0])) {
        snprintf(buf, sizeof(buf), "%lld", AS_INT(args[0]));
    } else {
        double d = AS_NUM(args[0]);
        int exact = 0;
        for (int p = 15; p <= 17 && !exact; p++) {
            snprintf(buf, sizeof(buf), "%.*g", p, d);
            if (strtod(buf, NULL) == d)
                exact = 1;
        }
        if (!exact) /* 防御性: %.17g 恒可往返; nan/inf 走到这里 */
            snprintf(buf, sizeof(buf), "%.17g", d);
    }
    *out = make_string_cstr(vm, buf);
}

/* push(list, item) — DSL 层列表追加(之前 list_push 只在 C 内部可用,
 * 列表只能 map(fn, keys(m)) 现造, 是明显的人体工学缺口)。返回原列表。 */
static void native_push(VM *vm, int argc, Value *args, Value *out) {
    if (argc != 2) {
        vm_set_error(vm, "push(list, item) needs 2 arguments, got %d", argc);
        return;
    }
    if (!IS_OBJ(args[0]) || AS_OBJ(args[0])->type != OBJ_LIST) {
        vm_set_error(vm, "push() first argument must be a list");
        return;
    }
    list_push(vm, AS_OBJ(args[0]), args[1]);
    *out = args[0];
}

/* try(func) — 捕获被调函数（func 字面量或 (…) => {…} 箭头函数）内部置起的
 * VM error。返回固定双键结构 { ok: 结果, err: null }（成功）或
 * { ok: null, err: 消息 }（失败）：成员访问 r.ok / r.err 永不因缺键抛
 * sticky error（m.xxx 缺键会报 "map has no field"），r.err == null 即成功。
 * 对未知来源的 map 仍建议用宽容的 get() 读取。json() 解析失败、类型错误等
 * 一律可接住; error 是 sticky 的, 这里按调用点显式清掉。 */
static void native_try(VM *vm, int argc, Value *args, Value *out) {
    if (argc != 1 || !IS_OBJ(args[0]) ||
        (AS_OBJ(args[0])->type != OBJ_FUNC && AS_OBJ(args[0])->type != OBJ_NATIVE)) {
        vm_set_error(vm, "try() needs a function");
        return;
    }
    Value callee = args[0];
    vm_push(vm, callee);
    call_function(vm, callee, 0);
    Value result = vm_pop(vm); /* 出错时 call_function 保证槽位上是 null */

    Obj *m = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj((Obj *)m)); /* root while filling */
    if (vm->error) {
        map_set(vm, m, "ok", val_null());
        map_set(vm, m, "err",
                make_string_cstr(vm, vm->error_msg[0] ? vm->error_msg : "error"));
        vm->error = false;
        vm->error_msg[0] = '\0';
    } else {
        map_set(vm, m, "ok", result);
        map_set(vm, m, "err", val_null());
    }
    *out = vm_pop(vm);
}

static void native_stringify(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "stringify() needs a value"); return; }
    sbuf b = {0};
    json_append_value(vm, &b, args[0]);
    *out = make_string(vm, b.p ? b.p : "", b.len);
    free(b.p); /* copied out above; the builder owns nothing downstream */
}

/* typeof(v) — 运行时类型名(字符串): null/bool/int/float/string/list/map/
 * function/native/env。与 lume/lang/builtins.c 同源(2026-11-27)。 */
static void native_typeof(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "typeof() needs a value"); return; }
    Value v = args[0];
    const char *t;
    if (IS_NULL(v)) t = "null";
    else if (IS_BOOL(v)) t = "bool";
    else if (IS_INT(v)) t = "int";
    else if (IS_FLOAT(v)) t = "float";
    else if (IS_OBJ(v)) {
        switch (AS_OBJ(v)->type) {
            case OBJ_STRING: t = "string"; break;
            case OBJ_MAP:    t = "map";    break;
            case OBJ_LIST:   t = "list";   break;
            case OBJ_FUNC:   t = "function"; break;
            case OBJ_NATIVE: t = "native"; break;
            case OBJ_ENV:    t = "env";    break;
            default:         t = "object"; break;
        }
    } else {
        t = "object";
    }
    *out = make_string_cstr(vm, t);
}

/* error(msg) — 主动抛运行时错误(替代 1/0 这类崩溃 hack)。与
 * lume/lang/builtins.c 同源(2026-11-27)。 */
static void native_error(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "error() needs a message"); return; }
    const char *s = NULL;
    if (!arg_string(vm, args[0], &s)) return;
    vm_set_error(vm, "%s", s);
    *out = val_null();
}
static void native_now(VM *vm, int argc, Value *args, Value *out) {
    (void)vm; (void)argc; (void)args;
    *out = val_int((long long)time(NULL));
}

/* sort(list) — sort a list in place and return it. Homogeneous lists only:
 * all numbers (ascending by value — all-int compares exactly as i64, any
 * float falls back to double) or all strings (byte/lexicographic via strcmp).
 * A list mixing kinds, or holding containers/maps, is rejected. */
static int g_sort_kind;          /* 0=int, 1=float, 2=string (single-threaded VM) */
static int cmp_sort_val(const void *a, const void *b) {
    const Value *va = (const Value *)a, *vb = (const Value *)b;
    if (g_sort_kind == 2)
        return strcmp(obj_string(AS_OBJ(*va)), obj_string(AS_OBJ(*vb)));
    if (g_sort_kind == 0) {      /* all int: exact i64 compare */
        long long x = AS_INT(*va), y = AS_INT(*vb);
        return (x > y) - (x < y);
    }
    double da = AS_NUM(*va), db = AS_NUM(*vb);   /* contains a float */
    if (da < db) return -1;
    if (da > db) return 1;
    return 0;
}
static void native_sort(VM *vm, int argc, Value *args, Value *out) {
    if (argc != 1) {
        vm_set_error(vm, "sort() needs exactly one argument (a list)");
        return;
    }
    if (!IS_OBJ(args[0]) || AS_OBJ(args[0])->type != OBJ_LIST) {
        vm_set_error(vm, "sort() needs a list");
        return;
    }
    ObjList *L = &AS_OBJ(args[0])->as.list;
    int n = L->count;
    if (n <= 1) { *out = args[0]; return; }   /* empty / single: already sorted */

    int kind = -1;
    for (int i = 0; i < n; i++) {
        Value v = L->items[i];
        int k;
        if (IS_INT(v))       k = 0;
        else if (IS_FLOAT(v)) k = 1;
        else if (IS_OBJ(v) && v.as.o->type == OBJ_STRING) k = 2;
        else {
            vm_set_error(vm, "sort() needs a list of numbers or strings");
            return;
        }
        if (kind == -1) kind = k;
        else if (kind != k) {
            vm_set_error(vm, "sort() needs a homogeneous list "
                             "(all numbers or all strings)");
            return;
        }
    }
    g_sort_kind = kind;
    qsort(L->items, (size_t)n, sizeof(Value), cmp_sort_val);
    *out = args[0];              /* sorted in place, original list returned */
}

