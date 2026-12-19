/* builtins_math_quant_ta.inc — 量化内建：K 线指标：kdj / williams_r / atr / obv
 *
 *  builtins_math_quant.inc 的片段, 由它按顺序 #include (单 TU: static 与
 *  注册表不变)。改这里等同于改 builtins_math_quant.inc, build/builtins_math.o
 *  要重建 —— 见 Makefile 的 MATH_INCS。
 */

static Obj *kdj_lists(VM *vm, double *hx, double *lx, double *cx, int n,
                      int64_t w, double **rsvp, double **kp, double **dp, double **jp) {
    *rsvp = malloc((size_t)n * sizeof(double));
    *kp = malloc((size_t)n * sizeof(double));
    *dp = malloc((size_t)n * sizeof(double));
    *jp = malloc((size_t)n * sizeof(double));
    if (!*rsvp || !*kp || !*dp || !*jp) {
        free(*rsvp); free(*kp); free(*dp); free(*jp);
        vm_set_error(vm, "out of memory");
        return NULL;
    }
    double alpha = 1.0 / 3.0;
    for (int i = 0; i < n; i++) {
        if (i + 1 < w) {
            (*rsvp)[i] = (*kp)[i] = (*dp)[i] = (*jp)[i] = NAN;
            continue;
        }
        int64_t s = i + 1 - w;
        double hi = hx[s], lo = lx[s];
        for (int64_t j = s + 1; j <= i; j++) {
            if (hx[j] > hi) hi = hx[j];
            if (lx[j] < lo) lo = lx[j];
        }
        double den = hi - lo;
        (*rsvp)[i] = (den == 0.0) ? 50.0 : (cx[i] - lo) / den * 100.0;
    }
    /* k = 1/3-EWM of rsv seeded at the first valid rsv; d = 1/3-EWM of k; j=3k-2d. */
    int64_t seed = (w - 1 < n) ? (w - 1) : -1;
    double ek = 0.0, ed = 0.0;
    for (int i = 0; i < n; i++) {
        if (i < seed || (*rsvp)[i] != (*rsvp)[i]) {
            (*kp)[i] = (*dp)[i] = NAN;
            continue;
        }
        ek = (i == seed) ? (*rsvp)[i] : alpha * (*rsvp)[i] + (1.0 - alpha) * ek;
        ed = (i == seed) ? ek : alpha * ek + (1.0 - alpha) * ed;
        (*kp)[i] = ek;
        (*dp)[i] = ed;
        (*jp)[i] = 3.0 * ek - 2.0 * ed;
    }
    /* build the four series as a map {rsv,k,d,j} */
    Obj *maps[4];
    /* All four lists stay on the value stack until the map is built. Popping
     * each one as it was finished left it reachable only through this C array,
     * which the collector does not scan: the next make_list()/make_map() could
     * trip gc_collect and free the earlier lists, so map_set() below stored
     * dangling pointers (heap-use-after-free, reported by ASan on a 300-stock
     * run). Stack slots are roots; restore the depth once at the end. */
    int base = vm->stack_count;
    int ni;
    for (ni = 0; ni < 4; ni++) {
        double *col = (ni == 0 ? *rsvp : ni == 1 ? *kp : ni == 2 ? *dp : *jp);
        Obj *lst = AS_OBJ(make_list(vm));
        vm_push(vm, val_obj(lst));
        for (int i = 0; i < n; i++) list_push(vm, lst, val_num(col[i]));
        maps[ni] = lst;
    }
    free(*rsvp); free(*kp); free(*dp); free(*jp);
    Obj *map = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(map));
    map_set(vm, map, "rsv", val_obj(maps[0]));
    map_set(vm, map, "k", val_obj(maps[1]));
    map_set(vm, map, "d", val_obj(maps[2]));
    map_set(vm, map, "j", val_obj(maps[3]));
    vm->stack_count = base;
    return map;
}

static void native_kdj(VM *vm, int argc, Value *args, Value *out) {
    ObjList *H, *Lo, *C; double pd;
    if (argc < 4 || !arg_list(vm, args[0], &H) || !arg_list(vm, args[1], &Lo) ||
        !arg_list(vm, args[2], &C) || !arg_num(vm, args[3], &pd)) return;
    int64_t w = (int64_t)pd;
    int64_t nh = H->count, nl = Lo->count, nc = C->count;
    if (nh != nl || nh != nc || nh < 2 || w < 2) {
        vm_set_error(vm, "kdj() needs (high, low, close, period) with equal lists and period >= 2");
        return;
    }
    int n; double *hx = list_to_doubles(vm, H, &n);
    double *lx = hx ? list_to_doubles(vm, Lo, &n) : NULL;
    double *cx = lx ? list_to_doubles(vm, C, &n) : NULL;
    if (!cx) { free(hx); free(lx); return; }
    double *rsvp, *kp, *dp, *jp;
    Obj *map = kdj_lists(vm, hx, lx, cx, n, w, &rsvp, &kp, &dp, &jp);
    free(hx); free(lx); free(cx);
    if (!map) return;
    *out = val_obj(map);
}

static void native_williams_r(VM *vm, int argc, Value *args, Value *out) {
    ObjList *H, *Lo, *C; double pd;
    if (argc < 4 || !arg_list(vm, args[0], &H) || !arg_list(vm, args[1], &Lo) ||
        !arg_list(vm, args[2], &C) || !arg_num(vm, args[3], &pd)) return;
    int64_t w = (int64_t)pd;
    int64_t nh = H->count, nl = Lo->count, nc = C->count;
    if (nh != nl || nh != nc || nh < 2 || w < 2) {
        vm_set_error(vm, "williams_r() needs (high, low, close, period) with equal lists and period >= 2");
        return;
    }
    int n; double *hx = list_to_doubles(vm, H, &n);
    double *lx = hx ? list_to_doubles(vm, Lo, &n) : NULL;
    double *cx = lx ? list_to_doubles(vm, C, &n) : NULL;
    if (!cx) { free(hx); free(lx); return; }
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    for (int i = 0; i < n; i++) {
        if (i + 1 < w) { list_push(vm, res, val_num(NAN)); continue; }
        int64_t s = i + 1 - w;
        double hi = hx[s], lo = lx[s];
        for (int64_t j = s + 1; j <= i; j++) {
            if (hx[j] > hi) hi = hx[j];
            if (lx[j] < lo) lo = lx[j];
        }
        double den = hi - lo;
        double v = (den == 0.0) ? 0.0 : (hi - cx[i]) / den * -100.0;
        list_push(vm, res, val_num(v));
    }
    free(hx); free(lx); free(cx);
    vm_pop(vm);
    *out = val_obj(res);
}

static void native_atr(VM *vm, int argc, Value *args, Value *out) {
    ObjList *H, *Lo, *C; double pd;
    if (argc < 4 || !arg_list(vm, args[0], &H) || !arg_list(vm, args[1], &Lo) ||
        !arg_list(vm, args[2], &C) || !arg_num(vm, args[3], &pd)) return;
    int64_t w = (int64_t)pd;
    int64_t nh = H->count, nl = Lo->count, nc = C->count;
    if (nh != nl || nh != nc || nh < 2 || w < 1) {
        vm_set_error(vm, "atr() needs (high, low, close, period) with equal lists and period >= 1");
        return;
    }
    int n; double *hx = list_to_doubles(vm, H, &n);
    double *lx = hx ? list_to_doubles(vm, Lo, &n) : NULL;
    double *cx = lx ? list_to_doubles(vm, C, &n) : NULL;
    if (!cx) { free(hx); free(lx); return; }
    double *tr = malloc((size_t)n * sizeof(double));
    if (!tr) { free(hx); free(lx); free(cx); vm_set_error(vm, "out of memory"); return; }
    for (int i = 0; i < n; i++) {
        double h = hx[i] - lx[i];
        if (i > 0) {
            double t2 = hx[i] - cx[i - 1]; if (t2 < 0) t2 = -t2;
            double t3 = lx[i] - cx[i - 1]; if (t3 < 0) t3 = -t3;
            double t = t2 > t3 ? t2 : t3;
            tr[i] = t > h ? t : h;
        } else {
            tr[i] = h;
        }
    }
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    /* Wilder RMA（行业标准的 ATR）：首值取前 w 根 TR 的算术平均，之后
     * atr[i] = (atr[i-1]*(w-1) + tr[i]) / w。原来这里是窗口简单平均（SMA），
     * 与看盘软件对不上（同一段数据 1.733 vs 1.659），2026-12 改为野生值。 */
    double prev = 0.0;
    for (int i = 0; i < n; i++) {
        if (i + 1 < w) { list_push(vm, res, val_num(NAN)); continue; }
        if (i + 1 == w) {
            double s = 0.0;
            for (int64_t j = 0; j <= i; j++) s += tr[j];
            prev = s / (double)w;
        } else {
            prev = (prev * (double)(w - 1) + tr[i]) / (double)w;
        }
        list_push(vm, res, val_num(prev));
    }
    free(tr); free(hx); free(lx); free(cx);
    vm_pop(vm);
    *out = val_obj(res);
}

static void native_obv(VM *vm, int argc, Value *args, Value *out) {
    ObjList *Cl, *Vl;
    if (argc < 2 || !arg_list(vm, args[0], &Cl) || !arg_list(vm, args[1], &Vl)) return;
    if (Cl->count != Vl->count || Cl->count < 2) {
        vm_set_error(vm, "obv() needs two equal-length lists (n >= 2)");
        return;
    }
    int n; double *cx = list_to_doubles(vm, Cl, &n);
    double *vx = cx ? list_to_doubles(vm, Vl, &n) : NULL;
    if (!vx) { free(cx); return; }
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    double obv = 0.0;
    list_push(vm, res, val_num(obv));
    for (int i = 1; i < n; i++) {
        double d = cx[i] - cx[i - 1];
        if (d > 0.0) obv += vx[i];
        else if (d < 0.0) obv -= vx[i];
        list_push(vm, res, val_num(obv));
    }
    free(cx); free(vx);
    vm_pop(vm);
    *out = val_obj(res);
}
