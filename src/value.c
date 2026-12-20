#include "lume.h"
#include <ctype.h>  /* lume_env_size: suffix parsing */
#include <stdio.h>
#include <stdlib.h>
#if defined(__GLIBC__)
#include <malloc.h> /* malloc_trim: return swept pages to the OS */
#endif

/* OBJ_SQLTX finalizer (builtins_sql.c is the only TU that knows sqlite3).
 * Declared here because obj_release has to call it; the definition is
 * compiled only when the Makefile probe found libsqlite3. */
#if HAVE_SQLITE
extern void sql_tx_finalize(Obj *o);
#endif

/* Object heap (mark-sweep GC), string/map/list/function values, environments,
 * and the JSON <-> Value bridge (tool arguments come in as JSON; tool results
 * and the `json()`/`stringify()` builtins go the other way).
 *
 * GC discipline: every evaluation leaves its result on the VM value stack, so
 * temporaries are always rooted; map_set/env_set re-root their inputs for the
 * duration of their own allocations. The heap is a singly-linked list of Obj
 * blocks; strings keep their bytes inline (Obj + payload). */

/* 返回类型必须是 char * 而不是 const char *:字符串字节内联在 Obj 后面,
 * 那一块是可写的(make_string 就地写 len 个字节再补一个 NUL)。早先写成
 * const 返回,唯一的写入点 make_string 就得靠两处强制转换绕过 —— -Wcast-qual
 * 直接报在上面,而且这种「为了过编译而加的转换」会掩盖真正的 const 违规:
 * 谁哪天真把某个不可变常量塞进 OBJ_STRING,那两处转换不会替他报错。 */
char *obj_string(Obj *o) { return (char *)(o + 1); }
size_t obj_string_len(Obj *o) { return o->as.str.len; }

/* 从环境读一个字节数：纯字节或带 K/M/G 后缀（1M = 1048576，大小写不敏感）。
 * 未设/空/解析不了返回 def，显式 0 返回 0（调用方读作「关」）。
 *
 * 与宿主的 lang/value.c 是同一套语义，故意逐字对齐：LUME_GC_CEILING /
 * LUME_GC_REQUEST_BYTES 在两边必须是同一个意思，否则同一份部署参数换一个
 * 二进制行为就变了。 */
size_t lume_env_size(const char *name, size_t def) {
    const char *v = getenv(name);
    if (!v || !*v) return def;
    while (*v == ' ') v++;
    if (*v < '0' || *v > '9') return def;
    size_t n = 0;
    while (*v >= '0' && *v <= '9') {
        size_t next = n * 10 + (size_t)(*v - '0');
        if (next < n) return def; /* overflow: ignore the setting */
        n = next;
        v++;
    }
    while (*v == ' ') v++;
    size_t mul = 1;
    switch (tolower((unsigned char)*v)) {
        case 'k': mul = 1024; break;
        case 'm': mul = 1024 * 1024; break;
        case 'g': mul = (size_t)1024 * 1024 * 1024; break;
        default: mul = 1; break;
    }
    if (mul > 1) v++;
    while (*v == ' ' || *v == 'b') v++;
    if (*v) return def; /* trailing garbage: ignore the setting */
    if (n > (size_t)-1 / mul) return def;
    return n * mul;
}

/* ---------- GC ---------- */

/* GC threshold ceiling. The threshold doubles after every collection to
 * amortise mark-sweep cost, but the old ceiling was 1GB — on a long-lived
 * worker RSS therefore ratcheted towards that ceiling even though the live
 * heap is only a few MB, because swept pages go back to the allocator rather
 * than to the OS (musl keeps them; there is no malloc_trim). That is exactly
 * how a blog worker climbed into its cgroup limit. 16MB keeps collections
 * cheap (live heap ~2-6MB) while bounding peak RSS: measured on a 2-worker
 * blog, 32MB plateaued at ~100MB RSS and 16MB at ~63MB, both flat after
 * ~240 requests, with no measurable latency change. */
/* 上限值在 lume.h 里（LUME_GC_THRESHOLD_CEILING），vm_stats() 也读它。 */

Obj *gc_alloc(VM *vm, ObjType type, size_t extra) {
    /* A value-derived `extra` (e.g. a string length from an untrusted source)
     * must never let `sizeof(Obj) + extra` wrap a size_t and hand calloc a
     * far-too-small buffer. Both this overflow and a plain calloc failure go
     * through vm_oom(): OOM is fatal by policy, so there is no degraded value
     * for a caller to mishandle. `(size_t)-1` is the portable SIZE_MAX. */
    if (extra > (size_t)-1 - sizeof(Obj))
        vm_oom("gc_alloc: size overflow");
    size_t total = sizeof(Obj) + extra;
    /* Same trigger as before, spelled without an addend that can wrap:
     * `bytes_allocated + total > gc_threshold`. */
    if (total > vm->gc_threshold ||
        vm->bytes_allocated > vm->gc_threshold - total)
        gc_collect(vm);
    /* The calloc result used to be written to unconditionally, so an allocation
     * failure was a store through NULL — and because `bytes_allocated += total`
     * sat *above* it, the failure also left the counter inflated by bytes that
     * were never taken. Note the counter is "allocated since the last
     * collection" (gc_collect resets it to 0), so the collect above erases the
     * old pre-increment anyway: adding after success is both accurate and
     * keeps the trigger point identical. */
    Obj *obj = calloc(1, total);
    if (!obj) vm_oom("gc_alloc");
    vm->bytes_allocated += total;
    obj->type = type;
    obj->next = vm->objs;
    vm->objs = obj;
    return obj;
}

char *gc_strdup(VM *vm, const char *s, size_t n) {
    /* `n + 1` wrapping would hand malloc(0) and then memcpy n bytes into it —
     * the same class of bug gc_alloc guards above, and reachable from any
     * caller that passes a length rather than a C string. */
    if (n + 1 < n) vm_oom("gc_strdup: length overflow");
    char *copy = malloc(n + 1);
    if (!copy) vm_oom("gc_strdup");
    if (n) memcpy(copy, s, n);
    copy[n] = '\0';
    if (vm->bytes_allocated > vm->gc_threshold) gc_collect(vm);
    return copy;
}

char *gc_cstr(VM *vm, const char *s) { return gc_strdup(vm, s, strlen(s)); }

/* ---------- the one escape table ---------- */

/* Shared by the interpreter (string literals) and the lexer (interpolated
 * segments). The native backends call it too, before handing a literal to the
 * IR emitters: irbuf_emit_ir_string only escapes for the IR's own syntax, so
 * without this pass `"a\nb"` printed four characters natively while the
 * interpreter printed a newline — a three-way split nobody had noticed because
 * only builtins-test (interpreter-only) exercised escapes at all. */
char *lume_unescape(const char *s, size_t n, size_t *out_len) {
    char *buf = malloc(n + 1);
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == '\\' && i + 1 < n) {
            i++;
            switch (s[i]) {
                case 'n': buf[w++] = '\n'; break;
                case 't': buf[w++] = '\t'; break;
                case 'r': buf[w++] = '\r'; break;
                case '0': buf[w++] = '\0'; break;
                case '\\': buf[w++] = '\\'; break;
                case '"': buf[w++] = '"'; break;
                default: buf[w++] = s[i]; break;
            }
        } else {
            buf[w++] = c;
        }
    }
    buf[w] = '\0';
    if (out_len) *out_len = w;
    return buf;
}

/* ---------- marking ---------- */

static void mark_value(Value v);
static void mark_obj(Obj *o);
static void obj_release(Obj *o);

static void mark_value(Value v) {
    if (IS_OBJ(v)) mark_obj(AS_OBJ(v));
}

static void mark_obj(Obj *o) {
    if (!o || o->is_marked) return;
    o->is_marked = true;
    switch (o->type) {
        case OBJ_STRING:
        case OBJ_NATIVE:
            break;
        case OBJ_MAP:
            for (int i = 0; i < o->as.map.count; i++)
                mark_value(o->as.map.vals[i]);
            break;
        case OBJ_LIST:
            for (int i = 0; i < o->as.list.count; i++)
                mark_value(o->as.list.items[i]);
            break;
        case OBJ_FUNC:
            if (o->as.fn.closure) mark_obj((Obj *)o->as.fn.closure);
            break;
        case OBJ_ENV: {
            Env *e = (Env *)o;
            if (e->parent) mark_obj((Obj *)e->parent);
            if (e->next_active) mark_obj((Obj *)e->next_active);
            for (int i = 0; i < e->vars.count; i++)
                mark_value(e->vars.vals[i]);
            break;
        }
        case OBJ_SQLTX:
            /* The sqlite3 handle is not a GC object; nothing to mark. The
             * connection's lifetime is the object's (finalized on release). */
            break;
    }
}

void gc_collect(VM *vm) {
    vm->gc_collections++;
    /* Roots: value stack, global env, the dynamic env chain, bridge tables,
     * the server config map, and a pending `return` value. */
    for (int i = 0; i < vm->stack_count; i++) mark_value(vm->stack[i]);
    if (vm->globals) mark_obj((Obj *)vm->globals);
    for (Env *e = vm->active_envs; e; e = e->next_active) mark_obj((Obj *)e);
    if (vm->server_config) mark_obj(vm->server_config);
    if (vm->argv) mark_obj(vm->argv);       /* CLI script args (see VM.argv) */
    if (vm->session_table) mark_obj(vm->session_table); /* serve() sessions */
    mark_value(vm->default_handler);
    for (int i = 0; i < vm->route_count; i++)
        mark_value(vm->routes[i].handler);
    for (int i = 0; i < vm->tool_count; i++)
        mark_value(vm->tool_records[i].handler);
    mark_value(vm->call_result);

    Obj **link = &vm->objs;
    while (*link) {
        Obj *o = *link;
        if (!o->is_marked) {
            *link = o->next;
            /* The heap's own strings (gc_cstr'd native/fn names, map and env
             * keys, list items) live on malloc rather than inline, so dropping
             * the header alone would strand them. Skipping this on the reclaim
             * path — and only doing it at teardown — leaked everything the
             * collector had swept over the whole run; only the check-only legs
             * exercised a big enough heap to show it under LSan. */
            obj_release(o);
            free(o);
        } else {
            o->is_marked = false;
            link = &o->next;
        }
    }
    vm->bytes_allocated = 0;
    if (vm->gc_threshold < LUME_GC_THRESHOLD_CEILING) vm->gc_threshold *= 2;
    if (vm->gc_threshold > LUME_GC_THRESHOLD_CEILING) vm->gc_threshold = LUME_GC_THRESHOLD_CEILING;
#if defined(__GLIBC__)
    /* Hand swept pages back to the OS. Without this, a long-lived worker's
     * RSS ratchets upward even though the live heap stays flat: each SSR
     * render allocates megabytes of transient strings; after the sweep glibc
     * parks those freed chunks on its free lists and never returns the pages
     * (they are interleaved with live objects, so the top-of-heap trim never
     * fires). Measured: an article page leaks ~5 MiB/request of *reclaimed*
     * memory this way — 54 requests took a 2-worker blog container from
     * ~30 MiB to 151 MiB RSS while the live heap stayed at ~0.8 MiB, and the
     * growth is linear until the cgroup limit OOM-kills the worker. A single
     * malloc_trim(0) after each collection returns the free pages; GC runs
     * at most once per gc_threshold (≤16 MiB) of allocation, so the walk is
     * negligible. musl has no malloc_trim and doesn't need it (its allocator
     * madvises freed pages back on its own). */
    malloc_trim(0);
#endif
}

/* ---------- teardown ---------- */

/* Release whatever an Obj owns beyond itself. Byte payloads of strings are
 * inline (obj_string), and ObjFunc.params / ObjFunc.body point into the parse
 * arena (arena_reset's business), so this only covers the heap-side strings and
 * arrays: the gc_strdup'd keys in maps and envs, the key/value vectors, the
 * list vector, and the two gc_cstr'd name fields. */
static void obj_release(Obj *o) {
    switch (o->type) {
    case OBJ_STRING:
        break;              /* payload is inline after the header */
    case OBJ_NATIVE:
        free(o->as.native.name);
        break;
    case OBJ_FUNC:
        free(o->as.fn.name);
        break;              /* params[]/body are the AST's, not ours */
    case OBJ_LIST:
        free(o->as.list.items);
        break;
    case OBJ_MAP:
        for (int i = 0; i < o->as.map.count; i++) free(o->as.map.keys[i]);
        free(o->as.map.keys);
        free(o->as.map.vals);
        break;
    case OBJ_ENV: {
        Env *e = (Env *)o;
        for (int i = 0; i < e->vars.count; i++) free(e->vars.keys[i]);
        free(e->vars.keys);
        free(e->vars.vals);
        break;
    }
    case OBJ_SQLTX:
#if HAVE_SQLITE
        /* A collected transaction handle = rollback + close (SQLite rolls an
         * open transaction back on close anyway; the explicit ROLLBACK keeps
         * the error path honest). Defined in builtins_sql.c, which is the
         * only TU that knows sqlite3. */
        sql_tx_finalize(o);
#else
        /* Stub build: the handle is never created (sql_tx_* report
         * "unavailable"), but the fields are still malloc'd by gc_strdup on
         * any path that does build one — free them so LSan stays clean. */
        free(o->as.sqltx.path);
        free(o->as.sqltx.last_err);
#endif
        break;
    }
}

void vm_free(VM *vm) {
    if (!vm) return; /* vm_free(NULL) is a no-op, so callers need no branch */
    /* Route records own three strdup'd strings each (bridge_define_route). */
    for (int i = 0; i < vm->route_count; i++) {
        free(vm->routes[i].method);
        free(vm->routes[i].path);
        free(vm->routes[i].label);
        vm->routes[i].method = NULL;
        vm->routes[i].path = NULL;
        vm->routes[i].label = NULL;
    }
    vm->route_count = 0;

    vm->globals = NULL;
    vm->active_envs = NULL;
    vm->server_config = NULL;
    vm->default_handler = val_null();
    vm->call_result = val_null();
    vm->stack_count = 0;

    /* The heap: everything still linked is, by definition, unreachable
     * (gc_collect() already reclaimed the rest), so the whole chain goes
     * without a mark pass. */
    Obj *o = vm->objs;
    vm->objs = NULL;
    while (o) {
        Obj *next = o->next;
        obj_release(o);
        free(o);
        o = next;
    }
    free(vm->load_stack);
    vm->load_stack = NULL;
    vm->load_depth = 0;
}

/* ---------- value constructors ---------- */

Value make_string(VM *vm, const char *s, size_t n) {
    /* `n + 1` must not wrap a size_t: a length of (size_t)-1 would otherwise
     * shrink the allocation to `sizeof(Obj)` and turn the memcpy below into an
     * out-of-bounds write. Fatal by policy, same as every other allocation. */
    size_t need = n + 1;
    if (need < n) vm_oom("make_string: length overflow");
    Obj *obj = gc_alloc(vm, OBJ_STRING, need);
    obj->as.str.len = n;
    if (n) memcpy(obj_string(obj), s, n);
    obj_string(obj)[n] = '\0';
    return val_obj(obj);
}

Value make_string_cstr(VM *vm, const char *s) {
    return make_string(vm, s, strlen(s));
}

/* Every constructor here is total on success: allocation failure exits via
 * vm_oom(), so none of them can hand back a null Value. That is what makes the
 * 86 `AS_OBJ(make_*())` call sites safe without individual null checks — and
 * why `val_obj(NULL)` (a VAL_OBJ tag with a null pointer, which slips past both
 * `v == null` and `IS_OBJ(v)`) can never reach a caller. See OOM policy in
 * docs/DEVELOPMENT.md. */
Value make_map(VM *vm) {
    return val_obj(gc_alloc(vm, OBJ_MAP, sizeof(KVPair)));
}
Value make_list(VM *vm) {
    return val_obj(gc_alloc(vm, OBJ_LIST, sizeof(ObjList)));
}

Value make_func(VM *vm, const char *name, char **params, int arity,
                int required, void **defaults, void *body, Env *closure) {
    Obj *o = gc_alloc(vm, OBJ_FUNC, sizeof(ObjFunc));
    o->as.fn.name = gc_cstr(vm, name);
    o->as.fn.params = params;
    o->as.fn.arity = arity;
    o->as.fn.required = required;
    o->as.fn.defaults = defaults;
    o->as.fn.body = body;
    o->as.fn.closure = closure;
    return val_obj(o);
}

Value make_native(VM *vm, const char *name, NativeFn fn) {
    Obj *o = gc_alloc(vm, OBJ_NATIVE, sizeof(ObjNative));
    o->as.native.name = gc_cstr(vm, name);
    o->as.native.fn = fn;
    return val_obj(o);
}

Value make_env(VM *vm, Env *parent) {
    Env *e = (Env *)gc_alloc(vm, OBJ_ENV, sizeof(Env) - sizeof(Obj));
    e->parent = parent;
    e->next_active = NULL;
    e->is_boundary = false;
    return val_obj((Obj *)e);
}

/* ---------- map / env access ---------- */

/* A fresh map with the same keys (copied) and values (shared). The copy is
 * shallow on purpose: `{ p with y := 3 }` replaces one slot, and nested
 * containers stay shared exactly as they do in Lean — and the mark-sweep GC
 * keeps a shared child alive through either map, so no refcount is needed.
 * The caller must have `src` rooted when calling: the single gc_alloc below
 * may collect, and everything after it is plain malloc (no GC trigger). */
Obj *map_shallow_copy(VM *vm, Obj *src) {
    Obj *dst = gc_alloc(vm, OBJ_MAP, 0);
    dst->as.map.count = 0;
    dst->as.map.cap = src->as.map.count;
    dst->as.map.keys = NULL;
    dst->as.map.vals = NULL;
    if (dst->as.map.cap) {
        dst->as.map.keys = malloc(sizeof(char *) * (size_t)dst->as.map.cap);
        dst->as.map.vals = malloc(sizeof(Value) * (size_t)dst->as.map.cap);
    }
    for (int i = 0; i < src->as.map.count; i++) {
        dst->as.map.keys[i] = strdup(src->as.map.keys[i]);
        dst->as.map.vals[i] = src->as.map.vals[i];
    }
    dst->as.map.count = src->as.map.count;
    return dst;
}

static int map_find(Obj *map, const char *key) {
    for (int i = 0; i < map->as.map.count; i++)
        if (strcmp(map->as.map.keys[i], key) == 0) return i;
    return -1;
}

Value map_get(VM *vm, Obj *map, const char *key, int *found) {
    (void)vm;
    int i = map_find(map, key);
    if (found) *found = (i >= 0);
    return (i >= 0) ? map->as.map.vals[i] : val_null();
}

/* map_set re-roots both inputs so a GC triggered by the key strdup can never
 * collect the map object or the stored value. */
void map_set(VM *vm, Obj *map, const char *key, Value v) {
    vm_push(vm, val_obj((Obj *)map));
    vm_push(vm, v);
    int i = map_find(map, key);
    if (i >= 0) {
        map->as.map.vals[i] = v;
    } else {
        if (map->as.map.count == map->as.map.cap) {
            map->as.map.cap = map->as.map.cap ? map->as.map.cap * 2 : 8;
            map->as.map.keys = realloc(map->as.map.keys,
                                       sizeof(char *) * (size_t)map->as.map.cap);
            map->as.map.vals = realloc(map->as.map.vals,
                                       sizeof(Value) * (size_t)map->as.map.cap);
        }
        map->as.map.keys[map->as.map.count] = gc_cstr(vm, key);
        map->as.map.vals[map->as.map.count] = v;
        map->as.map.count++;
    }
    vm_pop(vm);
    vm_pop(vm);
}

void env_set(VM *vm, Env *env, const char *name, Value v) {
    vm_push(vm, val_obj((Obj *)env));
    vm_push(vm, v);
    for (int i = 0; i < env->vars.count; i++) {
        if (strcmp(env->vars.keys[i], name) == 0) {
            env->vars.vals[i] = v;
            vm_pop(vm);
            vm_pop(vm);
            return;
        }
    }
    if (env->vars.count == env->vars.cap) {
        env->vars.cap = env->vars.cap ? env->vars.cap * 2 : 8;
        env->vars.keys = realloc(env->vars.keys,
                                 sizeof(char *) * (size_t)env->vars.cap);
        env->vars.vals = realloc(env->vars.vals,
                                 sizeof(Value) * (size_t)env->vars.cap);
    }
    env->vars.keys[env->vars.count] = gc_cstr(vm, name);
    env->vars.vals[env->vars.count] = v;
    env->vars.count++;
    vm_pop(vm);
    vm_pop(vm);
}

/* Remove the innermost binding of name in THIS env (no parent walk). The
 * key is a bare gc_strdup malloc — not GC-tracked, and obj_release only
 * frees the keys still in vars — so the slot must be freed here before the
 * memmove drops it. Leaving it stranded leaked 7 bytes per block-exit
 * delete: native-consistency.lume's for-body `let rgsum2` runs env_del on
 * each of its 4 iterations, and LSan reported exactly "Direct leak of
 * 28 byte(s) in 4 object(s)". */
void env_del(Env *env, const char *name) {
    for (int i = 0; i < env->vars.count; i++) {
        if (strcmp(env->vars.keys[i], name) == 0) {
            free(env->vars.keys[i]);
            memmove(&env->vars.keys[i], &env->vars.keys[i + 1],
                    sizeof(char *) * (size_t)(env->vars.count - i - 1));
            memmove(&env->vars.vals[i], &env->vars.vals[i + 1],
                    sizeof(Value) * (size_t)(env->vars.count - i - 1));
            env->vars.count--;
            return;
        }
    }
}

Value env_get(Env *env, const char *name, int *found) {
    for (Env *e = env; e; e = e->parent) {
        for (int i = 0; i < e->vars.count; i++) {
            if (strcmp(e->vars.keys[i], name) == 0) {
                if (found) *found = 1;
                return e->vars.vals[i];
            }
        }
    }
    if (found) *found = 0;
    return val_null();
}

/* ---------- truthiness / numbers ---------- */

bool value_truthy(Value v) {
    if (IS_NULL(v)) return false;
    if (IS_BOOL(v)) return AS_BOOL(v);
    if (IS_NUM(v)) return AS_NUM(v) != 0.0;
    if (IS_OBJ(v)) {
        Obj *o = AS_OBJ(v);
        if (o->type == OBJ_STRING) return o->as.str.len > 0;
        if (o->type == OBJ_LIST) return o->as.list.count > 0;
        if (o->type == OBJ_MAP) return o->as.map.count > 0;
        return true;
    }
    return false;
}

static bool value_eq(Value a, Value b) {
    /* int and float are distinct runtime tags but comparable values: the type
     * checker widens int to float (type_compat), so `1 == 1.0` has to stay
     * true. Compare on the widest common representation instead of bailing on
     * the tag mismatch — but keep two ints exact rather than dragging them
     * through double, which is the whole point of the i64 split. */
    if (IS_NUM(a) && IS_NUM(b)) {
        if (IS_INT(a) && IS_INT(b)) return AS_INT(a) == AS_INT(b);
        return AS_NUM(a) == AS_NUM(b);
    }
    if (a.type != b.type) return false;
    switch (a.type) {
        case VAL_NULL: return true;
        case VAL_BOOL: return AS_BOOL(a) == AS_BOOL(b);
        case VAL_INT: return AS_INT(a) == AS_INT(b);
        case VAL_FLOAT: return AS_NUM(a) == AS_NUM(b);
        case VAL_OBJ: {
            Obj *x = AS_OBJ(a), *y = AS_OBJ(b);
            if (x == y) return true;   /* identity covers func/native/env */
            if (x->type != y->type) return false;
            if (x->type == OBJ_STRING) {
                return x->as.str.len == y->as.str.len &&
                       memcmp(obj_string(x), obj_string(y), x->as.str.len) == 0;
            }
            /* Structural equality for containers (SPEC 1.8). Lists compare
             * length then element-wise; maps compare key count then every key
             * of one side against the other — order-independent, the way map
             * membership works. Enums are maps with a "$" key, so tag and
             * payload all fall out of the map case; structs are named maps
             * and the name does not participate. Recursion depth is bounded
             * only by the data: cyclic structures are not buildable through
             * the language, same caveat as print(). */
            if (x->type == OBJ_LIST) {
                if (x->as.list.count != y->as.list.count) return false;
                for (int i = 0; i < x->as.list.count; i++)
                    if (!value_eq(x->as.list.items[i], y->as.list.items[i]))
                        return false;
                return true;
            }
            if (x->type == OBJ_MAP) {
                if (x->as.map.count != y->as.map.count) return false;
                for (int i = 0; i < x->as.map.count; i++) {
                    int j = map_find(y, x->as.map.keys[i]);
                    if (j < 0) return false;
                    if (!value_eq(x->as.map.vals[i], y->as.map.vals[j]))
                        return false;
                }
                return true;
            }
            return false;
        }
    }
    return false;
}

bool values_equal(Value a, Value b) { return value_eq(a, b); }

/* ---------- JSON encoding (Value -> sbuf) ---------- */

static void json_escape(void *sbufp, const char *s, size_t n) {
    sbuf *b = sbufp;
    sb_chr(b, '"');
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '"': sb_str(b, "\\\""); break;
            case '\\': sb_str(b, "\\\\"); break;
            case '\n': sb_str(b, "\\n"); break;
            case '\t': sb_str(b, "\\t"); break;
            case '\r': sb_str(b, "\\r"); break;
            case '\b': sb_str(b, "\\b"); break;
            case '\f': sb_str(b, "\\f"); break;
            default:
                if (c < 0x20) {
                    char esc[7];
                    snprintf(esc, sizeof(esc), "\\u%04x", c);
                    sb_str(b, esc);
                } else {
                    sb_chr(b, (char)c);
                }
        }
    }
    sb_chr(b, '"');
}

void json_append_value(VM *vm, void *sbufp, Value v) {
    sbuf *b = sbufp;
    if (IS_NULL(v)) { sb_str(b, "null"); return; }
    if (IS_BOOL(v)) { sb_str(b, AS_BOOL(v) ? "true" : "false"); return; }
    if (IS_NUM(v)) {
        char buf[64];
        /* JSON keeps the exact integer too — an int serialized through a
         * double would round past 2^53, so json() of a large id would not
         * round-trip. */
        if (IS_INT(v))
            snprintf(buf, sizeof(buf), "%lld", AS_INT(v));
        else
            snprintf(buf, sizeof(buf), "%g", AS_NUM(v));
        sb_str(b, buf);
        return;
    }
    Obj *o = AS_OBJ(v);
    switch (o->type) {
        case OBJ_STRING:
            json_escape(b, obj_string(o), obj_string_len(o));
            break;
        case OBJ_MAP:
            sb_chr(b, '{');
            for (int i = 0; i < o->as.map.count; i++) {
                if (i) sb_chr(b, ',');
                json_escape(b, o->as.map.keys[i], strlen(o->as.map.keys[i]));
                sb_chr(b, ':');
                json_append_value(vm, b, o->as.map.vals[i]);
            }
            sb_chr(b, '}');
            break;
        case OBJ_LIST:
            sb_chr(b, '[');
            for (int i = 0; i < o->as.list.count; i++) {
                if (i) sb_chr(b, ',');
                json_append_value(vm, b, o->as.list.items[i]);
            }
            sb_chr(b, ']');
            break;
        default:
            sb_str(b, "null");
            break;
    }
}

/* ---------- JSON decoding (text -> Value) ---------- */

typedef struct {
    const char *p;
    char err[160];
} JsonState;

static void js_skip_ws(JsonState *st) {
    while (*st->p == ' ' || *st->p == '\t' || *st->p == '\n' || *st->p == '\r')
        st->p++;
}

/* Read a JSON string at *p into out. Handles \uXXXX (with surrogate pairs,
 * emitting UTF-8). Returns token position after the closing quote. */
static const char *json_read_string(const char *p, sbuf *out) {
    if (*p != '"') return NULL;
    p++;
    while (*p != '"') {
        if (!*p) return NULL;
        if (*p == '\\') {
            p++;
            switch (*p) {
                case 'n': sb_chr(out, '\n'); p++; break;
                case 't': sb_chr(out, '\t'); p++; break;
                case 'r': sb_chr(out, '\r'); p++; break;
                case 'b': sb_chr(out, '\b'); p++; break;
                case 'f': sb_chr(out, '\f'); p++; break;
                case '/': sb_chr(out, '/'); p++; break;
                case '\\': sb_chr(out, '\\'); p++; break;
                case '"': sb_chr(out, '"'); p++; break;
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
                    /* handle low surrogate after a high surrogate */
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
                    /* emit UTF-8 */
                    if (cp < 0x80) sb_chr(out, (char)cp);
                    else if (cp < 0x800) {
                        sb_chr(out, (char)(0xC0 | (cp >> 6)));
                        sb_chr(out, (char)(0x80 | (cp & 0x3F)));
                    } else if (cp < 0x10000) {
                        sb_chr(out, (char)(0xE0 | (cp >> 12)));
                        sb_chr(out, (char)(0x80 | ((cp >> 6) & 0x3F)));
                        sb_chr(out, (char)(0x80 | (cp & 0x3F)));
                    } else {
                        sb_chr(out, (char)(0xF0 | (cp >> 18)));
                        sb_chr(out, (char)(0x80 | ((cp >> 12) & 0x3F)));
                        sb_chr(out, (char)(0x80 | ((cp >> 6) & 0x3F)));
                        sb_chr(out, (char)(0x80 | (cp & 0x3F)));
                    }
                    break;
                }
                default:
                    return NULL;
            }
        } else {
            sb_chr(out, *p);
            p++;
        }
    }
    return p + 1;
}

/* Parse one JSON value. On success pushes it onto the VM stack. */
static void json_value(VM *vm, JsonState *st);

static void json_value(VM *vm, JsonState *st) {
    js_skip_ws(st);
    char c = *st->p;

    if (c == '{') {
        st->p++;
        vm_push(vm, make_map(vm));
        js_skip_ws(st);
        if (*st->p == '}') { st->p++; return; }
        while (true) {
            js_skip_ws(st);
            if (*st->p != '"') { snprintf(st->err, sizeof(st->err), "expected object key"); return; }
            sbuf key = {0};
            const char *after = json_read_string(st->p, &key);
            if (!after) { snprintf(st->err, sizeof(st->err), "bad object key"); free(key.p); return; }
            st->p = after;
            js_skip_ws(st);
            if (*st->p != ':') { snprintf(st->err, sizeof(st->err), "expected ':'"); free(key.p); return; }
            st->p++;
            json_value(vm, st);
            if (st->err[0]) { free(key.p); return; }
            Value v = vm_pop(vm);
            Obj *map = AS_OBJ(vm->stack[vm->stack_count - 1]);
            map_set(vm, map, key.p ? key.p : "", v);
            free(key.p);
            js_skip_ws(st);
            if (*st->p == ',') { st->p++; continue; }
            if (*st->p == '}') { st->p++; return; }
            snprintf(st->err, sizeof(st->err), "expected ',' or '}' in object");
            return;
        }
    }

    if (c == '[') {
        st->p++;
        vm_push(vm, make_list(vm));
        js_skip_ws(st);
        if (*st->p == ']') { st->p++; return; }
        while (true) {
            json_value(vm, st);
            if (st->err[0]) return;
            Value v = vm_pop(vm);
            Obj *list = AS_OBJ(vm->stack[vm->stack_count - 1]);
            if (list->as.list.count == list->as.list.cap) {
                list->as.list.cap = list->as.list.cap ? list->as.list.cap * 2 : 8;
                list->as.list.items = realloc(list->as.list.items,
                                              sizeof(Value) * (size_t)list->as.list.cap);
            }
            list->as.list.items[list->as.list.count++] = v;
            js_skip_ws(st);
            if (*st->p == ',') { st->p++; continue; }
            if (*st->p == ']') { st->p++; return; }
            snprintf(st->err, sizeof(st->err), "expected ',' or ']' in array");
            return;
        }
    }

    if (c == '"') {
        sbuf s = {0};
        const char *after = json_read_string(st->p, &s);
        if (!after) { snprintf(st->err, sizeof(st->err), "bad string"); free(s.p); return; }
        st->p = after;
        vm_push(vm, make_string(vm, s.p ? s.p : "", s.len));
        free(s.p);
        return;
    }

    if (c == '-' || (c >= '0' && c <= '9')) {
        /* JSON integers (no '.', 'e', 'E') decode as VAL_INT: the `int`
         * MCP schema matches, and 64-bit precision survives. Anything with
         * a fraction or exponent is a float (strtod). */
        const char *q = st->p;
        int is_int = 1;
        if (*q == '-') q++;
        if (*q == '-') is_int = 0;   /* "--" is malformed, not a number */
        while (*q >= '0' && *q <= '9') q++;
        if (*q == '.' || *q == 'e' || *q == 'E') is_int = 0;
        char *end = NULL;
        if (is_int) {
            long long iv = strtoll(st->p, &end, 10);
            if (end == st->p) { snprintf(st->err, sizeof(st->err), "bad number"); return; }
            st->p = end;
            vm_push(vm, val_int(iv));
        } else {
            double d = strtod(st->p, &end);
            if (end == st->p) { snprintf(st->err, sizeof(st->err), "bad number"); return; }
            st->p = end;
            vm_push(vm, val_num(d));
        }
        return;
    }

    if (strncmp(st->p, "true", 4) == 0)  { st->p += 4; vm_push(vm, val_bool(true)); return; }
    if (strncmp(st->p, "false", 5) == 0) { st->p += 5; vm_push(vm, val_bool(false)); return; }
    if (strncmp(st->p, "null", 4) == 0)  { st->p += 4; vm_push(vm, val_null()); return; }

    snprintf(st->err, sizeof(st->err), "unexpected character");
}

/* Parse full JSON text; results in a single value on the stack. */
static void json_parse_value(VM *vm, const char *src, const char **endp,
                             char *errbuf, size_t errbuf_size) {
    JsonState st;
    st.p = src;
    st.err[0] = '\0';
    json_value(vm, &st);
    if (st.err[0]) {
        /* One shared message shape across backends: the native emitters
         * (rt.c lume_json_parse) report "json parse error (at offset N)"
         * without the specific cause; the interpreter mirrors that exactly
         * so try(() => json(...)) captures an identical string everywhere.
         * The specific cause ("expected object key", "unexpected character")
         * stays in st.err for diagnostics only. */
        if (errbuf && errbuf_size)
            snprintf(errbuf, errbuf_size, "json parse error (at offset %td)", st.p - src);
        vm_pop(vm); /* discard partial */
        vm_set_error(vm, "%s", errbuf && errbuf[0] ? errbuf : "json parse error");
        if (endp) *endp = st.p;
        return;
    }
    if (endp) *endp = st.p;
}

/* Public wrapper for the parser/interp: JSON text -> single Value (pushed). */
void json_parse(VM *vm, const char *src, char *errbuf, size_t errbuf_size) {
    json_parse_value(vm, src, NULL, errbuf, errbuf_size);
}