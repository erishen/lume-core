# Lume 用户指南

本树(`lume-core`)是 **语言本体**:一份 `.lume` 脚本 + 一个编译器
(`bin/lume-core`)。这里**没有前端构建、没有 Agent 运行时**——
宿主树 `lume` 才有那套东西;语言内建一个极简 HTTP 服务能力
(`server{}` + `run()`·路由与 SSE 流式),但不是 Web 框架。

- 想知道"这两个仓库分别是什么":见 [README.md](../README.md) 开头的对照表。
- 写业务/写脚本之前:先读 [PITFALLS.md](PITFALLS.md) 与 [STYLE.md](STYLE.md)。
- 想看 C 侧怎么实现的、IR 长什么样:见 [ARCHITECTURE.md](ARCHITECTURE.md)、
  [DEVELOPMENT.md](DEVELOPMENT.md)、[NATIVE.md](NATIVE.md)。

---

## 快速开始

```bash
make                  # 编出 bin/lume-core(只需要 cc;libLLVM 只在 llvm-config 存在时才用)
./bin/lume-core examples/hello.lume         # 跑一个脚本
./bin/lume-core --check examples/hello.lume # 只做解析 + 类型检查
make test             # 全套:parity + 单测 + 加密 + 两个原生后端 + 一致性
make asan             # 用 ASan/UBSan 重编并跑单测
```

自带的示例:

| 文件 | 看什么 |
| --- | --- |
| `examples/hello.lume` | 最小脚本:函数、`print`、返回值 |
| `examples/lang-basics.lume` | 语言全貌:类型、struct、map、模块、Result 等 |
| `examples/native-fact.lume` | 两个原生后端共用的基线小程序 |
| `examples/native-bench.lume` | 手写 IR 文本 vs libLLVM 的性能对照 |
| `examples/http-get.lume` | 出站 HTTP:SSRF 闸门、走代理、超时与上限 |
| `examples/modules/` | `import` / `export` 多文件模块 |

`make check` 会对上面除 `modules/` 之外的示例逐个跑 `--check`。

---

## 语言速览

这一节只给坐标,细节看 `examples/lang-basics.lume`(能跑)与 [PITFALLS.md](PITFALLS.md)
(踩过的坑)。

- **语句/表达式**:`let`、`func`、`if/else`、`for/while`、`return`、struct、
  map/列表字面量、`Result`(`ok`/`err`)。
- **类型标注是可选的**。参数、返回值、变量不写类型就是"松散"(内部是
  `TY_ANY`);反过来**,`any` 不是类型关键字**——写 `func f(r: any)` 会报
  `unknown type 'any'`。想表达"任意值",就别写标注。
- **模块**:`import "lib.lume" as lib;`,`export let/func` 才会被外部看到。
  见 `examples/modules/`。
- **运行与退出**:没有 `main()` 时脚本跑完就结束;有 `main()` 返回整数,
  那个整数就是进程退出码。纯计算脚本跑完是**静默**的;只有声明了
  `route`/`server`/`tool`/`verbs` 却没调 `run()` 的脚本,才会在 stderr 打一行
  `lume: note: script completed without run()`,不是报错。

---

## 内建函数

内建函数可以直接当函数调用,**不需要声明、也不能和别人重名声明**(会当成重复
定义)。参数全都是松散类型,所以调用点一般都不写类型标注。

> 本节只给名字与最小示例。**每个内建的参数序、返回类型、静默失败等边界以
> [SPEC.md §5](SPEC.md#6-内建函数) 为准** —— 那里逐条列了行为并配了可执行断言。

### 输出与转换

`print`(打印一行)、`str` / `int` / `float` / `bool` / `string`(转字符串)、
`num_str`(全精度往返数字格式化;str/json 的 %g 是展示档 ~6 位有效数字)、
`len`、`keys`、`get`(map/列表取值;带默认值时更安全)、
`replace`(字符串替换)、`upper` / `lower` / `capitalize` / `trim` / `contains` /
`substr` / `split`(字符串切分) / `join`(列表拼接)、`str_match` / `regex`(POSIX ERE)、
`range`(生成区间)、`json`(双向:值→JSON 串序列化,JSON 串→值解析)、`stringify`、
`now`(时间戳)、`strftime`(时间格式化)。

### 集合

`map` / `filter` / `reduce`(高阶函数)、`put`(写 map 键)、`push`(列表追加)、
`sort`(原地排序,同质的数字或字符串列表)。

### 文件系统

`files`(列目录)、`read_file`、`write_file`、`mkdir`、`unlink`(删单个普通文件)、
`rename`(重命名/移动,目标已存在则拒绝)、`lock_file` / `unlock_file`(跨进程文件锁)。

### 环境

`env`(取环境变量)、`crypt_sha512`(字符串摘要)。

### 数学

`abs` `sqrt` `exp` `log` `ln` `pow` `floor` `ceil` `round` `min` `max`
(另有常量 `pi` `e`)。

### 页面小工具

`el` / `render` / `html`(极简虚拟 DOM 到字符串的拼接)。

### 出站 HTTP —— `http_get`

脚本除能用内建 `server{}` 块起本地 HTTP 服务(路由 + SSE,见 tests/sse-stream.lume)外,
也常需要**主动发起** HTTP/HTTPS 请求:

```lume
let r = http_get("https://api.github.com/zen", {
  timeout: 30,                        // 秒;默认 10,上限 60
  max_bytes: 1048576,                 // body 上限;默认 1 MiB,超出截断并留在 err
  headers: { "Accept": "text/plain" }, // 可选,附加请求头
  allow_private: false,               // 默认 false:放行私有地址(自己搭网关时用)
});
// r = { ok: bool, status: int, body: string, err: string }
print(str(get(r, "status", 0)) + " " + get(r, "body", ""));
```

要点:

- **SSRF 闸门默认开着**。回环(`127.0.0.1`)、`localhost`、链路本地
  (`169.254.0.0/16` 云元数据)、私网(`10/8`、`172.16/12`、`192.168/16`)、
  CGNAT(`100.64/10`)等一律在**开 socket 之前**拒绝;故意用
  `http://ok@127.0.0.1/` 在 userinfo 里藏真实目标,一样拒。
  域名是解析后**逐个 IP 判**的,Round-Robin DNS 换不出第二个机会。
- **代理**:自动跟随 `LUME_HTTP_PROXY` → `https_proxy`/`http_proxy` →
  `HTTPS_PROXY`/`HTTP_PROXY`;`https://` 目标走 `CONNECT` 隧道后再握手
  (校验证书,不支持自定义 CA)。
- **重定向**最多跟 5 跳,每跳都重新过一遍闸门。
- 恒定发 `Accept-Encoding: identity`,不做解压;想要 gzip 自己接。
- 超时与 body 上限都会体现在 `err` 里,`ok` 保持 `false`。
- **总闸**:`--no-net` 或 `LUME_NO_NET=1`(非 `0/off/false`)时,任何
  HTTP 内建直接报错,一个包都不会发出去。
- ⚠️ **别用 `try()` 包 `http_*`**:网络失败是**数据**(`ok:false`、`status:0`、
  `err` 非空),不是 VM error;`try()` 会把结果再包一层 `.ok`,外层读 `status`/`body`
  就拿到默认值(曾误报「HTTP 0」)。直接用 `r.ok` / `r.err` 判断即可;只有总闸
  (`--no-net`)才抛可被 `try()` 接住的 VM error。详见 `SPEC.md` §6.3 / §6.10。

#### HTTP 谓词

```lume
let r = http_get(url,    { headers?, timeout?, max_bytes?, allow_private? });
let r = http_delete(url, { ...同上 });
let r = http_post(url,   { headers?, body?, timeout?, max_bytes?, allow_private? });
let r = http_put(url,    ... 同 post,带 body);
let r = http_patch(url,  ... 同 post,带 body);
```

五个谓词共用一条实现,除方法名之外行为一致,返回的都是
`{ok, status, body, err}`:

- `body` 只被 `post` / `put` / `patch` 读,`get` / `delete` 传了也当没传。
  单个 body 上限 1 MiB(`HTTP_MAX_BODY_BYTES`),超了直接报错,不截断。
- 带 body 的方法**自动补 `Content-Length`**;如果你在 `headers` 里自己给了
  `Content-Length`,就只发你那一个 —— 报文里出现两个同名头是请求走私的
  经典诱饵。
- **重定向的语义差异**:`301` / `302` / `303` 会把带 body 的方法降级成
  `GET` 并丢掉 `Content-Length`(RFC 7231 §6.4.4);`307` / `308` 原样保留
  方法与 body(§6.4.7)。降级那条路最容易漏的就是 `Content-Length`,漏了
  服务端会守着一个再也不来的 body 读到超时。

完整可跑样例见 `examples/http-get.lume`。

### 工具台(空壳)

`tools` / `skills` / `mcps` / `catalog` 在这棵树里返回空列表——它们原本要接
宿主的 Agent 工具表,本树没有那层。

---

## 纯 .lume 算法库

`lib/` 下的算法库**全部用 lume 自身写成**，没有为它们加一行 C 内建
（只复用已有的 `erf` / `igamma` / `norminv` / `sin` / `exp` …）。同一份
AST 由解释器、手写 IR 文本后端、libLLVM 后端执行，浮点运算顺序由 lume
显式控制，所以三后端天然一致；每个库都配一份
`tests/<名>-consistency.lume` 数值回归和 `tests/<名>_backends.sh`
逐字节比对脚本。

`import` 路径相对于**引用文件所在目录**；但它更适合写成 `std:` 名字——加载器会
在 `$LUME_LIB`、`<exe>/../lib`、`<exe>/../share/lume-core/lib` 里按名字找
（SPEC §7.4），所以**仓库外的程序不必知道库放在哪**、也不必 vendored 一份：

```lume
import "std:sci" as sci;                  // 扩展名可省；std:sci.lume 等价
let y = sci.rk4((t: float, v: float) => -v, 1.0, 0.0, 1.0, 100);
print(y[100]);                            // 0.367879
print(sci.SCI_VERSION);                   // 0.7.0
```

`$LUME_LIB` 是 PATH 风格列表（`:` 分隔，Windows `;`），排在内置目录之前，因此可以
用一份 fork 遮住 `std:stats` 而不改调用方。它只能写名字：`std:../x` 与
`std:/abs` 会被拒绝。

| 库 | 版本 | 覆盖 | 回归脚本 |
| --- | --- | --- | --- |
| `sci.lume` | 0.7.0 | 信息论、数值积分/插值、多项式、求根；ODE 单步（RK4 / 自适应 / 向量系统 / 隐式 θ / 辛 Verlet）、线性多步（AB1–4 / BDF2）、事件检测、稠密输出 | `sci_backends.sh`、`ode_backends.sh` |
| `blas.lume` | v0.2.0 | C kernel 背书的稠密线性代数快路径（墙 3·NumPy 模式）：`mat_mul`（直通内建 `matmul`·src/rt.c lume_bi_matmul·三后端共享）与 `mat_vec`（v0.2.0 起把 x 当 p×1 列矩阵直通同一 C kernel·形状不规整才退回纯 lume 循环·逐位不变）；与 `linalg.mat_mul` 纯 lume 三重循环**逐位一致**（k 升序·显式 mul-then-add·FP_CONTRACT OFF）；实测 128×128·30 次 0.05s vs 0.60s ≈ 12×；自 2026-12-13 起 `matmul` 在 POSIX 上按**整行**多线程（>262144 次乘加才开线程）且内层按 4 列展开拿指令级并行：8 核 256³×100 wall 0.85s→0.17s、512³×25 2.25s→0.57s；累加顺序不变、逐位一致照旧，`LUME_MATMUL_MT=0` 可强制串行复核（⚠️ 计时前先跑一遍，首个进程含 macOS 签名校验）；⚠️ 依赖新内建·legacy 0.12.2 不可 import（不进 lib-compat SHIPPED）·同名导出可与 linalg 同程序共 import（pass 1.6 模块限定 cname 已修） | `blas_backends.sh` |
| `linalg.lume` | 0.1.0 | 矩阵运算、LU / QR / 特征值 / SVD 分解、线性方程组 | `linalg_backends.sh` |
| `optim.lume` | 0.2.0 | 梯度下降 / 共轭梯度 / 线性规划单纯形 / 黄金分割 / 非线性最小二乘 | `optim_backends.sh` |
| `pde.lume` | v0.8.0 | 抛物型（1D/2D 热方程、CN、ADI）、双曲型（1D/2D 波动、线性对流、Burgers）、对流扩散（2D 迎风 + 中心扩散）、椭圆型（Poisson 的 Jacobi → SOR → 几何多重网格、Robin 两点边值）；Dirichlet / Neumann / 周期 / Robin 四类边界 | `pde_backends.sh` |
| `dist.lume` | v0.2.0 | 9 种连续分布的 PDF / CDF / PPF（uniform / normal / exponential / gamma / beta / chi-square / student-t / **F** / lognormal） | `dist_backends.sh` |
| `stats.lume` | v0.1.0 | 统计推断层（**不重复 C 内建**，只补 §6.7 没有的那一层）：描述统计摘要 `stat_describe`、Sturges 直方图 `stat_histogram`/`stat_histogram_counts`、相关系数与检验 `stat_corr_test`；尾概率 `stat_z_p/stat_t_p/stat_f_p/stat_chisq_p`（直接算尾，χ² 深尾可到 1e-219 不截断）、`stat_t_ppf/stat_z_crit`；区间 `stat_mean_ci`、`stat_prop_ci`（Wilson）、`stat_diff_ci`；检验 `stat_t_test_one/two`（默认 Welch）`/_pooled/stat_t_test_paired/stat_anova`（含 η²）`/stat_chisq_table/stat_chisq_2x2`（默认 Yates）`/stat_fisher_2x2/stat_mann_whitney`；多重比较 `stat_bh`（BH-FDR，并列 p 取最大秩，负数哨兵=不适用）。口径：样本方差（n−1）、分位数 R-7、两样本默认 Welch、2×2 默认 Yates | `stats_backends.sh` |
| `survival.lume` | v0.2.0 | 生存分析（时间-事件）：`surv_km` Kaplan–Meier 曲线（平行数组 `t/s/lo/hi/at_risk/d`，log-log 置信带 = R survfit 默认口径，Greenwood 方差）、`surv_km_median` / `surv_km_quantile` / `surv_at`，中位生存的 Brookmeyer–Crowley 95%CI（两端不全就不报）；`surv_logrank` k 组 log-rank（超几何方差 (n−d)/(n−1) 因子，k>2 走协方差矩阵 + `linalg.mat_solve`）；`surv_cox` Cox 比例风险（Efron 并列事件、Newton–Raphson + 步长减半、梯度/观测信息阵、Wald z/HR/CI + 似然比检验；共线时标 `singular` 而不抛错或给 nan）。不做 CSV 解析与分组编码：输入一律平行数组 | `survival_backends.sh` |
| `glm.lume` | v0.1.0 | 广义线性模型：`glm_fit` / `glm` / `glm_weights` / `glm_offset` 走 IRLS + 步长减半，三家族写死成三对（gaussian→identity、binomial→logit、poisson→log）不做任意 link 抽象；输出 beta / se / Wald z / p / vcov、偏差与零偏差、df、dispersion、loglik / AIC、McFadden R²、拟合值与三类残差，外加 **HC0 sandwich**（`vcov_robust` / `se_robust`）；`glm_ci` 给线性与指数（OR/IRR）区间，`glm_lr` 做嵌套模型似然比检验；`glm_design` 补截距（本库不替你加，无截距模型是合法需求）。口径：se 来自观测信息阵逆 × dispersion（gaussian 用 dev/df_resid，binomial/poisson 固定 1）、binomial 的 logLik 含 lchoose 组合常数（AIC 才与 R 可比）、gaussian 的 AIC 含 scale 参数；z/p 一律按正态给（gaussian 想按 t 用返回的 `df_resid` 配 `stat_t_p`）；比例场合 y 传比例、w 传 n，与 R 的 `cbind(k, n−k)` 等价 | `glm_backends.sh` |
| `cmprisk.lume` | v0.2.0 | 竞争风险（competing risks）两层：**估计** + **次分布风险回归**。① `cr_cif(time, status, cause)` 算 Aalen–Johansen **累积发生率** CIF（cause 0/1/2…，0=删失；平行数组 `t/cif/var/se/lo/hi/at_risk/d/d_cause/survival`，首点 (0,0)），方差用 Aalen 计数过程估计（两遍法：第一遍累各自原因跳变、第二遍 O(m²) 算 Σ(diff²·d_k/n² + Ŝ²(n−d_k)d_k/n³ − 2·diff·Ŝ·d_k/n²)），区间 log(−log)，负方差截 0；`cr_cif_at` / `cr_cif_ci_at` 右连续阶梯取点。跳变用**全因**风险集与 1−KM 权重，故 Σ_k CIF_k + S = 1、无竞争事件时 CIF ≡ 1−KM（与 R `survival::survfit` 对拍）。② `cr_fg(time, status, cause, X, names)` 做 **Fine–Gray** 加权偏似然（Breslow 并列）：S0(t) = A0(t) + Ĝ(t)·B0(t)，A 集 = {T ≥ t} 权重 1、B 集 = {已发生竞争事件} 权重 1/Ĝ(Tᵢ)（Ĝ 为删失分布 KM，取该时刻跳变之后的值、裁到 1e-6），Newton–Raphson + 步长减半，返回 beta/se/z/pval/shr/shr_lo/shr_hi/loglik/iters/converged/singular。口径：点估计与 R `cmprsk::crr` 逐位一致（1.3e-11）；**方差只给模型型**（观测信息阵逆，已用 R 对加权偏似然做数值二阶导验证），不含 Ĝ 估计项，故比 crr 的稳健 SE 小约 9%（本例 0.3695 vs 0.4057），区间偏窄——要 crr/Stata `vce(robust)` 那一档就得上外部包。奇异信息阵标 `singular` 而不抛错或给 nan；退化入参只回计数（字段缺席） | `cmprisk_backends.sh` |
| `samplesize.lume` | v0.1.0 | 研究设计阶段：样本量 / 效能 / 最小可检出差异，标准正态（z 检验）近似——`ss_two_mean`（每组例数，分配比 k=n2/n1；k=1 即课本式）、`ss_one_mean`、`ss_two_prop`（未合并方差）、`ss_two_prop_pooled`（H0 共同比例，与 R `power.prop.test` 同口径），每条都同时给连续解 `*_raw` 与向上取整的计划例数；反向 `ss_power_two_mean` / `ss_power_one_mean` / `ss_power_two_prop` / `ss_power_two_prop_pooled` / `ss_mde_two_mean`；临界值 `ss_z_two_sided(α)`（与 `stat_z_crit(1−α)` 参数口径相反，注明在函数注释里）与 `ss_z_power(power)`。口径：非法入参不报错、不塞哨兵——只回显入参、`n*` 字段缺席；反算函数非法时回落 0.0。精度天花板是 `norminv` 的 Acklam 逼近（|误差| ≲ 1.2e-9 ⇒ n 的误差 ~1e-7，仍远小于 ceil 的 1 例尺度）；z 近似本身偏乐观：δ/σ=0.5、α=0.05、power=0.8 时 62.79（本库）/ 63.77（R `power.t.test` 的 t 口径）每组 | `samplesize_backends.sh` |
| `agreement.lume` | v0.1.0 | 方法间一致性（agreement）：两套测量/两个评估者能否互换。① `ag_bland_altman(a, b)`：偏倚 = mean(a−b)、sd_diff（n−1）、偏倚 95%CI（t，df=n−1）、一致性界限 `loa_low/loa_high` = 偏倚 ± 1.96·SD 及其自身 95%CI（SE≈√(3·SD²/n)，Bland & Altman 1999）、落在界限外的例数与比例、比例偏倚（差值对均值的 OLS 斜率 + se + p，显著 ⇒ 差值随水平变化，单一 LoA 不够）、异方差线索（|差值| 与水平的 Spearman ρ 与 p）、非参数 LoA（差值 2.5/97.5 百分位，R-7）、百分比口径 `pct_bias/pct_sd/pct_loa_*`（测量值跨数量级时用，均值含 0 则整组缺席）。② `ag_icc(m, model)`：受试者×评估者矩阵，model "1" 单向随机 / "2" 双向随机 / "3" 双向混合，同时给 single 与 average 两档，附 ANOVA 均方（msb/msj/mse/msw）、F 与 p；区间 model "1"/"3" 用 F 型、model "2" 用 McGraw & Wong 的 A/B/ν 形（含 MSJ），icc≤0 或 ≥1 时只给点估计。口径：**ICC 与 Bland–Altman 必须一起看**——ICC 对系统偏倚几乎不敏感（一个评估者恒高 3 个单位时 agreement 0.52 / consistency 0.91），ICC 高不等于可互换。锚点：Bland–Altman 逐项对 R 重算，ICC 三档点估计与区间对 R `irr::icc`（含区间，1e-6 内一致） | `agreement_backends.sh` |
| `iptw.lume` | v0.1.0 | 倾向评分加权（IPTW）：观察性数据里两组不可比时，用倾向评分把协变量分布拉平。不做 CSV/编码（输入一律是数组，分类变量先展哑变量），五件事分开给：① `ipt_ps(X, a)` 倾向评分 = logistic 拟合值（截距由库补，X 不含截距）；② `ipt_weights(ps, a, estimand, trim_pct)`——**ATE 稳定化** p_t/ê 与 (1−p_t)/(1−ê)（点估计与不稳定化相同，只把权重均值拉回 1）、**ATT** 1 与 ê/(1−ê)；ê 裁到 [1e-6, 1−1e-6]；截尾是**把权重夹到 [q_τ, q_{1−τ}]**、不删人（`n_trimmed` 只报人数）；给 Kish ESS（全体/处理组/对照组）；③ `ipt_balance(X, a, w, names)` 逐列加权前后 SMD，分母固定为**未加权**合并 SD（二值列 √((p₁(1−p₁)+p₀(1−p₀))/2)），所以 before→after 只反映均值漂移，`|SMD|≥0.1` 记 bad、`balanced = max_after < 0.1`；④ `ipt_effect(y, a, w)` 加权组间差（2×2 WLS 手算）+ **HC0 sandwich**，并给 crude 对照；⑤ `ipt_effect_or(y, a, w)` 加权 logistic 的 OR + 稳健区间（bread 为 Σ w·μ(1−μ)xxᵀ，`log_se` 是 log-OR 的 SE；锚点上与 LPM 的 SE 差 4.4 倍），顺带给加权风险差与两臂风险；结局恒定/单臂/共线一律标 `degenerate`/`singular`，不抛错不给 nan。口径：SE 不含「倾向评分被估出来」那一项，故略偏小（Stata `teffects ipw` 的稳健方差不是同一档）。锚点：倾向评分对 R `glm(binomial)` 的 coef/fitted，权重/ESS/截尾/SMD/LPM 按 Austin 式子逐项重算，OR 的稳健 SE 对 `sandwich::vcovHC(HC0)`；并与 medical-stats `engine/iptw.lume` 五档实跑对拍（差 ≤1e-14） | `iptw_backends.sh` |
| `rcs.lume` | v0.1.0 | 限制性立方样条（Restricted Cubic Spline / Harrell）：把「暴露→结局」的非线性关系用 k 个结点的样条建模，同时在首尾结点之外**强制线性**，避免尾部被三次多项式放飞。入口：① `rcs_knots(x, nk)` Harrell 百分位结点（k=3 → 10/50/90、k=4 → 5/35/65/95、k=5 → 5/27.5/50/72.5/95）；② `rcs_basis(x, knots)` / `rcs_point(v, knots)` 与 Hmisc `rcspline.eval(norm=2)` 同口径的基函数（首列原样 x，其后 k−2 列是带线性约束的三次项、除以 (t_k−t_1)²）；③ `rcs_grid(x, n)` 取 2.5%~97.5% 分位网格，避开杠杆极值；④ `rcs_lm(y, x, knots, covs)` / `rcs_logit(y01, x, knots, covs)` **两个 P 分开报**——`p_overall` 是「样条 vs 无暴露」、`p_nonlin` 是「样条 vs 线性」，连续结局走嵌套 OLS 的 F、二值结局走 LR χ²，拟合一律复用 `glm.lume` 不手写 IRLS；⑤ `rcs_curve(fit, knots, ref, xs)` 相对参考值给曲线（连续=均数差、参考点 0；二值=OR、参考点 1），CI 用 delta 法 x'Vx，**必须用完整 vcov**（协变量在对比向量里置 0）。锚点：基函数对 Hmisc `rcspline.eval`（真包，本轮新装）逐位、lm/logit 的 coef/se/F/p/LR 与曲线对 R `lm`/`glm`，且 R 侧用 `glm.control(epsilon=1e-14)` 紧收敛——默认 1e-8 停得太早，同一副数据 se 会差 7e-5，不是本库的错。口径与坑：`glm.glm_design(cols)` 吃的是「**行**」不是列（传列会 `X/y length mismatch` 进而被判 singular），本库自建 `rc_matrix` 转置；`get(矩阵, i, 默认)` 在两个编译后端会被推成 i64，改为下标取行。 | `rcs_backends.sh` |
| `nri.lume` | v0.1.0 | 模型增量价值（重分类与判别增益）：换模型/加指标后「到底有没有更准」的三件事分开给。① `nri_auc(y, p)` AUC + **DeLong** SE/CI 与 H0: AUC=0.5 的 z/p，底层 `nri_auc_raw` 暴露结构分量 v10/v01；② `nri_auc_diff(y, pa, pb)` **配对** DeLong 的 AUC 差（var(Δ)=var_a+var_b−2cov，同一批人两个模型不独立，看两个 CI 有没有重叠是错的）；③ `nri_cont(pa, pb, y)` 连续（category-free）NRI = (P↑|事件−P↓|事件)+(P↓|非事件−P↑|非事件)，并列计 0 但留在分母，SE = √[(p↑+p↓−e²)/n] 两组相加；④ `nri_cat(pa, pb, y, cuts)` 分类 NRI（默认 0.10/0.30，跨层即计入）加 ncat×ncat 重分类矩阵（行=老模型层、列=新模型层，事件/非事件各一份）；⑤ `nri_idi(pa, pb, y)` IDI = 判别斜率之差；⑥ `nri_calib(y, p, bins)` **秩**等例数分箱（并列同秩必同箱）的校准表 + Wilson 区间 + HL χ²（df=非空箱数−2，箱内 p̄ 必须是 0<p̄<1 才计入）；⑦ `nri_models(y, old_cols, new_cols, cuts, bins)` 一次给全（内部用 `glm` 拟合两个模型 + LR 检验）。不做 CSV/编码，输入一律数组；两模型必须在同一批完整病例上拟合、A ⊂ B，否则标 `degenerate`。锚点：NRI 两个口径对 **nricens::nribin**（`diff, cut=0` 与 `category, cut=c(0.1,0.3)`，连 Pr(Up\|Case)/Pr(Down\|Ctrl) 都逐位对齐）；AUC 与 CI 对 **pROC::roc(ci=TRUE)**、AUC 差对 **pROC::roc.test(delong)**；Wilson 对 **Hmisc::binconf**；IDI 与校准表按定义在 R 里重算（前者抓实现错不抓公式错）。两处实测坑：嵌套 map 里装 `map[]` 在两个编译后端取出来是空表（故分箱表改**平行数组** `bin_index/bin_n/bin_mean_pred/bin_obs/bin_lo/bin_hi`）；`let x = get(m, "k", {})` 不加 `: map` 注解会被推错类型、后续索引直接 `index read failed`。 | `nri_backends.sh` |
| `mixed.lume` | v0.1.0 | 线性混合模型（**随机截距**，REML / ML）：同一批人量了多次（随访、双眼、重复孔）时把「个体基线差异」从残差里分出来。入口：① `mx_groups(sid)` 按受试者归组；② `mx_fit(X, y, sid, mode)` 给 β / SE / t / p / CI / 完整 vcov / σ² / σ_b² / ICC / 对数似然，`mode` 取 `"reml"`（默认）或 `"ml"`；③ `mx_lrt(n2ll_full, p_full, n2ll_red, p_red)` 嵌套模型似然比（**只对同 mode 的两个拟合成立**）；④ `mx_blup(X, y, sid, beta, tau)` 个体随机截距的经验贝叶斯估计（条件均值，不是「真实基线」）；⑤ `mx_predict(beta, vcov, Xnew)` 固定效应预测 + SE（level 0）；⑥ `mx_neg2ll(X, y, sid, tau, mode)` 剖面似然，可画剖面图；⑦ `mx_icc_profile(..., level)` **ICC 的剖面似然区间** + delta 法 SE（引擎没有这一层）。方法：τ=σ_b²/σ² 一维参数化、σ² 解析剖面化（`r'V⁻¹r/(N−p)` 或 `/N`），逐受试者充分统计量（S/P/Py/sy/syy）算一次、内层 `V_i⁻¹=(I−cJ)/σ², c=τ/(1+τn_i)` 是**精确**式，外层对数网格 48 格 + 黄金分割 60 轮；REML 带 log\|X'V⁻¹X\| 惩罚、ML 不带，两者混用会让 LRT 反向。固定效应 t 的 df = 受试者数 − 参数个数（比 Satterthwaite/KR 保守，与 medical-stats 引擎同口径；nlme 默认给的是 N−p 或 containment df，别混着报）。只做随机截距（个体内相关按可交换）：随机斜率、AR(1)、异方差未实现；缺失按 MAR、只用观测行、不要求随访次数相同。锚点：点估计与 SE 对 **nlme::lme（random=~1\|id，REML/ML）**，并在 R 里按 `V_i=σ²(I+τJ)` 组矩阵**独立重写**剖面似然（`optimize(tol=1e-12)`）来钉 STATA 级数值——两条线互相印证到 1e-10；BLUP / predict 对 `ranef` / `Xβ`；LRT 对两个 ML 拟合的 −2logLik 之差。容差分两档并写明理由：剖面似然在极小点附近**是平的**（neg2ll~5e2、双精度噪声 1e-13、二阶导 12.7 → τ̂ 不确定度 ~1.3e-7），所以**公式类**（固定 τ 处的剖面值、τ×2 / τ÷4 处的剖面值）收 1e-11，**经优化器**的方差成分/SE/ICC 收到 1e-6~1e-7。库内不抛错：数据不足 / 共线 / 残差非正 → `ok:false` + `reason`。 | `mixed_backends.sh` |
| `mi.lume` | v0.1.0 | 多重插补（**MICE / FCS 链式方程**）+ Rubin 合并：某个化验/评分 10–30% 缺失时，直接完整案例分析会砍样本、也可能带进选择偏倚。输入是数组不是 CSV（`X` 数值矩阵 + `M` 0/1 观测掩码——lume 没有 nan，缺失必须显式表达，否则会被当 0 参与计算；这也让「结构性 0」与「缺失」不再混淆），目标模型由调用方在各份完整数据上自己跑。入口：① `mi_norm_q(p)` Φ⁻¹（Wichura **AS241/PPND16**，全定义域双精度）；② `mi_seed / mi_unif / mi_rnorm` 可复现 LCG（16807 模 2³¹−1，返回 `{s, v}`，同 seed 同结果）；③ `mi_mask_from(X, marker) / mi_mask_all(X) / mi_missing(M) / mi_start(X, M)` 掩码、缺失概览、链初值（缺失→该列观测均值）；④ `mi_impute_col(...)` 单列：**标准化后**的 OLS + N(0,σ²) 残差噪声，**0/1 列自动伯努利抽样**，共线变量逐个丢弃、训练行不足退回均值并标 `method:"mean"`；⑤ `mi_chain(...)` 一份完整数据（maxit 轮 × 逐列重抽）；⑥ `mi_reps(...)` m 份独立插补按行堆叠成 (m·n)×p（不吃三星数组）；⑦ `mi_pool / mi_pool_all` Rubin 合并：W / B / **T=W+(1+1/m)B** / **Barnard–Rubin** df / t / p / CI / **FMI λ** / RIV，B=0 退化完整数据 df、df_com 未知退化 ν_old；⑧ `mi_cc(X, M)` 完整病例子集供 listwise 对照。**与引擎的关键差异**：引擎在同一份插补里从第 2 轮起没把待插补格重置为缺失，`impute_column` 见格子已有值就返回空 fills，于是 `maxit>1` 静默空转（等效 1 轮）；本库每轮只按**原始掩码**取训练行、缺失格全部重抽，测试用 `maxit=1` 与 `maxit=2` 两套锚点分别钉住。锚点：在 R 里**独立重写整条链**（同一 LCG、`lm.fit`、同一抽样顺序），60 例 × 5 列 / 24 个缺失格（含 4 行双缺失，逼出「用已插补值当预测变量」）逐格对到 1e-9；Rubin 每个字段按 Rubin(1987)/Barnard–Rubin(1999) 公式在 R 里重算；Φ⁻¹ 对 `qnorm` 在 1e-16 / 1e-100 / 1e-300 处差 < 4e-15。只做连续 + 0/1 列，不做 PMM donor 匹配、不做多分类/有序插补，MNAR 下有偏（报告需写明 MAR、m、maxit）。库内不抛错：形状不符 / 全缺失列 / m<2 / 方差为 0 → `ok:false` + `reason`。 | `mi_backends.sh` |
| `robust.lume` | v0.1.1 | 稳健（三明治）方差：**HC0–HC3 + 聚类 CR0/CR1 + 过度离散 φ**。补的是「se 到底该信哪一个」这一层：GLM 的 model-based se 假设方差函数正确、观测独立，而多中心/重复测量/整群抽样的数据两条都不满足。本库**不拟合模型**，只接三样：设计矩阵 `X`、**工作权重** `ww = w(dμ/dη)²/V(μ)`（`rb_wglm` 给：gaussian→1、poisson→μ、binomial→μ(1−μ)）、**分数残差** `u = w(y−μ)(dμ/dη)/V(μ)`（canonical link 下就是 `w(y−μ)`，`rb_score` 给）；三明治 = `φ·A⁻¹(Σu²xx')A⁻¹`，与 `sandwich::estfun` 同口径。入口：`rb_bread` 面包、`rb_leverage` 帽子对角、`rb_scores` 逐观测分数、`rb_meat`（`hc0`/`hc1`=n/(n−p)/`hc2`=1/(1−h)/`hc3`=1/(1−h)²）、`rb_sandwich`、`rb_cluster`（`cr0`/`cr1`=×G/(G−1)×(n−1)/(n−p)，即 Stata `vce(cluster)` 默认）、`rb_se`、`rb_phi`（Pearson χ²/(n−p)、上尾过度离散检验，边界的 V(μ)=0 计入 `skipped` 不混进 χ²）、`rb_wald`（系数子集 χ² 与 F，df2 传 G−1）、`rb_table`（est/se/stat/p/CI，`z` 或 `t`）。**两处会静默算错的地方写进了头注**：① 最小二乘的 HC/聚类 **φ=1**（残差自带 σ²，再乘 φ̂ 是双计，se 会偏大 √φ）；② Poisson 的面包必须用**工作权重 μ**，拿 1 当权重等于按 OLS 算面包，数字看着正常但全错。锚点：HC0–HC3 对 `sandwich::vcovHC`（se 与 vcov 的 (1,1)(1,2)(2,2) 逐位对齐），聚类对 `vcovCL(HC0,cadjust=FALSE)` / `vcovCL(HC1,cadjust=TRUE)`（3.5e-18 级），poisson 的 φ/quasi se/cluster se 对 R 的紧收敛拟合（`epsilon=1e-14`——默认 1e-8 在这份数据上第 9 位就停，把默认值当锚点会判本库「错」）。已知边界：Poisson 段由面包导出的量收 1e-8，因为 R 自己两条路线（`vcov()` 的 QR 与 `solve(t(X)WX)`）就差 7.6e-10；非 canonical link（probit/cloglog）要自己造分数残差；`rb_wald` 只做线性假设。形状不符 / n≤p / 面包奇异 / G<2 → `ok:false` + `reason`。**v0.1.1 加了「外部面包」入口** `rb_sandwich_at(B, M)` 与 `rb_cluster_at(X, B, s, g, kind, phi)`：有序累积 logit、Cox、混合模型的面包不是某个权重向量的 X'WX（每个观测同时落在多个切点上），`rb_sandwich(X, ww, ...)` 那份 ww 在那儿没有对应物——这两条入口只做 `B M B` 与簇和，`rb_cluster` 退化为「算面包 + 委托」的薄包装；面包尺寸与 p 不符时 `ok:false` 而非静默算。 | `robust_backends.sh` |
| `ordinal.lume` | v0.1.0 | 有序累积 logit（**比例优势 / proportional odds**）回归：mRS、NYHA、Likert、TNM 分期这类**有序评级**结局不能当连续变量跑 OLS（等级间距没有意义），也不能拆成多个二分类（丢信息、各自为政）。模型 `P(Y≤k|x) = expit(θ_k − x'β)`，入口：`or_fit(X, y, J)`（`y` 取 1..J 的整数档，`J` 是档数）、`or_fit_named`、`or_cumprobs`（累积概率）、`or_probs`（各类别概率，行和=1）、`or_scores`（逐观测分数残差）、`or_bread_inv`（观测信息阵逆，主模型部分）、`or_po_test`（**平行线 LM 分数检验**）、`or_information` / `or_gradient` / `or_loglik`，拟合结果给 beta / theta / se / threshold_se / z / p / CI / `odds_ratio`=exp(β) / `or_high`=exp(−β) / loglik / null_loglik / lr_chi2 / lr_df / lr_p / AIC / iterations / monotone。**三条契约写进头注**：① **X 里不要放截距列**——阈值 θ 已经吸收位置，放常数列直接不可识别（与 `glm.lume` 的 `X[i][0]=1.0` 约定正相反，这是本库最容易被误用的一点）；② 阈值**不重参数化**（直接估 θ，与 `MASS::polr` 的 zeta 同尺度同符号），代价是迭代中可能出现阈值交叉，此时 `monotone:false` 且 `ok:false`，不给你负概率；③ 方向**双给**——β>0 是「x 越大越倾向低等级」，哪个方向"对"取决于结局编码，所以两个 OR 都给。推断走**解析梯度 + 解析观测信息阵**（ββ / βθ / θθ 三块，含相邻性约束），比引擎（`medical-stats/engine/ordinal.lume`，数值 Hessian + Levenberg 阻尼、每步 O(K²) 次似然求值）快一个量级且更准，25 个元素与 R 的数值 Hessian 相对偏差 ≤6e-6。**平行线检验用 LM 分数检验而不是 Brant**：扩展模型（每切点一套 β）在受限点上只求一次梯度与信息阵，`U'A⁻¹U ~ χ²((J−2)p)`；Brant 的统计量是方差差式、不保证半正定，强违反数据上实测 **−252.76**（负 χ²、p=1）没法报。与稳健方差组合走 `rb.rb_meat` + `rb.rb_sandwich_at` / `rb.rb_cluster_at`（累计模型的面包不是 X'WX，`rb_sandwich(X,ww,...)` 套不上；hc2/hc3 也不要——帽子阵不是 X(X'WX)⁻¹X' 这一支）。锚点：β/θ/se/logLik 对 `polr(reltol=1e-14)`（**参数容差只能收 1e-6**——polr 在默认 reltol=1e-6 下解处梯度还有 6e-4、即便收到 1e-14 也是 ~1e-6，所以更硬的锚点是「解处梯度 ≈0」与闭式空模型似然 Σn_k ln(n_k/n)）；概率对 `predict(type="probs")`；分数/面包/HC0/HC1/CR0/CR1 对 R 里按 (g_{k−1}−g_k)/π_k 独立手算的 B M B。退化：J<2、n<J+p、某档 0 例、类别越界、X/y 不等长 → `ok:false` + `reason`。 | `ordinal_backends.sh` |
| `paired.lume` | v0.1.0 | 配对设计（同一批对象的前后两列）：NIHSS 入院 vs 出院、MMSE vs MoCA、溶栓前后血压、同一样本两台仪器的读数。按独立样本处理会丢掉「同一个体」这条信息——差值方差通常远小于两组方差之和，df 从 n−1 涨到 2n−2，se 被抬大到本来显著的差异判不显著。四个检验分开给：① `pr_t(a, b, level)` 配对 t（d̄、s_d、se、t、df、双侧 p、**t 分位 CI**、**Cohen's dz = d̄/s_d**、中位数、零差值对数），t 分位走 `stats.stat_t_ppf`（随 df 变，小样本别用正态近似）；② `pr_wilcoxon(a, b, cc)` Wilcoxon 符号秩（W⁺/W⁻、期望 m(m+1)/4、方差 m(m+1)(2m+1)/24 − Σ(t³−t)/48、正态近似 p，`cc` 加连续性校正即 R 的 `correct=TRUE`）——差值偏态、有极端值、结局是等级（mRS）时用；③ `pr_sign(a, b)` 符号检验（**精确二项双侧 p**，按 R `binom.test` 的「sum of P(k) ≤ P(x)」定义，不是 2×单尾；另给正态近似）；④ `pr_mcnemar(a, b, cc)` 配对二分类（只看不一致对 b01/b10，χ² = (|b01−b10|−1)²/(b01+b10)、df=1，另给精确二项 p）——引擎没有这一项。**三条口径写进头注**：① d 一律 `a − b`，双侧 p 与符号无关但 d̄/CI/dz 会整个反号（想让「正值=好转」就把治疗后当 a）；② Wilcoxon 与符号检验**剔除 d=0 的对**（有效对数 m≠n，方差按 m 算），配对 t 保留；③ 精确二项 p 的定义决定结果，拿 2×单尾去对锚点会以为算错了。锚点：R 4.5.2 `t.test(paired=TRUE)`、`wilcox.test(exact=FALSE, correct=FALSE/TRUE)`、`binom.test`、`mcnemar.test(correct=TRUE/FALSE)`；数据 n=64 的整数 NIHSS 评分（大量并列 + 10 对零差值，逼出并列校正与零差值剔除两条路径），矩对 1e-12、p 值对 1e-8（不同分布实现的底噪）、CI 端点对 1e-9。退化：n<2、全零差值、s_d=0、m<5 告警、McNemar 非 0/1 编码或无不一致对 → `ok:false` + `reason`。 | `paired_backends.sh` |
| `psm.lume` | v0.1.0 | 倾向评分匹配（PSM）：观察性数据里「溶栓组 vs 未溶栓组」直接比会被适应证混杂带偏，PS e(x)=P(A=1|x) 把多维协变量压成一个数、再按它把两组配平。四步分开给：① `ps_scores(X, a)` 倾向评分（logistic 拟合值 + **logit(PS)**；距离一律在 logit 尺度上算——PS 挤在 (0,1) 里，用 PS 距离会把高/低风险端的邻居系统性压近）；② `ps_match(logit, a, ratio, caliper)` **1:ratio 最近邻、无放回、贪心**匹配（卡钳 = caliper×SD(logit PS|处理组)、处理组按 logit PS 降序先配最难的、并列取小下标、最多 ratio 个未用对照）；③ `ps_balance(X, a, t_idx, c_idx, names)` 逐协变量 **SMD 与方差比**（匹配前全样本 / 匹配后匹配样本，|SMD|<0.1 算均衡）；④ `ps_att(y, a, t_idx, c_idx, level)` 匹配样本的 **ATT**（配对差均数 + t 区间，ratio=1 用配对 SE、ratio>1 退化成两样本 SE 并在 `se_kind` 标 `"two_sample"`），同时给**粗差**与 `att_minus_crude`。与 `iptw.lume` 的分工写进头注：那边用权重（留全部观测，极值权重会把 ESS 掐小）、本库用匹配（只留配得上的子集）。**两套 SMD 口径别混**：本库连续变量用样本 SD（n−1）、0/1 变量用比例式 √((p_t(1−p_t)+p_c(1−p_c))/2)；`iptw.ipt_balance` 是加权均值 + 未加权 SD，两者差 O(1/n)。边界：推断**条件于匹配样本**、ATT≠ATE；未测混杂一概不管；PS 模型错了匹配跟着错；不校正匹配本身的不确定性（无 Abadie–Imbens）。锚点：PS/β 对 R `glm(binomial)`，匹配集合与距离对 **R 里按同一份规格独立重写的贪心匹配**（本机无 MatchIt，所以不是 MatchIt 的输出；规格与 MatchIt nearest 默认同向），SMD/方差比/ATT/SE 对 R 手算；n=200 卒中队列、1:1 得 67 对（11 个配不上）、1:2 得 100 条对（57 个处理者）。退化：只有一组（**拟合前就拦**，否则完美分离会给出无意义的 PS）、PS 常数、没有可配对照、匹配样本过小 → `ok:false` + `reason`。 | `psm_backends.sh` |
| `subgroup.lume` | v0.1.0 | 亚组分析 / 森林图：**亚组内效应 + 交互检验（P for interaction）**。临床问题「这个干预在不同人群里一样吗」，只在总体上看会把「某类有效、某类无效」抹平；但反过来逐行看 CI 也几乎必然看到某个亚组「不显著」——那不是交互。① 森林图行：`sg_effect_cont(y,a,g,level)` 连续结局的亚组内均数差（合并方差两样本 t + CI）、`sg_effect_bin(y,a,g,level)` 二分类结局的亚组内 OR（亚组内单变量 logistic + Wald CI，分离时该行 `estimable=0`）；② 交互检验：`sg_interact_cont(_adj)` 嵌套 OLS 的 F、`sg_interact_bin(_adj)` 嵌套 logistic 的似然比，一律是 **J−1 自由度的整体检验**，不是逐行比 CI；③ 配套：`sg_levels(g)` 水平枚举 + 例数、`sg_dummies(g, levels)` J−1 列哑变量（`levels[0]` 为参照）。**三条口径写进头注**：(a) 交互的尺度由模型定——连续 F 在加法尺度上问「MD 是否随亚组变」，logistic LRT 在乘法尺度上问「OR 是否随亚组变」，同一份数据两者可以一个 p=1e-5、一个 p=0.15（测试里就是这组数）；(b)「某亚组显著 / 某亚组不显著」不是交互，结论只能看整体检验；(c) 行效应**不校正**、`_adj` 的校正只进交互模型——故意的：行要能与「亚组内直接比较」对上，交互要能挡住混杂分布不均。退化：空列 / 长度不一致 / 只有 1 个水平（q=0）/ 嵌套模型奇异 → `ok:false`；单个水平不可估只把 `estimable[j]=0`，不让整表失败（森林图缺一行还能看）。锚点：R 4.5.2 `t.test(var.equal=TRUE)`、`lm` + `anova` 嵌套 F、`glm(binomial)` + `anova(test="Chisq")`；n=300、4 个亚组（75/86/68/71）、处理独立于亚组；连续 F=8.98（p=1.05e-05）、校正 age 后 F=8.50、二分 LRT χ²=5.39（p=0.145）。129 条断言。**没有**做的：多重比较校正（亚组数多时会假阳性，`stats.stat_bh` 可自己接）、随机效应 / 贝叶斯收缩（少样本亚组更稳）、阈值效应与趋势检验（把 g 当单列连续变量传给 `sg_interact_cont` 即可）。 | `subgroup_backends.sh` |
| `pcor.lume` | v0.1.0 | 偏相关 / 半偏相关：**控制一组协变量后，两个连续变量还剩多少关系**。`pc_corr(x, y)` 零阶 Pearson；`pc_partial(x, y, C, level)` 偏相关——x、y 各自被 C 解释掉之后，两份残差的相关，实现上**走矩逆而不是真的求残差**：listwise 后算相关矩阵 R，`P = R⁻¹`，`r = −P_xy/√(P_xx·P_yy)`；`pc_semipartial(x, y, C, level)` 半偏——只把 x 净化，y 保留全部方差，含义是「x 里 C 还没拿走的那部分，对 y 的增量」，正好等于 `lm(y ~ C + x)` 里 x 的标准化系数；`pc_from_corr(R, i, j, k, level)` 从别人给的相关矩阵直接算（没有原始数据也能复核）；`pc_corr_test(r, n, k)` / `pc_corr_ci(r, n, k, level)` 单独给 t/p 与 Fisher z 区间。**三处写错就静默出错的地方钉在头注**：(a) 半偏的分母**不是** `P` 的元素——`S = A11 − A12·R_CC⁻¹·A21`（Schur 补）才是「y 扣掉 C 之后」的方差块，`sr = S_12/√S_11`；写成 `pr/√P_yy` 或 `pr·√P_yy` 都差在 1e-2 量级（测试留了断言把这两个错法钉住）；(b) 自由度 `df = n − k − 2`，而 Fisher z 的 SE 是 `1/√(n − k − 3)`——两个「减号后面」不一样，不是笔误；(c) 奇异控制块（常数变量、完全共线的两列）在**求逆前**判掉返回 `ok:false`，不走 `linalg.mat_inv`——那个函数对奇异矩阵是除零、会直接把整个脚本打断。listwise 口径：NaN 与 ≥1e300 的哨兵都算缺失，任一行缺就整行丢，`n` 回传实际保留数。锚点（R 4.5.2，n=180 卒中队列，x=MMSE、y=梗死体积 ml、控制 age/edu）：零阶 r=−0.2367；偏 k=2 r=−0.2450（df=176、t=−3.3529、p=9.79e−4、CI −0.3785..−0.1016）；k=3（+sex）r=−0.2618；半偏 sr=−0.2429。**两条独立路线交叉验证**：残差路线（`glm` 拟合 x~C、y~C 取 `resid_pearson` 再相关）与「`glm(y ~ C + x)` 里 x 系数的 t」，都对到 1e-10。退化：n<4 / k≥n−2 / 控制块奇异 / 变量常数 / 三个数组长度不一致 → `ok:false` + `reason`，库内不抛错。明说没做的：Spearman/Kendall 的偏相关、大矩阵的 C 快路径（现在 `pc_inv` 是纯 Gauss-Jordan）、缺失值多重插补（要补齐先过 `mi.lume`）。 | `pcor_backends.sh` |
| `bland.lume` | v0.1.0 | Bland–Altman 一致性：**两台设备 / 两种测量方法 / 两个评估者能不能互换**。配对 t 只答「有没有系统偏倚」，答不了「个体层面差多少」；本库一次给齐四件：`ba_pairs` 均值轴/差值轴（差值固定 `d = a − b`，a 是参照方法——换顺序只翻符号，所以不提供 swap，避免 bias 符号被读反）、`ba_bias` 偏倚 + 配对 t 的 95%CI、`ba_loa` 一致性界限 bias ± **1.96**·SD 以及**界限自己的** 95%CI（SE ≈ √(3·SD²/n)）和落在带外的比例、`ba_prop_bias` 比例偏倚（差值对均值的 OLS，斜率显著≠0 说明差值随测量水平变）。另有三件补充：`ba_hetero`（|差值| 与水平的 Spearman，方差随水平变大也是固定 LoA 失效）、`ba_nonparam`（2.5/97.5 百分位 LoA）、`ba_pct`（100·d/mean 口径，测量值跨数量级时用）。`ba_report` 一次给全，某一块不成立只丢那一块并在 `missing` 里列名，**不让「缺字段」被误读成「值是 0」**。三处口径钉在头注：① LoA 乘数恒为 1.96（Bland & Altman 惯例），`level` 只控制 bias 与各界限的 CI，那里用 t 分位；② 两条界限的 CI 是**分别**给的、不是联合区间，SE √(3·SD²/n) 是一阶近似，样本小时偏窄——判「是否落在临床可接受范围」要拿更宽的一端比；③ 百分比口径在任何一个 |mean| < 1e-6 时**整块**放弃（不是逐行丢）。锚点（R 4.5.2，n=120 参考法 vs 便携设备，数据故意同时带系统偏倚 + 比例偏倚 + 异方差）：bias −1.4769（SD 0.3836、t −42.18、CI −1.5462..−1.4076）、LoA −2.2287..−0.7252（loa_se 0.0606、带外 6 例 = 5%）、斜率 −0.0783（p 2.84e−5）、ρ 0.2932（p 0.00115）、非参数 LoA −2.202/−0.817、百分比 bias −22.57%；斜率与 t 另用 `glm(d ~ 1 + m)` 交叉验证到 1e-10。退化：长度不等 / n<3 / level 不在 (0.5,1) / 差值全同（LoA 退化成一条线，仍给 bias）/ 均值轴恒定（斜率无定义）/ |mean|≈0（百分比块放弃）→ 对应函数 `ok:false` + `reason`。明说没做的：LoA 的联合置信带（Bland–Altman 2007 的方法）、重复测量的方差分解、与回归模型的偏差校正（那是 `agreement.lume` 的 ICC 路线）。 | `bland_backends.sh` |
| `kmeans.lume` | v0.1.0 | K-means 聚类（Lloyd）：**把患者按一组指标切成表型，再问这些表型在结局上是否不同**。本库只管「切开」，不解释为什么。`km_standardize`（逐列 z-score、样本 SD、SD≈0 的列给 0）、`km_fit`（确定性播种 + Lloyd 迭代 → 标签、标准化/原始两套簇心、各簇计数、inertia、轮数、converged）、`km_silhouette`（s=(b−a)/max(a,b)，整体 + 每簇 + 计数）、`km_ari`（对标签置换不变的划分一致性）、`km_inertia` / `km_total_ss`（独立复核与分母）。三处刻意的取舍写在头注：① **初始簇心取前 k 行**（不用 k-means++、不用随机种子）——代价是结果依赖行序，换来的是同一份数据每次同样的划分、可复现、三后端能逐字节比对；② 空簇保持上一轮簇心不动（不删簇、不重播种），`counts[c]=0` 且该簇轮廓系数无定义；③ 轮廓系数本库**总是精确算** O(n²)，引擎在 n>300 时会按簇等距抽 300 点估算——抽样策略该由调用方决定，不该藏在统计函数里。另有三句「别误用」：k 不能由本库选（肘部/轮廓只是线索，选 k 要结合临床可解释性）；轮廓系数需要 ≥2 个非空簇，否则 `ok:false`；标准化会压低方差大的指标的相对权重，要加权就在调用前自己缩放过。锚点（R 4.5.2，n=150 三团二维：收缩压/血糖；R 侧按同一条规格独立重写 Lloyd，因为 R 的 `kmeans()` 默认 k-means++ 随机播种对不齐）：5 轮→10 轮收敛、每簇 51/53/46、inertia 52.4165（占总平方和 298 的 17.59%）、轮廓系数 0.5251（各簇 0.5298/0.4823/0.5694）、与真实分组的 ARI 0.9216。恒等式断言：Σz² = (n−1)·p 精确成立、簇间平方和为正、每簇轮廓按计数加权回到整体均值。退化：k<2 / k>n / max_iter<1 / ragged 行 / 行数<2 / 标签越界 / 只有一个非空簇 → `ok:false` + `reason`；`max_iter=1` 时 `converged=false`（第 2 轮才有「分配不变」的判定）。明说没做的：k-means++ / 多种子重启选最优、GMM / 层次聚类、簇的稳定性（bootstrap Jaccard）。 | `kmeans_backends.sh` |
| `diag.lume` | v0.1.0 | OLS 回归诊断：**β 有 SE 还不够，模型能不能信要看这几个量**。`dg_ols`（正规方程 β/SSE/MSE/R²/残差）、`dg_leverage`（帽子矩阵对角 h_ii，附均值 p/n 与 2p/n 参考线）、`dg_std_resid`（内学生化残差 r_i/(σ√(1−h_i))，即 R 的 `rstandard`）、`dg_cooks`（D_i = r_i²/(p·MSE)·h_i/(1−h_i)²，附 >0.5 / >1 的计数与 argmax）、`dg_durbin_watson`（≈2 无自相关）、`dg_breusch_pagan`（aux 回归 resid² ~ X，LM=n·R² ~ χ²(p−1)）、`dg_vif`（VIF=1/(1−R²_j)），外加 `dg_report` 一次给全。四处口径与坑写进头注：① **X 要自己带截距列**（与 `glm` 一致），只有 `dg_vif` 收不带截距的预测变量矩阵（对截距回归的 R² 没有意义）；② 正规方程在病态设计下比 QR 丢精度，量级差 10⁶ 以上先标准化；③ Cook 的 p 是**含截距**的列数，D 是样本内量，不同 n 之间别直接比大小；④ BP 一律用**经典**形式（aux 用原始 resid²，不是 studentized），与 `lmtest::bptest` 会差一点；⑤ 精确拟合时 MSE 只剩浮点噪声而不是 0，所以 `dg_cooks` **不会**报错，但比值已无意义——判据要看 MSE。`dg_report` 沿用 `bland` 的 `missing` 约定：某块退化就只丢那一块并列出名字。锚点（R 4.5.2，n=160，y=出院 mRS，预测 age/NIHSS/血糖；VIF 与 BP 在 R 侧按同一定义手算，本机无 car/lmtest）：β=[−2.9049, 0.03634, 0.13468, 0.18701]、R²=0.37942、MSE=1.09487、h_max=0.10343（Σh=4 精确成立）、rstandard 首两个 −0.28165/2.61703、Cook 最大 0.06294（第 138 行）、DW=2.05992、BP LM=0.18585（p=0.97984）、VIF 1.0223/1.0125/1.0349；β 另用 `glm` 的 IRLS 交叉验证到 1e-8，残差正交性 X'r=0 到 1e-8。退化：长度不一致 / n≤p / 完全共线（**求逆前**判掉，不除零）/ DW 残差<3 / BP 只有截距 → `ok:false` + `reason`；VIF 单变量恒为 1、完全共线给 1e12 哨兵。明说没做的：加权最小二乘与稳健 SE（那是 `robust.lume`）、DW 的精确 p 表、Box–Cox / 影响点的自动处置建议。 | `diag_backends.sh` |
| `qc.lume` | v0.1.0 | 数据质量体检（纯数版）：**建模之前先知道这张表有多脏**。`qc_missing_count` / `qc_valid`（缺失哨兵口径）、`qc_fences`（Tukey 围栏，R-7 分位）、`qc_outliers`（离群个数 + 值 + **1 起行号**）、`qc_profile`（一列全量画像：缺失/分布/围栏/离群）、`qc_duplicate_rows`（完全重复行数 + 第一个重复行行号）、`qc_report`（多列 + 重复行一次算完）。口径与边界写进头注：① 缺失用**哨兵** 1e308 表示，判定阈值 `|x| > 1e300`——哨兵写歪一点（1e301/1e307/1e308）都能认出来，但 `1e99` 这种少写一位的**认不出来**，导入层必须写 1e308；② 离群是 Tukey fences（< Q1−1.5·IQR 或 > Q3+1.5·IQR），**IQR = 0 时不判离群**（常数列上任何非众数值都会被判成离群，那是噪声不是信号），此时围栏退化成 Q1/Q3 并置 `degenerate`；③ 重复行是逐元素精确相等，两行都缺同一列也算重复；④ 重复检测是 O(n²)（数值侧没有哈希），上千行就慢——体检本来就该在建模前的小表上做。锚点（R 4.5.2，n=200，血糖/年龄/NIHSS，故意做脏）：血糖 2 缺 3 个围栏外（围栏 1.31595 / 10.78607，Q1 4.86724、Q3 7.23478）、年龄 1 缺 6 个围栏外、NIHSS 1 个 48 分；第 10 行复制到 61/121/152 → dups 3、unique 197、first_dup 61，**而复制出来的年龄 103.11 因此被算成 4 个离群**——重复行与离群各自数一遍是这份报告最容易被误读的地方，测试把这条写死。交叉验证：mean/median/sd/Q1/Q3 与 `stats` 逐位相同（同一把尺子）、Σ(x−mean)=0、离群与非离群计数守恒、每个列出的离群值都确实在围栏外、第 61 行与第 10 行逐元素相等。退化：空列 / 仅 1 个可用值 / 参差行 / 空表 / 列名数量不符 → `ok:false` + `reason`；整表体检里某一列不可用只让那一列失败并进 `unusable`，不让整份报告作废。明说没做的：**混型列检测**（`"12abc"` 能不能解析成数字是 CSV 层的事，纯数接口看不见）、缺失机制判断（MCAR/MAR）、离群值的处置建议。 | `qc_backends.sh` |
| `epi.lume` | v0.1.0 | 率的流行病学口径：**临床上最常见的两种比较都不是「两组均值差」**。`epi_trend_ar`（Cochran–Armitage 趋势检验：分层比例 × 有序分值）、`epi_rate_ci`（Poisson 率精确 CI，chi-square 法）、`epi_rate_ratio`（两率 RR，Katz 对数 CI）、`epi_smr`（O/E 与精确 CI）、`epi_std_direct`（直接标准化率 + 粗率 + SR）、`epi_std_indirect`（间接标准化 → 期望数 / SMR / 调整率）。口径与坑写进头注：① 趋势检验的**分值要事先定**（年龄中位数、剂量等级），等宽分类用序号即可，但 `<40 / 40–59 / 60+` 这种不等宽分类用序号等于假设等距，这一步错了结论会反；② 它只答「有没有线性趋势」，答不了「第 3 层和第 4 层差多少」；③ 率区间与 SMR 区间走 chi-square 法，与 `poisson.test()` 逐位一致，O=0 时下限给 0；④ RR 的 CI 是 Katz 对数近似，**两组都必须有事件**，0 事件要走精确条件法——本库直接失败，不给假装宽一点的正态区间；⑤ 直接标准化的 SE 用**层内二项方差**，只适合患病率/比例，发病率（人年）要用 Poisson 口径；⑥ 标准化率只在**同一套权重**下可比，换权重结论就会变。锚点（R 4.5.2，base 包）：趋势 χ² 254.51372800836148 / p 2.6942674814396038e-57 / z 15.953486390390065（5 层年龄，患病 120/210/340/300/180）；率 47/1200 → CI 0.0287782~0.0520834；RR 1.50139（CI 0.94968~2.37361）；SMR 62/48.3 = 1.28364（CI 0.98416~1.64557）；直接标准化 0.243333（SE 0.013148，粗率 0.238095，SR 1.022）；间接标准化期望 200、SMR 1.25、调整率 0.238095。恒等式：χ²=z²、p 与 `stat_chisq_p` 一致、区间包含点估计、95% 比 90% 宽、直接标准化等于 Σw·r/Σw、等权时退化成各层等权平均（不等于粗率）、调整率 = SMR × 参照总率、RR 交换两组取倒数。退化：长度不符 / 层数 <2 / 总数为 0 / 事件超总数 / 分值全同 / 各层比例相同 / 暴露为 0 / level ∉ (0,1) / 负权重 / 权重全 0 / 参照率越界 / 期望数为 0 → `ok:false` + `reason`。明说没做的：精确条件 RR（0 事件）、人年口径的直接标准化、年龄结构分解（Kitagawa）、以及任何「标准化之后就能跨研究比」的暗示。 | `epi_backends.sh` |
| `shape.lume` | v0.1.0 | 分布形状：**mean + sd 只描述位置和宽度，t 检验/正态 CI/Pearson 相关都默认对称**。`shp_skew`（偏度 G1 无偏版 + 偏倚版 g1 + SE/z/p）、`shp_kurt`（峰度 G2 超额 + g2 + SE/z/p）、`shp_jarque_bera`（偏度 + 峰度联合检验，χ²(2)）、`shp_hist`（等宽分箱，返回 edges/counts）、`shp_report`（一次给全，失败块进 `dropped`）。口径与坑写进头注：① 中心矩用**两遍算法**（先 mean 再 Σ(x−mean)^k/n），不走 E[x²]−E[x]²——血糖都在 6.x 那档时单遍式子会把高阶矩算飞（测试里用 +1e6 平移专门盯这条）；② 偏度/峰度给**无偏版**，与 SPSS / `psych::skew(type=2)` 一致，注意 **psych 默认 type=3 不是这个口径**（用 n−1 版方差，偏度系统性偏小：本测试数据 1.335 变 0.815）；③ SE 公式假设正态总体，所以「z = G1/SE」检验的是「总体偏度为 0」，n 大时 0.2 的偏度也显著——p 不是效应量；④ JB 用无偏 G1/G2，n<50 时偏保守；⑤ 直方图等宽、左闭右开、**末箱含 max**，箱数由调用方给（Sturges / FD 各有用处，选箱数是展示决策）。锚点（R 4.5.2 + psych type=2）：A 组 n=120 右偏 → G1 1.3347489677852906（SE 0.2208785，z 6.0429，p 1.51e−09）、G2 4.0819480777519903（SE 0.4383305，z 9.3125）、JB 118.9425966873938（p 1.49e−26）；B 组 n=60 正态 → JB 2.9948386258927275（p 0.2237，不显著）；直方图 5 箱计数 13/77/23/6/1、4 箱 30/75/13/2。恒等式：G1 = g1√(n(n−1))/(n−2)、G2 = ((n+1)g2+6)(n−1)/((n−2)(n−3))、JB = n/6(G1²+G2²/4)、平移与倍数不变（偏度/峰度无量纲）、对称数据 G1≈0、输入倒序结果不变、分箱计数和 = n、edges[0]=lo、edges[k]=hi、宽×箱数 = 极差。退化：n<3（偏度）/ n<4（峰度、JB）/ 常数列 / nbins<1 / nbins>1000 / hist 只有 1 个值 → `ok:false` + `reason`。明说没做的：Shapiro–Wilk、D'Agostino K²、偏度的 bootstrap CI、多峰检验，以及任何「不显著所以数据正态」的暗示（不显著只说明证据不足）。 | `shape_backends.sh` |
| `freq.lume` | v0.1.0 | 分类列：频次 / 列联表 / **χ² 到底能不能用**。`fq_counts`（计数 + 占比 + 众数 + 熵，含没出现过的水平留 0 计数）、`fq_table`（交叉计数 + 行/列边际）、`fq_crosstab`（χ² + Cochran 前提检查）。分类变量用**整数码 0..k−1** 进出，码值到标签的映射由调用方保存（字符串切分属于 CSV 层）。口径：① `pct` 以有效码值个数为分母（缺失先由调用方剔）；熵是自然对数（H = −Σp·ln p，`h_norm = H/ln k`，k=1 时给 0 而不是 0/0）；② χ² **不做连续性校正**，对齐 `chisq.test(correct=FALSE)`——2×2 想用 Yates 请走`stats.stat_chisq_2x2(..., true)`，本库刻意不给两套；③ 重点是 `verdict` 而不是 p 值：`ok`（所有格子期望 ≥5）/ `caution`（有格子 <5，但无 <1 且 <5 的格子 ≤20%）/ `invalid`（有格子 <1 或 <5 超过 20%，χ² 的 p 值不可解释）；`caution` 不是「放心用」，是「结论要打折、最好报精确法或合并类别」；2×2 且任何格子 <5 时额外给 `fisher_advised`；④ 给了 `k` 才能把「从来没出现的水平」留成 0 计数——那个 0 往往是最有信息量的格子。锚点（R 4.5.2）：n=200 严重度 0–3 → 频次 75/59/45/21、熵 1.3002118618604517、h_norm 0.9379046；4×2 表 [[69,6],[45,14],[21,24],[7,14]] → χ² 44.270846195426991（df 3，p 1.32e−09，最小期望 6.09，verdict ok）；sparse 3×3（n=9）→ χ² 4.6、最小期望 0.2222、9/9 格 <5、4 格 <1 → invalid；caution 3×3（n=87）→ χ² 13.735350105468951、最小期望 4.9655、1 格 <5、11.1% → caution；2×2 [[30,10],[12,25]] → χ² 14.047297297297304（无 Yates；R 默认 Yates 12.3829，差值断言 ≥1e-3）。恒等式：占比和 = 1、计数和 = n、h_norm = H/ln k 且 ≤1、行/列边际和 = n、转置后 χ²/p 不变、χ²/p 与 `stats.stat_chisq_table` 逐位相同。退化：k<1 / 空列 / 码值越界 / 长度不符 / ka 或 kb <2 → `ok:false` + `reason`；零列 → invalid。明说没做的：Fisher 精确（2×2 用 `stat_fisher_2x2`）、Fisher–Freeman–Halton、Cramér's V、多重比较校正，以及「p 显著 = 关联强」的任何暗示。 | `freq_backends.sh` |
| `hcse.lume` | v0.1.0 | OLS 的**异方差与聚类稳健协方差**——`glm`/`diag` 给的是同方差 SE，残差一随自变量放大（收入、剂量、住院天数）就偏小，t 虚高、CI 偏窄。`hc_vcov(X, y, kind)` 支持 `classical` / `HC0` / `HC1` / `HC2` / `HC3`，`hc_vcov_cluster(X, y, cluster, kind)` 支持 `CR0` / `CR1`，`hc_wald_slopes(beta, vcov)` 给斜率联合 Wald。三者都是 sandwich：V = (X\'X)⁻¹·meat·(X\'X)⁻¹，meat 分别为 Σu_i²x_ix_i\'（HC0）、乘 n/(n−p)（HC1，Stata 的 robust）、Σu_i²/(1−h_i)（HC2）、Σu_i²/(1−h_i)²（HC3）、Σ_g s_gs_g\' 且 s_g = Σ_{i∈g}u_ix_i（CR0）、再乘 G/(G−1)·(n−1)/(n−p)（CR1，`sandwich::vcovCL` 默认）。**选哪个**：只有异方差 → HC1；有高杠杆点 → HC3（HC2/HC3 的 1/(1−h) 权重在 h→1 时爆炸不是 bug，是提醒你这个点单独决定了一个系数）；成团相关 → CR1，且聚类层级要选暴露发生的那一层，不是随便一列 ID。口径：① X **自带截距列**，与 `glm`/`diag` 一致；② p 值用 t(n−p) 双侧（对齐 `lmtest::coeftest`），但 **Wald 联合检验用 χ²(k) 不是 F**（`lmtest::waldtest` 默认给 F，两者别混报）；③ 聚类 p 值这里仍用 t(n−p)，Cameron–Miller 建议 G 少（<30 左右）时用 t(G−1)，本库只做点估计与 SE；④ HC2/HC3 依赖杠杆 h，而 h 只由 X 决定——同设计内可比，跨设计不可比；⑤ 稳健 SE 只修方差、不修函数形式：遗漏变量、非线性、内生性它一概不管，换个 SE 就宣称「稳健」是这套方法最常见的误用。锚点（R 4.5.2 + sandwich）：n=60、X=[1,x1,x2,x3]、误差方差随 |x1| 与 x2 增长、8 个不平衡簇；classical SE 0.7409150950691934/0.2676472877344529/0.22722007375706008/0.24693379122567219，HC0 SE 0.71929310644210687/0.2904303795493498/0.21041780285303865/0.24492537748069537，HC1/HC2/HC3 的 se[1] 0.30062400347060148/0.30715360680678083/0.32513402862657759，vcovHC[1,1] 0.084349805365179401、HC3 的 0.10571213657094819；Wald HC0 120.3784887415452 / HC3 98.450370103233212 / classical 102.68810332720831；CR0/CR1 的 se[1] 0.40379065694097022/0.44308212679874348、se[3] 0.1596129158666402/0.17514429571627904；t(HC1,x1) 3.8743499303311051、p 0.00028251939518465969（df 56）。恒等式：HC1 = HC0·n/(n−p)、HC3 ≥ HC2 ≥ HC0（对角）、V 对称、CR1 = CR0·G/(G−1)·(n−1)/(n−p)、簇 ID 重新编号（不要求 0..G−1）结果不变、classical = MSE·(X\'X)⁻¹。退化：kind 拼错 / cluster 长度不符 / 只有 1 个簇 / 共线设计（`dg_ols` 软失败）→ `ok:false` + `reason`。明说没做的：Driscoll–Kraay、双向聚类、面板 HAC、bootstrapped SE、任意线性约束的 Wald（只给「斜率全为零」）。 | `hcse_backends.sh` |
| `complex.lume` | v0.1.0 | 复数四则、模/辐角、指数/对数/幂/三角（`[Re, Im]` 表示） | `complex_backends.sh` |
| `sig.lume` | 0.1.0 | 卷积、FIR、滑动平均、DFT / IDFT、基 2 FFT（`dft`/`idft` 复用 `complex.cmul`） | `sig_backends.sh` |
| `graph.lume` | 0.1.0 | BFS / DFS、最短路、最小生成树 | `graph_backends.sh` |
| `ml.lume` | v0.4.1 | AI / 机器学习：向量化激活（sigmoid/tanh/gelu/swish/leaky_relu/softplus）、损失（mse/mae/bce/cce）、正规方程线性回归与岭回归、PCA（基于 `linalg.mat_svd`）、单头 / 多头注意力、表格 Q-learning、GMM-EM；**深度学习构件（v0.3.0）**：L1/L2 范数、层归一化、批归一化（训练/推理）、Dropout、Conv1d/Conv2d、RNN/GRU 单元及序列前向；**优化器与反向（v0.4.0）**：vanilla SGD / SGD+momentum / Adam、embedding 查表与稀疏梯度、softmax 交叉熵损失与梯度，并配 `examples/dl_train_demo.lume` 纯 .lume 训练循环；以及 kNN / k-means / 逻辑回归 / 感知机 / 朴素贝叶斯 / MLP 反向传播；**v0.4.1（2026-11-11）** mat_mul 全部接线 `blas.mat_mul`（墙 3·C kernel 12×：attention / 正规方程 / PCA 自动提速·linalg 保留供 mat_transpose/mat_scale） | `ml_backends.sh` |
| `pinn.lume` | v0.3.0 | 物理信息神经网络（PINN）：前向模式自动微分（Taylor 二阶 dual numbers）**对网络输入求导**（∂u/∂x_j·∂²u/∂x_j²·Jacobian）、热方程 PDE 残差（解析导数）；**训练闭环（v0.2.0）**：PINN 损失（内部残差 + 初始 + 边界）、Adam 训练；**反向传播（v0.3.0）**：对权重解析梯度（伴随 dual 反扫·无磁带分配），梯度步实测 ~8× 提速（demo 全程 10s→1.3s 编译 / 4.5min→19s 解释器），解析 vs 数值梯度互证 ~1e-11、Python 独立复算逐位吻合；`pinn_grad_fd`（中心差分）保留作验证 oracle；配 `examples/pinn_demo.lume`（AD vs 中心差分自检·机器精度一致）与 `examples/pinn_train_demo.lume`（训练闭环：PINN vs 精确解 vs `pde.lume` 有限差分三方对照） | `pinn_backends.sh` |

> `approval.lume` / `domains.lume` / `identity.lume` / `peer.lume` 是宿主
> 业务侧库，不属于科学计算算法层，故不列。
>
> 本机工具链只带运行期 `libLLVM-23.dll`，缺 `llvm-config`、`llvm-c` 头文件
> 与导入库，故 `HAVE_LIBLLVM=0`，`*_backends.sh` 会打印
> `ok <name>: interp/text identical (llvm skipped)`——即只验证了解释器与
> 文本 IR 两腿，不表示 LLVM 腿已验证。装好完整 LLVM 开发包后以
> `make LLVM_CONFIG=<llvm-config 路径>` 重建即可启用第三腿。

实现时反复踩到的 lume 语义边界（写新库前建议先读）：

- `let` 是函数作用域：同一函数内各循环变量必须唯一；`for-init` 不可遮蔽
  外层局部绑定。内置名（如 `ic` / `pi`）**现在可以**作循环变量（P1-3 修复：
  内置符号独立成最外层 scope，经典 for 的 init 绑定三后端都是循环私有），
  但为避免与后续读内置值混淆，给循环变量加前缀仍是好习惯。
- 数组/矩阵**不能原地索引赋值**，值语义下要用 `push` 整体重建。
- 从 `[]` 循环 `push` 构造的数组、以及绑定本地函数返回值的 `let`，在文本
  后端常被推成 `?[]` 或推不出类型，需显式标注 `let out: float[] = [];`。
- `/` 恒为浮点除法（`17/2 = 8.5`），整数尺寸链要用 `* 1.0` 或循环计数。

---

## 命令行开关

```
bin/lume-core [选项] <脚本.lume>
  --check          只解析 + 类型检查,不执行
  --dump           打印 AST
  --compile        编译到原生二进制(默认;走 libLLVM)
  --compile-llvm   强制走 libLLVM 后端
  --compile-text   强制走手写 IR 文本后端(不依赖 libLLVM)
  --no-fs          禁用文件读写
  --no-net         禁用所有 http_* 内建(等价于 LUME_NO_NET=1)
  --no-pass        跳过优化 pass(有些 LLVM 版本在这步会崩)
```

`--check` 会静态扫描入口脚本顶层:若声明了 `route`/`server`/`tool`/`verbs`
等服务端入口,却没有顶层 `run()` 调用,会在 stderr 打印一条 warning(P20-3)。
warning 不改变退出码(仍是 0),所以只声明路由、由 importer 调用的库文件照常通过;
真正执行时用的是同一套判定:只有这种"声明了入口却没 `run()`"的脚本才会打印
`note: script completed without run()`,纯计算脚本两端都静默。

没装 `llvm-config` 时 `HAVE_LLVM` 关着,`make` 只产出解释器那条路
(细节见 [NATIVE.md](NATIVE.md))。

---

## 测试

```bash
make test    # parity 检查 + 解释器单测 + 加密单测 + 两个原生后端 + 一致性
make asan    # ASan/UBSan 版单测(LSan 检测泄漏,目标是 SUMMARY: 0 byte)
make check   # 对自带示例逐个 --check
```

单测在 `tests/smoke.c` 与 `tests/test-crypt.lume`。http 用例(SSRF 闸门、
`--no-net` 总闸)是**离线可判定**的,CI 无网也能跑。

> 🔴 `make test` 依赖 `tests/smoke-bin`,而这个二进制在 agent-httpd 摘除那一步
> **漏了构建规则**:`test:` 里引用它、却从来没人编译它,于是单测一直在跑磁盘上
> 上一次留下的旧二进制。规则已补(`CORE_OBJS` + `build/tests`)。以后改
> `tests/smoke.c` 先 `make tests/smoke-bin` 再跑,别拿旧二进制的结果当数。

---

## 不承诺什么

这一节写的是**边界**, 不是缺陷清单。配合 [README.md](../README.md) 开头的
两树对照表一起读。

- **宿主专属内建一概没有。** 本树摘掉了 `bridge.c` / `iquest.*` /
  `builtins_sql.c`, 换成 78 行的 `bridge_stub.c` —— 它的 `bridge_run()` 直接
  `exit(2)`。宿主的 VS Code 语法扩展会把 `sql_query` / `sql_schema` /
  `sql_tables` / `sql_write` / `recall` / `remember` / `skill-run` /
  `discovery_endpoints` 那一组高亮成内建函数, 那些是 host-only。**本树的可用内
  建以本文档上面的清单为唯一准绳**, 清单之外的一律不存在 —— 不是「有但行为不
  同」, 是根本没有。写脚本前先对着清单确认名字。
  (顺带: 拿一个不存在的名字调用时, 报错并不是 "unknown function", 而是 parser
  层的 "expected ;, got identifier" —— 位置会跳到下一行, 别照着行号找。)
- **标准库依旧偏薄。** 常用的排序(`sort`)、字符串切分/拼接(`split`/`join`)、
  正则(`str_match`/`regex`, POSIX ERE)、JSON 双向(`json` 序列化/解析)、
  全精度数字格式化(`num_str`)、随机数(`rand_*` 一族 + `seed`/`shuffle`)已在;
  压缩自 2026-12-05 起也有了(`inflate_raw` / `inflate` / `inflate_gzip` /
  `deflate_raw` / `deflate_gzip`, 解释器专属, Windows 构建里「存在但调用即报错」,
  见 [CAPABILITIES.md](CAPABILITIES.md));仍没有哈希表字面量之外的容器
  (集合/优先队列)与日期算术(只有 `strftime` 格式化)。
- **语言规格刚起步,覆盖面还不全。** [SPEC.md](SPEC.md) 是规范性文档(写「是什么」而非
  「怎么实现」), 已覆盖数值类型、求值顺序、类型系统与成员访问、`Result`/`?`、**控制流与
  闭包**、**内建函数逐个的参数序/返回类型/静默失败等边界**（名字清单以
  `src/typecheck.c` 的 `LUME_BUILTIN_NAMES` 为准，见 SPEC §6.0）、模块、三后端一致性。
  **尚未覆盖**:模块边界的运行时细节、部分内建的错误路径全集、以及任何资源上限承诺。
  规范之外的行为仍以实现为准: 破坏性变更会进 CHANGELOG, 但不预告。
- **别在循环里 `push` 被迭代的那个列表。** 两个原生后端会**无限循环并被 OOM 杀掉**
  (退出码 137), 解释器是对的。见 [SPEC.md §8.1](SPEC.md#81-已知缺口) 第 5 条。
- **闭包只用「无捕获」子集。** `let f = (x) => x * 2` 这类 lambda 三后端都能编译执行，
  也能传给 `map` / `filter` / `reduce`；尾随闭包 `f(args) { |x| body }` 是同一棵树的
  语法糖（SPEC §4.11），边界完全相同。但**自由变量捕获只有解释器支持**（顶层 `let`
  会被提升成模块全局，不算捕获），`try` 同样是解释器独占。边界全集见
  [SPEC.md §4.8](SPEC.md#48-闭包与原生后端)。
- **本文件的内建清单只给名字与用法示例, 语义以 SPEC §5 为准。** 两者冲突时以 SPEC 为准。
- **发布面是新的, 没有版本承诺。** `make pack` 是 2026-10-04 才补上的目标(之前
  没有任何打包通路, 只能手工 `cp`)。没有 tag、没有语义版本 —— 打出来的
  `lume-core-<os>-<arch>.tar.gz` 就是当前 HEAD 的产物, 不代表某个「已发布版本」。

---

## 文档地图

| 文档 | 内容 |
| --- | --- |
| [README.md](../README.md) / `README.zh.md` | 两树对照、Quick start、Make 目标表 |
| 本文件 | 语言用法、内建清单、CLI 开关 |
| [SPEC.md](SPEC.md) | **规范性**语言规格:数值类型、求值顺序、类型系统与成员访问、`Result`/`?`、**控制流与闭包**、**内建函数逐个的签名与边界**（名单以 `typecheck.c` 的 `LUME_BUILTIN_NAMES` 为准）、模块、三后端一致性 |
| [PITFALLS.md](PITFALLS.md) | 实战踩坑(同名覆盖、map 键、`any` 不是类型、超时口径…) |
| [STYLE.md](STYLE.md) | C 代码与 `.lume` 的写法约定 |
| [ARCHITECTURE.md](ARCHITECTURE.md) | 分层、IR、bridge 那层怎么被替掉的 |
| [DEVELOPMENT.md](DEVELOPMENT.md) | 编译、可选依赖探测、加内建的步骤 |
| [NATIVE.md](NATIVE.md) | 双原生后端、parity、基准与各自的坑 |
