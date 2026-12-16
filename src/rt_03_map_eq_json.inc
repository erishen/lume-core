/* rt_03_map_eq_json.inc — §11-15 map put/get, equality, map helpers, JSON parser, case builtins
 *
 *  rt.c 的正文片段, 由 rt.c 按顺序 #include (单 TU: static 符号与
 *  include 顺序不变)。改这里等同于改 rt.c, build/rt.o 要重建 —— 见
 *  src/rt_parts.h 与 backend.c 的 backend_build_rt()。
 */

/* ============ 11. Map put / get / accumulate ============ */
static int64_t map_put(LumeMap *m, const char *k, int64_t num, const char *str, int tag)
{
    if (!m) return 0;
    int64_t i = map_find(m, k);
    if (i < 0) {
        if (m->len >= m->cap) map_grow(m);
        i = m->len++;
        /* Key ownership: the map keeps its own copy, because a key that came
         * from a literal is a global constant but one that came from a
         * `put(m, expr, v)` call may be a temporary the IR drops. */
        m->keys[i] = dup_str(k);
    }
    m->vals[i].num = num;
    m->vals[i].str = str;
    m->vals[i].tag = tag;
    return m->len;
}

int64_t lume_map_put_i(LumeMap *m, const char *k, int64_t v) { return map_put(m, k, v, NULL, LUME_SLOT_INT); }
int64_t lume_map_put_b(LumeMap *m, const char *k, int64_t v) { return map_put(m, k, v ? 1 : 0, NULL, LUME_SLOT_BOOL); }
static double slot_float_of(LumeSlot s); /* forward decl (defined in the json parser below) */

int64_t lume_map_put_f(LumeMap *m, const char *k, double v)
{
    int64_t bits;
    memcpy(&bits, &v, sizeof bits);
    return map_put(m, k, bits, NULL, LUME_SLOT_FLOAT);
}
int64_t lume_map_put_s(LumeMap *m, const char *k, const char *v) { return map_put(m, k, 0, v, LUME_SLOT_STR); }

/* Store a nested container as a value -- the map half of lume_list_push_obj.
 * `map_put` is the shared writer; all it needs is the object tag and the
 * pointer in the num field. */
int64_t lume_map_put_obj(LumeMap *m, const char *k, void *v)
{
    return map_put(m, k, (int64_t)(intptr_t)v, NULL, LUME_SLOT_OBJ);
}

/* Store a tagged-any slot's payload as a map field — the ok half of
 * try(fn) when fn returns any. The slot's own tag picks the writer
 * (int/float/string/bool payloads land as scalars, container payloads
 * as obj pointers), mirroring the json object reader's dispatch below
 * (json_value:1326-1332), so the resulting map prints exactly like the
 * interpreter's { ok: <value> }. A null slot, or an OBJ slot with a
 * null payload, stores obj-null. */
int64_t lume_map_put_slot(LumeMap *m, const char *k, const LumeSlot *s)
{
    if (!s) return lume_map_put_obj(m, k, NULL);
    switch (s->tag) {
    case LUME_SLOT_INT:   return lume_map_put_i(m, k, s->num);
    case LUME_SLOT_FLOAT: return lume_map_put_f(m, k, slot_float_of(*s));
    case LUME_SLOT_STR:   return lume_map_put_s(m, k, s->str ? s->str : "");
    case LUME_SLOT_BOOL:  return lume_map_put_b(m, k, s->num);
    case LUME_SLOT_OBJ:   return lume_map_put_obj(m, k, (void *)(intptr_t)s->num);
    default:              return lume_map_put_obj(m, k, NULL);
    }
}


/* get() with the interpreter's default: an absent key yields `dflt`.
 *
 * The read dispatches on the LIVE tag, because a map cell can hold a different
 * numeric kind than the getter's flavour asks for: `get(divide(...), "ok", 0)`
 * asks for an int while the Result's ok is `a / b` -- always a float, since `/`
 * is floating division (SPEC 1.6). This used to answer `vals[i].num` verbatim,
 * i.e. the double's *bit pattern* as an int64: 3.0 read back as
 * 4613937818241073152 and `get(...) == 3` was false in both native lanes while
 * the interpreter compared 3.0 == 3 and answered true. Numeric kinds now
 * convert the way int() would (a float truncates); a string or container cell
 * still reads as 0, which is this typed getter's documented zero. */
int64_t lume_map_get_i(const LumeMap *m, const char *k, int64_t dflt)
{
    int64_t i = map_find(m, k);
    if (i < 0) return dflt;
    switch (m->vals[i].tag) {
    case LUME_SLOT_INT:
    case LUME_SLOT_BOOL:  return m->vals[i].num;
    case LUME_SLOT_FLOAT: return (int64_t)slot_float_of(m->vals[i]);
    default:              return 0;   /* STR, OBJ/null: the typed read's zero */
    }
}
/* Read a nested container back out. Returns null for an absent key or one that
 * does not hold a container -- the caller hands the result straight to another
 * container helper or to a printer, both of which take a null pointer as an
 * empty container. This is what makes `get(m, k, { x: 1 })` and a nested read
 * work: the getter has to give back a pointer, not the int/float/string the
 * other three return.
 *
 * The third parameter exists only so the call site can pass a default the way
 * it does for every other flavour (get() picks its getter from the default's
 * type). A container default is never stored -- an absent key reads as null,
 * which the container helpers already treat as empty. */
void *lume_map_get_obj(const LumeMap *m, const char *k, void *dflt)
{
    (void)dflt;
    int64_t i = map_find(m, k);
    if (i < 0 || m->vals[i].tag != LUME_SLOT_OBJ) return NULL;
    return (void *)(intptr_t)m->vals[i].num;
}

/* try()'s err slot is a string when a recoverable error fired and a null obj
 * when it did not; it reads back through lume_map_get_slot below, which boxes
 * the live tag. (A raw-payload getter used to serve it -- lume_map_get_any --
 * but the codegen typed its answer as a container, so str(r.err) parsed the
 * message bytes as a LumeMap header: text backend segfault, libLLVM `null`.
 * The boxed read plus map_get_ty's `any` result type fixes both lanes.) */

/* get(m, k) with no default on a map whose static shape declares no
 * common value type — a str_match row, a json-parsed row, a map literal
 * the scan side could not type. This is the interpreter's dynamic read:
 * the value comes back as whatever the cell holds, which for the native
 * side means a boxed copy of the slot, the same box lume_slot_get_any
 * hands back for an any receiver, so every downstream reader (print,
 * len, get, ==, str) treats the two identically. The typed getters above
 * would answer 0 for a string field and the raw pointer for a container
 * one — `get(str_match("[0-9]+", "a12")[0], "text")` read 0 where the
 * interpreter read "12".
 *
 * An absent key reads as the null slot, which is what the interpreter
 * answers for it (the typed getters answer their flavour's zero, the
 * documented phase-1 difference a three-argument default exists to
 * close). The third parameter exists only so the call site can pass a
 * default the way it does for every other flavour; it is ignored here. */
void *lume_map_get_slot(const LumeMap *m, const char *k, void *dflt)
{
    (void)dflt;
    int64_t i = map_find(m, k);
    if (i < 0) return null_slot_box();
    LumeSlot *box = rt_alloc(sizeof(LumeSlot));
    *box = m->vals[i];
    return box;
}

/* ---- cast accessors: int(m,"k"[,d]) / float(m,"k"[,d]) / str(m,"k"[,d]) /
 * bool(m,"k"[,d]) --
 * The interpreter's value_from_map + native_int / native_float /
 * native_str / native_bool (src/builtins.c). The default applies to an
 * ABSENT key and -- unlike the direct casts -- a found string that does
 * not whole-string parse also falls back to it ("12x" -> dflt, "42" ->
 * 42). A found number converts the way the cast converts; a found BOOL
 * falls back to the default for int/float (the interpreter's IS_NUM is
 * int|float only, so bool lands in native_int's final else) and takes
 * its own truthiness for bool(); a found container falls back for
 * int/float and JSON-renders for str (native_str -> str_of_value). The
 * accessor's answer is always the cast's own type no matter what the
 * field holds, which is why these exist next to the typed getters
 * above: no single lume_map_get_* can express it. */
int64_t lume_bi_bool_obj(const void *p); /* defined with the bool builtins below */
int64_t lume_map_acc_i(const LumeMap *m, const char *k, int64_t dflt)
{
    int64_t i = map_find(m, k);
    if (i < 0) return dflt;
    switch (m->vals[i].tag) {
    case LUME_SLOT_INT:   return m->vals[i].num;
    case LUME_SLOT_STR: {
        const char *s = m->vals[i].str;
        char *end = NULL;
        if (s && *s) {
            long long v = strtoll(s, &end, 10);
            if (end && end != s && *end == '\0') return (int64_t)v;
        }
        return dflt;
    }
    case LUME_SLOT_FLOAT: return (int64_t)slot_float_of(m->vals[i]);
    default:              return dflt;   /* BOOL, null and containers: the interpreter's else */
    }
}

double lume_map_acc_f(const LumeMap *m, const char *k, double dflt)
{
    int64_t i = map_find(m, k);
    if (i < 0) return dflt;
    switch (m->vals[i].tag) {
    case LUME_SLOT_INT:   return (double)m->vals[i].num;
    case LUME_SLOT_STR: {
        const char *s = m->vals[i].str;
        char *end = NULL;
        if (s && *s) {
            double v = strtod(s, &end);
            if (end && end != s && *end == '\0') return v;
        }
        return dflt;
    }
    case LUME_SLOT_FLOAT: return slot_float_of(m->vals[i]);
    default:              return dflt;   /* BOOL, null and containers */
    }
}

/* str(m, "k"[, d]): a found scalar serializes exactly as str() of that
 * value would (the interpreter's native_str -> str_of_value); a found
 * container JSON-renders (str_of_value -> json_append_value), which is
 * the one shape the typed getters never served — lume_rt_to_json_obj
 * renders it here with print()'s rules, the same bytes the three
 * backends were swept to agree on. A null is an OBJ slot with no
 * payload and renders the bare word "null".
 *
 * The default arrives pre-serialized: the emitters run the default
 * expression through the same str() conversion the direct call would
 * use, so this always receives text. A NULL default means the
 * two-argument form, whose absent-key answer is the interpreter's
 * str_of_value(null) — the word "null", not empty text. */
char *lume_map_acc_s(const LumeMap *m, const char *k, const char *dflt)
{
    int64_t i = map_find(m, k);
    if (i < 0) return dup_str(dflt ? dflt : "null");
    switch (m->vals[i].tag) {
    case LUME_SLOT_STR:   return dup_str(m->vals[i].str ? m->vals[i].str : "");
    case LUME_SLOT_INT:   return lume_bi_str_i64(m->vals[i].num);
    case LUME_SLOT_FLOAT: return lume_bi_str_double(slot_float_of(m->vals[i]));
    case LUME_SLOT_BOOL:  return lume_bi_str_bool(m->vals[i].num);
    case LUME_SLOT_OBJ:
        return m->vals[i].num
            ? lume_rt_to_json_obj((const void *)(intptr_t)m->vals[i].num)
            : dup_str("null");
    default:              return dup_str(dflt ? dflt : "null");
    }
}

/* bool(m, "k"[, d]): the interpreter's native_bool -> value_truthy
 * (value.c) of the found value, or of the default when the key is
 * absent. Truthiness is defined for every tag — non-empty string,
 * non-zero number, the bool itself, a non-empty container, null false
 * — so unlike the numeric accessors there is no conversion and no
 * fallback: only the found/absent split. */
int64_t lume_map_acc_b(const LumeMap *m, const char *k, int64_t dflt)
{
    int64_t i = map_find(m, k);
    if (i < 0) return dflt;
    switch (m->vals[i].tag) {
    case LUME_SLOT_STR:   return m->vals[i].str && *m->vals[i].str;
    case LUME_SLOT_BOOL:  return m->vals[i].num != 0;
    case LUME_SLOT_FLOAT: return slot_float_of(m->vals[i]) != 0.0;
    case LUME_SLOT_OBJ:   return lume_bi_bool_obj((const void *)(intptr_t)m->vals[i].num);
    default:              return m->vals[i].num != 0;   /* INT */
    }
}

/* Does this Result hold an error? `?` branches on it right after the call and
 * before the payload is read, which is the order the interpreter uses
 * (interp.c's propagate branch looks for "err" first and only then reads "ok").
 * A Result with neither key -- a callee typed any -- counts as no error, so a
 * loose call keeps working rather than propagating something that is not there. */
int64_t lume_map_has(const LumeMap *m, const char *k)
{
    return map_find(m, k) >= 0;
}

/* Content string equality for the emitters. The interpreter's `==` walks
 * values_equal (strcmp on the bytes), but the emitters spell `==` as an
 * icmp on the two i8* pointers, which only ever agrees by pointer-luck.
 * match's tag dispatch needs the real thing, so it calls this. */
/* ============ 12. Value equality: slot / value / any ============ */
int64_t lume_str_eq(const char *a, const char *b)
{
    if (a == b) return 1;
    if (!a || !b) return 0;
    int64_t na = lume_str_len(a), nb = lume_str_len(b);
    if (na != nb) return 0;
    return na == 0 || memcmp(a, b, (size_t)na) == 0;
}

/* ---- structural equality (SPEC 1.8) ------------------------------------
 * The emitters spell container `==` as a call to lume_value_eq. Before this
 * it was an icmp on the two i8* pointers, which answers false for two maps
 * that hold the same keys — `[1,2] == [1,2]` was false on every backend.
 * LumeList and LumeMap both start with `int64_t len, cap;` and keep their kind
 * tag at the same offset, so one probe tells them apart. */

/* The `kind` field sits after two longs in both container headers. Reading
 * it is only sound for a real container or a dup_str'd string (which is
 * zero-padded to at least 32 bytes, see dup_str) — the emitters only route
 * values here whose static type is a container, or an any that came out of
 * the runtime's own heap. */
static int ctr_kind(const void *p)
{
    if (!p) return -1;
    return *(const int *)((const char *)p + 2 * sizeof(int64_t));
}

/* Is this pointer a boxed LumeSlot* rather than a raw container or a
 * string? A slot's `tag` and a container's `kind` sit at the same offset
 * — both follow two int64 fields — and the two value sets are disjoint
 * (slot tags are 0..4, container kinds 'LI'/'MA'), so one read tells them
 * apart. An `any` value travels either way: json(), for-in and get-on-any
 * hand back a box, an index read hands back the raw container, and
 * lume_any_eq has to compare across both. */
static int ptr_is_slot(const void *p)
{
    if (!p) return 0;
    int t = *(const int *)((const char *)p + 2 * sizeof(int64_t));
    return t == LUME_SLOT_INT || t == LUME_SLOT_FLOAT || t == LUME_SLOT_STR ||
           t == LUME_SLOT_BOOL || t == LUME_SLOT_OBJ;
}

static int is_ctr_kind(int k)
{
    return k == LUME_CTR_LIST || k == LUME_CTR_MAP;
}

int64_t lume_value_eq(void *a, void *b);   /* defined below; slot_eq recurses */

static int64_t slot_eq(const LumeSlot *x, const LumeSlot *y)
{
    if (x->tag != y->tag) return 0;
    switch (x->tag) {
    case LUME_SLOT_INT:
        return x->num == y->num;
    case LUME_SLOT_BOOL:
        /* both sides normalized to 0/1 by the push/put helpers */
        return x->num == y->num;
    case LUME_SLOT_FLOAT: {
        double a, b;
        memcpy(&a, &x->num, sizeof a);
        memcpy(&b, &y->num, sizeof b);
        return a == b;
    }
    case LUME_SLOT_STR:
        return lume_str_eq(x->str, y->str);
    case LUME_SLOT_OBJ:
        return lume_value_eq((void *)(intptr_t)x->num,
                             (void *)(intptr_t)y->num);
    }
    return 0;
}

int64_t lume_value_eq(void *a, void *b)
{
    if (a == b) return 1;            /* same object (also covers null == null) */
    if (!a || !b) return 0;          /* one side null: not equal */
    int ka = ctr_kind(a), kb = ctr_kind(b);
    if (ka != kb || !is_ctr_kind(ka)) return 0;   /* different kinds / opaque */
    if (ka == LUME_CTR_LIST) {
        const LumeList *x = (const LumeList *)a, *y = (const LumeList *)b;
        if (x->len != y->len) return 0;
        for (int64_t i = 0; i < x->len; i++)
            if (!slot_eq(&x->items[i], &y->items[i])) return 0;
        return 1;
    }
    const LumeMap *x = (const LumeMap *)a, *y = (const LumeMap *)b;
    if (x->len != y->len) return 0;
    /* Order-independent, the way map membership works: equal lengths plus
     * every key of one side present in the other pins both key sets. An
     * enum's "$" tag is just another key, so tag and payload both count. */
    for (int64_t i = 0; i < x->len; i++) {
        int64_t j = map_find(y, x->keys[i]);
        if (j < 0) return 0;
        if (!slot_eq(&x->vals[i], &y->vals[j])) return 0;
    }
    return 1;
}

/* `==` where one side is statically `any`. An any is an opaque i8* with
 * no tag of its own, and it may travel as a boxed LumeSlot* (json(),
 * for-in, get-on-any) or as the raw container/string pointer an index
 * read hands back, so each side is first resolved to the value it
 * carries. Two containers then compare structurally (lume_value_eq), two
 * strings by bytes (lume_str_eq — which is what an any holding a string
 * needs, and what the interpreter's values_equal does for the same
 * pair), two scalars by tag and payload, a null payload by null, and
 * anything across those kinds is never equal. */
int64_t lume_any_eq(void *a, void *b)
{
    if (a == b) return 1;
    const LumeSlot *sa = ptr_is_slot(a) ? (const LumeSlot *)a : NULL;
    const LumeSlot *sb = ptr_is_slot(b) ? (const LumeSlot *)b : NULL;
    /* Resolve each side to (tag, payload). A boxed slot carries its own
     * tag; a raw pointer is a container when it says so at the kind
     * offset and a string otherwise (the emitters only ever hand a raw
     * any out as one of those two). */
    int ta, tb;
    void *pa, *pb;
    if (sa) {
        ta = sa->tag;
        pa = (void *)(intptr_t)sa->num;
    } else if (a && is_ctr_kind(ctr_kind(a))) {
        ta = LUME_SLOT_OBJ;
        pa = a;
    } else {
        ta = LUME_SLOT_STR;
        pa = a;                       /* the string itself */
    }
    if (sb) {
        tb = sb->tag;
        pb = (void *)(intptr_t)sb->num;
    } else if (b && is_ctr_kind(ctr_kind(b))) {
        tb = LUME_SLOT_OBJ;
        pb = b;
    } else {
        tb = LUME_SLOT_STR;
        pb = b;
    }
    if (ta != tb) return 0;
    switch (ta) {
    case LUME_SLOT_OBJ:
        /* A null payload on either side is the value null: two nulls are
         * equal, a null never equals a live container. */
        if (!pa || !pb) return pa == pb;
        return lume_value_eq(pa, pb);
    case LUME_SLOT_STR: {
        const char *xa = sa ? (sa->str ? sa->str : "") : (const char *)pa;
        const char *xb = sb ? (sb->str ? sb->str : "") : (const char *)pb;
        return lume_str_eq(xa, xb);
    }
    case LUME_SLOT_INT:
    case LUME_SLOT_BOOL:
        return sa && sb && sa->num == sb->num;
    case LUME_SLOT_FLOAT: {
        if (!sa || !sb) return 0;
        double da, db;
        memcpy(&da, &sa->num, sizeof da);
        memcpy(&db, &sb->num, sizeof db);
        return da == db;
    }
    default:
        return 0;
    }
}

/* any against a scalar literal: box the scalar into a LumeSlot and reuse
 * lume_any_eq's tag-aware comparison. Needed where an untyped value (a
 * json()/sql_query() cell) is compared to a numeric or string literal —
 * the scalar arrives as an IR i64/double/i8* and cannot be handed to
 * lume_any_eq directly, which expects two pointers. */
int64_t lume_any_eq_i64(void *a, int64_t v)
{
    LumeSlot s;
    memset(&s, 0, sizeof s);
    s.tag = LUME_SLOT_INT;
    s.num = v;
    return lume_any_eq(a, &s);
}
int64_t lume_any_eq_f64(void *a, double v)
{
    LumeSlot s;
    memset(&s, 0, sizeof s);
    s.tag = LUME_SLOT_FLOAT;
    memcpy(&s.num, &v, sizeof v);
    return lume_any_eq(a, &s);
}
int64_t lume_any_eq_str(void *a, const char *v)
{
    LumeSlot s;
    memset(&s, 0, sizeof s);
    s.tag = LUME_SLOT_STR;
    s.str = v;
    return lume_any_eq(a, &s);
}

/* ============ 13. Map helpers: len / print ============ */
double lume_map_get_f(const LumeMap *m, const char *k, double dflt)
{
    int64_t i = map_find(m, k);
    if (i < 0) return dflt;
    /* Same live-tag dispatch as lume_map_get_i. This used to memcpy the num
     * field into a double for every non-string cell, so an INT field read back
     * as a denormal (0x4008000000000000 for 3) and a container field read back
     * its pointer as a double. */
    switch (m->vals[i].tag) {
    case LUME_SLOT_FLOAT: return slot_float_of(m->vals[i]);
    case LUME_SLOT_INT:   return (double)m->vals[i].num;
    case LUME_SLOT_BOOL:  return (double)m->vals[i].num;
    default:              return dflt;   /* STR, OBJ/null */
    }
}
const char *lume_map_get_s(const LumeMap *m, const char *k, const char *dflt)
{
    int64_t i = map_find(m, k);
    if (i < 0) return dflt;
    return m->vals[i].tag == LUME_SLOT_STR ? m->vals[i].str : "";
}

const char *lume_map_key_at(const LumeMap *m, int64_t i)
{
    if (!m || i < 0 || i >= m->len) return "";
    return m->keys[i];
}

/* keys() — the interpreter hands back a *list*, so this builds one and the
 * call site treats the result as a list value. */
LumeList *lume_map_keys(const LumeMap *m)
{
    LumeList *l = lume_list_new();
    if (!m) return l;
    for (int64_t i = 0; i < m->len; i++) lume_list_push_s(l, m->keys[i]);
    return l;
}

/* range(stop) / range(start, stop) / range(start, stop, step) — the same
 * double arithmetic the interpreter's native_range() runs, whole values
 * included, so a compiled range prints and iterates exactly like the
 * interpreted one. step == 0 is the interpreter's run-time error. */
LumeList *lume_range(double a, double b, double step)
{
    if (step == 0) {
        fputs("lume: range() step must not be zero\n", stderr);
        exit(1);
    }
    LumeList *l = lume_list_new();
    if (step > 0) {
        for (double v = a; v < b; v += step)
            if (v == (double)(long long)v) lume_list_push_i(l, (long long)v);
            else lume_list_push_f(l, v);
    } else {
        for (double v = a; v > b; v += step)
            if (v == (double)(long long)v) lume_list_push_i(l, (long long)v);
            else lume_list_push_f(l, v);
    }
    return l;
}

int64_t lume_map_print(const LumeMap *m)
{
    /* Same null-value rule as lume_list_print: a null map value prints
     * "null", while a real empty map (a live lume_map_new pointer) still
     * prints "{}" below. No line ending either — see lume_print_nl. */
    if (!m) return emit("null");
    /* Same opaque-i8* guard as lume_list_print: a string the emitter could
     * not type (map value types are not tracked) looks like a map here but is
     * not one. Printing it as a map would dereference string bytes as slots. */
    if (m->kind != LUME_CTR_MAP) { fputs("(opaque value)", stdout); return 0; }
    return emit("{") + container_body(m) + emit("}");
}
/* ============ 14. JSON parser (text -> tagged-any tree) ============ */
/* ------------------------------------------------------------------ *
 * JSON parsing (the reverse of slot_to_json): text -> tagged-any tree.
 *
 * The interpreter's json() decodes into GC Values; the native backends
 * have no GC, so this builds the same shape out of rt objects — a
 * LumeSlot per value, maps and lists as rt containers, string bytes
 * copied via dup_str. Number rules match the interpreter exactly: a
 * JSON number with no '.', 'e' or 'E' becomes an INT slot, anything
 * else a FLOAT slot. \uXXXX escapes (including surrogate pairs) decode
 * to UTF-8. A parse failure fills errbuf with "json parse error" plus
 * the byte offset, so a later native try() path can surface the same
 * text the interpreter prints.
 * ------------------------------------------------------------------ */

typedef struct { const char *p; char err[128]; } JsonSt;

static void js_ws(JsonSt *st)
{
    while (*st->p == ' ' || *st->p == '\t' || *st->p == '\n' || *st->p == '\r')
        st->p++;
}

/* Decode one JSON string starting at the opening quote into b. Returns
 * a pointer just past the closing quote, or NULL on malformed input.
 * Caller NUL-terminates via b.p[b.len] (jb_putc keeps cap > len). */
static const char *json_read_string(const char *p, JsonBuf *b)
{
    if (*p != '"') return NULL;
    p++;
    while (*p != '"') {
        if (!*p) return NULL;
        if (*p == '\\') {
            p++;
            switch (*p) {
                case 'n': jb_putc(b, '\n'); p++; break;
                case 't': jb_putc(b, '\t'); p++; break;
                case 'r': jb_putc(b, '\r'); p++; break;
                case 'b': jb_putc(b, '\b'); p++; break;
                case 'f': jb_putc(b, '\f'); p++; break;
                case '/': jb_putc(b, '/');  p++; break;
                case '\\': jb_putc(b, '\\'); p++; break;
                case '"': jb_putc(b, '"');  p++; break;
                case 'u': {
                    unsigned long cp = 0;
                    if (p[1] == 0 || p[2] == 0 || p[3] == 0 || p[4] == 0) return NULL;
                    for (int i = 1; i <= 4; i++) {
                        char c = p[i];
                        cp <<= 4;
                        if (c >= '0' && c <= '9') cp |= (unsigned)(c - '0');
                        else if (c >= 'a' && c <= 'f') cp |= (unsigned)(c - 'a' + 10);
                        else if (c >= 'A' && c <= 'F') cp |= (unsigned)(c - 'A' + 10);
                        else return NULL;
                    }
                    p += 5;
                    if (cp >= 0xD800 && cp <= 0xDBFF && p[0] == '\\' && p[1] == 'u') {
                        unsigned long lo = 0;
                        for (int i = 2; i <= 5; i++) {
                            char c = p[i];
                            lo <<= 4;
                            if (c >= '0' && c <= '9') lo |= (unsigned)(c - '0');
                            else if (c >= 'a' && c <= 'f') lo |= (unsigned)(c - 'a' + 10);
                            else if (c >= 'A' && c <= 'F') lo |= (unsigned)(c - 'A' + 10);
                            else return NULL;
                        }
                        if (lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            p += 6;
                        }
                    }
                    if (cp < 0x80) jb_putc(b, (char)cp);
                    else if (cp < 0x800) {
                        jb_putc(b, (char)(0xC0 | (cp >> 6)));
                        jb_putc(b, (char)(0x80 | (cp & 0x3F)));
                    } else if (cp < 0x10000) {
                        jb_putc(b, (char)(0xE0 | (cp >> 12)));
                        jb_putc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
                        jb_putc(b, (char)(0x80 | (cp & 0x3F)));
                    } else {
                        jb_putc(b, (char)(0xF0 | (cp >> 18)));
                        jb_putc(b, (char)(0x80 | ((cp >> 12) & 0x3F)));
                        jb_putc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
                        jb_putc(b, (char)(0x80 | (cp & 0x3F)));
                    }
                    break;
                }
                default:
                    return NULL;
            }
        } else {
            jb_putc(b, *p);
            p++;
        }
    }
    return p + 1;
}

/* The num field of a FLOAT slot holds the double's bits (map_put_f and
 * slot_emit both rely on this), so reading one back is a memcpy. */
static double slot_float_of(LumeSlot s)
{
    double d = 0;
    memcpy(&d, &s.num, sizeof d);
    return d;
}

/* Parse one JSON value into a slot. On failure st->err is set and the
 * slot is a zeroed INT — callers must check st->err before using it.
 * Containers built on the way to a failure are intentionally not freed:
 * the error paths are rare, and the interpreter's vm_pop only drops the
 * stack reference, not the tree. A future lume_slot_free will own them. */
static LumeSlot json_value(JsonSt *st)
{
    LumeSlot s;
    memset(&s, 0, sizeof s);
    js_ws(st);
    char c = *st->p;

    if (c == '{') {
        st->p++;
        LumeMap *m = lume_map_new();
        js_ws(st);
        if (*st->p == '}') { st->p++; s.tag = LUME_SLOT_OBJ; s.num = (int64_t)(intptr_t)m; return s; }
        while (true) {
            js_ws(st);
            if (*st->p != '"') { snprintf(st->err, sizeof st->err, "expected object key"); break; }
            JsonBuf k = { 0, 0, 0 };
            const char *after = json_read_string(st->p, &k);
            if (k.p) k.p[k.len] = '\0';
            if (!after) { snprintf(st->err, sizeof st->err, "bad object key"); free(k.p); break; }
            st->p = after;
            js_ws(st);
            if (*st->p != ':') { snprintf(st->err, sizeof st->err, "expected ':'"); free(k.p); break; }
            st->p++;
            LumeSlot v = json_value(st);
            if (st->err[0]) { free(k.p); break; }
            const char *key = k.p ? k.p : "";
            switch (v.tag) {
            case LUME_SLOT_INT:   lume_map_put_i(m, key, v.num); break;
            case LUME_SLOT_FLOAT: lume_map_put_f(m, key, slot_float_of(v)); break;
            case LUME_SLOT_STR:   lume_map_put_s(m, key, v.str ? v.str : ""); break;
            case LUME_SLOT_BOOL:  lume_map_put_b(m, key, v.num); break;
            case LUME_SLOT_OBJ:   lume_map_put_obj(m, key, (void *)(intptr_t)v.num); break;
            }
            free(k.p);
            js_ws(st);
            if (*st->p == ',') { st->p++; continue; }
            if (*st->p == '}') { st->p++; break; }
            snprintf(st->err, sizeof st->err, "expected ',' or '}' in object");
            break;
        }
        if (st->err[0]) { s.tag = LUME_SLOT_INT; return s; }
        s.tag = LUME_SLOT_OBJ; s.num = (int64_t)(intptr_t)m;
        return s;
    }

    if (c == '[') {
        st->p++;
        LumeList *l = lume_list_new();
        js_ws(st);
        if (*st->p == ']') { st->p++; s.tag = LUME_SLOT_OBJ; s.num = (int64_t)(intptr_t)l; return s; }
        while (true) {
            LumeSlot v = json_value(st);
            if (st->err[0]) break;
            switch (v.tag) {
            case LUME_SLOT_INT:   lume_list_push_i(l, v.num); break;
            case LUME_SLOT_FLOAT: lume_list_push_f(l, slot_float_of(v)); break;
            case LUME_SLOT_STR:   lume_list_push_s(l, v.str ? v.str : ""); break;
            case LUME_SLOT_BOOL:  lume_list_push_b(l, v.num); break;
            case LUME_SLOT_OBJ:   lume_list_push_obj(l, (void *)(intptr_t)v.num); break;
            }
            js_ws(st);
            if (*st->p == ',') { st->p++; continue; }
            if (*st->p == ']') { st->p++; break; }
            snprintf(st->err, sizeof st->err, "expected ',' or ']' in array");
            break;
        }
        if (st->err[0]) { s.tag = LUME_SLOT_INT; return s; }
        s.tag = LUME_SLOT_OBJ; s.num = (int64_t)(intptr_t)l;
        return s;
    }

    if (c == '"') {
        JsonBuf b = { 0, 0, 0 };
        const char *after = json_read_string(st->p, &b);
        if (!after) { snprintf(st->err, sizeof st->err, "bad string"); free(b.p); return s; }
        st->p = after;
        if (b.p) b.p[b.len] = '\0';
        s.tag = LUME_SLOT_STR;
        s.str = dup_str(b.p ? b.p : "");
        free(b.p);
        return s;
    }

    if (c == '-' || (c >= '0' && c <= '9')) {
        const char *q = st->p;
        int is_int = 1;
        if (*q == '-') q++;
        if (*q == '-') is_int = 0;   /* "--" is malformed, not a number */
        while (*q >= '0' && *q <= '9') q++;
        if (*q == '.' || *q == 'e' || *q == 'E') is_int = 0;
        char *end = NULL;
        if (is_int) {
            long long iv = strtoll(st->p, &end, 10);
            if (end == st->p) { snprintf(st->err, sizeof st->err, "bad number"); return s; }
            st->p = end;
            s.tag = LUME_SLOT_INT; s.num = iv;
        } else {
            double d = strtod(st->p, &end);
            if (end == st->p) { snprintf(st->err, sizeof st->err, "bad number"); return s; }
            st->p = end;
            s.tag = LUME_SLOT_FLOAT;
            memcpy(&s.num, &d, sizeof d);
        }
        return s;
    }

    if (strncmp(st->p, "true", 4) == 0)  { st->p += 4; s.tag = LUME_SLOT_BOOL; s.num = 1; return s; }
    if (strncmp(st->p, "false", 5) == 0) { st->p += 5; s.tag = LUME_SLOT_BOOL; s.num = 0; return s; }
    if (strncmp(st->p, "null", 4) == 0)  { st->p += 4; s.tag = LUME_SLOT_OBJ; s.num = 0; return s; }

    snprintf(st->err, sizeof st->err, "unexpected character");
    return s;
}

/* Parse a full JSON document into a tagged-any tree. Returns a malloc'd
 * root slot on success, NULL on failure with "json parse error (at
 * offset N)" in errbuf — the same message shape the interpreter's
 * json() surfaces. The tree is malloc'd throughout and currently lives
 * for the whole process (a future lume_slot_free will own it, see the
 * note at lume_list_new's error path); a long-lived host embedding the
 * runtime should free slot trees once the ownership API lands. */
LumeSlot *lume_json_parse(const char *src, char *errbuf, size_t errbuf_size)
{
    JsonSt st;
    st.p = src ? src : "";
    st.err[0] = '\0';
    LumeSlot root = json_value(&st);
    if (st.err[0]) {
        if (errbuf && errbuf_size)
            snprintf(errbuf, errbuf_size, "json parse error (at offset %td)", st.p - src);
        return NULL;
    }
    LumeSlot *box = rt_alloc(sizeof(LumeSlot));
    *box = root;
    return box;
}

/* str() on a tagged-any value: serialize the slot tree the way the
 * interpreter's str() does. slot_to_json already implements every case
 * — scalars unquoted (INT via %lld, FLOAT via %g, BOOL via
 * true/false), strings kept with their quotes and escapes, containers
 * as JSON, the null obj slot as the bare word null. The interpreter
 * prints root maps and lists as compact JSON, so a boxed root slot
 * serializes identically. Returns malloc'd; caller frees. */
char *lume_slot_str(const LumeSlot *s)
{
    if (!s) return dup_str("null");
    JsonBuf b = { 0, 0, 0 };
    slot_to_json(&b, *s);
    jb_putc(&b, '\0');
    return jb_take(&b);
}

/* str() on a boxed slot in a scalar position (str(j["k"])): the
 * interpreter's str() of a string value is the bare string, while a
 * *container* still serializes as compact JSON (strings inside it keep
 * their quotes). slot_to_json is the container path; only a top-level
 * string slot is unquoted here. Caller frees. */
char *lume_slot_str_scalar(const LumeSlot *s)
{
    if (!s) return dup_str("null");
    if (s->tag == LUME_SLOT_STR)
        return lume_dup_str(s->str ? s->str : "");
    JsonBuf b = { 0, 0, 0 };
    slot_to_json(&b, *s);
    jb_putc(&b, '\0');
    return jb_take(&b);
}

/* ------------------------------------------------------------------ *
 * String tools and scalar helpers (interpreter parity, 2026-10-21).
 *
 * The interpreter's implementations live in builtins_str.c / builtins.c /
 * builtins_math.c; these are the native-runtime counterparts the two
 * compile backends lower onto. Same contracts, plain scalars only:
 *   - case mapping is ASCII-only, exactly like the interpreter's
 *     native_upper/lower/capitalize (non-ASCII bytes pass through);
 *   - split/substr are byte-based, and substr's negative start counts
 *     from the end;
 *   - replace/join keep the interpreter's 16 MiB result ceiling;
 *   - str_match/regex are POSIX ERE findall over the same 10-slot
 *     regmatch_t window, yielding [{text, index, groups}] maps;
 *   - int("42")/float("1.5") parse a leading number like the
 *     interpreter's atoll/atof on the direct (non-accessor) path — a
 *     non-numeric string reads as 0;
 *   - bool(x) is value_truthy: null -> false, "" -> false, 0 -> false,
 *     an empty list/map -> false, everything else -> true.
 * ------------------------------------------------------------------ */

/* Result ceiling shared with replace()/join() in the interpreter. */
#define LUME_STR_CAP ((size_t)16u << 20)

static char *case_map(const char *s, int dir)
{
    if (!s) return dup_str("");
    size_t n = (size_t)lume_str_len(s);
    char *p = lume_alloc_str(s, n);        /* copy, then map in place */
    if (!p) return NULL;
    for (size_t i = 0; i < n; i++) {
        char c = p[i];
        if (dir > 0 && c >= 'a' && c <= 'z') c = (char)(c - 32);
        else if (dir < 0 && c >= 'A' && c <= 'Z') c = (char)(c + 32);
        p[i] = c;
    }
    return p;
}

char *lume_bi_upper(const char *s) { return case_map(s, 1); }
char *lume_bi_lower(const char *s) { return case_map(s, -1); }

/* capitalize(s): first ASCII char uppercased, the rest untouched (the
 * interpreter does NOT lowercase the tail). */
char *lume_bi_capitalize(const char *s)
{
    if (!s) return dup_str("");
    char *p = case_map(s, 0);
    if (p && p[0] >= 'a' && p[0] <= 'z') p[0] = (char)(p[0] - 32);
    return p;
}

static int rt_is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
           c == '\f' || c == '\v';
}

char *lume_bi_trim(const char *s)
{
    if (!s) return dup_str("");
    size_t n = (size_t)lume_str_len(s), a = 0;
    while (a < n && rt_is_space(s[a])) a++;
    size_t b = n;
    while (b > a && rt_is_space(s[b - 1])) b--;
    return lume_alloc_str(s + a, b - a);
}

/* contains(s, sub): an empty sub is contained in everything, like the
 * interpreter's native_contains. */
