static void native_str(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "str() needs an argument"); return; }
    Value v;
    if (value_from_map(vm, argc, args, &v)) {
        if (IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) { *out = v; return; }
        str_of_value(vm, v, out);
        return;
    }
    if (IS_OBJ(args[0]) && AS_OBJ(args[0])->type == OBJ_STRING) {
        *out = args[0];
        return;
    }
    str_of_value(vm, args[0], out);
}

static void native_int(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "int() needs an argument"); return; }
    Value v;
    if (value_from_map(vm, argc, args, &v)) {
        if (IS_NUM(v)) {
            *out = val_int((long long)AS_NUM(v));
        } else if (IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) {
            /* 字符串转 int:非纯数字(如 "abc"、"12x")回落第三参默认值,
             * 而不是静默变 0——query 参数异常值应回落到脚本给的安全值
             * (默认值自身也按 cast 的规则转成 int,见 acc_default_int:
             *  "1" -> 1, true -> 1, null -> 0, 与两个编译后端一致)。 */
            const char *s = obj_string(AS_OBJ(v));
            char *end = NULL;
            long long n = strtoll(s, &end, 10);
            if (end != s && *end == '\0')
                *out = val_int(n);
            else
                *out = acc_default_int(argc >= 3 ? args[2] : val_int(0));
        } else {
            *out = acc_default_int(argc >= 3 ? args[2] : val_int(0));
        }
        return;
    }
    if (IS_NUM(args[0])) {
        *out = val_int((long long)AS_NUM(args[0]));
    } else if (IS_OBJ(args[0]) && AS_OBJ(args[0])->type == OBJ_STRING) {
        *out = val_int(atoll(obj_string(AS_OBJ(args[0]))));
    } else {
        *out = val_num(0);
    }
}

static void native_float(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "float() needs an argument"); return; }
    Value v;
    if (value_from_map(vm, argc, args, &v)) {
        if (IS_NUM(v)) {
            *out = val_num(AS_NUM(v));
        } else if (IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) {
            const char *s = obj_string(AS_OBJ(v));
            char *end = NULL;
            double d = strtod(s, &end);
            if (end != s && *end == '\0')
                *out = val_num(d);
            else
                *out = acc_default_float(argc >= 3 ? args[2] : val_num(0));
        } else {
            *out = acc_default_float(argc >= 3 ? args[2] : val_num(0));
        }
        return;
    }
    if (IS_NUM(args[0])) {
        *out = val_num(AS_NUM(args[0]));
    } else if (IS_OBJ(args[0]) && AS_OBJ(args[0])->type == OBJ_STRING) {
        *out = val_num(atof(obj_string(AS_OBJ(args[0]))));
    } else {
        *out = val_num(0);
    }
}

static void native_bool(VM *vm, int argc, Value *args, Value *out) {
    if (argc < 1) { vm_set_error(vm, "bool() needs an argument"); return; }
    Value v;
    if (value_from_map(vm, argc, args, &v))
        *out = val_bool(value_truthy(v));
    else
        *out = val_bool(value_truthy(args[0]));
}

