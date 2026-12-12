static void native_gamma(VM *vm, int argc, Value *args, Value *out) {
    double x;
    if (argc < 1 || !arg_num(vm, args[0], &x)) return;
    if (x <= 0.0) {
        vm_set_error(vm, "gamma(): argument must be positive");
        return;
    }
    *out = val_num(bi_gamma(x));
}

static void native_lgamma(VM *vm, int argc, Value *args, Value *out) {
    double x;
    if (argc < 1 || !arg_num(vm, args[0], &x)) return;
    if (x <= 0.0) {
        vm_set_error(vm, "lgamma(): argument must be positive");
        return;
    }
    *out = val_num(bi_lgamma(x));
}

static void native_igamma(VM *vm, int argc, Value *args, Value *out) {
    double a, x;
    if (argc < 2) { vm_set_error(vm, "igamma() expects two numbers"); return; }
    if (!arg_num(vm, args[0], &a) || !arg_num(vm, args[1], &x)) return;
    double r = bi_igamma(a, x);
    if (isnan(r)) { vm_set_error(vm, "igamma(): bad arguments (a > 0, x >= 0)"); return; }
    *out = val_num(r);
}

static void native_ibeta(VM *vm, int argc, Value *args, Value *out) {
    double a, b, x;
    if (argc < 3) { vm_set_error(vm, "ibeta() expects three numbers"); return; }
    if (!arg_num(vm, args[0], &a) || !arg_num(vm, args[1], &b) ||
        !arg_num(vm, args[2], &x)) return;
    double r = bi_ibeta(a, b, x);
    if (isnan(r)) {
        vm_set_error(vm, "ibeta(): bad arguments (a > 0, b > 0, 0 <= x <= 1)");
        return;
    }
    *out = val_num(r);
}

static void native_tdist_cdf(VM *vm, int argc, Value *args, Value *out) {
    double t, df;
    if (argc < 2) { vm_set_error(vm, "tdist_cdf() expects two numbers"); return; }
    if (!arg_num(vm, args[0], &t) || !arg_num(vm, args[1], &df)) return;
    double r = bi_tdist_cdf(t, df);
    if (isnan(r)) { vm_set_error(vm, "tdist_cdf(): bad arguments (df > 0)"); return; }
    *out = val_num(r);
}

static void native_chisq_cdf(VM *vm, int argc, Value *args, Value *out) {
    double x, df;
    if (argc < 2) { vm_set_error(vm, "chisq_cdf() expects two numbers"); return; }
    if (!arg_num(vm, args[0], &x) || !arg_num(vm, args[1], &df)) return;
    double r = bi_chisq_cdf(x, df);
    if (isnan(r)) { vm_set_error(vm, "chisq_cdf(): bad arguments (df > 0)"); return; }
    *out = val_num(r);
}

Value b_normcdf(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_normcdf); }
Value b_norminv(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_norminv); }
Value b_seed(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_seed); }
Value b_rand(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_rand); }
Value b_rand_range(VM *vm, int argc, Value *args){ return vm_native(vm, argc, args, native_rand_range); }
Value b_rand_int(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_rand_int); }
Value b_rand_normal(VM *vm, int argc, Value *args){ return vm_native(vm, argc, args, native_rand_normal); }
Value b_rand_bool(VM *vm, int argc, Value *args)        { return vm_native(vm, argc, args, native_rand_bool); }
Value b_rand_exponential(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_rand_exponential); }
Value b_rand_poisson(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_rand_poisson); }
Value b_shuffle(VM *vm, int argc, Value *args)          { return vm_native(vm, argc, args, native_shuffle); }
Value b_rand_cauchy(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_rand_cauchy); }
Value b_rand_gamma(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_rand_gamma); }
Value b_rand_beta(VM *vm, int argc, Value *args)        { return vm_native(vm, argc, args, native_rand_beta); }
Value b_rand_chisq(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_rand_chisq); }
Value b_rand_student_t(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_rand_student_t); }
Value b_rand_geometric(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_rand_geometric); }
Value b_rand_weibull(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_rand_weibull); }
Value b_rand_logistic(VM *vm, int argc, Value *args)    { return vm_native(vm, argc, args, native_rand_logistic); }
Value b_rand_pareto(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_rand_pareto); }
Value b_rand_laplace(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_rand_laplace); }
Value b_rand_binomial(VM *vm, int argc, Value *args)    { return vm_native(vm, argc, args, native_rand_binomial); }
Value b_rand_lognormal(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_rand_lognormal); }
Value b_rand_gumbel(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_rand_gumbel); }
Value b_rand_rayleigh(VM *vm, int argc, Value *args)    { return vm_native(vm, argc, args, native_rand_rayleigh); }
Value b_rand_triangular(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_rand_triangular); }
Value b_rand_zipf(VM *vm, int argc, Value *args)        { return vm_native(vm, argc, args, native_rand_zipf); }
Value b_rand_negative_binomial(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_rand_negative_binomial); }
Value b_rand_erlang(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_rand_erlang); }
Value b_rand_von_mises(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_rand_von_mises); }
Value b_rand_multinomial(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_rand_multinomial); }
Value b_sim_gbm(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_sim_gbm); }
Value b_sim_bridge(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_sim_bridge); }
Value b_sim_ou(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_sim_ou); }
Value b_sim_merton(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_sim_merton); }
Value b_bs_call(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_bs_call); }
Value b_bs_put(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_bs_put); }
Value b_bs_delta_call(VM *vm, int argc, Value *args){ return vm_native(vm, argc, args, native_bs_delta_call); }
Value b_bs_delta_put(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_bs_delta_put); }
Value b_bs_gamma(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_bs_gamma); }
Value b_bs_vega(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_bs_vega); }
Value b_z_test(VM *vm, int argc, Value *args)        { return vm_native(vm, argc, args, native_z_test); }
Value b_z_pvalue(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_z_pvalue); }
Value b_tstat(VM *vm, int argc, Value *args)         { return vm_native(vm, argc, args, native_tstat); }
Value b_ttest_p(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_ttest_p); }
Value b_chisq_stat(VM *vm, int argc, Value *args)    { return vm_native(vm, argc, args, native_chisq_stat); }
Value b_chisq_p(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_chisq_p); }
Value b_f_stat(VM *vm, int argc, Value *args)        { return vm_native(vm, argc, args, native_f_stat); }
Value b_f_pvalue(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_f_pvalue); }
Value b_rand_dirichlet(VM *vm, int argc, Value *args)    { return vm_native(vm, argc, args, native_rand_dirichlet); }
Value b_rand_binormal(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_rand_binormal); }
Value b_rand_gauss_copula(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_rand_gauss_copula); }
Value b_rand_t_copula(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_rand_t_copula); }
Value b_erf(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_erf); }
Value b_gamma(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_gamma); }
Value b_lgamma(VM *vm, int argc, Value *args)    { return vm_native(vm, argc, args, native_lgamma); }
Value b_igamma(VM *vm, int argc, Value *args)    { return vm_native(vm, argc, args, native_igamma); }
Value b_ibeta(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_ibeta); }
Value b_tdist_cdf(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_tdist_cdf); }
Value b_chisq_cdf(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_chisq_cdf); }

