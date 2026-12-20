/* Module loader for Lume — multi-file import/export (plan B).
 *
 * One source file = one module, with its own top-level Env and its own export
 * table. The entry script and every module it transitively imports are:
 *   1. parsed,
 *   2. type-checked (dependencies first, so an importer can resolve
 *      `ns.member` against the dependency's export signatures),
 *   3. — unless --check — executed top-level first (dependencies first, each
 *      module exactly once), leaving the entry module's top-level last and its
 *      Env bound as vm->globals.
 *
 * Import resolution is relative to the importing file's directory; paths are
 * canonicalized with realpath(3), which also collapses `a/../b` variants so
 * the module cache keys on one spelling. A module already on the load stack is
 * a cycle — reported as an error. Runtime binding: each N_IMPORT node's path
 * is rewritten to the canonical absolute path here, and the interpreter binds
 * `import "x" as ns` to the dependency's exports Env at statement time.
 */

#include "lume.h"
#include "arena.h"
#include <errno.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <stdlib.h>   /* _fullpath */
#else
#  if defined(__APPLE__)
#    include <mach-o/dyld.h>   /* _NSGetExecutablePath: the std: search path */
#  endif
#endif

/* ---------- file io ---------- */

static char *read_file(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0) { fclose(f); return NULL; }
    rewind(f);
    char *buf = malloc((size_t)n + 1);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n && n != 0) {
        fclose(f); free(buf); return NULL;
    }
    buf[n] = '\0';
    fclose(f);
    if (len_out) *len_out = (size_t)n;
    return buf;
}

/* Unescape the quote-inclusive string token body into a plain C string.
 * Supports the lexer's escape set: \n \t \r \\ \" \0. Returns malloc'd or NULL
 * on a malformed body (no closing quote). */
static char *unescape_path(const char *q, size_t qlen) {
    if (qlen < 2 || q[0] != '"' || q[qlen - 1] != '"') return NULL;
    const char *p = q + 1;
    const char *end = q + qlen - 1;
    char *out = malloc(qlen);
    if (!out) return NULL;
    size_t o = 0;
    while (p < end) {
        if (*p == '\\' && p + 1 < end) {
            switch (p[1]) {
                case 'n': out[o++] = '\n'; p += 2; continue;
                case 't': out[o++] = '\t'; p += 2; continue;
                case 'r': out[o++] = '\r'; p += 2; continue;
                case '0': out[o++] = '\0'; p += 2; continue;
                case '\\': out[o++] = '\\'; p += 2; continue;
                case '"':  out[o++] = '"';  p += 2; continue;
                default:   out[o++] = *p++; continue;
            }
        }
        out[o++] = *p++;
    }
    out[o] = '\0';
    return out;
}

/* ---------- registry ---------- */

Module *loader_find(VM *vm, const char *canon_path) {
    for (int i = 0; i < vm->module_count; i++)
        if (strcmp(vm->modules[i]->path, canon_path) == 0)
            return vm->modules[i];
    return NULL;
}

static int loader_register(VM *vm, Module *m) {
    vm->modules = realloc(vm->modules,
                          sizeof(Module *) * ((size_t)vm->module_count + 1));
    if (!vm->modules) return -1;
    vm->modules[vm->module_count++] = m;
    return 0;
}

static int push_stack(VM *vm, const char *path) {
    vm->load_stack = realloc(vm->load_stack,
                             sizeof(vm->load_stack[0]) * ((size_t)vm->load_depth + 1));
    if (!vm->load_stack) return -1;
    vm->load_stack[vm->load_depth++] = path;
    return 0;
}

static void pop_stack(VM *vm) { vm->load_depth--; }

static bool on_stack(VM *vm, const char *path) {
    for (int i = 0; i < vm->load_depth; i++)
        if (strcmp(vm->load_stack[i], path) == 0) return true;
    return false;
}

/* ---------- path resolution ---------- */

/* dirname of a canonical absolute path (malloc'd). */
static char *path_dirname(const char *path) {
    /* Accept BOTH '/' (POSIX, and the joined paths we build with snprintf)
     * and '\' — because on Windows _fullpath() returns a backslash-separated
     * canonical path. A naive strrchr(path, '/') returned "." on Windows,
     * which made every relative import resolve against the CWD instead of
     * the importing file's directory, so `import "tax.lume"` from
     * examples/modules/app.lume looked in the repo root and failed with
     * "cannot read <root>/tax.lume". */
    const char *sep = NULL;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') sep = p;
    if (!sep) return strdup(".");
    if (sep == path) return strdup("/");
    size_t n = (size_t)(sep - path);
    char *dir = malloc(n + 1);
    memcpy(dir, path, n);
    dir[n] = '\0';
    return dir;
}

/* ---------- std: standard-library imports ---------- */

/* `import "std:stats" as s;` resolves inside a search path instead of against
 * the importing file's directory. This is what lets a program in another
 * checkout (medical-stats, a scratch dir) use lib stats/dist without
 * importing it through a relative path that only works at one nesting depth,
 * and without vendoring a copy of every library.
 *
 * Search order (first hit wins):
 *   1. $LUME_LIB, a PATH-style list — POSIX ':', Windows ';'. Empty entries
 *      are skipped. Entries may shadow the built-in libraries on purpose
 *      (pin a fork, or test a replacement while the caller stays unchanged).
 *   2. <exe_dir>/../lib                     — repo checkout / `make pack`
 *   3. <exe_dir>/../share/lume-core/lib     — install.sh layout
 * Steps 2-3 only ever consult directories that exist, so a checkout does not
 * report the installer's path as "searched".
 *
 * Inside one directory the exact name is tried first, then the name with
 * ".lume" appended, so `std:stats` and `std:stats.lume` both work and a
 * directory's own namespace stays coherent (dir A's stats.lume shadows dir
 * B's bare `stats`, rather than the suffix rule leaking across dirs).
 *
 * Only names are accepted — `std:` may not contain "..", and may not be
 * absolute, so it cannot be used to escape the search path into a file the
 * program was not handed. */

/* Directory holding the running binary, malloc'd, or NULL. The Windows leg
 * lives in os_win32.c because <windows.h>'s TokenType enum collides with this
 * tree's own TokenType type name. */
static char *exe_dir(void) {
#ifdef _WIN32
    char buf[PATH_MAX];
    if (lume_win32_exe_dir(buf, sizeof(buf)) != 0) return NULL;
    char canon[PATH_MAX];
    if (!_fullpath(canon, buf, sizeof(canon))) return NULL;
    return path_dirname(canon);
#else
    char buf[PATH_MAX];
#  if defined(__APPLE__)
    uint32_t size = (uint32_t)sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) != 0) return NULL;
#  else
    ssize_t got = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (got <= 0) return NULL;
    buf[got] = '\0';
#  endif
    char canon[PATH_MAX];
    /* resolve symlinks: a Homebrew-style bin symlink should still find the
     * lib/ next to its real target, and the module cache wants one spelling */
    if (!realpath(buf, canon)) return NULL;
    return path_dirname(canon);
#endif
}

static int dirvec_push(char ***v, int *n, int *cap, const char *d) {
    for (int i = 0; i < *n; i++)
        if (strcmp((*v)[i], d) == 0) return 0;   /* dedupe: repo checkout has
                                                  * exe/../lib and a caller may
                                                  * also list it in LUME_LIB */
    if (*n == *cap) {
        int nc = *cap ? *cap * 2 : 4;
        char **nv = realloc(*v, sizeof(char *) * (size_t)nc);
        if (!nv) return -1;
        *v = nv;
        *cap = nc;
    }
    char *copy = strdup(d);
    if (!copy) return -1;
    (*v)[(*n)++] = copy;
    return 0;
}

/* Canonicalize a candidate directory and push it only if it really is a
 * directory (silently skipping the ones that do not apply to this layout). */
static void dirvec_push_existing(char ***v, int *n, int *cap, const char *d) {
    char canon[PATH_MAX];
#ifdef _WIN32
    if (!_fullpath(canon, d, sizeof(canon))) return;
#else
    if (!realpath(d, canon)) return;
#endif
    struct stat st;
    if (stat(canon, &st) != 0 || !S_ISDIR(st.st_mode)) return;
    dirvec_push(v, n, cap, canon);
}

static void dirvec_free(char **v, int n) {
    for (int i = 0; i < n; i++) free(v[i]);
    free(v);
}

/* Build the std search path. NULL-terminated array of malloc'd strings. */
static char **std_dirs(int *n_out) {
    char **v = NULL;
    int n = 0, cap = 0;
#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    const char *env = getenv("LUME_LIB");
    if (env && *env) {
        const char *p = env;
        for (;;) {
            const char *q = p;
            while (*q && *q != sep) q++;
            if (q > p) {
                char *seg = malloc((size_t)(q - p) + 1);
                if (!seg) break;
                memcpy(seg, p, (size_t)(q - p));
                seg[q - p] = '\0';
                dirvec_push_existing(&v, &n, &cap, seg);
                free(seg);
            }
            if (!*q) break;
            p = q + 1;
        }
    }
    char *ed = exe_dir();
    if (ed) {
        char cand[PATH_MAX];
        snprintf(cand, sizeof(cand), "%s/../lib", ed);
        dirvec_push_existing(&v, &n, &cap, cand);
        snprintf(cand, sizeof(cand), "%s/../share/lume-core/lib", ed);
        dirvec_push_existing(&v, &n, &cap, cand);
        free(ed);
    }
    *n_out = n;
    return v;
}

/* Does `name` contain a ".." path component? Checked before any dir is
 * joined, so `std:../../etc/passwd` is an error rather than a path that
 * happens to exist. */
static int has_parent_component(const char *name) {
    const char *p = name;
    while (*p) {
        while (*p == '/' || *p == '\\') p++;
        const char *start = p;
        while (*p && *p != '/' && *p != '\\') p++;
        if (p - start == 2 && start[0] == '.' && start[1] == '.') return 1;
    }
    return 0;
}

static int ends_with(const char *s, const char *suffix) {
    size_t ls = strlen(s), lf = strlen(suffix);
    return ls >= lf && strcmp(s + ls - lf, suffix) == 0;
}

/* One candidate: <dir>/<name>, canonicalized. NULL unless it is a regular
 * file. */
static char *std_try(const char *dir, const char *name) {
    char joined[PATH_MAX];
    int w = snprintf(joined, sizeof(joined), "%s/%s", dir, name);
    if (w < 0 || (size_t)w >= sizeof(joined)) return NULL;
    char canon[PATH_MAX];
#ifdef _WIN32
    if (!_fullpath(canon, joined, sizeof(canon))) return NULL;
    if (access(canon, F_OK) != 0) return NULL;
#else
    if (!realpath(joined, canon)) return NULL;
#endif
    struct stat st;
    if (stat(canon, &st) != 0 || !S_ISREG(st.st_mode)) return NULL;
    return strdup(canon);
}

/* Resolve a `std:` import body to a canonical absolute path. */
static char *resolve_std(const char *name, char *errbuf, size_t errbuf_size) {
    if (!name[0] || has_parent_component(name) || name[0] == '/' ||
        name[0] == '\\'
#ifdef _WIN32
        || (name[0] && name[1] == ':')
#endif
    ) {
        if (errbuf && errbuf_size)
            snprintf(errbuf, errbuf_size,
                     "bad std import 'std:%s': the standard library is "
                     "addressed by name only (no absolute paths, no '..')",
                     name);
        return NULL;
    }

    int nd = 0;
    char **dirs = std_dirs(&nd);
    const int want_ext = !ends_with(name, ".lume");
    char *hit = NULL;
    for (int i = 0; i < nd && !hit; i++) {
        hit = std_try(dirs[i], name);
        if (!hit && want_ext) {
            char alt[PATH_MAX];
            int w = snprintf(alt, sizeof(alt), "%s.lume", name);
            if (w > 0 && (size_t)w < sizeof(alt)) hit = std_try(dirs[i], alt);
        }
    }

    if (!hit && errbuf && errbuf_size) {
        size_t off = (size_t)snprintf(errbuf, errbuf_size,
                                      "cannot resolve std import 'std:%s'", name);
        for (int i = 0; i < nd && off + 1 < errbuf_size; i++) {
            int w = snprintf(errbuf + off, errbuf_size - off, "%s%s",
                             i == 0 ? "; searched " : ", ", dirs[i]);
            if (w < 0) break;
            off += (size_t)w;
        }
        if (off + 1 < errbuf_size)
            snprintf(errbuf + off, errbuf_size - off, "%s",
                     nd == 0 ? "; no standard-library directory found (set "
                               "LUME_LIB)"
                             : " (set LUME_LIB to add directories)");
    }
    dirvec_free(dirs, nd);
    return hit;
}

/* Resolve a raw import path (relative to `from_dir`) to a canonical absolute
 * path. NULL + message on failure. */
static char *resolve_import(const char *from_dir, const char *rel,
                            char *errbuf, size_t errbuf_size) {
    /* `std:` is the one non-path form: it is a name lookup, so it must not be
     * joined onto from_dir first. */
    if (strncmp(rel, "std:", 4) == 0)
        return resolve_std(rel + 4, errbuf, errbuf_size);
    char joined[PATH_MAX];
    /* An import is absolute if it starts with '/', or (on Windows) with
     * '\' or a drive letter "X:". Without the Windows branch a "C:\..."
     * import would be treated as relative and joined onto from_dir. */
    int abs = (rel[0] == '/')
#ifdef _WIN32
        || (rel[0] == '\\')
        || (((rel[0] >= 'A' && rel[0] <= 'Z') || (rel[0] >= 'a' && rel[0] <= 'z'))
            && rel[1] == ':')
#endif
        ;
    if (abs) {
        snprintf(joined, sizeof(joined), "%s", rel);
    } else {
        snprintf(joined, sizeof(joined), "%s/%s", from_dir, rel);
    }
    char canon[PATH_MAX];
#ifdef _WIN32
    if (!_fullpath(canon, joined, sizeof(canon))) {
        if (errbuf && errbuf_size)
            snprintf(errbuf, errbuf_size, "cannot resolve import '%s': %s",
                     rel, strerror(errno));
        return NULL;
    }
    /* _fullpath only normalizes the path — unlike realpath (POSIX) it does
     * not require the path to exist, so a missing module would sail through
     * to the loader and report "cannot read ..." instead of the resolve
     * error every other platform gives. Mirror realpath by checking. */
    if (access(canon, F_OK) != 0) {
        if (errbuf && errbuf_size)
            snprintf(errbuf, errbuf_size, "cannot resolve import '%s': %s",
                     rel, strerror(errno));
        return NULL;
    }
#else
    if (!realpath(joined, canon)) {
        if (errbuf && errbuf_size)
            snprintf(errbuf, errbuf_size, "cannot resolve import '%s': %s",
                     rel, strerror(errno));
        return NULL;
    }
#endif
    return strdup(canon);
}

/* ---------- module loading ---------- */

static int load_module_impl(VM *vm, const char *path, const char *source_in,
                            char *errbuf, size_t errbuf_size);

/* Collect N_IMPORT statements from a freshly parsed program into the module,
 * rewriting each node's path to its canonical absolute path.
 *
 * `dir` is the directory relative imports resolve against; NULL means the
 * module has no directory (it was loaded from an in-memory source under a
 * `scheme://name` identity), and then only `std:` imports are allowed — a
 * name-keyed module must not be able to pull files off disk relative to
 * whatever the process CWD happens to be. */
static int collect_imports(VM *vm, Module *m, const char *dir,
                           char *errbuf, size_t errbuf_size) {
    (void)vm; /* the loader rewrites import paths before any VM runs */
    for (int i = 0; i < m->prog->as.program.count; i++) {
        Node *s = m->prog->as.program.stmts[i];
        if (s->type != N_IMPORT) continue;
        if (s->is_export) {
            snprintf(errbuf, errbuf_size, "line %zu: cannot 'export' an import",
                     s->line);
            return -1;
        }
        char *raw = unescape_path(s->as.imp.path, strlen(s->as.imp.path));
        if (!raw) {
            snprintf(errbuf, errbuf_size, "line %zu: malformed import path",
                     s->line);
            return -1;
        }
        if (!dir && strncmp(raw, "std:", 4) != 0) {
            snprintf(errbuf, errbuf_size,
                     "line %zu: in-memory module '%s' imports '%s' by path, "
                     "but it has no directory — import it as std:<name>",
                     s->line, m->path, raw);
            free(raw);
            return -1;
        }
        char *canon = resolve_import(dir, raw, errbuf, errbuf_size);
        free(raw);
        if (!canon) return -1;
        /* rewrite the node so the interpreter can find the module. The node
         * borrows canon (no free of the arena-owned raw path — abandoned to
         * the reset); ownership of the malloc'd canon sits with the module's
         * import_paths, freed string by string in loader_free(). */
        s->as.imp.path = canon;
        m->import_paths = realloc(m->import_paths,
                                  sizeof(char *) * ((size_t)m->import_count + 1));
        m->ns_names = realloc(m->ns_names,
                              sizeof(char *) * ((size_t)m->import_count + 1));
        if (!m->import_paths || !m->ns_names) return -1;
        m->import_paths[m->import_count] = canon;
        /* Borrowed, not strdup'd: the parse arena reclaims imp.ns together
         * with the rest of the AST, and loader_free() only frees the two
         * vector shells. Copying here leaked one string per imported module. */
        m->ns_names[m->import_count] = s->as.imp.ns;
        m->import_count++;
    }
    return 0;
}

static Module *module_new(const char *path) {
    Module *m = calloc(1, sizeof(Module));
    if (!m) return NULL;
    m->path = strdup(path);
    return m;
}

/* Load one module. `source_in` non-NULL means the text came from memory (an
 * embedded module under a `scheme://name` identity) instead of a file, and
 * `dir_override` is then NULL — see collect_imports() for what that implies. */
static int load_module_impl(VM *vm, const char *path, const char *source_in,
                            char *errbuf, size_t errbuf_size) {
    Module *found = loader_find(vm, path);
    if (found) {
        if (found->loading) {
            snprintf(errbuf, errbuf_size,
                     "circular import: '%s' imports itself (directly or "
                     "indirectly)", path);
            return -1;
        }
        return 0; /* already loaded (or load already in flight below) */
    }

    if (on_stack(vm, path)) {
        snprintf(errbuf, errbuf_size,
                 "circular import involving '%s'", path);
        return -1;
    }

    Module *m = module_new(path);
    if (!m) { snprintf(errbuf, errbuf_size, "out of memory"); return -1; }

    size_t len = 0;
    /* source_in != NULL: in-memory module (builtin), no file read. */
    char *source = source_in ? strdup(source_in) : read_file(path, &len);
    if (!source) {
        snprintf(errbuf, errbuf_size, "cannot read %s", path);
        free(m->path);
        free(m);
        return -1;
    }
    char perr[512] = {0};
    m->prog = parse_program(source, perr, sizeof(perr));
    free(source);
    if (!m->prog) {
        snprintf(errbuf, errbuf_size, "%s (%s)", perr[0] ? perr : "parse error",
                 path);
        free(m->path);
        free(m);
        return -1;
    }

    if (loader_register(vm, m) != 0) {
        snprintf(errbuf, errbuf_size, "out of memory");
        free(m->path);
        free(m->prog);
        free(m);
        return -1;
    }

    m->loading = true;
    if (push_stack(vm, m->path) != 0) {
        snprintf(errbuf, errbuf_size, "out of memory");
        return -1;
    }

    if (source_in) {
        if (collect_imports(vm, m, NULL, errbuf, errbuf_size) != 0) return -1;
    } else {
        char *dir = path_dirname(m->path);
        if (!dir) { snprintf(errbuf, errbuf_size, "out of memory"); return -1; }
        int rc = collect_imports(vm, m, dir, errbuf, errbuf_size);
        free(dir);
        if (rc != 0) return -1;
    }

    /* depth-first: dependencies load + type-check first */
    for (int i = 0; i < m->import_count; i++) {
        if (load_module_impl(vm, m->import_paths[i], NULL, errbuf,
                             errbuf_size) != 0)
            return -1;
    }

    pop_stack(vm);
    m->loading = false;

    /* type-check this module now that every dependency's export signatures
     * are known (type_check_module resolves imports through vm->modules) */
    if (!type_check_module(m, vm->modules, vm->module_count,
                           m->prog, errbuf, errbuf_size))
        return -1;
    m->typechecked = true;
    return 0;
}

/* Load a module whose text is already in memory — an embedded/builtin module
 * (agent-httpd's `builtin://visits` is the reference consumer). `name` is the
 * module's identity and registry key, so it must carry a scheme and must be
 * stable across runs; it is also what relative imports inside the module are
 * refused against (use `std:<name>` there). Loads + type-checks; execution is
 * the caller's call (loader_exec_module), which is what lets an embedder run
 * builtin modules before or after the entry script. */
int load_module_source(VM *vm, const char *name, const char *source,
                       char *errbuf, size_t errbuf_size) {
    if (!name || !source) {
        snprintf(errbuf, errbuf_size, "load_module_source: missing name/source");
        return -1;
    }
    if (!strstr(name, "://")) {
        snprintf(errbuf, errbuf_size,
                 "load_module_source: name must carry a scheme (e.g. "
                 "'builtin://x'), got '%s' — a bare name would be "
                 "indistinguishable from a file path", name);
        return -1;
    }
    return load_module_impl(vm, name, source, errbuf, errbuf_size);
}

/* ---------- execution (topological, once each) ---------- */

/* forward from interp.c */
void exec_module_top(VM *vm, Module *m);

int loader_exec_module(VM *vm, Module *m, char *errbuf, size_t errbuf_size) {
    for (int i = 0; i < m->import_count; i++) {
        Module *dep = loader_find(vm, m->import_paths[i]);
        if (!dep) {
            snprintf(errbuf, errbuf_size, "internal: module '%s' not loaded",
                     m->import_paths[i]);
            return -1;
        }
        if (loader_exec_module(vm, dep, errbuf, errbuf_size) != 0) return -1;
    }
    if (m->executed) return 0;
    if (!m->env) {
        /* dependency module: fresh top-level Env (parent = entry globals, so
         * builtins stay visible), rooted for the process lifetime via the
         * GC's active-env chain */
        m->env = (Env *)AS_OBJ(make_env(vm, vm->globals));
        m->env->is_boundary = true; /* a module assigning a global/builtin
                                     * name still defines a module local */
        m->env->next_active = vm->active_envs;
        vm->active_envs = m->env;
    }
    if (!m->exports) {
        m->exports = (Env *)AS_OBJ(make_env(vm, NULL));
        m->exports->next_active = vm->active_envs;
        vm->active_envs = m->exports;
    }
    exec_module_top(vm, m);
    if (vm->error) {
        snprintf(errbuf, errbuf_size, "%s", vm->error_msg);
        return -1;
    }
    m->executed = true;
    return 0;
}

/* ---------- teardown ---------- */

void loader_free(VM *vm) {
    for (int i = 0; i < vm->module_count; i++) {
        Module *m = vm->modules[i];
        if (!m) continue;
        /* The AST (m->prog) is arena memory — reclaimed by the
         * arena_reset() below, not per module. The canon import paths are
         * loader-owned mallocs the nodes borrow; ns_names[i] borrows the
         * node's `ns` (arena), so only that vector shell is freed here. */
        free(m->path);
        for (int j = 0; j < m->import_count; j++)
            free(m->import_paths[j]);
        free(m->import_paths);
        free(m->ns_names);
        for (int j = 0; j < m->export_types.count; j++)
            free(m->export_types.names[j]);
        free(m->export_types.names);
        free(m->export_types.types);
        free(m);
    }
    free(vm->modules);
    vm->modules = NULL;
    vm->module_count = 0;
    vm->export_env = NULL;
    /* The AST of every module this VM loaded dies here: one reset reclaims
     * the whole arena (docs/ARENA.md hazard 7 — many trees, one arena; a
     * per-module reclaim would need per-module handles). Only safe because
     * loader_free IS the module-set teardown: no tree outlives it. */
    arena_reset();
}

/* ---------- public entry ---------- */

/* Embedder's injection point: runs after the entry module is bound but before
 * its top level executes, so a builtin module can register its routes first
 * (and the entry script, if it re-registers them, collides loudly instead of
 * silently shadowing). One slot: an embedder with two builtins composes them
 * in one callback. Not cleared by loader_run — it is host configuration, not
 * per-run state. */
static LoaderPreEntryFn g_pre_entry = NULL;

void loader_set_pre_entry(LoaderPreEntryFn fn) { g_pre_entry = fn; }

int loader_run(VM *vm, const char *entry_path, bool check_only,
               char *errbuf, size_t errbuf_size) {
    if (errbuf && errbuf_size) errbuf[0] = '\0';
    /* Per-run reset (P11 audit): a failed exec must not gate the next run.
     * The CLI tears the VM down after one script, but an embedded host can
     * call loader_run twice on the same VM handle — vm->error and the value
     * stack would otherwise survive an aborted exec, and the second run
     * would silently no-op (exec_program stops while vm->error is set). */
    vm->error = false;
    vm->error_msg[0] = '\0';
    vm->stack_count = 0;
    vm->modules = NULL;
    vm->module_count = 0;
    vm->load_stack = NULL;
    vm->load_depth = 0;

    char canon[PATH_MAX];
#ifdef _WIN32
    if (!_fullpath(canon, entry_path, sizeof(canon))) {
#else
    if (!realpath(entry_path, canon)) {
#endif
        if (errbuf && errbuf_size)
            snprintf(errbuf, errbuf_size, "cannot resolve %s: %s", entry_path,
                     strerror(errno));
        return 1;
    }

    if (load_module_impl(vm, canon, NULL, errbuf, errbuf_size) != 0) return 1;
    if (check_only) return 0;

    Module *entry = loader_find(vm, canon);
    /* the entry module's top level IS the program: reuse vm->globals so the
     * builtins seeded by bridge_seed_builtins stay visible */
    entry->env = vm->globals;
    entry->is_entry = true;   /* only its `main()` call sets the exit status */
    if (g_pre_entry && g_pre_entry(vm, errbuf, errbuf_size) != 0) return 1;
    if (loader_exec_module(vm, entry, errbuf, errbuf_size) != 0) return 1;
    return 0;
}
