#include "lume.h"
#include "arena.h"
#include "backend.h"
#include "codegen.h"          /* codegen_infer_signatures: shared pass */
#include "builtins_internal.h" /* list_push: vm.argv seeding */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <sys/wait.h>
#endif
#include <time.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/event.h>
#endif

/* Lume entry point: parse + type check + interpret a script, then hand the
 * process over to agenthttpd_run() when the script calls run(). */

#ifdef HAVE_LIBLLVM
#include "backend_llvm.h"
#endif

/* Native backends the CLI can ask for. --compile picks the default, which is
 * the libLLVM one when the binary was built with libLLVM (LLVM then verifies
 * the IR shape while it is built); --compile-text is the opt-out. */
enum { NAT_DEFAULT = 0, NAT_LLVM = 1, NAT_TEXT = 2 };

/* Portable directory creation. POSIX mkdir takes a mode; Windows _mkdir takes
 * only the path (mode is ignored). Used by the --compile output dir. */
#ifdef _WIN32
#include <direct.h>
#define lume_mkdir(p) _mkdir(p)
#else
#define lume_mkdir(p) mkdir(p, 0755)
#endif

static void usage(const char *prog);
static int compile_mods(VM *vm, Module *entry, Node ***mods_out,
                        const char ****alias_list_out, int **alias_cnt_out);

/* Append (ns -> module t) to alias_list[t] unless already present. The alias
 * strings are borrowed (entry AST / loader ns_names) and live for the whole
 * compile; only the vector shells are owned here. Returns 0 on success, -1 on
 * allocation failure. Declared at file scope (not a GNU nested function) so
 * the file builds under clang as well as GCC. */
static int add_module_alias(int n, const char ***alias_list, int *alias_cnt,
                            int t, const char *ns)
{
    if (t < 0 || t >= n || !ns) return 0;
    for (int k = 0; k < alias_cnt[t]; k++)
        if (strcmp(alias_list[t][k], ns) == 0) return 0;
    const char **v = realloc(alias_list[t],
                             sizeof(char *) * ((size_t)alias_cnt[t] + 1));
    if (!v) return -1;
    alias_list[t] = v;
    alias_list[t][alias_cnt[t]++] = ns;
    return 0;
}

/* Collect the entry's import modules (dependency order) plus EVERY alias any
 * loaded module uses for each of them — the entry's `as` names AND each
 * module's own imports (a module importing another module and calling its
 * members) — for the multi-file signature / emit passes. Returns the module
 * count (1 = entry only), or -1 on allocation failure; mods_out / alias_list
 * / alias_cnt are allocated here and freed by the caller. */
static int compile_mods(VM *vm, Module *entry, Node ***mods_out,
                        const char ****alias_list_out, int **alias_cnt_out)
{
    int n = vm->module_count;
    (void)entry;   /* modules[0] is the entry; the loader registers it first */
    Node **mods = malloc(sizeof(Node *) * (size_t)n);
    const char ***alias_list = calloc((size_t)n, sizeof(char **));
    int *alias_cnt = calloc((size_t)n, sizeof(int));
    if (!mods || !alias_list || !alias_cnt) {
        free(mods); free(alias_list); free(alias_cnt);
        return -1;
    }
    /* modules[0] is the entry (the loader registers it first); modules[1..]
     * are the imports in dependency order. */
    for (int i = 0; i < n; i++)
        mods[i] = vm->modules[i]->prog;

    int rc = 0;
    for (int m = 0; m < n && rc == 0; m++) {
        Module *mm = vm->modules[m];
        if (!mm || !mm->prog) continue;
        /* The loader keeps each module's imports in ns_names / import_paths
         * (collect_imports); walk them rather than re-scanning N_IMPORT, so
         * module-side imports are covered the same way as the entry's. */
        for (int k = 0; k < mm->import_count; k++) {
            int t = -1;
            for (int j = 0; j < n; j++)
                if (strcmp(mm->import_paths[k], vm->modules[j]->path) == 0)
                    { t = j; break; }
            if (t >= 0 &&
                add_module_alias(n, alias_list, alias_cnt, t,
                                mm->ns_names[k]) != 0) { rc = -1; break; }
        }
    }
    if (rc != 0) {
        for (int i = 0; i < n; i++) free(alias_list[i]);
        free(mods); free(alias_list); free(alias_cnt);
        return -1;
    }
    *mods_out = mods;
    *alias_list_out = alias_list;
    *alias_cnt_out = alias_cnt;
    return n;
}

/* Free the vectors compile_mods allocated: the per-module alias shells and
 * the two top-level arrays. The alias strings are borrowed (entry AST /
 * loader ns_names), so only the shells are freed. */
static void lume_free_aliases(Node **mods, const char ***alias_list,
                              int *alias_cnt, int nmods)
{
    if (alias_list) {
        for (int i = 0; i < nmods; i++) free((void *)alias_list[i]);
        free(alias_list);
    }
    free(alias_cnt);
    free(mods);
}

static void usage(const char *prog) {
    fprintf(stderr,
            "usage: %s [--check|--dump|--watch|--compile|--compile-llvm|--compile-text|--mcp|--lsp] [--no-fs] [--no-net] [--no-pass] [--spawn] <script.lume>\n"
            "  --check   parse + type check (no side effects)\n"
"  --no-fs   runtime filesystem lock: read_file/write_file/files/\n"
"            mkdir/unlink/rename/lock_file fail at runtime instead of touching\n"
"            the disk (also settable as LUME_NO_FS=1)\n"
"  --no-net runtime network lock: http_get() fails instead of\n"
"            opening a socket (also settable as LUME_NO_NET=1)\n"
"  --spawn  allow gated child processes (spawn/proc_read/proc_wait/\n"
"            proc_kill); OFF by default. Also LUME_SPAWN=1. Requires\n"
"            LUME_SPAWN_ALLOW=cmd1,cmd2 — an empty allowlist permits\n"
"            nothing. There is no shell and PATH is never searched:\n"
"            set LUME_SPAWN_ROOT=dir1:dir2 to resolve bare command\n"
"            names inside realpath-checked trusted directories, or put\n"
"            explicit absolute paths in the allowlist. Optional\n"
"            spawn(argv,{input?,env?}) env is a string map; LD_/DYLD_/\n"
"            PATH overrides are refused.\n"
"  --peer   allow peer-to-peer node messaging (peer_send/peer_verify/\n"
"            peer_node/peer_nonce); OFF by default. Also LUME_PEER=1.\n"
"            Shared-HMAC mode: set PEER_SHARED (and optionally\n"
"            PEER_NAME, PEER_SKEW_SECS). Identity modes\n"
"            (PEER_ROOT/PEER_PRIVKEY) are not yet supported in the\n"
"            builtins — use lib/peer.lume for those. The channel is\n"
"            signed but NOT encrypted (lume http_* has no custom CA).\n"
"            Optional replay hardening: set PEER_NONCE_DIR to a writable\n"
"            dir; peer_verify then rejects any nonce it has already seen\n"
"            within 2*PEER_SKEW_SECS+60s (fail-closed on a bad/unwritable\n"
"            table).\n"
"  --delegate allow task delegation to an external HTTP executor\n"
"            (delegate_submit/delegate_observe/delegate_status); OFF\n"
"            by default. Also LUME_DELEGATE=1. Executor contract via\n"
"            env: DELEGATE_EXECUTOR_URL (root, or the submit's executor\n"
"            arg if it is an http(s) URL), DELEGATE_EXECUTOR_SUBMIT\n"
"            (default /exec/submit), DELEGATE_EXECUTOR_STATUS (default\n"
"            /exec/status), DELEGATE_TASK_DIR (default .delegate/),\n"
"            DELEGATE_TOKEN (optional shared token; appended to the\n"
"            submit/observe URLs as a token= query param — the executor\n"
"            must validate it to constitute auth), DELEGATE_KEY (optional\n"
"            record-at-rest key; task records are then ChaCha20-Poly1305\n"
"            encrypted on disk, key = sha256(DELEGATE_KEY)).\n"
"            Task records are plaintext JSON without DELEGATE_KEY —\n"
"            don't delegate secrets unless you set it.\n"
"  --version print version and exit\n"
"  --dump    parse and dump the AST, then exit\n"
#ifdef HAVE_LIBLLVM
            "  --compile     default native path: ast -> IR built through the\n"
            "                libLLVM C API (LLVM checks its shape while building),\n"
            "                lowered by libLLVM itself; keeps <out>.ll alongside\n"
            "  --compile-llvm same as --compile in this build (libLLVM is default)\n"
            "  --compile-text force the text path: ast -> IR text -> clang\n"
            "  --no-pass     skip the libLLVM optimisation pipeline and lower the\n"
            "                IR exactly as it was generated (same as setting\n"
            "                LUME_NO_PASS=1; `make native-bench` times both)\n"
            "  -o PATH       output binary (default out/<stem>)"
#else
            "  --compile     native path: ast -> IR text -> clang\n"
            "  --compile-text same path, spelled out (built without libLLVM)\n"
            "  --compile-llvm refused here: needs libLLVM (rebuild with\n"
            "                LLVM_CONFIG pointing at llvm-config)\n"
            "  --no-pass     no-op here: this build lowers the IR text straight\n"
            "                through clang, so there is no pipeline to skip\n"
            "  -o PATH       output binary (default out/<stem>)"
#endif
            "\n"
            "  --watch   dev hot reload: validate + restart the child on\n"
            "            every edit of <script.lume> (SIGUSR1 = force reload);\n"
            "            invalid edits keep the old process running\n"
            "\n"
            "The script is Lume source: type/struct declarations, server {},\n"
            "route/tool declarations plus expressions with static type\n"
            "checking; this tree has no embedded server: server{} is parsed\n"
            "and kept inert, and a script that calls run() exits non-zero\n",
            prog);
}

static char *read_file(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0) { fclose(f); return NULL; }
    rewind(f);
    char *buf = malloc((size_t)n + 1);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n && n != 0) { fclose(f); free(buf); return NULL; }
    buf[n] = '\0';
    fclose(f);
    if (len_out) *len_out = (size_t)n;
    return buf;
}

/* ---------- --watch: dev hot reload ------------------------------------
 *
 * The serving process cannot swap its VM in place: routes/tools are
 * registered into two pre-fork tables (agent-httpd g_routes + VM routes[])
 * and `g_framework_started` seals registration once run() begins. So hot
 * reload works at process level instead:
 *
 *   parent (watcher)                 child (serving process)
 *   ┌────────────────────┐           ┌──────────────────────┐
 *   │ kqueue(VNODE)/poll │  edit     │ bin/lume <script>    │
 *   │ self-pipe (SIGUSR1)│ ───────►  │  parse+typecheck+run │
 *   │ validate new edit  │           │  agenthttpd_run      │
 *   │ SIGTERM child      │◄───────── │  (graceful shutdown) │
 *   │ fork+exec new child│  ~350ms   └──────────────────────┘
 *   └────────────────────┘  debounce
 *
 * Invalid edits are reported and the old child keeps serving; a valid edit
 * restarts the child (port is freed by the child's graceful shutdown
 * before the next child binds). SIGUSR1 forces the same restart path. */

#ifndef _WIN32   /* --watch needs fork/exec/kqueue, unavailable on Windows */

#define WATCH_POLL_MS       500
#define WATCH_DEBOUNCE_MS   350
#define WATCH_STOP_GRACE_MS 3000

static volatile sig_atomic_t g_watch_quit = 0;
static volatile sig_atomic_t g_watch_usr1 = 0;
static int g_watch_pipe[2] = {-1, -1};

static void watch_signal(int sig) {
    if (sig == SIGUSR1) g_watch_usr1 = 1;
    else g_watch_quit = 1;
    if (g_watch_pipe[1] >= 0) {
        ssize_t w = write(g_watch_pipe[1], "x", 1);
        (void)w;
    }
}

/* Hand a finished VM's whole object graph back. Order is deliberate:
 *   loader_free()  drops the modules; arena_reset() clears the parse arena
 *                  (the AST), which is what ObjFunc/ObjNative bodies point
 *                  into;
 *   vm_free()      empties the GC heap and the strdup'd route records;
 *   type_release_all() sweeps the Type graph shared by the AST, the checker
 *                  scopes and the module export tables.
 * Exposed as one function so no exit path can forget a step. */
static void vm_teardown(VM *vm) {
    loader_free(vm);
    vm_free(vm);
    type_release_all();
}

/* parse + type check without running; err[] gets the first failure. Goes
 * through the module loader so scripts with `import` validate correctly
 * (dependencies type-checked, cycle detection active). Each validation is
 * now released — see vm_teardown. */
static bool watch_validate(const char *script, char *err, size_t errsz) {
    VM vm;
    vm_init(&vm);
    bridge_init(&vm);
    bool ok = loader_run(&vm, script, true, err, errsz) == 0;
    vm_teardown(&vm);
    return ok;
}

static void file_sig(const char *path, struct timespec *mtime, long long *size) {
    struct stat st;
    if (stat(path, &st) != 0) { mtime->tv_sec = -1; *size = -1; return; }
#ifdef __APPLE__
    *mtime = st.st_mtimespec;
#else
    mtime->tv_sec = st.st_mtim.tv_sec;
    mtime->tv_nsec = st.st_mtim.tv_nsec;
#endif
    *size = (long long)st.st_size;
}

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* SIGTERM, wait up to WATCH_STOP_GRACE_MS, escalate to SIGKILL. */
static void stop_child(pid_t child) {
    if (child <= 0) return;
    kill(child, SIGTERM);
    int status = 0;
    long long deadline = now_ms() + WATCH_STOP_GRACE_MS;
    for (;;) {
        pid_t r = waitpid(child, &status, WNOHANG);
        if (r == child) return;
        if (now_ms() >= deadline) break;
        usleep(50 * 1000);
    }
    kill(child, SIGKILL);
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) { }
}

static pid_t start_child(const char *argv0, const char *script) {
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) { perror("[watch] fork"); return -1; }
    if (pid == 0) {
        /* child: fresh address space via exec; watcher fds must not leak */
        if (g_watch_pipe[0] >= 0) close(g_watch_pipe[0]);
        if (g_watch_pipe[1] >= 0) close(g_watch_pipe[1]);
        execl(argv0, argv0, script, (char *)NULL);
        fprintf(stderr, "[watch] exec %s failed: %s\n", argv0, strerror(errno));
        _exit(127);
    }
    printf("[watch] server child pid=%d (script=%s)\n", pid, script);
    fflush(stdout);
    return pid;
}

static int run_watch(const char *argv0, const char *script) {
    struct timespec sigmask_mtime;
    long long sigsize = -1;
    file_sig(script, &sigmask_mtime, &sigsize);
    if (sigsize < 0) {
        fprintf(stderr, "lume: cannot read %s\n", script);
        return 1;
    }

    char err[512] = {0};
    if (!watch_validate(script, err, sizeof(err))) {
        fprintf(stderr, "lume: %s\n", err);
        return 1;
    }

    if (pipe(g_watch_pipe) != 0) { perror("[watch] pipe"); return 1; }
    fcntl(g_watch_pipe[0], F_SETFL, O_NONBLOCK);
    fcntl(g_watch_pipe[1], F_SETFL, O_NONBLOCK);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = watch_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGUSR1, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    int kq = -1, watch_fd = -1;
#if defined(__APPLE__)
    kq = kqueue();
    if (kq >= 0) {
        struct kevent ev;
        EV_SET(&ev, (uintptr_t)g_watch_pipe[0], EVFILT_READ, EV_ADD, 0, 0, NULL);
        kevent(kq, &ev, 1, NULL, 0, NULL);
        watch_fd = open(script, O_RDONLY | O_EVTONLY);
        if (watch_fd >= 0) {
            EV_SET(&ev, (uintptr_t)watch_fd, EVFILT_VNODE,
                   EV_ADD | EV_CLEAR, NOTE_WRITE | NOTE_DELETE | NOTE_RENAME |
                                     NOTE_EXTEND | NOTE_ATTRIB,
                   0, NULL);
            kevent(kq, &ev, 1, NULL, 0, NULL);
        }
    }
#endif

    printf("[watch] watching %s (SIGUSR1 = force reload, Ctrl+C = stop)\n",
           script);
    fflush(stdout);

    pid_t child = start_child(argv0, script);
    long long last_change = now_ms();
    long long last_restart = 0;
    long long last_msg = 0;
    int pending = 0;

    while (!g_watch_quit) {
        /* 1) file content changed? (ground truth: stat, not just events —
         *    editors rename/replace the inode under us) */
        struct timespec mt;
        long long sz;
        file_sig(script, &mt, &sz);
        if (sz >= 0 && (mt.tv_sec != sigmask_mtime.tv_sec ||
                        mt.tv_nsec != sigmask_mtime.tv_nsec || sz != sigsize)) {
            sigmask_mtime = mt;
            sigsize = sz;
            last_change = now_ms();
            pending = 1;
        }

        /* 2) act on a pending change / SIGUSR1 (debounced) */
        long long now = now_ms();
        if ((pending || g_watch_usr1) && now - last_change >= WATCH_DEBOUNCE_MS &&
            now - last_restart >= WATCH_DEBOUNCE_MS) {
            g_watch_usr1 = 0;
            pending = 0;
            last_change = now;
            if (!watch_validate(script, err, sizeof(err))) {
                if (now - last_msg > 2000) {
                    fprintf(stderr,
                            "[watch] invalid edit, old server keeps running:\n"
                            "  %s\n", err);
                    last_msg = now;
                }
            } else {
                stop_child(child);
                last_restart = now_ms();
                child = start_child(argv0, script);
            }
        }

        /* 3) reap an unexpectedly dead child (crash / run() failure) */
        if (child > 0) {
            int status = 0;
            pid_t r = waitpid(child, &status, WNOHANG);
            if (r == child) {
                if (!g_watch_quit && now - last_msg > 1000) {
                    fprintf(stderr,
                            "[watch] child pid=%d exited (status %d); waiting "
                            "for next edit or SIGUSR1\n",
                            (int)child, WIFEXITED(status) ? WEXITSTATUS(status) : -1);
                    last_msg = now;
                }
                child = 0;
            }
        }

        /* 4) sleep until the next event / file touch / poll tick */
#if defined(__APPLE__)
        if (kq >= 0) {
            struct kevent ev;
            struct timespec to = {0, WATCH_POLL_MS * 1000000L};
            int n = kevent(kq, NULL, 0, &ev, 1, &to);
            if (n > 0 && ev.filter == EVFILT_READ) {
                char drain[16];
                while (read(g_watch_pipe[0], drain, sizeof(drain)) > 0) { }
            } else if (n > 0 && ev.filter == EVFILT_VNODE) {
                /* re-arm on the (possibly replaced) file so NOTE_* keeps firing */
                close(watch_fd);
                watch_fd = open(script, O_RDONLY | O_EVTONLY);
                if (watch_fd >= 0) {
                    struct kevent reg;
                    EV_SET(&reg, (uintptr_t)watch_fd, EVFILT_VNODE,
                           EV_ADD | EV_CLEAR,
                           NOTE_WRITE | NOTE_DELETE | NOTE_RENAME | NOTE_EXTEND |
                           NOTE_ATTRIB,
                           0, NULL);
                    kevent(kq, &reg, 1, NULL, 0, NULL);
                }
            }
        } else {
            usleep(WATCH_POLL_MS * 1000);
        }
#else
        usleep(WATCH_POLL_MS * 1000);
#endif
    }

    printf("[watch] stopping child pid=%d\n", (int)child);
    fflush(stdout);
    stop_child(child);
    if (watch_fd >= 0) close(watch_fd);
    if (kq >= 0) close(kq);
    close(g_watch_pipe[0]);
    close(g_watch_pipe[1]);
    return 0;
}

#endif /* _WIN32 guard around --watch */

#ifdef _WIN32
/* Windows has no fork/exec/kqueue, so --watch is compiled out; but the
 * normal run/check/compile paths still tear the VM down here. */
static void vm_teardown(VM *vm) {
    loader_free(vm);
    vm_free(vm);
    type_release_all();
}
#endif

/* P20-3: --check lint for "defines service entrypoints but never calls run()".
 * Check mode stops after load+typecheck (loader_run returns before exec), so
 * vm.run_called / route_count are still zero — this has to be a static scan of
 * the entry module's top level. Only the top level and only the entry module:
 * imported library files legitimately declare routes/tools without a run(),
 * and a run() buried in a helper function is not a top-level entrypoint.
 *
 * The run path asks the same question (see the note at the end of main), so the
 * scan itself lives here once and both callers read it. */
typedef struct { bool entry; bool run; } RunScan;

static RunScan scan_entrypoints(VM *vm) {
    RunScan r = { false, false };
    Module *entry = (vm->modules && vm->module_count) ? vm->modules[0] : NULL;
    if (!entry || !entry->prog) return r;

    Node **stmts = entry->prog->as.program.stmts;
    int n = entry->prog->as.program.count;
    for (int i = 0; i < n; i++) {
        Node *s = stmts[i];
        if (!s) continue;
        if (s->type == N_ROUTE || s->type == N_SERVER ||
            s->type == N_TOOL  || s->type == N_VERBS) {
            r.entry = true;
            continue;
        }
        if (s->type != N_EXPR_STMT) continue;
        Node *e = s->as.expr_stmt.expr;
        if (e && e->type == N_CALL && e->as.call.callee &&
            e->as.call.callee->type == N_VAR) {
            const char *nm = e->as.call.callee->as.var.name;
            if (nm && strcmp(nm, "run") == 0) { r.run = true; break; }
        }
    }
    return r;
}

static void check_missing_run(VM *vm) {
    RunScan s = scan_entrypoints(vm);
    if (s.entry && !s.run)
        fprintf(stderr,
                "lume: warning: script declares route/server/tool but never "
                "calls run() at top level; the service will not start\n");
}

int main(int argc, char **argv) {
    bool do_check = false;
    bool do_dump = false;
    bool do_watch = false;
    bool do_compile = false;
    int  native_choice = NAT_DEFAULT;
    const char *out_path = NULL;
    const char *script = NULL;
    /* Script trailing CLI arguments (everything after the first non-flag
     * argument); seeded into vm.argv so scripts can read them via argv(). */
    const char *cli_args[64];
    int cli_argc = 0;
    bool no_fs = false;
    bool no_net = false;
    /* P14: opt-IN. Both halves are required — spawn_enabled without an
     * allowlist refuses every command, and an allowlist alone never turns
     * the surface on. See VM.spawn_enabled in lume.h. */
    bool spawn_enabled = false;
    const char *spawn_allow = NULL;
    /* P: 节点间点对点通讯 -- peer 面 opt-IN, 同 spawn(仅显式 --peer / 真值
     * LUME_PEER 打开)。未配 PEER_SHARED 时 builtins_peer.c 仍整面 fail-closed。 */
    bool peer_enabled = false;
    /* C: 任务委派观察 -- delegate 面 opt-IN, 同 peer/spawn(仅显式 --delegate /
     * 真值 LUME_DELEGATE 打开)。executor 契约全 env 注入(builtins_delegate.c)。 */
    bool delegate_enabled = false;
    /* Accepted in both builds: --no-pass is a no-op without libLLVM, and
     * refusing the flag there would only break scripts that pass it. It is
     * read on the text path too (as a note), so neither build sees it unused. */
    bool no_pass = false;
    bool do_mcp = false;
    bool do_lsp = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--check") == 0) do_check = true;
        else if (strcmp(argv[i], "--no-fs") == 0) no_fs = true;
        else if (strcmp(argv[i], "--no-net") == 0) no_net = true;
        else if (strcmp(argv[i], "--spawn") == 0) spawn_enabled = true;
        else if (strcmp(argv[i], "--peer") == 0) peer_enabled = true;
        else if (strcmp(argv[i], "--delegate") == 0) delegate_enabled = true;
        else if (strcmp(argv[i], "--dump") == 0) do_dump = true;
        else if (strcmp(argv[i], "--watch") == 0) do_watch = true;
        else if (strcmp(argv[i], "--compile") == 0) do_compile = true;
        else if (strcmp(argv[i], "--compile-llvm") == 0) {
            do_compile = true;
            native_choice = NAT_LLVM;
        }
        else if (strcmp(argv[i], "--compile-text") == 0) {
            do_compile = true;
            native_choice = NAT_TEXT;
        }
        else if (strcmp(argv[i], "--no-pass") == 0) no_pass = true;
        else if (strcmp(argv[i], "--mcp") == 0) do_mcp = true;
        else if (strcmp(argv[i], "--lsp") == 0) do_lsp = true;
        else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) out_path = argv[++i];
        else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(argv[0]);
            return 0;
        }
        else if (strcmp(argv[i], "--version") == 0 || strcmp(argv[i], "-V") == 0) {
            printf("lume-core %s\n", LUME_CORE_VERSION);
            return 0;
        }
        else if (argv[i][0] != '-') {
            if (!script) script = argv[i];      /* first non-flag arg = script */
            else if (cli_argc < 64) cli_args[cli_argc++] = argv[i];
        }
        else { usage(argv[0]); return 2; }
    }
    if (!script && !do_lsp) { usage(argv[0]); return 2; }

    /* LUME_NO_FS is the same switch as --no-fs, so a supervisor can lock the
     * language down without rewriting the argv it execs. Anything but the
     * documented "off" spellings counts as on, which errs towards locking. */
    const char *no_fs_env = getenv("LUME_NO_FS");
    /* An empty value counts as unset: `LUME_NO_FS=` is far more likely to come
     * from a stray export than to mean "lock it down". */
    if (no_fs_env && no_fs_env[0] && strcmp(no_fs_env, "0") != 0 &&
        strcmp(no_fs_env, "off") != 0 && strcmp(no_fs_env, "false") != 0) {
        no_fs = true;
    }

    /* Same env spelling as --no-net (see LUME_NO_FS above for the rationale:
     * a supervisor locks the language down without rewriting argv). */
    const char *no_net_env = getenv("LUME_NO_NET");
    if (no_net_env && no_net_env[0] && strcmp(no_net_env, "0") != 0 &&
        strcmp(no_net_env, "off") != 0 && strcmp(no_net_env, "false") != 0) {
        no_net = true;
    }

    /* P14 spawn gate — opt-IN, the inverse of no_fs/no_net. Only an explicit
     * truthy LUME_SPAWN turns the surface on; an empty value is unset (a
     * stray export must not unlock process creation). The allowlist is an
     * independent second key: setting it alone never enables spawn, and
     * enabling spawn with an empty allowlist refuses every command. */
    const char *spawn_env = getenv("LUME_SPAWN");
    if (spawn_env && spawn_env[0] && strcmp(spawn_env, "0") != 0 &&
        strcmp(spawn_env, "off") != 0 && strcmp(spawn_env, "false") != 0) {
        spawn_enabled = true;
    }
    const char *allow_env = getenv("LUME_SPAWN_ALLOW");
    if (allow_env && allow_env[0]) spawn_allow = allow_env;

    /* P peer gate — opt-IN, 同 spawn: 只有显式真值 LUME_PEER 打开表面; 空值
     * 视为未设(游离 export 不得解锁节点互调)。 */
    const char *peer_env = getenv("LUME_PEER");
    if (peer_env && peer_env[0] && strcmp(peer_env, "0") != 0 &&
        strcmp(peer_env, "off") != 0 && strcmp(peer_env, "false") != 0) {
        peer_enabled = true;
    }

    /* C delegate gate — opt-IN, 同 peer: 只有显式真值 LUME_DELEGATE 打开
     * 表面; 空值视为未设(游离 export 不得解锁委派)。 */
    const char *delegate_env = getenv("LUME_DELEGATE");
    if (delegate_env && delegate_env[0] && strcmp(delegate_env, "0") != 0 &&
        strcmp(delegate_env, "off") != 0 && strcmp(delegate_env, "false") != 0) {
        delegate_enabled = true;
    }

    /* P14 step 2: LUME_SPAWN_ROOT is a colon-separated set of trusted
     * executable directories — NOT a command list (that is SPAWN_ALLOW).
     * Validate every entry at startup so a typo fails loudly instead of
     * silently turning into "bare command names do not work". The builtin
     * re-resolves with realpath() per spawn; nothing in the spawn path ever
     * consults PATH, so a writable directory earlier in PATH cannot shadow
     * an allowlisted name (TODO P14's PATH-hijack gap). */
    const char *spawn_root = NULL;
    const char *spawn_root_env = getenv("LUME_SPAWN_ROOT");
    if (spawn_root_env && spawn_root_env[0]) {
        const char *p = spawn_root_env;
        while (*p) {
            const char *s = p;
            while (*p && *p != ':') p++;
            size_t n = (size_t)(p - s);
            if (n) {
                char *seg = malloc(n + 1);
                if (!seg) { fprintf(stderr, "lume: out of memory\n"); return 2; }
                memcpy(seg, s, n);
                seg[n] = '\0';
                char *rp = lume_realpath(seg);
                struct stat st;
                bool ok = rp && stat(rp, &st) == 0 && S_ISDIR(st.st_mode);
                if (!ok) {
                    fprintf(stderr,
                            "lume: LUME_SPAWN_ROOT entry %s does not resolve to a directory\n",
                            seg);
                    free(seg);
                    free(rp);
                    return 2;
                }
                free(seg);
                free(rp);
            }
            if (*p == ':') p++;
        }
        spawn_root = spawn_root_env;
    }

    /* LUME_FS_ROOT allowlist: a middle setting between free access and
     * --no-fs (the hard switch). fs_root_real is cached so the builtins do
     * not realpath the root on every call. An unresolvable root is a hard
     * error: a typo that silently falls back to unfiltered access would be
     * the opposite of the point. LUME_FS_RO=1 (same "off" spellings as
     * LUME_NO_FS) makes the allowlist read-only. */
    const char *fs_root = NULL;
    char *fs_root_real = NULL;
    bool fs_readonly = false;
    const char *fs_root_env = getenv("LUME_FS_ROOT");
    if (fs_root_env && fs_root_env[0]) {
        fs_root = fs_root_env;
        fs_root_real = lume_realpath(fs_root_env);
        if (!fs_root_real) {
            fprintf(stderr, "lume: LUME_FS_ROOT=%s does not resolve (realpath failed)\n",
                    fs_root_env);
            return 2;
        }
    }
    const char *fs_ro_env = getenv("LUME_FS_RO");
    if (fs_ro_env && fs_ro_env[0] && strcmp(fs_ro_env, "0") != 0 &&
        strcmp(fs_ro_env, "off") != 0 && strcmp(fs_ro_env, "false") != 0) {
        fs_readonly = true;
    }

#ifndef _WIN32
    if (do_watch) return run_watch(argv[0], script);
#else
    if (do_watch) {
        fprintf(stderr, "lume: --watch is not supported on Windows\n");
        return 2;
    }
#endif

    if (do_dump) {
        /* single-file AST dump (imports are resolved by the loader, which is
         * not needed to inspect one file's tree) */
        size_t len = 0;
        char *source = read_file(script, &len);
        if (!source) {
            fprintf(stderr, "lume: cannot read %s\n", script);
            return 1;
        }
        char derr[512] = {0};
        Node *prog = parse_program(source, derr, sizeof(derr));
        if (!prog) {
            fprintf(stderr, "lume: %s\n", derr[0] ? derr : "parse error");
            free(source);
            return 1;
        }
        node_print(prog, 0);
        arena_reset();          /* the dump is the parser's only consumer */
        free(source);
        type_release_all();     /* the parser builds Type nodes of its own */
        return 0;
    }

    VM vm;
    vm_init(&vm);
    vm.no_fs = no_fs;
    vm.no_net = no_net;
    vm.fs_root = fs_root;
    vm.fs_root_real = fs_root_real;
    vm.fs_readonly = fs_readonly;
    vm.spawn_enabled = spawn_enabled;
    vm.spawn_allow = spawn_allow;
    vm.spawn_root = spawn_root;
    vm.peer_enabled = peer_enabled;
    vm.delegate_enabled = delegate_enabled;
    bridge_init(&vm);

    /* Seed argv() with the script's trailing CLI arguments (after the script
     * name). Rooted on the VM stack while filling, then reachable via the
     * vm.argv field (marked by gc_collect). */
    if (cli_argc > 0) {
        vm.argv = AS_OBJ(make_list(&vm));
        vm_push(&vm, val_obj(vm.argv));
        for (int i = 0; i < cli_argc; i++)
            list_push(&vm, vm.argv, make_string_cstr(&vm, cli_args[i]));
        vm_pop(&vm);
    }

    /* --lsp: no entry script needed — the language server serves the whole
     * workspace and checks documents as they are opened (parse+typecheck),
     * with hover/completion over the builtin table. */
    if (do_lsp) {
        lsp_run(&vm);
        vm_teardown(&vm);
        return 0;
    }

    /* Multi-file import/export: the loader parses + type-checks the entry
     * script and every module it imports (dependencies first), then executes
     * module top levels in dependency order, the entry's last (entry env ==
     * vm->globals, so builtins and route/tool registrations keep working). */
    char err[512] = {0};
    /* --compile stops after type checking as well: it wants the checked AST,
     * not an interpreted run. The entry module registers itself first (see
     * load_module in loader.c), so modules[0] is the script being built. */
    if (loader_run(&vm, script, do_check || do_compile, err, sizeof(err)) != 0) {
        fprintf(stderr, "lume: %s\n", err[0] ? err : "load error");
        vm_teardown(&vm);
        return 1;
    }

    if (do_check) {
        check_missing_run(&vm);
        printf("parse OK (%s)\n", script);
        vm_teardown(&vm);
        return 0;
    }

    /* --mcp: the script (already run, so `tool ...` statements registered their
     * handlers) becomes an MCP stdio server: JSON-RPC on stdin/stdout. */
    if (do_mcp) {
        mcp_run(&vm);
        vm_teardown(&vm);
        return 0;
    }

    if (do_compile) {
        Module *entry = (vm.modules && vm.module_count) ? vm.modules[0] : NULL;
        if (!entry || !entry->prog) {
            fprintf(stderr, "lume: native backend: no entry module to compile\n");
            vm_teardown(&vm);
            return 1;
        }
        /* The entry's import modules (dependency order) plus EVERY alias any
         * loaded module uses for each of them — the entry's `as` names and
         * module-side imports — shared by the multi-file signature pass and
         * the multi-file emit below. NULL/0 for a single-file compile. */
        Node **mods = NULL;
        const char ***alias_list = NULL;
        int *alias_cnt = NULL;
        int nmods = compile_mods(&vm, entry, &mods, &alias_list, &alias_cnt);
        if (nmods < 0) {
            fprintf(stderr, "lume: out of memory collecting import modules\n");
            vm_teardown(&vm);
            return 1;
        }
        /* One signature pass for both native backends: unannotated parameters
         * and return types are worked out here, on the AST, so the libLLVM
         * walker and the IR-text emitter cannot resolve the same call to two
         * different signatures. With imports present, the module ASTs join
         * the pass so cross-module member calls (policy.decide(...)) resolve
         * their callee's signature under "<ns>.<name>". */
        char ierr[512] = {0};
        int sig_rc;
        if (nmods > 1) {
            sig_rc = codegen_infer_signatures_multi(mods, alias_list, alias_cnt,
                                                    nmods, ierr, sizeof ierr);
        } else {
            sig_rc = codegen_infer_signatures(entry->prog, ierr, sizeof ierr);
        }
        if (sig_rc != 0) {
            fprintf(stderr, "lume: %s\n", ierr[0] ? ierr : "cannot infer a signature");
            /* The three vectors compile_mods allocated are the caller's to
             * free, and every other exit below does it; this one used to just
             * tear the VM down, so every multi-module refusal leaked the mods
             * array, the alias shells and the counts (8+8+4 -- caught by the
             * ASan sweep over the whole fixture corpus, first on
             * ns-chain-b / ns-lib / trailing-closure). */
            lume_free_aliases(mods, alias_list, alias_cnt, nmods);
            vm_teardown(&vm);
            return 1;
        }

        char bin[PATH_MAX];
        if (out_path) {
            snprintf(bin, sizeof bin, "%s", out_path);
        } else {
            /* Path separator may be '/' (POSIX) or '\' (Windows, where the
             * user's script path arrives backslash-separated). A single
             * strrchr for '/' left `examples\native-fact.lume` unresolved and
             * the whole directory prefix became the output name — the same
             * class of bug path_dirname() in loader.c guards against. */
            const char *tail = strrchr(script, '/');
            const char *bs  = strrchr(script, '\\');
            if (bs > tail) tail = bs;
            tail = (tail ? tail + 1 : script);
            size_t tl = strlen(tail);
            if (tl >= 5 && strcmp(tail + tl - 5, ".lume") == 0)
                tl -= 5;                  /* ".lume" is five characters */
            snprintf(bin, sizeof bin, "out/%.*s", (int)tl, tail);
            lume_mkdir("out");
        }
        char berr[512] = {0};
        /* Default is the libLLVM backend when this binary has it: the IR is
         * built as LLVM values, so LLVMVerifyModule rejects a malformed shape
         * right where it is produced. A build without libLLVM, and any
         * --compile-text request, land on the text backend (ast -> IR text ->
         * clang) instead. */
        /* Declared inside the guard on purpose: without libLLVM there is no
         * choice to make and the variable only trips -Wunused-variable. */
#ifdef HAVE_LIBLLVM
        int use_llvm = (native_choice != NAT_TEXT);
#else
        /* --compile-llvm on a build without libLLVM used to fall through to the
         * text backend silently: the caller asked for the libLLVM path and got
         * the text one with only a note on stderr. Refuse instead — a silent
         * backend switch is worse than a loud failure. */
        if (native_choice == NAT_LLVM) {
            fprintf(stderr, "lume: --compile-llvm needs a build with libLLVM "
                            "(this one has HAVE_LIBLLVM off); use --compile-text, "
                            "or rebuild with LLVM_CONFIG=<llvm-config>\n");
            /* Refused after vm_init(), so the VM is live here: returning
             * without tearing it down leaked the whole heap (every builtin
             * native, the globals env, the loaded module table) on a path that
             * exits without ever producing a binary. */
            vm_teardown(&vm);
            return 1;
        }
        if (native_choice != NAT_TEXT)
            fprintf(stderr, "lume: note: built without libLLVM, using the IR text backend\n");
        /* The flag is accepted everywhere, so it has to say so exactly where
         * it cannot do anything — a silently ignored switch is a lie. */
        if (no_pass)
            fprintf(stderr, "lume: note: --no-pass ignored: this build has no "
                            "libLLVM pipeline to skip\n");
#endif
        /* Guarded as a whole, not just use_llvm = 0: without HAVE_LIBLLVM the
         * backend itself is not linked in, so the call below must not survive
         * into the translation unit at all (otherwise the build dies on
         * -Wimplicit-function-declaration and "no libLLVM" would not build). */
#ifdef HAVE_LIBLLVM
        if (use_llvm) {
            if (no_pass) {
                backend_llvm_set_no_pass(1);
                fprintf(stderr, "lume: note: --no-pass: lowering the IR without "
                                "running the optimisation pipeline\n");
            }
            if (backend_llvm_native(script, entry->prog, mods, alias_list,
                                    alias_cnt, nmods, bin, berr,
                                    sizeof(berr)) != 0) {
                fprintf(stderr, "lume: %s\n", berr[0] ? berr : "libLLVM compile failed");
                lume_free_aliases(mods, alias_list, alias_cnt, nmods);
                vm_teardown(&vm);
                return 1;
            }
            printf("wrote %s (libLLVM backend)\n", bin);
            lume_free_aliases(mods, alias_list, alias_cnt, nmods);
            /* No note printed here. The default used to carry one, because
             * this path could not run LLVM's optimisation passes and a
             * compute-bound binary came out one to two orders of magnitude
             * slower than --compile-text. That gap closed 2026-10-03: this
             * path now runs the same default<O2> pipeline the text path gets
             * from clang, and `make native-bench` puts the two in the same
             * band (5ms vs 9ms on the compute-bound example). What still
             * explains the default is the other half of the trade — the IR is
             * built by LLVM itself, so LLVMVerifyModule rejects a bad shape
             * at the point of generation, rather than the text emitter having
             * to hold every invariant by hand and discover it at clang. */
            vm_teardown(&vm);
            return 0;
        }
#endif
        if (backend_native(script, entry->prog, mods, alias_list,
                           alias_cnt, nmods, bin, berr, sizeof(berr)) != 0) {
            fprintf(stderr, "lume: %s\n", berr[0] ? berr : "native compile failed");
            lume_free_aliases(mods, alias_list, alias_cnt, nmods);
            vm_teardown(&vm);
            return 1;
        }
        printf("wrote %s (IR text backend)\n", bin);
        lume_free_aliases(mods, alias_list, alias_cnt, nmods);
        vm_teardown(&vm);
        return 0;
    }

    if (vm.error) {
        fprintf(stderr, "lume: %s\n", vm.error_msg);
        vm_teardown(&vm);
        return 1;
    }

    /* run() hands the process to agent-httpd, and a script that never calls it
     * is a plain program (compute + print) — the normal shape in this tree, so
     * it stays silent: "a script is just a file, no run()" is the language's
     * headline, and a note on every non-server run contradicts it (and lands in
     * the stderr of anything that reads it). Only a script that declared
     * route/server/tool and then fell off the end was meant to be a service;
     * say so there, where the reader can act on it. */
    if (!vm.run_called && scan_entrypoints(&vm).entry)
        fprintf(stderr, "lume: note: script completed without run()\n");
    int status = vm.main_status;   /* a top-level main() is the exit status */
    vm_teardown(&vm);
    return status;
}