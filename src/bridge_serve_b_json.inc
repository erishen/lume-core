/* ============================================================================
 * bridge_serve_b_json.inc — JSON emission (json_escape, value_to_json)
 *
 * A fragment of bridge_serve.c, not a translation unit: it is #included by
 * bridge_serve.c in section order, so editing here is editing
 * bridge_serve.c. Anything that rebuilds build/bridge_serve.o must depend on
 * these fragments -- see BSERVE_INCS in the Makefile.
 * ========================================================================== */

/* ---- JSON ---- */

static void json_escape(sbuf *b, const char *s, size_t n)
{
    sb_chr(b, '"');
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"': sb_str(b, "\\\""); break;
        case '\\': sb_str(b, "\\\\"); break;
        case '\n': sb_str(b, "\\n"); break;
        case '\r': sb_str(b, "\\r"); break;
        case '\t': sb_str(b, "\\t"); break;
        case '\b': sb_str(b, "\\b"); break;
        case '\f': sb_str(b, "\\f"); break;
        default:
            if (c < 0x20) {
                char tmp[8];
                snprintf(tmp, sizeof tmp, "\\u%04x", c);
                sb_str(b, tmp);
            } else {
                sb_chr(b, (char)c);
            }
        }
    }
    sb_chr(b, '"');
}

void value_to_json(VM *vm, sbuf *b, Value v)
{
    switch (v.type) {
    case VAL_NULL: sb_str(b, "null"); break;
    case VAL_BOOL: sb_str(b, v.as.b ? "true" : "false"); break;
    case VAL_INT: {
        char tmp[32];
        snprintf(tmp, sizeof tmp, "%lld", (long long)v.as.i);
        sb_str(b, tmp);
        break;
    }
    case VAL_FLOAT: {
        char tmp[48];
        /* %g, matching value.c's json_append_value (and the host bridge):
         * %.17g round-trips exactly but prints 1234.56 as
         * 1234.5599999999999, which broke response parity with the host. */
        snprintf(tmp, sizeof tmp, "%g", v.as.n);
        sb_str(b, tmp);
        break;
    }
    case VAL_OBJ: {
        Obj *o = v.as.o;
        switch (o->type) {
        case OBJ_STRING:
            json_escape(b, obj_string(o), obj_string_len(o));
            break;
        case OBJ_MAP: {
            sb_chr(b, '{');
            for (int i = 0; i < o->as.map.count; i++) {
                if (i) sb_chr(b, ',');
                json_escape(b, o->as.map.keys[i], strlen(o->as.map.keys[i]));
                sb_chr(b, ':');
                value_to_json(vm, b, o->as.map.vals[i]);
            }
            sb_chr(b, '}');
            break;
        }
        case OBJ_LIST: {
            sb_chr(b, '[');
            for (int i = 0; i < o->as.list.count; i++) {
                if (i) sb_chr(b, ',');
                value_to_json(vm, b, o->as.list.items[i]);
            }
            sb_chr(b, ']');
            break;
        }
        default:
            sb_str(b, "null");
        }
        break;
    }
    default:
        sb_str(b, "null");
    }
    (void)vm;
}
