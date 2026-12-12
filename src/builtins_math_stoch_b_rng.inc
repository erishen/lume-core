/* Monte Carlo RNG (2026-10-24): deterministic PCG32 mirroring rt.c's
 * lume_bi_* exactly (same constants, same consume order), so interpreter
 * and native backends stay byte-identical. seed(n) re-bases the stream. */
static uint64_t bi_rng_state = 0x853c49e6748fea9bULL;
static uint64_t bi_rng_inc   = 0xda3e39cb94b95bdbULL;

/* native_shuffle is defined after the list helpers (list_to_doubles etc.)
 * that it needs; the b_* wrappers sit earlier, so forward-declare it. The
 * advanced samplers (2026-10-28) — native_rand_multinomial in particular —
 * are also defined before those list helpers, so forward-declare them too. */
static void native_shuffle(VM *vm, int argc, Value *args, Value *out);
static bool arg_list(VM *vm, Value v, ObjList **out);
static double *list_to_doubles(VM *vm, ObjList *L, int *n);

static uint32_t bi_rng_next(void)
{
    uint64_t old = bi_rng_state;
    bi_rng_state = old * 6364136223846793005ULL + bi_rng_inc;
    uint32_t xs = (uint32_t)(((old >> 18u) ^ old) >> 27u);
    uint32_t rot = (uint32_t)(old >> 59u);
    return (xs >> rot) | (xs << ((32u - rot) & 31u));
}

static void native_seed(VM *vm, int argc, Value *args, Value *out) {
    double s;
    if (argc < 1 || !arg_num(vm, args[0], &s)) return;
    bi_rng_state = (uint64_t)(int64_t)s;
    bi_rng_inc   = 0xda3e39cb94b95bdbULL;
    *out = val_num((double)(int64_t)s);
}

static void native_rand(VM *vm, int argc, Value *args, Value *out) {
    (void)args;
    if (argc != 0) { vm_set_error(vm, "rand() takes no arguments"); return; }
    *out = val_num((double)(bi_rng_next() >> 8) * 0.000000059604644775390625);
}

static void native_rand_range(VM *vm, int argc, Value *args, Value *out) {
    double lo, hi;
    if (argc != 2 || !arg_num(vm, args[0], &lo) || !arg_num(vm, args[1], &hi)) return;
    if (!isfinite(lo) || !isfinite(hi) || hi < lo) {
        vm_set_error(vm, "rand_range(): need lo <= hi, finite");
        return;
    }
    *out = val_num(lo + (hi - lo) * ((double)(bi_rng_next() >> 8) * 0.000000059604644775390625));
}

static void native_rand_int(VM *vm, int argc, Value *args, Value *out) {
    double lo, hi;
    if (argc != 2 || !arg_num(vm, args[0], &lo) || !arg_num(vm, args[1], &hi)) return;
    if (hi < lo) {
        vm_set_error(vm, "rand_int(): need lo <= hi");
        return;
    }
    int64_t a = (int64_t)lo, b = (int64_t)hi;
    uint64_t span = (uint64_t)(b - a) + 1ULL;
    uint64_t r = (uint64_t)bi_rng_next() | ((uint64_t)bi_rng_next() << 32u);
    *out = val_num((double)(a + (int64_t)(r % span)));
}

static void native_rand_normal(VM *vm, int argc, Value *args, Value *out) {
    double mu, sigma;
    if (argc != 2 || !arg_num(vm, args[0], &mu) || !arg_num(vm, args[1], &sigma)) return;
    double u1 = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    double u2 = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    double z = sqrt(-2.0 * log(u1)) * cos(6.28318530717958647693 * u2);
    *out = val_num(mu + sigma * z);
}

static void native_rand_bool(VM *vm, int argc, Value *args, Value *out) {
    double p;
    if (argc < 1 || !arg_num(vm, args[0], &p)) return;
    if (!isfinite(p) || p < 0.0 || p > 1.0) {
        vm_set_error(vm, "rand_bool(): need p in [0,1]");
        return;
    }
    *out = val_num((double)(((double)(bi_rng_next() >> 8) * 0.000000059604644775390625) < p));
}

static void native_rand_exponential(VM *vm, int argc, Value *args, Value *out) {
    double rate;
    if (argc < 1 || !arg_num(vm, args[0], &rate)) return;
    if (!isfinite(rate) || rate <= 0.0) {
        vm_set_error(vm, "rand_exponential(): need rate > 0");
        return;
    }
    double u = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
               + 0.0000000298023223876953125;
    *out = val_num(-log(u) / rate);
}

static void native_rand_poisson(VM *vm, int argc, Value *args, Value *out) {
    double lambda;
    if (argc < 1 || !arg_num(vm, args[0], &lambda)) return;
    if (!isfinite(lambda) || lambda <= 0.0) {
        vm_set_error(vm, "rand_poisson(): need lambda > 0");
        return;
    }
    double l = exp(-lambda);
    if (!(l > 0.0)) {
        vm_set_error(vm, "rand_poisson(): lambda too large (exp underflows)");
        return;
    }
    double p = 1.0;
    int64_t k = 0;
    do {
        k++;
        double u = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                   + 0.0000000298023223876953125;
        p *= u;
    } while (p > l);
    *out = val_num((double)(k - 1));
}

/* Continuous samplers (2026-10-25): gamma / beta / chisq / student_t /
 * cauchy mirroring rt.c's lume_bi_* exactly (same constants, same consume
 * order) — interpreter and native backends stay byte-identical. */
static double bi_gamma_sample(double shape)
{
    if (shape < 1.0)
        return bi_gamma_sample(shape + 1.0)
               * pow((double)(bi_rng_next() >> 8) * 0.000000059604644775390625,
                     1.0 / shape);
    double d = shape - 0.3333333333333333;
    double c = 1.0 / sqrt(9.0 * d);
    for (;;) {
        double u1 = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                    + 0.0000000298023223876953125;
        double u2 = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                    + 0.0000000298023223876953125;
        double z = sqrt(-2.0 * log(u1)) * cos(6.28318530717958647693 * u2);
        double v = (1.0 + c * z);
        v = v * v * v;
        if (v <= 0.0) continue;
        double u = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625;
        if (u < 1.0 - 0.0331 * z * z * z * z) return d * v;
        if (log(u) < 0.5 * z * z + d * (1.0 - v + log(v))) return d * v;
    }
}

