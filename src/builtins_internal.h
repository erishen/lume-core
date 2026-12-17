#ifndef LUME_BUILTINS_INTERNAL_H
#define LUME_BUILTINS_INTERNAL_H

#include "builtins.h"
/* The host build reached minijson.h / tools.h / skills.h / sqlite_tool.h
 * through agenthttpd.h. This tree has no agent-httpd. The discovery builtins
 * below (tools() / skills() / mcps() / catalog()) keep the same surface, but
 * the tool & skill tables behind them are this tree's own (see the registry
 * block further down) — nothing is read out of a host static library. */

/* 内建函数实现的跨文件共享声明(builtins.c / builtins_sql.c /
 * builtins_fs.c / builtins_catalog.c / builtins_hof.c)。
 * native_* 是各片的实现,b_* 包装(builtins.c)与片间 helper
 * (list_push / 排序比较器)都经此声明;仅片内自用的 static 不在此列。 */

/* ---- 基础 helper(builtins.c) ---- */
bool arg_string(VM *vm, Value v, const char **out);
void str_of_value(VM *vm, Value v, Value *out);
int value_from_map(VM *vm, int argc, Value *args, Value *v);

/* ---- 列表 / 排序 helper(builtins_fs.c) ---- */
void list_push(VM *vm, Obj *list, Value v);
int str_entry_cmp(const void *a, const void *b);
int skill_entry_cmp(const void *a, const void *b);

/* ---- 文件 / 环境 / 锁 / 时间(builtins_fs.c) ---- */
void native_env(VM *vm, int argc, Value *args, Value *out);
void native_argv(VM *vm, int argc, Value *args, Value *out);
void native_files(VM *vm, int argc, Value *args, Value *out);
void native_read_file(VM *vm, int argc, Value *args, Value *out);
void native_read_stdin(VM *vm, int argc, Value *args, Value *out);
void native_write_file(VM *vm, int argc, Value *args, Value *out);
void native_mkdir(VM *vm, int argc, Value *args, Value *out);
void native_unlink(VM *vm, int argc, Value *args, Value *out);
void native_rename(VM *vm, int argc, Value *args, Value *out);
void native_lock_file(VM *vm, int argc, Value *args, Value *out);
void native_unlock_file(VM *vm, int argc, Value *args, Value *out);
void native_strftime(VM *vm, int argc, Value *args, Value *out);
void native_put(VM *vm, int argc, Value *args, Value *out);

/* ---- 工具 / 技能 / MCP / 目录(builtins_catalog.c) ---- */
/* The host read these out of agent-httpd's tool/skill tables. Here they are
 * this tree's own registry: same names, same accessors, same empty-by-default
 * behaviour — the standalone compiler has no agent tools to index, so
 * tools()/skills()/catalog() report empty lists rather than being removed
 * (removing them would fork the language surface).
 * SKILL_DESC_MAX is the /discovery view's description cap; catalog() carries
 * the full text. */
#define TOOL_MAX   64
#define SKILL_MAX  256
#define SKILL_DESC_MAX 64

typedef struct {
    const char *name;
    const char *desc;   /* may be NULL */
    const char *path;   /* may be NULL: not indexed from disk */
} SkillInfo;

/* ToolDef mirrors the host's agent-tool record minus the function pointer:
 * a tool here is a name, a description and an OpenAI-style params schema —
 * this tree can only report on tools, not execute them. */
typedef struct {
    const char *name;
    const char *desc;
    const char *params; /* JSON schema, "{}" when unknown; may be NULL */
    const char *path;   /* may be NULL */
} ToolDef;

int  tools_count(void);
const ToolDef *tools_get(int i);
int  skills_count(void);
const SkillInfo *skills_get(int i);
/* Registering a tool or a skill: the host did this at start-up from its own
 * tables. Nothing registers here, so the counts stay 0 until this tree grows
 * an agent surface of its own. */
void tool_register(const char *name, const char *desc);
void skill_register(const char *name, const char *desc, const char *path);

void native_tools(VM *vm, int argc, Value *args, Value *out);
void native_skills(VM *vm, int argc, Value *args, Value *out);
void native_mcps(VM *vm, int argc, Value *args, Value *out);
void native_discovery_endpoints(VM *vm, int argc, Value *args, Value *out);
void native_catalog(VM *vm, int argc, Value *args, Value *out);

/* ---- 出站 HTTP(builtins_http.c) ---- */
/* http_get(url, {headers?, timeout?, max_bytes?, allow_private?}) and
   http_post/put/patch(url, {headers?, body?, timeout?, max_bytes?,
   allow_private?}) / http_delete(url, ... same as get) ->
   {ok, status, body, err}. Raw sockets on purpose: this tree only links libc
   (plus the optional libLLVM and libssl), so there is no libcurl and the
   agent-httpd fetch_url in the submodule cannot be reached from here. The
   SSRF model mirrors the host one (public-only unless allow_private).
   Carrying methods add Content-Length and emit the body after the header
   block; 301/302/303 downgrade a body-carrying method to GET and drop
   Content-Length (RFC 7231 6.4.4), 307/308 keep method and body. */
void native_http_get(VM *vm, int argc, Value *args, Value *out);
void native_http_post(VM *vm, int argc, Value *args, Value *out);
void native_http_put(VM *vm, int argc, Value *args, Value *out);
void native_http_patch(VM *vm, int argc, Value *args, Value *out);
void native_http_delete(VM *vm, int argc, Value *args, Value *out);

/* ---- 入站 SSE 流 (builtins_http.c; Windows 由 builtins.c 出 stub) ----
 * http_stream_open(url, {headers?, timeout?, allow_private?}) -> {ok, handle, status, err}
 * http_stream_read(handle, timeout_ms?) -> {ok, event, data, id, eof, err}
 * http_stream_close(handle) -> bool
 * Interpreter-only: registered in interp.c but NOT in the native emitters'
 * BUILTINS[], so --compile-text rejects these names (call to unknown function),
 * exactly like spawn. v1 has no auto-reconnect; the caller receives `id`. */
void native_http_stream_open(VM *vm, int argc, Value *args, Value *out);
void native_http_stream_read(VM *vm, int argc, Value *args, Value *out);
void native_http_stream_close(VM *vm, int argc, Value *args, Value *out);

/* ---- 服务端 SSE 主动推送 (builtins_http.c; Windows 由 builtins.c 出 stub) ----
 * sse_open() -> {ok, status, err}
 * sse_send(data) -> {ok, err}   (data: string 原样; 其它值 JSON 序列化)
 * sse_close() -> {ok, err}
 * 与 http_stream_* 同理: interpreter-only, 不进 native 发射器 BUILTINS[],
 * 所以 --compile-text 拒这些名(call to unknown function)。handler 运行中
 * 通过它们驱动当前请求的实时连接(bridge_serve.c 的 vm->sse_fd)。 */
void native_sse_open(VM *vm, int argc, Value *args, Value *out);
void native_sse_send(VM *vm, int argc, Value *args, Value *out);
void native_sse_close(VM *vm, int argc, Value *args, Value *out);

/* ---- 高阶集合函数(builtins_hof.c) ---- */
void native_range(VM *vm, int argc, Value *args, Value *out);
void native_map(VM *vm, int argc, Value *args, Value *out);
void native_filter(VM *vm, int argc, Value *args, Value *out);
void native_reduce(VM *vm, int argc, Value *args, Value *out);

/* ---- SQLite(builtins_sql.c; 无 libsqlite3 的构建由 builtins.c 出 stub) ---- */
void native_sql_query(VM *vm, int argc, Value *args, Value *out);
void native_sql_write(VM *vm, int argc, Value *args, Value *out);
void native_sql_tx_begin(VM *vm, int argc, Value *args, Value *out);
void native_sql_tx_exec(VM *vm, int argc, Value *args, Value *out);
void native_sql_tx_query(VM *vm, int argc, Value *args, Value *out);
void native_sql_tx_commit(VM *vm, int argc, Value *args, Value *out);
void native_sql_tx_rollback(VM *vm, int argc, Value *args, Value *out);
/* OBJ_SQLTX finalizer — value.c calls it when the GC reclaims a tx handle. */
void sql_tx_finalize(Obj *o);

/* ---- P14 子进程(builtins_spawn.c; Windows 由 builtins.c 出 stub) ----
 * spawn(argv: list<string>, {input?}) -> {ok, handle, pid, err}
 * proc_read(handle, "stdout"|"stderr", timeout_ms?) -> {ok, data, eof, err}
 * proc_wait(handle, timeout_ms?) -> {ok, exit, err}
 * proc_kill(handle) -> bool
 * handle is a 1-based opaque process-table slot, NOT an OS pid or fd; the
 * gate (VM.spawn_enabled + VM.spawn_allow) is checked inside each native. */
void native_spawn(VM *vm, int argc, Value *args, Value *out);
void native_proc_read(VM *vm, int argc, Value *args, Value *out);
void native_proc_wait(VM *vm, int argc, Value *args, Value *out);
void native_proc_kill(VM *vm, int argc, Value *args, Value *out);
void native_peer_send(VM *vm, int argc, Value *args, Value *out);
void native_peer_verify(VM *vm, int argc, Value *args, Value *out);
void native_peer_node(VM *vm, int argc, Value *args, Value *out);
void native_peer_nonce(VM *vm, int argc, Value *args, Value *out);
/* ---- 任务委派观察 (builtins_delegate.c) ---- */
void native_delegate_submit(VM *vm, int argc, Value *args, Value *out);
void native_delegate_observe(VM *vm, int argc, Value *args, Value *out);
void native_delegate_status(VM *vm, int argc, Value *args, Value *out);

#endif /* LUME_BUILTINS_INTERNAL_H */
