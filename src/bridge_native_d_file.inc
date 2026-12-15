/* ---- file builtins (SPEC §6.2 / interpreter parity with builtins_fs.c) ---- */

/* read_file(path): whole file as a string, or NULL when missing/unreadable.
 * 16 MiB cap, mirroring native_read_file. The result lives in a static
 * buffer: a second call overwrites it — the DSL reads one file at a time
 * (the audit trail in abac's policy is the canonical user). */
char *lume_bi_read_file(const char *path)
{
    /* P13: the returned pointer is the DATA of a header-carrying string, so
     * binary file contents survive write_file()/crypto chains unchanged. */
    static char storage[LUME_STR_HDR + (16u << 20)];
    static char *buf = storage + LUME_STR_HDR;
    if (!path) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t n = fread(buf, 1, sizeof storage - LUME_STR_HDR, f);
    fclose(f);
    if (n >= sizeof storage - LUME_STR_HDR) return NULL;  /* same 16 MiB cap */
    LumeStrHdr *h = (LumeStrHdr *)(void *)storage;
    h->len = (int64_t)n;
    h->cap = (int64_t)(sizeof storage - LUME_STR_HDR);
    h->magic = LUME_STR_MAGIC;
    h->reserved = 0;
    buf[n] = '\0';
    return buf;
}

/* write_file(path, data): atomically replace (tmp + rename); true on
 * success. Mirror of native_write_file, including the Windows rename quirk
 * (MSVCRT refuses to replace an existing file). P13 strings carry their own
 * byte length, so no explicit length argument is needed. */
long long lume_bi_write_file(const char *path, const char *data)
{
    if (!path || !data) return 0;
    char tmp[4096];
    if (strlen(path) + 32 >= sizeof tmp) return 0;
    snprintf(tmp, sizeof tmp, "%s.tmp.%d", path, (int)getpid());
    FILE *f = fopen(tmp, "wb");
    if (!f) return 0;
    size_t len = (size_t)lume_str_len(data);
    size_t wrote = len ? fwrite(data, 1, len, f) : 0;
    int ok = (fclose(f) == 0) && (wrote == len);
    if (ok) {
#if defined(_WIN32)
        remove(path);                  /* MSVCRT rename refuses to replace */
        ok = rename(tmp, path) == 0;
#else
        ok = rename(tmp, path) == 0;
#endif
    }
    if (!ok) remove(tmp);
    return ok ? 1 : 0;
}

/* Advisory file lock, one lock per process — the same contract as
 * native_lock_file: flock(2)-based on POSIX, LockFileEx via lume_flock on
 * Windows. Acquiring again replaces the previously-held lock; the lock dies
 * with the process (no stale lock files). */
static int g_lock_fd = -1;

/* mkdir(path): true when the directory exists afterwards (created now, or
 * already there), false on any other failure. Mirror of native_mkdir. */
long long lume_bi_mkdir(const char *path)
{
    if (!path) return 0;
#if defined(_WIN32)
    if (_mkdir(path) == 0) return 1;   /* mkdir() here takes one argument */
#else
    if (mkdir(path, 0777) == 0) return 1;
#endif
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* unlink(path): true when a regular file was removed, false when it is
 * missing or a directory (rmdir stays off the surface on purpose).
 * Mirror of native_unlink, minus the VM-level fs guard that only the
 * interpreter has. */
long long lume_bi_unlink(const char *path)
{
    if (!path) return 0;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return 0;
    return remove(path) == 0;
}

/* rename(from, to): true when a regular file moved. An existing destination
 * is refused instead of clobbered (dataset rename must not eat a file that is
 * already there). Mirror of native_rename. */
long long lume_bi_rename(const char *from, const char *to)
{
    if (!from || !to) return 0;
    struct stat st;
    if (stat(from, &st) != 0 || !S_ISREG(st.st_mode)) return 0;
    if (stat(to, &st) == 0) return 0;
    return rename(from, to) == 0;
}

long long lume_bi_lock_file(const char *path, long long wait_ms)
{
    if (!path) return 0;
    if (wait_ms < 0) wait_ms = 0;
    if (wait_ms > 30000) wait_ms = 30000;
    if (g_lock_fd >= 0) {
        lume_flock(g_lock_fd, LOCK_UN);
        close(g_lock_fd);
        g_lock_fd = -1;
    }
#if defined(_WIN32)
    int fd = _open(path, _O_CREAT | _O_RDWR, _S_IREAD | _S_IWRITE);
#else
    int fd = open(path, O_CREAT | O_RDWR, 0600);
#endif
    if (fd < 0) return 0;
    time_t t0 = time(NULL);
    for (;;) {
        if (lume_flock(fd, LOCK_EX | LOCK_NB) == 0) break;
#if defined(_WIN32)
        Sleep(25);   /* _sleep is deprecated under mingw-w64 */
#else
        usleep(25000);
#endif
        if (time(NULL) - t0 >= wait_ms / 1000 + 1) { close(fd); return 0; }
    }
    g_lock_fd = fd;
    return 1;
}

/* Always true, like native_unlock_file: releasing a lock nobody holds is a
 * no-op, not a failure. i64 because that is the return slot the emitters
 * declare -- this used to return void, so a compiled unlock_file() read
 * whatever happened to be in the register and printed "false". */
long long lume_bi_unlock_file(void)
{
    if (g_lock_fd >= 0) {
        lume_flock(g_lock_fd, LOCK_UN);
        close(g_lock_fd);
        g_lock_fd = -1;
    }
    return 1;
}

/* Look a key up in a raw query string ("a=1&b=x"). Single-threaded: the
 * result lives in a static buffer that the next call overwrites. */
const char *lume_srv_qp(const char *query, const char *key, const char *def)
{
    if (!query || !key) return def ? def : "";
    strncpy(g_qpbuf, query, sizeof g_qpbuf - 1);
    g_qpbuf[sizeof g_qpbuf - 1] = '\0';
    char *save = NULL;
#if defined(_WIN32)
    for (char *tok = strtok_s(g_qpbuf, "&", &save); tok;
         tok = strtok_s(NULL, "&", &save)) {
#else
    for (char *tok = strtok_r(g_qpbuf, "&", &save); tok;
         tok = strtok_r(NULL, "&", &save)) {
#endif
        char *eq = strchr(tok, '=');
        if (eq) *eq = '\0';
        if (strcmp(tok, key) == 0) {
            urldecode(eq ? eq + 1 : "", g_qpval, sizeof g_qpval);
            return g_qpval;
        }
    }
    return def ? def : "";
}

