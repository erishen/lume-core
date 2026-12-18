/* builtins_peer.c — 节点间点对点通讯的语言级内建（message bus / handoff）
 *
 * 对应 docs/LAN_AGENT_LANGUAGE.md §3.1（message bus）与 §5（实现路径 A）。
 * 把 lib/peer.lume 的「共享 HMAC」协议从 .lume 库下沉为 C builtins，使任意
 * lume 程序直接表达「两个 lume 节点互信互调」，不必各自 import 库再拼。
 *
 * 安全边界（与 lib/peer.lume 一致，务必知悉）：
 *   1. 明文传输：lume http_* 不支持自定义 CA，内网自签证书走不通；签名保证
 *      不可伪造/篡改/重放，但**不加密**。不要经此通道传密码、密钥、证件号。
 *   2. opt-IN 门禁：`--peer` / `LUME_PEER=1` 打开表面（同 spawn 先例）。未开
 *      则 peer_* 返回 {ok:false, err}（fail-closed），不开 socket。
 *   3. 未配 PEER_SHARED 时整面关闭（fail-closed），不是放行。
 *   4. 本 cut 只支持「共享 HMAC」模式。若配了 PEER_ROOT / PEER_PRIVKEY /
 *      PEER_PUBKEYS（identity 的 derived / ed25519 模式），**诚实拒绝**而非
 *      静默回退共享密钥——那会让「以为在跑非对称」的节点静默变弱。
 *   5. 防重放是**时间窗**级（PEER_SKEW_SECS，默认 ±120s）。**已见 nonce 表**
 *      （PEER_NONCE_DIR, opt-IN）把窗内重放也挡掉（§7.2, 2026-12-17 落地）:
 *      同一 nonce 在 2*skew+60s 内重用 → 拒。表开启后 nonce 非 hex / 写表失败
 *      → fail-closed 拒（不静默降级回仅时间窗）。
 *
 * 签名串**不能改**：它已出现在所有在跑的 lume-a2a 节点之间，改一次 = 全网
 * 签名同时失效（见 lib/peer.lume 注释）。本实现逐字节复刻该串。
 *
 * 形状约定（与 lib/peer.lume 兼容，供调用方无感迁移）：
 *   peer_send(host, path, body?, opts?) -> {ok, status, body, err, json}
 *   peer_verify(req, method, scope?)    -> {ok, error, node}
 *   peer_node()                         -> {name, ts}
 *   peer_nonce(label?)                  -> 32-hex
 */
#include "builtins_internal.h"

#ifndef LUME_HAS_PEER
#define LUME_HAS_PEER 1
#endif

#if LUME_HAS_PEER

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>

#include "compat/sha256/sha256.h"

#define PEER_NAME_DFLT     "lume-node"
#define PEER_SKEW_DFLT     "120"
#define PEER_TIMEOUT_DFLT  8.0        /* 秒 */
#define PEER_MAX_BYTES_DFLT (1024*1024)
#define PEER_NONCE_LEN     32
#define PEER_HEX_LEN       65         /* 32 字节 → 64 hex + NUL */
#define PEER_SCOPE_MAX     8192
#define PEER_SIGN_MAX      16384
#define PEER_URL_MAX       4096

/* ── 配置（全部经 env 注入，不进代码）──────────────────────────────────
 * 直接用 getenv 而非 env() 内建：peer 的 key 名（PEER_SHARED）不在 env() 的
 * 敏感词表里，但这里不依赖该表，raw 读取保证语义确定（fail-closed 判断）。 */
static const char *peer_cfg(const char *name, const char *fallback) {
    const char *v = getenv(name);
    return (v && v[0]) ? v : fallback;
}

/* ── 结果 map 形状 ──────────────────────────────────────────────────── */

/* 出站/通用结果：{ok, err}（peer_send 复用 http 的 {ok,status,body,err} 再加 json）。 */
static Value peer_result(VM *vm, bool ok, const char *err) {
    Obj *r = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(r));
    map_set(vm, r, "ok", val_bool(ok));
    map_set(vm, r, "err", make_string_cstr(vm, err ? err : ""));
    return vm_pop(vm);
}

/* 入站校验结果：{ok, error, node}（与 lib/peer.lume verify 形状一致）。 */
static Value peer_verify_result(VM *vm, bool ok, const char *err, const char *node) {
    Obj *r = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(r));
    map_set(vm, r, "ok", val_bool(ok));
    map_set(vm, r, "error", make_string_cstr(vm, err ? err : ""));
    map_set(vm, r, "node", make_string_cstr(vm, node ? node : ""));
    return vm_pop(vm);
}

/* ── 原语 ───────────────────────────────────────────────────────────── */

static void peer_hex(const uint8_t d[32], char out[PEER_HEX_LEN]) {
    static const char *const H = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = H[d[i] >> 4];
        out[i * 2 + 1] = H[d[i] & 0xF];
    }
    out[64] = '\0';
}

static void peer_hmac_hex(const char *key, const char *msg, char out[PEER_HEX_LEN]) {
    uint8_t d[32];
    hmac_sha256((const uint8_t *)key, strlen(key),
                (const uint8_t *)msg, strlen(msg), d);
    peer_hex(d, out);
}

static void peer_sha_hex(const char *s, char out[PEER_HEX_LEN]) {
    uint8_t d[32];
    sha256((const uint8_t *)s, strlen(s), d);
    peer_hex(d, out);
}

/* 常量时间比较：长度不同直接 false；相同逐字节累积，不提前返回（防前缀泄漏）。 */
static bool peer_const_eq(const char *a, const char *b) {
    size_t na = strlen(a), nb = strlen(b);
    if (na != nb) return false;
    if (na == 0) return true;
    unsigned diff = 0;
    for (size_t i = 0; i < na; i++)
        diff |= (unsigned char)a[i] ^ (unsigned char)b[i];
    return diff == 0;
}

/* 剥 query：" /peer/x?a=1" → "/peer/x"。 */
static void peer_path_only(const char *p, char *out, size_t n) {
    const char *q = strchr(p, '?');
    size_t len = q ? (size_t)(q - p) : strlen(p);
    if (len >= n) len = n - 1;
    memcpy(out, p, len);
    out[len] = '\0';
}

/* 待签名字符串：node \n ts \n nonce \n scope。**不能改**（见文件头）。 */
static void peer_signing(const char *node, const char *ts, const char *nonce,
                         const char *scope, char *buf, size_t n) {
    snprintf(buf, n, "%s\n%s\n%s\n%s", node, ts, nonce, scope);
}

/* nonce：前 32 hex 的 sha256(peer_name + label + ts*31 + counter + pid)。
 * counter+pid 保证**每次调用唯一**（同一秒内多次调用不再撞）——这是已见
 * nonce 表（PEER_NONCE_DIR）能正确区分「重放」与「合法重发」的前提：若 nonce
 * 可重复，同一秒内两条合法请求会被误判为重放。签名串格式（node\nts\nnonce\n
 * scope）不变，nonce 只是值，对端按收到的 nonce 重算签名，故不影响互通。 */
static void peer_make_nonce(const char *name, const char *label, char out[PEER_NONCE_LEN + 1]) {
    static unsigned long counter = 0;
    counter++;
    char in[512];
    snprintf(in, sizeof in, "%s%s%lld:%lu:%d", name, label ? label : "",
             (long long)time(NULL) * 31, counter, (int)getpid());
    char hex[PEER_HEX_LEN];
    peer_sha_hex(in, hex);
    memcpy(out, hex, PEER_NONCE_LEN);
    out[PEER_NONCE_LEN] = '\0';
}

/* ── 门禁（opt-IN，同 spawn 先例）───────────────────────────────────── */
static bool peer_gate_open(VM *vm, Value *out) {
    if (vm->peer_enabled) return true;
    *out = peer_result(vm, false,
                       "peer is disabled in this run (--peer / LUME_PEER=1)");
    return false;
}

/* identity 模式检测：本 cut 只支持共享 HMAC。配了 derived/ed25519 的凭据就
 * 诚实拒绝，而不是静默回退共享密钥（防「以为在跑非对称」的弱化）。 */
static const char *peer_identity_error(void) {
    if (getenv("PEER_ROOT") || getenv("PEER_PRIVKEY") || getenv("PEER_PUBKEYS"))
        return "peer_*: identity modes (PEER_ROOT/PEER_PRIVKEY) not yet supported "
               "in builtins; use lib/peer.lume";
    return NULL;
}

/* ── req map 读取（入站校验用）──────────────────────────────────────── */

/* 从 req.query_params 取字符串（与 make_req_map 的形状一致）。 */
static bool peer_qp_str(VM *vm, Obj *req, const char *key, const char **out) {
    int f = 0;
    Value qpv = map_get(vm, req, "query_params", &f);
    if (!f || !IS_OBJ(qpv) || AS_OBJ(qpv)->type != OBJ_MAP) { *out = ""; return false; }
    int f2 = 0;
    Value v = map_get(vm, AS_OBJ(qpv), key, &f2);
    if (!f2 || !IS_OBJ(v) || AS_OBJ(v)->type != OBJ_STRING) { *out = ""; return false; }
    *out = obj_string(AS_OBJ(v));
    return true;
}

static void peer_req_path(VM *vm, Obj *req, char *out, size_t n) {
    int f = 0;
    Value v = map_get(vm, req, "path", &f);
    if (f && IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) {
        snprintf(out, n, "%s", obj_string(AS_OBJ(v)));
    } else out[0] = '\0';
}

static void peer_req_body(VM *vm, Obj *req, char *out, size_t n) {
    int f = 0;
    Value v = map_get(vm, req, "body", &f);
    if (f && IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) {
        size_t len = obj_string_len(AS_OBJ(v));
        if (len >= n) len = n - 1;
        memcpy(out, obj_string(AS_OBJ(v)), len);
        out[len] = '\0';
    } else out[0] = '\0';
}

/* ── peer_send(host, path, body?, opts?) ────────────────────────────── */
void native_peer_send(VM *vm, int argc, Value *args, Value *out) {
    if (!peer_gate_open(vm, out)) return;
    const char *iderr = peer_identity_error();
    if (iderr) { *out = peer_result(vm, false, iderr); return; }
    if (argc < 2) { vm_set_error(vm, "peer_send() needs (host, path)"); return; }
    const char *host = NULL, *path = NULL;
    if (!arg_string(vm, args[0], &host)) return;
    if (!arg_string(vm, args[1], &path)) return;
    const char *body = "";
    if (argc >= 3) {
        const char *b = NULL;
        if (!arg_string(vm, args[2], &b)) return;
        body = b;
    }
    double timeout = PEER_TIMEOUT_DFLT;
    double max_bytes = (double)PEER_MAX_BYTES_DFLT;
    if (argc >= 4 && IS_OBJ(args[3]) && AS_OBJ(args[3])->type == OBJ_MAP) {
        Obj *o = AS_OBJ(args[3]);
        int f = 0; Value v;
        v = map_get(vm, o, "timeout", &f);   if (f && IS_NUM(v)) timeout = AS_NUM(v);
        v = map_get(vm, o, "max_bytes", &f); if (f && IS_NUM(v)) max_bytes = AS_NUM(v);
    }

    const char *peer_key = peer_cfg("PEER_SHARED", "");
    if (!peer_key[0]) {
        *out = peer_result(vm, false, "peer_send: PEER_SHARED not set (fail-closed)");
        return;
    }
    const char *name = peer_cfg("PEER_NAME", PEER_NAME_DFLT);

    /* 签名 scope：GET → "GET /path"；POST → "POST /path\nbody"。body 过大会
     * 截断 scope，两端必不匹配 → 401；宁可当场报错也不静默 401。 */
    size_t scope_cap = strlen(path) + strlen(body) + 8;
    if (scope_cap > PEER_SCOPE_MAX) {
        *out = peer_result(vm, false, "peer_send: body/path too long for scope");
        return;
    }
    char scope[PEER_SCOPE_MAX];
    if (body[0]) snprintf(scope, sizeof scope, "POST %s\n%s", path, body);
    else         snprintf(scope, sizeof scope, "GET %s", path);

    char ts[32];
    snprintf(ts, sizeof ts, "%lld", (long long)time(NULL));
    char nonce[PEER_NONCE_LEN + 1];
    peer_make_nonce(name, "send", nonce);

    char sign_buf[PEER_SIGN_MAX];
    peer_signing(name, ts, nonce, scope, sign_buf, sizeof sign_buf);
    char sig[PEER_HEX_LEN];
    peer_hmac_hex(peer_key, sign_buf, sig);

    /* 出站 URL：签名随 query 传（route handler 读不到自定义头，见 lib/peer.lume
     * 设计约束 #1）。host 不含 scheme。 */
    char url[PEER_URL_MAX];
    snprintf(url, sizeof url, "http://%s%s?node=%s&ts=%s&nonce=%s&sig=%s",
             host, path, name, ts, nonce, sig);

    /* opts：强制 allow_private（peer 面专走内网/回环）。 */
    Obj *opts = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(opts));
    map_set(vm, opts, "allow_private", val_bool(true));
    map_set(vm, opts, "timeout", val_num(timeout));
    map_set(vm, opts, "max_bytes", val_num(max_bytes));
    if (body[0]) {
        Obj *hdrs = AS_OBJ(make_map(vm));
        vm_push(vm, val_obj(hdrs));
        map_set(vm, hdrs, "Content-Type", make_string_cstr(vm, "application/json"));
        map_set(vm, opts, "headers", val_obj(hdrs));
        vm_pop(vm);
        map_set(vm, opts, "body", make_string_cstr(vm, body));
    }
    Value urlv = make_string_cstr(vm, url);
    vm_push(vm, urlv);

    Value cargs[2] = { urlv, val_obj(opts) };
    Value r;
    if (body[0]) native_http_post(vm, 2, cargs, &r);
    else         native_http_get(vm, 2, cargs, &r);
    vm_push(vm, r);   /* root http 结果 */

    /* 读取 http 结果（全部在 pop r 之前拷贝/使用）。 */
    Obj *ro = AS_OBJ(r);
    bool hok = false; long long status = 0;
    const char *rb = "", *rerr = "";
    { int f = 0; Value v = map_get(vm, ro, "ok", &f);     if (f && IS_BOOL(v)) hok = AS_BOOL(v); }
    { int f = 0; Value v = map_get(vm, ro, "status", &f); if (f && IS_NUM(v)) status = (long long)AS_NUM(v); }
    { int f = 0; Value v = map_get(vm, ro, "body", &f);   if (f && IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) rb = obj_string(AS_OBJ(v)); }
    { int f = 0; Value v = map_get(vm, ro, "err", &f);    if (f && IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) rerr = obj_string(AS_OBJ(v)); }

    /* 结果 map：{ok, status, body, err, json}。 */
    Obj *res = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(res));
    map_set(vm, res, "ok", val_bool(hok));
    map_set(vm, res, "status", val_int(status));
    map_set(vm, res, "body", make_string_cstr(vm, rb));
    map_set(vm, res, "err", make_string_cstr(vm, rerr));

    /* json：body 非空且能解析才填，否则 null。json_parse 失败会设 vm error，
     * 这里恢复（try(()=>json(...)) 的语义：失败不毒化整个调用）。 */
    Value jsonv = val_null();
    if (rb[0]) {
        char jerr[128] = {0};
        int depth = vm->stack_count;   /* 栈深快照（json_parse 成功会压 1 个） */
        json_parse(vm, rb, jerr, sizeof jerr);
        if (!jerr[0] && vm->stack_count > depth) {
            jsonv = vm_pop(vm);      /* 解码值在栈顶 */
        } else {
            vm->error = false; vm->error_msg[0] = '\0';
            jsonv = val_null();
        }
    }
    map_set(vm, res, "json", jsonv);

    /* 弹临时对象（res 在顶）。顺序：res, r, urlv, opts。 */
    Value resv = vm_pop(vm);
    vm_pop(vm); vm_pop(vm); vm_pop(vm);
    *out = resv;
}

/* ── 已见 nonce 表（防重放加强，§7.2，opt-IN via PEER_NONCE_DIR）──────────
 *
 * 时间窗级防重放只挡「窗外」重放（ts 过期）。窗内（±PEER_SKEW_SECS）捕获的
 * 请求若被原样重发，签名仍有效——加一张持久化「已见 nonce」表挡窗内重放。
 *
 * 表 = {PEER_NONCE_DIR}/{nonce}.seen（内容=首次见到的 ts）。verify 通过签名
 * 校验后：若该 nonce 在 window 内已见 → 拒（replay）；未见过或已过期 → 记录
 * 并放行。window = 2*skew + 60（覆盖过去+未来 skew，含余量）。
 *
 * 语义（与门禁一致）：
 *   - opt-IN：未设 PEER_NONCE_DIR → 表关闭，行为同旧（仅时间窗）。
 *   - fail-closed：表开启后，nonce 非 hex（无法寻址 → 无法防重放）或写表失败
 *     → 拒。宁可拒绝也不静默降级回「只靠时间窗」。
 *   - 清理：懒扫（每 verify 至多 64 项）删过期文件，收敛、有界。
 *
 * 返回 1 = 新 nonce（已记录）; 0 = 重放; -1 = 表错误（fail-closed）。 */

/* nonce 必须是 hex（表按 nonce 命名文件, 防路径穿越）。 */
static bool peer_is_hex(const char *s) {
    if (!s[0] || strlen(s) > 128) return false;
    for (const char *p = s; *p; p++)
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') ||
              (*p >= 'A' && *p <= 'F')))
            return false;
    return true;
}

static int peer_nonce_check(const char *dir, const char *nonce, long long now,
                            long long window, char *err, size_t errn) {
    mkdir(dir, 0755); /* 已存在则忽略 */
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.seen", dir, nonce);

    /* 读已见 ts。 */
    long long stored = -1;
    FILE *f = fopen(path, "rb");
    if (f) {
        char buf[32] = {0};
        if (fgets(buf, sizeof buf, f)) stored = strtoll(buf, NULL, 10);
        fclose(f);
    }
    if (stored >= 0) {
        long long d = now - stored; if (d < 0) d = -d;
        if (d <= window) {
            snprintf(err, errn, "replay: nonce already seen within the window");
            return 0;
        }
    }

    /* 记录（新 nonce 或过期重写）。写失败 → fail-closed。 */
    f = fopen(path, "wb");
    if (!f) { snprintf(err, errn, "replay table unwritable: %s", path); return -1; }
    fchmod(fileno(f), 0600);   /* nonce 表仅属主可读（防御纵深, 同记录文件） */
    char tsbuf[32];
    snprintf(tsbuf, sizeof tsbuf, "%lld\n", now);
    bool wrote = fputs(tsbuf, f) != EOF;
    if (fclose(f) != 0) wrote = false;
    if (!wrote) { snprintf(err, errn, "replay table write failed: %s", path); return -1; }

    /* 懒清理：扫至多 64 项, 删过期（有界, 收敛）。 */
    DIR *d = opendir(dir);
    if (d) {
        int cleaned = 0;
        struct dirent *e;
        while ((e = readdir(d)) && cleaned < 64) {
            if (e->d_name[0] == '.') continue;
            size_t l = strlen(e->d_name);
            if (l < 5 || strcmp(e->d_name + l - 5, ".seen") != 0) continue;
            char fp[1024];
            snprintf(fp, sizeof fp, "%s/%s", dir, e->d_name);
            FILE *tf = fopen(fp, "rb");
            if (tf) {
                char b[32] = {0};
                long long ts2 = -1;
                if (fgets(b, sizeof b, tf)) ts2 = strtoll(b, NULL, 10);
                fclose(tf);
                if (ts2 >= 0) {
                    long long dd = now - ts2; if (dd < 0) dd = -dd;
                    if (dd > window) { unlink(fp); cleaned++; }
                }
            }
        }
        closedir(d);
    }
    return 1;
}

/* ── peer_verify(req, method, scope?) ───────────────────────────────── */
void native_peer_verify(VM *vm, int argc, Value *args, Value *out) {
    if (!peer_gate_open(vm, out)) return;
    if (argc < 2) { vm_set_error(vm, "peer_verify() needs (req, method)"); return; }
    if (!IS_OBJ(args[0]) || AS_OBJ(args[0])->type != OBJ_MAP) {
        vm_set_error(vm, "peer_verify(): req must be a map");
        return;
    }
    Obj *req = AS_OBJ(args[0]);
    const char *method = NULL;
    if (!arg_string(vm, args[1], &method)) return;
    const char *scope_arg = "";
    if (argc >= 3) {
        const char *s = NULL;
        if (!arg_string(vm, args[2], &s)) return;
        scope_arg = s;
    }
    const char *iderr = peer_identity_error();
    if (iderr) { *out = peer_verify_result(vm, false, iderr, ""); return; }

    const char *peer_key = peer_cfg("PEER_SHARED", "");
    if (!peer_key[0]) {
        *out = peer_verify_result(vm, false, "peer disabled: PEER_SHARED not set", "");
        return;
    }
    const char *node = "", *ts = "", *nonce = "", *sig = "";
    peer_qp_str(vm, req, "node", &node);
    peer_qp_str(vm, req, "ts", &ts);
    peer_qp_str(vm, req, "nonce", &nonce);
    peer_qp_str(vm, req, "sig", &sig);
    if (!node[0] || !ts[0] || !nonce[0] || !sig[0]) {
        *out = peer_verify_result(vm, false, "missing auth params (node/ts/nonce/sig)", "");
        return;
    }
    long long ts_i = strtoll(ts, NULL, 10);
    if (ts_i <= 0) { *out = peer_verify_result(vm, false, "bad ts", ""); return; }
    long long now = (long long)time(NULL);
    long long drift = now - ts_i; if (drift < 0) drift = -drift;
    long long skew = strtoll(peer_cfg("PEER_SKEW_SECS", PEER_SKEW_DFLT), NULL, 10);
    if (drift > skew) {
        char buf[96];
        snprintf(buf, sizeof buf, "ts outside window (%llds)", drift);
        *out = peer_verify_result(vm, false, buf, "");
        return;
    }

    char scope[PEER_SCOPE_MAX];
    if (scope_arg[0]) {
        snprintf(scope, sizeof scope, "%s", scope_arg);
    } else {
        char p[1024], pp[1024];
        peer_req_path(vm, req, p, sizeof p);
        peer_path_only(p, pp, sizeof pp);
        if (strcmp(method, "POST") == 0) {
            char b[PEER_SCOPE_MAX - 8];
            peer_req_body(vm, req, b, sizeof b);
            snprintf(scope, sizeof scope, "POST %s\n%s", pp, b);
        } else {
            snprintf(scope, sizeof scope, "GET %s", pp);
        }
    }
    char sign_buf[PEER_SIGN_MAX];
    peer_signing(node, ts, nonce, scope, sign_buf, sizeof sign_buf);
    char expect[PEER_HEX_LEN];
    peer_hmac_hex(peer_key, sign_buf, expect);
    if (!peer_const_eq(expect, sig)) {
        *out = peer_verify_result(vm, false, "bad signature", node);
        return;
    }

    /* 已见 nonce 表（opt-IN via PEER_NONCE_DIR）：签名有效后再查重放。
     * 表开启且 nonce 非 hex / 写表失败 → fail-closed 拒（不静默降级）。 */
    const char *ndir = getenv("PEER_NONCE_DIR");
    if (ndir && ndir[0]) {
        if (!peer_is_hex(nonce)) {
            *out = peer_verify_result(vm, false, "replay table: bad nonce", node);
            return;
        }
        long long window = 2 * skew + 60; /* 覆盖过去+未来 skew, 含余量 */
        char nerr[128] = {0};
        int nr = peer_nonce_check(ndir, nonce, now, window, nerr, sizeof nerr);
        if (nr <= 0) {
            *out = peer_verify_result(vm, false, nerr, node);
            return;
        }
    }

    *out = peer_verify_result(vm, true, "", node);
}

/* ── peer_node() ────────────────────────────────────────────────────── */
void native_peer_node(VM *vm, int argc, Value *args, Value *out) {
    (void)argc; (void)args;
    if (!peer_gate_open(vm, out)) return;
    Obj *r = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(r));
    map_set(vm, r, "name", make_string_cstr(vm, peer_cfg("PEER_NAME", PEER_NAME_DFLT)));
    map_set(vm, r, "ts", val_int((long long)time(NULL)));
    *out = vm_pop(vm);
}

/* ── peer_nonce(label?) ─────────────────────────────────────────────── */
void native_peer_nonce(VM *vm, int argc, Value *args, Value *out) {
    if (!peer_gate_open(vm, out)) return;
    const char *label = "";
    if (argc >= 1) {
        const char *l = NULL;
        if (!arg_string(vm, args[0], &l)) return;
        label = l;
    }
    char nonce[PEER_NONCE_LEN + 1];
    peer_make_nonce(peer_cfg("PEER_NAME", PEER_NAME_DFLT), label, nonce);
    *out = make_string_cstr(vm, nonce);
}

#endif /* LUME_HAS_PEER */
