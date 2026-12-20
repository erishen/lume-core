/* tests/loader_hook.c — embedded-module API: load_module_source +
 * loader_exec_module + loader_set_pre_entry.
 *
 * The reference consumer is agent-httpd's `builtin://visits` module (an
 * embedded DSL module that must register its routes BEFORE the entry script).
 * That used to live as a fork inside the host's lang/loader.c, which meant
 * lume-core's loader could never be synced into the host without losing it.
 * These four contracts are what the host now relies on instead:
 *
 *   1. load_module_source() loads + type-checks text that never lived in a
 *      file, under a `scheme://name` identity, without reading the disk;
 *   2. a source module has no directory, so a path import inside it is
 *      refused (rather than silently resolving against the CWD) while `std:`
 *      imports work;
 *   3. loader_set_pre_entry()'s callback runs after the entry module is bound
 *      and before its top level, on every loader_run (it is host config, so
 *      the per-run reset must not drop it) and never in --check mode;
 *   4. a bare name (no scheme) is rejected — it would be indistinguishable
 *      from a path in the module registry.
 *
 * Build: make loader-hook-test   (cc tests/loader_hook.c $(CORE_OBJS))
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#include "../src/lume.h"

static char g_tmpdir[512];
static char g_order[512];

static int write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    int ok = fputs(text, f) >= 0;
    fclose(f);
    return ok ? 0 : -1;
}

/* The builtin module the hook injects: a `std:` import (must resolve) and one
 * print, so the captured stdout proves it ran and ran first. */
static const char *PROBE_SRC =
    "import \"std:stats\" as s;\n"
    "print(\"builtin \" + str(s.stat_mean([2.0, 4.0])));\n";

static int probe_hook(VM *vm, char *err, size_t errsz) {
    if (load_module_source(vm, "builtin://probe", PROBE_SRC, err, errsz) != 0)
        return -1;
    Module *m = loader_find(vm, "builtin://probe");
    if (!m) { snprintf(err, errsz, "probe module not registered"); return -1; }
    return loader_exec_module(vm, m, err, errsz);
}

static int fails = 0;
static void check(int cond, const char *what) {
    if (cond) {
        printf("ok   loader-hook: %s\n", what);
    } else {
        printf("FAIL loader-hook: %s\n", what);
        fails++;
    }
}

/* Run with stdout redirected to `path`, so the injected module's print and the
 * entry script's can be compared in order. POSIX-only redirect (dup/dup2): on
 * Windows the run still happens, just without capture - the ordering check is
 * then skipped rather than faked. */
static int run_captured(VM *vm, const char *entry, bool check_only,
                        const char *path, char *err, size_t errsz) {
#ifndef _WIN32
    fflush(stdout);
    int saved = dup(STDOUT_FILENO);
    if (!freopen(path, "w", stdout)) return -1;
#endif
    int rc = loader_run(vm, entry, check_only, err, errsz);
#ifndef _WIN32
    fflush(stdout);
    dup2(saved, STDOUT_FILENO);
    close(saved);
#endif
    return rc;
}

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    static char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    return buf;
}

int main(void) {
    const char *tmp = getenv("TMPDIR");
    snprintf(g_tmpdir, sizeof(g_tmpdir), "%s", tmp && *tmp ? tmp : "/tmp");
    snprintf(g_order, sizeof(g_order), "%s/lume-loader-hook-%ld.txt", g_tmpdir,
             (long)getpid());

    char entry[600], out[600], err[512] = {0};
    snprintf(entry, sizeof(entry), "%s/lume-loader-hook-entry.lume", g_tmpdir);
    snprintf(out, sizeof(out), "%s/lume-loader-hook-out.txt", g_tmpdir);
    if (write_text(entry, "print(\"entry\");\n") != 0) {
        fprintf(stderr, "FAIL: cannot write fixture\n");
        return 1;
    }

    VM vm;
    vm_init(&vm);
    bridge_init(&vm);

    /* (4) a bare name is refused, before anything is loaded */
    err[0] = '\0';
    int rc_bare = load_module_source(&vm, "visits", "print(1);\n", err,
                                     sizeof err);
    check(rc_bare != 0 && strstr(err, "scheme") != NULL,
          "a name without a scheme is rejected");

    /* (2a) a source module cannot import by path */
    err[0] = '\0';
    char bad_src[256];
    snprintf(bad_src, sizeof(bad_src), "import \"%s/x.lume\" as x;\nprint(1);\n",
             g_tmpdir);
    int rc_path = load_module_source(&vm, "builtin://badpath", bad_src, err,
                                     sizeof err);
    check(rc_path != 0 && strstr(err, "no directory") != NULL,
          "a path import inside an in-memory module is refused");

    /* (3) --check mode must not run the hook; a real run must, and the builtin
     * module's output must come before the entry script's. Each run is wrapped
     * separately: the redirect has to be in place *while* loader_run executes,
     * and the child output is only readable after the flush. */
    loader_set_pre_entry(probe_hook);

    err[0] = '\0';
    int rc_check = run_captured(&vm, entry, true, out, err, sizeof err);
    char *c1 = slurp(out);
    check(rc_check == 0 && (c1 == NULL || strstr(c1, "builtin") == NULL),
          "--check does not run the pre-entry hook");

    err[0] = '\0';
    int rc_run = run_captured(&vm, entry, false, out, err, sizeof err);
    check(rc_run == 0, "run with an injected builtin module succeeds");

    char *c2 = slurp(out);
    check(c2 && strstr(c2, "builtin 3") != NULL && strstr(c2, "entry") != NULL,
          "the builtin module executed and its std: import resolved");
    if (c2) {
        char *b = strstr(c2, "builtin 3"), *e = strstr(c2, "entry");
        check(b && e && b < e, "the hook ran before the entry script's top level");
    }

    /* (3b) the hook survives the per-run reset: a second run fires it again */
    err[0] = '\0';
    int rc_again = run_captured(&vm, entry, false, out, err, sizeof err);
    char *c3 = slurp(out);
    check(rc_again == 0 && c3 && strstr(c3, "builtin 3") != NULL,
          "the hook still fires on a second run of the same VM");

    loader_set_pre_entry(NULL);
    loader_free(&vm);
    vm_free(&vm);
    remove(entry);
    remove(out);

    if (fails) {
        printf("FAIL loader-hook: %d check(s) failed\n", fails);
        return 1;
    }
    printf("ok   loader-hook: embedded modules load, run before entry, and "
           "refuse path imports\n");
    return 0;
}
