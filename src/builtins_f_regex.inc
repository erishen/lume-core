/* Copy a regexec slice into Lume bytes, mapping the NUL stand-in back to 0. */
static char *regex_slice(const char *src, size_t n, unsigned char spare)
{
    char *p = (char *)malloc(n ? n : 1);
    if (!p) return NULL;
    memcpy(p, src, n);
    lume_regex_restore(p, n, spare);
    return p;
}

/* str_match(pattern, text) / regex(pattern, text) — scan `text` with a POSIX
 * extended regex and return a list of match records, each
 *   { text: matched substring, index: 0-based offset, groups: [capture groups] }
 * No match -> empty list. Invalid pattern -> VM error. A zero-width match ends
 * the scan so a pattern like `a*` cannot loop forever.
 * NUL-safe since P13: regcomp/regexec see a byte-for-byte transliteration,
 * so embedded NULs in either input neither truncate nor shift offsets. */
static void native_str_match(VM *vm, int argc, Value *args, Value *out) {
    if (argc != 2) {
        vm_set_error(vm, "str_match() needs (pattern, text)");
        return;
    }
    const char *pat, *txt;
    if (!arg_string(vm, args[0], &pat)) return;
    size_t patlen = obj_string_len(AS_OBJ(args[0]));
    if (!arg_string(vm, args[1], &txt)) return;
    size_t txtlen = obj_string_len(AS_OBJ(args[1]));

    LumeRegexInput ri;
    if (lume_regex_prepare(pat, patlen, txt, txtlen, &ri) < 0) {
        vm_set_error(vm, "str_match(): no spare byte for NUL-safe regex");
        return;
    }

    regex_t re;
    if (regcomp(&re, ri.pat, REG_EXTENDED) != 0) {
        vm_set_error(vm, "str_match(): invalid regex pattern");
        lume_regex_release(&ri);
        return;
    }

    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));          /* root while filling */

    const char *p = ri.txt;
    regmatch_t m[10];                   /* m[0]=whole match, m[1..9]=groups */
    while (regexec(&re, p, 10, m, 0) == 0) {
        int so = m[0].rm_so, eo = m[0].rm_eo;
        if (eo <= so) break;            /* zero-width match: stop the loop */
        size_t start = (size_t)(p - ri.txt) + (size_t)so;
        size_t mlen  = (size_t)eo - (size_t)so;

        Obj *mo = AS_OBJ(make_map(vm));
        vm_push(vm, val_obj(mo));
        const char *mtext = ri.txt + start;
        char *mt = ri.spare ? regex_slice(mtext, mlen, ri.spare) : NULL;
        map_set(vm, mo, "text", make_string(vm, mt ? mt : mtext, mlen));
        free(mt);
        map_set(vm, mo, "index", val_int((long long)start));

        Obj *gs = AS_OBJ(make_list(vm));
        vm_push(vm, val_obj(gs));
        for (int gi = 1; gi < 10; gi++) {
            if (m[gi].rm_so == -1) break;
            int gso = m[gi].rm_so, geo = m[gi].rm_eo;
            size_t glen = (size_t)geo - (size_t)gso;
            const char *gtext = p + gso;
            char *gt = ri.spare ? regex_slice(gtext, glen, ri.spare) : NULL;
            list_push(vm, gs, make_string(vm, gt ? gt : gtext, glen));
            free(gt);
        }
        map_set(vm, mo, "groups", val_obj(gs));
        vm_pop(vm);                     /* gs */
        vm_pop(vm);                     /* mo */

        list_push(vm, res, val_obj(mo));
        p += eo;
        if ((size_t)(p - ri.txt) >= txtlen) break;
    }
    regfree(&re);
    lume_regex_release(&ri);
    vm_pop(vm);                         /* res */
    *out = val_obj(res);
}
