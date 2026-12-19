void scope_put(CScope *s, const char *name, Type *t) {
    for (CSym *it = s->syms; it; it = it->next) {
        if (strcmp(it->name, name) == 0) { it->type = t; return; }
    }
    CSym *sym = calloc(1, sizeof(CSym));
    sym->name = strdup(name);
    sym->type = t;
    sym->next = s->syms;
    s->syms = sym;
}

/* 声明入口: 同层重名直接编译错(用户声明之间)。历史上 let/变量与 func 进
 * 同一个 CScope, scope_put 覆盖式写入——`let crm_lock` + `export func
 * crm_lock()` 编译全绿、运行时按声明顺序静默覆盖, 只在 fork worker 里炸
 * (最坏一类 bug)。只查当前层不沿 parent 链, 内层遮蔽(shadowing)照常
 * 允许; 与内置函数重名也放行(用户声明遮蔽内置名是既有合法用法, 如
 * `let type = "x"`)。 */
/* Single source of truth for the builtin name list. The two consumers below —
 * the is_builtin_name() guard and the loose scope seeding in type_check_init —
 * each used to carry their own copy, so adding a builtin meant editing two
 * lists that nobody checked against each other. */
const char *const LUME_BUILTIN_NAMES[] = {
    "run", "print", "str", "int", "len", "keys", "get",
    /* SQLite (2026-10-12, builtins_sql.c): registered in every build;
     * without libsqlite3 the runtime stub reports the missing dep. */
    "sql_query", "sql_write", "sql_tx_query",
    /* SQLite transactions (2026-10-20, P6): sql_tx_begin returns a
     * GC-finalized handle; sql_tx_exec / commit / rollback take it. */
    "sql_tx_begin", "sql_tx_exec", "sql_tx_commit", "sql_tx_rollback",
    "json", "stringify", "typeof", "error", "num_str", "now", "vm_stats", "el", "render", "html",
    "float", "bool", "string", "type", "Result", /* type words usable as idents */
    "write", "read", /* built-in verb groups (see seed_verb_groups) */
    "env", "argv", "files", "read_file", "read_stdin", "write_file", "mkdir", "unlink", "rename", "strftime", "put",
    "range", "map", "filter", "reduce", /* collection tools */
    /* sql_query / sql_write: host build only. */
    "lock_file", "unlock_file", /* flock advisory lock (invest ledger) */
    "tools", "skills", "mcps",
    "discovery_endpoints", "catalog", /* discovery builtins */
    "push", "try", /* collection / error handling (2026-09-27) */
    "sort", "str_match", "regex", /* collection / string search (2026-10-11) */
    "multipart", /* multipart/form-data parser (2026-11-09, P13) */
    "replace", /* string builtins (2026-09-27) */
    "upper", "lower", "capitalize", "trim", "contains", "split", "join",
    "substr", /* string tools (2026-10-08, P4a codegen) */
    "url_encode", /* RFC3986 percent-encode (2026-12-12, sitemap/canonical 规范化) */
    "len_chars", "substr_chars", /* 码点视角的字符串内建（2026-12-19） */
    "fmt_cents", /* integer cents -> fixed-decimal string (P20-1, 2026-12-05) */
    "crypt_sha512", /* sha512 crypt hash (2026-09-29) */
    "sha256", "hmac_sha256", /* message digests, hex out (2026-10-15, payment signing) */
    "hex_decode", /* hex → 原始字节串（2026-11-28，SigV4 派生密钥链支撑） */
    "inflate_raw", "inflate", "inflate_gzip", /* DEFLATE/zlib/gzip 解压（2026-12-05，纯 Lume 解 zip/xlsx） */
    "deflate_raw", "deflate_gzip", /* 反向打包 */
    "base64_encode", "base64_decode", /* RFC 4648, binary-safe (2026-10-16, PayPal OAuth2 Basic) */
    "ed25519_pubkey", "ed25519_sign", "ed25519_verify", "ed25519_keypair", /* RFC 8032, hex in/out (2026-10-31) */
    "crypt_verify", "const_time_eq", /* strong-hash verify + ct compare (2026-11-04, P3) */
    /* math builtins (2026-09-28, builtins_math.c) */
    "abs", "sqrt", "exp", "log", "ln", "pow", "floor", "ceil", "round",
    "min", "max", "pi", "e",
    /* 整数除法/求模 (语言演进提案 P0-2, 2026-11-01) */
    "div", "mod",
    /* 整数位运算 (语言演进提案 P1-5, 2026-11-01) */
    "shl", "shr", "bitand", "bit_or", "bit_xor",
    /* bitor 别名 (2026-11-04 自 lume e75d836 移植): 兼容既有 lume 代码 */
    "bitor",
    /* 确定性 RNG (语言演进提案 P1-4, 2026-11-01)：纯函数式 splitmix64 */
    "rand_next", "rand_float",
    /* trig / hyperbolic / inverse-trig (信息计算科学扩展, 2026-10-31) */
    "sin", "cos", "tan", "asin", "acos", "atan", "atan2",
    "sinh", "cosh", "tanh", "asinh", "acosh", "atanh",
    /* statistical distribution builtins (2026-10-20, builtins_math.c + rt.c) */
    "normcdf", "norminv", "erf", "gamma", "lgamma", "igamma", "ibeta", "tdist_cdf", "chisq_cdf",
    /* Monte Carlo RNG (2026-10-24, builtins_math.c + rt.c) */
    "seed", "rand", "rand_range", "rand_int", "rand_normal",
    "rand_bool", "rand_exponential", "rand_poisson", "shuffle",
    "rand_cauchy", "rand_gamma", "rand_beta", "rand_chisq", "rand_student_t",
    "rand_geometric", "rand_weibull", "rand_logistic", "rand_pareto", "rand_laplace",
    "rand_binomial", "rand_lognormal", "rand_gumbel", "rand_rayleigh", "rand_triangular",
    "rand_zipf", "rand_negative_binomial", "rand_erlang", "rand_von_mises", "rand_multinomial",
    "sim_gbm", "sim_bridge", "sim_ou", "sim_merton", "sim_portfolio",
    "bs_call", "bs_put", "bs_delta_call", "bs_delta_put", "bs_gamma", "bs_vega",
    "z_test", "z_pvalue", "tstat", "ttest_p", "chisq_stat", "chisq_p",
    "f_stat", "f_pvalue",
    "rand_dirichlet", "rand_binormal", "rand_gauss_copula", "rand_t_copula",
    "bootstrap_mean_ci", "bootstrap_median_ci", "bootstrap_stddev_ci", "bootstrap_se_mean",
    "value_at_risk", "expected_shortfall", "sharpe_ratio", "sortino_ratio",
    "rolling_sharpe", "rolling_sortino", "rolling_var", "rolling_cvar",
    "rsi", "macd", "bollinger",
    "rolling_max", "rolling_min", "kdj", "williams_r", "atr", "obv",
    "alpha_beta", "information_ratio", "calmar_ratio",
    "autocorrelation", "treynor_ratio", "omega_ratio",
    "rank", "spearman", "ic",
    "annualized_return", "geometric_return", "annualized_volatility", "sharpe_annualized",
    "cumulative_return",
    "semivariance", "downside_deviation", "param_var", "kelly_fraction",
    "profit_factor", "win_rate", "avg_win", "avg_loss",
    "max_consecutive_losses",
    /* quant builtins (2026-10-24, builtins_math.c + rt.c) */
    "mean", "variance", "stddev", "median", "percentile",
    "covariance", "correlation", "linreg", "pct_change", "max_drawdown",
    "skew", "kurtosis", "rolling_mean", "rolling_stddev", "ewma",
    /* matmul (2026-11-11, wall 3): C-kernel dense matmul, A·B -> float[][] */
    "matmul",
    /* GBDT regression (2026-11-26, interpreter-only) */
    "gbdt_fit", "gbdt_predict",
    /* outbound HTTP (2026-10-04, builtins_http.c) */
    "http_get",
    /* HTTP verbs that carry a body (2026-10-05) */
    "http_post", "http_put", "http_patch",
    "http_delete", /* same as http_get: no body */
    /* inbound SSE (P17): interpreter-only like spawn, see TODO.md */
    "http_stream_open", "http_stream_read", "http_stream_close",
    /* P18 server-side SSE push: sse_open()/sse_send(x)/sse_close() drive the
     * live response; interpreter-only, mirror of the http_stream_* gating. */
    "sse_open", "sse_send", "sse_close",
    /* P14 gated child processes (builtins_spawn.c). Registered unconditionally
     * so scripts type-check; the runtime refuses every call unless the
     * --spawn / LUME_SPAWN_ALLOW gate is opened. */
    "spawn", "proc_read", "proc_wait", "proc_kill",
    /* 节点间点对点通讯 (builtins_peer.c): opt-IN --peer / LUME_PEER=1.
     * 名字恒注册(类型检查可见), 未开闸时调用返回 {ok:false, err}。 */
    "peer_send", "peer_verify", "peer_node", "peer_nonce",
    /* 任务委派观察 (builtins_delegate.c): opt-IN --delegate / LUME_DELEGATE=1.
     * 名字恒注册(类型检查可见), 未开闸时调用返回 {ok:false, err}。 */
    "delegate_submit", "delegate_observe", "delegate_status",
};

const size_t LUME_BUILTIN_COUNT =
    sizeof(LUME_BUILTIN_NAMES) / sizeof(LUME_BUILTIN_NAMES[0]);

/* Builtin arity contract — the single source of truth for how many arguments
 * each builtin accepts, transcribed from the runtime implementations in
 * builtins*.c (every b_* wrapper forwards to a native_* that guards on argc).
 *
 * Previously every builtin was seeded into the type scope as TY_ANY, so the
 * call checker skipped arity entirely and `str()` (zero args) compiled and
 * only failed at the LLVM backend. Seeding the listed builtins as TY_FUNC lets
 * the checker enforce arity up front.
 *
 *   max == -1 : variadic — at least `min` args required, extra args accepted
 *               (the runtime ignores them, e.g. print()/min()/get(m,k,d)).
 *   max == min: exactly that many args.
 *   otherwise  : bounded optional upper, mirroring the runtime's `argc > max`
 *               ceiling (sql_query / sql_write).
 *
 * The contract is deliberately derived from the runtime's own `argc < min`,
 * `argc != K` and `argc > M` guards, so it never rejects a program the
 * interpreter would accept — no regression on valid code. Builtins absent from
 * this table (type words like `type`/`Result`, verb groups like `write`/`read`)
 * keep the old loose TY_ANY seeding. `str`/`int`/`float`/`string`/`bool` are
 * variadic with min 1 because they also serve as map accessors
 * (str(m,"field") == str(get(m,"field")) — builtins.c value_from_map), which
 * the native backends now lower by desugaring to a get() read (emit_get_call
 * in codegen_call.c / llvm_cg_call.inc). `json`/`stringify` are variadic for a
 * different reason: the interpreter accepts extra arguments and ignores them
 * (native_json / native_stringify only look at args[0]), so the contract
 * records that rather than rejecting programs the interpreter runs. */
typedef struct { const char *name; int min; int max; } BuiltinSig;
static const BuiltinSig LUME_BUILTIN_SIG[] = {
    /* exact arity */
    {"len",1,1}, {"keys",1,1}, {"json",1,-1}, {"stringify",1,-1},
    {"typeof",1,1}, {"error",1,1}, {"num_str",1,1},
    {"render",1,1}, {"sort",1,1}, {"str_match",2,2}, {"regex",2,2},
    {"multipart",2,2},
    {"sha256",1,1}, {"base64_encode",1,1}, {"base64_decode",1,1},
    {"hex_decode",1,1},
    {"inflate_raw",1,1}, {"inflate",1,1}, {"inflate_gzip",1,1},
    {"deflate_raw",1,2}, {"deflate_gzip",1,2},
    {"ed25519_pubkey",1,1}, {"ed25519_sign",2,2}, {"ed25519_verify",3,3}, {"ed25519_keypair",0,0},
    {"crypt_verify",2,2}, {"const_time_eq",2,2},
    {"pow",2,2}, {"hmac_sha256",2,2}, {"push",2,2}, {"map",2,2}, {"filter",2,2},
    {"reduce",3,3}, {"igamma",2,2}, {"ibeta",3,3}, {"tdist_cdf",2,2}, {"chisq_cdf",2,2},
    {"matmul",2,2},
    {"sql_tx_begin",1,1}, {"sql_tx_exec",2,3}, {"sql_tx_commit",1,1}, {"sql_tx_rollback",1,1},
    {"normcdf",1,1}, {"norminv",1,1}, {"erf",1,1}, {"gamma",1,1}, {"lgamma",1,1},
    {"seed",1,1}, {"rand",0,0}, {"rand_range",2,2}, {"rand_int",2,2}, {"rand_normal",2,2},
    {"rand_bool",1,1}, {"rand_exponential",1,1}, {"rand_poisson",1,1}, {"shuffle",1,1},
    {"rand_cauchy",2,2}, {"rand_gamma",2,2}, {"rand_beta",2,2}, {"rand_chisq",1,1}, {"rand_student_t",1,1},
    {"rand_geometric",1,1}, {"rand_weibull",2,2}, {"rand_logistic",2,2}, {"rand_pareto",2,2}, {"rand_laplace",2,2},
    {"rand_binomial",2,2}, {"rand_lognormal",2,2}, {"rand_gumbel",2,2}, {"rand_rayleigh",1,1}, {"rand_triangular",2,2},
    {"rand_zipf",2,2}, {"rand_negative_binomial",2,2}, {"rand_erlang",2,2}, {"rand_von_mises",2,2}, {"rand_multinomial",2,2},
    {"sim_gbm",5,5}, {"sim_bridge",5,5}, {"sim_ou",6,6}, {"sim_merton",8,8}, {"sim_portfolio",2,2},
    {"bs_call",5,5}, {"bs_put",5,5}, {"bs_delta_call",5,5}, {"bs_delta_put",5,5}, {"bs_gamma",5,5}, {"bs_vega",5,5},
    {"z_test",3,3}, {"z_pvalue",1,1}, {"tstat",2,2}, {"ttest_p",2,2}, {"chisq_stat",2,2}, {"chisq_p",2,2},
    {"f_stat",2,2}, {"f_pvalue",3,3},
    {"rand_dirichlet",1,1}, {"rand_binormal",6,6}, {"rand_gauss_copula",2,2}, {"rand_t_copula",3,3},
    {"bootstrap_mean_ci",3,3}, {"bootstrap_median_ci",3,3}, {"bootstrap_stddev_ci",3,3}, {"bootstrap_se_mean",2,2},
    {"value_at_risk",2,2}, {"expected_shortfall",2,2}, {"sharpe_ratio",2,2}, {"sortino_ratio",2,2},
    {"rolling_sharpe",3,3}, {"rolling_sortino",3,3}, {"rolling_var",3,3}, {"rolling_cvar",3,3},
    {"rsi",2,2}, {"macd",4,4}, {"bollinger",3,3},
    {"rolling_max",2,2}, {"rolling_min",2,2},
    {"kdj",4,4}, {"williams_r",4,4}, {"atr",4,4}, {"obv",2,2},
    {"alpha_beta",3,3}, {"information_ratio",2,2}, {"calmar_ratio",1,1},
    {"autocorrelation",2,2}, {"treynor_ratio",3,3}, {"omega_ratio",2,2},
    {"rank",1,1}, {"spearman",2,2}, {"ic",3,3},
    {"annualized_return",1,1}, {"geometric_return",1,1}, {"annualized_volatility",1,1},
    {"sharpe_annualized",2,2}, {"cumulative_return",1,1},
    {"semivariance",1,1}, {"downside_deviation",2,2},
    {"param_var",2,2}, {"kelly_fraction",1,1},
    {"profit_factor",1,1}, {"win_rate",1,1}, {"avg_win",1,1},
    {"avg_loss",1,1}, {"max_consecutive_losses",1,1},
    {"abs",1,1}, {"sqrt",1,1}, {"exp",1,1}, {"log",1,1}, {"ln",1,1},
    {"div",2,2}, {"mod",2,2},
    {"shl",2,2}, {"shr",2,2}, {"bitand",2,2}, {"bit_or",2,2}, {"bit_xor",2,2},
    {"bitor",2,2},
    {"rand_next",1,1}, {"rand_float",1,1},
    {"floor",1,1}, {"ceil",1,1}, {"round",1,1},
    {"sin",1,1}, {"cos",1,1}, {"tan",1,1}, {"asin",1,1}, {"acos",1,1},
    {"atan",1,1}, {"atan2",2,2}, {"sinh",1,1}, {"cosh",1,1}, {"tanh",1,1},
    {"asinh",1,1}, {"acosh",1,1}, {"atanh",1,1},
    {"mean",1,1}, {"variance",1,1}, {"stddev",1,1}, {"median",1,1},
    {"percentile",2,2}, {"covariance",2,2}, {"correlation",2,2}, {"linreg",2,2},
    {"pct_change",1,1}, {"max_drawdown",1,1},
    {"skew",1,1}, {"kurtosis",1,1}, {"rolling_mean",2,2}, {"rolling_stddev",2,2},
    {"ewma",2,2},
    /* gbdt_fit has 5 optional args (2 required); gbdt_predict 2 required */
    {"gbdt_fit",2,6}, {"gbdt_predict",2,2},
    {"strftime",2,2}, {"vm_stats",0,0}, {"replace",3,3}, {"put",3,3},
    {"url_encode",1,1}, /* RFC3986 percent-encode (2026-12-12) */
    /* bounded optional upper (runtime: argc > max rejected) */
    {"sql_query",1,3}, {"sql_write",1,3}, {"sql_tx_query",2,3},
    /* variadic / optional (runtime: argc < min rejected, extra args accepted) */
    {"print",0,-1}, {"run",0,-1},
    {"str",1,-1}, {"int",1,-1}, {"float",1,-1}, {"string",1,-1}, {"bool",1,-1},
    {"get",2,-1}, {"range",1,-1}, {"now",0,-1}, {"argv",0,-1},
    {"files",1,-1}, {"read_file",1,-1}, {"read_stdin",0,-1}, {"write_file",2,-1},
    {"mkdir",1,-1}, {"unlink",1,-1}, {"rename",2,-1}, {"lock_file",1,-1}, {"unlock_file",0,-1}, {"env",1,-1},
    {"el",2,-1}, {"html",1,-1}, {"min",1,-1}, {"max",1,-1},
    {"tools",0,-1}, {"skills",0,-1}, {"mcps",0,-1},
    {"discovery_endpoints",0,-1}, {"catalog",0,-1},
    {"upper",1,-1}, {"lower",1,-1}, {"capitalize",1,-1}, {"trim",1,-1},
    {"contains",2,-1}, {"split",2,-1}, {"join",2,-1}, {"substr",2,-1},
    {"len_chars",1,1}, {"substr_chars",2,-1},
    {"fmt_cents",2,2}, /* exact arity, int in / string out (P20-1) */
    {"crypt_sha512",1,-1},
    {"http_get",1,-1}, {"http_post",1,-1}, {"http_put",1,-1},
    {"http_patch",1,-1}, {"http_delete",1,-1},
    /* P17 inbound SSE: http_stream_open(url, {opts?}); http_stream_read(handle,
     * timeout_ms?); http_stream_close(handle). */
    {"http_stream_open",1,-1}, {"http_stream_read",1,2}, {"http_stream_close",1,1},
    /* P18 server-side SSE push: sse_open(); sse_send(data); sse_close(). */
    {"sse_open",0,0}, {"sse_send",1,1}, {"sse_close",0,0},
    {"try",1,-1},
    /* P14: spawn(argv, {input?}); proc_read(handle, stream?, timeout_ms?);
     * proc_wait(handle, timeout_ms?); proc_kill(handle). */
    {"spawn",1,2}, {"proc_read",1,3}, {"proc_wait",1,2}, {"proc_kill",1,1},
    /* peer_send(host, path, body?, opts?); peer_verify(req, method, scope?);
     * peer_node(); peer_nonce(label?). */
    {"peer_send",2,4}, {"peer_verify",2,3}, {"peer_node",0,0}, {"peer_nonce",0,1},
    /* delegate_submit(executor, task, payload); delegate_observe(task_id);
     * delegate_status(task_id). */
    {"delegate_submit",3,3}, {"delegate_observe",1,1}, {"delegate_status",1,1},
};
static const size_t LUME_BUILTIN_SIG_COUNT =
    sizeof(LUME_BUILTIN_SIG) / sizeof(LUME_BUILTIN_SIG[0]);

static bool builtin_sig(const char *name, int *min, int *max) {
    for (size_t i = 0; i < LUME_BUILTIN_SIG_COUNT; i++)
        if (strcmp(LUME_BUILTIN_SIG[i].name, name) == 0) {
            *min = LUME_BUILTIN_SIG[i].min;
            *max = LUME_BUILTIN_SIG[i].max;
            return true;
        }
    return false;
}

bool is_builtin_name(const char *name) {
    for (size_t i = 0; i < LUME_BUILTIN_COUNT; i++)
        if (strcmp(LUME_BUILTIN_NAMES[i], name) == 0) return true;
    return false;
}

