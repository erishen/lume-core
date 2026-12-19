/* rt_09_sys.inc — vm_stats()：编译后端侧的进程状态。
 *
 * 编译后的程序没有 GC（C 运行时直接 malloc / 栈），所以 gc_* 一律报 0；
 * 解释器的 native_vm_stats 才是那套计数器的真实来源。字段形状保持一致，
 * 调用方按 map 读即可，不必关心是哪个后端在跑。
 *
 * RSS 走平台 API，读不到给 0 而不是报错（观测类内置不该让调用方失败）。
 */
#if defined(_WIN32)
#include <windows.h>
#include <psapi.h>
#else
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <mach/mach.h>
#endif

static double rt_rss_bytes(void) {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc))
        return (double)pmc.WorkingSetSize;
    return 0.0;
#elif defined(__APPLE__)
    mach_task_basic_info_data_t info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                  (task_info_t)&info, &count) == KERN_SUCCESS)
        return (double)info.resident_size;
    return 0.0;
#else
    FILE *f = fopen("/proc/self/statm", "r");
    if (!f) return 0.0;
    unsigned long total = 0, rss = 0;
    int ok = fscanf(f, "%lu %lu", &total, &rss) == 2;
    fclose(f);
    if (!ok) return 0.0;
    long ps = sysconf(_SC_PAGESIZE);
    return (double)rss * (double)(ps > 0 ? ps : 4096);
#endif
}

LumeMap *lume_bi_vm_stats(void) {
    LumeMap *m = lume_map_new();
#if defined(_WIN32)
    double pid = (double)GetCurrentProcessId();
#else
    double pid = (double)getpid();
#endif
    lume_map_put_f(m, "pid", pid);
    lume_map_put_f(m, "rss_bytes", rt_rss_bytes());
    lume_map_put_f(m, "gc_pending_bytes", 0.0);
    lume_map_put_f(m, "gc_threshold_bytes", 0.0);
    lume_map_put_f(m, "gc_ceiling_bytes", 0.0);
    lume_map_put_f(m, "gc_request_bytes", 0.0);
    lume_map_put_f(m, "gc_collections", 0.0);
    return m;
}
