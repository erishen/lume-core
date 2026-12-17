Value vm_native(VM *vm, int argc, Value *args, Native2 impl) {
    Value out = val_null();
    impl(vm, argc, args, &out);
    return out;
}

Value b_run(VM *vm, int argc, Value *args) {
    (void)argc; (void)args;
    bridge_run(vm);
    return val_null();
}
Value b_print(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_print); }
Value b_str(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_str); }
Value b_int(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_int); }
Value b_float(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_float); }
Value b_bool(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_bool); }
Value b_string(VM *vm, int argc, Value *args)    { return vm_native(vm, argc, args, native_str); }
Value b_len(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_len); }
Value b_keys(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_keys); }
Value b_get(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_get); }
Value b_range(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_range); }
Value b_map(VM *vm, int argc, Value *args)        { return vm_native(vm, argc, args, native_map); }
Value b_filter(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_filter); }
Value b_reduce(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_reduce); }
/* b_sql_query / b_sql_write: SQLite builtins (builtins_sql.c), compiled in
 * when the Makefile probe found libsqlite3; stubs below otherwise. */
Value b_sql_query(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_sql_query); }
Value b_sql_write(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_sql_write); }
Value b_sql_tx_begin(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_sql_tx_begin); }
Value b_sql_tx_exec(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_sql_tx_exec); }
Value b_sql_tx_query(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_sql_tx_query); }
Value b_sql_tx_commit(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_sql_tx_commit); }
Value b_sql_tx_rollback(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_sql_tx_rollback); }
Value b_json(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_json); }
Value b_num_str(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_num_str); }
Value b_stringify(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_stringify); }
Value b_typeof(VM *vm, int argc, Value *args)    { return vm_native(vm, argc, args, native_typeof); }
Value b_error(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_error); }
Value b_now(VM *vm, int argc, Value *args)        { return vm_native(vm, argc, args, native_now); }
Value b_env(VM *vm, int argc, Value *args)        { return vm_native(vm, argc, args, native_env); }
Value b_argv(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_argv); }
Value b_files(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_files); }
Value b_read_file(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_read_file); }
Value b_read_stdin(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_read_stdin); }
Value b_write_file(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_write_file); }
Value b_mkdir(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_mkdir); }
Value b_unlink(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_unlink); }
Value b_rename(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_rename); }
Value b_lock_file(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_lock_file); }
Value b_unlock_file(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_unlock_file); }
Value b_strftime(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_strftime); }
Value b_put(VM *vm, int argc, Value *args)        { return vm_native(vm, argc, args, native_put); }
Value b_push(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_push); }
Value b_try(VM *vm, int argc, Value *args)        { return vm_native(vm, argc, args, native_try); }
Value b_sort(VM *vm, int argc, Value *args)       { return vm_native(vm, argc, args, native_sort); }
Value b_str_match(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_str_match); }
Value b_multipart(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_multipart); }
Value b_tools(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_tools); }
Value b_skills(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_skills); }
Value b_mcps(VM *vm, int argc, Value *args)      { return vm_native(vm, argc, args, native_mcps); }
Value b_discovery_endpoints(VM *vm, int argc, Value *args)
{ return vm_native(vm, argc, args, native_discovery_endpoints); }
Value b_catalog(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_catalog); }
Value b_http_get(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_http_get); }
Value b_http_post(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_http_post); }
Value b_http_put(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_http_put); }
Value b_http_patch(VM *vm, int argc, Value *args){ return vm_native(vm, argc, args, native_http_patch); }
Value b_http_delete(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_http_delete); }
Value b_http_stream_open(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_http_stream_open); }
Value b_http_stream_read(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_http_stream_read); }
Value b_http_stream_close(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_http_stream_close); }
/* P18 server-side SSE push: thin wrappers over builtins_http.c. */
Value b_sse_open(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_sse_open); }
Value b_sse_send(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_sse_send); }
Value b_sse_close(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_sse_close); }

/* When the build opts out of HTTP (LUME_HAS_HTTP=0 — the Windows/mingw port
 * excludes src/builtins_http.c), the native_http_* symbols still have to
 * exist so the always-compiled b_http_* wrappers above link. Those wrappers
 * are unreferenced in that build: interp.c seeds the same names against its
 * own diagnostic stub (no external wrapper symbol needed), which is what
 * produces the clear runtime error. These implementations exist purely to
 * keep the link closed. */
#if !LUME_HAS_HTTP
static void native_http_unavailable(VM *vm, int argc, Value *args, Value *out) {
    (void)argc; (void)args; (void)out;
    vm_set_error(vm, "http_* unavailable: this build was compiled without LUME_HAS_HTTP");
}
void native_http_get(VM *vm, int argc, Value *args, Value *out)    { native_http_unavailable(vm, argc, args, out); }
void native_http_post(VM *vm, int argc, Value *args, Value *out)   { native_http_unavailable(vm, argc, args, out); }
void native_http_put(VM *vm, int argc, Value *args, Value *out)    { native_http_unavailable(vm, argc, args, out); }
void native_http_patch(VM *vm, int argc, Value *args, Value *out)  { native_http_unavailable(vm, argc, args, out); }
void native_http_delete(VM *vm, int argc, Value *args, Value *out) { native_http_unavailable(vm, argc, args, out); }
void native_http_stream_open(VM *vm, int argc, Value *args, Value *out)  { native_http_unavailable(vm, argc, args, out); }
void native_http_stream_read(VM *vm, int argc, Value *args, Value *out)  { native_http_unavailable(vm, argc, args, out); }
void native_http_stream_close(VM *vm, int argc, Value *args, Value *out) { native_http_unavailable(vm, argc, args, out); }
void native_sse_open(VM *vm, int argc, Value *args, Value *out)  { native_http_unavailable(vm, argc, args, out); }
void native_sse_send(VM *vm, int argc, Value *args, Value *out)  { native_http_unavailable(vm, argc, args, out); }
void native_sse_close(VM *vm, int argc, Value *args, Value *out) { native_http_unavailable(vm, argc, args, out); }
#endif

/* Same pattern as the http_* stubs: when the build has no libsqlite3
 * (LUME_HAS_SQLITE=0 — the Makefile probe failed), the two native_sql_*
 * symbols still have to exist so the always-compiled b_sql_* wrappers
 * link. sql_query/sql_write stay registered and type-checkable; calling
 * them fails clearly at runtime instead of crashing on a missing symbol. */
#if !LUME_HAS_SQLITE
static void native_sql_unavailable(VM *vm, int argc, Value *args, Value *out) {
    (void)argc; (void)args; (void)out;
    vm_set_error(vm, "sql_* unavailable: this build was compiled without libsqlite3");
}
void native_sql_query(VM *vm, int argc, Value *args, Value *out) { native_sql_unavailable(vm, argc, args, out); }
void native_sql_write(VM *vm, int argc, Value *args, Value *out) { native_sql_unavailable(vm, argc, args, out); }
void native_sql_tx_begin(VM *vm, int argc, Value *args, Value *out) { native_sql_unavailable(vm, argc, args, out); }
void native_sql_tx_exec(VM *vm, int argc, Value *args, Value *out) { native_sql_unavailable(vm, argc, args, out); }
void native_sql_tx_query(VM *vm, int argc, Value *args, Value *out) { native_sql_unavailable(vm, argc, args, out); }
void native_sql_tx_commit(VM *vm, int argc, Value *args, Value *out) { native_sql_unavailable(vm, argc, args, out); }
void native_sql_tx_rollback(VM *vm, int argc, Value *args, Value *out) { native_sql_unavailable(vm, argc, args, out); }
#endif

Value b_default_route(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_default_route); }
Value b_resolve(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_resolve); }

/* ---- P14 gated child processes (builtins_spawn.c) -------------------- */
Value b_spawn(VM *vm, int argc, Value *args)     { return vm_native(vm, argc, args, native_spawn); }
Value b_proc_read(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_proc_read); }
Value b_proc_wait(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_proc_wait); }
Value b_proc_kill(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_proc_kill); }

/* ---- 节点间点对点通讯 (builtins_peer.c) ------------------------------ */
Value b_peer_send(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_peer_send); }
Value b_peer_verify(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_peer_verify); }
Value b_peer_node(VM *vm, int argc, Value *args)   { return vm_native(vm, argc, args, native_peer_node); }
Value b_peer_nonce(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_peer_nonce); }

/* ---- 任务委派观察 (builtins_delegate.c) ------------------------------ */
Value b_delegate_submit(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_delegate_submit); }
Value b_delegate_observe(VM *vm, int argc, Value *args) { return vm_native(vm, argc, args, native_delegate_observe); }
Value b_delegate_status(VM *vm, int argc, Value *args)  { return vm_native(vm, argc, args, native_delegate_status); }

/* Same shape as the http/sql/spawn stubs: when the build opts out of HTTP
 * (LUME_HAS_PEER=0 — peer needs the http surface), the always-compiled
 * b_peer_* wrappers still need their native symbols to link. interp.c keeps
 * the names registered/type-checkable and raises the clear runtime error via
 * b_peer_unavailable; these only close the link. */
#ifndef LUME_HAS_PEER
#define LUME_HAS_PEER 1
#endif
#if !LUME_HAS_PEER
static void native_peer_unavailable(VM *vm, int argc, Value *args, Value *out) {
    (void)argc; (void)args; (void)out;
    vm_set_error(vm, "peer_* unavailable: this build was compiled without LUME_HAS_PEER");
}
void native_peer_send(VM *vm, int argc, Value *args, Value *out)   { native_peer_unavailable(vm, argc, args, out); }
void native_peer_verify(VM *vm, int argc, Value *args, Value *out) { native_peer_unavailable(vm, argc, args, out); }
void native_peer_node(VM *vm, int argc, Value *args, Value *out)   { native_peer_unavailable(vm, argc, args, out); }
void native_peer_nonce(VM *vm, int argc, Value *args, Value *out)  { native_peer_unavailable(vm, argc, args, out); }
#endif
/* Same shape as the peer/http/sql stubs: when LUME_HAS_DELEGATE=0 (delegate
 * needs the http surface), the always-compiled b_delegate_* wrappers still
 * need their native symbols to link. interp.c keeps the names registered and
 * raises the clear runtime error via b_delegate_unavailable. */
#ifndef LUME_HAS_DELEGATE
#define LUME_HAS_DELEGATE 1
#endif
#if !LUME_HAS_DELEGATE
static void native_delegate_unavailable(VM *vm, int argc, Value *args, Value *out) {
    (void)argc; (void)args; (void)out;
    vm_set_error(vm, "delegate_* unavailable: this build was compiled without LUME_HAS_DELEGATE");
}
void native_delegate_submit(VM *vm, int argc, Value *args, Value *out)  { native_delegate_unavailable(vm, argc, args, out); }
void native_delegate_observe(VM *vm, int argc, Value *args, Value *out) { native_delegate_unavailable(vm, argc, args, out); }
void native_delegate_status(VM *vm, int argc, Value *args, Value *out)  { native_delegate_unavailable(vm, argc, args, out); }
#endif
/* Same shape as the http and sql stubs (do not write their wildcard names
 * inside a block comment: the star-slash closes it early). builtins_spawn.c
 * is POSIX-only and filtered out of the Windows build, but the
 * always-compiled b_spawn wrappers above still need their native symbols.
 * interp.c keeps the names registered and type-checkable through its own
 * diagnostic stub and raises the clear runtime error; these implementations
 * only close the link. */
#ifndef LUME_HAS_SPAWN
#define LUME_HAS_SPAWN 1
#endif
#if !LUME_HAS_SPAWN
static void native_spawn_unavailable(VM *vm, int argc, Value *args, Value *out) {
    (void)argc; (void)args; (void)out;
    vm_set_error(vm, "spawn_* unavailable: this build has no POSIX process support");
}
void native_spawn(VM *vm, int argc, Value *args, Value *out)     { native_spawn_unavailable(vm, argc, args, out); }
void native_proc_read(VM *vm, int argc, Value *args, Value *out) { native_spawn_unavailable(vm, argc, args, out); }
void native_proc_wait(VM *vm, int argc, Value *args, Value *out) { native_spawn_unavailable(vm, argc, args, out); }
void native_proc_kill(VM *vm, int argc, Value *args, Value *out) { native_spawn_unavailable(vm, argc, args, out); }
#endif
