/* ---------- native builtins ---------- */

bool arg_string(VM *vm, Value v, const char **out) {
    if (!IS_OBJ(v) || AS_OBJ(v)->type != OBJ_STRING) {
        vm_set_error(vm, "expected string argument");
        return false;
    }
    *out = obj_string(AS_OBJ(v));
    return true;
}

static void native_print(VM *vm, int argc, Value *args, Value *out) {
    for (int i = 0; i < argc; i++) {
        if (i) printf(" ");
        if (IS_OBJ(args[i]) && AS_OBJ(args[i])->type == OBJ_STRING) {
            fwrite(obj_string(AS_OBJ(args[i])), 1, obj_string_len(AS_OBJ(args[i])), stdout);
        } else if (IS_NUM(args[i])) {
            /* Ints print from their i64. Widening to double first and casting
             * back (as this used to) loses every low bit past 2^53, so a
             * wrapped i64 printed as a different number than it holds. */
            if (IS_INT(args[i]))
                printf("%lld", AS_INT(args[i]));
            else
                printf("%g", AS_NUM(args[i]));
        } else if (IS_BOOL(args[i]) || IS_NULL(args[i])) {
            printf(IS_BOOL(args[i]) ? (AS_BOOL(args[i]) ? "true" : "false") : "null");
        } else {
            sbuf b = {0};
            json_append_value(vm, &b, args[i]);
            printf("%s", b.p ? b.p : "");
            free(b.p); /* print() only reads it */
        }
    }
    printf("\n");
    fflush(stdout);
    *out = val_null();
}

void str_of_value(VM *vm, Value v, Value *out) {
    sbuf b = {0};
    if (IS_NUM(v)) {
        char buf[64];
        /* Same rule as print(): an int keeps its exact i64 spelling, a float
         * goes through %g. Testing "is it integral" on the widened double
         * instead would corrupt large ints. */
        if (IS_INT(v))
            snprintf(buf, sizeof(buf), "%lld", AS_INT(v));
        else
            snprintf(buf, sizeof(buf), "%g", AS_NUM(v));
        sb_str(&b, buf);
    } else if (IS_BOOL(v)) {
        sb_str(&b, AS_BOOL(v) ? "true" : "false");
    } else if (IS_NULL(v)) {
        sb_str(&b, "null");
    } else {
        json_append_value(vm, &b, v);
    }
    *out = make_string(vm, b.p ? b.p : "", b.len);
    /* sbuf hands its buffer to nobody: make_string copies out of b.p, so the
     * builder's own block has to go back here. Skipping this leaked 256 bytes
     * per str() call -- 5.1 MB across the smoke suite, i.e. 84% of everything
     * LeakSanitizer saw before this was fixed. b.len stays valid (it feeds
     * make_string above), only the pointer dies. */
    free(b.p);
}

/* When args = (map, string-key [, default]), resolve the field (default when
   missing) into *v and return 1; otherwise return 0. Lets casts double as
   safe accessors: int(m, "a") == int(get(m, "a")). */
int value_from_map(VM *vm, int argc, Value *args, Value *v) {
    if (argc < 2 || !IS_OBJ(args[0]) || AS_OBJ(args[0])->type != OBJ_MAP)
        return 0;
    if (!IS_OBJ(args[1]) || AS_OBJ(args[1])->type != OBJ_STRING)
        return 0;
    int found = 0;
    Value g = map_get(vm, AS_OBJ(args[0]), obj_string(AS_OBJ(args[1])), &found);
    *v = found ? g : (argc >= 3 ? args[2] : val_null());
    return 1;
}

/* An accessor's fallback answer crosses into the cast's own type over the
 * same bridge the direct cast builds: int("12x") parses a leading number,
 * a bool widens (true -> 1), and null / containers have no numeric
 * reading, so they land on zero. The static emitters do this at compile
 * time in acc_default (codegen_call.c), and get()'s bool defaults widened
 * the same way before either existed. Handing the default back verbatim
 * instead — what this file used to do — let int() answer a bool or null,
 * the one shape the compiled backends cannot represent, and the accessor
 * silently disagreed with them on exactly those defaults. */
static Value acc_default_int(Value v)
{
    if (IS_NUM(v)) return val_int((long long)AS_NUM(v));
    if (IS_BOOL(v)) return val_int(AS_BOOL(v) ? 1 : 0);
    if (IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING)
        return val_int(atoll(obj_string(AS_OBJ(v))));
    return val_int(0);
}

static Value acc_default_float(Value v)
{
    if (IS_NUM(v)) return val_num(AS_NUM(v));
    if (IS_BOOL(v)) return val_num(AS_BOOL(v) ? 1.0 : 0.0);
    if (IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING)
        return val_num(atof(obj_string(AS_OBJ(v))));
    return val_num(0);
}

