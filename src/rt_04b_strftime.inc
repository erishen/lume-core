/* rt_04b_strftime.inc — §15.1 strftime(fmt, ts)：按需扩容的本地时间格式化。
 *
 * 从 rt_04_builtins.inc 拆出来：该文件已顶到 1000 行的门禁上限，而解释器侧的
 * 动态缓冲（a3939af）同步过来又多了十几行。清单在 src/rt_parts.h，与 rt.c 的
 * #include 由 tests/check-rt-parts.sh 守着。
 */

char *lume_bi_strftime(const char *fmt, int64_t ts)
{
    if (!fmt) {
        lume_error_set("strftime() needs a format and a unix timestamp");
        return dup_str("");
    }
    time_t t = (time_t)ts;
    struct tm tm;
#ifdef _WIN32
    if (localtime_s(&tm, &t) != 0) return dup_str("");
#else
    if (!localtime_r(&t, &tm)) return dup_str("");
#endif
    if (fmt[0] == '\0') return dup_str("");
    /* 与解释器 native_strftime 同一策略：按需扩容；4 KiB 仍放不下就当作该平台
     * 不支持这个格式（MSVCRT 没有 POSIX 扩展 %s）返回空串。旧的固定 char[160]
     * 会把 200 字节模板静默变成空串 —— a3939af 只改了解释器侧，编译后端因此与
     * 解释器不一致。 */
    size_t cap = 256;
    char *buf = NULL;
    for (;;) {
        buf = (char *)malloc(cap);
        if (!buf) return dup_str("");
        if (strftime(buf, cap, fmt, &tm) > 0) break;
        free(buf);
        buf = NULL;
        if (cap >= 4096) return dup_str("");
        cap *= 2;
    }
    {
        char *res = dup_str(buf);
        free(buf);
        return res;
    }
}

