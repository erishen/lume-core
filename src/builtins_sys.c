/* builtins_sys.c — vm_stats()：本进程的内存与 GC 状态（0 参 → map）。
 *
 * 字段与含义见 docs/SPEC.md §6.2。RSS 走平台 API，读不到时给 0 而不是报错：
 * 观测类内置不该因为一个读不到的计数器让调用方失败。
 *
 *   Linux   /proc/self/statm 第二列 × 页大小
 *   macOS   mach_task_basic_info.resident_size
 *   Windows GetProcessMemoryInfo.WorkingSetSize
 *
 * gc_request_bytes 是「请求边界的强制回收阈值」（LUME_GC_REQUEST_BYTES，默认
 * 2MB，0 = 关）：serve 循环在每个请求结束时按它兜一次回收。没有请求边界
 * 的地方（一次性脚本、两条编译后端）这个数没有意义，但仍照配置报出来，
 * 让调用方看到的是「配置值」而不是「本进程实际用到的值」；真正的差别在
 * gc_collections 上——没有边界它不会因为请求而涨。
 */
#include "builtins_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <mach/mach.h>
#endif

static double current_pid(void) {
#if defined(_WIN32)
    return (double)lume_win32_pid();
#else
    return (double)getpid();
#endif
}

static double process_rss_bytes(void) {
#if defined(_WIN32)
    return (double)lume_win32_rss_bytes();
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

static void native_vm_stats(VM *vm, int argc, Value *args, Value *out) {
    (void)args;
    if (argc != 0) {
        vm_set_error(vm, "vm_stats() takes no arguments");
        return;
    }
    Obj *map = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(map));      /* 填字段期间可能触发 GC：map 必须在栈上 */
    double pid = (double)current_pid();
    map_set(vm, map, "pid", val_num(pid));
    map_set(vm, map, "rss_bytes", val_num(process_rss_bytes()));
    map_set(vm, map, "gc_pending_bytes", val_num((double)vm->bytes_allocated));
    map_set(vm, map, "gc_threshold_bytes", val_num((double)vm->gc_threshold));
    map_set(vm, map, "gc_ceiling_bytes", val_num((double)LUME_GC_THRESHOLD_CEILING));
    map_set(vm, map, "gc_request_bytes", val_num((double)vm->gc_request_bytes));
    map_set(vm, map, "gc_collections", val_num((double)vm->gc_collections));
    vm_pop(vm);
    *out = val_obj(map);
}

Value b_vm_stats(VM *vm, int argc, Value *args) {
    return vm_native(vm, argc, args, native_vm_stats);
}
