/* ---- file-lock shims ---- */
/* Self-contained: the --compile-* link line pulls build/bridge_native.o in
 * but not os_win32.o, so lume_flock has to live here (LockFileEx on
 * Windows, flock(2) on POSIX). os_win32.c's copy stays for builtins_fs.c. */
#if defined(_WIN32)
#ifndef LOCK_SH
#define LOCK_SH 1
#define LOCK_EX 2
#define LOCK_UN 8
#define LOCK_NB 4
#endif
#include <windows.h>
static int lume_flock(int fd, int op)
{
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) return -1;
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    if (op & LOCK_UN)
        return UnlockFileEx(h, 0, MAXDWORD, MAXDWORD, &ov) ? 0 : -1;
    DWORD flags = (op & LOCK_EX) ? LOCKFILE_EXCLUSIVE_LOCK : 0;
    if (op & LOCK_NB) flags |= LOCKFILE_FAIL_IMMEDIATELY;
    if (LockFileEx(h, flags, 0, MAXDWORD, MAXDWORD, &ov)) return 0;
    if ((op & LOCK_NB) && GetLastError() == ERROR_LOCK_VIOLATION) return -1;
    return -1;
}
#else
static int lume_flock(int fd, int op) { return flock(fd, op); }
#endif

