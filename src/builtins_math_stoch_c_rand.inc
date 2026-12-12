static void native_rand_cauchy(VM *vm, int argc, Value *args, Value *out) {
    double loc, scale;
    if (argc < 2 || !arg_num(vm, args[0], &loc) || !arg_num(vm, args[1], &scale)) return;
    if (!isfinite(loc) || !isfinite(scale) || scale <= 0.0) {
        vm_set_error(vm, "rand_cauchy(): need scale > 0");
        return;
    }
    double u = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625;
    *out = val_num(loc + scale * tan(3.14159265358979323846 * (u - 0.5)));
}

static void native_rand_gamma(VM *vm, int argc, Value *args, Value *out) {
    double shape, rate;
    if (argc < 2 || !arg_num(vm, args[0], &shape) || !arg_num(vm, args[1], &rate)) return;
    if (!isfinite(shape) || !isfinite(rate) || shape <= 0.0 || rate <= 0.0) {
        vm_set_error(vm, "rand_gamma(): need shape > 0, rate > 0");
        return;
    }
    *out = val_num(bi_gamma_sample(shape) / rate);
}

static void native_rand_beta(VM *vm, int argc, Value *args, Value *out) {
    double a, b;
    if (argc < 2 || !arg_num(vm, args[0], &a) || !arg_num(vm, args[1], &b)) return;
    if (!isfinite(a) || !isfinite(b) || a <= 0.0 || b <= 0.0) {
        vm_set_error(vm, "rand_beta(): need a > 0, b > 0");
        return;
    }
    double ga = bi_gamma_sample(a);
    double gb = bi_gamma_sample(b);
    *out = val_num(ga / (ga + gb));
}

static void native_rand_chisq(VM *vm, int argc, Value *args, Value *out) {
    double k;
    if (argc < 1 || !arg_num(vm, args[0], &k)) return;
    if (!isfinite(k) || k <= 0.0) {
        vm_set_error(vm, "rand_chisq(): need k > 0");
        return;
    }
    *out = val_num(2.0 * bi_gamma_sample(0.5 * k));
}

static void native_rand_student_t(VM *vm, int argc, Value *args, Value *out) {
    double df;
    if (argc < 1 || !arg_num(vm, args[0], &df)) return;
    if (!isfinite(df) || df <= 0.0) {
        vm_set_error(vm, "rand_student_t(): need df > 0");
        return;
    }
    double u1 = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    double u2 = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    double z = sqrt(-2.0 * log(u1)) * cos(6.28318530717958647693 * u2);
    double v = 2.0 * bi_gamma_sample(0.5 * df);
    *out = val_num(z / sqrt(v / df));
}

/* Inverse-transform samplers (2026-10-26): geometric / weibull / logistic
 * / pareto / laplace mirroring rt.c's lume_bi_* exactly (same constants,
 * same one-draw consume order). All use the 2^-25 anti-zero bias; invalid
 * parameters error (native side answers -1 / NAN). */
static void native_rand_geometric(VM *vm, int argc, Value *args, Value *out) {
    double p;
    if (argc < 1 || !arg_num(vm, args[0], &p)) return;
    if (!isfinite(p) || p <= 0.0 || p > 1.0) {
        vm_set_error(vm, "rand_geometric(): need p in (0, 1]");
        return;
    }
    double ub = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    *out = val_num((double)(int64_t)floor(log(ub) / log(1.0 - p)));
}

static void native_rand_weibull(VM *vm, int argc, Value *args, Value *out) {
    double shape, scale;
    if (argc < 2 || !arg_num(vm, args[0], &shape) || !arg_num(vm, args[1], &scale)) return;
    if (!isfinite(shape) || !isfinite(scale) || shape <= 0.0 || scale <= 0.0) {
        vm_set_error(vm, "rand_weibull(): need shape > 0, scale > 0");
        return;
    }
    double ub = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    *out = val_num(scale * pow(-log(ub), 1.0 / shape));
}

static void native_rand_logistic(VM *vm, int argc, Value *args, Value *out) {
    double mu, s;
    if (argc < 2 || !arg_num(vm, args[0], &mu) || !arg_num(vm, args[1], &s)) return;
    if (!isfinite(mu) || !isfinite(s) || s <= 0.0) {
        vm_set_error(vm, "rand_logistic(): need scale s > 0");
        return;
    }
    double ub = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    *out = val_num(mu + s * log(ub / (1.0 - ub)));
}

static void native_rand_pareto(VM *vm, int argc, Value *args, Value *out) {
    double xm, alpha;
    if (argc < 2 || !arg_num(vm, args[0], &xm) || !arg_num(vm, args[1], &alpha)) return;
    if (!isfinite(xm) || !isfinite(alpha) || xm <= 0.0 || alpha <= 0.0) {
        vm_set_error(vm, "rand_pareto(): need xm > 0, alpha > 0");
        return;
    }
    double ub = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    *out = val_num(xm / pow(ub, 1.0 / alpha));
}

static void native_rand_laplace(VM *vm, int argc, Value *args, Value *out) {
    double mu, b;
    if (argc < 2 || !arg_num(vm, args[0], &mu) || !arg_num(vm, args[1], &b)) return;
    if (!isfinite(mu) || !isfinite(b) || b <= 0.0) {
        vm_set_error(vm, "rand_laplace(): need scale b > 0");
        return;
    }
    double ub = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    double s = (ub < 0.5) ? -1.0 : 1.0;
    *out = val_num(mu - b * s * log(1.0 - 2.0 * fabs(ub - 0.5)));
}

/* Mixed samplers (2026-10-27): binomial / lognormal / gumbel / rayleigh /
 * triangular mirroring rt.c's lume_bi_* exactly (same constants, same
 * consume order). rand_binomial takes an integer n and a probability p;
 * invalid parameters error (native side answers -1 / NAN). */
static void native_rand_binomial(VM *vm, int argc, Value *args, Value *out) {
    double n, p;
    if (argc < 2 || !arg_num(vm, args[0], &n) || !arg_num(vm, args[1], &p)) return;
    if (n < 0.0 || !isfinite(p) || p < 0.0 || p > 1.0) {
        vm_set_error(vm, "rand_binomial(): need n >= 0, p in [0, 1]");
        return;
    }
    int64_t nn = (int64_t)n;
    int64_t k = 0;
    for (int64_t i = 0; i < nn; i++) {
        double u = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625;
        if (u < p) k++;
    }
    *out = val_num((double)k);
}

static void native_rand_lognormal(VM *vm, int argc, Value *args, Value *out) {
    double mu, sigma;
    if (argc < 2 || !arg_num(vm, args[0], &mu) || !arg_num(vm, args[1], &sigma)) return;
    if (!isfinite(mu) || !isfinite(sigma) || sigma <= 0.0) {
        vm_set_error(vm, "rand_lognormal(): need sigma > 0");
        return;
    }
    double u1 = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    double u2 = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    double z = sqrt(-2.0 * log(u1)) * cos(6.28318530717958647693 * u2);
    *out = val_num(exp(mu + sigma * z));
}

static void native_rand_gumbel(VM *vm, int argc, Value *args, Value *out) {
    double mu, beta;
    if (argc < 2 || !arg_num(vm, args[0], &mu) || !arg_num(vm, args[1], &beta)) return;
    if (!isfinite(mu) || !isfinite(beta) || beta <= 0.0) {
        vm_set_error(vm, "rand_gumbel(): need scale beta > 0");
        return;
    }
    double ub = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    *out = val_num(mu - beta * log(-log(ub)));
}

static void native_rand_rayleigh(VM *vm, int argc, Value *args, Value *out) {
    double scale;
    if (argc < 1 || !arg_num(vm, args[0], &scale)) return;
    if (!isfinite(scale) || scale <= 0.0) {
        vm_set_error(vm, "rand_rayleigh(): need scale > 0");
        return;
    }
    double ub = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                + 0.0000000298023223876953125;
    *out = val_num(scale * sqrt(-2.0 * log(ub)));
}

static void native_rand_triangular(VM *vm, int argc, Value *args, Value *out) {
    double lo, hi;
    if (argc < 2 || !arg_num(vm, args[0], &lo) || !arg_num(vm, args[1], &hi)) return;
    if (!isfinite(lo) || !isfinite(hi) || hi <= lo) {
        vm_set_error(vm, "rand_triangular(): need hi > lo");
        return;
    }
    double u = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625;
    double span = hi - lo;
    if (u < 0.5)
        *out = val_num(lo + sqrt(0.5 * u) * span);
    else
        *out = val_num(hi - sqrt(0.5 * (1.0 - u)) * span);
}

/* Advanced samplers (2026-10-28): zipf / negative-binomial / erlang /
 * von Mises / multinomial mirroring rt.c's lume_bi_* exactly (same
 * constants, same consume order). rand_multinomial answers a fresh int
 * list; the rest are scalars (zipf / negative-binomial TY_INT, erlang /
 * von Mises TY_FLOAT). Invalid parameters error on the interpreter
 * (native side answers -1 / NAN / an empty list). */
static void native_rand_zipf(VM *vm, int argc, Value *args, Value *out) {
    double n, s;
    if (argc < 2 || !arg_num(vm, args[0], &n) || !arg_num(vm, args[1], &s)) return;
    if (n < 1.0 || !isfinite(s) || s <= 1.0) {
        vm_set_error(vm, "rand_zipf(): need n >= 1, s > 1");
        return;
    }
    int64_t nn = (int64_t)n;
    double total = 0.0;
    for (int64_t i = 1; i <= nn; i++) total += pow((double)i, -s);
    double t = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625 * total;
    double acc = 0.0;
    int64_t ans = nn;
    for (int64_t i = 1; i <= nn; i++) {
        acc += pow((double)i, -s);
        if (t < acc) { ans = i; break; }
    }
    *out = val_num((double)ans);
}

static void native_rand_negative_binomial(VM *vm, int argc, Value *args, Value *out) {
    double r, p;
    if (argc < 2 || !arg_num(vm, args[0], &r) || !arg_num(vm, args[1], &p)) return;
    if (r < 1.0 || !isfinite(p) || p <= 0.0 || p >= 1.0) {
        vm_set_error(vm, "rand_negative_binomial(): need r >= 1, p in (0, 1)");
        return;
    }
    int64_t rr = (int64_t)r;
    int64_t k = 0;
    double lq = log(1.0 - p);
    for (int64_t i = 0; i < rr; i++) {
        double ub = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                    + 0.0000000298023223876953125;
        k += (int64_t)(log(ub) / lq);
    }
    *out = val_num((double)k);
}

static void native_rand_erlang(VM *vm, int argc, Value *args, Value *out) {
    double k, rate;
    if (argc < 2 || !arg_num(vm, args[0], &k) || !arg_num(vm, args[1], &rate)) return;
    if (k < 1.0 || !isfinite(rate) || rate <= 0.0) {
        vm_set_error(vm, "rand_erlang(): need k >= 1, rate > 0");
        return;
    }
    int64_t kk = (int64_t)k;
    double s = 0.0;
    for (int64_t i = 0; i < kk; i++) {
        double ub = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                    + 0.0000000298023223876953125;
        s += -log(ub) / rate;
    }
    *out = val_num(s);
}

static void native_rand_von_mises(VM *vm, int argc, Value *args, Value *out) {
    double mu, kappa;
    if (argc < 2 || !arg_num(vm, args[0], &mu) || !arg_num(vm, args[1], &kappa)) return;
    if (!isfinite(mu) || !isfinite(kappa) || kappa < 0.0) {
        vm_set_error(vm, "rand_von_mises(): need kappa >= 0");
        return;
    }
    if (kappa == 0.0) {
        double u = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625;
        *out = val_num(mu + (u - 0.5) * 6.28318530717958647693);
        return;
    }
    double tau = 1.0 + sqrt(1.0 + 4.0 * kappa * kappa);
    double rho = (tau - sqrt(2.0 * tau)) / (2.0 * kappa);
    if (rho == 0.0) {
        double u = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625;
        *out = val_num(mu + (u - 0.5) * 6.28318530717958647693);
        return;
    }
    double r = (1.0 + rho * rho) / (2.0 * rho);
    for (;;) {
        double u1 = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625;
        double u2 = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625
                    + 0.0000000298023223876953125;
        double z = cos(3.14159265358979323846 * u1);
        double f = (1.0 + r * z) / (r + z);
        double c = kappa * (r - f);
        if (c * (2.0 - c) - u2 > 0.0 || log(c / u2) + 1.0 - c >= 0.0) {
            *out = val_num(mu + (u1 < 0.5 ? -1.0 : 1.0) * acos(f));
            return;
        }
    }
}

static void native_rand_multinomial(VM *vm, int argc, Value *args, Value *out) {
    double n;
    ObjList *L;
    if (argc < 2 || !arg_num(vm, args[0], &n) || !arg_list(vm, args[1], &L)) return;
    if (n < 0.0 || n != n) { vm_set_error(vm, "rand_multinomial(): need n >= 0"); return; }
    int64_t nn = (int64_t)n;
    int m; double *w = list_to_doubles(vm, L, &m);
    if (!w) return;
    if (m < 1) { free(w); vm_set_error(vm, "rand_multinomial(): need a non-empty probs list"); return; }
    double total = 0.0;
    for (int i = 0; i < m; i++) {
        if (w[i] < 0.0 || w[i] != w[i]) { free(w); vm_set_error(vm, "rand_multinomial(): probs must be non-negative"); return; }
        total += w[i];
    }
    if (!(total > 0.0)) { free(w); vm_set_error(vm, "rand_multinomial(): probs must sum to > 0"); return; }
    int64_t *cnt = (int64_t *)malloc((size_t)m * sizeof(int64_t));
    if (!cnt) { free(w); vm_set_error(vm, "out of memory"); return; }
    for (int i = 0; i < m; i++) cnt[i] = 0;
    for (int64_t j = 0; j < nn; j++) {
        double t = (double)(bi_rng_next() >> 8) * 0.000000059604644775390625 * total;
        double acc = 0.0;
        for (int i = 0; i < m; i++) {
            acc += w[i];
            if (t < acc) { cnt[i]++; break; }
        }
    }
    free(w);
    Obj *res = AS_OBJ(make_list(vm));
    vm_push(vm, val_obj(res));
    for (int i = 0; i < m; i++) list_push(vm, res, val_int(cnt[i]));
    free(cnt);
    vm_pop(vm);
    *out = val_obj(res);
}

