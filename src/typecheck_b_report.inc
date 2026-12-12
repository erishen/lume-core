/* Format a type into a static buffer (for error messages). */
const char *ty_str(Type *t) {
    /* A ring of buffers, not one: one diagnostic routinely spells two types
     * ("'==' does not apply to %s and %s"), and with a single static buffer
     * the *second* call cleared what the first had returned — even when the
     * second answered straight from a literal, because the reset at the top
     * runs on every call. The result was an empty type name in the message
     * ("does not apply to  and int") for every container operand. Each call
     * takes the next slot, so a message with a handful of types — including
     * the recursive `int[]` spelling below — stays intact. */
    static char bufs[8][128];
    static unsigned next;
    char *buf = bufs[next++ % 8];
    buf[0] = '\0';
    if (!t || t->kind == TY_ANY) return "any";
    if (t->kind == TY_NULL) return "null";
    if (t->kind == TY_INT) return "int";
    if (t->kind == TY_FLOAT) return "float";
    if (t->kind == TY_STRING) return "string";
    if (t->kind == TY_BOOL) return "bool";
    if (t->kind == TY_RESULT) return "Result";
    if (t->kind == TY_ENUM) return t->name ? t->name : "enum";
    if (t->kind == TY_LIST) {
        /* `int[]` reads better than the raw kind; the element type is only
         * spelled when it is known, since `[]` alone is any[]. The element
         * string is copied out first — ty_str spells into a ring slot, and
         * snprintf with source and destination overlapping is undefined. */
        if (t->elem && t->elem->kind != TY_ANY) {
            char eb[64];
            snprintf(eb, sizeof eb, "%s", ty_str(t->elem));
            snprintf(buf, sizeof bufs[0], "%s[]", eb);
        } else {
            snprintf(buf, sizeof bufs[0], "list");
        }
        return buf;
    }
    if (t->kind == TY_STRUCT)
        return t->name ? t->name : "map";
    if (t->kind == TY_FUNC)
        return "func";
    snprintf(buf, sizeof bufs[0], "<%s>", t->name ? t->name : "?");
    return buf;
}



void ck_fail(Checker *c, size_t line, const char *fmt, ...) {
    if (c->failed) return;
    /* During the collecting walk of Pass D, a diagnostic must not stop the
     * walk: the rest of this body may hold the `return { ok: X }` that a `?`
     * elsewhere needs, and stopping at the first complaint would leave that
     * payload unknown and the operator uncompilable for a reason that has
     * nothing to do with the program. So the error is only *noted* here and
     * replayed after the second walk, which reports it for real. */
    if (c->collecting) {
        c->collect_failed = true;
        /* Store the message: the second walk is supposed to re-raise every
         * diagnostic, but a walk-1 mutation can make one unreproducible
         * (N_LET writes the resolved annotation back over an unresolvable
         * phantom), leaving collect_failed set with nothing re-reported. */
        if (c->collect_err[0] == '\0') {
            snprintf(c->collect_err, sizeof c->collect_err, "line %zu: ", line);
            va_list apc;
            va_start(apc, fmt);
            size_t used = strlen(c->collect_err);
            vsnprintf(c->collect_err + used, sizeof c->collect_err - used, fmt, apc);
            va_end(apc);
        }
        return;
    }
    c->failed = true;
    if (!c->errbuf || !c->errbuf_size) return;
    snprintf(c->errbuf, c->errbuf_size, "line %zu: ", line);
    va_list ap;
    va_start(ap, fmt);
    size_t used = strlen(c->errbuf);
    vsnprintf(c->errbuf + used, c->errbuf_size - used, fmt, ap);
    va_end(ap);
}

/* Record an exported binding's signature on the module being checked (a no-op
 * outside module context). Duplicate names are ignored — the duplicate is
 * already rejected by the scope at declaration time. */
void export_add(Checker *c, const char *name, Type *t) {
    if (!c->self || !t) return;
    for (int i = 0; i < c->self->export_types.count; i++)
        if (strcmp(c->self->export_types.names[i], name) == 0) return;
    c->self->export_types.names =
        realloc(c->self->export_types.names,
                sizeof(char *) * ((size_t)c->self->export_types.count + 1));
    c->self->export_types.types =
        realloc(c->self->export_types.types,
                sizeof(Type *) * ((size_t)c->self->export_types.count + 1));
    if (!c->self->export_types.names || !c->self->export_types.types) return;
    c->self->export_types.names[c->self->export_types.count] = strdup(name);
    c->self->export_types.types[c->self->export_types.count] = t;
    c->self->export_types.count++;
}

/* Set while a module is being checked. scope_new() chains every scope it
 * creates onto the active Checker: the parent pointer only runs from an inner
 * scope outwards, so without this list the inner scopes would be unreachable
 * once the outermost check returns and could never be freed. */
static Checker *g_ck_scopes;

CScope *scope_new(CScope *parent) {
    CScope *s = calloc(1, sizeof(CScope));
    s->parent = parent;
    if (g_ck_scopes) {
        s->all_next = g_ck_scopes->all_scopes;
        g_ck_scopes->all_scopes = s;
    }
    return s;
}

