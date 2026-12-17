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

> **状态（2026-12-17）：A 已实现（interpreter 侧，`--peer` opt-IN + 共享 HMAC）**。
> 步骤 1-4 完成；步骤 5（文档）完成。**C（`delegate_*` handoff）未开始**，为
> 下一步。B（进程内 message bus）待定。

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
- 已见 nonce 表（防重放加强）标注为**待拍板**（需持久化，与纯函数定位冲突）。

## 7. 待拍板 / 风险

1. **B（进程内 message bus）是否纳入**：跨节点仍走 HTTP，进程内 bus 价值有限。
2. **已见 nonce 表**：时间窗级 → 更强防重放，需服务端持久化（成本 vs 收益）。
3. **与 `lib/peer.lume` 的兼容**：下沉后保留库作 shim（已有部署依赖它）。
4. **scope 是否扩展**：目前 GET/POST；`delegate_*` 需新 scope 前缀（如
   `"DELEGATE "+task_id`），避免挪用。
5. **执行器边界**：handoff 的 `delegate_*` 需定义「宿主侧执行器」契约（在
   lume-core 内 vs 外），是 C 项的最大不确定点。

## 8. 结论

- 现状：peer 协议**已跑通**（`lib/peer.lume` + lume-a2a），但它是**库**，不是语言级。
- 目标：把「节点互信互调（message bus）+ 任务委派观察（handoff）」下沉为
  **C builtins**（`peer_*` / `delegate_*`），形成语言级护城河。
- **进展（2026-12-17）**：A（`peer_*` message bus）**已实现**（interpreter
  侧，`--peer` opt-IN + 共享 HMAC，`tests/peer-e2e.sh` 双节点往返验证）。
  C（`delegate_*` handoff）未开始，为下一步。B（进程内 bus）待定。D 不采纳。
- **边界**：peer_* 是 **interpreter-only**（同 spawn 先例，P14 decision (a)）——
  两个原生后端编译期干净拒绝（`call to unknown function`），`rt.c` 无 peer
  token。这是刻意的 fail-closed 默认（编译产物无 VM 策略可查）。
- 下一具体步骤：**C（handoff）**——`delegate_submit` / `delegate_observe` /
  `delegate_status` 落 C，最大不确定点是「宿主侧执行器」边界契约（§7.5）。
