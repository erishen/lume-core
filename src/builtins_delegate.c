/* builtins_delegate.c — 任务委派观察（handoff）的语言级内建
 *
 * 对应 docs/LAN_AGENT_LANGUAGE.md §9（C 契约设计）。把 lume-a2a 的
 * task.delegate + observe_delegate 语义（node.lume:304-321, 514-516, 608-609）
 * 做成 delegate_* 内建：委派任务给宿主侧执行器（外部 HTTP executor）异步
 * 执行，本地持久化任务记录（JSON 文件，每 task_id 一个），懒推进观察。
 *
 * 门禁: --delegate / LUME_DELEGATE=1 opt-IN（同 --peer / --spawn 先例）。
 * 未开则三个内建都返回 {ok:false, err}（fail-closed），不写文件不开 socket。
 *
 * 执行器契约（env 注入，不进代码）:
 *   DELEGATE_EXECUTOR_URL      executor 根 URL（默认回退: submit 的 executor
 *                              参数若形如 http(s):// 则当根 URL 用）
 *   DELEGATE_EXECUTOR_SUBMIT   提交路径（默认 /exec/submit）
 *   DELEGATE_EXECUTOR_STATUS   状态路径（默认 /exec/status）
 *   DELEGATE_TASK_DIR          任务记录目录（默认 .delegate/）
 *   DELEGATE_TOKEN             可选共享令牌（opt-IN）: submit/observe 的
 *                              URL 都带 token=<值> query 参数（URL 编码）。
 *                              走 query 而非 header——lume server 的 req 不
 *                              暴露自定义头, executor 若也是 lume 只能读
 *                              query_params（同 peer 签名先例）。仅「附上」
 *                              token, 鉴权须由 executor 侧主动校验才成立。
 *   DELEGATE_KEY               可选记录静态加密密钥（opt-IN）: 设置后任务
 *                              记录 ChaCha20-Poly1305 加密落盘（key =
 *                              sha256(DELEGATE_KEY), AAD=task_id）。未设 =
 *                              明文（向后兼容）。
 *
 * 协议（JSON, POST 提交 / GET 查询）:
 *   提交: POST {submit} {executor, task, payload} -> {job_id, ok}
 *   状态: GET  {status}?job_id={id} -> {state, result?, error?}
 *          state ∈ working | completed | failed | canceled（A2A TaskState 值域）
 *
 * 懒推进语义（与 lume-a2a observe_delegate 一致）:
 *   - 只有带 job 的记录被推进; 无 job（submit 失败/未提交）原样返回，不查。
 *   - observe 读到终态时把记录写终态并返回; executor 不可达时原样返回
 *     working，不抛、不删记录（下次再试）。
 *   - 任务记录持久化在 DELEGATE_TASK_DIR（JSON 文件，每 task_id 一个），
 *     跨重启可恢复，与 A2A 任务文件同构。
 *
 * 安全:
 *   - 任务记录落盘：默认明文（调用方自行判断敏感度）; **DELEGATE_KEY 设置后
 *     改为 ChaCha20-Poly1305 加密**（key = sha256(DELEGATE_KEY), 每记录随机
 *     nonce, AAD=task_id 防密文搬家; 未设 key 读加密记录 → fail-closed 拒）。
 *   - executor URL 走 http_* 出站，强制 allow_private（内网 executor 常态）。
 *   - DELEGATE_TOKEN（opt-IN）: 附到 submit/observe 的 query（URL 编码）。
 *     默认无鉴权（内网, 文档警告）——设置后 executor 侧须校验 token 才构成
 *     鉴权, 否则只是「附带一个参数」。
 *   - task_id 是生成的 hex，只作文件名（无路径穿越）; observe/status 的
 *     task_id 参数强制 hex-only 校验。
 *   - submit 返回 task_id（字符串），executor 不可达/拒绝时记录落 failed
 *     （经 observe/status 可见），不静默吞掉——调用方总能观察真相。
 *
 * 形状约定:
 *   delegate_submit(executor, task, payload) -> task_id (string)
 *   delegate_observe(task_id) -> {ok, task_id, executor, job, state, result, error}
 *   delegate_status(task_id)  -> 同上（只读本地，不查 executor）
 */
#include "builtins_internal.h"

#ifndef LUME_HAS_DELEGATE
#define LUME_HAS_DELEGATE 1
#endif

#if LUME_HAS_DELEGATE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdbool.h>
#include <unistd.h>
#include <sys/stat.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif

#include "sbuf.h"
#include "compat/sha256/sha256.h"
#include "compat/chacha20poly1305/chacha20poly1305.h"

#define DELEGATE_SUBMIT_DFLT   "/exec/submit"
#define DELEGATE_STATUS_DFLT   "/exec/status"
#define DELEGATE_TASK_DIR_DFLT ".delegate"
#define DELEGATE_TIMEOUT_DFLT  8.0          /* 秒 */
#define DELEGATE_MAX_BYTES_DFLT (1024*1024)
#define DELEGATE_TASK_ID_LEN   32           /* 16 字节 → 32 hex */
#define DELEGATE_URL_MAX       4096
#define DELEGATE_PATH_MAX      4096
#define DELEGATE_ERR_MAX       256

/* ── 配置（env 注入，不进代码）────────────────────────────────────── */
static const char *delegate_cfg(const char *name, const char *fallback) {
    const char *v = getenv(name);
    return (v && v[0]) ? v : fallback;
}

/* ── 结果 map ─────────────────────────────────────────────────────── */
static Value delegate_result(VM *vm, bool ok, const char *err) {
    Obj *r = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(r));
    map_set(vm, r, "ok", val_bool(ok));
    map_set(vm, r, "err", make_string_cstr(vm, err ? err : ""));
    return vm_pop(vm);
}

/* ── task_id ───────────────────────────────────────────────────────── */

/* sha256(executor|ts|counter|task_json|payload_json) 前 32 hex。
 * 只需唯一（文件名用），不承担加密——counter+ts 保证进程内不撞。 */
static void delegate_make_id(const char *executor, const char *task_json,
                             const char *payload_json, char out[DELEGATE_TASK_ID_LEN + 1]) {
    static unsigned long counter = 0;
    counter++;
    char in[512];
    snprintf(in, sizeof in, "%s|%lld|%lu|%s|%s", executor,
             (long long)time(NULL), counter,
             task_json ? task_json : "", payload_json ? payload_json : "");
    uint8_t d[32];
    sha256((const uint8_t *)in, strlen(in), d);
    static const char *const H = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out[i * 2] = H[d[i] >> 4];
        out[i * 2 + 1] = H[d[i] & 0xF];
    }
    out[DELEGATE_TASK_ID_LEN] = '\0';
}

/* 只有 [0-9a-f] 且 1..64 长。observe/status 的 task_id 是外部输入，用它拼
 * 文件路径，必须防目录穿越。 */
static bool delegate_valid_id(const char *id) {
    if (!id[0] || strlen(id) > 64) return false;
    for (const char *p = id; *p; p++)
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f')))
            return false;
    return true;
}

/* ── 路径 / URL ────────────────────────────────────────────────────── */
static void delegate_task_path(const char *dir, const char *id, char *out, size_t n) {
    snprintf(out, n, "%s/%s.json", dir, id);
}

/* base（尾 / 剥掉）+ path（前 / 剥掉）→ "base/path"。 */
static void delegate_join_url(const char *base, const char *path, char *out, size_t n) {
    size_t bl = strlen(base);
    while (bl > 0 && base[bl - 1] == '/') bl--;
    const char *p = path;
    while (*p == '/') p++;
    snprintf(out, n, "%.*s/%s", (int)bl, base, p);
}

/* URL 编码 query 值（RFC 3986 未保留集直写, 其余 %XX）。 */
static void delegate_url_encode(const char *in, char *out, size_t n) {
    static const char *H = "0123456789ABCDEF";
    size_t o = 0;
    for (const char *p = in; *p && o + 3 < n; p++) {
        unsigned char c = (unsigned char)*p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out[o++] = (char)c;
        } else {
            out[o++] = '%'; out[o++] = H[c >> 4]; out[o++] = H[c & 0xF];
        }
    }
    out[o] = '\0';
}

/* DELEGATE_TOKEN（opt-IN）→ URL query 追加 token=<url-encoded>。
 * 已有 query（?...）用 & 续; 未设 token 则 URL 不动。
 * 走 query 而非 header：lume server 的 req 不暴露自定义头（bridge_serve_c_req.inc
 * make_req_map 只有 method/path/query/query_params/params/body 等）, 若 executor
 * 也是 lume 只能读 query_params——同 peer 签名先例（签名也在 query）。 */
static void delegate_add_token(char *url, size_t n) {
    const char *tok = getenv("DELEGATE_TOKEN");
    if (!(tok && tok[0])) return;
    char enc[512];
    delegate_url_encode(tok, enc, sizeof enc);
    size_t ul = strlen(url);
    const char *sep = strchr(url, '?') ? "&" : "?";
    size_t need = strlen(sep) + 6 + strlen(enc); /* sep + "token=" + 值 */
    if (ul + need + 1 > n) return;               /* +1 NUL; 放不下则保持原 URL */
    snprintf(url + ul, n - ul, "%stoken=%s", sep, enc);
}

/* ── 记录静态加密（DELEGATE_KEY opt-IN, ChaCha20-Poly1305）──────────────
 *
 * 任务记录（任务文本/结果）明文落盘是 §9 的安全警告; DELEGATE_KEY 设置时
 * 改为加密落盘。算法 = ChaCha20-Poly1305（RFC 8439, src/compat/）, 与
 * docs/PII_AT_REST.md §3.3 的推荐一致（纯 C、无 AES-NI/CLMUL、有官方向量）。
 *
 * 文件格式（magic 区分密文/明文, 向后兼容旧明文记录）:
 *   LUME1 (5B) ‖ nonce (12B) ‖ tag (16B) ‖ ciphertext
 * key = sha256(DELEGATE_KEY)（与 crypto_pii.py 的 sha256(SECRET_KEY) 同法,
 * 无 salt——DELEGATE_KEY 是共享口令, 不是低熵密码）; nonce 每记录 CSPRNG
 * 生成（不复用）; AAD = task_id（绑定记录身份, 防密文被搬到别的 id 文件）。
 *
 * 门禁语义（同 token）: 未设 DELEGATE_KEY → 明文（旧行为, 向后兼容）;
 * 设置后写入必加密, 读加密记录必需 key（无 key → fail-closed 拒）, 坏密文/
 * 错 key → 拒（不静默当明文/空）。 */

#define DELEGATE_ENC_MAGIC       "LUME1"
#define DELEGATE_ENC_MAGIC_LEN   5
#define DELEGATE_ENC_NONCE_OFF   5
#define DELEGATE_ENC_TAG_OFF     17   /* 5 + 12 */
#define DELEGATE_ENC_CT_OFF      33   /* 5 + 12 + 16 */

static bool delegate_enc_enabled(void) {
    const char *k = getenv("DELEGATE_KEY");
    return k && k[0];
}

/* key = sha256(DELEGATE_KEY)。仅当启用时填充。 */
static bool delegate_enc_derive(uint8_t key[32]) {
    const char *k = getenv("DELEGATE_KEY");
    if (!(k && k[0])) return false;
    sha256((const uint8_t *)k, strlen(k), key);
    return true;
}

/* CSPRNG：macOS arc4random_buf; Linux getrandom(2) 优先, 退回 /dev/urandom;
 * 其他 POSIX 走 /dev/urandom。delegate 是 POSIX-only（Windows 编译关）。
 * 返回 0 = 成功。 */
static int delegate_random_bytes(uint8_t *buf, size_t n) {
#if defined(__APPLE__)
    arc4random_buf(buf, n);
    return 0;
#else
#if defined(__linux__) && defined(SYS_getrandom)
    size_t got = 0;
    while (got < n) {
        ssize_t r = syscall(SYS_getrandom, buf + got, n - got, 0);
        if (r < 0) break;
        got += (size_t)r;
    }
    if (got == n) return 0;
#endif
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) return -1;
    bool ok = fread(buf, 1, n, f) == n;
    fclose(f);
    return ok ? 0 : -1;
#endif
}

/* 加密 plain -> *out (malloc, 含 magic+nonce+tag+ct), *outlen = 总长。
 * 返回 1 = 已加密; 0 = DELEGATE_KEY 未设（调用方走明文）; -1 = 加密失败
 * （key 已设, fail-closed——调用方不得写明文）。 */
static int delegate_encrypt_record(const char *id, const uint8_t *plain,
                                   size_t plen, uint8_t **out, size_t *outlen) {
    uint8_t key[32];
    if (!delegate_enc_derive(key)) return 0;
    uint8_t nonce[12];
    if (delegate_random_bytes(nonce, sizeof nonce) != 0) return -1;
    uint8_t *buf = malloc(DELEGATE_ENC_CT_OFF + plen);
    if (!buf) return -1;
    memcpy(buf, DELEGATE_ENC_MAGIC, DELEGATE_ENC_MAGIC_LEN);
    memcpy(buf + DELEGATE_ENC_NONCE_OFF, nonce, 12);
    chacha20poly1305_seal(key, nonce, (const uint8_t *)id, strlen(id),
                          plain, plen,
                          buf + DELEGATE_ENC_CT_OFF, buf + DELEGATE_ENC_TAG_OFF);
    *out = buf;
    *outlen = DELEGATE_ENC_CT_OFF + plen;
    return 1;
}

/* 解密记录（buf 前 5 字节须为 magic）。返回 malloc 明文（NUL 结尾）,
 * *outlen = 明文长; 失败（无 key / 坏密文 / 错 key / 被搬）返回 NULL。 */
static uint8_t *delegate_decrypt_record(const char *id, const uint8_t *buf,
                                        size_t len, size_t *outlen) {
    uint8_t key[32];
    if (!delegate_enc_derive(key)) return NULL;   /* 无 key → 读不了密文 */
    if (len < DELEGATE_ENC_CT_OFF ||
        memcmp(buf, DELEGATE_ENC_MAGIC, DELEGATE_ENC_MAGIC_LEN) != 0) return NULL;
    size_t ctlen = len - DELEGATE_ENC_CT_OFF;
    uint8_t *plain = malloc(ctlen + 1);
    if (!plain) return NULL;
    if (chacha20poly1305_open(key, buf + DELEGATE_ENC_NONCE_OFF,
                              (const uint8_t *)id, strlen(id),
                              buf + DELEGATE_ENC_CT_OFF, ctlen,
                              buf + DELEGATE_ENC_TAG_OFF, plain) != 0) {
        free(plain);
        return NULL;
    }
    plain[ctlen] = '\0';
    *outlen = ctlen;
    return plain;
}

/* ── 记录读写（JSON 文件，每 task_id 一个）────────────────────────── */

static bool delegate_write_record(VM *vm, const char *dir, const char *id,
                                  Obj *rec, char *err, size_t errn) {
    sbuf b = {0};
    value_to_json(vm, &b, val_obj(rec));   /* 不分配 VM 对象，无 GC 风险 */
    if (b.oom || !b.p) { snprintf(err, errn, "record serialize failed"); return false; }

    /* DELEGATE_KEY 设置 → 加密落盘（AAD=id, 防密文搬家）; 失败 fail-closed
     * （不写明文）。未设置 → 明文（向后兼容旧记录）。 */
    size_t n = strlen(b.p);
    uint8_t *payload = (uint8_t *)b.p, *enc = NULL;
    size_t plen = n;
    int er = delegate_encrypt_record(id, (const uint8_t *)b.p, n, &enc, &plen);
    if (er < 0) {
        free(b.p);
        snprintf(err, errn, "record encrypt failed (DELEGATE_KEY set)");
        return false;
    }
    if (er == 1) payload = enc;

    mkdir(dir, 0755);                      /* 已存在则忽略 */
    char path[DELEGATE_PATH_MAX];
    delegate_task_path(dir, id, path, sizeof path);
    FILE *f = fopen(path, "wb");
    if (!f) {
        free(enc); free(b.p);
        snprintf(err, errn, "open %s failed", path);
        return false;
    }
    /* 0600：记录含 task/payload/result（可能 PII），只允许属主读——
     * 同 builtins_fs.c 的会话/临时文件先例（「other local users read them」）。 */
    fchmod(fileno(f), 0600);
    bool ok = fwrite(payload, 1, plen, f) == plen;
    if (fclose(f) != 0) ok = false;
    free(enc); free(b.p);
    if (!ok) { snprintf(err, errn, "write %s failed", path); return false; }
    return true;
}

static bool delegate_read_record(VM *vm, const char *dir, const char *id,
                                 Obj **rec_out, char *err, size_t errn) {
    char path[DELEGATE_PATH_MAX];
    delegate_task_path(dir, id, path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(err, errn, "task not found: %s", id); return false; }
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) { fclose(f); snprintf(err, errn, "oom"); return false; }
    for (;;) {
        if (len + 1 >= cap) {
            cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) { free(buf); fclose(f); snprintf(err, errn, "oom"); return false; }
            buf = nb;
        }
        size_t n = fread(buf + len, 1, cap - len - 1, f);
        if (n == 0) break;
        len += n;
    }
    buf[len] = '\0';
    fclose(f);

    /* LUME1 magic → 加密记录：必须解密（需 DELEGATE_KEY; 无 key / 坏密文 /
     * 错 key / 被搬到别的 id → fail-closed 拒, 不静默当明文）。否则明文旧
     * 记录原样解析（向后兼容）。 */
    if (len >= DELEGATE_ENC_MAGIC_LEN &&
        memcmp(buf, DELEGATE_ENC_MAGIC, DELEGATE_ENC_MAGIC_LEN) == 0) {
        size_t dlen = 0;
        uint8_t *dec = delegate_decrypt_record(id, (const uint8_t *)buf, len, &dlen);
        free(buf);
        if (!dec) {
            snprintf(err, errn, "%s", delegate_enc_enabled()
                     ? "record decrypt failed (bad DELEGATE_KEY or tampered)"
                     : "encrypted record but DELEGATE_KEY not set");
            return false;
        }
        buf = (char *)dec;
        len = dlen;
    }

    char jerr[128] = {0};
    int depth = vm->stack_count;
    json_parse(vm, buf, jerr, sizeof jerr);
    free(buf);
    if (jerr[0] || vm->stack_count <= depth) {
        vm->error = false; vm->error_msg[0] = '\0';
        snprintf(err, errn, "bad record: %s", id);
        return false;
    }
    Value v = vm_pop(vm);
    if (!IS_OBJ(v) || AS_OBJ(v)->type != OBJ_MAP) {
        snprintf(err, errn, "bad record shape: %s", id);
        return false;
    }
    *rec_out = AS_OBJ(v);
    return true;
}

/* 从记录 map 取字符串字段。 */
static const char *delegate_rec_str(VM *vm, Obj *rec, const char *key, const char *dflt) {
    int f = 0;
    Value v = map_get(vm, rec, key, &f);
    if (f && IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) return obj_string(AS_OBJ(v));
    return dflt;
}

/* 观察/状态的结果 map：{ok, task_id, executor, job, state, result, error}。 */
static Value delegate_build_result(VM *vm, Obj *rec) {
    Obj *res = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(res));
    map_set(vm, res, "ok", val_bool(true));
    map_set(vm, res, "task_id", make_string_cstr(vm, delegate_rec_str(vm, rec, "task_id", "")));
    map_set(vm, res, "executor", make_string_cstr(vm, delegate_rec_str(vm, rec, "executor", "")));
    map_set(vm, res, "job", make_string_cstr(vm, delegate_rec_str(vm, rec, "job", "")));
    map_set(vm, res, "state", make_string_cstr(vm, delegate_rec_str(vm, rec, "state", "working")));
    int f = 0; Value v = map_get(vm, rec, "result", &f);
    map_set(vm, res, "result", f ? v : val_null());
    f = 0; v = map_get(vm, rec, "error", &f);
    map_set(vm, res, "error", (f && IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) ? v : val_null());
    return vm_pop(vm);
}

/* ── 门禁（opt-IN，同 spawn/peer 先例）───────────────────────────── */
static bool delegate_gate_open(VM *vm, Value *out) {
    if (vm->delegate_enabled) return true;
    *out = delegate_result(vm, false,
                           "delegate is disabled in this run (--delegate / LUME_DELEGATE=1)");
    return false;
}

/* ── delegate_submit(executor, task, payload) -> task_id ───────────── */
void native_delegate_submit(VM *vm, int argc, Value *args, Value *out) {
    if (!delegate_gate_open(vm, out)) return;
    if (argc != 3) { vm_set_error(vm, "delegate_submit() needs (executor, task, payload)"); return; }
    const char *executor = NULL;
    if (!arg_string(vm, args[0], &executor)) return;
    Value task = args[1];
    Value payload = args[2];

    /* 根 URL：DELEGATE_EXECUTOR_URL 优先；否则 executor 参数形如 http(s)://
     * 就当根 URL（允许按调用指定 executor）。都没有则 fail-closed。 */
    const char *base = getenv("DELEGATE_EXECUTOR_URL");
    char basebuf[DELEGATE_URL_MAX];
    if (!(base && base[0])) {
        if (strncmp(executor, "http://", 7) == 0 || strncmp(executor, "https://", 8) == 0) {
            snprintf(basebuf, sizeof basebuf, "%s", executor);
            base = basebuf;
        } else {
            *out = delegate_result(vm, false, "delegate_submit: DELEGATE_EXECUTOR_URL not set");
            return;
        }
    }
    const char *submit_path = delegate_cfg("DELEGATE_EXECUTOR_SUBMIT", DELEGATE_SUBMIT_DFLT);
    const char *task_dir = delegate_cfg("DELEGATE_TASK_DIR", DELEGATE_TASK_DIR_DFLT);

    /* task_id：executor + task/payload 的 JSON 摘要。 */
    sbuf tj = {0}, pj = {0};
    value_to_json(vm, &tj, task);
    value_to_json(vm, &pj, payload);
    if (tj.oom || pj.oom) {
        free(tj.p); free(pj.p);
        *out = delegate_result(vm, false, "delegate_submit: serialize failed");
        return;
    }
    char id[DELEGATE_TASK_ID_LEN + 1];
    delegate_make_id(executor, tj.p, pj.p, id);

    /* 记录 map（先落盘 working，再尝试 executor——submit 是 best-effort）。 */
    Obj *rec = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(rec));
    map_set(vm, rec, "task_id", make_string_cstr(vm, id));
    map_set(vm, rec, "executor", make_string_cstr(vm, executor));
    map_set(vm, rec, "task", task);
    map_set(vm, rec, "payload", payload);
    map_set(vm, rec, "job", make_string_cstr(vm, ""));
    map_set(vm, rec, "state", make_string_cstr(vm, "working"));
    map_set(vm, rec, "submitted_ts", val_int((long long)time(NULL)));

    char werr[DELEGATE_ERR_MAX] = {0};
    if (!delegate_write_record(vm, task_dir, id, rec, werr, sizeof werr)) {
        vm_pop(vm); /* rec */
        free(tj.p); free(pj.p);
        *out = delegate_result(vm, false, werr);
        return;
    }
    free(tj.p); free(pj.p);

    /* 提交 body：{"executor","task","payload"}。 */
    Obj *body_m = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(body_m));
    map_set(vm, body_m, "executor", make_string_cstr(vm, executor));
    map_set(vm, body_m, "task", task);
    map_set(vm, body_m, "payload", payload);
    sbuf bj = {0};
    value_to_json(vm, &bj, val_obj(body_m));
    vm_pop(vm); /* body_m */

    char url[DELEGATE_URL_MAX];
    delegate_join_url(base, submit_path, url, sizeof url);
    delegate_add_token(url, sizeof url); /* DELEGATE_TOKEN opt-IN → query */

    Obj *opts = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(opts));
    map_set(vm, opts, "allow_private", val_bool(true));
    map_set(vm, opts, "timeout", val_num(DELEGATE_TIMEOUT_DFLT));
    map_set(vm, opts, "max_bytes", val_num((double)DELEGATE_MAX_BYTES_DFLT));
    Obj *hdrs = AS_OBJ(make_map(vm));
    vm_push(vm, val_obj(hdrs));
    map_set(vm, hdrs, "Content-Type", make_string_cstr(vm, "application/json"));
    map_set(vm, opts, "headers", val_obj(hdrs));
    vm_pop(vm); /* hdrs */
    map_set(vm, opts, "body", make_string_cstr(vm, bj.p ? bj.p : ""));
    free(bj.p);

    Value urlv = make_string_cstr(vm, url);
    vm_push(vm, urlv);
    Value cargs[2] = { urlv, val_obj(opts) };
    Value r;
    native_http_post(vm, 2, cargs, &r);
    vm_push(vm, r); /* root http 结果 */

    /* 读 http 结果。 */
    Obj *ro = AS_OBJ(r);
    bool hok = false; long long status = 0;
    const char *rb = "", *rerr = "";
    { int f = 0; Value v = map_get(vm, ro, "ok", &f);     if (f && IS_BOOL(v)) hok = AS_BOOL(v); }
    { int f = 0; Value v = map_get(vm, ro, "status", &f); if (f && IS_NUM(v)) status = (long long)AS_NUM(v); }
    { int f = 0; Value v = map_get(vm, ro, "body", &f);   if (f && IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) rb = obj_string(AS_OBJ(v)); }
    { int f = 0; Value v = map_get(vm, ro, "err", &f);    if (f && IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) rerr = obj_string(AS_OBJ(v)); }

    /* 解析 {job_id, ok}。accepted 且 job 非空才算交出去了。 */
    bool accepted = false;
    char jobbuf[128] = "";
    if (hok && rb[0]) {
        char jerr[128] = {0};
        int depth = vm->stack_count;
        json_parse(vm, rb, jerr, sizeof jerr);
        if (!jerr[0] && vm->stack_count > depth) {
            Value jv = vm_pop(vm);
            if (IS_OBJ(jv) && AS_OBJ(jv)->type == OBJ_MAP) {
                int f = 0; Value v = map_get(vm, AS_OBJ(jv), "job_id", &f);
                if (f && IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) {
                    snprintf(jobbuf, sizeof jobbuf, "%s", obj_string(AS_OBJ(v)));
                    accepted = true;
                }
                int f2 = 0; Value v2 = map_get(vm, AS_OBJ(jv), "ok", &f2);
                if (f2 && IS_BOOL(v2) && !AS_BOOL(v2)) accepted = false; /* 显式拒 */
            }
        } else {
            vm->error = false; vm->error_msg[0] = '\0';
        }
    }

    if (accepted) {
        map_set(vm, rec, "job", make_string_cstr(vm, jobbuf));
        map_set(vm, rec, "state", make_string_cstr(vm, "working"));
    } else {
        map_set(vm, rec, "state", make_string_cstr(vm, "failed"));
        char errb[DELEGATE_ERR_MAX];
        snprintf(errb, sizeof errb, "%s",
                 rerr[0] ? rerr : (status ? "executor rejected" : "executor unreachable"));
        map_set(vm, rec, "error", make_string_cstr(vm, errb));
    }
    delegate_write_record(vm, task_dir, id, rec, werr, sizeof werr); /* best-effort */

    /* 弹临时对象，返回 task_id。栈（下→上）：rec, opts, urlv, r。 */
    vm_pop(vm); /* r */
    vm_pop(vm); /* urlv */
    vm_pop(vm); /* opts */
    vm_pop(vm); /* rec */
    *out = make_string_cstr(vm, id);
}

/* ── delegate_observe(task_id) -> {ok,...} ────────────────────────── */
void native_delegate_observe(VM *vm, int argc, Value *args, Value *out) {
    if (!delegate_gate_open(vm, out)) return;
    if (argc != 1) { vm_set_error(vm, "delegate_observe() needs (task_id)"); return; }
    const char *id = NULL;
    if (!arg_string(vm, args[0], &id)) return;
    if (!delegate_valid_id(id)) { *out = delegate_result(vm, false, "bad task_id"); return; }
    const char *task_dir = delegate_cfg("DELEGATE_TASK_DIR", DELEGATE_TASK_DIR_DFLT);
    Obj *rec = NULL;
    char rerr[DELEGATE_ERR_MAX] = {0};
    if (!delegate_read_record(vm, task_dir, id, &rec, rerr, sizeof rerr)) {
        *out = delegate_result(vm, false, rerr);
        return;
    }
    vm_push(vm, val_obj(rec)); /* root rec */

    const char *state = delegate_rec_str(vm, rec, "state", "working");
    const char *job = delegate_rec_str(vm, rec, "job", "");

    /* 懒推进：只推 working 且带 job 的记录。 */
    if (strcmp(state, "working") == 0 && job[0]) {
        const char *base = getenv("DELEGATE_EXECUTOR_URL");
        char basebuf[DELEGATE_URL_MAX];
        const char *rec_exec = delegate_rec_str(vm, rec, "executor", "");
        if (!(base && base[0])) {
            if (strncmp(rec_exec, "http://", 7) == 0 || strncmp(rec_exec, "https://", 8) == 0) {
                snprintf(basebuf, sizeof basebuf, "%s", rec_exec);
                base = basebuf;
            }
        }
        const char *status_path = delegate_cfg("DELEGATE_EXECUTOR_STATUS", DELEGATE_STATUS_DFLT);
        if (base && base[0]) {
            char url[DELEGATE_URL_MAX];
            delegate_join_url(base, status_path, url, sizeof url);
            size_t ul = strlen(url);
            snprintf(url + ul, sizeof url - ul, "?job_id=%s", job);
            delegate_add_token(url, sizeof url); /* DELEGATE_TOKEN opt-IN → query */

            Obj *opts = AS_OBJ(make_map(vm));
            vm_push(vm, val_obj(opts));
            map_set(vm, opts, "allow_private", val_bool(true));
            map_set(vm, opts, "timeout", val_num(DELEGATE_TIMEOUT_DFLT));
            map_set(vm, opts, "max_bytes", val_num((double)DELEGATE_MAX_BYTES_DFLT));
            Value urlv = make_string_cstr(vm, url);
            vm_push(vm, urlv);
            Value cargs[2] = { urlv, val_obj(opts) };
            Value r;
            native_http_get(vm, 2, cargs, &r);
            vm_push(vm, r);

            bool hok = false; const char *rb = "";
            { int f = 0; Value v = map_get(vm, AS_OBJ(r), "ok", &f);   if (f && IS_BOOL(v)) hok = AS_BOOL(v); }
            { int f = 0; Value v = map_get(vm, AS_OBJ(r), "body", &f); if (f && IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) rb = obj_string(AS_OBJ(v)); }

            bool parsed_jv = false;
            if (hok && rb[0]) {
                char jerr[128] = {0};
                int depth = vm->stack_count;
                json_parse(vm, rb, jerr, sizeof jerr);
                if (!jerr[0] && vm->stack_count > depth) {
                    parsed_jv = true;
                    Value jv = vm_peek(vm, 0); /* 保持栈上（根），读其字段 */
                    if (IS_OBJ(jv) && AS_OBJ(jv)->type == OBJ_MAP) {
                        int f = 0; Value v = map_get(vm, AS_OBJ(jv), "state", &f);
                        if (f && IS_OBJ(v) && AS_OBJ(v)->type == OBJ_STRING) {
                            const char *ns = obj_string(AS_OBJ(v));
                            if (strcmp(ns, "completed") == 0 || strcmp(ns, "failed") == 0 ||
                                strcmp(ns, "canceled") == 0) {
                                map_set(vm, rec, "state", make_string_cstr(vm, ns));
                                int f2 = 0; Value rv = map_get(vm, AS_OBJ(jv), "result", &f2);
                                if (f2) map_set(vm, rec, "result", rv);
                                int f3 = 0; Value ev = map_get(vm, AS_OBJ(jv), "error", &f3);
                                if (f3 && IS_OBJ(ev) && AS_OBJ(ev)->type == OBJ_STRING)
                                    map_set(vm, rec, "error", ev);
                                delegate_write_record(vm, task_dir, id, rec, rerr, sizeof rerr);
                            }
                        }
                    }
                } else {
                    vm->error = false; vm->error_msg[0] = '\0';
                }
            }
            /* 弹临时对象（下→上）：rec, opts, urlv, r, [jv?]。 */
            if (parsed_jv) vm_pop(vm);
            vm_pop(vm); /* r */
            vm_pop(vm); /* urlv */
            vm_pop(vm); /* opts */
        }
    }

    Value res = delegate_build_result(vm, rec);
    vm_pop(vm); /* rec */
    *out = res;
}

/* ── delegate_status(task_id) -> {ok,...}（只读本地，不查 executor）─ */
void native_delegate_status(VM *vm, int argc, Value *args, Value *out) {
    if (!delegate_gate_open(vm, out)) return;
    if (argc != 1) { vm_set_error(vm, "delegate_status() needs (task_id)"); return; }
    const char *id = NULL;
    if (!arg_string(vm, args[0], &id)) return;
    if (!delegate_valid_id(id)) { *out = delegate_result(vm, false, "bad task_id"); return; }
    const char *task_dir = delegate_cfg("DELEGATE_TASK_DIR", DELEGATE_TASK_DIR_DFLT);
    Obj *rec = NULL;
    char rerr[DELEGATE_ERR_MAX] = {0};
    if (!delegate_read_record(vm, task_dir, id, &rec, rerr, sizeof rerr)) {
        *out = delegate_result(vm, false, rerr);
        return;
    }
    vm_push(vm, val_obj(rec));
    Value res = delegate_build_result(vm, rec);
    vm_pop(vm); /* rec */
    *out = res;
}

#endif /* LUME_HAS_DELEGATE */
