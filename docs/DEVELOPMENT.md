# Lume 开发文档（本树：脱离宿主的独立语言树）

Lume 是一门内嵌的可强类型脚本 DSL，宿主语言为 C11，只依赖 libc（外加构建期
探测、`llvm-config` 存在时**可选**链 libLLVM）。本树**没有 HTTP 服务器、没有
agent 运行时、没有前端、没有 Docker、没有 git submodule**。

> 同一份语言还有个宿主树 `lume`：它把 Lume 嵌进 agent-httpd
> （服务器 / agent 工具 / React 前端 / 容器镜像），动词一律**加服务器**，例如
> `route` 注册的是远端路由、`run()` 真的伺服、`make invest` 起 UI。
> 本树是同一份源码的**不带历史的切分**：语言本体从那边搬过来，agent-httpd
> 的依赖整块换成 fork-local 替身。改语言**先改本树**。

```
lexer -> parser(AST) -> type checker(compile-time)
                          |
                          +-> tree-walk interpreter (解释执行 .lume)
                          +-> codegen* -> IR -> (clang | libLLVM) -> 原生二进制
```

---

## 目录结构

```
lume-core/
├── src/
│   ├── lume.h               # 全部公共头：tokens、Type、Node、Value/Obj/GC、VM、桥接原型
│   ├── sbuf.h               # fork-local 可增长字符串缓冲（替宿主 minijson 的 sbuf 半边）
│   ├── token.c              # 枚举 -> 名字表（错误信息用）
│   ├── lexer.c              # 源码 -> Token 数组
│   ├── parser.c             # Token -> AST（递归下降），含类型标注/`type` 声明/`?`
│   ├── parser_stmt.c / parser_expr.c
│   ├── typecheck.c + typecheck_{expr,stmt}.c   # 静态类型检查 + Type 对象/构造器
│   ├── value.c              # Value/Obj、GC（mark-sweep）、map/env/string、json 编解码
│   ├── interp.c             # 树遍历解释器（value stack + jmp_buf 返回展开）+ 内建函数；正文拆在 interp_*.inc，本文件只剩 TOC + 前向声明 + 八条 #include
│   ├── interp_{a_vm,b_calls,c_eval,d_expr,e_stmt,f_stmtcases,g_seed,h_entry}.inc # interp.c 的正文按原分节横幅切出（单 TU；挂钩见 Makefile 的 INTERP_INCS）
│   ├── bridge_stub.c        # 桥接替身：route/tool 登记进 VM 表；run() 打印并 exit(2)
│   ├── bridge_serve.c + bridge_serve_*.inc  # 独立二进制的进程内 HTTP 服务端（socket/JSON/req/响应/SSE/静态文件/入口）；正文拆在七段，本文件只剩横幅注释 + 平台头 + 七条 #include（挂钩见 Makefile 的 BSERVE_INCS）
│   ├── builtins*.c          # 内建函数族（见下）
│   ├── codegen_*.inc      # 文本后端外壳 codegen.c 的正文（容器原语/收尾/lambda 收集/单文件 emit/多文件 emit 五段）；注意 codegen_stmt_*.inc 属另一个 TU
│   ├── codegen_stmt_*.inc # 语句与函数体后端的正文（赋值/循环与 if/语句分派/native 路由/handler return/函数前言 六段）；codegen_stmt.c 是索引
│   ├── parser_expr_*.inc  # 表达式解析优先级链的正文（插值/primary/postfix/unary→equality/位运算/逻辑+入口 六段）；parser_expr.c 是索引，切面与 cgexpr_*.inc 对位
│   ├── typecheck_*.inc     # 静态检查器 typecheck.c 的正文（类型表示/渲染/释放/符号表+内置签名表/声明/类型规则/程序入口 七段）；typecheck_expr.c、typecheck_stmt.c 是独立 TU，不进这套片段
│   ├── bridge_native_*.inc # 原生后端服务端运行时的正文（锁/socket/URL/文件/JSON/HTTP 管道/SQL+http_get 七段）；bridge_native.c 是索引，片段清单见 bridge_native_parts.h（backend.c 现编 build/bridge_native_sql.o 的陈旧判定靠它）
│   ├── builtins_http_*.inc  # 出站 HTTP(S) 内建与入站 SSE 的正文，按 SSRF/URL/连接/代理/报文/内建/流式/推送 八段拆出；builtins_http.c 是索引（关掉 HTTP 时整组不进 SRCS，挂钩见 Makefile 的 HTTP_INCS）
│   ├── builtins_*.inc       # 通用内建 builtins.c 的正文（值转换/标量转换/查找/序列/multipart/regex/导出包装 七段）；builtins.c 是索引（挂钩见 Makefile 的 BUILTINS_INCS；builtins_http_*.inc 与 builtins_math*.inc 属另两个 TU，依赖集用 filter-out 排掉）
│   ├── builtins_math_stoch_*.inc # 随机与统计内建 builtins_math_stochastic.inc 的正文（特殊函数/PCG32 基础抽样/其余分布/路径模拟/BS 与检验/连接函数/VM 包装 七段）；数值核心与 rt_0*.inc 的孪生副本由 tests/special-fn-parity.sh 逐函数比对
│   ├── loader.c             # 多文件模块加载链（import/export）
│   ├── vdom.c               # vdom 值：el()/render() 的构造与序列化
│   ├── rt.c + rt_*.inc      # 原生运行时（不在 SRCS，由 backend.c 在 --compile 时裸 cc 编成 build/rt.o 并链进产物）；正文拆在 rt_{01..08}_*.inc，rt.c 是索引 + TOC，清单见 rt_parts.h
│   ├── codegen.c + codegen_internal.h  # 原生发射入口（CG context、容器助手、codegen_emit_ir）
│   ├── codegen_{types,expr,scan,sig,stmt}.c   # 按原注释区段切分（纯搬移）
│   ├── codegen_scan_*.inc  # 类型推断/块扫描 codegen_scan.c 的正文（形状原语/infer 前四 case/N_CALL 三段/其余 case/scan_stmt 七段）；其中 c_call、d_str、e_tail 切在 infer_node_type 同一函数体内的语句边界上，所以 tests/case-parity.sh 拼 TU 再提取而不是 grep 单个文件
│   ├── codegen_{lit,call,match,print}.c       # expr 段二次切分：字面量/调用/match/print
│   ├── irbuf.c              # IR 文本缓冲（文本后端专用）
│   ├── backend.c / backend_llvm.c   # 两条原生后端的编排与链接收尾
│   ├── llvm_codegen.c + llvm_codegen_internal.h  # libLLVM 路：C API 建 IR（仅 HAVE_LLVM 时编）
│   ├── llvm_cg_{expr,lit,call,stmt,scan}.inc     # 按注释区段切分，被 llvm_codegen.c 文本包含（单 TU，static 不变式）
│   ├── llvm_cg_expr_{a_leaves,b_eq,c_binary,d_member,e_collections,f_tail}.inc # llvm_cg_expr.inc 的正文按主题拆出（仍是单 TU 文本包含，LLVM_INCS 通配已覆盖）
│   ├── llvm_cg_call_bi_{random,metrics,io,collections,text}.inc  # llvm_cg_call.inc 里的 80 个内建分支按族拆出（同上，单 TU；LLVM_INCS 通配已覆盖）
│   ├── llvm_cg_call_{a_rt,b_get,c_clo,d_get,e_bi,f_call,g_mem}.inc # llvm_cg_call.inc 的正文：运行时声明壳/get 取值风味/闭包四条路径/get 与 acc/cg_builtin（内含上面五段 bi）/cg_call 分派/成员赋值七段（同上，单 TU 文本包含）
│   ├── llvm_cg_stmt_{a_arm,b_loop,c_branch,d_def,e_fn,f_json,g_ret}.inc # llvm_cg_stmt.inc 的正文：作用域原语/循环/if 与语句分派/cg_def/函数与 handler/JSON 助手/handler return 七段（同上，单 TU 文本包含）
│   ├── cgcall_{a,b,c,d,e}_*.inc # codegen_call.c 的正文：a 闭包助手 / b 声明与 get / c acc / d_{random,metrics,io,collections,text} 五个内建族 / e cg_call（同样是单 TU 文本包含，挂钩见 Makefile 的 CG_CALL_INCS）
│   ├── csig_{01_ltys,02_localfn,03_types,04_walksigs,05_infer}.inc # codegen_sig.c 的正文按主题拆出（同样单 TU 文本包含，挂钩见 Makefile 的 CSIG_INCS）
│   ├── cgexpr_{a_helpers,b_leaves,c_equality,d_binary,e_access,f_tail}.inc # codegen_expr.c 的正文按主题拆出（单 TU；挂钩见 Makefile 的 CGEXPR_INCS）
│   └── main.c               # CLI：--check / --dump / --watch / --compile / --no-pass
├── Makefile                 # 变量与可选依赖探测 + 构建规则（624 行），尾部按原位置 include 下面七个；
│                            # `check` 的前置列表在 parse 时展开 $(CHECK_UNIT_TESTS)，所以
│                            # 包含顺序就是历史顺序 —— 挪动 == 静默砍腿
├── make/                    # 目标组，2026-12-29 从 Makefile 切出（纯搬移，`make -n -B` 14 个目标逐字节一致）
│   ├── fuzz.mk              #   P1 libFuzzer 腿、Windows replay driver、vm-reuse / loader-hook
│   ├── verify.mk            #   P4 AI 自检门、native-consistency / native-llvm / native-bench、dump / vscode-cpp
│   ├── test.mk              #   解释器单测、`test` 聚合、lib/ 门禁与各 feature parity（含 sweep）
│   ├── release.mk           #   发布面（pack）与其静态检查（lint / ir-check / treecheck / privacy*）
│   ├── asan.mk              #   clean、ASan 构建与 smoke-bin-asan / asan-compile / asan-corpus
│   ├── gates.mk             #   todo、.PHONY 清单、crypto 单测与全部 fail-closed *-gate
│   └── features.mk          #   语言特性回归（arity/tuple/enum/interp2/…）与尾部 parity / 版本门
├── examples/                # 语言本体示例（无 UI、无服务器）
│   ├── hello.lume               # 最小入门
│   ├── lang-basics.lume         # 纯语言脚本（纯函数 + 打印）
│   ├── modules/app.lume         # 多文件模块示例
│   ├── native-fact.lume         # 原生编译冒烟（递归）
│   └── native-bench.lume        # 文本路 vs libLLVM 路跑分
├── tests/
│   ├── smoke.c              # 解释器 + 类型检查单测（213 项：输出逐字节比对 / 类型拒绝 / 运行时错误 / 多文件模块 / 原生 JSON 转义宽度）
│   ├── test-crypt.lume      # crypt 内建样例（ crypt-test 用）
│   ├── native_backends.sh   # interp / text / llvm 三腿互比
│   ├── native-consistency.lume + .expected
│   ├── native-bench.expected
│   ├── sweep-expected.txt   # make sweep 的已知分叉清单（一行：「路径 原因」）
│   └── lsan-suppressions.txt
├── tools/backend-sweep.py   # 广谱三腿对拍（make sweep），见「测试约定」
├── scripts/check-backend-parity.sh   # 两侧后端的 AST 标签覆盖一致性
├── Makefile                # make / check / dump / test / asan / native*
└── bin/lume-core            # 编译产物
```

> `src/rt.c` 不在 `SRCS` 里，但它**不是**孤儿：`backend.c` 在第一次 `--compile`
> 时用裸 `cc -O2 -c` 把它编成 `build/rt.o`，每个原生产物都链它（文本后端与
> libLLVM 后端共用）。因此改运行时就是改产物里的代码：改 `rt_*.inc` 后
> `backend_build_rt()` 会看片段的 mtime 重建；`tests/check-rt-parts.sh` 守着
> `rt.c` 的 include 列表与 `rt_parts.h` 的清单不漂移。

> 片段的四条门禁都在 `make check` 里：`check-inc-globs`（每个 `*_INCS` 通配
> 至少解析到一个文件）、`check-frag-refs`（每个 `src/*.inc` 恰好被一个文件
> include，且每条 `#include` 都落地）、`check-file-size`（`.c`/`.inc` 一律不超
> 1000 行）、`check-rt-parts`（`rt.c`/`bridge_native.c` 的 include 列表与
> `*_parts.h` 不漂移）。拆完一个文件后这四条都要绿。

---

## 编辑器支持

VS Code 扩展（`editor/lume-vscode/`：TextMate 高亮、括号配对、跳转定义、大纲、
内建函数文档）**只存在于宿主树**；本树没有它。语言面两边一致，所以宿主树那份
扩展可以直接用在本树上。

C/C++ 扩展（IntelliSense）要从 `.vscode/c_cpp_properties.json` 取 include 路径，
而它不会读 Makefile —— 所以 libLLVM 那条路的头（`llvm-c/*.h`，被
`src/backend_llvm.h`、`src/llvm_codegen.c` 引用）会报

```
cannot find source file "llvm-c/Core.h"  → 检测到 #include 错误。
请更新你的 includePath … C/C++(1696)
```

`make vscode-cpp` 用 `llvm-config --includedir` 生成这个文件（需要 `python3`），
顺带把 libLLVM C API 必需的三个 `__STDC_*_MACROS` 和 `HAVE_LIBLLVM=1` 写进 `defines`。
路径带 LLVM 版本号（`Cellar/23.1.2/` 这种），所以**不入库、由目标生成**；
brew 升级 llvm 后重跑一次即可，别手改 JSON。生成后若红色报错还在，跑一次
「C/C++: 重置 IntelliSense」或重载窗口。

---

## 常规操作

```bash
make                  # 构建 bin/lume-core（探测 llvm-config，有就多编 libLLVM 路）
make check            # 快腿：lint + 八条结构守卫 + 原生 gate + 全部示例 --check
make lint             # 只跑 lint（-Wshadow -Wstrict-prototypes -Werror，-fsyntax-only）
make todo             # 列出 TODO.md 里未勾选项（本仓当前为空）
make dump             # 打印 hello 示例的 AST
make vscode-cpp       # 生成 .vscode/c_cpp_properties.json（libLLVM 的 includePath）
make asan             # sanitized 构建 + smoke（ASan/UBSan）
make test             # 全部测试：backend-parity / smoke-bin / crypt-test /
                      # native-consistency / native / native-text
make backend-parity   # 只跑两个原生后端的 AST 覆盖一致性
make native           # 跑原生编译产物（默认 LLVM 路）
make native-text      # 强制文本 IR 路跑一遍
make native-bench     # 文本路 vs libLLVM 路跑分（含 --no-pass 对照）
#   ⚠️ 手工计时也一样：新链接出来的可执行文件在 macOS 上首跑要多 0.5–1s
#   （代码签名校验，user 时间接近 0）。先空跑一遍再取数，否则读数全是校验延迟。
make native-consistency  # 三腿输出一致性
make clean            # 清理 build/ 和 bin/
```

`--compile-llvm` 在没链 libLLVM 的构建里会被明确拒绝；`--compile-text` 任何
构建都可用（只依赖 clang）。

> 新增 AST 节点类型时跑一次 `make backend-parity` 即可确认两个原生后端
> （`src/codegen*.c` 文本 IR / `src/llvm_codegen.c` libLLVM）都接上了；单边
> 实现会直接炸套件。它已经挂在 `make test` 的依赖里，通常不必单独调。
> 注意 parity 脚本把 `src/codegen*.c` 当**同一侧**读——否则住在
> `codegen_stmt.c` 里的一个 `case N_...` 会被判成两路发散。

`main.c` 的 CLI 规则：先 `parse_program`，再 `type_check_program`（永远执行），
然后解释执行；`--check` 在类型检查后即退出（不产生副作用）。

---

## 语言速览

```lume
// 结构体声明（编译期类型，运行时就是 map）
type User = { name: string, age: int };

server {
  port = 8081;
  workers = 4;
}   // 本树仍解析并把值存进 vm->server_config，但没有伺服方——纯 inert

// func 参数/返回可选标注；未标注 = “宽松”(any)，route/tool 回调即如此
func greeting(u: User): string {
  return "hi, " + u.name + " (age " + str(u.age) + ")";
}

// 动态路径段：路径含 `:name` 段（`/api/stage/:id`）时逐段匹配并捕获
// URL 解码后的值，桥接层同步定位 DSL 路由，req.params 暴露出来。匹配优先级：
// 字面量精确 > 动态段 > 尾部 `*`（三遍扫描）。
route "GET", "/hello", func(req) {
  return { status: 200, type: "text/plain", body: "hi" };
};

// 方法缩写 + 箭头函数:`get "path", fn` ≡ `route "GET", "path", fn`
// (get/head/post/put/patch/delete/options 七个关键字; `(a,b)=>{}` ≡
//  `func(a,b){}`，但箭头不支持返回类型标注、函数体必须是块)
get "/ping", (req) => { return "pong"; };

// `write`/`read` 是内置方法组（预置在 interp 的种子里），无需声明：
// `write "/p", fn` 一次注册 POST/PUT/PATCH/DELETE，req.label 为约定标签。
write "/items", (req) => { return { method: req.method, action: req.label }; };

// handler 可省略：`write "/p";` 用 vm->default_handler（返回 { action, method, got }）
write "/ack";

// 自定义方法组用 `verbs` 声明（见 lume.h TOK_VERBS/N_VERBS）
verbs crud = { POST: "created", DELETE: "removed" };
crud "/things", (req) => { return { method: req.method, action: req.label }; };

tool "greet", "say hi", { name: "string" }, func(arg) {
  return { msg: "hi " + arg.name };
};

// Result 错误处理（无泛型：{ok:..}/{err:..} 单键 map 即 Result）
func maybe(a: int): Result {
  if (a > 0) { return { ok: a }; }
  return { err: "negative" };
}
func use(): Result {
  let v = maybe(7)?;   // `?` 解包 ok；遇到 err 直接向上传播
  print(str(v));
  return { ok: v };
}

run();   // 本树：bridge_stub 打印「需要 agent-httpd 宿主构建」并 exit(2)
```

### 类型系统

- 基本类型：`int` / `float` / `string` / `bool` / `null` / `Result`；全部
  **可空**（null 可赋任意类型），无需 `?` 后缀。
- 列表：`int[]`（`T[]`）；map 字面量/匿名结构体推断。
- 结构体：`type Name = { f: T, ... }`；具名结构体的字面量必须**字段齐全且不多余**。
- 推断：`let x = 5` 推导为 `int`；`5.5` 为 `float`；标注可省略。
- 规则：
  - `int -> float` 隐式加宽，其余无隐式转换（字面量 `5` 可给 `float` 参数）。
  - `if/while/and/or/not` 要求 `bool`（无 JS 式 truthiness）。
  - 类型关键字（`type/int/float/string/bool/Result`）在表达式里仍可作为普通
    标识符（所以 `int("42")` 内建可用）；也可作 map 键 / 字段名。
  - 未标注的参数/返回/handler = `any`，永不约束；内建函数全部 `any`。
  - 类型检查在**第一条错误即停**，停止后不执行。

### 内建函数

`run()` `print(...)` `str(...)` `int(...)` `float(...)` `bool(...)` `string(...)`
`len(x)` `keys(m)` `get(m,k[,def])`
`json(s)` `stringify(v)` `now()`（注册在 `interp.c: bridge_seed_builtins`）。
字符串变换：`replace(s, from, to)`（`src/builtins_str.c`，字面量全局替换，
空 from / 无匹配返回原串）。

发现/IO 类内建：`env(k)`、`files(dir)`、`read_file(path)`、`write_file(path, s)`、
`tools()`、`skills()`、`mcps()`：

- `tools()` / `skills()` 枚举**本树的注册表**（接口与宿主同名同义：
  `tools_count/tools_get/skills_count/skills_get`，另有 `tool_register/
  skill_register` 供以后扩展）。宿主从 agent-httpd 的注册表读表，本树那张表
  是空的——所以这些内建返回空列表。**函数是、语义是，只是没有东西可枚举**，
  语言面不留洞（也因此 `tests/smoke.c` 里 host 专用的「tools 注册表能枚举到
  scratch 工具」那条用例被删了）。
- `mcps()` 读 `<cwd>/.data/mcp-servers-{router,}.json`；本树不会同步这些文件，
  读不到即「无 MCP 服务器」= 空列表，不是报错。
- `write_file` 原子写（`.tmp.<pid>` + `rename`）+ `fchmod 0600`；
  `mkdir`/`unlink`/`rename` 只碰单个普通文件（`unlink` 不删目录、`rename` 拒绝
  覆盖已存在的目标），三者都走写侧守卫，`--no-fs` / `LUME_FS_ROOT` / `LUME_FS_RO`
  一律生效；`lock_file`/`unlock_file` 是 flock 排他锁。
- 这一族在解释器里返回 bool。原生后端从运行时拿到的是 i64，**必须收窄成 i1**
  再交给语言层（`print` 才能打 `true`、`if (unlink(p))` 才能过类型）：
  `tests/fs-fileops.lume` + `tests/fs_fileops_backends.sh` 就是这条口径的门禁
  （`make fs-fileops-parity`，也挂在 `make test` 下）。

`str`/`int`/`float`/`bool`/`string` 被 seed 成 callable 原生（`int("42")` 一直可以）。
带多参数时 = 取值 + 转换：`int(m,"a")` ≡ `int(get(m,"a"))`，缺键 → 类型零值
（int→0、str→字面 `"null"`），可传第三个参数当缺省。

`tool` 的参数 map 支持**裸类型关键字**：`{ a: int }` 求值时 `int` 是全局里的
native 值，`N_TOOL` 求值前会把 map 里 native/函数值 rewrite 成其名字字符串，
于是序列化成 `{"a":"int"}`，再由桥接层升级成 `{"a":{"type":"int"}}`。
千万别把裸 `"string"` 直接塞进 `properties`——宽松的网关会静默放行，严格的网关
会以 **HTTP 400 `invalid 'parameters' schema`** 拒收。

**tool handler 首参定型（零值缺省）**：`typecheck.c: N_TOOL` 从 params AST 直接
推导一个匿名 struct（`tool_param_struct`），一次性喂给 handler 第一个参数
（仅 arity==1）；`interp.c: N_MEMBER` 遇到缺键且 `member.type` 非空 →
`vm_zero_value` 返回类型零值（int/float→0、string→""、bool→false）。

---

## 解释器核心约定（改代码前必读）

1. **值栈即 GC 根**：每个 `eval_expr` 结束正好留下一个值在 `vm->stack` 上。
   GC 在分配前触发（`vm->gc_threshold`，默认 2MB），所有临时值因此都是活跃根。
   **不要让值“悬空”（先 pop 再分配同类对象）**。
2. **map_set/env_set 内部自根**：它们会先把新值 push 上栈再 strdup 键，
   避免中间分配回收入参。
3. **函数调用契约**：调用方先压 `callee`，再压 `argc` 个实参（顺序）→
   `call_function(vm, callee, argc)` → 该区间被替换成**单个结果**。
4. **返回展开**：用户函数调用前 push 一个 `jmp_buf`
   （`vm->jump_bufs[vm->jump_depth]`），`return` 填 `vm->call_result` 后
   `longjmp` 到 `jump_depth-1`；正常/长跳两条路径都恢复 `jump_depth` 并停用 frame。
5. **`?` 传播**复用同一机制：`interp.c N_CALL` 中若结果 map 有 `err` 键 →
   `vm->call_result = 该map; longjmp(...)`；有 `ok` 键 → 栈顶换成 `ok` 值。
6. **VM 每进程一份**，没有 worker/fork 模型（本树不进服务器）。因为不再有
   「请求之间复用 VM」这回事，**`vm_after_request` 那套清场逻辑在宿主树才有**；
   本树的 VM 生命周期就是整个进程。
7. **桥接替身的守则**：`bridge_*` 原型在 `lume.h`，替身与宿主实现必须**同签名**；
   `bridge_run` **必须失败退出**（打印 + `exit(2)`），不能静默返回——
   一个「看起来已经服务过」的静默返回比明确的失败更糟。
8. **AST/Type 生命周期 = 进程**：一次性解析，永不 free；可直接借用 AST 里的
   `Type** param_types` 数组（typecheck.c 就是这么做的）。
9. **OOM 是致命的，不是错误值**：`gc_alloc` / `gc_strdup` / `make_string`
   及所有 `make_*` 构造器遇到分配失败或尺寸溢出时统一调 `vm_oom()`
   （`interp.c`，打印诊断 + `exit(1)`），**不返回 null**。
   `try()` 接不住 OOM——半初始化的 VM 比干净退出更糟。
   因此 `src/` 里 86 处 `AS_OBJ(make_map(...))` / `AS_OBJ(make_list(...))`
   形式的调用点不需要判空：构造器在返回时一定给了有效对象。
   ⚠️ 新增分配路径时别引入「失败返回 `val_null()`」的降级分支——
   `val_obj(NULL)` 带 VAL_OBJ 标签，`IS_OBJ(v)` 为真、`v == null` 为假，
   第一个解引用就崩，而且能骗过调用方的判空。

---

## 怎么加功能

### 加一个内建函数

按 `hex_decode`（2026-11-28）与 zlib 五个内建（2026-12-05）的实际改动面收口，
**七处**，不是三处：

1. 实现：`src/builtins.c` 或新片 `src/builtins_xxx.c` 写 `static void native_xxx(...)`，
   再包一层 `b_xxx`（`NativeFn`）；跨文件共享的 `native_*` 声明进
   `builtins_internal.h` 的对应分区，`b_*` 声明进 `builtins.h`。
2. 注册：`interp.c` 的 `bridge_seed_builtins` → `built[]`。
3. **名字表**：`typecheck.c` 的 `LUME_BUILTIN_NAMES[]`。不登记就违反「内建名不能声明、
   不能遮蔽」的约定（`builtins.h` 顶部），且 opt-out 构建会掉回 `undefined variable`。
4. **arity 表**：同文件 `LUME_BUILTIN_SIG[]` 的 `{min,max}`。`--check` 只看这两张表，
   漏了第 3/4 步就是「运行得通、`--check` 拒」或反过来的分裂。
   ⚠️ 本文件旧版把这里写成「`typecheck.c` 的 `BUILTINS[]` 已默认按 any 放行，无需改」——
   **两处都不对**：`typecheck.c` 里没有 `BUILTINS[]` 这个名字，`BUILTINS[]` 属于下面第 5 步。
5. **发射器表**（可选，决定内建能不能被编译）：`codegen_call.c:32` 与
   `llvm_codegen_internal.h:216` 的 `static const Bi BUILTINS[]`。只走 3+4 而不进这里
   = **解释器专属**，两个原生后端会以 `call to unknown function` 拒绝（`spawn` /
   `http_stream_*` / `sse_*` / `inflate_*` 都是这一族，`docs/CAPABILITIES.md` 有清单）；
   要进原生路就得同时补 `rt.c` 的运行时实现。
6. 构建：新 `.c` 进 `Makefile` 的 `SRCS`。带新链接依赖的（`-lz`、`-lcrypt`）要做成
   **开关 + 自带 stub**，别把名字摘掉——先例见 `LUME_HAS_HTTP` / `LUME_HAS_SPAWN` /
   `LUME_ZLIB`（`Makefile:63-76` 与 `interp.c` 里对应的 `#if` 段）。新增构建目录必须
   同步登记 `.gitignore`（`build-fuzz/` 漏登记那次是同一类疏忽）。
7. 测试与文案：`tests/*.lume` + 一个 `make` 目标（形状照 `crypt-test`，需要多腿就照
   `nul-test`）。⚠️ **目标名必须加进 `.PHONY`**（`Makefile:1195-1202`）——那里的注释写明
   了后果：一个同名文件就能让整条测试静默跳过。zlib 这次就漏过一次，别再来第二次。
   然后 `docs/CAPABILITIES.md` 加/改矩阵行、`CHANGELOG.md` 的 `[Unreleased]` 记一条
   （照 gbdt/zlib 那条的写法：动了哪四张表、是否解释器专属、有哪些限制）。

### 加一种新语句/关键字

1. `lume.h`：加 `TokenType` 枚举项；`token.c` 补 `TOKEN_NAMES` 的对应名字。
2. `lexer.c`：`KEYWORDS[]` 或标点分支。
3. `parser.c`：`parse_statement` 分支生成新 `NodeType`；`lume.h` 扩 AST union；
   `node_print` 加调试输出。
4. `typecheck.c`：`ck_stmt`/`ck_expr` 处理新节点（编译期强类型就在这保证）。
5. `interp.c`：`exec_statement`/`eval_expr` 给运行时语义；
   **两条原生后端也要接**（`codegen*.c` 与 `llvm_codegen.c` 各一个 `case N_X`）。
6. `tests/smoke.c` 补一条 `check(...)`（正常路径）和必要时 `reject(...)`
   （类型错误路径）。

> 新增/删除用例后顺手同步那三处**手写**的用例数：本文件的目录树注释、以及
> `README.md` / `README.zh.md` 的 `tests/` 行。准确值就是 `./tests/smoke-bin`
> 最后那行 `N tests, M failed` 的 `N` —— 三处都只是文案，没有测试守着，
> 所以它曾经一路漂到 128（实际 134）、113（实际 134）。

### 多文件模块（import / export）约定

- **语法层**：`import "路径" as ns` 与 `export` 前缀在 `parser.c
  parse_statement` 顶部；`Node.is_export` + `N_IMPORT`（`as.imp.path` 保留
  **带引号原始串**，loader 负责解转义）。
- **加载链在 `loader.c`**（`make` 的 SRCS 里有它）：`loader_run` 是 `main.c`
  唯一入口——解析、类型检查、执行都从这里走；`--check` 与执行共用同一条链
  （递归检查依赖但**不执行**）。
- **作用域模型**：每个模块一个 `Module`（`lume.h`）：独立顶层 `Env` +
  `exports` 导出表；`N_IMPORT` 在运行时把 `ns` 绑定成导出表对象
  （`OBJ_ENV`），成员读取走 `interp.c` 的 `OBJ_ENV` 分支；类型检查侧
  `scope_put_ns/scope_get_ns` + `export_add` 写回 `export_types`。
- **GC 约定**：模块 `env/exports` 要挂进 `vm->active_envs` 链（loader.c
  `exec_module`），否则下一个模块执行触发 GC 时会被回收。
- **入口模块**：`env = vm->globals`（内建与 `route/tool` 注册都靠它）；
  依赖模块 `env` 的 parent 指向入口 globals，保证内建可见。
- **循环检测**：`load_stack` + `Module.loading`，报 `circular import`；
  `Module.executed` 保证菱形依赖里被共享的库顶层只执行一次。
- **测试**：`tests/smoke.c` 的 `check_modules()`（写临时目录后走 `loader_run`）；
  `examples/modules/` 是可运行示例，已进 `make check`。

### 加一个新内置类型（如 date）

- `lume.h TypeKind` / `typecheck.c` 的 `ck_expr` literal 与 `type_compat`、
  `ty_str/tp_inner` 都要同步加分支。

---

## 渲染内建（Lume 侧的 SSR 与 vdom）

本树保留 `el()` / `render()` / `html()`（实现在 `src/vdom.c` 与 `interp.c` 的
`render_value`），它们是**语言内建**，不依赖任何前端框架；宿主树额外有的
React 客户端（`frontend/` + `www/` docroot + pnpm）**本树没有**。

- **两套写法，可互相组合**：
  - `el(tag, props, ...children)` 构建 vnode 树 `{type, props, children}`；
    `render(tree)` 一次性序列化整棵树为 HTML。
  - `html("...{0}...{1}...", a, b)` 是**模板字符串**，`{N}` 按位置替换第 N 个
    实参（`interp.c` 的 `html_slot`）：
    - **独立标量槽**：字符串/数字/bool/null/map → 转义后按文本输出（默认安全）。
    - **列表槽**：视为子节点序列；vnode 结构性渲染、字符串原样输出。
    - vnode 槽：结构性渲染、不转义。
    - `{{` / `}}` 输出字面 `{` / `}`。
  - 组件函数**刻意不加返回类型**（loose/any——UI 是动态结构）。
- **序列化规则**：
  - 文本与属性值一律 **HTML 转义**（`& < > "`）。
  - `on*` 事件属性在 SSR **丢弃**（没有客户端可挂）。
  - `data_page` → `data-page`（下划线转连字符）。
  - void 标签（`img/link/meta/br...`）不输出闭合标签；`class:false` 不输出；
    bool true 输出 `k="true"`；裸值（非元素 map）回退成转义 JSON。
- **`server{ views = ... }` / docroot 静态伺服**：属于宿主的框架层，本树没有
  静态文件分发；`server{}` 里的字段被解析成值，但不驱动任何行为。

---

## 测试约定

- `make test` 依次跑（本树无服务器，所以**没有** live HTTP 那条腿）：
  1. `make`（构建）
  2. `backend-parity`：`scripts/check-backend-parity.sh` 逐个比对两个后端各 28 个
     `N_*` AST 标签的覆盖；
  3. `tests/smoke-bin`：128 项单测（解析 + 类型检查 + 执行，stdout 逐字节比对）；
  4. `crypt-test`：`tests/test-crypt.lume`；
  5. `native-consistency`：`tests/native-consistency.lume` 三腿（interp / text /
     llvm）输出与 `tests/native-consistency.expected` 一致；
  6. `native` / `native-text`：两条原生后端的真实编译 + 运行。
- smoke 的 `capture_begin/End` 会用 `dup` 暂存原 stdout 再恢复；新增测试直接
  复用 `check(name, src, expect)`（正常路径，逐字节比对 stdout）/
  `reject(name, src, 含的错误子串)`（类型检查期拒绝）/
  `check_err(name, src, 含的错误子串)`（能过类型检查、但运行时必须报错的路径，
  比如 `sqrt(-1)`、`abs("3")`）。需要「带某个开关跑一遍」时用同文件里的
  `check_err_nofs(name, src, 错误子串)`：它置 `g_no_fs` 再调 `check_err`、
  用完必清。`g_no_fs` 必须声明在 `check_err` **之前**。
- `make asan` = sanitized 构建 + `tests/smoke-bin-asan` + `asan-compile` +
  `asan-corpus`（本树没有静态库要插桩，所以 e2e 腿不存在）。ASan/UBSan 干净的
  好处是：解释路径上的 UB 会被逮住，而这不是"能过就行"——`type` 树共享引用、
  `jmp_buf` 长跳、GC 悬空值都靠它。
  `asan-compile` 只挑四个夹具过两条发射路径；`asan-corpus` 把整个语料
  （`tests/` + `examples/`，229 个）都过一遍 `--compile-text`。后者是 2026-12
  补的：两处真泄漏都落在 `asan-compile` 挑的那四个之外，而**泄漏不改退出码**，
  判据只能是 sanitizer 的 stderr 里有没有报错行（macOS 没有 LeakSanitizer，
  所以 Linux CI 上才真查泄漏）。CLI 自己那条路径（`main.c` 的收尾）fuzz 驱动
  永远走不到，只有这里覆盖。
- `tests/native_backends.sh` 三腿互比是**防漂移的 Main net**：任一侧后端少写
  一个 `case N_X`，输出就会和另外两条腿分叉。
- `make sweep` 是那张网下面的**广谱兜底**（手动，不在 `make test` 里）：
  `tools/backend-sweep.py` 把 `examples/` 与 `tests/` 下每个 `.lume` 都过三腿
  （interp / text / llvm），只要求 stdout 逐字节一致、且「是否非零退出」一致
  ——它不知道文件本来该输出什么，所以不需要为每个构造写断言。上面那些
  `*-parity` 目标钉的是写的时候想到的情形，这条扫的是没想到的：print 变参、
  llvm 缺 `<<`/`>>`、`string + null`、`get()` 读错槽、http 私网闸门、编译产物
  的 body 悬垂，都是它扫出来的。
  - 迭代常用 `--only <regex>` 收窄（例：`python3 tools/backend-sweep.py
    --only 'http|ssrf'`）；`--timeout` 默认 90 秒/腿（编译出来的 server 夹具
    会一直阻塞）。
  - 每个文件判定完就打印并 flush，所以 `nohup ... > log` 的日志是活的；整轮跑
    的时候加 `--progress` 看 `[i/N]` 和 `ok` 行（不加只打 DIVERGENT /
    expected，行序不变）。
  - 已知分叉登记在 `tests/sweep-expected.txt`，一行一个 `<路径> <原因>`。
    新增分叉即红；登记过的文件**不再**分叉也红——清单要跟着代码一起删。
  - 故意不进 `make test`：会真发网络请求、单跑几十分钟，而且 `fs` 夹具用固定
    临时目录，与 `make test` 并行会互相清目录（`--jobs` 因此只支持 1）。
  - 但这条网不能只靠人记得跑：2026-12-29 起由 `.github/workflows/sweep.yml`
    每周一 03:17 UTC（11:17 CST）在 `main` 上调度一次，另开
    `workflow_dispatch`（`only` 输入按正则只跑子集，过滤跑不判 STALE）。
    仍然不进每次 push 的 `ci.yml` —— 理由同上，一周一次的节奏足够，
    红的 run 会把 `out/sweep.log` 作为 artifact 带上来。

---

## 已知约定 / 坑

- 本树不监听端口，没有端口约定（宿主树的 demo/invest/hub 端口与
  agent-httpd 的 18080/18081/18101 一律不适用于本树）。
- `route`/`tool` 语句在加载期**立即求值**，被引用的函数必须**先定义再注册**
  （反过来会运行时报 `undefined variable`，路由不注册——纯 `--check` 发现不了，
  那是运行期错误）。
- `server {}` 里 `type` 等关键字可做字段名，但作为顶层变量名会被当作类型
  关键字（保留字语义）。
- 具名结构体返回类型要求字段齐全：`type P={x,y}` 时 `return {x:1}` 是类型
  错误（缺失 `y`）。
- 类型检查会拒绝 `not 0` / `not ""`（不是 bool），如需 truthiness 语义请显式转 bool。
- `--watch` 热重载的每次编辑都会重解析 + 重类型检查，新 AST / Type 树不
  释放——**这是有意的 dev 工具泄漏**（parse/typecheck 无 free 路径，且 Type
  对象存在共享引用：多个引用点经 `resolve()` 指向同一个 struct 定义，递归
  free 会 double-free）。**不要**给 Type 树加递归 free 而不先处理共享引用语义。
- 原生跑分靶子必须**双层循环**：外层局部令返回值随 n 三次方增长，内层包
  `K=1000` 才有界又够迭代；裸 loop 到 1e8 会溢出 i64。
