# TODO

> **现状快照（2026-12-26 20:08 实测）**：HEAD `0e5b7ee` = tag **`v0.17.5`**，与 `origin/main` 同步、ahead 0、工作区干净；`v0.17.5` 已发布（`d710efb` TODO 口径刷新 → `0e5b7ee` `chore(release): 0.17.5`，Makefile `0.17.5` + CHANGELOG `[0.17.5] - 2026-12-26`，含 `beec023` 4 个信任类库一致性门禁 + `ssrf-parity dns-fail` 修复、`2927e80` release-build 与 test 串行化以消除 macOS runner 槽位争抢），tag 触发的 `ci`（`51943837775`）与 `Release`（`51943837842`）全 success，8 个平台资产（darwin/linux × arm64/x64 各 tar.gz + sha256）已上传。本地 `make check` / `make test` / `make check-version` / `make privacycheck` / `make treecheck` 全绿，`check-release-version.py --tag v0.17.5` 通过。下方 P1–P20 全部已勾选关闭（多为已落地条目的推理记录），**`make todo` = `nothing pending`**：P14 的 spawn 余量在外部 `resolve-lume` 项目（已在条目内标注），P19 的两项 deferred 一项休眠（选 (a) 才唤醒）、一项由 agent-httpd 12-07 的结论关闭。P14 / P17 / P18 已永久定为 interpreter-only、不进宿主镜像；P16 已闭。历史快照：12-26 发版前为 `2927e80` / `v0.17.4`（其上 `d710efb` 为本地刷新 TODO 快照的一笔），2026-11-24 为 `828d908` / `v0.14.1`（ci `45033206420` / Release `45033206354` 均 success）。
>
> **2026-12-05**：新增 **P20**（文末）——oscar-paypal-lume（首个业务面完整的 lume 真实应用）实战反馈的 5 项语言缺口：P20-1 金额/定点格式化内建（最高价值）、P20-2 SQLite create 选项、P20-3 `--check` 缺 `run()` 告警、P20-4 `try()`×`http_*` 错误通道语义、P20-5 渐进 map 构造。**2026-12-07 更新**：P20-1 已随 v0.15.1 落地（core + 宿主树 `lang/`）；P20-4 以文档结案（SPEC §6.3/§6.10 + LUME.md），try() 隐式透传研究后否决（理由见文末）；P20-2 / P20-3 / P20-5 同日落地（DSL SQL 建库惯用法 + `--check` 缺 run() 告警 + 渐进 map 构造，core + 宿主树 `lang/`）。五项 P20 全部结案。

**勾选约定（2026-12-13）**：`- [x]` = 已关闭 —— 要么已经落地，要么已经决定不做、或剩余部分明确属于另一个项目（推理保留在条目内）；`- [ ]` = 本仓真正待办。`make todo` 只列未勾选项。

Priorities reflect the 2026-10-15 project review, after the v0.7.0 CI
closure (asan zero-leak on Linux, Windows CI green without libgnurx).
Order: highest value per unit of risk first.

## 状态总览

- 未关闭: **无**（`make todo` = `nothing pending`，2026-12-13 归一化勾选后已全部结案）。
- 已关闭并归档: P1–P12、P14–P19（含 P10 的间歇 SIGSEGV，根因 2026-10-23 修在两个发射器；P14 的外部余量在 `resolve-lume`、P19 两项 deferred 已休眠/由 agent-httpd 结论关闭，详见上方现状快照与条目内说明）。
- P20 五项已全部结案，留在本文件是因为它还在当前发布周期内。

## Intentional boundaries — do not file as gaps

These are deliberate design decisions; re-proposing them is noise
(kept here so future reviews don't re-list them):

- `m["k"]` scalar reads on typed bindings: use `get(m, "k")` on native
  backends (opaque anon struct).
- Local functions don't capture; same-name locals in one function are a
  compile error (§4.14 rules).
- Arrow lambdas accept `: T` on parameters but have no return-type
  annotation.
- `json(str)` parse direction was interpreter-only until tagged-any; 2026-10-16 native backends parse it through a `LumeSlot*` tagged-any (SPEC 865).
- `str_match`/`regex` are interpreter-only: the match-list element is an
  anonymous `{text,index,groups}` map with no native emission path (SPEC
  §6.2). Windows CI exercises the vendored regex through the interpreter
  (`examples/regex-smoke.lume`).
- Third-party package managers are not build dependencies: vendor small
  deps instead (musl regex precedent after libgnurx vanished from MSYS2).
- No unguarded shell primitive: a child process is started only through a
  gated, rooted `spawn()` builtin (P14), never a language keyword or an
  implicit capability. `run()` is the agent loop, not shell execution — a
  process must call `spawn()` explicitly, under a `LUME_SPAWN_ROOT` allowlist
  with a no-spawn default, exactly like `--no-fs` / `LUME_FS_ROOT`.

## P14 — Sidecar execution layer: what a pure-lume-core executor needs (filed 2026-11-04)

Filed after the resolve-lume / lume-a2a C-A work: `task.delegate` routes a
job to a host **sidecar** (Node, `spawn('sh'|-c)`, `node:sqlite` job store,
SSE streaming, MCP client) because **lume-core has no process builtin**. The
question on the table: "replace the Node sidecar with lume-core?" Answer,
scoped here so a future review does not re-derive it: **the logic layer can
move to core today; the execution layer cannot, without these two additions.**

Ground truth (verified in `src/`, not from README memory):

| sidecar uses Node for | Node primitive | in lume-core? |
|---|---|---|
| job metadata store | `node:sqlite` | ✅ `builtins_sql.c` links `sqlite3` (P6 closed the tx surface) |
| HTTP routes / auth | `http.createServer` | ✅ `server{}` DSL + `exec_statement_route`/`_verbs`/`_tool` |
| 42 tool definitions | `builtin-tools.json` | ✅ `builtins_catalog.c` tool/skill registry |
| business rules / summaries | JS pure logic | ✅ `.lume` |
| **`sh -c` / `make` / `uv run python`** | `child_process.spawn` | ❌ no process builtin (searched `src/builtins*.c` + `interp.c`) |
| **SSE streaming a running job** | long-lived streamed response | ✅ P18 server-side SSE push (`sse_open`/`sse_send`/`sse_close`, 2026-11-10) |
| **MCP streamableHttp client** | long-lived SSE client | ❌ same |
| **crash-restart launcher** | `spawn bash` + exit handler | ❌ no process management |

**Status of this snapshot (updated 2026-11-10).** The table is kept as
filed on 2026-11-04, not rewritten: the `sh -c` row is now closed by
P14's `spawn`, the MCP streamableHttp client row is closed by P17's
`http_stream_*` (an inbound SSE client), and the **SSE streaming a running
job** row is closed by P18's server-side SSE push
(`sse_open`/`sse_send`/`sse_close`, 2026-11-10); the crash-restart
launcher remains out of scope. Recorded here so the ❌ column is not read
as current ground truth.

So: migrate routing / SQLite / tool defs / summaries to `.lume` now; keep only
the three "hands" — **spawn a child, stream its output while it runs, hold a
long-lived MCP stream** — either in `agent-httpd` or a tiny Node shim. Two core
builtins close that gap without pulling the whole runtime in.

- [x] **`spawn()` — gated, allowlisted, with a no-spawn default (the big one,
      ~a project).** Original shape: `spawn(args, {input?, env?})` returns
      `{pid, stdout_fd, stderr_fd}` with `proc_read` / `proc_wait` /
      `proc_kill` siblings. **Landed 2026-11-08: step 1 (the gate + the
      interpreter leg) and step 2 (root resolution, filtered `env`,
      generation-tagged handles).**
      **Status corrected 2026-11-09:** the old "Still open: the two native
      emitters, host integration and streaming" list is superseded.
      Decision (a) below closed the emitter question **permanently**
      (interpreter-only, enforced by `tests/spawn-native-gate.sh`; P17
      has its own `stream-native-gate.sh`), host integration is closed as
      a permanent core-only boundary in the host `TODO.md` P14 mirror,
      and `649f2df` landed streaming `proc_read` (a live child is tailed,
      not collected at exit). No builtin is missing. This item stays
      unchecked only because **Done when** below still asks for the
      `resolve-lume` sidecar to serve the same `/api/jobs` contract from
      a `.lume` executor — integration work, a separate project.

      **Closed here 2026-12-13:** nothing in this repo is missing, and the
      sidecar lives in `erishen/resolve-lume`, so an unchecked box here could
      only ever mean "go look in another repo". Track it there; this entry is
      the record of why the boundary sits where it does.

      **Verified 2026-11-09 against the remote project (read-only):** the
      `Done when` condition is still unmet. `erishen/resolve-lume@e90b5dc`
      (main, 2026-11-05) keeps the whole gateway in `sidecar/*.js`:
      `server.js` answers `GET /api/jobs` and `POST /api/jobs` and calls
      `server.listen`, while `store.js` persists jobs through
      `node:sqlite`'s `DatabaseSync` (WAL). Its own README lists the
      sidecar as a **Node** host-resident process on 127.0.0.1:3000 and
      credits `/api/jobs` persistence to `node:sqlite`; the
      "zero-Node-runtime-dependency" claim covers the backend/frontend
      containers, not that host sidecar. The three `.lume` files are
      `lume-tools/tools.lume` (five demo MCP tools), the generated
      `lume-tools/sidecar_ro.lume` (stdio MCP bridge onto the Node
      sidecar's 42 tools) and `peer_node.lume` (an A2A static peer) —
      none of them owns routes, SQLite, tool defs or summaries. So the
      remaining work is a rewrite/integration in that external repo,
      not a missing core builtin: gated `spawn`, streaming `proc_read`
      and P17's inbound SSE client are all shipped here. Keep this box
      unchecked until a `.lume` executor actually serves `/api/jobs`.
- [x] **Gate first, spawn second** (2026-11-08). Opt-IN `--spawn` /
      `LUME_SPAWN=1` **plus** a mandatory comma-separated
      `LUME_SPAWN_ALLOW`; enabling spawn with an empty allowlist permits
      nothing (fail closed). `spawn(argv)` hands a string list straight to
      `execv()` / `execve()` with a realpath-resolved absolute binary — no
      shell, no `system()`, no `execvp()`, no PATH search, no command line
      assembled from script text — and argv is length/type/size checked.
      `input` (<= 4096 bytes) and a filtered `env` map are supported
      (step 2, see below).
      Refusals answer `{ok:false, err}` so a supervisor can branch on them,
      and the error never echoes the rejected command back (no allowlist
      probing through error text). An ungated shell primitive is exactly the
      disclosure P5/P11/P13 and lume-a2a's `check_public.lume` guard against,
      so the gate landed before the spawn builtin, as the original item
      required. (The original text proposed `--no-spawn` / `LUME_NO_SPAWN`;
      that is an opt-OUT switch and would have left the pure binary spawnable
      by default — inverted to opt-IN.)
- [x] **The four interpreter builtins + the full registration chain**
      (2026-11-08). New `src/builtins_spawn.c`; `LUME_BUILTIN_NAMES` and
      `LUME_BUILTIN_SIG` in `typecheck.c`; dispatch in `interp.c` behind a
      `LUME_HAS_SPAWN` switch (same pattern as `LUME_HAS_HTTP`); `b_*`
      wrappers and Windows stubs in `builtins.c`; declarations in
      `builtins.h` / `builtins_internal.h`; `VM.spawn_enabled` /
      `spawn_allow` in `lume.h`; CLI + env parsing in `main.c`; Makefile
      SRCS, Windows `filter-out`, `CFLAGS`, `spawn-test`, `test:` and
      `.PHONY`. `make test` is green including `spawn-test` (five offline
      rounds, 52 assertions after step 2) and `native-consistency`
      (no regressions).
- [x] **Two native emitters + a native-consistency case — CLOSED by
      decision (a), 2026-11-08 (no emitter work will be done).** Adopted
      option (a): `spawn` is **interpreter-only**, permanently. A compiled
      lume binary has no `VM` (`spawn_enabled` / `spawn_allow` /
      `spawn_root` are VM fields) and `rt.c` has no gate of its own, so a
      native helper could only ever be an ungated process primitive.
      `make check` → `spawn-native-gate` now *enforces* the decision: it
      fails if a spawn token appears in `rt.c`, `codegen_call.c`,
      `llvm_codegen_internal.h`, `codegen_scan.c` or `llvm_cg_scan.inc`;
      asserts `--compile-text` still rejects
      `tests/spawn-native-denied.lume` with "call to unknown function";
      and (POSIX) asserts the interpreter leg can still spawn when gated,
      so the gate cannot be satisfied by deleting the builtin from the
      language. Both negative controls were replayed — an injected
      `"spawn"` token in `rt.c` turns it red, and a blinded matcher is
      caught by its own self-check. Option (b) remains available, but
      requires a real fail-closed startup policy in `rt.c` **and** a
      deliberate rewrite of this gate; it must not be started by merely
      declaring the helpers in the survey below. That survey is kept as
      the reasoning record, not as a work plan.

      Code survey
      ground truth, not README memory: `rt.c` is **not** in the main
      binary's `SRCS` (`backend.c` compiles it only for native output), so
      the process table cannot simply be shared between the interpreter and
      the emitters. The `BUILTINS[]` tables in `codegen_call.c` and
      `llvm_codegen_internal.h` only express homogeneous scalar signatures,
      so a map-returning helper needs the `kdj` / `alpha_beta` shape:
      `type_anon_struct()` inference in both `codegen_scan.c` and
      `llvm_cg_scan.inc`, a hand-written `declare i8*` in
      `emit_builtin_declares()`, a call branch in each emitter, and a
      `LumeMap*` helper in `rt.c`. LLVM declares helpers on demand, so it
      needs the call branch but no declare-table row.

      **Step-2 security finding (2026-11-08 — blocks a naive landing).**
      `src/rt.c` has **zero** `getenv` / `LUME_*` gate logic, and
      `cg_call` (`src/cgcall_e_call.inc`) rejects an unregistered builtin in both of
      "call to unknown function". So today a natively compiled binary
      simply cannot spawn — which is the *safe* default. Adding the helpers
      exactly as described above would instead produce a standalone binary
      with an ungated process primitive and no VM policy to consult,
      undoing the gate-first rule that P14 itself demands. Before landing
      the emitters, decide one of: (a) keep `spawn` interpreter-only and
      document that compiled lume binaries never gain a child-process
      surface; or (b) give `rt.c` its own fail-closed startup gate (read
      `LUME_SPAWN` / `LUME_SPAWN_ALLOW` / `LUME_SPAWN_ROOT` into a static
      policy, default deny) and prove it in a native case. Option (a) is
      smaller and matches the "no shell primitive" posture. This item
      must NOT be closed by merely declaring helpers. A byte-identical
      native-consistency case is in any case impossible while `spawn`
      returns a live OS pid — the opaque handle is a prerequisite either
      way.
- [x] **Host integration — CLOSED by a permanent core-only boundary,
      2026-11-08 (no hand-merge).** The host `lang/` build has neither the
      gate nor a use for a child-process surface, and with decision (a)
      there will be no native-emitter half to merge either. Copying the
      P14 registration chain (`typecheck.c` / `interp.c` / `builtins.c` /
      `lume.h` / `main.c` / `builtins_internal.h` / `builtins.h`) into
      host-owned files would add an **ungated** child-process primitive to
      a server binary, so it is deliberately NOT done. The host repo now
      records the boundary as permanent: `builtins_spawn.c` is a
      `CORE_ONLY_NAMES` entry carrying a decision note, the four spawn
      names in `tests/builtin-parity.allow` are marked PERMANENT rather
      than TRANSITIONAL, and the host `TODO.md` has a P14 mirror section.
      `lang/PIN.lag`'s accepted upstream-only deltas for those 7
      host_owned files are **intentionally retained**, not a pending
      merge — they are mostly the core-only spawn registrations. Re-opening
      this item requires landing an equivalent fail-closed gate in `lang/`
      FIRST, then removing the `CORE_ONLY_NAMES` entry, refreshing the
      parity allow list and `PIN.lag`, and documenting the policy. The
      pure `lume-core` binary stays no-spawn by default.
- [x] **`env` option + `LUME_SPAWN_ROOT` (step 2, 2026-11-08).** The old
      allowlist matched `argv[0]` exactly, but `execvp()` still searched
      `PATH`: a writable directory earlier in `PATH` could shadow an
      allowlisted name. `execvp()` is now gone entirely.
      `LUME_SPAWN_ROOT` is a colon-separated set of trusted executable
      directories (validated with `realpath()` + `S_ISDIR` at startup, an
      unresolvable entry is a hard error — the `LUME_FS_ROOT` precedent).
      Bare command names are resolved only inside those roots; **without a
      root they are refused**, and only an explicit (realpath-checked,
      `X_OK`-checked) absolute/relative path in the allowlist can run.
      Every candidate is realpath'ed again and boundary-checked, so a
      symlink inside a root cannot escape to a binary outside it. The
      original line above used `LUME_SPAWN_ROOT` for the *command list*;
      that is `LUME_SPAWN_ALLOW`, and `*_ROOT` keeps this repo's usual
      realpath-boundary meaning. Residual, documented: TOCTOU between the
      parent's `realpath` and the child's `execv` (a root that is writable
      by an attacker is already a broken deployment), and no `argv[0]`
      basename fallback for a command listed as a bare name.

      `spawn(argv,{input?,env?})` now accepts a string map. An explicit
      `env` does **not** inherit the whole parent environment: only a
      small baseline (`PATH`/`HOME`/locale/`TERM`/`TZ`/`USER`/...) plus
      the script's entries. `LD_` and `DYLD_` loader variables, `PATH`,
      `IFS`, `ENV`, `BASH_ENV`, `SHELL` overrides and non-string values
      are refused, and refusals never echo the rejected key. Without the
      option, behaviour stays `execv` with the inherited environment.
- [x] **Streaming tail of a spawned job (the `proc_read` half) — LANDED
      2026-11-08.** This is the `read_chunk(handle, timeout)` polling pair the
      item recommended: `proc_read(handle, "stdout"|"stderr", timeout_ms?)`
      already does a non-blocking poll + read (the read ends are `O_NONBLOCK`,
      the loop drains only what `poll()` reports available, and a timeout
      returns an empty `{ok,data:"",eof:false}` instead of blocking). What was
      missing was a regression test proving *incremental* tailing rather than a
      collect-at-end. New `stream` round in `tests/spawn-smoke.lume` (wired
      into `make spawn-test`): it spawns
      `sh -c '/bin/sleep 0.5; /usr/bin/printf "FIRST\n"; /bin/sleep 1.5;
      /usr/bin/printf "LAST\n"'` (external `printf` so dash's builtin
      pipe-buffering on Linux cannot mask a false green) and asserts the first
      non-empty read contains `FIRST` but not `LAST` (process still sleeping =
      real streaming), the empty poll is graceful, all chunks reassemble,
      `iters > 1` (multi-poll, not one-shot collect), and `eof` is observed.
      Verified on macOS/clang and a clean gcc:13-bookworm copy (dash as
      `/bin/sh`): both 8 assertions green. This closes the "a pure-core
      executor can **tail** a job" half of the item — `task.delegate`'s lazy
      `observe_delegate` can now read a streamed child instead of polling a
      status endpoint. CAVEAT (documented, not fixed): `proc_read` only ever
      surfaces bytes the child *wrote*; a child whose stdout is block-buffered
      by its own stdio (e.g. a Python script that never `flush()`es) will not
      stream until it flushes or exits. That is correct Unix tailer semantics,
      not a lume bug — callers must flush.
- [x] **`http_stream(url, {…})` / inbound SSE client — LANDED 2026-11-08
      as P17 (`f101133`).** Original 2026-11-04 assessment (kept as the
      reasoning record): `builtins_http.c`'s `http_get/post` collect the
      whole body before returning, so the executor cannot *receive* a
      response that streams (MCP `streamableHttp` SSE client rides on
      this). The estimate was that a new HTTP builtin would need either
      its own native-emitter registration — and therefore a fresh pass
      through the P14 emitter security decision — or an interpreter-only
      variant consistent with the no-async-runtime constraint, and that
      it was a separate project from the `proc_read` work above.
      **Landed:** `http_stream_open` / `http_stream_read` /
      `http_stream_close`, an interpreter-only SSE client with a
      generation-tagged slot table and an incremental line parser
      (`src/builtins_http.c`, +402 lines), reusing `url_parse`, the
      `host_blocked` SSRF gate, `open_conn` (proxy + TLS), `read_head`
      and `vm->no_net`. The emitter question was settled the same way as
      P14 — no `BUILTINS[]` registration, enforced by
      `tests/stream-native-gate.sh`. `http_stream_read` returns one
      parsed event per call; v1 does not auto-reconnect, handing back the
      last event id instead. See **P17** below. **Remaining:** the
      cross-platform verification named there — Linux `gcc:13-bookworm`
      (dash `/bin/sh`) and the Windows `LUME_HAS_HTTP=0` lane.
### 2026-11-08 — step 1 LANDED: the gate and the interpreter leg

**API deviation, deliberate.** The original spec above says `spawn()` returns
`{pid, stdout_fd, stderr_fd}` and that the return map "must agree
byte-identically on all three legs" of `native-consistency`. Those two
requirements cannot both hold: an OS pid and two pipe fds differ on every
run and in every process, so three independently executed binaries can
never print the same numbers. The shipped API returns
`{ok, handle, pid, err}` where `handle` is an **opaque, generation-tagged
id** (`generation * 32 + slot`) into a fixed 32-entry process table, and
`proc_read` / `proc_wait` / `proc_kill` all take that handle. A script never
holds a raw fd. Step 1 never reused slots, which capped a long-lived VM at
31 spawns — a sidecar executor would have died with "process table is
full" after 31 jobs. Step 2 reclaims a slot only after its child has been
waited for and bumps the generation, so a stale handle is rejected instead
of ever addressing a different child; `atexit` still kills + reaps
anything left behind. The deterministic id is also the only shape in which
the two native emitters could later agree byte-identically.

**Two documentation tensions found while implementing.** (1) The original
third item said to "hand-merge the native-emitter half into the host's
`lume/lang/`", but the host `PIN` / `sync-lang.py` rules classify every
`codegen*` / `llvm_*` file as `CORE_ONLY` — the host has no native backend
at all, so there is no emitter half to merge there. What the host needs is
the gate plus the registration chain. (2) The original allowlist name
`LUME_SPAWN_ROOT` described a *command list*, while every other `*_ROOT` in
this repo is a realpath boundary; the implementation uses
`LUME_SPAWN_ALLOW` for the list and reserves `LUME_SPAWN_ROOT` for the
realpath check that is still on the checklist above.

### 2026-11-08 — step 2 LANDED: no PATH, filtered env, reclaimable slots

`main.c` parses and validates `LUME_SPAWN_ROOT`; `builtins_spawn.c` gained
`resolve_exec()` (root lookup, `realpath` containment, `X_OK`, `execv` on
an absolute path) and `build_env()` (baseline + filtered explicit map,
`execve`). `lume.h` gained `VM.spawn_root`. The generation-tagged handle
and `slot_alloc()` reclamation above also landed here.

Verification (local, 2026-11-08): macOS clang `make -j4 all` and a clean
Ubuntu 24.04 / GCC 13 copy both build with **zero diagnostics** — the new
file uses `clock_gettime` / `poll` / `realpath` / `execve` / `environ`, so
the Linux leg is not optional. `make spawn-test` — five offline rounds
(locked / emptyallow / open / rooted / abspath) plus a bad-root startup
negative, **52 PASS assertions on both platforms**, covering the two gate
halves, fail-closed allowlist, argv type/length checks, stdout round-trip,
stdin `input`, stderr, `proc_wait` exit codes, `proc_kill` + reap (143),
unknown handles/streams, bare-name resolution inside roots, refusal of a
root-outside executable and a non-executable path, explicit absolute paths
with no root, `env` propagation + baseline filtering + `LD_PRELOAD` /
`PATH` / type refusals, 64 sequential spawns (slot reclamation) and a
recycled handle rejected by its generation tag. `make -j4 check` and the
full `make -j4 test` rc=0 including the existing `native-consistency`
three legs (no regression); host `make check-sync` rc=0 after the
transitional classification above.

One test-harness trap worth remembering: deriving the trusted directory
with `dirname $(command -v cat)` produced a WorkBuddy `brokered-bin` shim
directory on this machine, so `/echo` did not exist and three assertions
went red for a reason unrelated to the code. `SPAWN_ABS` is now the fixed
`/bin`, which realpath's into `/usr/bin` on usrmerge systems and stays
inside the `/bin:/usr/bin` roots on both platforms.

### 2026-11-08 — step 3 LANDED: emitter decision (a) + host boundary

No product C code changed in this step: the outcome is a **security decision
made enforceable**. `spawn` stays interpreter-only; a compiled lume binary
never gains a child-process surface. `tests/spawn-native-gate.sh` (wired
into `make check`, hence every CI lane) proves it three ways — the emitter
and `rt.c` files carry no spawn registration token, the text emitter
rejects `tests/spawn-native-denied.lume` with
"call to unknown function 'spawn'" (rc=1, no binary produced), and the
interpreter positive control (`tests/spawn-native-gate.lume`) still spawns
and waits when `LUME_SPAWN=1` + a one-command allowlist + two trusted
roots are supplied. A self-check plus two replayed negatives guard against
a false green.

Verification (local, 2026-11-08): `sh tests/spawn-native-gate.sh` rc=0 on
macOS/clang; `make -j4 check` rc=0 with the gate in the dependency graph
(also green under `-j4`, i.e. no race with `all`). Negative A: appending
`/* "spawn" */` to `src/rt.c` makes the gate fail with the exact line.
Negative B: replacing `SPAWN_TOKEN_RE` with a never-matching literal makes
the self-check fail. Both files were restored afterwards; `git status`
showed only the three new test files. Windows/mingw runs the static and
negative half and skips the POSIX positive control by `uname -s`.

Host side (lume): the transitional classification is gone —
`builtins_spawn.c` is a permanent `CORE_ONLY_NAMES` entry, the four spawn
names in `tests/builtin-parity.allow` are marked PERMANENT, and `TODO.md`
gained a P14 mirror section recording why the accepted `lang/PIN.lag`
deltas are deliberately not hand-merged. **Update 2026-11-09:** the
"Streaming remains the only open P14 engineering item below" note was
superseded by `649f2df` (2026-11-08), which landed streaming `proc_read`.
What remains is sidecar integration, not a missing core engineering item.

**Done when:** a resolve-lume sidecar whose logic is `.lume` (routes, SQLite,
tool defs, summaries) and whose only non-core surface is `spawn` + streaming,
serves the same `/api/jobs` contract the current Node sidecar does — and the
pure `lume-core` binary remains no-spawn by default. This is the path to
"replace the Node sidecar"; it is **not** "add a shell keyword".

Note for sizing (as filed 2026-11-04): `spawn` + gating is ~1 project (two
weeks), streaming is ~1 project; together they remove the last Node
dependency on the executor path. **Update 2026-11-09:** both landed on
2026-11-08 (`843194b`..`458feef` for spawn, `649f2df` for streaming
`proc_read`, `f101133` for P17's inbound SSE client). What still keeps the
Node shim in play is the sidecar integration in **Done when** above, not
an unimplemented builtin.

## P19 — 2026-11-09 fastapi-web re-review: PII at rest + evaluation erratum

Filed 2026-11-09 after a second look at
`personal/web-services/fastapi-web`, this time against the **11-09
compliance hardening** (field-level PII encryption, mandatory consent,
retention cleanup, fail-closed error bodies), not the 10-30 baseline
that P13 scoped. Two corrections to the verbal comparison given that
day, then the one genuinely new language gap. Cross-refs: agent-httpd
`TODO.md` P3, lume host `TODO.md` P13 addendum. **Do not re-file P13's
"Deliberately not filed" list** (no ORM / migrations / OpenAPI / Redis /
middleware) — those remain intentional trades for the zero-dependency
property.

### Erratum — the stack is not SQLite-only and does have password auth

The 11-09 verbal evaluation claimed "only SQLite", "no password hashing
/ JWT" and "no concurrency". All three were wrong for the lume stack as
a whole (they described `bridge_serve.c` or core's builtin table in
isolation, not the deployed shape):

- agent-httpd `src/agent/db_layer.c:355` is a real libmysqlclient
  prepared-statement backend with a cap-8 pool; `WITH_PG=1` adds libpq;
  the `ubuntu-db` CI leg smoke-runs both against real DSNs (agent-httpd
  `TODO.md` P2, "MySQL/PG backends ... invisible to CI", closed
  2026-11-04).
- `src/security/auth.c` + `src/security/bcrypt.c` provide htpasswd +
  bcrypt + session cookies; core P13 landed `crypt_verify` and
  `const_time_eq` on 2026-11-04. Auth is **session-cookie based, not
  JWT** — a different design, not a missing capability.
- `src/bridge_serve.c` is the single-threaded *standalone harness*
  (`tests/http_smoke.lume`, port 8891). Production front ends use
  agent-httpd's multi-worker pool. Keep the two separate in future
  comparisons.

- [x] Add a short capability matrix to `docs/` (or `README.md`) covering
      DB backends / auth / concurrency / builtins. Done-when: the next
      "can lume replace FastAPI" review answers those three from one
      lookup instead of re-deriving them from `interp.c`, and
      `bridge_serve` is explicitly labelled the standalone harness.
      **Done 2026-11-09**: `docs/CAPABILITIES.md` — stack-wide matrix
      (language / agent-httpd / host), opens with the
      "`bridge_serve` is a harness" warning, and closes with P13's
      "Deliberately not filed" list so the next review cannot re-file it.

### PII at rest — no symmetric encrypt/decrypt builtin (the real new gap)

11-09 fastapi-web added `app/crypto_pii.py`: booking `name`/`phone` are
Fernet-encrypted from a `SECRET_KEY`-derived key before insert and
decrypted at the response boundary, with legacy plaintext rows left
readable. Core has `sha256`, `hmac_sha256`, `base64_*`, `ed25519_*`
(sign/verify) and `crypt_verify` (one-way verify) — but **no
encrypt/decrypt pair**, so a DSL handler cannot round-trip a stored PII
field. ed25519 is a signature scheme and is not a substitute; an
HMAC is not reversible either.

- [x] Decide the policy **before** writing code and record the verdict
      here: (a) add an AEAD builtin pair keyed from an env secret, or
      (b) declare PII-at-rest out of scope for pure-lume services and
      make the data store / an external KMS own it. Option (b) keeps the
      zero-dependency property; option (a) needs P13's five coordinated
      edits (`typecheck.c`, `interp.c`, `builtins.c`,
      `builtins_internal.h` + arity contract), a `native-consistency`
      case, and a host `make sync-lang`. Do not ship an unverified
      home-grown cipher or a raw AES-CBC wrapper without a MAC.
      **Verdict 2026-11-09 — conditional (b), adopted from
      `docs/PII_AT_REST.md`.** Three clauses, also written into host
      `SECURITY.md` ("Encryption at rest and personal data"):
        1. Pure `lume-core` / `bridge_serve` services backed by the
           built-in SQLite **must not collect PII**. No field-level
           primitive exists and neither tree has transparent SQLite
           encryption; a copied `.db` is plaintext.
        2. PII-at-rest is the **storage layer's responsibility** and
           counts as covered only for agent-httpd + remote MySQL/PG with
           operator-enabled TDE **and** log / backup / replica hygiene
           (TDE protects data files only).
        3. If field-level protection is ever required, prefer (c)
           framework-layer encryption over (a) a new language builtin.
      (a) and (c) remain open as future options, not closed work; the
      two corrigenda below still apply to (a)'s cost estimate.

**Research 2026-11-09** → `docs/PII_AT_REST.md` (full evidence, cost model,
and option (c)). Verdict recorded in the box above; this section stays as
the evidence trail. Two corrigenda to the original wording:

- "Five coordinated edits" is an undercount. Tracing `crypt_verify` (the
  2026-11-04 crypt builtin) shows **10 source files / 11+ registration
  points**: `typecheck.c` (names + arity, 2), `interp.c`, `builtins.h`,
  `builtins_crypt.c`, `rt.c`, `codegen_scan.c`, `codegen_call.c` (declare
  + emit, 2 — the emit branch lands in one of `cgcall_d_*.inc`),
  `llvm_cg_scan.inc`, `llvm_cg_call_bi_*.inc` (same, by family). A host
  `make sync-lang` is necessary but **not sufficient**:
  `scripts/sync-lang.py:97-133` marks `interp.c` / `typecheck.c` /
  `builtins.h` / `builtins_internal.h` as HOST_PINNED, so the registration
  must be hand-merged into `lang/` and the drift accepted via `PIN.lag`.
- (b) is not uniformly free. MySQL/PG can use TDE, but the pure-lume path
  is SQLite and neither tree carries sqlcipher / SEE / `SQLITE_HAS_CODEC`
  (verified); only whole-volume encryption applies, and a copied `.db` is
  plaintext. (b) therefore covers **only** agent-httpd + a remote DB with
  an operator-side TDE + log-hygiene assertion. It leaves a policy vacuum
  in `SECURITY.md` (38 lines, no encryption-at-rest statement at all).

What makes (a) cheaper than it looks: `read_urandom()`
(`builtins_crypt.c:254`) already provides a fail-loud cross-platform
CSPRNG, `env()` masking (`builtins_fs.c:95-120`) already provides the
"key read in C, never exposed to the DSL" pattern, and vendored SHA-256 +
`base64_*` cover KDF and token packaging. If (a) is chosen, the research
doc recommends ChaCha20-Poly1305 (RFC 8439 vectors), a key-id in the token
(fixing `crypto_pii.py`'s rotation hole), and an HMAC blind index only if
SQL ever filters on a PII column (fastapi-web does not — `anti_spam.py:25`
de-duplicates in-process).

The research doc recommends **conditional (b) as the stated policy**, and
**(c) framework-layer field encryption** (`db_query_json` / `db_write_exec`
in agent-httpd, `db_layer.c:710`/`:749`, exposed as an MCP tool) ahead of
(a) if a pure-lume PII port is ever required. (c) keeps field granularity
without the 11-point builtin surface, but does not cover `bridge_serve`.

- [x] **Deferred by the 2026-11-09 verdict.** If (a) is ever selected:
      pin the backward-compat rule as a test — decrypting a legacy
      plaintext row returns that row unchanged, never a 500 and never
      an empty field (this is exactly the fastapi-web behaviour).

      **Dormant:** the verdict chose conditional (b), so this only wakes up if
      (a) is ever selected.
- [x] Retention cleanup needs a scheduler primitive `bridge_serve` does
      not have (single-threaded, no timer). Use agent-httpd's
      `session_prune_thread` (`src/core/framework.c:389`, created at
      `:627`) as the pattern, or external cron + a one-shot CLI. Do not
      add a background writer to the standalone serve loop. Cross-ref:
      agent-httpd `TODO.md` P3.

      **Closed 2026-12-13 by that cross-ref:** agent-httpd's P3 recorded on
      2026-12-07 that there is *no* generic retention hook and no implicit
      background writer — retention stays external cron plus a one-shot CLI,
      and `session_prune_thread` stays session-only. A ported service may opt
      into a named hook modelled on the pruner, with its own tests and a
      documented schedule, never on the request path. Nothing to add to
      `bridge_serve`.

### Known trap carried over from the 11-09 fastapi-web bug

A Chinese-language privacy notice placed in a response **header** made
Starlette raise `UnicodeEncodeError` *after* the row had been committed
— "data saved but 500". HTTP field values are byte strings. Human
readable notices belong in the response **body**; headers carry ASCII
machine-readable markers only. See agent-httpd P3 for the verbatim
`extra_headers` path.

## P20 — Filed 2026-12-05 from oscar-paypal-lume (Django Oscar store rewrite): gaps hit by a real payment app

Five items surfaced by the first business-facing lume app (PayPal Orders v2,
sessions, admin). All reproduced against installed lume 0.15.1. **Diagnosis
note**: oscar README originally blamed "int/float mixed arithmetic rejected" —
that is wrong; mixing widens fine (SPEC §1.4/§3.2, repro `int(c/100)*100` on
int literals passes). The real rejection is *string-typed operands in
arithmetic* (`typecheck_expr.c:549`, e.g. a `c: string` param or `"12" * 2`)
— correct fail-loud behavior. oscar README gotcha corrected same day.

- [x] **P20-1 money / fixed-decimal formatting builtin.** Evidence:
  `str(12.30)` → `"12.3"`, `str(12.0)` → `"12"` — no fixed-point float
  formatting, no printf-style builtin. Every money app hand-rolls string
  slicing (oscar `lib/paypal.lume:76 money2()`: sign, single-digit zero-pad,
  split point — re-implemented per app, edge cases easy to get wrong).
  Proposal: `fmt_cents(cents: int, decimals: int): string` (i64 in, string
  out, sign/zero-pad handled in C — no float in the money path) or a general
  `format_fixed(x: float, decimals: int): string`. Registration cost follows
  the rand_float pattern (11+ points, see P19 corrigenda: typecheck names +
  arity ×2, `interp.c`, `builtins.h`, the builtin TU, `rt.c`,
  `codegen_scan.c`/`codegen_call.c` declare+emit, `llvm_cg_scan.inc`/
  `llvm_cg_call.inc`; HOST_PINNED hand-merge into `lang/`). Test parity like
  div/mod P0-2 (interp + both native backends, negative/zero/edge cents).

  **Validated 2026-12-05 (minimal repro, user-approved pre-work)**:
  standalone C prototype `scratch/fmt_cents_proto.c` — 17/17 edge cases
  pass, compiles clean under `-std=c11 -Wall -Wextra -Werror`: 0 → `"0.00"`,
  5 → `"0.05"`, 50 → `"0.50"`, 1234 → `"12.34"`, 10^12 →
  `"10000000000.00"` (13 digits, no drift), `LLONG_MAX` →
  `"92233720368547758.07"`, `LLONG_MIN` → `"-92233720368547758.08"`
  (negation done in unsigned domain — the classic `-(INT64_MIN)` UB trap),
  `-5` → `"-0.05"`, decimals 0/1/3/6, `decimals=7` / `decimals=-1`
  rejected. Cross-checked against the app that motivated the item:
  oscar-paypal-lume's real `money2()` (`lib/paypal.lume:76`) produces
  byte-identical output on all 8 overlapping cases — the prototype is a
  strict superset of the hand-rolled semantics. Counter-evidence for the
  float path: `printf("%.2f", LLONG_MAX / 100.0)` prints
  `"92233720368547760.00"` — a 2-cent drift on one large order. Measured
  registration surface (rand_float reference, grep-verified): 8 touch
  points — `builtins_math_basic.inc` (impl + `b_` wrapper),
  `builtins.h` (decl), `interp.c` (dispatch map), `typecheck.c`
  (names list + arity table), `codegen_call.c` (native table),
  `llvm_codegen_internal.h` (LLVM table), `rt.c` (C impl). `fmt_cents`
  returns a string (simpler than rand_float's int-flavour/double-return
  row). Next step on approval: full landing through the 8-point checklist
  + HOST_PINNED hand-merge into `lang/`.
- [x] **P20-2 SQLite create flag.** Evidence: `sql_write` opens without
  `SQLITE_OPEN_CREATE`; a fresh app must shell out to pre-create the file
  (`sqlite3 .data/app.db "SELECT 1;"` in oscar `make init`, Makefile:12).
  Proposal: explicit create option (optional param or a dedicated builtin),
  keeping the fail-loud default — no silent empty DB on a misconfigured path,
  but creation expressible in-language instead of depending on the sqlite3
  CLI being installed.

  **2026-12-07 close (docs + idiom, no new builtin).** `sql_tx_begin(path)`
  already opens `READWRITE|CREATE` (`builtins_sql.c:409`) and is wired into
  all three backends, so creation is already expressible in-language. Adding
  a 4th `sql_write` arg would break the fixed `lume_bi_sql_write(i8*,i8*,i8*)`
  native signature; a new builtin would cost 12+ registration points ×2 trees.
  Both conflict with the "no core builtin by reflex" discipline (host TODO
  TSDB item). Closed by documenting the idiom in `docs/SPEC.md` §6.10 sidebar
  ("SQLite 建库"): `let boot = sql_tx_begin(db); sql_tx_commit(boot);`
  then normal `sql_write`. `tests/sqlite.lume` now creates its fixture that
  way (wrapped in `try` so stub builds still SKIP) and asserts the handle.
  Fail-loud default unchanged: empty path still errors, no silent empty DB.
- [x] **P20-3 `--check` lint: missing trailing `run()`.** Evidence: a script
  that defines route/serve entrypoints but never calls `run()` exits rc=0
  with no output; the service never starts and `--check` gives no signal.
  Proposal: `--check` **warning** (not error — library-style files import
  fine) when entrypoints are defined but top-level `run()` is absent.

  **2026-12-07 landed.** `src/main.c` 新增 `check_missing_run()`,在 `do_check`
  分支对入口模块 AST 顶层做静态扫描(检查模式在 `loader_run` 里 exec 前就返回,
  `vm.run_called`/`route_count` 恒为 0,只能用静态信号):声明了 `N_ROUTE`/
  `N_SERVER`/`N_TOOL`/`N_VERBS` 却无顶层 `run()` 调用 → stderr warning,rc 仍 0。
  只扫入口模块顶层、不下钻函数体(库文件与 helper 中的 run() 不触发)。
  `tests/check-run-gate.sh` 覆盖 5 个场景(route-only/server-only/helper-run
  告警;route+run/纯计算静默),接入 `make check` 的 `check-run-gate` 目标;
  `docs/LUME.md` 命令行开关段同步说明。
- [x] **P20-4 `try()` × `http_*` error-channel semantics.** Evidence (oscar
  README gotcha #2): network failures land in the result map's `err` field
  (`status=0`); wrapping the call in `try()` moves the response into `.ok`
  and outer code then reads default `status`/`body` — once misreported
  "PayPal OAuth failed HTTP 0" while the sandbox was actually reachable.
  Proposal: at minimum a SPEC section documenting the interaction; evaluate
  whether `try()` should pass result-shaped maps through unchanged
  (research item; docs-only is an acceptable close).

  **2026-12-07 docs-only close.** `docs/SPEC.md` §6.3 新增「`try()` 与
  result-shaped 返回值（P20-4）」小节，给出双包装复现、正确写法与静态类型边界；
  §6.10 加失败通道交叉引用；`docs/LUME.md` HTTP 要点同步。实测（解释器 + IR 文本
  后端一致）：`try(() => {ok:true,status:200,...})` →
  `{"ok":{"ok":true,"status":200,...},"err":null}`，外层 `get(w,"status",-1)`
  得 `-1`；`--no-net` 下 `try(() => http_get(...))` 才接住 VM error
  （`{"ok":null,"err":"http_get(): network access is disabled ..."}`）。

  **透传研究结论：不做隐式透传。** ① `try()` 的合约是「VM error → `{ok,err}`」，
  按返回值形状分支会让同一函数成功时有时包、有时不包；内建函数返回类型在
  `typecheck.c:1007` 统一为 `any`，调用方拿不到静态信号。② "result-shaped" 没有
  可靠边界：`http_*` 是 `{ok,status,body,err}`，`try()` 自身与语言 `Result` 是
  `{ok,err}`，按键存在性判定会卷入用户 Result / 普通 map，且 `try(try(f))`
  语义难定义。③ 落地要同时改解释器 `native_try`（`builtins.c:394`）与两条后端
  内联发射（`src/cgcall_d_collections.inc`、`src/llvm_cg_call_bi_collections.inc`
  的 `try` 分支），再同步宿主树
  `lang/`，收益只是省一次 `get(t,"ok",{})`。若日后仍要便利，走显式
  `try_result(fn)` / 解包 helper，或加 `--check` lint 警告，不改 `try()` 语义。
- [x] **P20-5 progressive map construction** — 2026-12-07 landed. Anonymous
  structs (runtime maps) may gain fields with `m.newfield = v`: the checker
  grows the map's static shape in place (both the expression-position and
  statement-position N_ASSIGN_MEMBER paths), so later reads type-check;
  interpreter already did map_set, and both native emitters now lower the
  new-member case onto the same `lume_map_put_*` as `put()`. Named structs
  keep the strict `type has no field` typo rule and existing fields keep
  their declared type. Coverage: `tests/native-consistency.lume/.expected`
  (all three emitters) + host `tests/progressive-map-gate.sh`. Documented
  in `docs/SPEC.md` §3.6. Original evidence: `m.newfield = x` after a map
  literal used to error; request-body building (PayPal purchase_unit)
  wants step-by-step construction.

## 已归档（全文见 `docs/TODO-archive.md`）

## P1 — Parser fuzzing

关闭 5 项、无遗留 → 全文与验证记录见 `docs/TODO-archive.md` 同名标题。

## P2 — Arena allocator for the AST

关闭 6 项、无遗留 → 全文与验证记录见 `docs/TODO-archive.md` 同名标题。

## P3 — Native-backend test leg on Windows CI

关闭 3 项、无遗留 → 全文与验证记录见 `docs/TODO-archive.md` 同名标题。

## P4 — Later / larger

关闭 24 项、无遗留 → 全文与验证记录见 `docs/TODO-archive.md` 同名标题。

## P5 — Found 2026-10-17

关闭 2 项、无遗留 → 全文与验证记录见 `docs/TODO-archive.md` 同名标题。

## P6 — Cross-statement transactions

关闭 4 项、无遗留 → 全文与验证记录见 `docs/TODO-archive.md` 同名标题。

## P7 — LLVM closure capture

关闭 4 项、无遗留 → 全文与验证记录见 `docs/TODO-archive.md` 同名标题。

## P8 — Fuzz follow-ups

关闭 4 项、无遗留 → 全文与验证记录见 `docs/TODO-archive.md` 同名标题。

## P9 — for-in over an inline temp value: heap corruption under agent-httpd

关闭 5 项、无遗留 → 全文与验证记录见 `docs/TODO-archive.md` 同名标题。

## P10 — Native compile of large scripts: intermittent SIGSEGV, plain build only

无勾选项，根因已定位并修复 → 全文见 `docs/TODO-archive.md` 同名标题。

## P11 — 2026-10-22 memory-safety audit

关闭 3 项、无遗留 → 全文与验证记录见 `docs/TODO-archive.md` 同名标题。

## P12 — Native backends SIGSEGV on key access to a map function parameter

关闭 12 项、无遗留 → 全文与验证记录见 `docs/TODO-archive.md` 同名标题。

## P15 — `builtins_http.c`: `phost` use-after-scope fixed

无勾选项，根因已定位并修复 → 全文见 `docs/TODO-archive.md` 同名标题。

## P16 — lume 0.12 compatibility of `lib/` + conditional static responses

关闭 8 项、无遗留 → 全文与验证记录见 `docs/TODO-archive.md` 同名标题。

## P17 — interpreter-only inbound SSE client `http_stream_*`

关闭 3 项、无遗留 → 全文与验证记录见 `docs/TODO-archive.md` 同名标题。

## P18 — server-side SSE push `sse_open`/`sse_send`/`sse_close`

无勾选项，根因已定位并修复 → 全文见 `docs/TODO-archive.md` 同名标题。
