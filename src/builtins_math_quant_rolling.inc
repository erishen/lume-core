/* builtins_math_quant_rolling.inc — 量化内建：滚动窗口：mean / stddev / ewma / max / min
 *
 *  builtins_math_quant.inc 的片段, 由它按顺序 #include (单 TU: static 与
 *  注册表不变)。改这里等同于改 builtins_math_quant.inc, build/builtins_math.o
 *  要重建 —— 见 Makefile 的 MATH_INCS。
 */

static void native_rolling_mean(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double wd;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &wd)) return;
    int64_t w = (int64_t)wd;
    if (w < 1) { vm_set_error(vm, "rolling_mean() needs a positive window"); return; }
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (xs) {
        double s = 0.0;
        for (int i = 0; i < n; i++) {
            s += xs[i];
            if (i >= w) s -= xs[i - w];
            list_push(vm, res, val_num(i + 1 >= w ? s / (double)w : NAN));
        }
        free(xs);
    }
    vm_pop(vm);
    *out = val_obj(res);
}

static void native_rolling_stddev(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double wd;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &wd)) return;
    int64_t w = (int64_t)wd;
    if (w < 1) { vm_set_error(vm, "rolling_stddev() needs a positive window"); return; }
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (xs) {
        for (int i = 0; i < n; i++) {
            if (i + 1 < w || w < 2) { list_push(vm, res, val_num(NAN)); continue; }
            int64_t lo = (int64_t)i + 1 - w;
            double m = 0.0;
            for (int64_t j = lo; j <= i; j++) m += xs[j];
            m /= (double)w;
            double s = 0.0;
            for (int64_t j = lo; j <= i; j++) { double d = xs[j] - m; s += d * d; }
            list_push(vm, res, val_num(sqrt(s / (double)(w - 1))));
        }
        free(xs);
    }
    vm_pop(vm);
    *out = val_obj(res);
}

static void native_ewma(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double alpha;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &alpha)) return;
    if (alpha <= 0.0 || alpha > 1.0) {
        vm_set_error(vm, "ewma() needs alpha in (0,1]");
        return;
    }
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (xs) {
        if (n > 0) {
            double e = xs[0];
            list_push(vm, res, val_num(e));
            for (int i = 1; i < n; i++) {
                e = alpha * xs[i] + (1.0 - alpha) * e;
                list_push(vm, res, val_num(e));
            }
        }
        free(xs);
    }
    vm_pop(vm);
    *out = val_obj(res);
}

/* ---- Technical-indicator sequence builtins (2026-10-25, #54) ----
 * Added so the investment-signal side (lume-scanner) can recompute an OHLC
 * series' indicators natively instead of reading Python's ETL columns.
 *
 * rolling_max / rolling_min: trailing-window rolling max/min — the two
 * primitives KDJ / Williams %R / ATR all need. Same shape as rolling_mean
 * (window-1 leading NANs), mirrored byte-for-byte in rt.c.
 *
 * kdj(high, low, close, period) -> {rsv, k, d, j} float lists. rsv is the
 * stochastic position of close in the trailing [high_max - low_min] band
 * (a flat band answers 50, the band midpoint, so no NaN leaks into k/d).
 * k/d are the 1/3-smoothed EWMs of rsv (and of k) seeded at the first
 * valid rsv; j = 3k - 2d. All four columns are full-length lists.
 *
 * williams_r(high, low, close, period) -> float list. -100 at the band
 * high, +100 at the band low; flat band answers 0. Window-1 leading NANs.
 *
 * atr(high, low, close, period) -> float list. True range = max(h-l,
 * |h-prevC|, |l-prevC|) (row 0 drops the NaN prev-C legs), then the
 * rolling_mean of that TR over `period` (period-1 leading NANs).
 *
 * obv(close, volume) -> float list. On-balance volume: +volume on an up
 * day, -volume on a down day, unchanged on a flat day; seeded at 0 (the
 * first element's diff is NaN, matching pandas fillna(0) on cumsum).
 *
 * Every one of these is deterministic given the integer windows, so the
 * interpreter native_* and the native rt.c lume_bi_* stay byte-identical
 * (pinned by tests/quant-consistency.lume). */

static void native_rolling_max(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double wd;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &wd)) return;
    int64_t w = (int64_t)wd;
    if (w < 1) { vm_set_error(vm, "rolling_max() needs a positive window"); return; }
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (xs) {
        for (int i = 0; i < n; i++) {
            if (i + 1 < w) { list_push(vm, res, val_num(NAN)); continue; }
            double m = xs[i + 1 - w];
            for (int64_t j = i + 2 - w; j <= i; j++) if (xs[j] > m) m = xs[j];
            list_push(vm, res, val_num(m));
        }
        free(xs);
    }
    vm_pop(vm);
    *out = val_obj(res);
}

static void native_rolling_min(VM *vm, int argc, Value *args, Value *out) {
    ObjList *L; double wd;
    if (argc < 2 || !arg_list(vm, args[0], &L) || !arg_num(vm, args[1], &wd)) return;
    int64_t w = (int64_t)wd;
    if (w < 1) { vm_set_error(vm, "rolling_min() needs a positive window"); return; }
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    int n; double *xs = list_to_doubles(vm, L, &n);
    if (xs) {
        for (int i = 0; i < n; i++) {
            if (i + 1 < w) { list_push(vm, res, val_num(NAN)); continue; }
            double m = xs[i + 1 - w];
            for (int64_t j = i + 2 - w; j <= i; j++) if (xs[j] < m) m = xs[j];
            list_push(vm, res, val_num(m));
        }
        free(xs);
    }
    vm_pop(vm);
    *out = val_obj(res);
}
