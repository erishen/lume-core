# Lan Agent 下沉 lume-core：message bus / handoff 语言级能力（设计梳理）

> 状态：**范围梳理 / 设计草案**（2026-12-17）。对应工作区 TODO「Lume · Lan Agent
> 下沉 lume-core」。目标是把 lume-a2a 的「演示」变成 lume-core 的**语言级能力**
> （护城河），不是新起一个演示仓库。

## 1. 现状（实测，非推断）

### 1.1 lume-a2a 演示已跑通什么

lume-a2a 用 **lume（server）+ lume-core（语言 + `lib/peer.lume`）+ React**，
直连 7 个真实 lume 节点（crm / scanner / tsm-hub / cicdkit / lan / talentlens /
resolve-lume），25 个 agent 工具。两条主流程：

| 流程 | 载体 | 说明 |
|------|------|------|
| **A2A message/send** | `POST /a2a` JSON-RPC（`message/send` / `tasks/get` / `tasks/cancel`） | 节点间点对点互调，HMAC 签名 |
| **task.delegate** | `resolve-lume` 的 executor（`exec.submit`/`exec.status`） | 把任务委派给宿主侧执行器，懒推进 `observe_delegate` |

### 1.2 lume-core 已有的协议层（`lib/peer.lume`，328 行）

`lib/peer.lume` 把 `http_*`（出站）+ `server{}`（入站）+ `hmac_sha256`（签名）
组合成一套可直接用的 peer 协议：

- `sign` / `verify` / `const_eq`：HMAC 签名 + 常量时间比较，`scope` 绑动作防挪用
- `signed_url` / `get_peer` / `post_peer`：出站调用（必须 `allow_private: true`）
- `verify_get` / `verify_post`：入站校验（±120s 时间窗 + 签名）
- `node_info` / `new_nonce` / `new_task_id` / `new_message_id`：辅助
- `key_mode` / `config_warnings`：把「PEER_SHARED vs PEER_ROOT/PEER_PRIVKEY」实际
  生效的一套暴露出来（防「配了不生效、现象像密钥配错」）

**安全边界（已在文件头固化）**：明文传输（lume `http_*` 不支持自定义 CA），签名
保证不可伪造/篡改/重放但**不加密**；未配 `PEER_SHARED` 整面 fail-closed；防重放是
时间窗级（更强需服务端维护已见 nonce 表，本模块不提供）。

### 1.3 lume-core 语言级能力现状（builtins）

已有 `http_*`（出站）、`server{}`（入站）、`sse_open`/`sse_send`/`sse_close`
（P18，服务端推送）、`http_stream_*`（P17，入站 SSE 客户端）、`spawn`/`proc_read`/
`proc_wait`/`proc_kill`（P14，门禁子进程）、`hmac_sha256`。**但没有**：
- 原生的 **message bus** 原语（pub/sub 或跨节点消息路由，非 .lume 库）
- 原生的 **handoff** 原语（委派 + 观察进度，非 HTTP 轮询/SSE 拼装）

## 2. 差距：库 vs 语言级

| 维度 | `lib/peer.lume`（现状） | 语言级 builtins（目标） |
|------|----------------------|----------------------|
| 载体 | .lume 库，import 才可用 | C builtins，`LUME_BUILTIN_NAMES`/`LUME_BUILTIN_SIG` 注册即语言内建 |
| 性能 | 每次调用经解释器函数层 | 原生调用，省一层 |
| 安全默认 | 靠文件头注释提醒（明文/不加密） | 可把签名/校验做成默认强制 |
| 可发现性 | 需读库 | `help()`/类型检查可见 |
| 复用 | 各项目自己 import | 全语言统一 |

「下沉」= 把 1.2 的协议 + 1.1 的两条流程，从「库 + 演示」变成**语言内建**，使
任何 lume 程序直接表达「节点互信互调 + 任务委派观察」，不必各自 import 库再拼。

## 3. 目标能力定义（语义）

### 3.1 message bus（跨节点消息路由）

两个 lume 节点互信互调（现有 peer.lume 已覆盖的语义），提升为语言内建：

- `peer_send(host, path, body) -> map`：出站签名调用（内部强制 `allow_private`，
  自动 HMAC 签名，无需调用方拼 query）
- `peer_verify(req, method, scope) -> bool`：入站校验（时间窗 + 签名 + scope）
- `peer_node() -> map`：本节点信息（node name / key mode / warnings）

**可选增强**（待拍板，涉及持久化）：已见 nonce 表（时间窗级 → 防重放更强）。

### 3.2 handoff（任务委派 + 观察）

委派任务给宿主侧执行器并懒推进（resolve-lume executor 的语义），提升为内建：

- `delegate_submit(task, payload, executor) -> task_id`：提交委派任务
- `delegate_observe(task_id) -> state`：懒推进，返回最新状态（含 job_id 若带）
- `delegate_status(task_id) -> map`：只读查状态

**语义要点**：委派任务带 `payload.executor`；`observe_delegate` 只对带 executor 的
委派任务推进，其他原样返回（与 lume-a2a 的 `observe_delegate` 一致）。

## 4. 方案选项 + 推荐

| 选项 | 内容 | 代价 | 收益 |
|------|------|------|------|
| **A** 原生 peer builtins | 把 peer.lume 协议落 C（`peer_*`） | 中-大（C + 类型检查 + 测试） | 高（协议固化 + 默认强制签名） |
| **B** 原生 message bus（进程内） | 新增进程内 pub/sub 原语 | 中 | 中（跨节点仍靠 HTTP，价值有限） |
| **C** 原生 handoff builtins | `delegate_submit`/`delegate_observe`/`delegate_status` 落 C | 中（需处理执行器边界） | 高（委派观察是 resolve-lume 主流程） |
| **D** 保持库 + 强化文档 | 不动 peer.lume，只补设计文档 | 低 | 低（不形成语言级护城河） |

**推荐**：先做 **A + C**（A 固化协议为语言内建，C 补委派观察），B 视跨节点
需求再定。**A 先行**（peer 协议是 C 与 C 的前提，且改动最小、安全收益最高）。

## 5. 实现路径（A 先行，最小可行）

> **状态（2026-12-17）：A（`peer_*`）与 C（`delegate_*`）均已实现（interpreter
> 侧，opt-IN 门禁）。** A 步骤 1-5 完成；C 契约设计（§9）+ 实施（§10）完成。
> B（进程内 message bus）待定。D 不采纳。

1. **`src/builtins_peer.c`**（已完成）：新增 `peer_send` / `peer_verify` /
   `peer_node` / `peer_nonce` 四个内建（`LUME_HAS_PEER` 门禁 = `LUME_HAS_HTTP`）。
   实现从 `lib/peer.lume` 移植签名/校验逻辑，直接调 `compat/sha256` 的
   `hmac_sha256`，出站复用 `native_http_get`/`native_http_post`（强制
   `allow_private`）。
2. **注册**（已完成）：`typecheck.c` 的 `LUME_BUILTIN_NAMES` /
   `LUME_BUILTIN_SIG` 加四签名；`interp.c` 的 dispatch 加 `b_peer_*`。
3. **门禁语义**（已完成）：`--peer` / `LUME_PEER=1` opt-IN（同 `--spawn`
   先例），未开则 `peer_*` 返回 `{ok:false, err}`（fail-closed），不开 socket。
   未配 `PEER_SHARED` 整面 fail-closed；配了 identity 凭据（`PEER_ROOT` /
   `PEER_PRIVKEY` / `PEER_PUBKEYS`）**诚实拒绝**（本 cut 只支持共享 HMAC，
   不静默回退）。
4. **测试**（已完成）：`tests/peer.lume`（单测）+ `tests/peer-gate.lume`
   （门禁 fail-closed）+ `tests/peer-e2e.sh`（真实双进程往返 GET+POST）+
   `tests/peer-native-gate.sh`（native 后端干净拒绝，interpreter-only，同
   spawn 先例）。已接入 `make test`（`peer-test`）与 `make check`
   （`peer-native-gate`）。
5. **文档**（已完成）：`docs/NATIVE.md` / `CAPABILITIES.md` 加 peer 内建条目；
   `lib/peer.lume` 标注「协议已下沉，此库保留兼容 shim」。

## 6. 安全考量（必须固化）

- 明文传输不改：lume `http_*` 不支持自定义 CA，内网自签走不通；**不要经此通道
  传密码/密钥/证件号**（沿用 peer.lume 边界）。
- `peer_*` 门禁 opt-IN + fail-closed（同 spawn 先例），错误不回显被拒命令。
- 签名 scope 绑动作（GET `"GET "+path_only`，POST `"POST "+path_only+"\n"+body`）。
- **已见 nonce 表（§7.2，2026-12-17 落地）**：opt-IN `PEER_NONCE_DIR`；同一
  nonce 在 `2*PEER_SKEW_SECS+60s` 内重用 → 拒。表开启后 nonce 非 hex / 写表
  失败 → fail-closed 拒（不静默降级回仅时间窗）。`peer_nonce` 已改为**每次
  调用唯一**（counter+pid），否则同一秒内合法重发会被误判重放——签名串格式
  不变，nonce 只是值，不影响互通。

## 7. 待拍板 / 风险

1. **B（进程内 message bus）是否纳入**：跨节点仍走 HTTP，进程内 bus 价值有限。
2. **已见 nonce 表**：~~时间窗级 → 更强防重放~~ **已实现**（2026-12-17）：opt-IN
   `PEER_NONCE_DIR`，窗内同 nonce 重用拒；表开启后非 hex/写表失败 fail-closed。
3. **与 `lib/peer.lume` 的兼容**：下沉后保留库作 shim（已有部署依赖它）。
4. **scope 是否扩展**：目前 GET/POST；`delegate_*` 需新 scope 前缀（如
   `"DELEGATE "+task_id`），避免挪用。
5. **执行器边界**：handoff 的 `delegate_*` 需定义「宿主侧执行器」契约（在
   lume-core 内 vs 外），是 C 项的最大不确定点。**已落地**（§9/§10：外部 HTTP
   executor）。

## 8. 结论

- 现状：peer 协议**已跑通**（`lib/peer.lume` + lume-a2a），但它是**库**，不是语言级。
- 目标：把「节点互信互调（message bus）+ 任务委派观察（handoff）」下沉为
  **C builtins**（`peer_*` / `delegate_*`），形成语言级护城河。
- **进展（2026-12-17）**：A（`peer_*` message bus）**已实现**（interpreter
  侧，`--peer` opt-IN + 共享 HMAC，`tests/peer-e2e.sh` 双节点往返验证）。
  C（`delegate_*` handoff）**也已实现**（`--delegate` opt-IN + 外部 HTTP
  executor 契约，`tests/delegate-e2e.sh` 假 executor 往返验证）。
  **已见 nonce 表**（§7.2）也已实现（opt-IN `PEER_NONCE_DIR`，窗内同 nonce
  重用拒）。
  **§9.5 三项**（JSON 记录 / `DELEGATE_TOKEN` / `DELEGATE_KEY`）也已落地
  （2026-12-18）——**A+C+§7+§9.5 全闭环**。
  **B（进程内 bus）定案：不采纳**（2026-12-18 拍板——按 §4「视跨节点需求再定」,
  跨节点已被 `peer_*`（HTTP）覆盖, 无新需求驱动; 单线程 VM 下进程内 pub/sub 是
  同步 event-emitter, `.lume` 库即可实现, C builtin 值不回成本）。D 不采纳。
- **边界**：peer_* 与 delegate_* 均 **interpreter-only**（同 spawn 先例，
  P14 decision (a)）——两个原生后端编译期干净拒绝（`call to unknown
  function`），`rt.c` 无 token。这是刻意的 fail-closed 默认（编译产物无 VM
  策略可查）。
- **状态：主线下沉完成**（A+C+§7.2+§9.5 全落地并推平, `2726482`→`e0c374b`）。
  B 不采纳。D 不采纳。

## 9. C（handoff）契约设计——落地 §7.5 的最大不确定点

> 状态：**设计提议**（2026-12-17）。把 lume-a2a 的 `task.delegate` +
> `observe_delegate` 语义（node.lume:304-321, 514-516, 608-609）做成语言级
> `delegate_*`。执行器边界按「**外部 HTTP executor**」定（lume-lan 已注明
> 「lume 无 spawn/exec, http_* 同步阻塞, 异步执行不在这里」——执行器必须是
> 宿主侧常驻服务, 如 resolve-lume）。

### 9.1 目标内建（语义）

| 内建 | 签名 | 语义 |
|------|------|------|
| `delegate_submit` | `(executor, task, payload) -> task_id` | 把任务交给 executor 异步执行, 返回本地 task_id（A2A `payload.job` 回填） |
| `delegate_observe` | `(task_id) -> state` | **懒推进**: 查 executor 的 job 态, 能落终态就落, 否则原样返回（executor 不可达 → working 原样, 不抛） |
| `delegate_status` | `(task_id) -> map` | 只读查本地任务记录（不查 executor） |

### 9.2 执行器契约（外部 HTTP executor）

delegate_* 把 executor 当作一个 HTTP 服务, 契约用 env 注入（不进代码）:

| env | 含义 |
|-----|------|
| `DELEGATE_EXECUTOR_URL` | executor 根 URL（如 `http://127.0.0.1:3000`） |
| `DELEGATE_EXECUTOR_SUBMIT` | 提交路径（默认 `/exec/submit`） |
| `DELEGATE_EXECUTOR_STATUS` | 状态路径（默认 `/exec/status`） |
| `DELEGATE_TASK_DIR` | 任务记录目录（默认 `.delegate/`） |
| `DELEGATE_TOKEN` | 可选共享令牌（opt-IN）: submit/observe 的 URL 都带 `token=<值>` query 参数（URL 编码）。走 query 而非 header——lume server 的 `req` 不暴露自定义头, executor 若也是 lume 只能读 `query_params`（同 peer 签名先例）。仅「附上」token, 鉴权须由 executor 侧主动校验才成立 |
| `DELEGATE_KEY` | 可选记录静态加密密钥（opt-IN）: 设置后任务记录 ChaCha20-Poly1305 加密落盘（`key = sha256(DELEGATE_KEY)`, 每记录 CSPRNG nonce, AAD=task_id 防密文搬家）。未设 = 明文（向后兼容旧记录） |

**协议**（JSON, POST 提交 / GET 查询）:
- 提交: `POST {submit} {executor, task, payload}` → `{job_id, ok}`
- 状态: `GET {status}?job_id={id}` → `{state, result?, error?}`
  - `state`: `working` | `completed` | `failed` | `canceled`（A2A TaskState 值域）

**懒推进语义**（与 lume-a2a observe_delegate 一致）:
- 只有带 `payload.executor` 的记录被推进; 无 executor 的原样返回（不查）。
- `delegate_observe` 读到终态时把任务记录写终态并返回; executor 不可达时
  原样返回 `working`, **不抛、不删记录**（下次再试）。
- 任务记录持久化在 `DELEGATE_TASK_DIR`（JSON 文件, 每 task_id 一个）——
  跨重启可恢复, 与 A2A 任务文件同构。

### 9.3 与 A2A 的映射

- `delegate_submit(executor, task, payload)` ≡ A2A `task.delegate` 的本地侧
  （写记录 + 返回 task_id, 不阻塞）。
- `delegate_observe(task_id)` ≡ A2A `observe_delegate`（懒推进, executor 查询）。
- 落地时 `payload` 应含 `executor`（哪个执行器）+ `job`（executor 返回的
  job_id）——与 lume-a2a node.lume:457 的「task.delegate 带 job」一致。

### 9.4 安全

- `delegate_*` 同 `--peer` opt-IN（`--delegate` / `LUME_DELEGATE=1`）, fail-closed。
- executor URL 走 `http_*` 出站（默认拒私网——**delegate 需 `allow_private`**,
  与 peer_send 同理, 内网 executor 是常态）。
- 任务记录含任务文本/结果——**默认明文落盘**; **`DELEGATE_KEY` 设置后改为
  ChaCha20-Poly1305 加密**（RFC 8439, `src/compat/chacha20poly1305/`, 与
  `docs/PII_AT_REST.md` §3.3 推荐一致: 纯 C、无 AES-NI/CLMUL、官方向量钉死;
  每记录随机 nonce, AAD=task_id 防密文搬家）。无 key 读加密记录 / 坏密文 /
  错 key → fail-closed 拒（不静默当明文）; 明文旧记录 + key 设置仍可读。
- **记录文件 0600（属主只读）**（2026-12-18）: 任务记录可能含 PII, 落盘
  权限收紧为仅属主可读（同 `builtins_fs.c` 会话/临时文件先例）——多用户
  共享主机上防止其他本地用户读任务负载; 任务目录默认 `.delegate/`（CWD
  相对, 由调用方/部署控制）。
- executor 不可达时静默保留 working（幂等观察）, 不抛——重试幂等由调用方
  控制。
- `DELEGATE_TOKEN`（opt-IN, 2026-12-17 落地）: submit/observe 的 query 附
  `token=<值>`。**默认无鉴权**（内网, 同 peer 明文字段边界）——设置后 executor
  侧须校验该 token 才构成鉴权, 否则只是「附带一个参数」。

### 9.5 待拍板（实施前）

1. **任务记录格式**：JSON 文件 vs SQLite（`sql_*` 已有; JSON 更简单, SQLite 更
   强一致——默认 JSON, 视需要升级）。**记录静态加密已落地**（2026-12-18）:
   `DELEGATE_KEY` opt-IN, ChaCha20-Poly1305 加密落盘（见 §9.4）。
2. **executor 鉴权**：无鉴权 vs `DELEGATE_TOKEN` 头 vs peer HMAC——~~默认无鉴权
   （内网）+ 文档警告~~ **已落地**（2026-12-17）: `DELEGATE_TOKEN` opt-IN,
   submit/observe 的 query 附 `token=<值>`（lume 读不了自定义头, 同 peer 签名
   先例; executor 侧须校验才构成鉴权）。
3. **`delegate_status` 是否需要**：只读查本地, 与 `observe` 的差别是**不查
   executor**; 若调用方只需 `observe` 则可省。

## 10. C 实施记录（§9 契约落地）

> 状态：**已实现**（2026-12-17, `src/builtins_delegate.c`, interpreter 侧,
> `--delegate` opt-IN）。§9.5 待拍板三项的落地选择：
> 1. 记录格式 = **JSON 文件**（每 task_id 一个, 与 A2A 任务文件同构; SQLite
>    升级留作后续）。**记录静态加密 = `DELEGATE_KEY`（opt-IN, ChaCha20-Poly1305）**
>    （2026-12-18 落地; 未设=明文, 向后兼容）。
> 2. executor 鉴权 = **`DELEGATE_TOKEN`（opt-IN, query 附 token）**（2026-12-17
>    落地; 未设=无鉴权, 内网, 文档警告; executor 侧须校验才构成鉴权）。
> 3. `delegate_status` = **保留**（只读本地, 不查 executor——调用方常用它
>    区分「要不要查」）。

1. **`src/builtins_delegate.c`**（已完成）：`delegate_submit` / `delegate_observe`
   / `delegate_status` 三个内建（`LUME_HAS_DELEGATE` 门禁 = `LUME_HAS_HTTP`）。
   记录读写用 `value_to_json` + `json_parse`（JSON 文件, 每 task_id 一个）;
   出站复用 `native_http_post`/`native_http_get`（强制 `allow_private`）。
2. **注册**（已完成）：`typecheck.c` 的 `LUME_BUILTIN_NAMES` / `LUME_BUILTIN_SIG`
   加三签名（submit 3,3 / observe 1,1 / status 1,1）; `interp.c` 的 dispatch 加
   `b_delegate_*`。
3. **门禁语义**（已完成）：`--delegate` / `LUME_DELEGATE=1` opt-IN（同 `--peer`
   先例）, 未开则 `delegate_*` 返回 `{ok:false, err}`（fail-closed）, 不写文件
   不开 socket。`DELEGATE_EXECUTOR_URL` 未设且 executor 参数非 http(s) URL →
   fail-closed。task_id 是生成的 hex（文件名用, 无路径穿越）, observe/status
   的 task_id 参数强制 hex-only。
4. **懒推进**（已完成, 与 lume-a2a observe_delegate 一致）：只推 working 且带
   job 的记录; executor 不可达 → working 原样返回（不抛、不删, 下次再试）;
   读到终态写回记录并返回。submit 若 executor 不可达/拒绝, 记录落 failed
   （observe/status 可见, 不静默吞）。
5. **测试**（已完成）：`tests/delegate.lume`（单测: 缺配置/坏 id/缺记录）+
   `tests/delegate-gate.lume`（门禁 fail-closed）+ `tests/delegate-e2e.sh`
   （真实 executor 往返 submit→status→observe→completed 回填 result）+
   `tests/delegate-native-gate.sh`（native 后端干净拒绝, interpreter-only, 同
   peer/spawn 先例）+ `unavailable-builtins-gate.sh` 加 delegate 断言。已接入
   `make test`（`delegate-test`）与 `make check`（`delegate-native-gate`）。
