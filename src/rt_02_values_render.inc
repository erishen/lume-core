/* rt_02_values_render.inc — §4-10 value types, list runtime, argv, rendering, map, errors, indexing
 *
 *  rt.c 的正文片段, 由 rt.c 按顺序 #include (单 TU: static 符号与
 *  include 顺序不变)。改这里等同于改 rt.c, build/rt.o 要重建 —— 见
 *  src/rt_parts.h 与 backend.c 的 backend_build_rt()。
 */

/* ============ 4. Runtime value types: LumeSlot / LumeList / LumeMap / LumeClosure ============ */
/* A nested container: another LumeList or LumeMap, reached through the same
 * opaque i8* everything else travels as. Before this tag every slot held a
 * scalar, so `{ a: { b: 1 } }` and `[[1,2],[3]]` could not be built at all —
 * the emitters refused with "map values must be int, float or string" /
 * "list elements must be int, float or string" while the interpreter has
 * always accepted them. */
#define LUME_SLOT_OBJ    3
/* A bool. The interpreter renders `true`/`false` inside containers, so the
 * native side needs its own tag rather than borrowing LUME_SLOT_INT (which
 * rendered container bools as 1/0). `num` is 0 or 1. */
#define LUME_SLOT_BOOL   4

typedef struct { int64_t num; const char *str; int tag; } LumeSlot;

/* Which container kind an LUME_SLOT_OBJ pointer refers to. A bare i8* does
 * not say, and the printer has to know to walk it as a list or as a map, so
 * the tag lives in the object itself and the slot just carries the address. */
#define LUME_CTR_LIST    0x4c49   /* 'LI' */
#define LUME_CTR_MAP     0x4d41   /* 'MA' */

typedef struct { int64_t len, cap; int kind; LumeSlot *items; }    LumeList;
typedef struct { int64_t len, cap; int kind; char **keys; LumeSlot *vals; } LumeMap;

/* A first-class function value for the native backends. `fn` is the raw
 * function pointer (a bitcast i8* in IR); `cap` is reserved for capture and
 * is always null in phase 1 (no-capture closures only). The whole struct is
 * opaque to the emitted IR — it travels as an i8* and the backends read
 * `.fn` / `.cap` by fixed byte offset (two pointers, so cap sits at +8). The
 * closure ABI is shared by both native backends so a `let f = (x) => ...`
 * yields the same record whether it runs through the text emitter or the
 * libLLVM emitter. */
typedef struct { void *fn; void *cap; } LumeClosure;

static void *rt_alloc(size_t n)
{
    void *p = calloc(1, n ? n : 1);
    if (!p) { fputs("lume(native): out of memory\n", stderr); exit(70); }
    return p;
}

/* Build a closure record. Called once per evaluation of a function literal;
 * each call returns a distinct heap record so closures stored in variables
 * keep stable addresses. Returns an opaque i8* to the compiled IR. */
LumeClosure *lume_closure_make(void *fn, void *cap)
{
    LumeClosure *c = rt_alloc(sizeof(LumeClosure));
    c->fn = fn;
    c->cap = cap;
    return c;
}

/* ============ 5. List runtime: push / grow ============ */
static void list_grow(LumeList *l)
{
    int64_t cap = l->cap ? l->cap * 2 : 8;
    LumeSlot *it = realloc(l->items, (size_t)cap * sizeof *it);
    if (!it) { fputs("lume(native): out of memory\n", stderr); exit(70); }
    memset(it + (size_t)l->cap, 0, (size_t)(cap - l->cap) * sizeof *it);
    l->items = it;
    l->cap = cap;
}

LumeList *lume_list_new(void)
{
    LumeList *l = rt_alloc(sizeof(LumeList));
    l->kind = LUME_CTR_LIST;
    return l;
}

int64_t lume_list_len(const LumeList *l) { return l ? l->len : 0; }

/* One push per element type: the caller picked the flavour from the static
 * type, so the slot can be filled without a tag round-trip. */
int64_t lume_list_push_i(LumeList *l, int64_t v)
{
    if (!l) return 0;
    if (l->len >= l->cap) list_grow(l);
    l->items[l->len].num = v;
    l->items[l->len].tag = LUME_SLOT_INT;
    return ++l->len;
}

/* Push a bool with its own tag so print()/str() render `true`/`false` the way
 * the interpreter does (an INT-tagged 1 rendered as `1`). */
int64_t lume_list_push_b(LumeList *l, int64_t v)
{
    if (!l) return 0;
    if (l->len >= l->cap) list_grow(l);
    l->items[l->len].num = v ? 1 : 0;
    l->items[l->len].tag = LUME_SLOT_BOOL;
    return ++l->len;
}

int64_t lume_list_push_f(LumeList *l, double v)
{
    if (!l) return 0;
    if (l->len >= l->cap) list_grow(l);
    int64_t bits;
    memcpy(&bits, &v, sizeof bits);
    l->items[l->len].num = bits;
    l->items[l->len].tag = LUME_SLOT_FLOAT;
    return ++l->len;
}

int64_t lume_list_push_s(LumeList *l, const char *v)
{
    if (!l) return 0;
    if (l->len >= l->cap) list_grow(l);
    l->items[l->len].str = v;
    l->items[l->len].tag = LUME_SLOT_STR;
    return ++l->len;
}

/* Push a nested container. `v` is the lume_list_new() / lume_map_new()
 * pointer, and its own `kind` is what tells a reader how to walk it later, so
 * one function serves both container kinds. */
int64_t lume_list_push_obj(LumeList *l, void *v)
{
    if (!l) return 0;
    if (l->len >= l->cap) list_grow(l);
    l->items[l->len].num = (int64_t)(intptr_t)v;
    l->items[l->len].str = NULL;
    l->items[l->len].tag = LUME_SLOT_OBJ;
    return ++l->len;
}

/* ============ 6. argv() — CLI trailing arguments (SPEC 5) ============ */
/* ---- argv() (SPEC 5): the script's trailing CLI arguments ----
 * The generated entry point calls lume_cli_init once, before any top-level
 * statement runs; lume_bi_argv then hands the stashed list back. Interpreter
 * parity: the list holds strings and is empty when the program received no
 * arguments. The argv[] array the C runtime hands main() lives for the whole
 * process, so push_s can store the pointers without copying. */
static LumeList *lume_argv_cache;
static int lume_argv_ready;

void lume_cli_init(int argc, char **argv)
{
    lume_argv_cache = lume_list_new();
    lume_argv_ready = 1;
    for (int i = 1; i < argc; i++) {
        if (!argv[i]) break;
        lume_list_push_s(lume_argv_cache, argv[i]);
    }
}

void *lume_bi_argv(void)
{
    if (!lume_argv_ready) {          /* embedded path that never ran the entry */
        lume_argv_cache = lume_list_new();
        lume_argv_ready = 1;
    }
    return lume_argv_cache;
}

/* Render one slot the way the interpreter would print it. The interpreter's
 * print() falls back to JSON for anything that is not a plain scalar, so a
 * string inside a list or a map keeps its quotes and escapes — `["a","b"]`,
 * not `[a,b]`.
 *
 * Writes straight to stdout and returns the byte count rather than handing
 * back a string: a nested container (LUME_SLOT_OBJ) is printed by recursing
 * into its own elements, which cannot render into a fixed buffer — the depth
 * is unbounded and two of them can sit side by side in one list. Scalars
 * still go through a static buffer, each emitted before the next is written. */
/* Mutually recursive: a container body holds slots, and a slot may hold a
 * container. Declared before either body so both can call the other. */
static int slot_emit(LumeSlot s);

/* Write a container's body -- the elements between the brackets, no brackets
 * and no trailing newline. Both printers and slot_emit's LUME_SLOT_OBJ branch
 * go through here, so a nested container renders by exactly the same rules as
 * a top-level one and the three cannot drift. The cast to LumeList is safe for
 * both shapes: `kind` is the first int in each and `len`/`cap` follow it. */
/* ============ 7. Value rendering: slot / list -> text & JSON (container_body / slot_emit / jb_*) ============ */
static int container_body(const void *p)
{
    const LumeList *as_list = (const LumeList *)p;
    if (as_list->kind != LUME_CTR_LIST) {
        const LumeMap *m = (const LumeMap *)p;
        int n = 0;
        for (int64_t i = 0; i < m->len; i++) {
            if (i) n += emit(",");
            n += emit("\"");
            n += emit(m->keys[i]);
            n += emit("\":");
            n += slot_emit(m->vals[i]);
        }
        return n;
    }
    int n = 0;
    for (int64_t i = 0; i < as_list->len; i++) {
        if (i) n += emit(",");
        n += slot_emit(as_list->items[i]);
    }
    return n;
}

static int slot_emit(LumeSlot s)
{
    if (s.tag == LUME_SLOT_OBJ) {
        /* The slot holds the container's address; its own `kind` says which
         * of the two container shapes it is, since an i8* does not. The
         * printers below end with a newline, so the brackets are written
         * here -- this is a container *inside* a value, not a whole one. */
        const void *p = (const void *)(intptr_t)s.num;
        if (!p) return emit("null");
        const LumeList *shape = (const LumeList *)p;
        int n = emit(shape->kind == LUME_CTR_LIST ? "[" : "{");
        n += container_body(p);
        return n + emit(shape->kind == LUME_CTR_LIST ? "]" : "}");
    }

    static char buf[1024];
    if (!s.str) s.str = "";
    switch (s.tag) {
    case LUME_SLOT_STR: {
        size_t n = 0;
        buf[0] = '\0';
        buf[n++] = '"';
        for (const unsigned char *p = (const unsigned char *)s.str;
             *p && n + 8 < sizeof buf; p++) {
            switch (*p) {
            case '"':  n += (size_t)snprintf(buf + n, sizeof buf - n, "\\\""); break;
            case '\\': n += (size_t)snprintf(buf + n, sizeof buf - n, "\\\\"); break;
            case '\n': n += (size_t)snprintf(buf + n, sizeof buf - n, "\\n");  break;
            case '\t': n += (size_t)snprintf(buf + n, sizeof buf - n, "\\t");  break;
            case '\r': n += (size_t)snprintf(buf + n, sizeof buf - n, "\\r");  break;
            default:
                if (*p < 0x20)
                    n += (size_t)snprintf(buf + n, sizeof buf - n, "\\u%04x", *p);
                else
                    buf[n++] = (char)*p;
            }
        }
        /* The closing quote has to be NUL-terminated, not just written: emit() is
         * fputs + strlen, so whatever the previous caller left in this static
         * buffer would still be read after it. That went unnoticed while every
         * string in a program was written once per run — the first use of the
         * buffer was always preceded by a longer one filling it, or by nothing
         * at all and a zeroed buffer. Recursion is what made it visible: a
         * nested container is the second string rendered into the same buffer,
         * so `{ a: "AAAAAAAAAAAAAAAA" }` followed by `{ x: { y: "s" } }` printed
         * `{"y":"s"AAAAAAAAAAAAAA}` -- the 16-byte tail of the earlier string,
         * because the short one left the old bytes in place after its quote. */
        size_t end = n < sizeof buf ? n : sizeof buf - 1;
        buf[end] = '"';
        buf[end + 1 < sizeof buf ? end + 1 : end] = '\0';
        return emit(buf);
    }
    case LUME_SLOT_FLOAT: {
        double d = 0;
        memcpy(&d, &s.num, sizeof d);
        snprintf(buf, sizeof buf, "%g", d);
        return emit(buf);
    }
    case LUME_SLOT_BOOL:
        return emit(s.num ? "true" : "false");
    default:              snprintf(buf, sizeof buf, "%lld", (long long)s.num); return emit(buf);
    }
}

/* Serialize a slot to a malloc'd JSON string with the same rendering rules
 * as print() (a string keeps its quotes and escapes, a float prints via %g).
 * Grows a private buffer instead of sharing slot_emit's static one: str()
 * can be called on values of arbitrary depth and size, and the static
 * buffer's documented tail bug (a shorter string leaving the previous one's
 * bytes after its closing quote) becomes a real correctness hazard here.
 * Caller frees the result. */
typedef struct { char *p; size_t len, cap; } JsonBuf;

static void jb_putc(JsonBuf *b, char c)
{
    if (b->len + 1 >= b->cap) {
        b->cap = b->cap ? b->cap * 2 : 64;
        b->p = realloc(b->p, b->cap);
        if (!b->p) { fputs("lume(native): out of memory\n", stderr); exit(70); }
    }
    b->p[b->len++] = c;
}

static void jb_puts(JsonBuf *b, const char *s) { while (*s) jb_putc(b, *s++); }

static void jb_putn(JsonBuf *b, const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) jb_putc(b, s[i]);
}

/* Hand a finished JsonBuf back as a P13 string. `\0` was appended by the
 * caller, so it is not part of the byte length. */
static char *jb_take(JsonBuf *b)
{
    size_t n = b->len ? b->len - 1 : 0;
    char *s = lume_alloc_str(b->p, n);
    free(b->p);
    b->p = NULL; b->len = b->cap = 0;
    return s;
}

static void jb_escape(JsonBuf *b, const char *s)
{
    size_t n = (size_t)lume_str_len(s);
    for (size_t k = 0; k < n; k++) {
        const unsigned char c = (const unsigned char)s[k];
        switch (c) {
        case '"':  jb_puts(b, "\\\""); break;
        case '\\': jb_puts(b, "\\\\"); break;
        case '\n': jb_puts(b, "\\n");  break;
        case '\t': jb_puts(b, "\\t");  break;
        case '\r': jb_puts(b, "\\r");  break;
        case '\b': jb_puts(b, "\\b");  break;
        case '\f': jb_puts(b, "\\f");  break;
        default:
            if (c < 0x20) {
                char tmp[8];
                snprintf(tmp, sizeof tmp, "\\u%04x", c);
                jb_puts(b, tmp);
            } else {
                jb_putc(b, (char)c);
            }
        }
    }
}

/* Mutually recursive with itself: a slot may hold a container, a container
 * body holds slots. */
static void slot_to_json(JsonBuf *b, LumeSlot s)
{
    switch (s.tag) {
    case LUME_SLOT_OBJ: {
        const void *p = (const void *)(intptr_t)s.num;
        if (!p) { jb_puts(b, "null"); return; }
        const LumeList *shape = (const LumeList *)p;
        if (shape->kind == LUME_CTR_LIST) {
            jb_putc(b, '[');
            for (int64_t i = 0; i < shape->len; i++) {
                if (i) jb_putc(b, ',');
                slot_to_json(b, shape->items[i]);
            }
            jb_putc(b, ']');
        } else {
            const LumeMap *m = (const LumeMap *)p;
            jb_putc(b, '{');
            for (int64_t i = 0; i < m->len; i++) {
                if (i) jb_putc(b, ',');
                jb_putc(b, '"');
                jb_escape(b, m->keys[i]);
                jb_puts(b, "\":");
                slot_to_json(b, m->vals[i]);
            }
            jb_putc(b, '}');
        }
        return;
    }
    case LUME_SLOT_STR:
        jb_putc(b, '"');
        jb_escape(b, s.str ? s.str : "");
        jb_putc(b, '"');
        return;
    case LUME_SLOT_FLOAT: {
        double d = 0;
        memcpy(&d, &s.num, sizeof d);
        char tmp[32];
        snprintf(tmp, sizeof tmp, "%g", d);
        jb_puts(b, tmp);
        return;
    }
    case LUME_SLOT_BOOL:
        jb_puts(b, s.num ? "true" : "false");
        return;
    default: {
        char tmp[32];
        snprintf(tmp, sizeof tmp, "%lld", (long long)s.num);
        jb_puts(b, tmp);
        return;
    }
    }
}

/* Entry point for str() on containers: `obj` is the LumeMap or LumeList
 * pointer the emitted IR passes as i8*. Returns a malloc'd JSON string
 * (never NULL; a null pointer serializes as "null"). Caller frees. */
char *lume_rt_to_json_obj(const void *obj)
{
    JsonBuf b = { 0, 0, 0 };
    LumeSlot s;
    memset(&s, 0, sizeof s);
    s.tag = LUME_SLOT_OBJ;
    s.num = (int64_t)(intptr_t)obj;
    slot_to_json(&b, s);
    jb_putc(&b, '\0');
    return jb_take(&b);
}

/* Entry point for stringify() on a string: the interpreter's json_append_value
 * quotes it (stringify("x") is "\"x\""), so the native flavour must too.
 * Same escape set as jb_escape, wrapped in double quotes. Caller frees. */
char *lume_rt_quote_str(const char *s)
{
    JsonBuf b = { 0, 0, 0 };
    jb_putc(&b, '"');
    if (s) jb_escape(&b, s);
    jb_putc(&b, '"');
    jb_putc(&b, '\0');
    return jb_take(&b);
}

/* Element access for the three statically known element types — the call
 * site picks the flavour, and a string slot read through the int helper
 * reads 0 rather than a dangling pointer. */
int64_t lume_list_at_i(const LumeList *l, int64_t i)
{
    if (!l || i < 0 || i >= l->len) return 0;
    return l->items[i].tag == LUME_SLOT_STR ? 0 : l->items[i].num;
}

double lume_list_at_f(const LumeList *l, int64_t i)
{
    double d = 0;
    if (!l || i < 0 || i >= l->len) return d;
    if (l->items[i].tag == LUME_SLOT_STR) return d;
    /* lume_range pushes a whole value as an INT slot even in a float-arg
     * range (the interpreter's rule), so the float reader widens it instead
     * of reinterpreting the integer as a bit pattern. */
    if (l->items[i].tag == LUME_SLOT_INT) return (double)l->items[i].num;
    memcpy(&d, &l->items[i].num, sizeof d);
    return d;
}

const char *lume_list_at_s(const LumeList *l, int64_t i)
{
    if (!l || i < 0 || i >= l->len) return "";
    return l->items[i].tag == LUME_SLOT_STR ? l->items[i].str : "";
}

/* Read a nested container back out of a list -- the counterpart of
 * lume_map_get_obj, and the reason `for (let row in [[1],[2]])` has a way to
 * see the inner lists. Null for an out-of-range index or a scalar element. */
void *lume_list_at_obj(const LumeList *l, int64_t i)
{
    if (!l || i < 0 || i >= l->len || l->items[i].tag != LUME_SLOT_OBJ) return NULL;
    return (void *)(intptr_t)l->items[i].num;
}

/* Read back a boxed LumeSlot for ANY element kind (null/int/float/str/bool/
 * obj), used by `for (x in xs)` when xs decayed to list<any> (e.g. [null, 2,
 * null]). Contrast with lume_list_at_obj, which only returns non-NULL for
 * LUME_SLOT_OBJ — an any-typed iteration must see every element, so it cannot
 * use that accessor. Returns NULL for an out-of-range index. The returned
 * pointer is into the list's own items array and stays valid while the list
 * lives (the whole iteration). */
void *lume_list_at_slot(const LumeList *l, int64_t i)
{
    if (!l || i < 0 || i >= l->len) return NULL;
    return (void *)&l->items[i];
}

/* Convert one list element to the text sqlite wants (native sql builtins
 * in bridge_native.c): strings pass through; int/float render like the
 * interpreter's str(); bool renders 1/0; null (and containers) become
 * NULL — the "bind SQL NULL" sentinel, exactly like the interpreter's
 * sql_arg_bind. One static buffer is enough: the caller binds each
 * parameter before the next call. */
const char *lume_list_param_cstr(const LumeList *l, int64_t i)
{
    if (!l || i < 0 || i >= l->len) return NULL;
    const LumeSlot *s = &l->items[i];
    switch (s->tag) {
    case LUME_SLOT_STR:
        return s->str ? s->str : "";
    case LUME_SLOT_INT: {
        static char b[32];
        snprintf(b, sizeof b, "%lld", (long long)s->num);
        return b;
    }
    case LUME_SLOT_FLOAT: {
        static char b[48];
        double d;
        memcpy(&d, &s->num, sizeof d);
        snprintf(b, sizeof b, "%g", d);
        return b;
    }
    case LUME_SLOT_BOOL:
        return s->num ? "1" : "0";
    default:
        return NULL;                    /* null / container */
    }
}

/* Print a single boxed value the way the interpreter would — used by
 * print(x) when x is an `any`-typed value (a for-in loop variable, a
 * get()/index read off a json() tree or a str_match row). NULL prints the
 * bare word "null" (matching lume_print_null and the interpreter).
 * Reuses slot_emit(), which renders one LumeSlot by its tag (scalars,
 * escaped strings, and nested containers alike), so native and
 * interpreter agree byte-for-byte.
 *
 * A top-level *string* slot is the one place slot_emit's quoting is
 * wrong for print(): the interpreter's print() of a string value writes
 * the bare string, and only a string *inside* a container keeps its
 * quotes (that is what slot_to_json / container_body implement). Going
 * through slot_emit here printed `"12"` for `print(get(m, "text"))`
 * where the interpreter printed `12` — the same rule str() already
 * applies through lume_slot_str_scalar. */
int64_t lume_print_slot(const LumeSlot *s)
{
    /* No line ending: print()'s newline is emitted by the caller (see
     * lume_print_nl in rt_01), so several arguments can share one line. */
    if (!s) return emit("null");
    if (s->tag == LUME_SLOT_STR)
        return emit(s->str ? s->str : "");
    return slot_emit(*s);
}

int64_t lume_list_print(const LumeList *l)
{
    /* A null list value (a null element read back, or `let l: list = null`)
     * prints the bare word the interpreter prints for null -- not "[]", which
     * is what a real, allocated empty list prints. */
    if (!l) return emit("null");
    /* An opaque i8* that is really a string (e.g. the result of a map read)
     * reaches here with a bogus kind; dereferencing its slots would crash.
     * The interpreter tags values, the native path does not, so it can only
     * tell a container from a string by this field. Anything that is not a
     * list is not printable this way (SPEC 6.2). */
    if (l->kind != LUME_CTR_LIST) { fputs("(opaque value)", stdout); return 0; }
    return emit("[") + container_body(l) + emit("]");
}


/* ============ 8. Map runtime: grow / find ============ */
/* ---------------------------------------------------------------- maps --- */

static void map_grow(LumeMap *m)
{
    int64_t cap = m->cap ? m->cap * 2 : 8;
    char **ks = realloc(m->keys, (size_t)cap * sizeof *ks);
    if (!ks) { fputs("lume(native): out of memory\n", stderr); exit(70); }
    memset(ks + (size_t)m->cap, 0, (size_t)(cap - m->cap) * sizeof *ks);
    LumeSlot *vs = realloc(m->vals, (size_t)cap * sizeof *vs);
    if (!vs) { fputs("lume(native): out of memory\n", stderr); exit(70); }
    memset(vs + (size_t)m->cap, 0, (size_t)(cap - m->cap) * sizeof *vs);
    m->keys = ks;
    m->vals = vs;
    m->cap  = cap;
}

static int64_t map_find(const LumeMap *m, const char *k)
{
    if (!m || !k) return -1;
    for (int64_t i = 0; i < m->len; i++)
        if (m->keys[i] && strcmp(m->keys[i], k) == 0) return i;
    return -1;
}

LumeMap *lume_map_new(void)
{
    LumeMap *m = rt_alloc(sizeof(LumeMap));
    m->kind = LUME_CTR_MAP;
    return m;
}

/* `{ m with k: v, ... }` — the native half of the structure update: a fresh
 * map holding the same keys and slots. Slots are shared verbatim, so a nested
 * container stays aliased between the original and the update, exactly like
 * the interpreter's shallow copy (value.c) and Lean's functional update. The
 * caller then overwrites the updated keys with the usual lume_map_put_*. */
LumeMap *lume_map_clone(const LumeMap *src)
{
    if (!src) return lume_map_new();
    LumeMap *m = rt_alloc(sizeof(LumeMap));
    m->kind = LUME_CTR_MAP;
    m->len = m->cap = src->len;
    if (m->cap) {
        m->keys = malloc((size_t)m->cap * sizeof *m->keys);
        m->vals = malloc((size_t)m->cap * sizeof *m->vals);
        for (int64_t i = 0; i < src->len; i++) {
            m->keys[i] = dup_str(src->keys[i]);
            m->vals[i] = src->vals[i];
        }
    }
    return m;
}

/* ---------- strict accessors for the index syntax (SPEC 6.2) ----------
 *
 * `l[0]` / `m["k"]` are strict: an out-of-range index or a missing key is a
 * runtime error, where the existing lume_list_at_* / lume_map_get_* helpers
 * answer 0 / a default. Those stay as they are because `el()` and `get()` are
 * specified in terms of them and quietly tightening them would change every
 * existing caller. These are for the syntax instead.
 *
 * A negative index counts from the end, so l[-1] is the last element --
 * resolved here once, for both native backends, rather than in each of them.
 *
 * The numeric flavours report failure out of band, via lume_index_failed(),
 * because a stored 0 is a legal value and cannot be told from a failed read by
 * the return alone. The string flavours take an `ok` out-param instead, since a
 * string has no sentinel of its own. */
static int g_index_failed = 0;
/* Distinguishes *why* an opaque (`i8*`) index read failed, so the message can
 * name the real cause instead of a misleading one. The `m["k"]` syntax lowers
 * every map read to lume_index_ptr (the i8* accessor), which only carries
 * string and container values -- a scalar (int / float / bool) value cannot
 * travel through it. Such a read is *not* "no such key": the key is present,
 * the value is just a scalar the pointer accessor cannot return. The language
 * documents binding `m["k"]` to a typed variable or using get(m, k) for that,
 * so the failure reason steers the user there rather than at a missing key.
 *   0 = key absent / index out of range (the generic `what` message applies)
 *   1 = the value is a scalar the pointer accessor cannot return */
static int g_index_fail_kind = 0;

/* try(fn) support (SPEC 6.3). A compiled program normally has no error channel
 * back to a caller -- a failed index read prints and exits, exactly like every
 * other fatal runtime condition. Inside try() the runtime records the first
 * recoverable error in a slot instead, and the IR reads it back after the call
 * to build the { ok, err } map the interpreter produces. Outside try() the
 * behaviour is unchanged (lume_error_set still prints and exits). */
static char g_native_err[512];
static int  g_in_try = 0;

void lume_error_begin(void) { g_in_try = 1; g_native_err[0] = '\0'; }
const char *lume_error_end(void) { g_in_try = 0; return g_native_err[0] ? g_native_err : NULL; }

/* Same answer as lume_error_end(), but copied into a real lume string (heap
 * with a header), or NULL when nothing fired. lume_error_end() hands back the
 * static buffer above, and the { ok, err } map stores a value string WITHOUT
 * copying it (map_put keeps only the key) -- so a compiled try(() => fn())
 * used to put a bare char-array pointer into an object slot that the printer
 * and the collector treat as a LumeStrHdr-headed string. The text backend
 * segfaulted on every captured error (try(() => base64_decode("A")), even
 * with a literal message); the libLLVM lane survived but printed `null`
 * instead of the message. Both emitters call this one now (2026-12-16). */
const char *lume_error_end_str(void)
{
    const char *m = lume_error_end();
    if (!m) return NULL;
    return lume_cstr_dup(m);
}
/* ============ 9. Error handling & list sort ============ */
void lume_error_set(const char *msg)
{
    if (g_in_try) {
        if (!msg) { g_native_err[0] = '\0'; return; }
        size_t n = strlen(msg);
        if (n > sizeof g_native_err - 1) n = sizeof g_native_err - 1;
        memcpy(g_native_err, msg, n);
        g_native_err[n] = '\0';
    } else {
        fprintf(stderr, "lume(native): %s\n", msg ? msg : "runtime error");
        exit(1);
    }
}

/* sort(l) — in-place, returns l (SPEC collection tools). The interpreter's
 * native_sort (builtins.c) requires a homogeneous list — all int (exact i64
 * compare), all float (double), or all string (strcmp byte order) — and
 * rejects bools, containers and mixes; empty and single-element lists are
 * already sorted and skip the check. The native backends' slots carry their
 * tag, so this helper applies the same rule by scanning the slots and uses
 * the same comparators, with the same two error wordings. */
static int cmp_sort_slot_i(const void *a, const void *b)
{
    const LumeSlot *sa = (const LumeSlot *)a, *sb = (const LumeSlot *)b;
    return (sa->num > sb->num) - (sa->num < sb->num);
}
static int cmp_sort_slot_f(const void *a, const void *b)
{
    const LumeSlot *sa = (const LumeSlot *)a, *sb = (const LumeSlot *)b;
    double da, db;
    memcpy(&da, &sa->num, sizeof da);
    memcpy(&db, &sb->num, sizeof db);
    return (da > db) - (da < db);
}
static int cmp_sort_slot_s(const void *a, const void *b)
{
    const LumeSlot *sa = (const LumeSlot *)a, *sb = (const LumeSlot *)b;
    return strcmp(sa->str ? sa->str : "", sb->str ? sb->str : "");
}
void lume_list_sort(LumeList *l)
{
    if (!l || l->len <= 1) return;   /* empty / single: already sorted */
    int kind = -1, bad = 0;
    for (int64_t i = 0; i < l->len; i++) {
        int k;
        switch (l->items[i].tag) {
        case LUME_SLOT_INT:   k = 0; break;
        case LUME_SLOT_FLOAT: k = 1; break;
        case LUME_SLOT_STR:   k = 2; break;
        default:              k = 3; break;   /* bool / container / null */
        }
        if (k == 3) { bad = 1; break; }       /* not a number or string */
        if (kind == -1) kind = k;
        else if (kind != k) { bad = 2; break; }  /* mixed number kinds */
    }
    if (bad == 1)
        lume_error_set("sort() needs a list of numbers or strings");
    else if (bad == 2)
        lume_error_set("sort() needs a homogeneous list "
                       "(all numbers or all strings)");
    if (bad) return;
    if (kind == 0)
        qsort(l->items, (size_t)l->len, sizeof *l->items, cmp_sort_slot_i);
    else if (kind == 1)
        qsort(l->items, (size_t)l->len, sizeof *l->items, cmp_sort_slot_f);
    else
        qsort(l->items, (size_t)l->len, sizeof *l->items, cmp_sort_slot_s);
}

int lume_index_failed(void) { return g_index_failed; }

/* Report a failed index read. Inside try() this records the message and
 * returns -- the IR that called it falls through to the value the strict
 * accessor already returned (0 / NULL) and the try wrapper builds { ok: null,
 * err: msg }. Outside try() it prints and exits, which is what every other
 * fatal runtime condition in the native path does. The interpreter reports
 * the same "index read failed" text (interp.c) so try() captures an identical
 * err string on every backend (SPEC 6.2). */
/* ============ 10. Indexing & container type predicates ============ */
void lume_index_error(const char *what)
{
    if (g_in_try) {
        if (g_index_fail_kind == 1)
            lume_error_set("map value at this key is a scalar; "
                           "use get(m, k, d) to read it -- typed binding via "
                           "m[\"k\"] only works for string / container values");
        else
            lume_error_set(what ? what : "index read failed");
        return;
    }
    if (g_index_fail_kind == 1)
        fputs("lume(native): map value at this key is a scalar; "
              "use get(m, k, d) to read it -- typed binding via m[\"k\"] only "
              "works for string / container values\n",
              stderr);
    else
        fprintf(stderr, "lume(native): %s\n", what ? what : "index read failed");
    exit(1);
}

int64_t lume_list_at_strict(const LumeList *l, int64_t i)
{
    g_index_failed = 0;
    if (!l) { g_index_failed = 1; return 0; }
    if (i < 0) i += l->len;
    if (i < 0 || i >= l->len) { g_index_failed = 1; return 0; }
    return l->items[i].tag == LUME_SLOT_STR ? 0 : l->items[i].num;
}

double lume_list_at_strict_f(const LumeList *l, int64_t i)
{
    g_index_failed = 0;
    if (!l) { g_index_failed = 1; return 0; }
    if (i < 0) i += l->len;
    if (i < 0 || i >= l->len) { g_index_failed = 1; return 0; }
    double d = 0;
    if (l->items[i].tag != LUME_SLOT_STR) memcpy(&d, &l->items[i].num, sizeof d);
    return d;
}

/* An element that travels as an i8* -- a string or another container -- cannot
 * be told apart by the IR type, so the accessor dispatches on the slot tag at
 * runtime and returns the pointer either way. A string slot yields its char*;
 * an object slot yields the container; any other slot is a type mismatch and
 * fails. That is what lets `m["k"]` work without the emitter knowing what the
 * map holds, which it cannot know. */
void *lume_list_at_strict_ptr(const LumeList *l, int64_t i)
{
    g_index_failed = 0;
    if (!l) { g_index_failed = 1; return NULL; }
    if (i < 0) i += l->len;
    if (i < 0 || i >= l->len) { g_index_failed = 1; return NULL; }
    LumeSlot sl = l->items[i];
    if (sl.tag == LUME_SLOT_STR) return (void *)(intptr_t)sl.str;
    if (sl.tag == LUME_SLOT_OBJ) return (void *)(intptr_t)sl.num;
    g_index_failed = 1;
    return NULL;
}

/* A string element has no sentinel, so `ok` reports whether one was there. */
const char *lume_list_at_strict_str(const LumeList *l, int64_t i, int *ok)
{
    *ok = 0;
    if (!l) return NULL;
    if (i < 0) i += l->len;
    if (i < 0 || i >= l->len) return NULL;
    if (l->items[i].tag != LUME_SLOT_STR) return NULL;
    *ok = 1;
    return l->items[i].str;
}

int64_t lume_map_at_strict_i(const LumeMap *m, const char *k)
{
    g_index_failed = 0;
    int64_t i = map_find(m, k);
    if (i < 0 || m->vals[i].tag == LUME_SLOT_STR) { g_index_failed = 1; return 0; }
    return m->vals[i].num;
}

double lume_map_at_strict_f(const LumeMap *m, const char *k)
{
    g_index_failed = 0;
    int64_t i = map_find(m, k);
    if (i < 0 || m->vals[i].tag == LUME_SLOT_STR) { g_index_failed = 1; return 0; }
    double d = 0;
    memcpy(&d, &m->vals[i].num, sizeof d);
    return d;
}

/* Same tag dispatch as lume_list_at_strict_ptr(): a key whose value is a
 * string and a key whose value is a container both come back as the i8* the IR
 * already has, and the caller cannot (and need not) tell them apart. */
void *lume_map_at_strict_ptr(const LumeMap *m, const char *k)
{
    g_index_failed = 0;
    g_index_fail_kind = 0;
    int64_t i = map_find(m, k);
    if (i < 0) { g_index_failed = 1; return NULL; }
    LumeSlot sv = m->vals[i];
    if (sv.tag == LUME_SLOT_STR) return (void *)(intptr_t)sv.str;
    if (sv.tag == LUME_SLOT_OBJ) return (void *)(intptr_t)sv.num;
    /* A scalar (int / float / bool) value cannot travel through the i8*
     * pointer accessor the syntax always lowers to. The key exists; the
     * value just is not one this accessor can hand back. Flag it so the
     * message points at get() / a typed binding instead of "no such key". */
    g_index_failed = 1;
    g_index_fail_kind = 1;
    return NULL;
}

const char *lume_map_at_strict_str(const LumeMap *m, const char *k, int *ok)
{
    *ok = 0;
    int64_t i = map_find(m, k);
    if (i < 0 || m->vals[i].tag != LUME_SLOT_STR) return NULL;
    *ok = 1;
    return m->vals[i].str;
}

/* ---------- unified index entry (SPEC 6.2) ----------
 *
 * Both emitters lower `m["k"]` and `l[0]` through these, for one reason: the
 * emitter often cannot know which of the two it is looking at. `m["p"][1]`
 * reads a container out of a map and what comes back is an opaque i8* -- the
 * same pointer a string is -- so there is nothing in the IR to dispatch on.
 *
 * The container knows, though: `kind` sits at the same offset in LumeList and
 * LumeMap, so reading one field off the pointer answers it. That branch lives
 * here, once, rather than being duplicated across two emitters and guessed at
 * each one.
 *
 * Each sets g_index_failed when the read did not happen; the caller checks the
 * flag and calls lume_index_error(). A negative list index counts from the end.
 */

/* The boxed shape of null: an OBJ slot with no payload. Every "absent"
 * answer in the slot readers hands one back, so print() renders the bare
 * word "null" the way the interpreter's null does — a NULL pointer would
 * print the same word but could not be told from a failed read by a
 * caller that wants to keep going (the emitters' strictness check reads
 * g_index_failed, not the pointer). */
static LumeSlot *null_slot_box(void)
{
    LumeSlot *box = rt_alloc(sizeof(LumeSlot));
    memset(box, 0, sizeof *box);
    box->tag = LUME_SLOT_OBJ;
    return box;
}

int lume_is_map(void *c)
{
    return c && ((const LumeList *)c)->kind == LUME_CTR_MAP;
}

int lume_is_list(void *c)
{
    return c && ((const LumeList *)c)->kind == LUME_CTR_LIST;
}

/* The key travels as its own argument in the shape its container needs: an i64
 * for a list index (so `l[0]` emits `i64 0`, not `i8* 0` -- an integer constant
 * spelled as a pointer is rejected by clang), and a char* for a map key. Both are
 * always passed; the unused one is ignored, which is cheaper than two entry
 * points per shape. */
int64_t lume_index_int(void *c, int64_t idx, const char *key)
{
    g_index_failed = 0;
    if (!c) { g_index_failed = 1; return 0; }
    if (((const LumeList *)c)->kind == LUME_CTR_LIST)
        return lume_list_at_strict((const LumeList *)c, idx);
    return lume_map_at_strict_i((const LumeMap *)c, key);
}

double lume_index_float(void *c, int64_t idx, const char *key)
{
    g_index_failed = 0;
    if (!c) { g_index_failed = 1; return 0; }
    if (((const LumeList *)c)->kind == LUME_CTR_LIST)
        return lume_list_at_strict_f((const LumeList *)c, idx);
    return lume_map_at_strict_f((const LumeMap *)c, key);
}

/* The i8* result case: a string element and a nested container are the same
 * pointer in IR, so this dispatches on the slot tag and hands back whichever it
 * is. */
void *lume_index_ptr(void *c, int64_t idx, const char *key)
{
    g_index_failed = 0;
    if (!c) { g_index_failed = 1; return NULL; }
    if (((const LumeList *)c)->kind == LUME_CTR_LIST)
        return lume_list_at_strict_ptr((const LumeList *)c, idx);
    return lume_map_at_strict_ptr((const LumeMap *)c, key);
}

/* The slot-flavoured sibling: `l[0]` / `m["k"]` whose result the emitter
 * types as `any` — a list literal whose elements share no static shape
 * (`[{"a":1},{"a":2}]`), so list_at_fn has no accessor for them and the
 * int/pointer flavours would read the element as one scalar kind: an int
 * read answers 0 for a string field and the raw pointer for a container
 * one, neither of which is the value. This hands back a boxed copy of the
 * slot itself, whatever it holds — exactly what a for-in over the same
 * list gives its loop variable (lume_list_at_slot), and what every
 * downstream reader of an `any` (print, len, get, ==, str) expects.
 *
 * The text emitter used to route an any element through lume_index_int
 * here and then pass the i64 result where an i8* was declared, which
 * assembled into reading the element's integer payload as a pointer: the
 * libLLVM emitter picked lume_index_ptr and got away with the raw
 * container only because the slot readers below tolerate one. An absent
 * element sets the failure flag like its siblings and answers the null
 * slot. */
void *lume_index_slot(void *c, int64_t idx, const char *key)
{
    g_index_failed = 0;
    if (!c) { g_index_failed = 1; return null_slot_box(); }
    if (((const LumeList *)c)->kind == LUME_CTR_LIST) {
        const LumeList *l = (const LumeList *)c;
        if (idx < 0) idx += l->len;
        if (idx < 0 || idx >= l->len) { g_index_failed = 1; return null_slot_box(); }
        LumeSlot *box = rt_alloc(sizeof(LumeSlot));
        *box = l->items[idx];
        return box;
    }
    const LumeMap *m = (const LumeMap *)c;
    int64_t i = map_find(m, key);
    if (i < 0) { g_index_failed = 1; return null_slot_box(); }
    LumeSlot *box = rt_alloc(sizeof(LumeSlot));
    *box = m->vals[i];
    return box;
}


int64_t lume_map_len(const LumeMap *m) { return m ? m->len : 0; }
