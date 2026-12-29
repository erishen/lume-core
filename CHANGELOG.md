# Changelog

All notable changes to Lume are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/), and versions aim for
[SemVer](https://semver.org/).

## [Unreleased]

### Changed

- **Makefile 按目标组拆成 `make/*.mk`（纯搬移，2,559 行 → 624 行 + 七个规则文件）**。
  顶上留下变量与可选依赖探测和构建规则，`fuzz` / `verify` / `test` / `release` /
  `asan` / `gates` / `features` 七组各自成文，按**原位置** include —— 顺序不能挪：
  `check` 的前置列表在 parse 时展开 `$(CHECK_UNIT_TESTS)`，把这几个定义挪到它下面
  会静默砍掉六条腿。等价性不是"看起来没变"：`make -n -B` 对 `all` / `check` /
  `test` / `asan` / `pack` / `fuzz` / `sweep` / `todo` / `check-version` / `lint` /
  `lib-backends` / `native` / `ai-verify` / `clean` 十四个目标，拆分前后执行计划
  逐字节一致（仅树路径不同）。
- **`tests/check-file-size.sh` 把 Makefile 与 `make/*.mk` 纳入 1000 行上限**：此前
  这条门禁只看 `src/*.c|*.inc`，于是全树最大的可执行文本（Makefile 2,559 行）
  是唯一没人量的文件。现在最大文件是 `src/llvm_cg_scan.inc` 的 998 行。
- **`tests/txq-smoke.lume` 自清理，成为幂等夹具**：它用仓库根下的固定
  `txq_smoke.db`、且 `COMMIT` 后的 `k = 3` 行会留给下一次运行 —— sweep 同目录
  跑三条腿，第二条腿的 `INSERT` 撞主键，事务带错结束，`print()` 打出 `""`，
  于是 CI 全新 workspace 上"文本分叉"、本机有旧库时却绿。现在建表后先
  `DELETE FROM txq_t WHERE k IN (2, 3)`（`DROP` 被 SQL 闸门拒绝、`DELETE` 必须带
  `WHERE`），三腿从同一状态起步。
- **`tests/sweep-expected.txt` 补登记 4 条 `lib-interp-gate` 夹具**
  （approval / domains / identity / peer-consistency）：这四个信任类库的导出签名
  本来就没有参数标注，2026-12-21 起就决定只做解释器级语义断言、不做三后端对拍，
  原生后端无法编译它们的 import 是设计而非缺陷。登记同时写清了每个文件的
  具体拒绝点（`field(item, …)` 的 item、`load_secret` 的返回类型、`p.qp` 的 req）。

### Added

- **`make sweep` 定时化（`.github/workflows/sweep.yml`）**：广谱三后端兜底
  （`tools/backend-sweep.py`，三腿逐字节比 stdout 与退出类别）此前**只有手动跑**
  这一条触发路径，`tests/sweep-expected.txt` 的分叉清单没有任何东西定期替它
  复核 —— 这正是整套门禁里最大的连续性缺口。新 workflow 每周一 03:17 UTC
  （11:17 CST）在 `main` 上跑一次，并开放 `workflow_dispatch`（`only` 输入按
  正则收窄，用于定位单个夹具）。依然是**一次完整扫描**：`make -j4` 建全三腿
  所需（含 libLLVM），`make sweep` 走文档里的入口；日志无论红绿都以
  `sweep-log` artifact 上传 14 天。
  刻意不进 `ci.yml`：单跑几十分钟、真发网络请求、`fs` 夹具共享固定临时目录
  （`--jobs 1` 是唯一安全值），每周一次的节奏才配得上这些代价。
  http 夹具在 runner 无出口时会**三条腿一起失败**，判定是"一致"而不是分叉 ——
  这条网比的是后端之间，不断言互联网会答话。

### Fixed

- **libLLVM：float-only 内建遇到 int 实参的分派（`igamma(2, 3)` 类）**。文本后端与
  `builtin_infer_ret` 都按"float-only 没有 int 风味、而解释器的 `arg_num` 两种都收"
  的规则把 int 升到 double，`llvm_cg_call_bi_random.inc` 只认 `TY_FLOAT`，于是
  `igamma(2, 3)` 在解释器有答案、在文本编得出来、在 llvm 编译期被判
  "'igamma' does not apply to this operand type"。三路分叉，由 CI sweep 在
  `tests/stats-numeric.lume` 上抓到（此前 sweep 不进 CI，只能靠手动）。
- **handler 内 `int(<float>)` 被送进 `lume_srv_atoi`（文本与 llvm 两处）**。
  `vm_stats()` 的计数字段在值模型里是 double（`map_set(val_num)`），
  `int(vm_stats().gc_collections)` 在 handler 分支只判了"是 int 就原样返回"，
  其余一律当作字符串解析 —— 结果把 double 传给了 i8* 形参，文本后端在 clang
  阶段拿到非法 IR 而拒绝整份文件（`tests/gc-request-boundary.lume`）。现在
  float 实参走 `fptosi`/`LLVMBuildFPToSI` 截断，与解释器一致。

## [0.17.5] - 2026-12-26

### Added

- **4 个信任类库解释器级一致性门禁**（`approval` / `domains` / `identity` / `peer`，55/29/20/26 条断言）与 `lib-interp-gate` 一起挂进 `make test`，把四个库在解释器与原生后端之间的行为差异纳入常规回归，不再只靠单侧测试覆盖。

### Fixed

- **CI 上 `test` 与 `release-build` 争抢同一个 macOS runner 槽位**：两个 job 同时请求托管 macOS runner，12-21 与 12-22 各有一个排队 902s 后零步骤被取消。`release-build` 改为 `needs: test`（`if: always()` 保留红测试下的平台构建信号），让第一条腿先释放槽位。
- **`tests/ssrf-parity.sh` 的 `dns-fail` 被继承的 `http_proxy` 变成假成功。**
  脚本头部保证「每例离线」，但代理会对 RFC 2606 保留域名 `no-such-host.invalid`
  直接回 502 页面，`http_get` 于是报 `ok=true, status=502`、`err` 为空 ——
  请求根本没做本地 DNS 解析，`err_same` 断言 `false|...` 必挂。看上去像 DNS
  环境差异，实际是代理污染。现在脚本开头 `unset` 六个代理变量（含大小写），
  让解释器与两个原生后端都走真实 DNS 失败路径，`allow_private` 回环段仍直连。
  库本身尊重代理是正确的，不改 `src/`。10 例全绿，`make test` 全绿。

## [0.17.4] - 2026-12-20

### Fixed

- **`stats.stat_chisq_table` 在退化表上报 `reliable = true`**：`min_expected` 的扫描写成
  `if (e > 0.0 && e < min_e)`，把期望频数为 0 的格子排除在最小值之外。于是
  「某个结局组 0 例」这种 2×2（例如 `[[10,0],[0,0]]`）会报 `min_expected = 10`、
  `reliable = true`——最坏的情形反而被标成最可靠，而 `freq` 的 `fisher_advised`
  正好靠这个值判断，于是一张整列为 0 的表既不劝退也不建议精确法。
  现在 e = 0 也计入最小值（`min_expected = 0`），`reliable` 随之变 false；
  χ² 的累加仍然跳过 e = 0，避免除零。
  回归：`tests/freq-consistency.lume` 的零列用例新增 `min_expected = 0` 与
  `fisher_advised = true` 两条断言（88 → 90 条），三后端一致，`make lib-backends` 37 库全绿。

## [0.17.3] - 2026-12-20

### Added
- **`lib/hcse.lume` v0.1.0：异方差与聚类稳健协方差（HC0–HC3 / CR0–CR1 + 联合 Wald）**。
  `glm`/`diag` 给的所有 SE 都是经典（同方差）SE：MSE·(X'X)⁻¹。
  真实数据里残差几乎总随自变量放大（收入、剂量、住院天数），经典 SE 就偏小，
  一个本该 p=0.08 的系数被报成 p=0.01，然后成了主要结论。
  本库把 sandwich 估计量补齐：`hc_vcov` 给 classical/HC0/HC1/HC2/HC3，
  `hc_vcov_cluster` 给 CR0/CR1，`hc_wald_slopes` 给「斜率全为零」的联合检验。
  刻意写进文档的选择规则：只有异方差用 HC1；有高杠杆点用 HC3（1/(1−h) 权重在 h→1 爆炸
  不是 bug，而是提示这个点单独决定了一个系数）；成团相关用 CR1，且聚类层级要选暴露发生那一层。
  两处口径容易混：p 值用 t(n−p)（对齐 coeftest），但联合检验用 χ²(k) 而非 F（waldtest 默认 F）。
  稳健 SE 只修方差、不修函数形式，这条也写进了头注。
  锚点（R 4.5.2 + sandwich）：n=60 异方差 + 8 簇；classical/HC0/HC3 的 se[1]
  0.2676472877344529 / 0.2904303795493498 / 0.32513402862657759，
  vcovHC[1,1] 0.084349805365179401，Wald HC0 120.3784887415452 / HC3 98.450370103233212，
  CR0/CR1 的 se[1] 0.40379065694097022 / 0.44308212679874348。
  恒等式：HC1 = HC0·n/(n−p)、HC3 ≥ HC2 ≥ HC0（对角）、V 对称、CR1 校正因子逐位、
  簇 ID 重新编号不变、classical = MSE·(X'X)⁻¹。
  明说没做的：Driscoll–Kraay、双向聚类、面板 HAC、bootstrap SE、任意线性约束的 Wald。
  门禁 `tests/hcse_backends.sh` 已进 `make lib-backends`（37 个库，60 条断言）。
- **`lib/freq.lume` v0.1.0：分类列频次、列联表与 χ² 前提检查**。
  `qc.lume` / `shape.lume` 管连续变量，分类变量一直只有 `stats` 里那份列联表 χ²。
  本库补 `fq_counts`（计数/占比/众数/熵）、`fq_table`（交叉计数 + 边际）、
  `fq_crosstab`（χ² + Cochran 前提检查）。
  最值得记的是第三件的立场：R 的 `chisq.test` 在期望频数太小时只给一句 warning，
  跑完就看不见了。本库把它变成返回值里的 `verdict`（ok / caution / invalid）与
  `fisher_advised`，并说明 `caution` 不是「放心用」而是「结论要打折」。
  另外两处口径：χ² 不做连续性校正（对齐 `correct=FALSE`，2×2 请走 `stat_chisq_2x2`）；
  频次表必须给码表大小 `k`，这样「某结局组 0 例」才会保留成 0 计数而不是消失。
  锚点（R 4.5.2）：n=200 的 4×2 表 χ² 44.270846195426991（p 1.32e−09，最小期望 6.09，ok）；
  sparse 3×3（n=9）最小期望 0.2222、4 格 <1 → invalid；
  caution 3×3（n=87）χ² 13.735350105468951、最小期望 4.9655、11.1% → caution；
  2×2 [[30,10],[12,25]] χ² 14.047297297297304（无 Yates）并对 Yates 值 12.3829 做差异断言。
  恒等式：占比和 1、计数和 n、h_norm = H/ln k ≤ 1、边际和 = n、转置不变、
  与 `stats.stat_chisq_table` 逐位一致、零列 → invalid。
  明说没做的：Fisher 精确与 Fisher–Freeman–Halton、Cramér's V、多重比较校正。
  门禁 `tests/freq_backends.sh` 已进 `make lib-backends`（36 个库，88 条断言）。
- **`lib/shape.lume` v0.1.0：分布形状（偏度 / 峰度 / Jarque–Bera / 直方图）**。
  mean 和 sd 不描述对称性，而 t 检验、正态 CI、Pearson 相关都默认对称。
  本库补上偏度 G1（无偏 + 偏倚两版）、峰度 G2、JB 联合检验与等宽直方图。
  两处口径值得记：① 中心矩走**两遍算法**，不用 E[x²]−E[x]²，血糖那种大均值小方差的数据
  单遍写法会把高阶矩算飞（测试用 +1e6 平移专门盯这条）；② 偏度/峰度取 SPSS 口径，
  与 `psych::skew(type=2)` 一致，而 **psych 默认的 type=3 用 n−1 版方差**，
  同一列数据 1.335 会算成 0.815——这个坑写进了库头注，免得后人拿默认值对表以为算错。
  锚点（R 4.5.2 + psych type=2）：n=120 右偏组 G1 1.3347489677852906（z 6.0429，p 1.51e−09）、
  G2 4.0819480777519903（z 9.3125）、JB 118.9425966873938；n=60 正态组 JB 2.9948（p 0.2237），
  用来验证「不显著」这条路径。
  恒等式：无偏化公式、JB 定义、平移/倍数不变性、对称数据 G1≈0、倒序不变、分箱守恒与边界。
  明说没做的：Shapiro–Wilk、D'Agostino K²、偏度 bootstrap CI、多峰检验。
  门禁 `tests/shape_backends.sh` 已进 `make lib-backends`（35 个库，89 条断言）。
- **`lib/epi.lume` v0.1.0：率的流行病学口径（趋势 / 精确 CI / 标准化）**。
  引擎里既没有趋势检验也没有率的标准化的纯数实现。本库补上：
  `epi_trend_ar`（Cochran–Armitage）、`epi_rate_ci`（Poisson 精确 CI）、
  `epi_rate_ratio`（Katz 对数 CI）、`epi_smr`、`epi_std_direct`、`epi_std_indirect`。
  口径钉死六处：趋势检验的分值必须**事先**定（不等宽分类用序号等于假设等距，结论会反）；
  趋势只答线性趋势，不答层间差异；率/SMR 区间走 chi-square 法（与 `poisson.test` 逐位一致，
  O=0 下限给 0）；RR 的 Katz 近似**两组都要有事件**，0 事件直接失败而不给假装的正态区间；
  直接标准化的 SE 用层内二项方差（只适合比例，发病率要走 Poisson 口径）；
  标准化率只在同一套权重下可比。
  锚点（R 4.5.2 base）：χ² 254.51372800836148（p 2.69e-57，z 15.9535）、
  率 47/1200 → 0.0287782~0.0520834、RR 1.50139（0.94968~2.37361）、
  SMR 62/48.3 = 1.28364（0.98416~1.64557）、直接标准化 0.243333（SE 0.013148、SR 1.022）、
  间接标准化期望 200 / SMR 1.25 / 调整率 0.238095。
  容差分档写进测试头注：走正态分位点的区间端点用 1e-8（`dist_normal_ppf` 在 qnorm(0.975)
  上差 1.6e-9，是迭代反演的已知精度），chi-square 分位点仍守 1e-12。
  明说没做的：精确条件 RR、人年口径的直接标准化、Kitagawa 分解。
  门禁 `tests/epi_backends.sh` 已进 `make lib-backends`（34 个库，92 条断言）。
- **`lib/qc.lume` v0.1.0：数据质量体检（缺失 / Tukey 离群 / 完全重复行）**。
  medical-stats 的「数据体检」此前只有字符串版（`engine/quality.lume` 吃 CSV）。
  本库把它重写成纯数接口：`qc_missing_count`、`qc_valid`、`qc_fences`、`qc_outliers`、
  `qc_profile`、`qc_duplicate_rows`、`qc_report`。
  口径钉死四处：缺失哨兵 1e308、判定阈值 `|x| > 1e300`（**1e99 这种少写一位的认不出来**，
  导入层必须写 1e308）；Tukey 围栏用 R-7 分位，**IQR = 0 时不判离群**（常数列上
  任何非众数值都会被判成离群）；重复行逐元素精确相等（两行都缺同一列算重复）；
  重复检测 O(n²)，数值侧没有哈希可用。
  锚点：R 4.5.2、n=200（血糖/年龄/NIHSS，2/1/0 个缺失 + 3/6/1 个围栏外），
  第 10 行复制到 61/121/152 造 3 个重复行 → dups 3、unique 197、first_dup 61，
  复制出来的年龄 103.11 同时被算成 4 个离群：重复行与离群各自数一遍，是这份报告最
  容易被误读的地方，测试把这条写死。
  交叉验证：mean/median/sd/Q1/Q3 与 `stats` 逐位相同、Σ(x−mean)=0、离群计数守恒、
  第 61 行与第 10 行逐元素相等。
  明说没做的：混型列检测（CSV 层的事）、MCAR/MAR 判断、离群处置建议。
  门禁 `tests/qc_backends.sh` 已进 `make lib-backends`（33 个库，131 条断言）。
- **`lib/diag.lume` v0.1.0：OLS 回归诊断（杠杆 / Cook / DW / BP / VIF）**。
  `glm.lume` 给 β 与 SE，但不回答「这个模型能不能信」。本库补齐诊断面：
  `dg_ols`、`dg_leverage`、`dg_std_resid`、`dg_cooks`、`dg_durbin_watson`、
  `dg_breusch_pagan`、`dg_vif`，外加 `dg_report` 一次给全（沿用 `bland` 的 `missing` 约定）。
  头注钉了五处口径：X 自带截距（只有 VIF 收不带截距的矩阵）；正规方程在病态设计下比 QR 丢精度
  （所以锚点容差按量级放到 1e-9，而不是 1e-12）；Cook 的 p 含截距、D 是样本内量不可跨 n 比；
  BP 用经典形式（aux 用原始 resid²）；**精确拟合时 MSE 只是浮点噪声**，`dg_cooks` 不会报错，
  但比值已无意义，判据要看 MSE。
  自带的 Gauss–Jordan 求逆在奇异时软失败——`linalg.mat_inv` 在奇异矩阵上是除零致命，
  诊断路径不能这么死。写库时又撞到「数组不能下标赋值」（换行要重建整表）与
  「`get(map,k,默认)[1]` 内联索引报错」（先绑变量）。
  锚点：R 4.5.2、n=160（y=出院 mRS，age/NIHSS/血糖），R 侧 `lm`+`hatvalues`+`rstandard`+
  `cooks.distance`，VIF/BP 手算；β=[−2.9049, 0.03634, 0.13468, 0.18701]、R²=0.37942、
  h_max=0.10343（Σh=4 精确）、Cook max 0.06294（第 138 行）、DW=2.05992、
  BP LM=0.18585（p=0.97984）、VIF≈1.02/1.01/1.03。
  交叉验证：β 对 `glm` 的 IRLS（1e-8）、残差对 X 正交（1e-8）、Σh=p 精确、残差均值 0。
  门禁 `tests/diag_backends.sh` 已进 `make lib-backends`（32 个库，71 条断言）。
  明说没做的：WLS / 稳健 SE（`robust.lume`）、DW 精确 p 表、影响点的处置建议。
- **`lib/kmeans.lume` v0.1.0：K-means 聚类（Lloyd，确定性播种）**。
  引擎 `engine/cluster.lume`（640 行，含 CSV 与 CLI 外壳）的数值核心搬到纯数接口：
  `km_standardize`、`km_fit`、`km_silhouette`、`km_ari`、`km_inertia`、`km_total_ss`。
  三个刻意的取舍：初始簇心取前 k 行（不用 k-means++）——结果依赖行序，但可复现、
  三后端能逐字节比对；空簇保持上一轮簇心（不删簇、不重播种）；
  轮廓系数总是精确算 O(n²)（引擎 n>300 时抽稀，本库把抽样策略留给调用方）。
  写库时又踩到「数组不能下标赋值」：`counts[lb] = counts[lb] + 1` 与列联表的
  `tab[ai][bi] = …` 全部改成扫描计数；另外 `fn` 是关键字（不能当变量名）。
  锚点：R 4.5.2、n=150 三团二维数据，R 侧按同一条规格独立重写 Lloyd（R `kmeans()`
  默认 k-means++ 随机播种，对不齐）；10 轮收敛、每簇 51/53/46、
  inertia 52.4165（占总平方和 298 的 17.59%）、轮廓系数 0.5251、ARI 0.9216。
  恒等式断言：Σz² = (n−1)p 精确成立、簇间平方和为正、每簇轮廓按计数加权回到整体均值。
  门禁 `tests/kmeans_backends.sh` 已进 `make lib-backends`（31 个库，61 条断言）。
  明说没做的：k-means++ / 多种子重启、GMM、层次聚类、簇稳定性（bootstrap Jaccard）。
- **`lib/bland.lume` v0.1.0：Bland–Altman 一致性分析**。
  `engine/bland.lume`（208 行）从 CSV 口径搬到纯数接口，调用方只管把两列洗干净、对齐。
  `ba_pairs`（均值轴/差值轴）、`ba_bias`（偏倚 + 配对 t 的 CI）、
  `ba_loa`（1.96·SD 界限 + 界限自己的 CI + 带外比例）、`ba_prop_bias`（差值对均值的 OLS）、
  `ba_hetero`（|差值| 与水平的 Spearman）、`ba_nonparam`（2.5/97.5 百分位）、
  `ba_pct`（100·d/mean），外加 `ba_report` 一次给全。
  `ba_report` 的 `missing` 是特意设计的：某块退化（SD=0、|mean|≈0）时只丢那一块并列出名字，
  否则「读不到字段」会被下游当成「值等于 0」——这类静默在临床报告里很危险。
  三处口径写进头注与 docs：LoA 乘数恒为 1.96（`level` 只管 CI，那里用 t 分位）；
  两条界限的 CI 是分别给的、不是联合置信带；百分比口径按「任何一个 |mean| < 1e-6 就整块放弃」。
  锚点：R 4.5.2、n=120、参考法 vs 便携设备，数据故意同时带系统偏倚、比例偏倚与异方差；
  bias −1.4769（t −42.18、CI −1.5462..−1.4076）、LoA −2.2287..−0.7252（带外 5%）、
  斜率 −0.0783（p 2.84e−5）、ρ 0.2932、非参数 LoA −2.202/−0.817、百分比 bias −22.57%。
  斜率与 t 另用 `glm(d ~ 1 + m)` 交叉验证到 1e-10——OLS 与 IRLS 两条独立路线同一批数据。
  门禁 `tests/bland_backends.sh` 已进 `make lib-backends`（30 个库，83 条断言）。
  明说没做的：LoA 的联合置信带、重复测量方差分解、ICC 路线（那是 `agreement.lume`）。
- **`lib/pcor.lume` v0.1.0：偏相关 / 半偏相关（控制协变量后的相关）**。
  引擎 `engine/partial.lume`（250 行，listwise + 自带求逆）的核心搬到纯数接口：
  `pc_corr`（零阶）、`pc_partial`（偏相关，k 个控制变量）、`pc_semipartial`（半偏）、
  `pc_from_corr`（直接吃相关矩阵）、`pc_corr_test` / `pc_corr_ci`（t/p 与 Fisher z 区间）。
  偏相关走**矩逆**（`R` → `P = R⁻¹` → `r = −P_xy/√(P_xx P_yy)`）而不是真的残差回归，
  省掉一次 OLS；残差路线不进库，只在测试里当独立证据用（`glm` 拟合 x~C、y~C 取
  `resid_pearson` 再相关，与矩逆对到 1e-12），避免同一件事两份代码各自漂。
  **半偏踩了两个连续的公式坑，都写进头注与测试**：第一版写 `sr = pr/√P_xx`、
  第二版改 `sr = pr/√P_yy`（误以为 `S_22 = 1/P_yy`），两边都比 R 的
  `cor(resid(lm(x~C)), y)` 小 1e-2 量级；数值核对后确认正确关系是**只反 k×k 的 C 块**
  （Schur 补 `S = A11 − A12·R_CC⁻¹·A21`，`sr = S_12/√S_11`，t 仍用 full 逆的 `P_yy`）。
  其余口径：`df = n − k − 2` 与 Fisher z 的 `SE = 1/√(n−k−3)` 不是同一个「减」；
  奇异控制块（常数变量、完全共线）在**求逆前**判掉返回 `ok:false` —— 不用
  `linalg.mat_inv`，它对奇异矩阵是除零、会打断整个脚本；listwise 把 NaN 与 ≥1e300
  哨兵都当缺失，`n` 回传实际保留数。
  锚点：R 4.5.2，n=180 卒中队列（x=MMSE、y=梗死体积、控制 age/edu）；零阶 −0.2367、
  偏 k=2 −0.2450（t −3.3529、p 9.79e−4、CI −0.3785..−0.1016）、k=3 −0.2618、半偏 −0.2429；
  另有 `glm(y ~ C + x)` 的 x 系数 t 作第二条交叉验证。
  门禁 `tests/pcor_backends.sh` 已进 `make lib-backends`（29 个库，70 条断言）。
  **这条门禁第一次跑就抓到真问题**：数据字面量里整数档被 `%.17g` 写成裸整数
  （如 `96`），文本 IR 后端把它读成次正规数 `4.7e-322` —— 就是 Known issues ① 那个坑，
  解释器跑得好好的、后端全绿才对不上；修法是在生成脚本里保证每个数都带小数点。
  明说没做的：Spearman/Kendall 偏相关、`pc_inv` 的 C 快路径、缺失值多重插补（接 `mi.lume`）。
- **`lib/subgroup.lume` v0.1.0：亚组分析（亚组内效应 + 交互检验）**。
  引擎 `engine/subgroup.lume`（661 行，走 CSV + encode + regress）里最常被误读的
  一块搬到纯数接口上，一次给两件缺一不可的东西：
  ① 森林图的行——`sg_effect_cont`（连续结局的亚组内均数差，合并方差两样本 t + CI）、
  `sg_effect_bin`（二分类结局的亚组内 OR，亚组内单变量 logistic + Wald CI）；
  ② **交互检验**——`sg_interact_cont(_adj)` 嵌套 OLS 的 F、`sg_interact_bin(_adj)`
  嵌套 logistic 的似然比，一律 J−1 自由度的整体检验。另有 `sg_levels` 水平枚举与
  `sg_dummies` 哑变量（`levels[0]` 为参照）。
  头注把三条容易被读错的口径钉死：(a) 交互的尺度由模型决定——连续 F 问「MD 是否随
  亚组变」、logistic LRT 问「OR 是否随亚组变」，同一份数据可以一个 p=1e-5 一个
  p=0.15（锚点数据正好是这样，测试里留了断言）；(b)「某亚组显著、某亚组不显著」
  不是交互，只能看整体检验；(c) 行效应不校正、`_adj` 的校正只进交互模型——故意的，
  行要能与「亚组内直接比较」对上，交互要能挡住「效应差异其实是混杂分布不均」。
  退化：空列 / 长度不一致 / 只有 1 个水平（q=0）/ 嵌套模型奇异 → `ok:false`；
  单个水平不可估（某臂 < 2 例、分离）只把 `estimable[j]=0`，其余行照算——
  森林图缺一行还能看，整表报错不能看。
  锚点：R 4.5.2 `t.test(var.equal=TRUE)`、`lm` + `anova` 嵌套 F、`glm(binomial)` +
  `anova(test="Chisq")`；n=300、4 亚组（75/86/68/71）、处理独立于亚组、age 作校正；
  连续 F=8.98（p=1.05e-05，校正后 8.50/1.99e-05）、二分 LRT χ²=5.39（p=0.145）。
  门禁 `tests/subgroup_backends.sh` 已进 `make lib-backends`（28 个库，129 条断言）。
  明说没做的：多重比较校正（多亚组会假阳性，接 `stats.stat_bh`）、随机效应/贝叶斯
  收缩（少样本亚组更稳）、趋势检验（把 g 当单列连续变量传 `sg_interact_cont` 即可）。
- **`lib/psm.lume` v0.1.0：倾向评分匹配 —— PS / 1:k 贪心匹配 / SMD 平衡 / ATT**。
  观察性数据里「溶栓组 vs 未溶栓组」直接比会被适应证混杂带偏。与 `iptw.lume` 的分工
  写进头注：那边用**权重**（留全部观测，极值权重会把 ESS 掐小），本库用**匹配**
  （只留配得上的子集，协变量逐对比平）。四步分开给：
  `ps_scores(X, a)`（logistic 拟合值 + **logit(PS)**，距离一律在 logit 尺度上算）、
  `ps_match(logit, a, ratio, caliper)`（1:ratio 最近邻、无放回、贪心）、
  `ps_balance(X, a, t_idx, c_idx, names)`（SMD + 方差比，匹配前/后）、
  `ps_att(y, a, t_idx, c_idx, level)`（匹配样本 ATT + 粗差 + `att_minus_crude`）。
  匹配规格写死并逐条说明：卡钳 = caliper × SD(logit PS|处理组)（0.2 是 Austin 的惯用值）、
  处理组按 logit PS 降序先配最难的、并列取小下标、每个对照只用一次、配不上就整条丢掉。
  **两处口径差异写进头注**：① SMD 分两套——连续变量用样本 SD（n−1）、0/1 变量用比例式
  √((p_t(1−p_t)+p_c(1−p_c))/2)，与 `iptw.ipt_balance` 的「加权均值 + 未加权 SD」不同，
  差 O(1/n)，别拿一个数去对另一个；② ATT 的 SE，ratio=1 用配对差（df=k−1），ratio>1
  没有一一对应，退化成合并方差两样本 SE 并在 `se_kind` 标 `"two_sample"`。
  边界：条件于匹配样本、ATT≠ATE、未测混杂不管、不校正匹配本身的不确定性。
  锚点：PS/β 对 R `glm(binomial)`；匹配集合、卡钳、距离、SMD、方差比、ATT/SE 对
  **R 里按同一份规格独立重写的贪心匹配**（本机无 MatchIt / Matching / optmatch，
  所以明确不是 MatchIt 的输出，只是同向规格的第二实现）；数据 n=200 卒中队列，
  1:1 得 67 对（11 个处理者配不上）、1:2 得 100 条对（57 个处理者）；索引 0 基与 R 的
  1 基已换算。
  调试中修掉一处真缺陷：`ps_scores` 原本在 logistic **拟合之后**才检查组数，全是一组时
  完美分离会先算出一堆无意义的 PS；改成**拟合前**先数两组（nt<2 或 nc<2 直接 ok:false）。
  另发现"卡钳收到 1e-6 仍能配上 7 对"不是 bug——整数协变量存在 PS 逐位相同的重复行，
  测试改成钉「只剩距离为 0 的对」，顺带证明卡钳真的在筛。
  门禁 `tests/psm_backends.sh` 已进 `make lib-backends`（27 个库，85 条断言）。
- **`lib/paired.lume` v0.1.0：配对设计 —— 配对 t / Wilcoxon 符号秩 / 符号检验 / McNemar**。
  同一批对象的「治疗前 vs 治疗后」两列（NIHSS 入院 vs 出院、MMSE vs MoCA、同一样本
  两台仪器）按独立样本处理会丢掉「同一个体」这条信息：df 从 n−1 涨到 2n−2、se 被抬大，
  本来显著的差异被判成不显著。本库吃两个等长数组，四个检验分开给：
  `pr_t(a, b, level)`（d̄ / s_d / se / t / df / 双侧 p / **t 分位 CI** / **Cohen's dz** /
  中位数 / 零差值对数）、`pr_wilcoxon(a, b, cc)`（W⁺ / W⁻ / 期望 / **并列校正**方差 /
  正态近似 p，cc=true 即 R 的 correct=TRUE）、`pr_sign(a, b)`（**精确二项双侧 p**）、
  `pr_mcnemar(a, b, cc)`（不一致对 b01/b10、χ²、df=1、精确二项 p）。
  **三条口径写进头注**：① d 一律 `a − b`，p 与符号无关但 d̄/CI/dz 整体反号；
  ② Wilcoxon 与符号检验**剔除 d=0 的对**（有效对数是 m 不是 n，方差按 m 算），
  配对 t 保留零差值；③ 精确二项按 R `binom.test` 的「sum of P(k) ≤ P(x)」定义
  （带 1e-7 fuzz），不是 2×单尾——定义拿错会把对的判成错的。
  比引擎（`engine/paired.lume`，走 CSV、内部二分求 t 分位、只报 W⁺ 与近似 p）多了
  Cohen's dz、连续性校正档、符号检验、McNemar（引擎没有配对二分类）。
  锚点：R 4.5.2 的 `t.test(paired=TRUE)`、`wilcox.test(exact=FALSE, correct=FALSE/TRUE)`、
  `binom.test`、`mcnemar.test(correct=TRUE/FALSE)`；数据是 n=64 的整数 NIHSS 评分
  （大量并列 + 10 对零差值，专为逼出并列校正与零差值剔除两条路径）。
  容差分档写进测试头注：矩 1e-12、p 值 1e-8（ibeta/normcdf/lgamma 与 pbeta/pnorm/dbinom
  之间的实现底噪）、CI 端点 1e-9（`stat_t_ppf` 200 轮二分）。
  门禁 `tests/paired_backends.sh` 已进 `make lib-backends`（26 个库，62 条断言）。
- **`lib/ordinal.lume` v0.1.0：有序累积 logit（比例优势）回归 + 平行线 LM 检验**。
  mRS、NYHA、Likert、TNM 分期这类**有序评级**结局，既不能当连续变量跑 OLS
  （等级间距没有意义），也不该拆成多个二分类（丢信息、各切点各拟合一套系数、
  没法给一个"总体效应"）。本库补的是这一层：`P(Y≤k|x) = expit(θ_k − x'β)`，
  β 一个、阈值 J−1 个。入口 `or_fit(X, y, J)` / `or_fit_named`、预测
  `or_cumprobs` / `or_probs`、逐观测分数 `or_scores`、面包 `or_bread_inv`、
  平行线检验 `or_po_test`、以及 `or_information` / `or_gradient` / `or_loglik`；
  拟合结果给 beta / theta / se / threshold_se / z / p / CI / `odds_ratio`=exp(β) /
  `or_high`=exp(−β) / loglik / null_loglik / lr_chi2 / lr_df / lr_p / AIC /
  iterations / monotone。
  **三条契约写进头注**：① **`X` 里不要放截距列**——阈值 θ 已经吸收位置，放常数列
  即不可识别（与 `glm.lume` 的「X[i][0]=1.0」约定正相反，这是最容易被误用的一点）；
  ② 阈值**不重参数化**（直接估 θ，与 `MASS::polr` 的 zeta 同尺度同符号），代价是
  迭代中可能阈值交叉，此时 `monotone:false` + `ok:false`，不会给出负概率；
  ③ 方向**双给**——β>0 是「x 越大越倾向低等级」，哪个方向"对"取决于结局编码。
  推断用**解析梯度 + 解析观测信息阵**（ββ / βθ / θθ 三块，θθ 只连相邻切点），
  比引擎（`medical-stats/engine/ordinal.lume`：数值 Hessian + Levenberg 阻尼、
  每步 O(K²) 次似然求值）快一个量级、也更准。
  **平行线检验用 LM 分数检验而不是 Brant**：扩展模型（每切点一套 β）在受限点上
  只求一次梯度与信息阵，`U'A⁻¹U ~ χ²((J−2)p)`；Brant 的统计量是方差差式、
  不保证半正定——同一份强违反数据上 `brant` 包给 **−252.76（p=1）**，负 χ² 没法报。
  与稳健方差组合必须走 v0.1.1 的 `rb_sandwich_at` / `rb_cluster_at`：累积模型的
  面包不是某个权重向量的 X'WX，`rb_sandwich(X, ww, ...)` 那份 ww 在这里没有对应物；
  hc2/hc3 也不要（帽子阵不是 X(X'WX)⁻¹X' 这一支）。
  锚点：β/θ/se/logLik 对 `polr(control=list(reltol=1e-14, maxit=200))`；
  **参数容差只能收 1e-6**——polr 默认 reltol=1e-6 时解处梯度还有 6e-4、参数差到
  第 5–6 位，即便收到 1e-14 梯度仍有 ~1e-6，所以更硬的锚点是「解处梯度 ≈0」
  （本库 ~1e-14）与闭式空模型似然 `Σ n_k ln(n_k/n)`；解析信息阵 25 个元素对
  `optimHess` 的负 Hessian（在 polr 的参数点上比，相对偏差 ≤6e-6）；概率对
  `predict(type="probs")`；分数 / 面包 / HC0 / HC1 / CR0 / CR1 对 R 里按
  `s_i=(g_{k−1}−g_k)/π_k` 独立手算的 `B M B`（这条路不经过本库任何函数）；
  平行线统计量对 R 侧自写的数值梯度 + 数值信息阵（data O 1.26453610450225、
  强违反 data V 130.301364529352）。
  门禁 `tests/ordinal_backends.sh` 已进 `make lib-backends`（25 个库，99 条断言）。
- **`lib/robust.lume` v0.1.1：加「外部面包」入口 `rb_sandwich_at` / `rb_cluster_at`**。
  v0.1.0 的三明治只认 X'WX 型面包（GLM），而有序累积 logit、Cox、混合模型的面包
  都不是某个权重向量的 X'WX——每个观测同时落在多个切点/风险集上，`rb_sandwich`
  那份 `ww` 在那里没有对应物。新入口把面包与 meat 拆开交给调用方：
  `rb_sandwich_at(B, M)` 只做 `B M B` 与有限性检查（φ 由调用方先乘进 M），
  `rb_cluster_at(X, B, s, g, kind, phi)` 做簇和 → M → B M B；
  `rb_cluster` 退化为「算面包 + 委托」的薄包装，行为与 v0.1.0 一致。
  面包尺寸与 p 不符时回 `ok:false` / `bread is not p x p`，不静默算。
  测试补了 7 条：新入口与内建路径逐位一致（1e-14），错尺寸面包被拦。
- **`lib/robust.lume` v0.1.0：稳健（三明治）方差 —— HC0–HC3 + 聚类 + 过度离散 φ**。
  补的是「这篇论文的 se 到底该报哪个」这一层。`lib/glm.lume` 只有 HC0，且
  binomial / poisson 的 dispersion 写死 1，而这恰好是医学稿子最常被挑的两处：
  多中心/重复测量/整群抽样的观测不独立（有效单元数是聚类数 G，df 该走 G−1），
  计数结局过度离散时 Poisson 的 se 假小、p 值假显著（quasi-Poisson = vcov 乘 φ、
  z 换成 t(n−p)）。本库不拟合模型，只吃设计矩阵、工作权重、分数残差三样：
  `rb_wglm`（gaussian→1 / poisson→μ / binomial→μ(1−μ)）、`rb_score`、
  `rb_bread`、`rb_leverage`、`rb_scores`、`rb_meat`（hc0/hc1/hc2/hc3）、
  `rb_sandwich`、`rb_cluster`（cr0 / cr1 = ×G/(G−1)×(n−1)/(n−p)，Stata 默认）、
  `rb_se`、`rb_phi`（Pearson χ²/(n−p) + 上尾过度离散检验）、`rb_wald`（子集 χ²/F）、
  `rb_table`（z 或 t 的 est/se/stat/p/CI）。三明治 = `φ·A⁻¹(Σu²xx')A⁻¹`，与
  `sandwich::estfun` 同口径。求逆前一律先做**可逆性预检**（`rb_inv`：带部分主元的
  消去扫一遍，主元 <= 1e-12·max|A| 即判奇异）——`linalg.mat_inv` 主元为 0 时是**除零
  致命**、不回 NaN/Inf，不拦住的话「本库只回 ok:false」这条契约就是假的。
  **头注钉住两处会静默算错的地方**：① 最小二乘的 HC/聚类 **φ=1**——残差自带 σ²，
  再乘 φ̂ = RSS/(n−p) 是双计，se 偏大 √φ 倍；只有 quasi-Poisson/quasi-binomial
  才乘 φ̂。② Poisson 的面包必须用**工作权重 μ**，把先验权重 1 传进去等于按 OLS
  算面包，数字看着正常、结论全错。
  锚点：HC0–HC3 对 `sandwich::vcovHC`（se 与 vcov 的三个元素逐位对齐），并在 R 里
  按 `B meat B` 手写一遍 HC0 作第二锚点（与 vcovHC 差 3.5e-17）；聚类对
  `vcovCL(type="HC0", cadjust=FALSE)` 与 `vcovCL(type="HC1", cadjust=TRUE)`
  （3.5e-18 级）；Poisson 的 φ / quasi se / model se / 聚类 se 对 R 的
  **epsilon=1e-14** 紧收敛拟合——默认 1e-8 在这份数据上第 9 位就停了
  （coef 1.3042542384 vs 1.3042542373），而 lume 的 IRLS 落在真极小点上，
  拿默认值当锚点会把对的判成错的。容差分档的理由也写进头注：Poisson 段由面包
  导出的量收 1e-8，因为 **R 自己两条路线**（`vcov()` 的 QR 与 `solve(t(X)WX)`）
  就差 7.6e-10，本库与后者一致到 1e-16。
  门禁 `tests/robust_backends.sh` 已进 `make lib-backends`（24 个库，109 条断言）。
- **`lib/mi.lume` v0.1.0：多重插补（MICE / FCS 链式方程）+ Rubin 合并**。补的是
  「某个化验/评分 10–30% 缺失」这一层：直接完整案例分析会砍掉样本、也可能带来
  选择偏倚，而插补 + 合并这件事每一步都有静默出错的余地。输入一律是数组
  （`X` 数值矩阵 + `M` 0/1 观测掩码，lume 没有 nan，缺失必须显式表达），
  目标模型由调用方在各份完整数据上自己跑（glm / mixed 都行），本库只负责
  「插补」和「合并」两件事：
  `mi_norm_q(p)` Φ⁻¹（Wichura AS241/PPND16，全定义域双精度）、
  `mi_seed / mi_unif / mi_rnorm` 可复现 LCG（16807 模 2³¹−1，返回 `{s, v}`）、
  `mi_mask_from / mi_mask_all / mi_missing / mi_start` 掩码与缺失概览、
  `mi_impute_col(...)` 单列插补、`mi_chain(...)` 一份完整数据、
  `mi_reps(...)` m 份按行堆叠成 (m·n)×p、`mi_pool` / `mi_pool_all` Rubin 合并、
  `mi_cc(...)` 完整病例子集。
  比引擎（`medical-stats/engine/mi.lume`）多了五件：**0/1 列自动按伯努利抽样**
  （线性概率 + clamp，引擎直接拒绝非纯数值列）、`mi_pool` 给 **FMI 与 RIV**、
  `mi_pool_all` 一次合并多参数、`mi_reps` 的堆叠约定（不吃三星数组）、
  `mi_cc` 的 listwise 对照。**还修了一个真缺陷**：引擎在同一份插补里从第 2 轮起
  没有把待插补单元格重置为缺失，`impute_column` 见「格子已有值」就直接返回
  空 fills，于是 `maxit>1` 静默空转、等效 maxit=1；本库每轮只从**原始掩码**
  取训练行、缺失格全部重抽，测试里用 `maxit=1` 与 `maxit=2` 两套锚点分别钉住。
  口径：插补模型是标准化后的 OLS（先减均值除样本 sd 再解法方程，否则 age 与
  LDL 量级差两个数量级、主元阈值会把正常数据判成共线），连续列加 N(0, σ²)
  残差噪声（条件均值插补会把方差压小、p 值压低），共线预测变量逐个丢弃、
  训练行不足退回观测均值并在 `method` 里标 `"mean"`；Rubin 合并给
  W / B / T = W+(1+1/m)B、**Barnard–Rubin** df（ν=ν_old·ν_com/(ν_old+ν_com)）、
  t / p / CI / λ / RIV，B=0 时退化为完整数据 df，df_com 未知时退化为 ν_old。
  锚点：在 R 里**独立重写整条链**（同一 LCG、`lm.fit` 求系数、同样的抽样顺序），
  60 例 × 5 列 / 24 个缺失格（含 4 行双缺失，逼出「用已插补值当预测变量」
  这条路径）逐格对到 1e-9；Rubin 每个字段按 Rubin(1987)/Barnard–Rubin(1999)
  的公式在 R 里重算；Φ⁻¹ 对 R 的 `qnorm` 在 1e-16 / 1e-100 / 1e-300 处差 < 4e-15。
  门禁 `tests/mi_backends.sh` 已进 `make lib-backends`（23 个库，157 条断言）。
- **`lib/mixed.lume` v0.1.0：线性混合模型（随机截距，REML / ML）**。补的是
  「同一批人量了多次」这一层——随访、双眼、多中心内的个体、重复实验孔，各行
  不独立，普通回归的 SE 会假小。七个入口分开给：`mx_groups(sid)` 归组、
  `mx_fit(X, y, sid, mode)` 拟合（β/SE/t/p/CI/完整 vcov/σ²/σ_b²/ICC/对数似然，
  mode 取 `"reml"` 或 `"ml"`）、`mx_lrt(...)` 嵌套模型似然比、`mx_blup(...)`
  个体随机截距的经验贝叶斯估计、`mx_predict(...)` 固定效应预测 + SE、
  `mx_neg2ll(...)` 剖面似然、`mx_icc_profile(...)` **ICC 的剖面似然区间**。
  比引擎多了三件：`mode` 双档（REML 估方差成分、ML 供 LRT）、`mx_predict` 的
  预测 SE、以及 ICC 的**剖面似然区间**（不用 Wald——τ→0 时 Wald 区间会越过 0、
  给出负方差）。
  方法：把 τ=σ_b²/σ² 当唯一参数、σ² 解析剖面化掉（REML 用 `r'V⁻¹r/(N−p)`、
  ML 用 `/N`），二维优化塌成一维；逐受试者充分统计量（S/P/Py/sy/syy）与 τ 无关
  只算一次，内层 `V_i⁻¹=(I−cJ)/σ², c=τ/(1+τn_i)` 是**精确**式而不是迭代近似，
  外层对数网格 48 格定位 + 黄金分割 60 轮细化（0.618⁶⁰≈1e-13，保证「优化器精度」
  不会成为对不上锚点的借口）。REML 带 log|X'V⁻¹X| 惩罚、ML 不带；**嵌套模型比较
  只能在同一 mode 内做**，因为惩罚项随固定效应个数变（nlme::anova 也是两边重拟）。
  固定效应 t 的 df = 受试者数 − 参数个数（与 medical-stats 引擎同口径，比
  Satterthwaite/KR 保守；nlme 默认给 N−p 或 containment df，别混着报）。
  锚点：点估计与 SE 对 **`nlme::lme(random=~1|id, method="REML"/"ML")`**；同时在
  R 里按 `V_i=σ²(I+τJ)` **逐步组矩阵求逆**独立重写剖面似然（`optimize(tol=1e-12)`）
  作为第二锚点——两条独立实现互相印证到 1e-10；BLUP 对 `ranef`、predict 对
  `Xβ` 与 `X vcov X'`、LRT 对两个 ML 拟合的 −2logLik 之差。容差分两档，理由写进
  测试头注：剖面似然在极小点附近是**平的**（neg2ll~5e2、双精度噪声 1e-13、
  二阶导 12.7 ⇒ τ̂ 不确定度 ~1.3e-7），所以**公式类**（固定 τ 处的剖面值、
  τ×2 与 τ÷4 处的剖面值）收 1e-11，**经优化器**的方差成分/SE/ICC 收 1e-6~1e-7；
  硬把 τ̂ 收到 1e-11 只会得到随平台抖动的红条。
  门禁 `tests/mixed_backends.sh` 已进 `make lib-backends`（22 个库，162 条断言）。
- **`lib/nri.lume` v0.1.0：模型增量价值（NRI / IDI / AUC / 校准）**。补的是
  「换个模型、加个指标到底有没有更准」这一层——AUC 对「把中危推向高危、把低危
  拉回中危」这类重分类不敏感，三个量必须一起报：
  `nri_cont(pa, pb, y)` 连续（category-free）NRI、
  `nri_cat(pa, pb, y, cuts)` 分类 NRI + ncat×ncat 重分类矩阵、
  `nri_idi(pa, pb, y)` IDI（判别斜率之差）、
  `nri_calib(y, p, bins)` 秩等例数分箱校准表 + Wilson 区间 + Hosmer–Lemeshow、
  `nri_models(y, old_cols, new_cols, cuts, bins)` 一次给全（内部 `glm` 拟合两模型
  并给 LR 检验）。AUC 这一层比引擎多做了两件：`nri_auc` 的 DeLong SE/CI、
  以及 **`nri_auc_diff` 的配对 DeLong**（同一批人两个模型不独立，
  var(Δ)=var_a+var_b−2cov；直接看两个 CI 有没有重叠是常见错法）。
  `nri_auc_raw` 把 DeLong 的结构分量 v10/v01 暴露出来，调用方要自己做配对
  检验时有料可用。
  锚点：NRI 两个口径对 **`nricens::nribin`**（真包，本轮新装；`updown="diff",
  cut=0` 给 category-free、`updown="category", cut=c(0.1,0.3)` 给分类口径），
  连 Pr(Up|Case)/Pr(Down|Case)/Pr(Down|Ctrl)/Pr(Up|Ctrl) 与重分类矩阵都逐位
  对齐；AUC 与 CI 对 **`pROC::roc(ci=TRUE)`**、AUC 差对
  **`pROC::roc.test(method="delong")`**；Wilson 区间对 **`Hmisc::binconf`**；
  系数与 LR 对 R `glm(binomial)`；IDI 与校准表按定义在 R 里重算（这一条抓
  实现错、不抓公式错，测试头注已如实标注）。
  另与 medical-stats `engine/nri.lume` 的**黄金值**对拍（该仓 selfcheck 里 44 例
  小样本，数值由 Python/numpy 参考实现钉住）：AUC/se、两个 NRI 口径的估计与
  SE、重分类计数、IDI 与两条判别斜率、两模型 HL、LR 全部落在 1e-9 以内——
  这一步抓的是「搬运错」（分母用 n 还是 n−1、并列算进哪边），不是公式错。
  门禁 `tests/nri_backends.sh` 已进 `make lib-backends`（21 个库，118 条断言）。
- **`lib/rcs.lume` v0.1.0：限制性立方样条（Restricted Cubic Spline）**。
  补的是「暴露–结局不是直线」这一层：`rcs_knots(x, nk)` 给 Harrell 百分位结点
  （k=3 → 10/50/90、k=4 → 5/35/65/95、k=5 → 5/27.5/50/72.5/95），
  `rcs_basis` / `rcs_point` 给与 Hmisc `rcspline.eval(norm=2)` 同口径的基函数
  （首列原样 x，其后 k−2 列是带线性约束的三次项、按 (t_k−t_1)² 归一化），
  `rcs_grid` 取 2.5%~97.5% 分位网格避开杠杆极值。拟合两个入口
  `rcs_lm` / `rcs_logit` **把两个 P 分开报**：`p_overall` 比「样条 vs 无暴露」、
  `p_nonlin` 比「样条 vs 线性」（连续结局走嵌套 OLS 的 F、二值结局走 LR χ²），
  都复用 `lib/glm.lume`，不另写 OLS/IRLS。`rcs_curve(fit, knots, ref, xs)` 相对
  参考值给曲线：连续结局是均数差（参考点 0）、二值结局是 OR（参考点 1），
  CI 走 delta 法的 x'Vx，**必须用完整 vcov**（协变量在对比向量里置 0）——
  只用样条那一块会把协变量的协方差漏掉。
  锚点：基函数对 **Hmisc `rcspline.eval`**（真包，本轮新装 Hmisc 及其依赖）；
  lm/logit 的 coef/se/F/p/LR 与曲线对 R `lm`/`glm`。R 侧必须
  `glm.control(epsilon=1e-14)` 紧收敛——默认 1e-8 的停止点偏早，同一副数据上
  se 会差 7e-5（1.74871 vs 1.74884），先按 1e-7 容差比会被误判成实现错。
  门禁 `tests/rcs_backends.sh` 已进 `make lib-backends`。
- **`lib/iptw.lume` v0.1.0：倾向评分加权（IPTW）**。五个入口分开给，不合成黑盒：
  `ipt_ps(X, a)`（logistic 拟合值，截距由库补）、`ipt_weights(ps, a, estimand,
  trim_pct)`（ATE 稳定化 / ATT 两套权重 + 分位截尾 + Kish ESS）、
  `ipt_balance(X, a, w, names)`（加权前后每列 SMD）、`ipt_effect(y, a, w)`
  （加权组间差 + HC0 sandwich，连续结局）、`ipt_effect_or(y, a, w)`（加权
  logistic 的 OR + 稳健区间，二值结局）。口径：ATE 用 p_t/ê 与 (1−p_t)/(1−ê)、
  ATT 用 1 与 ê/(1−ê)，ê 裁到 [1e-6, 1−1e-6]；截尾是**把权重夹到分位区间**、
  不删人（`n_trimmed` 只报人数）；SMD 分母固定为**未加权**合并 SD（二值列用
  √((p₁(1−p₁)+p₀(1−p₀))/2)），所以 before→after 只反映均值漂移；logistic 的
  HC0 bread 是 Σ w·μ(1−μ)xx'（锚点上与 LPM 的 Σ w xx' 差 4.4 倍，别混）。
  锚点：倾向评分与 R `glm(...family=binomial)` 的 coef/fitted 逐位对齐；
  权重、ESS、截尾、SMD、LPM 效应按 Austin 式子逐项重算；OR 的稳健 SE 用
  **`sandwich::vcovHC(HC0)`**（真包，本轮新装）取。另与 medical-stats
  `engine/iptw.lume` 实跑对拍五档（ATE/ATT/trim/md/or），差 ≤1e-14；唯一的
  口径差是 z 常数（引擎 qnorm 全精度、本库沿 survival 的 1.959963985）。
  门禁 `tests/iptw_backends.sh` 已进 `make lib-backends`。
  - **`lib/cmprisk.lume` v0.1.0：竞争风险累积发生率（Aalen–Johansen）**。
  `cr_cif(time, status, cause)` 给 CIF / Aalen 方差 / se / log(−log) 区间 /
  风险集 / 分原因与全因事件计数 / 全因生存 S，另有 `cr_cif_at` /
  `cr_cif_ci_at` 做阶梯取点。口径：跳变用全因风险集 n(t) 与 1−KM 权重，
  因此 Σ_k CIF_k(t) + S(t) = 1 成立；无竞争事件时 CIF ≡ 1−KM。
  锚点两条独立腿：单原因场景对拍 R `survival::survfit`（1−KM），两原因
  小样本用 R 4.5.2 里逐行重写的 Aalen 公式（本机无 cmprsk/mstate，所以
  那条腿抓实现错、不抓公式错，测试头注已如实标注）。门禁
  `tests/cmprisk_backends.sh` 已进 `make lib-backends`，除三后端逐字节外
  任何 `FAIL` 行也判红。Fine–Gray 见下一条（v0.2.0）。

- **`lib/cmprisk.lume` v0.2.0：Fine–Gray 次分布风险回归**。`cr_fg(time,
  status, cause, X, names)` 走加权偏似然（Breslow 并列）：竞争事件者按
  删失分布 KM 的倒数加权后留在风险集里，S0(t) = A0(t) + Ĝ(t)·B0(t)
  ——写成 Ĝ(t)·B 的好处是权重随 t 变化时不必逐人重算。Newton–Raphson +
  步长减半，信息阵先判可逆再解（奇异时标 `singular`，不抛错也不给 nan）。
  锚点三条，都不是"自己再算一遍"：① 点估计对 R `cmprsk::crr` 的 coef
  （24 例两原因小样本，差 1.3e-11）；② 无竞争事件时 FG 与**本仓
  `surv_cox`** 逐位一致（B 集为空 ⇒ 加权偏似然退化成 Cox，与 Ĝ 的取点
  约定无关，所以这条最硬）；③ 方差对 R 里对加权偏似然做数值二阶导
  （−1/∂²ℓ/∂β² = 0.369541，本库同值）。
  **方差是模型型**（观测信息阵逆），不含 Ĝ 被估计出来那一项；同例
  crr 的稳健 SE 是 0.4057，本库 0.3695，小 9%，区间因此偏窄——文档与
  测试头注都写明，想要 crr / Stata `vce(robust)` 那一档得等后续版本。

- **`lib/agreement.lume` v0.1.0：Bland–Altman + ICC**。补的是「两套测量能不能
  互换」这一层：`ag_bland_altman` 给偏倚与其 95%CI、一致性界限及其 95%CI
  （SE≈√(3SD²/n)）、界限外比例、比例偏倚回归、异方差线索、非参数 LoA 与
  百分比口径；`ag_icc(m, model)` 给单向随机 / 双向随机 / 双向混合三档的
  single 与 average，区间按模型选型（F 型 vs McGraw & Wong 的 A/B/ν 形）。
  两处刻意的口径写进文档：① ICC 对系统偏倚几乎不敏感，必须和 Bland–Altman
  并看（测试里钉了「恒高 3 个单位 ⇒ agreement 0.52 / consistency 0.91」）；
  ② `stat_t_p` 是双尾 p，`stat_t_ppf` 的入参也是双尾——95% 区间取 0.05，
  写成 0.025 会拿到 t_{0.9875}，带宽凭空大 18%（本轮真踩过一次）。
  锚点：Bland–Altman 逐项对 R 重算（qt/lm/cor/quantile type=7），ICC 三档
  点估计与区间对 R `irr::icc`（8×3 矩阵，区间 1e-6 内一致）。
  门禁 `tests/agreement_backends.sh` 已进 `make lib-backends`。

- **`lib/samplesize.lume` v0.1.0：样本量 / 效能 / 最小可检出差异**。补的是
  「**设计阶段**」这一层——此前 `lib/` 从 `dist`（分布）到 `glm`（建模）都在
  解释已有数据，没有一处回答「这个研究该收多少例」。公式是标准正态（z 检验）
  近似，也是医学论文「例数依据」一节的通行算法：两样本均值（支持分配比
  k = n2/n1，k=1 退化回课本式）、单样本均值、两样本比例（未合并方差 / H0 共同
  比例的合并方差两口径），每条同时给连续解 `*_raw` 与向上取整的**计划例数**；
  反向给三条：给定例数算效能（均值 / 比例两口径）与算最小可检出差异。
  两个刻意的边界：① 参数非法时不报错、不塞哨兵，按「字段存在性即契约」只回显
  入参、`n*` 字段缺席（`get(m,"n1",-1) == -1` 即不可算）；② 入库前先讲清精度
  **天花板是 `norminv`**——Acklam 逼近 |误差| ≲ 1.2e-9，被 `(z+z)²` 放大成 n 的
  1e-7 量级误差，所以本库 anchors 的容差是 1e-6，而不是对拍 t 分布时的 1e-12。
  锚点：R 4.5.2 用同一批公式逐项写出（62.7910378747927 / 47.0932784060945 /
  31.3955189373963 / 166.570669917853 / 169.311371419669），合并方差口径另与
  `power.prop.test`（数值反解）交叉验证，差 5.1e-10——那是 R 的求根容差。
  门禁 `tests/samplesize_backends.sh`（已进 `make lib-backends`）：三后端逐字节
  一致 **且** 任何一行 `FAIL` 都让门禁红（只比字节只能证明三后端错得一样）。
  来历：这一层的方法先出现在 medical-stats 的 `engine/samplesize.lume`，
  现在在 `lib/` 有一份带锚点、带三后端门禁的实现。
- **内嵌模块 API：`load_module_source` / `loader_exec_module` /
  `loader_set_pre_entry`（加载器）**。补的是「模块可以不经文件」这一层：宿主
  agent-httpd 的 `builtin://visits`（内嵌 DSL 访客统计）过去是宿主
  `lang/loader.c` 里的一处 **fork**——为了它，宿主的加载器被标成 host_owned，
  lume-core 的加载器因此永远同步不进去（`std:` 也就到不了宿主）。现在这三个
  函数把那段能力收进上游：
  `load_module_source(vm, "builtin://x", src, …)` 从内存加载并类型检查，
  身份必须带 scheme（裸名字与路径无法区分，直接拒绝）；`loader_exec_module`
  让调用方自己决定何时执行（宿主必须在 entry 之前跑，否则路由注册顺序反了）；
  `loader_set_pre_entry(fn)` 是唯一的注入点，`loader_run` 在 entry 绑定之后、
  顶层执行之前调用它，`--check` 不调用，且**不随 per-run 重置清空**（它是宿主
  配置，不是单次运行状态）。
  一处刻意的限制：内存模块没有目录，所以它内部的 **路径 import 会被拒绝**
  （`... has no directory — import it as std:<name>`），而不是拿去对着进程 CWD
  解析——否则一个名字键控的模块能悄悄读到任何文件；`std:` 在内存模块里照常可用。
  回归：`tests/loader_hook.c`（`make loader-hook-test`，已挂进 `make test`）——
  裸名被拒、路径 import 被拒、`--check` 不触发、钩子在 entry 之前执行、
  `std:` 在内存模块里可解析、同一 VM 第二次 run 仍触发。
- **`std:` 命名空间与 `LUME_LIB` 搜索路径（加载器）**。`import "std:stats" as s;`
  按**名字**在搜索路径里找 `lib/` 的库，而不是按引用文件的目录拼相对路径——
  在此之前，仓库外的程序（medical-stats 之类）要用上这些统计库，只有两条路：
  写一条只在某个嵌套深度成立的 `../../lume-core/lib/stats.lume`，或者
  vendored 一份副本；后者实际发生过，也正是「两份实现各自漂移」的源头。
  搜索顺序（第一个命中即止）：`$LUME_LIB`（PATH 风格，POSIX `:` / Windows `;`，
  空条目跳过）→ `<exe>/../lib`（源码树与 `make pack` 产物）→
  `<exe>/../share/lume-core/lib`（`install.sh` 布局，因此 `install.sh` 现在把
  `lib/` 一起装进去）。`$LUME_LIB` 排在内置目录**之前**，可以有意识地遮住某个
  内置库（钉 fork / 换实现而不改调用方）。
  两处刻意的约束：① `std:` 只能是名字，`..` 与绝对路径直接报错——它是名字查找，
  不该是一条能爬出搜索路径的相对路径；② 同名解析在同一目录内先精确后加 `.lume`，
  后缀规则不跨目录漏（A 目录的 `stats.lume` 挡住 B 目录的裸 `stats`）。
  找不到时报错会列出**实际搜过的**目录（只列存在的，所以源码树里不会把安装器的
  路径也印出来），并提示用 `LUME_LIB` 追加。
  这一步只动加载（三后端共用 `src/loader.c`），所以 `--compile-text` /
  `--compile-llvm` 解析出同一条绝对路径，一致性不变。Windows 的 exe 目录取自
  `GetModuleFileNameA`，放在 `os_win32.c`（`loader.c` 不能 include `<windows.h>`,
  会和本树的 `TokenType` 撞名）。
  回归：`tests/std-import.sh`（`make std-import-gate`，已挂进 `make test`）——
  三后端一致、LUME_LIB 覆盖与顺序、模块内的 `std:`、空条目、`..`/绝对路径拒绝、
  缺失模块的报错内容、目录不当模块。
- **`lib/glm.lume` v0.1.0：广义线性模型（新库）**。补的是「回归推断」这一层：
  §6.7 的统计内建只到检验层面（尾概率、bootstrap 区间），`lib/ml.lume` 是学习
  口径的拟合器（判分/损失），两者都给不出 se、偏差分析或 AIC，也没法做「调整混杂
  后的效应量」。家族刻意只做三对（gaussian→identity / binomial→logit /
  poisson→log），不做任意 link 的抽象：真需求是「把协变量接上去」，不是「支持
  所有 link」。
  设计取舍：设计矩阵**自带截距**（`glm_design` 生成，库不偷偷加——无截距模型是
  合法需求）；`w` 是先验权重、`off` 是线性预测子偏移（rates 模型传 log 人年），
  与 R 同义，比例场合 y 传比例 + w 传 n 即等价 `cbind(k, n−k)`；se 取观测信息阵
  逆 × dispersion（gaussian 用 dev/df_resid，binomial/poisson 固定 1，不做 quasi
  口径）；`z/p` 一律正态，gaussian 要 t 推断自己拿 `df_resid` 配 `stat_t_p`；
  外加 **HC0 sandwich**（`inv(H)·(Σw²r²xx')·inv(H)`，不做 HC1/HC3、不做聚类）。
  锚点全部来自 **R 4.5.2 的 `glm()`**，并且是 `epsilon=1e-15` 收紧后的值——
  R 默认 `epsilon=1e-8` 会早停，其 summary 的 se 是「早停点」的 se：案例 C
  （近分离）默认口径 1.38224303915，收紧后 1.38226593229，而本库一直落在后者
  （梯度 ~1e-15，R 早停点 ~1e-9）。拿默认值当锚点等于把 R 优化器的松弛记成本库误差。
  差分：n=500、p=5 的两族大样本对照 R，coef/se/deviance/logLik/HC0 最大相对
  偏差 2.7e-13，两个模型（5–6 轮 IRLS）解释器下合计 1s。
  修掉的三个真问题：① gaussian 的 logLik 忘了除 σ²（直接把 −0.5Σr² 当 ll，
  差 3.9）；② binomial 的 ll 漏 `lchoose(n_i, k_i)` 组合常数（AIC 与 R 差常数项，
  LR 不受影响但 AIC 跨模型比较就废了）；③ logistic 的 mu 贴到 1 时
  `w·(y−mu)/mu'` 是 0/0——解释器报 division by zero、原生后端给 nan，三后端立刻
  分叉，改成先判 mu'=0 再算（极限是 0）。
  回归：`tests/glm-consistency.lume`（A–E 五组 R 锚点 + LR + CI + 共线/欠定/
  完全分离三条退化路径 + w/off 长度补齐）+ `tests/glm_backends.sh`（已接入
  `make lib-backends`），三腿逐字节一致。
- **`lib/survival.lume` v0.1.0：Kaplan–Meier + log-rank（新库）**。生存分析的非参数层，
  输入一律平行数组（不做 CSV 解析、不猜列名、不替调用方编码类别）。
  `surv_km` 返回**平行数组**而不是 `map[]`——原生后端对 any 列表的下标有洞，
  平行 `float[]` 能直接下标，三后端也更稳；置信带用 **log-log 变换**
  （`S^exp(±1.959963985·se)`，Greenwood 累积方差），不用 linear 口径
  （它在 S→1 时会给出 >1 的上界）；中位数走 Brookmeyer–Crowley 反演，
  两端缺一就不印区间，但**点估计照报**（第一版把点估计和区间绑在一起，
  在「上界始终 >0.5」的数据上连中位数一起丢了，差分对拍时被引擎抓到）。
  `surv_logrank` 支持 k 组：超几何方差用 `(n−d)/(n−1)` 因子、不乘 `(1−p)`
  （乘了方差偏小、χ² 系统性偏大），k>2 时按 `ZᵀV⁻¹Z` 解协方差子系统，
  复用 `linalg.mat_solve` 而不另写一遍消元。
  回归：`tests/survival-consistency.lume`（期望值来自独立 Python 参考实现）
  + `tests/survival_backends.sh`（已接入 `make lib-backends`），三腿逐字节一致。
  差分验证对照 medical-stats 的 `engine/survival.lume`：42 行真实随访数据上
  KM 的 S 序列完全相同、log-rank 在两分组（χ²=1.723）与四分组（χ²=0.857052）
  上逐位相同；带区间的差异 5e-6 来自对方向 1.96 取整、本库用精确分位数。
- **`lib/stats.lume` v0.1.0：统计推断层（新库）**。定位是「**不重复 C 内建**」——
  §6.7 已有描述统计与单样本检验，本库只补那一层没有的东西：成套检验（单样本 /
  两样本 Welch 与等方差 / 配对 t、方差分析含 η²、列联表 χ²、2×2 Yates、Fisher
  精确、Mann–Whitney）、区间估计（均值 / Wilson 比例 / 均值差）、多重比较
  （BH-FDR，负数哨兵表示不适用）、以及描述统计的一站式摘要与 Sturges 直方图。
  分布侧复用 §6.7 的 `igamma`/`ibeta`/`tdist_cdf`，并自己写 Lentz 连分式补
  `igamma` 的上尾（`x ≥ a+1` 分支）。**尾概率一律直接算尾**，不用 `1−CDF`：
  `stat_chisq_p(1000, 1)` 能给出 1.79583e-219 而不是 0。
  口径写死在头注释：样本方差（n−1）、分位数 R-7、两样本默认 Welch、2×2 默认 Yates。
  回归：`tests/stats-consistency.lume` + `tests/stats_backends.sh`（已接入
  `make lib-backends`），三腿逐字节一致。
- **`lib/stats.lume` 的差分验证**：以 medical-stats 的 `engine/stats.lume`
  （已被 scipy 三轨验证的独立 oracle）为参照，在 `data/stroke.csv` 的 5 个真实
  数值列上对拍——均值/标准差/中位数/四分位 max|Δ| ≤ 3.6e-15，Pearson/Spearman
  ≤ 3.3e-16，60 个 (x, df) 组合上的 t / F / χ² 尾概率 max|Δ| ≤ 4.4e-16，BH 完全一致。

- **`lib/survival.lume` v0.2.0：Cox 比例风险**。`surv_cox(time, event, X)` 走 **Efron**
  并列事件处理（`Σ_t Σ_{l<d_t} log(S0 − (l/d_t)·D0)`），Newton–Raphson + 步长减半，
  `|Δβ|<1e-9` 或 `|Δll|<1e-12` 收敛；输出 β / se / Wald z / p / HR / HR 95%CI、
  loglik / null_loglik / 似然比 χ² 与迭代次数。
  与 **R survival 3.8.3** 的卵巢癌数据逐项对上：单协变量 coef 0.1616199、se 0.0497401、
  z 3.249285、ll −27.83815、LR 14.2936；把随访时间取整制造大量并列后 coef 变成
  0.1500025 / −0.7202719（Breslow 会给出 0.1463423 / −0.7705446，这条断言就是
  Efron 的判别用例）。
  实现细节：累加器用 map 而非 `float[]`（列表不能下标赋值，重建数组会把每个
  个体的 p² 累加放大成 O(p³) 拷贝）；信息矩阵**先自判可逆再解**——解释器在零主元上
  抛 VM error、原生后端只给 inf/nan，两条路不一致，预先判掉才能三后端一致地标
  `singular` 并停手（共线/完全分离时不输出 se 系数组）。
  性能：n=1000、p=5、并列密集时 3 轮收敛约 4.0s（≈1.3s/轮），比 medical-stats
  引擎的同规模 cox（4 轮 9.0s，≈2.3s/轮）快约 1.7×/轮；同一数据上 max|Δcoef| 1e-9、
  max|Δse| 5e-13、ll 与 LR 完全一致。**结论没变：p≥40 或要 bootstrap 仍需 C 快路径，
  但 p≤20 的常规回顾性队列纯 .lume 够用。**

### Known issues

- **`linalg.mat_inv` 对奇异矩阵直接除零**（运行时致命 `lume: division by zero`、退出码 1），
  既不回 NaN 也不回错，所以任何一个要调它的库都得先自检可逆性：`glm.lume` 有
  `gm_invertible`、`robust.lume` 有 `rb_inv`，两者同口径（带部分主元的消去 + 1e-12·max|A|
  阈值）。本库第一版就漏了这层，测试里那条「奇异面包回空表」的断言直接把进程打死、
  后面 18 条断言全没跑（stdout 只到第 91 条、stderr 一条除零）——断言数从 91 涨到 109
  就是补回来的。

- **`get(矩阵, i, [])` 与 `get(get(矩阵, i, []), j, 默认)` 在文本 IR 后端生不出
  合法 IR**（`%t = call i64 @lume_list_at_obj(...)` 之后当 `i8*` 用，
  `clang` 报 `defined with type 'i64' but expected 'ptr'`；解释器与 libLLVM
  后端都不报，所以只在 `make lib-backends` 里露头）。空列表默认值把返回类型推成
  i64，行取出来就成了整数。绕法：用下标 `M[i]`（三后端都正常），或者把行先绑进
  `let row: float[] = M[i]` 再 `get(row, j, 默认)`：

  ```lume
  let bad: float = get(get(M, 3, []), 1, 0.0);  // 文本 IR 后端编译失败
  let row: float[] = M[3];
  let ok: float = get(row, 1, 0.0);             // 三后端一致
  ```

- **从 map 里取标量必须走 `get(m, "k", 默认)`；`float(m["k"])` 与
  `let v: float = m["k"]` 在两个编译后端都过不去**。前者报
  `float() only converts an int or a string here`，后者报
  `cannot convert i8* to double`（解释器两条都能跑，所以只在门禁里露头）：

  ```lume
  let m: map = { a: 1.5 };
  let bad: float = m["a"];          // 解释器 ok；文本 IR / libLLVM 报错
  let ok: float = get(m, "a", 0.0); // 三后端一致
  ```

  库内部早就统一用 `get`，这次是测试侧踩到。`get(m, "k", {})` 另有一条旧账
  （不加 `: map` 注解会被推错类型），一并见上文。
- **`float[]` 字面量里的整数元素在两个编译后端上会变成次正规数**。声明了
  `float[]` 也不救：

  ```lume
  let v: float[] = [1, 2];
  print(v[0]);        // 解释器 1；文本 IR 与 libLLVM 都是 4.94066e-324
  ```

  原因是列表字面量的元素类型按**每个元素的字面量种类**推（`LIT_NUM` 且
  `is_float` 为假 ⇒ int），`let x: T = [...]` 的声明类型没有回灌到元素上。
  静默、不报错、只有读出来是垃圾值。写法上把整数写成 `1.0`/`0.0` 即可
  （`tests/iptw-consistency.lume` 的通篇写法即此），编译器侧尚未修。

- **文本 IR 后端：把「返回 map 的函数调用」直接当实参会让编出的二进制段错误**。
  最小复现（解释器与 libLLVM 都正常，只有 `--compile-text` 的产物崩）：

  ```lume
  let f1 = g.glm("binomial", X, y);
  let lr = g.glm_lr(f1, g.glm("binomial", X, y));  // ← 段错误
  ```

  先绑到变量再传即可（`let f2 = g.glm(...); g.glm_lr(f1, f2)`）。回归里保留了
  这条注释与「先绑定」的写法，编译器侧尚未修。同一轮还确认了两条同类坑：
  `get(m, "k", [])[i]`（内层结果被当成 i64 句柄再按下标取）会报 `list_at_f`
  类型错，必须先绑到带类型的变量；`float(null)` 与 `try(...)` 结果的
  `get(r, "ok", [])` 在原生后端都不可靠（lib 内一律绕开）。

### Fixed

- **`docs/SPEC.md` §6.7a：`percentile` 的参数域写错了**。文档说 `q∈(0,1)`，
  实现是 `p∈[0,100]`（`src/rt_06_risk_metrics.inc` 里 `r = p/100·(n−1)`，
  解释器报错文案也是 `needs p in [0,100]`，`tests/quant-refcheck.py` 用
  p=0/25/50/75/100 钉值，`value_at_risk` 内部 ×100 亦印证）。已改为 `p∈[0,100]`
  并在 §6.7 通用契约里同步更正。
- **`lib/dist.lume` v0.2.0：F 分布（Fisher–Snedecor）**。新增
  `dist_f_pdf` / `dist_f_cdf` / `dist_f_ppf`，参数序 `(x|q, df1, df2)`。CDF 套
  正则化不完全 beta `ibeta(d1/2, d2/2, d1x/(d1x+d2))`（与 gamma / χ² / t 同一 C
  内核，三后端逐位一致），PDF 走对数域避大自由度溢出，PPF 内联二分反解。
  锚点：闭式 `F(2,2)` 的 CDF = x/(1+x)、等价关系 `F(1,ν) = t²_ν`（与
  `tdist_cdf` 对比到机器精度）、查表 `F(5,7)` 的 0.95/0.99 分位 3.9715/7.4604。
  回归：`tests/dist-consistency.lume` 新增 7 输出、`tests/dist_backends.sh`
  三腿（解释器 / 文本 IR / libLLVM）逐字节一致。补齐「方差比检验 / ANOVA
  与回归整体检验」在分布层的缺口——此前只能各项目自己拼 `ibeta`。

- **文本 IR / libLLVM 后端：`get(矩阵, i, 默认)` 把取出来的行当成 i64**。声明类型
  也不救：

  ```lume
  let m: float[][] = [[1.0, 2.0], [3.0, 4.0]];
  let none: float[] = [];
  let row: float[] = get(m, 1, none);   // 解释器 ok；两个编译后端
                                        // store i8* %t, i8** %row ← i64/ptr 类型错
  ```

  `m[1]`（下标取行）在三个后端都正常，`get(map, "k", 默认)` 取矩阵也正常——只有
  「列表套列表 + get」这条路踩雷。`lib/rcs.lume` 因此改成下标取行加越界兜底，
  编译器侧未修。

- **`glm.glm_design(cols)` 的入参是「行」不是「列」，名字与语义不符**。它对列表
  每个元素前插 1.0 再 push，所以传「列」（`[[x0,x1,…],[c0,c1,…]]`）会得到 p×n
  的怪矩阵，`glm` 报 `X/y length mismatch` 并把上游整个判成 `singular`——而
  `singular` 是合法返回、不抛错，所以症状只是「模型忽然全挂」。要给设计矩阵请
  自建转置（`lib/rcs.lume` 的 `rc_matrix` 即此），或直接把「行」传进去。
  函数头注释待补。

- **嵌套 map 里装 `map[]`，在两个编译后端取出来是空表**。`nri_calib` 最初把
  分箱表做成 `bins: [{n, mean_pred, obs, lo, hi}, …]`，解释器正常、文本 IR 与
  libLLVM 上 `len(get(cal, "bins", []))` 直接是 0，随后 `bins[0]` 报
  `lume(native): index read failed`。改成**平行数组**（`bin_n` / `bin_mean_pred` /
  `bin_obs` / `bin_lo` / `bin_hi`）后三后端一致。同样地，从 map 里取出来的嵌套
  map 绑定**必须写 `: map`**：`let ao = get(m, "auc_old", {})` 会被推错类型，
  后面 `get(ao, "auc", …)` 一读就崩；写成 `let ao: map = get(...)` 即可。
  编译器侧未修，库侧按上面两条绕开。

- **`glm.lume` 返回 map 的函数在跨模块调用时也要注意**：未导出（非 `export`）
  的 map 返回函数，其返回值**在两个编译后端推不出类型**，必须先导出或给绑定
  写显式注解（`lib/nri.lume` 因此把 `nri_auc_raw` 导出）。

- **原生后端里 `get(m, key, null)` 的 null 默认值不可靠**：键缺失时两个原生后端
  返回的不是 null，于是 `get(m,"k",null) != null` 这类「字段存在性」判断在
  interp 与 native 上**结论相反**（`tests/samplesize-consistency.lume` 第一版就
  是这么撞上的，三后端逐字节比对当场红）。要判存在性请用**数值哨兵**
  （`get(m,"k",-1) == -1`）或 `keys(m)`，别拿 null 当哨兵。

## [0.17.2] - 2026-12-20
### Added

- **`LUME_GC_REQUEST_BYTES`：请求边界的强制回收**（默认 2MB，0 = 关；纯字节或 K/M/G
  后缀）。serve 循环在上一个请求回完、连接已关时（栈空，`call_result` / `server_config` /
  `routes` / `session_table` 都在 GC 根里）看一眼：`bytes_allocated` 超过阈值就立刻回收，
  把峰值压在「一个请求的开销」而不是「积到 `gc_threshold`（2MB→16MB）的开销」——
  一个「处理多少数据就分配多少堆」的 handler 以前只能靠 threshold 兜底。
  `vm_stats().gc_request_bytes` 之前恒报 0（机制不存在），现在报配置值；`gc_collections`
  会随请求增长。语义与宿主 `lang/bridge.c` 的同名旋钮一致（宿主是 prefork，同一个值
  在两边同义）。回归：`tests/gc-request-boundary-gate.sh`（挂进 `make check`），阈值 1
  字节时计数必须随请求涨、阈值 0 时必须停在 0，一对正负对照。

## [0.17.1] - 2026-12-19

### Fixed

- **`vm_stats()` 在两条编译后端可用**：`--compile-text` / `--compile-llvm` 之前调用它会报
  `call to unknown function`。除了给两个发射器接线，检查器现在也知道它的返回形状
  （`tc_vm_stats_type()`，检查器与两个发射器共用同一份字段表）—— 缺这一步，
  `let s = vm_stats()` 推断不出来，`s.pid` 会被当成不透明的 map 读法，拿回的 `i8*`
  一参与比较就是 `icmp ptr vs i64`，IR 直接编不过。三条腿（解释器 / 文本 IR / libLLVM）
  的输出由 `make check` 里的 `vm-stats-native-gate` 对着同一份期望文件校验。
  键读法 `m["pid"]` 在编译后端仍按不透明 map 处理（键是运行期值，发射器说不出来），
  要拿数值请写成员读法 `m.pid`。

## [0.17.0] - 2026-12-19

### Changed (数值结果会变)

- **`annualized_return()` 改成真正的 CAGR**：`(P_last/P_first)^(252/(n-1)) - 1`，
  按每年 252 个交易日折算，与 `annualized_volatility()` / `sharpe_annualized()` 的
  `sqrt(252)` 同口径。旧行为（`(P_last/P_first)^(1/(n-1)) - 1`，其实是日均几何收益）
  原样搬到新内建 **`geometric_return()`**，没有丢。同一个「10 个交易日 +4%」的序列：
  `annualized_return` = `1.68683`、`geometric_return` = `0.00392977`。升级后凡是直接
  把 `annualized_return` 当“日均收益”用的调用点都要重算。

### Added

- **`vm_stats()`**：0 参 → map，返回本进程的内存与 GC 状态 —— `pid` / `rss_bytes` /
  `gc_pending_bytes` / `gc_threshold_bytes` / `gc_ceiling_bytes` / `gc_request_bytes` /
  `gc_collections`。RSS 走平台 API（Linux `/proc/self/statm`、macOS
  `mach_task_basic_info`、Windows `GetProcessMemoryInfo`），读不到给 0 而不是报错。
  `gc_request_bytes`（请求边界的强制回收阈值）对应的机制尚未实现，恒为 0。
  编译后端没有 GC，`gc_*` 一律 0，只有 `pid` / `rss_bytes` 有意义；且
  `--compile-text` / `--compile-llvm` 的发射器映射尚未接线（调用会报 unknown
  function），当前只有解释器可用。

- **`len_chars(s)` / `substr_chars(s, start[, len])`**：UTF-8 码点视角的字符串内建。
  `len("中文")=6`、`substr("中文",0,1)` 会切出半个字符（非法 UTF-8），而
  `len_chars("中文")=2`、`substr_chars("中文",0,1)="中"`。`start` 负值从尾部倒数、
  越界夹紧、`len` 负按 0、超尾自动截；非法 UTF-8 不报错，坏字节各算一个字符。
  解释器、文本 IR、libLLVM 三个后端行为逐字一致。

### Fixed

- **`atr()` 改为 Wilder RMA（数值结果会变）**：首值取前 period 根 TR 的平均，之后
  `atr[i] = (atr[i-1]·(period-1) + TR[i]) / period`，与行业标准一致；旧的窗口简单平均
  实测 `1.9` → 现在 `1.7728`。
- **`skew()` / `kurtosis()` 的偏差调整**：`skew` 少乘 `sqrt(n)`（写成了
  `g1·n/((n-1)(n-2))`），`kurtosis` 的 `Σd⁴/s⁴` 漏了 `(n-1)²` 因子。实测
  `skew([1,2,3,4,10])` 由 `0.212132` 变为 `1.697056`、`kurtosis([1..6])` 由 `-6.048`
  变为 `-1.2`，现在与 pandas / R e1071(type=2) 一致。
- **`strftime()` 长模板静默变空串**：固定 `char[160]` + `strftime(3)`「放不下」与
  「格式非法」都返回 0，导致 200 字节模板直接返回 `""`。改为按需扩容、超过 64KiB 才
  报错；时间戳越界改为明确报错（空模板仍返回空串）。

### Added

- **`make stats-numeric-gate`**（已挂进 `make check`）：`tests/stats-numeric.lume`
  23 条数值断言（G1/G2、分布函数、相关/回归、semivariance/sortino、CAGR vs 单步几何）+
  `tests/strftime-format.lume` 14 条格式化/码点断言。门禁比的是
  `stats ok 23` / `format ok 14` 计数而不是退出码——断言失败只少算一条、rc 仍是 0。

## [0.16.10] - 2026-12-18

### Added

- **`make sweep` 逐文件流式输出，`--progress` 给出 `[i/N]`。** 整轮要跑半小时，
  原来把所有判定攒到最后打印，`nohup ... > log` 的日志在结束前一直是 0 字节 ——
  分不清是活着、卡在某个网络夹具、还是快跑完了。现在每个文件判定完就打印并
  flush（stdout 的行与行序不变，只是时机提前），`--progress` 再加 `[i/N]` 前缀
  和 `ok` 行。顺带把 `tests/peer-nonce-table.lume` 登记进 `tests/sweep-expected.txt`
  （peer nonce 表单测：`peer_verify` 的返回类型只有解释器有，文本后端在
  `let r1 = peer_verify(...)` 处就推不出来，还没走到执行）。
- **`make sweep` 支持每腿前清理固定临时目录（`--reset <dir>`）。** `tests/fs-fileops.lume`
  往 `out/fs-fileops-tmp` 写，三腿共用一个目录：解释器先建好树，文本腿的第二条 `mkdir`
  就回 `false`，对拍因此报一条**并不存在**的分叉（`tests/fs_fileops_backends.sh` 本来就是
  每腿清一次才一致）。`make sweep` 现在带 `--reset out/fs-fileops-tmp`，该夹具三腿一致；
  `tests/sweep-expected.txt` 同步删掉 `tests/test-fs-root.lume`（`argv()` 元素类型修好后已
  不再分叉，留着只会让清单烂掉），并登记 `tests/peer*.lume` 四条。
- **`docs/SPEC.md` 补 §6.11「节点间通讯（peer，解释器专属）」**（原 §6.11 顺延为 §6.12）。
  四个 `peer_*` 的形状、`--peer` / `LUME_PEER` 的 opt-IN 门禁与 fail-closed 口径、明文传输
  与共享 HMAC 的安全边界、依赖 `PEER_SKEW_SECS` 的时间窗防重放，以及**原生后端为什么在
  编译期就拒**（`peer_send` 报 unknown function，`peer_node`/`peer_nonce` 连返回类型都
  没有）——此前这套内建整个没进 SPEC，只有 `docs/LAN_AGENT_LANGUAGE.md` 的设计稿。
- **`docs/SPEC.md` 补 §6.12「任务委派观察（delegate，解释器专属）」**（原 §6.12 顺延为
  §6.13）。`delegate_submit` / `delegate_observe` / `delegate_status` 三个内建的形状、
  `--delegate` / `LUME_DELEGATE` 的 opt-IN 门禁、`DELEGATE_EXECUTOR_*` / `DELEGATE_TASK_DIR`
  契约、懒推进语义与 `TaskState` 值域、明文落盘与 `allow_private` 的边界、hex-only 的
  `task_id` 校验，以及 `DELEGATE_TOKEN` 只是「附上」令牌（走 query，鉴权要 executor 侧校验）
  这一条容易误读的语义。此前只有 `docs/CAPABILITIES.md` 的一行表格。`tests/sweep-expected.txt`
  同步登记 `tests/delegate*.lume` 四条。
- **`files()` 补上原生桥（两个后端都是 `call to unknown function 'files'`）。** 目录遍历一直只有解释器有，所以任何编译过的 kit/catalog 式子命令都列不了目录——`tests/test-fs-root.lume` 就是撞在这上面（编译期直接拒绝）。实现在 `rt_04_builtins.inc` §15.2：`lume_bi_files(dir, recurse)` 与解释器 `native_files` 同契约——名字 `strcmp` 排序、目录带尾部 `/`、点条目跳过、目录缺失/不可读给空表、递归给相对路径（深度 64 / 每目录 1024 上限）。第二参数按解释器 truthiness 判（空串为假，走 `lume_bi_str_len`），两个后端的发射分支与 `infer_node_type` 同步补齐；新增 `tests/files_backends.sh`（`make files-parity`，已挂进 `make test`）三腿对拍单层/递归/缺目录/truthiness。
- **宽谱三腿对拍进仓（`make sweep`）。** 此前用来找 bug 的对拍脚本只活在 `/tmp`：跑了
  就丢，别人没法复跑，也挡不住回归。现在是 `tools/backend-sweep.py` + `tests/sweep-expected.txt`：
  把 `examples/` 与 `tests/` 下每个 `.lume` 都过三腿（interp / text / llvm），只断言
  「stdout 逐字节一致 + 是否非零退出一致」——不写每例期望值，因此新夹具自动纳入。
  已知分叉逐条登记原因（解释器专属构造、库夹具、故意负例、无 TLS 等）；**新增分叉即失败，
  登记过的文件不再分叉也失败**（清单一烂就会被抓住）。手动目标，不进 `make test`：
  它会真发网络请求、单跑几十分钟，且 `fs` 夹具用固定临时目录，与 `make test` 并行会互相清目录。
  `--only <regex>` 收窄、`--timeout` 调每腿上限。

- **四个解释器内建补上原生桥**：`num_str`（2026-12-03 的全精度往返格式化）也一起补了 ——
  缺失时两个原生后端在 `call to unknown function` 上直接拒绝，把数字交给 JSON 管道或
  另一个宿主就只能跑解释器。`num_str(i)` 精确十进制、`num_str(f)` 走
  `%.15g → %.16g → %.17g` 逐档试探到 `strtod()` 位级还原（`str()` 仍是紧凑的 `%g`）。
- **三个解释器内建补上原生桥**：`url_encode`（2026-12-12 sitemap/canonical 用途）、
  `hex_decode`（2026-11-28 SigV4 派生密钥链）、`strftime`（格式 + 时间戳）。三者早就
  在 `interp_g_seed.inc` 与类型检查里注册，但两个原生后端都报 `call to unknown
  function`。桥放在 `rt_04_builtins.inc` §15.1：`url_encode` 保留 unreserved 与 URL
  结构字符、16 MiB 上限；`hex_decode` 校验偶数长度与非法字符，产物是二进制安全的
  lume 字符串（可含 NUL）；`strftime` 用 160 字节缓冲、`localtime_r`（Windows
  `localtime_s`）、参数序 `(格式, 时间戳)`。两后端的发射分支、`declare`、以及
  `infer_node_type` 的返回类型表（两处扫描文件）同步补齐。

### Fixed

- **`make asan` 现在把整个夹具语料过一遍 `--compile-text`（`asan-corpus`）。**
  原先 `asan-compile` 只挑 `native-fact` / `letexpr-top-capacity` /
  `letexpr-top-sparse` 四个文件，2026-12 的两处真泄漏恰好都在那四个之外。新腿
  跑 `tests/` + `examples/` 全部 229 个夹具（约 22 秒），判据是 sanitizer 的
  stderr 而不是退出码——拒绝一个程序本来就是 rc=1，泄漏不会让 rc 变。macOS 的
  Apple clang 没有 LeakSanitizer，脚本只在 Linux 上打开 `detect_leaks=1`，
  免得常量提示 "detect_leaks is not supported" 把每一例都判红。
- **文本后端拒绝一个程序时泄漏整个模块缓冲（fuzz 抓到的 17680 B）。**
  `codegen_emit_ir()` 里两处 `ERR(&cg, ...)`（结构体字段 / 顶层变量没有 codegen 类型）
  展开成 `ERR_SET(...); return NULL;`，是**就地返回**：此时 `irbuf` 已经装好整个模块头
  （16 KB）、`cg.gvars`/`cg.locals` 已扫描、`fns`/`tops` 两个数组已分配，全部悬在那里。
  fuzzer 用一个变异体 `for (i in range(0, ! len(all)))` 撞到（`! len(x)` 不是 list/map，
  原生后端在模块头之后才判「只能遍历 list/map」），artifact
  `leak-1a67f0ca44206c6037b6da6bafb67987c1e3cb8f`，LeakSanitizer 报 6 处共 17680 B。
  现在两个拒绝点改成 `ERR_SET(...); goto fail;`，与原有的 `if (cg.err[0])` 汇到同一个
  `fail:` 清理块（`free(top_fn/fns/tops)`、`asgs_free(&top_locals)`、`cg_free`、
  `irbuf_free`），声明上移到函数开头以免 `goto` 跳过初始化。**顺带修掉诊断丢失**：这条
  路径原先不回填 `err`，驱动只能报无用的 `code generation failed`，现在照实报
  `the native backend can only iterate a list or a map in a 'for ... in' loop`。
  回归由 `tests/fuzz-bad/emit-refused-strands-module.lume` 兜住（fuzz 门禁 phase 1
  的 `-runs=1` 会把 `tests/**.lume` 全部当种子回放）。
- **多模块编译在签名推断失败时不释放 `compile_mods()` 的三块内存。** `--compile`
  路上 `sig_rc != 0` 只 `vm_teardown()` 就 `return 1`，`mods` / `alias_list` / `alias_cnt`
  全漏（8+8+4 字节）。ASan 扫 `tests/*.lume` 在 `ns-chain-b`、`ns-lib`、
  `trailing-closure` 三个夹具上各报一次（都是「参数类型推不出来」这类真拒绝）。改为先
  `lume_free_aliases(...)` 再收尾——其它每条出口本来就这么做。
- **`let root = argv()[0]` 绑定到的是空串。** `argv()` 在两侧原生后端被定型成 `list<any>`（运行时给的是 `string[]`），于是下标读走 `lume_index_slot` 回一个**装箱槽**，而类型检查器早把局部变量定成 `string`，`store` 就把槽指针当字符串存了下去——`print(root)` 打空串、`root + "/sub"` 拼出 `"/sub"`，`tests/test-fs-root.lume` 因此整份断言失败；同一个坑也让 `get(r, "ok", [])`（`r` 来自 `try(() => files(...))`）读回空表。改成 `string[]` 后下标走 `lume_index_ptr`，三腿一致。
- **fs 系列内建的静态返回类型与发射值不符（`write_file` 是 `int`；`mkdir`/`unlink`/`rename`/`lock_file`/`unlock_file` 干脆没有条目）。**发射端把运行时的 `i64` 收窄成 `i1`（这样 `print()` 才打 `true`），闭包却按 `int` 声明成 `i64`，于是 `try(() => write_file(...))` 生成 `ret i64 %i1`，clang 直接拒编整个模块；没有条目的那几个连 `let ok = mkdir(p)` 都过不了推断。六个名字统一成 `bool`，与解释器的 `val_bool` 对齐。
- **编译出来的 `http_get` 没有 SSRF 闸门（安全边界分裂）。** 原生桥读了
  `allow_private` 之后 `(void)allow_private;` 就丢掉了 —— 同一份脚本在解释器下被拒
  （`http_get(): refused — 127.0.0.1 resolves to a private/reserved address`），
  `--compile-text` / `--compile-llvm` 的产物却 `ok:1 status:200` 直连回环，连
  `169.254.169.254`（云元数据）都照发。判定逻辑抽到 `src/http_ssrf.h`（`static inline`），
  解释器（`builtins_http_a_ssrf.inc` 只剩两个薄包装）与编译产物共用一份；拒绝文案逐字对齐，
  `allow_private: true` 仍是显式逃逸口。新增 `tests/ssrf-parity.sh`（`make ssrf-parity`，
  已挂进 `make test` / `make check`）：回环、元数据、`0.0.0.0/8`、RFC1918、CGNAT、`[::1]`
  六类地址三腿同拒，`allow_private` 放行回环服务器。
- **`http://[::1]/` 的括号没剥，闸门与解析器都「看不见」这个地址。** URL 里的 `[...]`
  是语法糖，此前被原样存进 `host` 交给 `inet_pton`/`getaddrinfo`：两边都失败，于是
  `[::1]` 既不算私网也无法连接，错误报成 `name lookup failed for [::1]`。现在两腿都在
  解析阶段剥成裸字面量，闸门命中后报 `::1 resolves to a private/reserved address`。
- **`[dbg]` 调试打印漏到用户 stderr。** `wait_readable` 的 poll 失败、`connect` 失败、
  TLS 握手失败三处各有一条 `fprintf(stderr, "[dbg] ...")`，其中 TLS 那条虽在 `#ifndef
  NDEBUG` 里，但 `-O2` 构建不带 `NDEBUG`，等于无条件输出 —— `http_get` 连不上时用户会看到
  一行 `[dbg] connect(0.0.0.0) errno=61 Connection refused`。三条都删掉（调用方已经报了
  `cannot reach ...`），TLS 那条改为 `ERR_clear_error()` 保持错误队列干净。
- **编译出来的 `http_get` 返回的 `body` 指向已释放内存（Linux 上必崩）。** 桥把响应读进
  自己的 `resp` 缓冲，把 `resp` 里的 body 视图直接交给结果 map，然后 `free(resp)` ——
  而 `lume_map_put_s` 只 dup key 不 dup value，于是结果 map 的 `body` 是一段已释放的堆。
  macOS 上那块内存通常还没被复用，`print(r.body)` 看着是对的；Linux 上每一次编译产物的
  `http_get` 都在第一次读 body 时段错误（`tests/ssrf-parity.sh` 的 allow_private 段就是
  这样在 CI 里炸的，本地 macOS 全绿，Linux 复现即崩）。现在按 `len` 把 body 拷进
  `lume_alloc_str()` 再交给结果，既修好悬垂指针又不截断含 NUL 的二进制 body。
- **编译产物的 `http_get` 不剥 URL 里的 userinfo，闸门被绕过。**
  `http://evil@169.254.169.254/latest/meta-data/` 在解释器里被拒（`url_parse` 在第一个
  `@` 处截断，看到的是真实地址），编译产物却把整串当主机名 —— 域名解析失败，而解析失败
  是**放行**的，于是闸门这一关等于没判，只靠后面连接同样用坏主机名才没打出去；报错也变成
  `http_get(): DNS resolution failed`。现在桥同样剥 userinfo，`Host` 头与代理请求行只用
  剥过的 authority。
- **原生 `http_*` 的失败文案与解释器不一致。** 原生回 `connect failed` /
  `DNS resolution failed` / `https needs libssl (not linked in this native build)`，
  解释器回 `cannot reach <host> (<原因>)` / `https:// needs libssl (rebuild with openssl)`；
  脚本打印 `r.err` 或按文案分支时两种话。现在桥按解释器的措辞拼（连接原因取
  `strerror(errno)`），`tests/ssrf-parity.sh` 新增 `dns-fail` / `connect-refused` /
  `userinfo` 三例钉住。
- **原生拒绝消息把栈上的缓冲交给了 `lume_map_put_s`。** 新加的闸门用 `char rmsg[512]`
  拼消息再传进结果 map，而 `lume_map_put_s` 只 dup key 不 dup value —— 编译产物读回的
  `err` 是空串（`len()` 还是 78，指针早已失效）。改为 `lume_alloc_str()` 交出所有权；
  桥里其余 `err`/`body` 一直是字面量或堆缓冲，只有这条是第一个把局部数组交出去的。
- **`bool` 读回成 `int`：`str(get(m, "k"))` 打 `"1"` 而非 `"true"`。** 槽里存 1/0，读器是
  整数那几个，两个原生后端把结果当 i64 用 —— `str(r.ok)`、`json(r)`、`print(r)` 里 `ok`
  全变成 `0/1`，而解释器是 `true/false`；`get(r, "ok", false)` 同理。现在两腿都
  `icmp ne 0` 收成 i1；`http_*` 结果形状的 `ok` 成员也改成 `bool`（推断与发射四处同步）。
  顺带修好 **list 的 bool 元素读**：文本后端把 `i64` 调用结果标成 `i1`，clang 直接拒编
  （`'%t6' defined with type 'i64' but expected 'i1'`），`get([true, false], 0)` 在
  `--compile-text` 下根本编不出来。
- **`get()` 的类型读器把 float 槽的位当 int64 返回。** `get(r, "ok", 0)` 在 `r` 的 `ok`
  是 float 时（`a / b` 永远是浮点除法，§1.6，所以凡是由除法得出的 `ok` 都是 float）读回
  double 的位模式 —— `3.0` 变成 `4613937818241073152`，`get(...) == 3` 在两个原生后端
  恒 `false`，解释器是 `3.0 == 3` → `true`。`lume_map_get_f` 同样把 int 槽的位当 double
  （`3` 读成 denormal），容器槽还会把指针当 double。现在两个读器都按**槽的运行时 tag**
  分派：float 槽进 int 读器按 `int()` 截断、int 槽进 float 读器加宽、字符串/容器维持各自
  类型的零值。`tests/collection-key-parity.sh` 加 2 条对拍。
- **`"字符串" + null` 不再静默拼成空串。** `env()` 取未设置的变量按 §6.1 返回 `null`，
  解释器的 `+` 会报 `line N: operator needs numbers`，两个原生后端却按
  `lume_str_len(NULL) == 0` 拼成 `"host="` —— 一个缺失的配置值被悄悄当成空串。现在
  `lume_bi_cat` 拒绝 null 操作数并抛同一条消息，行号由发射端传入
  （`lume_bi_cat(a, b, line)`），`try()` 捕获的文本与解释器逐字节相同。真·空串不受影响。
  `tests/try-parity.sh` 加 3 条 agree + 1 条 dies（SPEC §1.7b）。
- **`print()` 变参在两个原生后端补齐 —— 之前只肯收一个实参。** 解释器的 `print` 一直是
  变参的（`src/builtins_a_conv.inc` 的 `native_print`：每个实参依次写出、之间一个空格、
  整行一个换行），两个原生后端却写死 `print() takes exactly one argument`，于是
  `print("total", n)` 这类程序只能在解释器里跑（本仓 `tests/for-in-gc.lume` 就是）。
  改法是把行尾交给发射端：`lume_print_*` / `lume_print_slot` / `lume_list_print` /
  `lume_map_print` 现在只渲染值、不再自带换行，新增 `lume_print_space()` /
  `lume_print_nl()` 由 `print` 的发射点按实参个数穿插，`print()`（零参）输出一个空行。
  单参输出与改造前逐字节相同。新增 `tests/print-consistency.lume` +
  `tests/print_backends.sh`（`make print-parity`，挂在 `make test` 下）。
- **`<<` / `>>` 在 libLLVM 后端整块缺失，只有它会报 `bad operator`。** 文本后端的二元
  运算表有 `OP_SHL`/`OP_SHR`，libLLVM 那份没有，所以任何用到移位中缀的程序只在这一条腿
  上编译失败（`tests/literals-bitops-consistency.lume` 第 97 行起全是）。现补上两条分支，
  移位量按 `& 63` 掩码（与 `shl()`/`shr()` 内置和解释器一致，LLVM 对 `>= 64` 是 poison）。
  同时把长期孤立、从未被任何 target 调用的 `tests/bitops_backends.sh` 接进 `make test`
  （新目标 `make bitops-parity`），并把 `literals-bitops-consistency.lume` 纳入它的
  三后端比对。
- **`try()` 捕获到的错误现在能读了 —— 之前文本后端每次都段错误。** `try()` 的
  `{ ok, err }` 把 `lume_error_end()` 的**静态缓冲**直接塞进对象槽，而 `map_put` 只
  复制键不复制值，于是槽里躺着一个没有 lume 字符串头的裸 `char` 数组；打印/回收时被
  当成 `LumeStrHdr` 处理，`try(() => base64_decode("A"))` 之后的 `str(r.err)` 直接
  SIGSEGV。libLLVM 后端没崩，但它那份取器表把 `err` 槽走 tag 严格的 obj 取器，于是
  永远打印 `null` 而不是消息。现在新增 `lume_error_end_str()`（复制成真正的堆字符串），
  且 `err` 槽按**装箱 any** 读（两后端新增 `map_get_ty`，`TY_NULL` 槽统一走
  `lume_map_get_slot`；`rt_arg_type(TY_ANY)` 也补成 `i8*`，否则读出的调用被标成 i64）。
  `str(r.err)` / `get(r,"err",null)` / `str(try(...))` / `if (r.err != null)` 三后端
  逐字节一致。新增 `make try-parity`（23 条对拍 + 3 条必死，挂在 `make test` 下）。
  ⚠️ 仍存的差异：`.ok` 在失败时的静态类型仍是 `fn` 的返回类型，原生读出来是零值
  （`""`/`0`）而不是 `null`，判断成败请用 `.err`（SPEC §6.3 已记）。
- **`/` 与 `%` 不再跳过除数为 0 的检查。** 解释器抛 `division by zero` /
  `modulo by zero`（`try()` 可捕获），两个原生后端发的是裸 `fdiv`/`srem`：`1 / 0`
  回 `inf`、`n % 0` 在 arm64 上直接 SIGFPE，`docs/SPEC.md` §6.3 自己的示例
  `str(try(() => 1 / 0))` 在原生端报「成功」。现在两侧都过 `lume_div_guard` /
  `lume_mod_guard`（抛同一条消息、出错路径回 `0`，`try()` 外仍直接退出），
  `LLONG_MIN % -1` 的 C UB 也一并挡住。
- **libLLVM 后端的 `and`/`or` 以前根本不短路。** 它先把两侧都发射出来再分支，所以
  `x != 0 and 10 / x > 1` 照样做除法，长路径上还会**求值第二次**；文本后端一直是
  对的，两条腿只是靠「急切求出来的值被丢掉」碰巧一致。上面加除零守卫后这个浪费的
  求值立刻变成硬崩溃（`tests/native-consistency.lume` 的短路段抓到），现在右操作数
  只在长路径块里发射。

- **集合访问器的键不再被静默当成 `i8*` 用。** `get(m, 2)` / `put(m, 2, v)` 把 i64
  塞进固定的助手签名：文本后端交给 clang，用户看到的是 `Call parameter type does
  not match`；libLLVM 死在 verify 的 IR 片段上。两边现在都在发射前拒绝
  （`get() needs a string key` / `get() needs an int index`），和解释器的
  `expected string argument` 对齐；浮点下标按解释器口径截断成整数而不是拒绝。
- **`put([1,2], "a", 3)` 以前会编译通过并把列表指针当 map 写下去。** `lume_map_put_*`
  的参数都是 `i8*`，clang 看不见这种类型混淆。现在两个后端按 `native_put` 的口径先查
  接收者与键（`put() needs a map and a string key`），解释器那句 `put() key must be a
  map` 不再只属于解释器。
- **`len()` 与 `keys()` 在 map 上三后端才真正一致。** `len({a:1,b:2})` 解释器给 `2`、
  原生给 `0`（map 字面量是匿名 struct，落进了标量兜底）；`keys(p)` 对 `type` 声明的
  struct 原生直接拒绝，而 SPEC §3.6 的示例是合法的。原生现在用 `lume_map_len` 数键、
  命名 struct 用声明字段数（编译期常量）、`keys` 先装箱成 map 再取键；`len(1)` 这类
  标量按文档静默给 `0`，只有 fn / namespace / enum 这类指针值仍然拒绝。
  新增门禁 `make collection-key-parity`（7 条拒绝 + 13 条对拍，挂在 `make test` 下），
  并加两个 `tests/codegen-refusal-bad/` 夹具进 fuzz 种子回放。
- **发版不再可能给同一个 tag 留下两个 Release 对象。** 每个矩阵腿都调用
  `gh release create ... || true`，两个腿在同一瞬间通过这个"幂等"守卫时 GitHub
  会**两个都接受** —— v0.16.8 就是这样多出一个 0 产物的 Release（`gh release edit`
  随之报 `Release.tag_name already exists`）。创建动作移到独立的 `release-init`
  job（`needs: verify`，仅 tag 触发，`contents: write`），矩阵腿只负责
  `gh release upload --clobber`；`build` 改成
  `needs: [verify, release-init]` 并显式 `if: !cancelled() && needs.verify.result
  == 'success'`，PR 上 `release-init` 被跳过时 `build` 照旧跑。`finalize` 增加一条
  **只读**断言：该 tag 的 Release 数必须恰好为 1，否则红并打印删除命令 —— 保持
  `permissions: contents: read`，不为了让 CI 自愈而放权。

### Changed

- **GitHub Release 页面的正文改成 `CHANGELOG.md` 里对应那一节，不再是自动生成的
  一行 `Full Changelog`。** `gh release create --generate-notes` 只列 commit，而本
  仓的更新说明全写在 CHANGELOG.md 里，于是 v0.16.6 起的三个 Release 页面都只有
  83 字符。新增 `scripts/release-notes.py`：按 tag 抽出 `## [x.y.z]` 小节，查不到
  就输出空、调用方回退到 `--generate-notes`（没写 CHANGELOG 的 tag 照样发得出去），
  另带 `--prev` 从上一个小节推出 compare 链接的基准版本，不依赖浅克隆里的 tag。
  `release.yml` 改用 `--notes-file` 并保留 `**Full Changelog**` 链接；`make
  check-version` 增加一条断言：当前版本必须能抽出非空正文，标题格式漂移时直接红。

## [0.16.9] - 2026-12-15

### Fixed

- **文件操作家族在两条原生后端上补全并对齐了解释器：`mkdir`/`unlink`/`rename`
  以前是 `call to unknown function`，而 `write_file`/`lock_file`/`unlock_file`
  把运行时的 i64 直接当返回值，`print` 打 `1` 而不是 `true`，`if (write_file(...))`
  更是把 i64 喂给 `br i1` —— clang 当场拒绝编译。** 解释器里这几个函数一直返回
  `val_bool`，原生侧少了收窄这一步。现在六个文件内建（`mkdir`/`write_file`/
  `unlink`/`rename`/`lock_file`/`unlock_file`）在两个发射器里都是
  `TY_BOOL` + i1（`icmp ne i64 %raw, 0`），`mkdir`/`unlink`/`rename` 补上
  `lume_bi_mkdir`/`lume_bi_unlink`/`lume_bi_rename` 三个运行时桥
  （`unlink` 只删普通文件、`rename` 拒绝覆盖已存在目标，与解释器同口径）。
  `lume_bi_unlock_file` 原本返回 `void` 却被声明成 i64，编译产物读到的返回值
  是寄存器里的垃圾（实测打 `false`）—— 改成返回 1，与 `native_unlock_file`
  的「解锁永远成功」一致。门禁：`tests/fs-fileops.lume` +
  `tests/fs_fileops_backends.sh`（`make fs-fileops-parity`，挂在 `make test` 下，
  三后端逐字节比对）。
- **文件类内建函数遇到类型不对的参数不再发出非法 IR，`keys()` 的门也不再只拒绝列表。**
  审计 io/collections 两族拒绝路径时发现两类问题。其一, `read_file` / `write_file` /
  `lock_file` 在文本后端和 libLLVM 后端都**没有参数类型门**: `read_file(1)` 直接把
  一个 i64 塞进 `i8*` 参数, 用户看到的是 clang 的 `Call parameter type does not match`
  或者 libLLVM 的 verify 抱怨, 而不是解释器那句 `read_file() needs a path`。现在三处
  字符串参数都走 `cg_crypt_arg`（http_get 早就是这样）: 类型不对时发
  `lume_error_set("...")`, 编译产物在运行时抛出、`try(() => ...)` 抓得住, IR 始终是
  良构的。`lock_file` 的等待毫秒数顺带按解释器的口径接受浮点（`fptosi` 截断），
  不再把 double 塞进 i64 槽。其二, `keys()` 的门条件写成了 `kind == TY_LIST`——恰好
  只拒绝了列表: `keys([1])` 被拒而 `keys(1)` 放行, 于是发出 `lume_map_keys(i64)`。
  现在按「map = 匿名 struct（`map` 与 map 字面量都是它）+ `any` 留给运行时」判定,
  两个后端同口径, 报 `keys() needs a map`。夹具
  `tests/codegen-refusal-bad/keys-on-int.lume`。

### Added

- **`unlink(path)` / `rename(old, new)` 文件内建（与宿主 lume 同步）。** 此前 DSL 无法删除/重命名文件：`write_file` 虽用 rename 原子写但不暴露给脚本层，`lume-lan` / `lume-crm` 只能把待删清单交宿主 worker 代劳。`unlink` 删单个普通文件（不存在/目录 → `false`，有意不提供 rmdir）；`rename` 移动普通文件，**目标已存在即拒绝覆盖**（`false`）；两端都过写侧护栏 `--no-fs` / `LUME_FS_RO=1` / `LUME_FS_ROOT`（不能把文件移出根目录）。注册链齐全：`src/builtins_fs.c` 实现 + `builtins_internal.h`/`builtins_g_wrap.inc`/`builtins.h` 包装 + `interp_g_seed.inc` + `typecheck_d_scope.inc`；`test-fs-root.lume` +32 断言（正常 + 只读两轮，覆盖删除/移动/拒绝覆盖/逃逸/RO），`make fsroot-test` 与 `make check` 全绿。`docs/LUME.md` 与 `--no-fs` 帮助文本同步。

- **`make fuzz-campaign`：把「跑一轮更长的探索」变成一条可复现的命令。**
  README 里一直写着「本地战役抓到过 X」，但入口只有 `make fuzz`（30 秒）和
  `make fuzz-llvm`（60 秒）——真抓到东西的那几轮是手敲 `./out/fuzz_lume_... 
  -max_total_time=300`，参数还各自不一样（漏了 `-rss_limit_mb=0` 就会看到 Darwin
  上那 8+48 字节的假泄漏，漏了 `LSAN_OPTIONS` 就会看到 `LLVMVerifyModule` 的 1 字节
  假泄漏）。现在两条后端各跑一段 `FUZZ_CAMPAIGN_SECONDS`（默认 600 秒），语料从
  `tests/` 重新铺、artifacts 留在 `out/fuzz-artifacts/`，Darwin 上该带的 suppression
  已经带好。它**不是**判定门禁：干净的一轮不说明下一轮也干净。

### Changed

- **`make fuzz-ci` 拆成两条独立的腿，libLLVM 那条的预算是 8000 而不是 4000。**
  0.16.8 修的那个 double free 出现在第 3538/4000 个单元——预算刚好被一个 bug 走到底，
  这种门禁只是抽奖。现在 `fuzz-ci-text`（文本后端，阶段 1 种子回放 + 阶段 2 两万次）
  和 `fuzz-ci-llvm`（libLLVM 后端，阶段 3 回放 + 阶段 4 八千次）各自持有语料目录
  `out/fuzz-corpus` / `out/fuzz-corpus-llvm`，`fuzz-ci` 仍是两者的组合、本地一条命令
  跑全。CI 里对应两个并行 job（`fuzz` 20 分钟、`fuzz-llvm` 40 分钟）：之前两条腿串在
  一个 job 里，文本腿把语料养到 600 多个单元、单项 67 KB 之后，libLLVM 那条掉到 12
  单元/秒，整条链的墙钟时间随前一段的运气浮动；分开之后各自从 183 个种子起步，
  互不拖累。CI 的 libLLVM job 上预算再放大到两万次（runner 上 8000 次只要 66 秒，
  Mac 本地要 328 秒——那边便宜得多，本地默认仍留 8000 让门禁跑得完）；`make fuzz-llvm`
  这个 60 秒的探索目标也改用 `out/fuzz-corpus-llvm`，不再往文本腿的语料里写。

## [0.16.8] - 2026-12-14

### Fixed

- **libLLVM 后端在指标函数的拒绝分支里对 `LLVMValueRef` 调 `free()`（fuzz 阶段 4 抓到的
  double free）。** `bs_call` 要求五个数值，`bs_call(100.0, 100.0, 0.05, 0.2, 1 > 0)`
  的第五个是 `TY_BOOL`，于是 `lvcg_bi_metrics` 的五数门拒绝它——而拒绝分支里照着文本
  后端的写法 `free(a0.v) ... free(a4.v)`，可这里的 `Val.v` 是模块自己的
  `LLVMValueRef`，两个参数摘下同一个常量时就是一次 double free（ASan 栈顶
  `cg_stmt` ← `cg_block` ← `cg_def`）。这类 `free(<val>.v)` 在 `llvm_*` 里共六处
  （五数门、`z_test`、`tstat`、`chisq_stat`、`matmul` 两处），全部删除：这些指针由
  `LLVMContextDispose` 释放，本层一个都不该碰。夹具
  `tests/codegen-refusal-bad/bs-bool-t.lume`；`check-errv-frees` 新增反向规则——
  `llvm_*` 里出现 `free(<val>.v)` 直接判红（带自测）。这也正是 seed 改成 HEAD 派生
  后第一次 push 就抓到的东西：同一个 commit 换 seed，语料终于走到新的组合。

### Changed

- **`make fuzz-ci` 的 seed 改成从 HEAD 派生（同一个 commit 同一段变异流，换 commit 换新流）。**
  原先 `FUZZ_CI_SEED` 是一个固定常量：每次 push 都从同一段 RNG 状态出发，头一天之后
  基本只在重跑已经走过的组合——这次那个 23 字节的 checker 崩溃就是本地随机战役抓到的，
  门禁没抓到。现在 `FUZZ_CI_SEED` 由 `git rev-parse --short=8 HEAD | cksum` 派生
  （POSIX cksum，不依赖 runner 的 awk/sed；无 git 的发布 tarball 回落到 20261213）：
  同一个 commit 在任何 ref 上都是同一个 seed，红了照旧能复现（日志打印 seed，也能
  `make fuzz-ci FUZZ_CI_SEED=<值>` 传回去），换 commit 则是一段新的搜索。四阶段全部
  在 `495dc33` 上以 seed 4168616657 跑通（205 / 20000 / 1046 / 4000 runs）。

## [0.16.7] - 2026-12-13

### Fixed

- **`cg_unary` 在一元负号拒绝时漏掉已求值操作数的名字（fuzz 战役抓到的 5 字节泄漏）。**
  `-v()` 里 v 没有返回类型，`cg_call` 的 no-return-type 分支按解释器语义给出 `null`
  这个名称字符串，一元负号拿到 `TY_NULL` 后走 `ERRV`——名字已经求值出来了，归本层
  所有，但拒绝时直接返回，每次漏 5 字节。`check-errv-frees` 门禁同时补上了这个形状
  （`if (!x.ty || ...)` 后紧跟 `ERRV`，此前只认 `!x.v || ...`），`cg_unary` 是它
  当时唯一命中的点。夹具 `tests/codegen-refusal-bad/unary-neg-void.lume` 让语料回放
  以 ASan 覆盖这条路径。

## [0.16.6] - 2026-12-13

### Added

- **libLLVM 后端也有 fuzz 腿了（`make fuzz-llvm`，并进 `make fuzz-ci` 的阶段 3/4）。**
  `src/fuzz_target.c` 加了一个编译期开关：`-DLUME_FUZZ_LLVM=1` 时同一个语料走
  `backend_llvm_emit_ir`（AST → C API 建 IR）而不是文本后端。此前这个后端只有
  `make asan` 里那一组手写夹具的覆盖，夹具之外的形状等于没被 sanitizer 跑过 ——
  它上线当天就在语料回放里抓到三处拒绝路径泄漏（见下面 Fixed）。CI 侧抄文本腿的
  口径：先全种子回放（阶段 3），再跑 `FUZZ_CI_LLVM_RUNS=4000`（阶段 4，同 seed）；
  没有 libLLVM 的树两段都打印 skipped 而不是假装绿。

### Fixed

- **checker 在「同名 `let` 遮住 `func` 声明」时按闭包签名检查函数体，NULL 数组越界
  读（CI fuzz 阶段 2 抓到的崩溃）。** `let f = (x) => x;` 后跟 `func f() {}`：Pass C
  已把声明注册进作用域，所以 `let` 那条报「duplicate declaration」，但**收集用的那
  一遍走查不会因诊断停下**，接着检查 `func f` 的函数体时按名字查回来的却是闭包类型
  （`count = 1`），而声明本身没写参数（`names == NULL`）——`ck_fn` 的参数循环于是
  `names[i]` 解引用 NULL（`ck_ctor_shadow`，UBSan load of null pointer + SEGV）。
  修法：注册时把函数类型反向标到自己的声明节点（`Type.func`），检查函数体只认这个
  身份；名字被遮住时改用声明自己写出来的签名重建，不再借别人的类型。这个形状在语料
  里是第一次出现（本轮新增三个夹具改变了变异流），`tests/fuzz-bad/fn-decl-shadowed-by-let.lume`
  钉住「拒绝但不崩」。
- **libLLVM 后端三条拒绝路径漏放自己申请的临时数组（fuzz 腿抓到的，都是正常拒绝，
  不是崩溃）。** 三处都是同一个形状：`xmalloc` 出 scratch 数组后直接 `ERRV`/`ERRX`
  返回，数组没人放。`Val.v` 在这个后端是 `LLVMValueRef`（IR 自己持有），所以只需要
  放数组本身：`cg_def` 的 `pts`/`pv`（每拒绝一个函数 8 字节，参数类型推断不出来时
  到达，`ERRX_DEF` 走和成功路径同一套收尾）、`cg_call` 的 `avs`/`ats`（实参类型没有
  codegen 型时 8+8 字节，`ERRV_CALL`）、`lvcg_bi_random` 的 `av`（操作数类型没有对应
  flavour 时 argc*8 字节）。三处都由 `make fuzz-ci` 阶段 3 的种子回放钉住；新增
  `tests/codegen-refusal-bad/untyped-param.lume` 专门覆盖第一处。

## [0.16.5] - 2026-12-13

### Added

- **新门禁 `check-errv-frees`（进 `make check`）：类型门拒绝一个已求值的值时必须先
  释放它。** 0.16.4 那两条泄漏都是一条形状——`Val a = cg_expr(...)` 拿到一个 `%tN`
  名字（`val_make` / `emit_instrf` 都是 xstrdup），随后 `if (!a.v || !a.ty || 类型不
  对) ERRV` 早退，名字就没人放了。这类漏真跑 `lume build` 看不见（进程随即退出），
  只有 LSan 抓得到，而 fuzz 是概率性的：三轮战役一共手工翻出 20 多个同型点。现在
  `tests/check-errv-frees.py` 扫 `src/*.{c,inc}`，只认 `if (!x.v || ...)` 这一种形状
  （`!x.v` 单独出现属于「求值就失败、没东西可放」，`if (!fn)` 那类按目标类型判断的也
  不在射程内），带 `--self-test` 自证两种判定都还活着。拿 `b658a6d` 的源码回放，它
  精确点名了当时修掉的 21 处；`llvm_*.inc` 整体跳过——那里的 `Val.v` 是
  `LLVMValueRef`，`free()` 反而是 bug。

- **顶层 let 表达式的表归属回归（`make letexpr-top-test`，并入 `make test`）。**
  `tests/letexpr-top-capacity.lume` 用 8 个顶层绑定把 pass 1.7 预扫表填到首档容量，
  再补一条顶层 let 表达式逼出一次增长；`tests/letexpr-top-sparse.lume` 则从空表起步。
  两个夹具都断言值，防止「不崩了但槽位错位」。同两个文件也进了 `make asan` 的发射腿
  （两个后端各一遍）与 `make fuzz-ci` 阶段 1 的种子回放。

### Fixed

- **顶层 let 表达式会让 L_top 的预扫表被释放两次（自由 fuzz 战役抓到的 double
  free）。** pass 1.7 把顶层语句预扫成一张 locals 表，发射 L_top 时 `cg_def` 以 preset
  模式**浅拷贝**它——驱动侧和函数侧共用同一个 `v`（`codegen_emit_ir` 收尾
  `asgs_free(&top_locals)`）。顶层 let 表达式（以及 match 臂）只在发射期 `asg_push`
  新增绑定，一旦把表推过容量，`xrealloc` 会搬走整块内存：驱动侧仍握着旧指针，收尾时
  二次释放（1536 字节块，ASan 报 `attempting double-free`，free 栈落在
  `asgs_free`）。顶层表为空时症状相反——发射期新分配的整块没人释放（384 字节泄漏）。
  修法：`cg_def` 的 preset 分支在丢弃浅拷贝前把增长后的活指针发布回
  `g->preset_locals`，由驱动侧统一释放，两个后端（`codegen_stmt_f_fn.inc` /
  `llvm_cg_stmt_d_def.inc`）同一改法。旧代码上两个新夹具分别稳定复现 double-free 与
  384 字节泄漏，当前树为 0。

- **`tests/spawn-smoke.lume` 的 env 断言不再和子进程抢时序。** `spawn(["env"],
  {env: ...})` 之后紧接一次 `proc_read(handle, "stdout", 2000)`，忙的 runner 上
  `env` 还没写出字节就读回空串，断言红、子进程却正常 exit 0（ubuntu CI
  2026-12-13 抖动，本机 8 连跑不复现）。改成有界切片抽干（20 × 200ms），与同一
  文件里 stream 那段的写法一致——这条用例验的是 env 契约，不是读的时序。

## [0.16.4] - 2026-12-13

### Changed

- **`make fuzz-ci` 的战役阶段从「跑满 N 秒」改成「跑满 N 次 + 固定随机种子」。**
  按墙钟计时的门禁是台机器相关的：同一个 commit 在 tag 分支绿、在 main 红，因为两个
  runner 在计时器响之前走到的变异不同（2026-12-13，`cg_map_lit` 那处 4 字节泄漏就是
  这么漏网的）。现在 `FUZZ_CI_RUNS=20000` / `FUZZ_CI_SEED=20261213` 固定住变异次数与
  起始 RNG，红的那次可以用同两个数字在本地复现。真正要「撞见新东西」仍是
  `make fuzz`（30 秒、不固定），两种模式的意图分开写进了 Makefile 注释。

### Fixed

- **内建调用「求值完再因类型拒绝」时不再漏掉实参名。** fuzz 战役在 `make
  fuzz-ci` 上报出 4 字节泄漏（`xstrdup` ← `emit_instrf`），一路追下去是一整类
  形状：实参先 `cg_expr` 求值造出 `%tN`，随后静态类型不符就 `ERRV` 早退，那个
  名字没人放。逐处补上释放，覆盖 `mean/variance/stddev/…` 这类「needs a list」
  门（15 处）、`upper/lower/capitalize/trim`、`shuffle`、`len`、`push`、`put`、
  `m.field` 赋值，以及 accessor（与 `get()` 共用 `drop_vals`，一并释放可选的
  第三个默认值）。
- **新增 `tests/codegen-refusal-bad/`：六条 codegen 拒绝路径的回归夹具。** fuzz 战役
  是概率性的，上面两条修完不代表下次还能被撞到；这六个小程序（`len()` 收 map、map
  字面量值类型无 helper、`push`/`shuffle`/`upper`/`mean` 的类型门）走的是「实参已求值
  → 类型不符 → 早退」的同一条形状，在 `b658a6d` 之前的树上逐个报 4 字节泄漏、在当前
  树上为 0。它们混在 `tests/*.lume` 里被 `fuzz-ci` 阶段 1 的种子回放和
  `make fuzz-driver` 的 Windows 回放一起覆盖，不再依赖运气。

- **map 字面量的值类型不被接受时，已经建好的 map 名也一并放掉。** 同一次战役的
  另一处：`map_put_fn` 返回 NULL 早退时只释放了 key 和 value，`lume_map_new`
  那一步造出的 map 名（4 字节）留在堆上。

## [0.16.3] - 2026-12-13

### Changed

- **fuzz 目标把文本 IR 发射也纳进来了。** 原来只喂「解析 → 类型检查」，现在
  checker 干净时还会调 `backend_emit_ir(...)` 把文本后端跑一遍（IR 写
  `/dev/null`，不涉及 clang 与链接）——gated 在 checker 通过之后，因为真实路径
  只有被接受的程序才进 codegen，放别的形状进来只会产出一堆没人能踩到的崩溃。
  覆盖边数从 5,086 涨到约 14,700，种子回放一轮就抓出 9 处泄漏（见下）。

- **libFuzzer 战役现在能在 macOS 本地跑。** `src/fuzz_target.c` 的
  `LLVMFuzzerTestOneInput` 原来只在 `__linux__` 下编进去，配合 Makefile 里那句
  「macOS 没有 fuzzer 运行时」的老结论，等于把本地 fuzz 关在门外——实际上
  Homebrew 的 LLVM 一直带着 `libclang_rt.fuzzer_osx`。现在 Linux 与 Apple 目标
  都编这个入口，`FUZZ_CC` 未指定时优先用 `/opt/homebrew/opt/llvm/bin/clang`。
  本机首轮战役 100,967 次执行 / 301 秒、新增 2,557 个语料单元，无崩溃无泄漏。
  - 顺带补两个坑：切编译器后旧对象会被复用，Apple clang 与 Homebrew LLVM 的
    ASan 运行时不兼容，只在链接期报 `___asan_version_mismatch_check_apple_clang_*`
    ——现在 `build-fuzz/.cc` 记录编译器串，变了就重编。
  - libFuzzer 的 RSS 看门狗是个从不 join 的线程，Darwin 上 LSan 会把它那 56 字节
    报成泄漏、让种子回放阶段假红。macOS 上改用它自己的 malloc 上限
    （`-rss_limit_mb=0 -malloc_limit_mb=2048`），泄漏检测照旧开着。

### Fixed

- **route handler 里的 `while` 不再按错位的作用域标记截断 locals 表。**
  `cg_route_handler` 会把 handler 当独立函数重建一张 locals 表再扫一遍，但没有像
  `cg_def` 那样把 `wh_idx`（`while` 作用域标记的读写游标）回退到本次扫描的起点，
  于是 handler 里的 `cg_while` 读到的是**顶层预扫**留在那个位置上的计数——那是按驱动
  的 locals 表量的，用来截断 handler 自己的表会越过它的 `cap`，`asg_find` 随后遍历
  未初始化的 `Asg` 条目，在 `strcmp` 上拿到野指针。两个后端都补上了基线重置，并在
  `cg_while` 里加了「标记只能隐藏本表确实拥有的绑定」的钳位。GCC 无 ASan 的
  `fuzz-driver` 种子回放在 `tests/sse-stream.lume` 上稳定复现（SIGSEGV，`g->locals`
  的 `n=10` / `cap=8`），修完全部 171 个种子返回 0。

- **codegen 每次拒绝都把自己已经造出来的 IR 名字放掉。** 这些是编译失败路径：
  真跑 `lume build` 时进程随即退出，泄漏看不出来，但在 fuzz 里是实打实的漏。
  一并修掉的九处（都是 fuzzer 先报出来的）：
  - `codegen_emit_ir` / `codegen_emit_ir_multi` 的失败分支没有 `irbuf_free(&ir)`
    （7 处），以及 `top_fn` 在 `cg.err[0]` 分支前就被丢掉（2 处，两文件各一）。
  - `emit_get_call` 的各个拒绝分支：`m`/`k`/`d` 三个操作数名都是 malloc 出来的，
    早退时一个都没放；现在统一走 `drop_vals`，并且每个槽位取走即置空，走过的
    分支再调用也不会二次释放。
  - `cg_binary`：操作数求值失败、字符串与数字混算、浮点 `%`、未知运算符、除法
    与移位造不出来这几条路都漏两个操作数名。
  - `cg_assign_expr`：`coerce` 在类型本来就匹配时会把名字原样交回，于是前一条
    语句留下的 sticky error 会让这个临时名在这里被丢掉。
  - `cg_call`：实参循环里两处拒绝（非类型化 map 实参、参数类型拼不出来）漏掉
    已经求值的那几个实参名与两个数组。
  - `cg_bi_text` / `cg_bi_collections`：双操作数内建的类型不符拒绝点（`contains`
    / `split` / `join` / `replace` / `substr` / `fmt_cents` / `str_match` /
    `multipart`），以及 `str()` 收到枚举值、`int()`/`float()` 收到不可转换类型、
    `exp`/`log` 收到非数值、`bool()` 收到不可转换类型。
  - 顺带修了 `LUME_HAS_SQLITE` 下内建实参 coerce 失败与 `lume_bi_*` 参数分发
    两处同样的漏放。

## [0.16.2] - 2026-12-13

### Fixed

- **空表检查补齐第二种形状：`let a = []; f(a);`。** 0.16.1 那条规则只认字面量
  `[]`，而绑定的空表同样没有元素类型，编译端一样拒（一个函数名只有一个签名，
  看到 `?[]` 就报错），检查器却放过。类型上区分不了——空字面量和「元素没推出来的
  表」都是 `list`(any)，早先按类型判断的版本正是这样误伤了
  `tests/optim-consistency.lume`——所以改由符号表记形状：`CSym` 多一个
  `empty_list_init`，只在**无标注、初值是空字面量**时点亮，第一次非空赋值就熄灭
  （`let a = []; a = [1.0]; f(a);` 是合法写法，不能被误伤）。
  - 门禁补两例：绑定形状必须被拒（报错点名是哪个变量、怎么声明），后来被赋值定型
    的绑定必须通过。

## [0.16.1] - 2026-12-13

### Added

- **`matmul` 按「整行」多线程，逐位结果不变。** 稠密乘法此前是纯串行嵌套循环
  （`src/rt_05_stats_tests.inc` 的 `lume_bi_matmul` 与
  `src/builtins_math_quant_linalg.inc` 的 `native_matmul`，三后端共享同一份 C
  kernel）。现在按**整行**切给 pthread 工作线程：每元素仍 k 升序累加、乘加显式
  走临时量、`FP_CONTRACT` 关闭，所以一个值的位模式与线程数、线程归属都无关——
  `tests/blas_backends.sh` 的逐位门禁照旧成立。只有调度变了。
  - 阈值 262144 次乘加（=64³）以下保持串行，块数上限 8（再细的块不值当）；
    `pthread_create` 失败的那块就地内联执行，绝不丢行。
  - POSIX only（`__APPLE__` / `__linux__` / `__unix__`）：Windows lane 的链接行
    本来就没有 pthread，那条线保持串行；两处生成可执行文件的链接行
    （`backend.c`、`backend_llvm.c`）与 `Makefile` 的非 Windows 分支补 `-pthread`。
  - 助手函数各自留在片段内（`rt.c` 与 `builtins_math.c` 两个 TU 各一份 static），
    不新增头文件：`rt_parts.h` 的 `RT_PART_LIST` 是 `build/rt.o` 陈旧判定的唯一
    依据，新增头文件不会被 stat，会留下旧对象。
  - 实测（Apple M·8 核·**先预热再计时**，矩阵只建一次）：256³×100 wall
    0.85s → 0.27s、512³×25 wall 2.25s → 1.18s（这一轮只有线程，没有下面的 4 列
    展开）；user time 几乎不变——省的是墙钟，不是工作量。
  - `LUME_MATMUL_MT=0` 强制串行（不是性能旋钮，是让同一份二进制自证两种调度
    输出一致）。

### Added

- **matmul 内层按 4 列展开，逐位结果仍不变。** 单累加器让每个输出元素卡在一条
  加法依赖链上（double 加法延迟 ~4 周期），核函数因此只跑到峰值的一小截。现在
  一次算 4 列：4 条独立累加链，每条仍然是 k 升序 + 显式 mul-then-add，所以每个
  元素的位模式与展开前完全一致（独立 C 对照：`memcmp` 逐位相同），8 条链没有更好
  的表现，就停在 4。
  - 独立核函数对照（8 核·`clang -O2`·仅算内核、不含建表与拼 list）：512³
    20.5ms → 7.5ms，1024³ 296ms → 142ms。
  - 端到端（同上预热口径，`LUME_MATMUL_MT=0` 只看展开的效果）：256³×100
    0.85s → 0.41s，512³×25 2.25s → 1.40s。
  - 两者叠加（对比本轮之前的纯串行实现）：256³×100 0.85s → 0.17s（约 5×），
    512³×25 2.25s → 0.57s（约 4×）。

### Added

- **`blas.mat_vec` 改走同一条 C kernel（v0.1.0 → v0.2.0）。** 之前是纯 lume 的
  点积循环——`examples/bench_loop.lume` 把它量成「C 0.15s vs lume 2.47s ≈ 16×」，
  说的就是这一处。现在把 x 当作 p×1 的列矩阵交给 `matmul`：累加契约完全一致
  （元素 k 升序·显式 mul-then-add·无 FMA 紧缩），所以结果**逐位相同**，顺带免费
  拿到行并行与 4 列展开。
  - 形状不规整（空向量 / 行长与 `len(x)` 不等）一律退回原来的纯 lume 循环，
    连行长不足时读越界的报错都保持原样——快路径只覆盖规整输入，不改语义。
  - 实测（8 核 Apple M·预热后·512×512 调 200 次）：user 0.43s → 0.09s，
    wall 0.52s → 0.11s（约 4.7×），两次运行的校验和一字不差。
  - 门禁补三处：96×96 的 mat_vec 与手写点积 `bdmv == 0`（真的走快路径）、
    行长 3 配 len(x)=2 的「忽略多余列」用例、空向量按行数出 0.0 的用例。
    顺手踩到编译后端的一个既有严格性：字面量 `[]` 是 `?[]`，不能当 `float[]`
    传参（解释器会放过）——测试里改用带类型的空容器。

### Fixed

- **`--check` 不再放过把空字面量 `[]` 传给已定型 list 形参。**
  `func f(v: float[]): int` 配 `f([])` 以前能过 `--check`、解释器也照跑，但
  `--compile-text` 拒绝：编译端把 `[]` 视作元素类型未知的 `?[]`，撞上「一个函数名
  只有一个签名」的规则，报 `argument 1 of 'f' is a ?[]`。现在检查器在**实参本身就是
  空 `[]` 字面量**、形参又是具体元素类型的 list 时直接报错，并把绑定写法写进提示
  （`bind it first: let v: float[] = []`）。
  - 规则刻意只认字面量。第一版把「元素类型未知的 list 值」一并拒掉，`make test`
    立刻在 `lib-backends` 的 `optim: text backend` 挂掉：`tests/optim-consistency.lume`
    里的 `ey` 在检查器中同样退化为 `list`(any)，而编译端的扫描器能从元素推出
    `float[]`，那个程序本来就能构建。
  - 残留形状：`let a = []; f(a);` 仍只在编译期被拒。检查器中这两种形状都是 `any`，
    符号表又只存 `name/type`、不保留初始化节点，无从区分——所以门禁不对它断言，
    只在脚本里留注释说明为什么。
  - 新门禁 `tests/typecheck-empty-list-arg-gate.sh` 接入 `make check`：字面量被拒
    （含「报第几个实参」的位置校验），显式标注、任意形参、嵌套用法仍照旧通过。

### Changed

- **计时口径：新链接的二进制首跑要预热。** macOS 对刚写出来的可执行文件做一次
  代码签名校验，首跑会多出 0.5–1s（`user` 近 0，纯粹在等）。本轮早期几次"多线程
  没提速"的读数就是这么来的：同一个 exe 第二次跑就归零。现在 benchmarks 一律先跑
  一遍再计时，`examples/bench_matmul.lume` 头注也写明了这一点。

- **`blas-consistency.lume` 增加 96×96 段。** 3×3 的用例远在并行阈值之下，
  加了也测不到线程；96³ = 884736 次乘加超过阈值，于是 `blas_backends.sh`
  现在真的跑多线程，并额外用 `LUME_MATMUL_MT=0` 再跑一遍，逐字节对比两种调度的
  输出（串行/C 内核互证仍是 `bd == 0` 的精确判据，不受打印位数影响）。


### Changed

- **TODO 勾选归一化，并新增 `make todo`。** 三条未勾选项都不是本仓的待办：`spawn()`
  的余量在外部 `resolve-lume` 的 sidecar 迁移；P19 的 AEAD 兼容测试只在选 (a) 时
  才唤醒（verdict 选的是 (b)）；retention scheduler 那条指向的 agent-httpd P3 已在
  2026-12-07 关闭（无通用 hook、外部 cron + 一次性 CLI），现把该结论直接写进条目。
  三条一并标 `[x]`、推理保留，本仓未勾选项归零；`make todo` 打印的就是这份队列。

- **`make check` 现在覆盖 `examples/` 下全部 24 个示例。** 手写清单只列了 8 个
  （hello / lang-basics / stats / modules app / native-fact / native-bench /
  http-get / regex-smoke），于是 `quant.lume`、`portfolio.lume`、四个 demo 脚本
  这些从来不过 `--check` —— 在里面写错类型，`make check` 一样绿。`--check` 是
  解析 + 类型检查，单文件毫秒级，没有省的必要，所以改成
  `$(wildcard examples/*.lume)`。负向用例仍在 `/tmp`，不进 `examples/`。

- **`docs/DEVELOPMENT.md` 的「常规操作」补齐 lint / todo，并改对 `make check` 的
  说明。** 清单里 `make check` 还写着"类型检查全部语言示例（make 依赖）"，但那条
  目标现在以 lint 打头、后面跟着八条结构守卫和三个原生 gate。清单与 Makefile 对齐
  后，读文档就知道 `check` 已经能挡住什么。

## [0.16.0] - 2026-12-12

### Added

- **`make privacy-audit`: the whole object database, judged against a
  recorded baseline.** `check-repo-privacy.py --all` was red on every run for a
  reason nobody could act on: this repository's public history carries a private
  repo name in 19 versions of `CHANGELOG.md`, and removing them would take a
  force-push. A gate that is permanently red is a gate nobody reads -- and the
  one leak that *could* still be fixed (a new one) would have been buried in the
  same output.

  `--all --baseline <file>` excuses findings by **blob id**, which is the safe
  granularity: an id hashes its content, so new content is a new id and a fresh
  leak cannot hide behind an excused entry. The baseline is refused unless
  `--all` is given -- excusing the tree you are about to commit is the one thing
  it must never do -- and the audit prints how many blobs it excused on every
  run, so the list cannot quietly become the whole answer. Entries that no
  longer resolve (history scrubbed) are warnings with "prune this", not
  failures.

  `scripts/privacy-historical-baseline.txt` holds those 19 ids and says what
  they contain, without spelling it. Verified by mutation: drop one entry and
  the audit fails naming exactly that blob; add a nonexistent id and it warns
  instead of passing silently; shorten an id to 10 chars and it is refused
  (`--baseline` needs a full 40). The guard's self-test grew the matching
  cases: listed id excused, unlisted id not, empty baseline excused nothing,
  worktree entry (no id) never excused, short id rejected -- 5 rules live.

  Same commit: four source-tree gate targets that were missing from `.PHONY`
  (`check-inc-globs`, `check-frag-refs`, `check-file-size`, `special-fn-parity`)
  are listed now. Without that, a stray file in the repo root with the gate's
  name makes make skip the gate and exit 0 -- the exact failure the `.PHONY`
  comment above the list warns about, and the four gates most likely to be
  skimmed because their names look like files.

- **`make check-inc-globs` fails when a fragment set resolves to no files.**
  Every fragment dependency is `$(wildcard src/<set>_*.inc)`; a typo in one of
  those patterns makes the set silently empty, the dependency disappears, and
  the variant directories (`build-asan/`, `build-pack/`, `build-fuzz/`) link
  stale objects -- the exact failure the `*_INCS` sets exist to prevent. The
  target asks one question per set: does it resolve to at least one file? It is
  wired into `make check`, and `INCS_SETS` is the list a new set must be added
  to.

  Two details that mattered. The loop is expanded with `foreach`, not a shell
  `for`: set names are make variable names, so `$($(v))` only has a value
  inside a make-level loop. And the check reports only the sets that are empty
  rather than failing wholesale -- a mutation that renamed the `cgexpr_*.inc`
  pattern printed one line naming `CGEXPR_INCS` and nothing else, which is what
  makes the message actionable.

- **`make special-fn-parity` compares the duplicated numerical core against
  `rt.c`'s copy.** The file header has always said "keep the series / continued
  fractions byte-for-byte in step with rt.c or the three backends drift", with
  nothing enforcing it: the interpreter links the builtins copy (it does not
  carry `rt.c`), compiled binaries link the rt copy, and no test compared the
  two. A one-sided fix to the incomplete-gamma series would give the
  interpreter and the native backends different answers for the same `chisq_p()`
  call -- each side internally consistent, so nothing else in the suite sees it.

  `tests/special-fn-parity.sh` extracts the four shared functions
  (`igamma_series`, `igamma_cf`, `ibeta_cf`, `bi_gamma_sample`) from both sides
  and diffs them after normalising the three differences that are allowed to
  exist: comments (rt carries an "exp underflow" note the builtins copy does
  not), the RNG entry point name (`rng_next` vs `bi_rng_next` -- different
  binaries, same stream), and whitespace. Both sides are concatenated from
  their fragments first, and an unmatched glob is a hard error rather than an
  empty side that would compare equal.

  Mutation-tested: changing `-745.0` to `-745.5` in
  `builtins_math_stoch_a_special.inc` fails the check and prints the differing
  line; restoring it passes.

- **`make check-frag-refs` and `make check-file-size`: two source-tree
  guards for the fragment layout.**
  Imports in this tree are hand-written lists of `#include "…inc"` lines, and
  both ways that can go wrong are silent. An orphaned fragment — the output of
  an aborted split, which is not hypothetical: this very series left a 1206-line
  copy of `builtins_math_stochastic.inc` behind under a script-generated name,
  and it was committed by a `git add src/builtins_math_stoch*.inc` glob before
  anyone noticed — is never compiled, but it shows up in grep, in editor symbol
  lists and in review as if it were live code. A dangling include only fails
  when that translation unit happens to be compiled, so a check run on the
  default backend passes while `build-asan/` keeps its old object.

  `check-frag-refs` asserts every `src/*.inc` is included by exactly one file
  (two indexes including the same fragment would define its statics twice) and
  that every `#include "….inc"` resolves. `check-file-size` holds the 1000-line
  ceiling that the splits exist to maintain, over `.c` and `.inc` alike — an
  index that grows past it is a file that wants another split.

  Both are mutation-tested: a stray `src/zz_orphan.inc` and a renamed include in
  `builtins.c` each fail the first; a 1001-line file fails the second.

### Changed

- **`llvm_cg_call.inc` (1161 lines) is now an index over seven fragments.**
  `llvm_cg_call_{a_rt,b_get,c_clo,d_get,e_bi,f_call,g_mem}.inc`
  (24/73/210/317/119/360/50 lines); the index keeps the header and the
  `llvm_fill_defaults` forward declaration: 28 lines. No Makefile change:
  `LLVM_INCS` already matches the new names.

  The 80 builtin branches were already extracted into
  `llvm_cg_call_bi_*.inc`; these seven cover the rest: the runtime declaration
  shims, the map-key shape and get-flavour lookups, the four closure-call
  paths, `get(m,k[,default])` with `acc`, `cg_builtin` (which still includes the
  five `bi_*` fragments, so the nesting is one level deeper), `cg_call`'s five
  dispatch lines, and `cg_assign_mem`.

  Third time in this series that the file's own header bit: line 3 closes the
  opening comment inline (`Do not compile this file on its own. */`), so the
  fragment table is spliced after line 2 and that sentence is carried into the
  rewritten banner rather than left stranded.

- **`llvm_cg_stmt.inc` (1157 lines) is now an index over seven fragments.**
  `llvm_cg_stmt_{a_arm,b_loop,c_branch,d_def,e_fn,f_json,g_ret}.inc`
  (64/181/253/240/113/104/195 lines); the index keeps the header and the seven
  includes: 26 lines. No Makefile change: `LLVM_INCS` is
  `src/llvm_cg_*.inc` and already covers the new names.

  The seams are function boundaries the file already had: the match-arm scope
  primitives with the for-in element type, `br_to` with the three loop forms,
  `cg_if` with the statement dispatcher and `cg_block`, `cg_def` on its own
  (it is the largest single function and the one place parameters, the return
  slot and the body are laid out), then `cg_function`/`cg_closure`/
  `cg_route_handler`, the two JSON helpers a route handler uses, and
  `cg_handler_ret`.

  One header detail cost a build: the file's first comment closes inline on its
  third line (`Do not compile this file on its own. */`), so splicing the new
  fragment table in front of it left a stray `*/` and a stray prose line --
  "expected ';' after top level declarator" at line 15. The third attempt keeps
  that sentence inside the rewritten banner.

- **`builtins_math_stochastic.inc` (1206 lines) is now an index over seven
  fragments.** `builtins_math_stoch_{a_special,b_rng,c_rand,d_sim,e_bs,
  f_copula,g_wrap}.inc` (166/142/328/141/200/98/121 lines); the index keeps the
  header banner and the seven includes: 31 lines. No Makefile change was needed
  -- `MATH_INCS` is `src/builtins_math*.inc`, which already matches the new
  names, so the dependency set covers them by construction.

  The seams are the sections the file already had: the incomplete gamma/beta
  series and continued fractions with the erf/normcdf/norminv wrappers, the
  PCG32 state and basic draws, the rest of the distributions, the path
  simulators, Black-Scholes with the z/t/chi-square/F tests, the copulas, and
  the VM wrappers around gamma/lgamma/igamma/ibeta and the three CDFs. One
  banner ("Financial path simulators + Black-Scholes") covers two fragments; it
  stays at the top of `d_sim` rather than being duplicated, since `e_bs` opens
  on `bi_bs_valid` and needs no prose to be found.

- **`codegen_scan.c` (1060 lines) is now an index over seven fragments, and
  `infer_node_type` is cut three ways inside one function.**
  `codegen_scan_{a_shape,b_infer,c_call,d_str,e_tail,f_infer,g_scan}.inc`
  (89/55/198/172/99/147/272 lines). The index keeps the header, the ten
  includes and the two forward declarations: 50 lines.

  `infer_node_type` is 676 lines and one `case N_CALL` of it is 469, so the
  seams had to go inside the function: `c_call` (namespace member, closure
  variable, HOF, len/env/argv/now/conversions/sqlite/tx/handler/try/range/sort),
  `d_str` (string tools and scalar casts), `e_tail` (json/get/native fallback
  and the case's closing brace). Fragments are plain text spliced into one
  translation unit, so a case body spanning three files is legal — but it is
  also why `tests/case-parity.sh` had to change, below.

- **`tests/case-parity.sh` reads the text-side `infer_node_type` through a
  spliced TU.** No single file holds that function end to end any more, and
  `body()` needs a column-0 closing brace, so the old path extracted nothing --
  which the script correctly reports as "one side extracted nothing" and then
  fails. The new `tu INDEX GLOB` helper concatenates an index with its
  fragments in include order (wildcard order for every index in this tree) and
  hands `body()` the result; the glob is checked non-empty first, since `cat`
  with an unmatched pattern reads stdin and hangs the run.

  Mutation-tested: renaming one case label inside `codegen_scan_b_infer.inc`
  makes the tripwire print the asymmetric label and exit 1; restoring it exits
  0.

- **`builtins.c` (1165 lines) is now an index over seven fragments.**
  The generic native builtins: `builtins_{a_conv,b_scalar,c_lookup,d_seq,
  e_multipart,f_regex,g_wrap}.inc` (107/84/140/175/413/84/147 lines). The index
  keeps the header comment and the five `#include`s: 35 lines.

  The cuts follow the file's own two banners (`native builtins` at 16,
  `multipart(body, content_type)` at 522) and then the seams between clusters:
  value/argument conversion (`arg_string`, `str_of_value`, `value_from_map`,
  `native_print`, the two accumulator defaults), the four scalar converters
  (`str`/`int`/`float`/`bool`), lookups (`len`/`keys`/`get`/`default_route`/
  `resolve`/`json`), sequence helpers (`num_str`/`push`/`try`/`stringify`/
  `typeof`/`error`/`now`/`sort`), the RFC 7578 parser with `multipart()` behind
  it, `regex_slice` + `str_match`, and finally `vm_native` with the whole block
  of `b_*` export wrappers. Two cuts had to walk back above a function to keep
  its leading comment with it (`native_num_str`'s `%.15g`/`%.16g`/`%.17g`
  round-trip note, `regex_slice`'s NUL-mapping note).

  `g_wrap` deliberately swallows the `P14 gated child processes` banner at 1140
  -- what follows it is four more one-line `b_*` wrappers, the same register
  table this fragment is; keeping them together means "the exported wrappers"
  is one place to look, not two.

  The `BUILTINS_INCS` dependency set needs `filter-out src/builtins_http_%.inc
  src/builtins_math%.inc`: `builtins_*.inc` matches the fragments of two other
  TUs, and without the filter editing an HTTP or math builtin would rebuild
  this one (verified both directions).

- **`codegen.c` (1119 lines) is now an index over five fragments.**
  The text backend's shell: `codegen_{a_util,b_free,c_lambda,d_emit,e_emitmulti}.inc`
  (191/49/114/332/400 lines). The index keeps the header comment, the five
  includes, the `cg_free` forward declaration and the five `#include`s: 51 lines.

  `d_emit` and `e_emitmulti` are the two mirrored emitters: `codegen_emit_ir`
  (single module) and `codegen_emit_ir_multi` (imported modules join, extra
  "module-unique symbols" pass). Both were already written as the same eight
  banner-separated passes, and both are single functions, so each stays whole --
  splitting them at the banners would have produced eight tiny fragments
  duplicated between the two paths, which is harder to read than the two
  functions side by side.

  `CG_INCS` needs `filter-out src/codegen_stmt_%.inc`: the obvious
  `$(wildcard src/codegen_*.inc)` also matches the other translation unit's
  fragments, so touching a statement fragment rebuilt `codegen.o` for nothing.
  Checked both directions: touching `codegen_stmt_a_assign.inc` no longer
  rebuilds it, touching `codegen_e_emitmulti.inc` still does.

  Verified: every fragment is a byte-identical slice of the original;
  `build/codegen.o` keeps its 109 symbols with identical names and types; all
  195 corpus files emit byte-identical `.ll` with identical exit codes;
  `make test` 192/192; `make check` green.

- **`codegen_stmt.c` (1184 lines) is now an index over six fragments.**
  The statement half of the text backend: `codegen_stmt_{a_assign,b_loops,
  c_stmt,d_route,e_ret,f_fn}.inc` (85/285/216/174/173/206 lines). The index
  keeps the header comment, the ten includes, the forward declarations and the
  six `#include`s: 65 lines.

  The two orphan comment blocks that sat above the forward declarations --
  one on why `p.x = e` spells the store from whichever side asks, one on the
  capturing-closure escape guard -- travel with `a_assign`, because that is the
  code they describe; left in the index they would have been two paragraphs
  explaining nothing nearby.

  `d_route` starts at the file's own `/* --- native server --- */` banner and
  keeps the route-handler FFI signature together with the JSON field/struct
  wrappers it calls; `e_ret` is `cg_handler_ret`, which is where a handler's
  `return` turns into plain text or JSON. Those two only run on the native
  server path, but they are compiled into the same TU as everything else, so
  they stay fragments rather than optionals.

  Verified: every fragment is a byte-identical slice of the original;
  `build/codegen_stmt.o` keeps its 198 symbols with identical names and types;
  all 195 corpus files emit byte-identical `.ll` with identical exit codes;
  `make test` 192/192; `make check` green. `CGSTMT_INCS` pins the four build
  directories on the fragments.

- **`parser_expr.c` (1250 lines) is now an index over six fragments.**
  The expression half of the recursive-descent parser, cut along its precedence
  ladder: `parser_expr_{a_istr,b_primary,c_postfix,d_unary,e_bits,f_logic}.inc`
  (186/388/272/168/105/122 lines). The index keeps the header comment, the three
  includes and the six `#include`s: 28 lines.

  The ladder runs primary -> postfix -> unary -> factor -> term -> comparison ->
  equality -> shift -> bitand/bitxor/bitor -> and/or -> ternary, so the cuts are
  the levels themselves rather than arbitrary line counts: `d_unary` is
  unary/`*`/`%`/`+`/`-`/comparison/equality, `e_bits` is the integer bitwise
  tier, `f_logic` is and/or/ternary plus the `parse_expression` entry. That
  matches how `cgexpr_*.inc` is cut on the codegen side, so the same level can
  be read side by side in the parser, the checker and the backend.

  `b_primary` is the biggest of the six because `parse_primary_impl` is one
  function: splitting it would have meant cutting inside a function, which the
  split rule forbids. It stays whole at 388 lines, forward declarations
  included.

  Verified: every fragment is a byte-identical slice of the original covering
  lines 10..1250; `build/parser_expr.o` keeps its 92 symbols with identical
  names and types; all 195 corpus files emit byte-identical `.ll` with identical
  exit codes; `make test` 192/192; `make check` green. `PEXPR_INCS` pins the four
  build directories on the fragments.

- **`typecheck.c` (1223 lines) is now an index over seven fragments.**
  The static checker's own half of the front end -- `typecheck_expr.c` and
  `typecheck_stmt.c` were already separate translation units: `typecheck_
  {a_types,b_report,c_free,d_scope,e_decls,f_rules,g_entry}.inc`
  (220/115/45/257/186/112/263 lines). The index keeps the header comment, the
  two includes and the seven `#include`s: 50 lines.

  The cuts follow the file's own seams rather than line counts. `d_scope` holds
  the two data tables that matter most for reviews -- `LUME_BUILTIN_NAMES[]` and
  `LUME_BUILTIN_SIG[]`, the single source of truth for builtin names and their
  arity bounds -- together with the scope primitives that read them. `f_rules`
  is the assignability core (`type_compat`, `is_bool_ok`, `arith_result`);
  `g_entry` is `type_check_module`'s two passes.

  One cut needed walking back: the fragment boundary for `c_free` sits at the
  comment block above `ck_free`, not at its signature, or the function would
  have been separated from the paragraph explaining that it only frees the
  checker's own bookkeeping.

  Verified: every fragment is a byte-identical slice of the original covering
  lines 27..1224; `build/typecheck.o` keeps its 365 symbols with identical
  names and types; all 195 corpus files emit byte-identical `.ll` with
  identical exit codes (the 97 negative fixtures are what actually exercise
  this file); `make test` 192/192; `make check` green. `TYPECHECK_INCS` pins the
  four build directories on the fragments.

- **`bridge_native.c` (1493 lines) is now an index over seven fragments.**
  The VM-free server runtime the native backends link (`lume_srv_*`,
  `lume_bi_*`): `bridge_native_{a_lock,b_sock,c_url,d_file,e_json,f_http,
  g_sql_http}.inc` (30/108/83/124/231/265/599 lines). The index keeps the
  banner comment, the platform includes and the seven `#include`s: 74 lines.

  Six fragments are the sections the file already marked with `/* ---- */`
  banners. The seventh is deliberately coarser: the SQLite builtins and the
  `http_get()` bridge share one `#if LUME_HAS_SQLITE` region (the bridge lives
  inside it on purpose), so a cut between them would leave a fragment carrying
  half a conditional and the other half carrying its `#endif`. One fragment
  for the guarded region is the honest unit.

  Verified: all 1440 fragment lines are byte-identical slices of the original;
  `build/bridge_native.o` keeps its 138 symbols with identical names and types;
  all 195 corpus files emit byte-identical `.ll`; `make test` 192/192;
  `make check` green. `BNATIVE_INCS` pins the four build directories on the
  fragments.

- **`builtins_http.c` (1494 lines) is now an index over eight fragments.**
  The outbound HTTP(S) builtins plus the inbound SSE leg, cut at the `/* ---- */
  banners the file already carried: `builtins_http_{a_ssrf,b_url,c_conn,
  d_proxy,e_msg,f_call,g_stream,h_tail}.inc` (73/113/210/183/165/197/273/189
  lines). The index keeps the banner comment, the includes, the tunable
  `#define`s and the eight `#include`s: 105 lines.

  Cuts were asserted to sit at preprocessor depth 0 and outside any
  backslash-continued macro -- the file is full of `#if defined(HAVE_OPENSSL)`
  regions, and the TLS-on / TLS-off builds compile different text from the same
  fragments, so a split inside one of those would only show up in the opt-out
  lane.

  Verified: 1320 non-blank body lines re-join byte for byte; `build/
  builtins_http.o` keeps its 234 symbols with identical names and types; all
  195 corpus files emit byte-identical `.ll`; `make test` 192/192; `make check`
  green. `HTTP_INCS` pins the four build directories on the fragments.

- **`llvm_cg_expr.inc` (1518 lines) is now an index over six fragments.** The
  libLLVM emitter's expression surface, cut along the same thematic seams as
  the text backend's `cgexpr_*.inc`: `llvm_cg_expr_{a_leaves,b_eq,c_binary,
  d_member,e_collections,f_tail}.inc` (150/195/245/283/416/219 lines). The
  index keeps a table of contents and the six `#include`s: 23 lines.

  Every cut was asserted to sit at preprocessor depth 0 and outside any
  backslash-continued macro before the files were written (`LUME_STR_LIKE_LLVM`
  lives mid-file and spans two lines), and each function's leading comment
  block moves with its function rather than staying in the previous fragment.

  Verified: 1398 non-blank body lines re-join byte for byte; `build/
  llvm_codegen.o` keeps its 1490 symbols with identical names and types; all
  195 corpus files produce byte-identical `.ll` through `--compile-llvm` in a
  clean A/B (old file restored and rebuilt, then the split version), and
  identical `.ll` through `--compile-text` as well; `make test` 192/192;
  `make check` green. `LLVM_INCS` already globs `src/llvm_cg_*.inc`, so the
  fragments are pinned without a new variable.

- **`bridge_serve.c` (1527 lines) is now an index over seven fragments.** The
  standalone HTTP server was one file with eight `/* ---- ---- */` banners:
  platform socket glue, JSON emission, the request object, response writers,
  SSE exports, docroot handling and the accept loop. The banners are now the
  fragment boundaries -- `bridge_serve_{a_plat,b_json,c_req,d_resp,e_parse,
  f_static,g_entry}.inc` (166/84/159/158/210/346/351 lines) -- and the file
  keeps the banner comment, the platform includes and the seven `#include`s:
  67 lines. Every cut was checked to land at preprocessor depth 0, so no `#if`
  is split across two files.

  Verified: 1376 non-blank body lines re-join byte for byte, `build/
  bridge_serve.o` keeps its 214 symbols (names and types identical), all 195
  corpus files emit identical `.ll`, `make test` 192/192. `BSERVE_INCS` pins
  the four build directories on the fragments.

- **`interp.c` (1982 lines) is now an index over eight fragments.** The
  tree-walk interpreter already carried eight `/* ---------- ... ---------- */`
  section banners and a table of contents that named them by line number; the
  line numbers had drifted and the body was one flat file. Each banner now
  starts a fragment -- `interp_{a_vm,b_calls,c_eval,d_expr,e_stmt,f_stmtcases,
  g_seed,h_entry}.inc` (53/214/300/329/291/266/415/65 lines) -- and the TOC
  names the fragment instead, so it can no longer go stale. `interp.c` keeps
  the TOC, the includes and the twelve forward declarations the fragments need
  to call each other in both directions: 53 lines.

  Verified: 1879 non-blank body lines re-join byte for byte, `build/interp.o`
  keeps its 631 symbols (names and types identical), all 195 corpus files emit
  identical `.ll` through `--compile-text` with identical exit codes, and
  `make test` is 192/192. `INTERP_INCS` pins the four build directories on the
  fragments.

- **`codegen_expr.c` (1628 lines) is now an index over six fragments.** The
  text backend's expression emitter was a flat list of 26 functions after its
  prototypes, with `cg_binary` (237), `cg_val_eq` (204) and `cg_index` (179)
  doing most of the work. Bodies moved verbatim into
  `cgexpr_{a_helpers,b_leaves,c_equality,d_binary,e_access,f_tail}.inc`; the
  file keeps its header, includes, prototypes and the six `#include`s. 1426
  non-blank lines re-join byte for byte, `build/codegen_expr.o` keeps its 312
  symbols, and all 195 corpus files emit identical `.ll` through
  `--compile-text` with identical exit codes. `CGEXPR_INCS` pins the four
  build directories on the fragments.

- **`builtins_math_quant.inc` (1813 lines, 75 natives) split into eight
  domain fragments.** The math builtins were already split into four `.inc`
  domains, but the quant one had grown into a flat list of 75
  `native_*(VM *, int, Value *, Value *)` functions with no structure beyond
  ordering. Its bodies now live in `builtins_math_quant_{stats,risk,
  indicator,regress,ratio,rolling,ta,linalg}.inc`; the original file keeps the
  header, the eight includes, and the 60 one-line `b_*` registration shims
  verbatim in place, so `builtins_math.c` is untouched. Bodies are verbatim
  slices (1667 non-blank lines re-join byte for byte) and
  `build/builtins_math.o` keeps its 594 symbols; corpus IR through both
  backends is unchanged, as it should be for interpreter-only natives.

- **`codegen_sig.c` (2020 lines) is now an index over five fragments.**
  The signature-inference pass — the one both native backends read their
  shapes from — was one 2020-line translation unit whose largest function,
  `walk_sigs`, was 430 lines. It is cut at function boundaries only, so the
  fragments are verbatim slices: `csig_01_ltys.inc` (LTys table, visible-name
  collection, closure capture, lambda pre-registration), `csig_02_localfn.inc`
  (`lf_*` local-function passes), `csig_03_types.inc` (`types_eq` /
  `ret_shape_eq` / `type_desc` / `pin_slot`), `csig_04_walksigs.inc`
  (`walk_sigs`) and `csig_05_infer.inc` (the entry points, including the
  multi-module one). Still a single TU: the 1833 non-blank lines re-join into
  the original byte for byte, the object file exports the same 83 symbols, and
  `Makefile`'s new `CSIG_INCS` pins all four build directories on the
  fragments (the stale-object trap the LLVM and cgcall fragments hit before).
  Equivalence measured by rebuilding the unsplit file and diffing the whole
  195-file corpus: identical `.ll` through both `--compile-text` and
  `--compile-llvm`, identical exit codes.

- **The libLLVM backend's `cg_builtin` (2618 lines, 80 branches) is split by
  family the same way the text backend's was.** `src/llvm_cg_call.inc` drops
  from 3755 to 1159 lines; the branches move verbatim into
  `src/llvm_cg_call_bi_{random,metrics,io,collections,text}.inc`, each family
  claiming the names it owns and returning an empty `Val` otherwise, so the
  chain still stops at the first match. The two emitters do *not* share a
  branch list — the libLLVM side compares `int`/`float` four and two extra
  times because opaque pointers need explicit conversions — so the grouping
  came from this file's own branches (a name-to-family vote), not from copying
  the other side's block numbers. `make` builds clean under `-Wall -Wextra`,
  and all 195 corpus files emit byte-identical `.ll` through `--compile-llvm`
  with identical exit codes (98 emit IR, 97 are negative fixtures).

- **`rt.c` (5697 lines) is now an index over eight ordered fragments, and
  `build/rt.o` freshness follows the fragments.** The body moved to
  `src/rt_{01..08}_*.inc`, included in the original order, so it is still one
  translation unit: 285 exported symbols before and after, symbol tables
  compare equal, and the 195-file corpus under `examples/` + `tests/` emits
  byte-identical `.ll` with identical exit codes. The table of contents at the
  top was also lying (it pointed at L66/L143/... for sections that start at
  L74/L151/..., and §18 was missing entirely), so it now names fragment files
  instead of line numbers. Because `backend.c` compiles the runtime lazily and
  compared only `rt.c`'s mtime, the fragments are listed in `src/rt_parts.h`,
  stat'd by `backend_build_rt()`, and pinned against `rt.c`'s include list by
  `tests/check-rt-parts.sh` (part of `make check`). Same pass fixes an
  unrelated waste: `rt_last.st` was never seeded from disk, so the first
  `backend_build_rt()` call in every process recompiled `rt.o` — one wasted
  clang run per fixture under `ir-check`.

- **`codegen_call.c` (4291 lines) split into fragments, and `cg_builtin`'s
  80-branch chain turned into five named families.** The chain was 2607 lines
  of `if (strcmp(bname, ...))` with every branch ending in a `return`; no
  builtin name appeared in two branches (221 tests, 0 collisions), so grouping
  them by subject cannot change which branch answers which name. `cg_builtin`
  now chains `cg_bi_random` / `cg_bi_metrics` / `cg_bi_io` /
  `cg_bi_collections` / `cg_bi_text`, each holding its branches verbatim; a
  family that does not own the name returns a null `Val`, exactly what the old
  chain did on falling off the end, and real errors still land in `g->err`
  first-writer-wins. Verified by the same 195-file `.ll` diff and 192/192
  `make test`.

- **`TODO.md` (179 KB, 2765 lines) split into open work plus an archive.** The
  closed projects (P1-P12, P15-P18) moved verbatim to
  `docs/TODO-archive.md`; `TODO.md` keeps the open sections (P14, P19, P20,
  Intentional boundaries), a status line, and one pointer per archived heading
  — the headings stay because code, tests and the Makefile cite "TODO.md P17"
  in 65 places. Verified line-set-identical: no original non-blank line is
  missing from the pair, and the archive holds no unchecked item.

- **The `lume: note: script completed without run()` line is now conditional.**
  It used to print for *every* script that reached the end without calling
  `run()` — that is, for every plain compute script, which is the normal shape
  here ("a script is just a file — no server, no `run()`"). A note on stderr of
  every non-server run contradicts the language's headline and lands in the
  stderr of anything that reads it. The run path now asks the same question
  `--check` already asked: `main.c` grew `scan_entrypoints()` (the P20-3 static
  scan, now shared by both callers) and the note fires only when the entry
  module declares `route`/`server`/`tool`/`verbs` with no top-level `run()` —
  the one shape that was actually meant to be a service. Worded unchanged, so
  the existing stderr filters in `tests/native_backends.sh`,
  `tests/llvm-json/run.sh` and `scripts/verify-ai-lume.sh` keep working.
  `tests/check-run-gate.sh` pins both run-time legs (plain silent, route-only
  notes); `docs/LUME.md` and `docs/NATIVE.md` synced.

- **README's two-tree sync list is measured again, and it was wrong.** It said
  `typecheck_stmt.c` and `vdom.c` were still byte-for-byte identical with the
  host tree; they are not — the checker here carries `let.annot` write-back for
  the native emitters and the P1-3 for-scope rules, and the host carries
  `lume_fmt_double` plus the `minijson.h` include in `vdom.c`. The paragraph
  now names what really is identical (`lexer.c`, `parser.c`, `parser_stmt.c`,
  `parser_expr.c`, `parser_internal.h`, `typecheck_internal.h`, `token.c`) and
  ships the `cmp` loop to re-measure instead of trusting the list.

### Fixed

- **`make fuzz` says why it cannot run on this host instead of failing at the
  link.** On macOS the target rebuilt every object under `build-fuzz/` and then
  died with a bare `ld: library 'libclang_rt.fuzzer_osx.a' not found`. Even
  with a clang that ships that runtime it still cannot link: `src/fuzz_target.c`
  defines `LLVMFuzzerTestOneInput` only under `__linux__` (its own header says
  so). Two dead ends behind one confusing error.

  The link recipe now probes the capability first -- a trivial
  `-fsanitize=fuzzer` link to `/dev/null` -- and on failure prints the reason
  for the host it is on: on Linux, install a clang with the fuzzer runtime or
  point `FUZZ_CC` at one; elsewhere, state that libFuzzer builds are Linux-only
  here and name the local alternative, `make fuzz-driver`, which replays the
  whole corpus through the standalone driver shape with any compiler
  (171 seeds, 142 parse / 29 parse-fail on this tree).

- **Editing a `bridge_native_*.inc` fragment now rebuilds the native runtime
  object.** `--compile-text` / `--compile-llvm` link `build/bridge_native_sql.o`,
  which `backend_build_native()` compiles on demand and caches by mtime. The
  staleness test compared that object only against `bridge_native.c`'s own
  mtime, so once the body moved into fragments, editing a fragment left the
  object alone and the compiled program silently linked the previous runtime.
  Reproduced before the fix: `touch src/bridge_native_f_http.inc`, recompile,
  object mtime unchanged.

  `backend_build_native()` now also stats every fragment listed in the new
  `src/bridge_native_parts.h` and rebuilds when any is newer, or when one is
  missing (fail-safe: a renamed fragment turns into "always rebuild", never
  into a stale object). This mirrors what `backend_build_rt()` already did for
  `src/rt_*.inc` -- same class of bug, same shape of fix. The path helper both
  use is now `sibling_part_path()`, anchored on `LUME_RT_SRC` /
  `LUME_NATIVE_SRC`.

  `tests/check-rt-parts.sh` grew from one fragment list to two: it now checks
  that `bridge_native.c`'s `#include` list and `bridge_native_parts.h`'s `X()`
  list agree and that every fragment exists and is non-empty, exactly as it
  already did for `rt.c` / `rt_parts.h`. Three mutations were run against it
  (drop an entry from the header, add an entry with no file behind it, add an
  entry backed by an empty file) and each one fails the gate.

- **`static-cache-test.sh` stopped seeing the response writers.** Its
  self-check greps the bridge for `Accept-Ranges: bytes` to prove the docroot
  does not advertise Range support; the header is written in a fragment now, so
  the grep looked in an index that no longer contains the string and the check
  would have passed vacuously. It scans `src/bridge_serve*.inc` too, verified by
  appending the header to `bridge_serve_f_static.inc` (fails) and removing it
  (passes).

- **`static-cache-test.sh` could hang in cleanup instead of failing.** The trap
  sent TERM and then `wait`ed for the fixture server. When the surrounding shell
  has SIG_IGN for TERM -- any harness that ignores it passes the disposition on
  across exec -- TERM is a no-op, `wait` never returns, and the suite stops dead
  with every assertion already green. Cleanup now escalates to KILL after a
  short grace period.

- **`scripts/check-backend-parity.sh` had gone blind to three fragment sets.**
  The guard concatenates both emitters before diffing their `case N_...:`
  labels, and the text side was still globbed as `src/codegen*.c` -- which no
  longer covers `cgcall_*.inc`, `csig_*.inc` or `cgexpr_*.inc`. After the
  `codegen_expr.c` split it saw 34 of the 37 node kinds and still exited 0, so
  a genuinely one-sided node could have slipped through in exactly the files
  that were most recently restructured. The globs now name the fragments, a
  glob that expands to nothing fails loudly instead of blocking on stdin, and
  `backend-parity` is part of `make check` (it was only in `make test`, which
  the Windows lane never runs). Verified by mutation: a stray `case
  N_FAKE_DRIFT:` appended to a fragment is now reported.

- **The math fragments were never wired into the build.** `builtins_math.c`
  has been a thin aggregator over `builtins_math_*.inc` since the v0.10.1
  split, but no rule listed those files as prerequisites of
  `builtins_math.o` — so editing any math fragment, including all 2800 lines
  of stochastic and quant code, left the object untouched and `make` happily
  reported nothing to do. Same class as the stale-object traps the LLVM and
  cgcall fragments hit, except this one had been live for weeks. `MATH_INCS`
  now lists `src/builtins_math*.inc` (one wildcard covers both levels: the
  four domains and the eight quant sub-fragments) against all four build
  directories. Verified by touching `builtins_math_quant_risk.inc`: the object
  rebuilds, and a second `make` does nothing.

- **`tests/case-parity.sh` compared nothing, in two independent ways.** Its
  `str()` section anchored on `if (strcmp(bname, "str") == 0) {` and a
  `} else if (strcmp(bname, "int")` terminator, neither of which the branch
  chain has ever contained (the conversion group is written `== 0 ||` and the
  chain has no `else if` ladder), so that section diffed two empty label sets
  and reported `ok` every run. And it compared through `diff <(...)`, which a
  plain `/bin/sh` rejects as a syntax error; the failed substitution left the
  diff empty, so under `sh` all five sections reported `ok` without comparing
  anything. Now the section extracts the real block boundary, both sides are
  read from the fragments that hold them (`cgcall_d_collections.inc`,
  `llvm_cg_call_bi_collections.inc`), `compare` runs on temp files so it works
  under any shell, and an empty extraction is a failure rather than agreement.
  Verified by injecting a single `case TY_PROBE9:` into the text side: the
  check now fails with the label diff and goes green once removed.

- **The three native-emitter gates were still scanning two files that are now
  indexes.** `spawn-native-gate`, `stream-native-gate` and `sse-native-gate`
  each asserted that a builtin has no native surface by grepping a hard-coded
  list — `src/rt.c`, `src/codegen_call.c` — and those became include-only
  indexes when the runtime and the text emitter were split, so a registration
  added to `rt_*.inc` or `cgcall_*.inc` would have passed all three gates
  while printing "no spawn token in emitters / rt.c". The list now lives in
  `tests/gate-sources.sh`, sourced by all three, and it names the fragment
  globs too. An unmatched glob reaches the gates' `[ -f ]` loop as its own
  literal name, so a future rename fails the gate instead of silently
  narrowing it. Verified by planting a `"spawn"` token in
  `src/cgcall_d_io.inc`: the gate reports that file and line. Line-number
  references into the split files (`TODO.md`, `docs/PII_AT_REST.md`,
  `src/bridge_native.c`, `tests/smoke.c`) were rewritten to name the
  fragment or function, since the numbers moved.

- **`make lint` was red — 26 `-Wshadow` violations, no semantics change.**
  `cg_builtin()` kept a function-scope `const Bi *b = builtin_find(bname)`
  (used only by the table-dispatch block near the end) while 24 per-builtin
  branches declare their own `Val b` / `char *b`; the list-read path of `get()`
  declared `Type *rty` under an outer `rty`; `lume_http_serve_internal()`
  returned the handler response into `Value res`, shadowing the
  `struct addrinfo *res` that owns the listener address. Renamed to `bi`,
  `lrty`, `resp`. `LINT_FLAGS` carries `-Werror`, but the target is not wired
  into CI, so it had been failing since the codegen split (f5e5e22,
  2026-10-14) while `make test` stayed green.

- **`make lint` now also holds on gcc, and `make check` runs it.** gcc has no
  `#pragma STDC FP_CONTRACT` support and warns `ignoring '#pragma'`, which
  `-Werror` turned into a build failure on the gcc leg. Both sites (`rt.c`'s
  matmul kernel and `native_matmul` in `builtins_math_quant.inc`) now guard the
  pragma with `#if defined(__clang__)`; gcc never honoured it, so nothing
  changes there. `lint` is a prerequisite of `check`, so the ubuntu/macos test
  matrix, the `gcc:13-bookworm` job and release-build all exercise it with no
  per-lane step — that wiring is exactly what was missing while the target sat
  red. On the Windows lane the vendored musl/TRE regex is filtered out of
  `LINT_SRCS` (third-party code that mingw gcc 12 flags under `-Wextra`); the
  Linux/macOS lanes still lint their own `src/compat`. Verified clean on gcc
  13.5 (with and without the openssl/sqlite/LLVM dev packages), mingw gcc 12
  in the Windows configuration, and Apple clang 21.

- **The sql serve leg left `tx-cleanup.db` in the repo root after every run.**
  The fixture's db path is relative on purpose (cwd is the repo root, and a
  Windows run has no `/tmp` to point at), and `tests/native_backends.sh` only
  removed the file *before* starting the server — so each `make test` left an
  8KB sqlite file behind and a stale one silently carried rows into the next
  run. It is removed after the leg now, pass or skip.

## [0.15.1] - 2026-12-05

### Added

- **`fmt_cents(cents, decimals)` — integer-cents money formatting builtin.**
  Takes i64 cents and a decimals count (0-6) and returns the fixed-decimal
  string without any float in the money path — sign, zero-pad and the decimal
  split are computed on integer digits (printf `%.2f` of `LLONG_MAX / 100.0`
  drifts 2 cents). Filed from the oscar-paypal-lume rewrite (core TODO P20-1):
  every money app was hand-rolling string slicing because `str()` does no
  fixed-point formatting (`str(12.30)` prints `"12.3"`). `LLONG_MIN`'s
  magnitude is taken in the unsigned domain (naive `-(INT64_MIN)` is UB), so
  the full i64 range formats exactly. Semantics were pre-validated by a
  standalone C prototype (17/17 edge cases) and cross-checked byte-identical
  against the app's hand-rolled `money2()` before landing. Registered across
  the interpreter (`builtins_str.c` / `interp.c` / `builtins.h`), the checker
  (`typecheck.c` names + arity) and both native emitters (dedicated
  `codegen_call.c` / `llvm_cg_call.inc` branches + scan-side string pins,
  `rt.c` C core kept byte-for-byte in step with the interpreter per the
  multipart precedent). `tests/native-consistency.lume` pins all three legs
  on the same fixture, including `LLONG_MAX` / `LLONG_MIN` and the
  try()-caught `decimals must be 0..6` error (identical wording on every
  backend). ASan/UBSan suite green.

- **`typeof(v)` — runtime type introspection builtin.** Returns
  `null`/`bool`/`int`/`float`/`string`/`list`/`map`/`function`/`native`/`env` as a
  name string. `type` is the compile-time type word; `typeof` complements it for
  runtime introspection (typing a `json()` result or an unknown map value without
  guessing).
- **`error(msg)` — raise a runtime error deliberately.** Sets a sticky VM error;
  uncaught it aborts with a non-zero exit, `try(() => error("..."))` catches it
  (returns `{ ok: null, err: msg }`). Replaces the `1/0` crash hack.
- **`let x;` / `let x: T;` — declaration without initializer.** Unannotated types
  as `any` (free later assignment), annotated keeps `T`; runtime starts `null`.
- **Default parameters `func f(a, b = 3)`.** Trailing params may carry a default
  (once a default appears every later param must default too); a call omits the
  trailing args and the defaults fill them. A default expression may reference
  outer locals and earlier params (`b = a * 2`, `c = base`). Works for `func`,
  arrow and closure forms. Arity checks as a `required..arity` range
  (`expects 1 to 2 argument(s)`); default values are checked against the param
  annotation. Both native emitters (IR text and libLLVM) fill the defaults at
  the call site against the same fixed-arity callee ABI, across plain
  functions, arrow closures and imported module functions (`u.add(1)`).
- **`let x = null;` without an annotation unifies to `any`.** The declared type
  loosens to `any`, so a later assignment of any value is accepted
  (`best = {...}` or `best = "s"`); the runtime value stays `null` until
  assigned. An annotation (`let x: map = null`) keeps the declared type.
- **Compression builtins: `inflate_raw` / `inflate` / `inflate_gzip` /
  `deflate_raw` / `deflate_gzip`.** One-shot DEFLATE against the system zlib, so
  a `.lume` script can unpack a zip/xlsx container itself instead of routing the
  job through a Node sidecar. `inflate_raw` takes the bare entry bytes a zip
  local header points at (`wbits=-15`, no container), `inflate` the standard zlib
  stream (`78xx` + adler32), `inflate_gzip` the gzip container (`1f8b` + CRC32);
  the two `deflate_*` produce the raw and gzip forms, with an optional
  `level` handed straight to zlib (0-9, so `0` is store; missing, non-integer or
  out-of-range falls back to `Z_DEFAULT_COMPRESSION`). Decompression is capped:
  output above 64 MiB (tune with `LUME_ZLIB_MAX`) fails loudly instead of
  truncating, because a few dozen input bytes can otherwise ask for gigabytes —
  `make zlib-test` runs the fixture twice (default and capped) so the gate has to
  be the thing that changes the outcome. Note these decode a zip entry but cannot
  yet author a spec-valid zip: there is still no `crc32` builtin for the
  per-entry checksum, and no central-directory writer. Arguments and results are
  Lume strings, i.e. length-prefixed and NUL-safe, so compressed payloads keep
  their `\0` and high bytes and chain straight into `substr` / `base64_*` /
  `len`. Registered in all four core builtin tables (builtins.h /
  builtins_zlib.c / interp.c / typecheck.c). Interpreter-only (like `spawn` and
  `sse_*`): both native emitters reject the names with `call to unknown
  function`. New `LUME_ZLIB` build switch resolves to `1` on every non-Windows
  lane (adds `-lz`, compiles `src/builtins_zlib.c`) and to `0` on Windows/mingw, where
  the file is filtered out of `SRCS` and the names stay seeded against a
  diagnostic stub — `make LUME_ZLIB=0` reproduces that lane locally. Covered by
  `tests/test-zlib.lume` (`make zlib-test`, in `make test`; round-trips plus
  externally produced gzip/zlib streams, embedded-NUL safety and bad-input
  errors) and by `tests/unavailable-builtins-gate.sh` for the opted-out lane.
  See `docs/CAPABILITIES.md`.

### Fixed

- **Heap overflow in the native server's JSON writer.** `json_esc()` in
  `src/bridge_native.c` reserved `strlen(s) + 2` bytes and then wrote up to
  `6 * strlen(s) + 2`: every escape costs two bytes and every control character
  costs six (`\u00xx`), so the buffer was under-sized by the *escape width*, not
  the input width. Confirmed with AddressSanitizer against the shipped TU — a
  20-character value of plain `"` produced `heap-buffer-overflow ... WRITE of
  size 1` at the second byte of the `\"` pair, and 20 control bytes produced
  `WRITE of size 7` at the `\u` store. This is the response path of the
  *compiled* backends: `lume_srv_json_*` is what `codegen_call.c` and
  `llvm_cg_stmt.inc` emit for struct/map-to-JSON, so a native handler that
  stringifies a field holding user text (quotes, newlines, control bytes from a
  decoded query parameter) wrote past its heap block. The two `sprintf` calls
  that showed up as deprecation warnings were the visible tip of this: one of
  them *was* the overflowing store. `json_esc()` now asks for the worst case,
  emits `\u00xx` through a bounded `snprintf` into a local buffer exactly like
  the MCP/LSP copy in `bridge_mcp.c` (which never had the bug, because it grows
  per character), and `json_buf_grow()` returns whether it actually guaranteed
  the space — on `realloc` failure it previously returned and the caller
  appended anyway, which is an overflow rather than a truncation. Six new
  `tests/smoke.c` cases pin the byte-exact escaping, including a 48-byte value
  that produces 48 escapes; `bridge_native.o` is in `CORE_OBJS`, so
  `make asan` runs them instrumented.
- **Allocation failure in the GC core wrote through NULL.** `gc_alloc()` added
  `total` to `vm->bytes_allocated` *before* calling `calloc` and never checked
  the result, so an allocation failure both corrupted the counter and stored
  `obj->type` through NULL; `gc_strdup()` did the same with `malloc` and then
  `memcpy`'d `n` bytes into it, with no guard on `n + 1` wrapping `size_t`
  (`malloc(0)` followed by a huge copy). Both now fail closed with a VM error
  (`out of memory` / `string too long`), and the counter is added only after a
  successful allocation — the collection trigger itself is unchanged, restated
  so `bytes_allocated + total` cannot wrap. `make_map` / `make_list` /
  `make_func` / `make_native` / `make_env` had to learn to return a value
  because `val_obj(NULL)` is *not* `val_null()`: it carries the `VAL_OBJ` tag
  with a null pointer, so `v == null` reads false and the caller's own guard is
  skipped. `map_shallow_copy()` and `builtins_sql.c`'s `tx` still deref the
  result blind; they were left alone deliberately rather than change a contract
  whose callers sit in files under concurrent edit.

## [0.15.0] - 2026-11-26

### Added

- **Gradient boosting regression builtins: `gbdt_fit` / `gbdt_predict`.** A
  dependency-free squared-error GBDT over regression trees, so a `.lume`
  pipeline can train and score a signal model without sklearn. `gbdt_fit(X, y,
  rounds, depth, lr, min_leaf)` returns a GC-owned model map holding pre-order
  flat tree lists; `gbdt_predict(model, X)` scores a row matrix. Implemented as
  a self-contained `src/builtins_math_gbdt.inc` (gb_-prefixed helpers, no
  dependency on either tree's local helper names) and registered in all four
  core builtin tables (builtins.h / builtins_math.c / interp.c / typecheck.c).
  Interpreter-only (like `server{}`); no native/LLVM backend parity, no
  classification and no missing-value handling in this release. Mirrored in
  the host `lume` tree; both binaries verified on the `y = 2*x1 - x2` smoke
  test. See `docs/CAPABILITIES.md`.

## [0.14.1] - 2026-11-22

Patch release to carry the two release-pipeline fixes into the downloadable
GitHub Release tarballs. The `v0.14.0` tag was cut on 11-14 but no release
asset was ever published (latest stayed at v0.13.1), and the two follow-up
commits that fix version reporting and tarball contents only lived on `main`.
Cutting v0.14.1 publishes both fixes and the 0.14.0 feature set as real
installable assets.

### Fixed

- **Release tarballs now ship the AI self-verification gate.** `release.yml`
  staged its own tarballs and omitted `scripts/` + `tests/ai-bad`, while
  `make pack` and `docs/ai-verify.md` promised an installed-mode gate, so an
  `install.sh` install had no `lume-ai-verify` / `-loop` / `-produce` commands
  at all. Both staging blocks (matrix + darwin-x64) now copy the five gate
  scripts plus the must-reject seed set, and "Verify staged tarballs" asserts
  their presence so a future staging edit cannot silently drop them again.
- **Binary version reporting aligned with the release tag.** `LUME_CORE_VERSION`
  was still `0.13.0` at the v0.14.0 tag, so `lume-core --version` and the
  LSP/MCP `serverInfo` self-reported the wrong version; now bumped to 0.14.1
  so the binary, tag and CHANGELOG agree.

## [0.14.0] - 2026-11-14

This section covers every commit since 0.13.0 (`825bc1d`): the 42 through
`feb2866` (20 touching `lib/` — the pure-`.lume` scientific-computing
libraries — and 22 covering the language core, builtins, security, CI and
roadmap bookkeeping), plus the subsequent 2-D PDE solvers, the P1-3
classic-for scoping fix and the cross-backend harness cleanup portability
fix. Entries are
grouped by theme rather than commit-by-commit. Every algorithm library
below ships a `tests/*-consistency.lume` numerical regression and a
`tests/*_backends.sh` harness asserting byte-identical output across the
interpreter / text-IR / LLVM backends; locally LLVM is skipped (built
without libLLVM), so parity is verified as `interp/text identical`.

### Added

- **Continuous probability distributions — `lib/dist.lume`.** PDF, CDF and
  PPF for uniform / normal / exponential / gamma / beta / chi-square /
  student-t / lognormal, built on the `erf` / `lgamma` / `igamma` / `ibeta` /
  `normcdf` / `norminv` / `tdist_cdf` / `chisq_cdf` builtins. Normal PPF
  calls `norminv` directly; the other seven invert their own CDF by
  bisection, with `q` clamped away from 0 and 1 to avoid infinite tails.
- **Complex arithmetic — `lib/complex.lume`.** One complex number is a
  length-2 `float[]` `[Re, Im]`. Covers `cadd` / `csub` / `cmul` / `cdiv` /
  `cneg` / `cconj` / `cscalar_mul` / `cscalar_div`, `cabs` / `cabs2` /
  `carg`, and `cexp` / `clog` / `csqrt` / `cpow` / `csin` / `ccos` / `ctan`.
- **Finite-difference PDE solvers — `lib/pde.lume` (v0.7.0).** Parabolic:
  1D explicit FTCS and Crank–Nicolson, 2D explicit FTCS with Dirichlet /
  Neumann zero-flux boundaries, and unconditionally-stable 2D ADI.
  Hyperbolic: leapfrog wave, 1D linear advection (upwind and Lax–Wendroff
  with periodic boundaries), and inviscid/viscous Burgers in conservative
  form with a Rusanov flux that captures the correct shock speed. Elliptic:
  2D Poisson Jacobi and a 1D two-point BVP with Robin / mixed boundaries
  (`u ∓ βu' = g`, ghost-cell discretisation + `pde_tridiag`).
- **Elliptic solver acceleration chain — `lib/pde.lume`.** `pde_poisson_sor`
  (lexicographic Gauss–Seidel + over-relaxation, O(n) sweeps vs Jacobi's
  O(n²)), `pde_sor_optimal_omega` (`2/(1+sin(π/(n−1)))`), and
  `pde_poisson_residual` for ∞-norm diagnostics; then `pde_poisson_mg`, a
  recursive geometric multigrid V-cycle with full-weighting restriction,
  bilinear prolongation and GS smoothing, whose convergence factor is
  independent of mesh size. The existing four-argument `pde_poisson_sor`
  API is kept as a thin wrapper over `pde_poisson_sor_from`.
- **2D wave and advection–diffusion solvers — `lib/pde.lume` (v0.8.0).**
  `pde_wave_2d` integrates `u_tt = c²(u_xx + u_yy)` with a second-order
  leapfrog stencil, a Taylor startup step that takes an initial velocity
  field `v0`, and constant Dirichlet data on all four edges (stable for
  `Cx² + Cy² ≤ 1`). `pde_advect_diffuse_2d` integrates
  `u_t + a·u_x + b·u_y = ν(u_xx + u_yy)` with first-order upwind advection
  (sign-split in both directions) and centred diffusion, supporting
  periodic wrapping (exact mass conservation for pure advection) or
  Dirichlet edges; stable for `|cx| + |cy| + 2rx + 2ry ≤ 1`. A shared
  `pde_2d_val` neighbour helper handles both boundary modes. Regression
  cases match the single-mode leapfrog recurrence and the discrete
  amplification factor `g^N` to machine precision, and confirm first-order
  Euler time convergence against `exp(λ_h t)` (ratios ≈2.0005 / 2.0003).
- **ODE single-step family — `lib/sci.lume` (`SCI_VERSION` 0.7.0).**
  `rk4_sys` / `rk4_sys_linear` for vector systems (with `vadd` / `vsub` /
  `vscale`), `rk4_adaptive` (step-doubling Richardson error control),
  `ode_theta` / `ode_imp_euler` / `ode_trapezoid` (A-stable implicit
  family with a Newton solve and central-difference Jacobian for stiff
  equations), and symplectic `verlet` (bounded long-term energy error).
- **ODE multistep methods — `lib/sci.lume`.** `adams_bashforth` (orders
  1–4, one RHS evaluation per steady-state step, rolling `f` history,
  RK4 startup) with `ab2` / `ab3` / `ab4` wrappers, and implicit `bdf2`
  (second order, A-stable, strong stiff decay, trapezoid startup).
  Convergence tests confirm error ratios ≈2/4/8/16 and ≈4 respectively.
- **ODE event location and dense output — `lib/sci.lume`.** `ode_event` /
  `ode_event_all` detect sign changes of `y−target` on the RK4 grid and
  bisect inside the crossing cell with a single variable-length RK4 step;
  `rk4_dense` evaluates the solution at arbitrary `t` via cubic Hermite
  interpolation using RK4 endpoint values and `f` endpoint derivatives
  (O(h⁴), ~2000× more accurate than linear interpolation at h=1/8).
  Only sign-changing crossings are detected; tangent events are not.
- **Matrix factorisations — `lib/linalg.lume`.** QR (`mat_qr_q` /
  `mat_qr_r`), symmetric eigen-decomposition (`mat_eig_power` /
  `mat_eigvals` / `mat_eigvec` / `mat_eig_decomp`) and SVD (`mat_svd`,
  two-sided Jacobi diagonalisation), completing the decomposition trio.
- **Nonlinear least squares — `lib/optim.lume`.** `nonlinear_ls` fits a
  user-supplied model `fn(float[], float) => float` by Gauss–Newton with
  Levenberg damping.
- **Infix bit shifts and the `bitor()` alias.** `<<` / `>>` are now parsed
  as infix operators at the tightest bitwise precedence level (above `&`,
  `^`, `|`), left-associative, with the shift count masked to 0..63 to
  avoid LLVM poison. Semantics match the `shl` / `shr` builtins — logical
  (zero-fill) right shift, not arithmetic. `bitor()` is registered as an
  alias of `bit_or` for compatibility with existing lume code.
- **Password-verification builtins.** `crypt_verify(hash, pw)` dispatches
  on the `$N$` prefix (`$5$` / `$6$` via `crypt(3)`, `$2*` via bcrypt in
  the host tree); weak hashes (plaintext / `{SHA}` / DES / `$1$` / `$apr1$`)
  fail closed with no reason leaked. `const_time_eq(a, b)` is a
  branchless equal-length, NUL-safe compare for DSL-side token checks.
  Core deliberately carries no bcrypt copy to avoid sync-lang drift.
- **Filesystem path allowlist.** `LUME_FS_ROOT` confines `read_file` /
  `write_file` / `files` / `mkdir` / `lock_file` to `realpath`-checked
  descendants of a root (resolving `..` and symlinks before the boundary
  check; a not-yet-existing write target is checked through its parent).
  `LUME_FS_RO=1` adds a read-only mode. `--no-fs` remains the hard switch;
  root resolution failure is a startup error.   `lume_realpath()` wraps
  POSIX `realpath` and CRT `_fullpath` on Windows.
- **AI algorithm expansion — `lib/ml.lume` (v0.2.0).** Adds to the existing
  kNN / k-means / logistic-regression / perceptron / Gaussian-NB / MLP
  toolkit: vectorised activations (`sigmoid_vec` / `tanh_vec` / `gelu_vec` /
  `swish_vec` / `leaky_relu_vec` / `softplus_vec`), loss functions
  (`mse` / `mae` / `binary_cross_entropy` / `categorical_cross_entropy`),
  normal-equation `linear_regression` and `ridge_regression` over
  `linalg.mat_solve`, PCA (`pca_components` / `pca_project` over
  `linalg.mat_svd`), `multi_head_attention` extending the single-head
  `attention`, tabular `q_learn` + `q_best_action` (deterministic,
  no random exploration), and spherical-covariance   `gmm_em` (EM soft
  clustering). All new routines are deterministic (or `hash01`-seeded) and
  pass the three-backend consistency harness as
  `interp/text identical` on a host without libLLVM.
- **Deep-learning building blocks — `lib/ml.lume` (v0.3.0).** Adds `l2_norm`
  / `l1_norm` / `layer_norm`, `batch_norm_train` / `batch_norm_infer`
  (per-feature mean/variance over the batch, with gamma/beta affine),
  `dropout` (deterministic `hash01`-seeded mask, scaled by `1/(1-rate)`),
  `conv1d` / `conv2d` (valid, stride-1), and `rnn_cell` / `rnn_forward` /
  `gru_cell` / `gru_forward` (GRU gates `z`/`r`/`h̃` with `tanh`/`sigmoid`
  activations). These compose with the existing `dense` / `relu_vec` /
  `softmax` layers to build feed-forward, convolutional and recurrent nets
  entirely in `.lume`. Again verified as `interp/text identical`.
- **Optimisers and backprop — `lib/ml.lume` (v0.4.0).** Closes the loop that
  the v0.3.0 building blocks opened: a pure-`.lume` training cycle now lands
  end-to-end. Adds three optimisers over flat `float[]` parameters with their
  state packed into `float[][]` — `sgd_step` (vanilla SGD), `sgd_momentum_init`
  / `sgd_momentum_step` (SGD with momentum, returns `[params, velocity]`), and
  `adam_init` / `adam_step` (Adam with bias correction, returns
  `[params, m, v]`). Plus the backprop primitives `embedding_lookup` /
  `embedding_grad` (sparse row-gradient into a `vocab×dim` table) and
  `softmax_cross_entropy_loss` / `softmax_cross_entropy_grad` (the merged
  `softmax − onehot` gradient, numerically-stable). `ML_VERSION` bumps to
  `0.4.0`. The new `examples/dl_train_demo.lume` trains a softmax-regression
  classifier with Adam on a synthetic 3-class problem (loss `1.13 → 1.2e-05`,
  accuracy `1.0`), proving training runs natively in `.lume`. All new routines
  are deterministic and pass the harness as `interp/text identical`.

### Changed

- **`lib/sig.lume` now reuses `lib/complex.lume`.** `dft` / `idft` delegate
  their complex multiply to `c.cmul` instead of hand-rolling it row by
  row; `fft_radix2` keeps its parallel `re[]` / `im[]` arrays for speed.
- **Release and CI hardening.** All `actions/*` references pinned to
  40-character commit SHAs; per-job `timeout-minutes` and
  `concurrency cancel-in-progress` (off for release uploads so a tagged
  run cannot leave a partial asset set). `release.yml` gains a `verify`
  job gating the build on `make check`/`test`/`treecheck`/`check-version`,
  plus a `finalize` job asserting all four tarballs and checksums; tag
  pushes now run the full test matrix and assert `LUME_CORE_VERSION`
  matches the tag. Top-level permissions drop to `contents: read`, with
  `write` only on the asset-uploading job. `upload-artifact` moves to v5
  (node24 runtime). Staged tarballs are verified on every event via
  sha256, unpack, layout and `--help` smoke checks, with negative cases.
- **`read_file` missing-file contract pinned.** Missing or unreadable
  files return `null` without setting a VM error, so `try()` takes the
  success path `{ok:null, err:null}`; callers needing a 404 must check
  `ok == null`. Documented in `builtins_fs.c` and asserted in
  `tests/smoke.c` so the semantics cannot be "fixed" into an error.
- **Roadmap bookkeeping.** `TODO.md` updates only, no runtime behaviour:
  multipart body-spool and Downloads items closed, React SSR / nsbp-lume
  and P14/P15 blocks dropped as out-of-repo, P12 container-param audit
  closed as already covered, `no_fs` retitled after the allowlist landed,
  and the P14 sidecar execution layer scoped to `spawn()` /
  streaming-read builtins.

### Fixed

- **Cross-backend harnesses returned failure on success when temp cleanup
  failed.** All 20 `tests/*_backends.sh` use `set -e` together with
  `trap 'rm -rf "$TMP"' EXIT`. Under `errexit` a failing command inside an
  EXIT trap overrides an explicit `exit 0`, so on hosts where `rm` is
  wrapped or the temp directory cannot be removed a script printed
  `ok ...` yet exited 1 (minimal reproduction:
  `bash -c 'set -e; trap "false" EXIT; exit 0'` → 1). Cleanup is now
  best-effort (`2>/dev/null || true`) in those harnesses, in
  `native_backends.sh`, `tests/llvm-json/run.sh`, both `scripts/*.sh`
  harnesses and `install.sh`; only the test result decides the exit code.
  Verified: 20/20 harnesses print `ok` with rc=0, `make check` rc=0,
  `make native-consistency` rc=0, no cleanup diagnostics on stderr.
- **Top-level `for`-init names colliding with builtins (P1-3).** The
  typechecker seeded builtins into the same scope as top-level `let`s, so at
  top level (which has no `fn_root` boundary) `for (let ic = ...)` was
  rejected as `shadows an outer local` even though function bodies allowed
  it. Builtins now live in their own outermost scope and the check stops
  before them. Simply allowing the construct exposed a real interpreter /
  text-IR drift: the interpreter left the init binding in `vm->globals`
  (overwriting e.g. builtin `pi` for the rest of the script), while the
  emitters kept it loop-private — and those emitters gave the init slot no
  `end_line`, so a read after the loop still resolved to the loop local.
  Classic `for` now saves and restores the init binding on every exit (the
  P1-9 block-scoping shape), and the parser stamps the loop's closing line
  on the init `let` for both emitter scan passes. A negative test pins that
  shadowing a genuine top-level `let` is still rejected.
- **Float literal codegen emitted `.0` instead of `0.0`.** `LIT_NUM`
  appended `".0"` with `snprintf(buf, sizeof buf, "%s.0", buf)`, whose
  source and destination overlap — undefined behaviour that glibc turned
  into a malformed literal (e.g. `fsub double .0, %t7`), breaking the
  LLVM asm parser on Linux/asan while macOS clang happened to work.
  The bounded rewrite removed the overflow but not the aliasing; the
  follow-up now emits `0.0` directly.
- **Size-t wrap before allocation.** `gc_alloc` / `make_string` now reject
  `sizeof(Obj)+extra` and `n+1` overflow before `calloc`/`memcpy`, so a
  value-derived length cannot shrink the allocation into an
  out-of-bounds write; `gc_alloc` returns NULL and `make_string` a safe
  null string on overflow.
- **Use-after-free in anonymous-struct JSON serialisation.** `kc` was
  freed after emitting the key but still passed as a format argument to
  the following `emit_instrf`; the free now happens after all uses.
  Named-struct and map-literal paths were audited and are unaffected.
- **Leak on block-scope exit.** `env_del` memmoves deleted `let` keys out
  of the vars array without freeing them; the keys are raw `gc_strdup`
  allocations invisible to the GC. N_BLOCK restoration leaked 7 bytes per
  block exit (the CI asan leg reported 4×7 bytes).
- **Crypto randomness and native-emitter parity.** `ed25519_keypair()`
  now tries `getrandom(2)` on Linux and `arc4random_buf` on macOS before
  `/dev/urandom`, so seccomp/container environments without `/dev` can
  still generate keys; Windows gets a `BCryptGenRandom` CSPRNG and still
  fails closed rather than falling back to `rand()`.
  `crypt_verify` / `const_time_eq` were interpreter-only and broke both
  native emitters — runtime implementations and codegen entries added.
  Also fixes `build_core.bat` (missing `arena.c`, sha512/ed25519 objects,
  `-DLUME_HAS_SQLITE=0`) and the `native_sql_tx_query` SQL stub.
- **Windows `make check` noise.** An empty `LLVM_CONFIG` made
  `$(shell $(LLVM_CONFIG) --version ...)` degrade to `/bin/sh --version`,
  printing a screen of GNU long-option usage on every parse; guarded
  with `$(if)` so no shell runs when the path is empty.
- **Text-IR backend declaration / call-site type family (the `bookworm`
  lane).** The new `gcc:13-bookworm` CI leg builds `HAVE_LLVM=0` and
  assembles its `.ll` with LLVM 14, which still enforces typed pointers —
  so every place the text emitter disagreed with the per-backend native
  declaration is now caught there, even though the opaque-pointer clang on
  the local dev machine and on `ubuntu-latest`/`macos-latest` folds all
  pointers to `ptr` and accepts. Four spots fixed:
  - `emit_struct_to_map` (`src/codegen_print.c`) spelt the
    `lume_map_put_s` / `lume_map_put_obj` call return type as `i8*` instead
    of the declared `i64` — the put helpers all return `int64_t`.
  - the two-argument `get()` path (`src/codegen_call.c`) answered through
    `lume_map_get_slot` (declared `(i8*, i8*, i8*)`) but left the absent-key
    default as `i64 0`, because the pointer-default branch missed `TY_ANY`;
    now aligned with the LLVM backend's `get_zero_default`.
  - `list<bool>` element reads (`src/codegen_expr.c`) emitted
    `call i1 @lume_index_int` against the declared `i64`; bool elements now
    call it as `i64` and narrow to `i1`, matching the LLVM backend's
    `g->i64` routing.
  - the tagged-any subscript / `json()`-parse buffers (`src/codegen_expr.c`,
    `src/codegen_call.c`) parked results in an `alloca i8*` but spelt the
    stores / load through it as `i8*` instead of `i8**` — six spellings
    corrected.
- **`treecheck` privacy gate failed inside CI containers.** The gate runs
  `git rev-parse` / `git ls-tree` over `HEAD`, and `gcc:13-bookworm` runs as
  root over a checkout owned by the runner user, so git ≥ 2.35.2 refused
  every command ("dubious ownership") and the silent failure surfaced as
  `no HEAD yet; nothing tracked` — a green-looking miss. The script
  (`scripts/check-tree-privacy.sh`) now trusts the working tree via
  per-process `GIT_CONFIG_*` env config (nothing written to disk); the gate
  still scans blob *contents*, and directory ownership is not its question.

## [0.13.0] - 2026-11-04

### Added

- **Classic `for` scoping (P1-3).** `for (let i = 0; ...)` now lives in its
  own sub-scope: the init variable is loop-private, sibling loops may reuse
  the name (with different types), and the binding is invisible after the
  loop (C99 semantics) — lifting the `ri`/`ci`/`si` naming burden in
  `optim.linprog`. One change in `typecheck_stmt.c` (`case N_FOR`); backends
  untouched (the flat pre-scan + line-range-aware `asg_find` already maps
  disjoint sibling declarations to their lexical ranges precisely). Safety
  boundary: a for-init may NOT shadow an outer same-name function local — in
  the two compiling backends a nested same-name loop would mis-route
  outer-body reads located after the inner declaration line to the inner
  slot, diverging from the interpreter's `env_set` overwrite (observed 104 vs
  312). The check walks to `fn_root` only (new `CScope` flag set by `ck_fn`);
  shadowing module globals/builtins (`pi`) is safe (`asg_find` resolves
  locals before gvars, the interpreter env-overwrites the global). for-in
  iteration-variable binding reuse and ordinary block shadowing are unchanged.
- **Deterministic RNG builtins `rand_next`/`rand_float` (P1-4).** Two pure,
  stateless builtins complementing the 2026-10-24 global PCG32 stream —
  index-addressable (parallel/unordered evaluation works by construction):
  `rand_next(s): int` = splitmix64 finalizer over `s + 0x9E3779B97F4A7C15`;
  `rand_float(s): float` = top 53 bits × 2^-53 → [0,1). Wired through
  `builtins_math_basic.inc` / `builtins.h` / `interp.c` / `rt.c` /
  `codegen_call.c` + both BUILTINS tables (`llvm_codegen_internal.h`) + the
  typecheck whitelist. First Bi-table row with an int flavour and a double
  return, which surfaced latent mismatches en route: `builtin_infer_ret` no
  longer guesses int from the presence of `fn_i` but reads the real `rty`
  column, and the `cg_builtin`(text)/LLVM emission points take the result
  Val type from `rty` instead of `want`.
- **Array literal element type general inference (P1-2).** Both backends'
  `infer_list_elem` (`codegen_lit.c` / `llvm_cg_scan.inc` mirror) only
  recognized literal/ctor/tuple/nested-list elements; any other element
  (variable/index/call/arithmetic/negated variable) returned NULL → the
  whole literal collapsed to `list<any>`, and passing it to a `float[]`
  parameter failed signature matching, forcing users to pre-declare
  `let a: float[] = [big]`. A general fallback now asks `infer_node_type`
  (slots→globals→scope→arm, `sig_find`→`builtin_infer_ret`) and accepts only
  statically spellable prim/list/enum; any/struct keep the old collapse
  (anonymous shape normalization still goes through `ck_list`). Also fixed
  en route: the `OP_NEG` branch consumed negated non-literal operands and
  forced a collapse — it now takes over only for literal operands; the rest
  fall to the general fallback.

### Changed

- **Block scoping (P1-9): a `let` inside `{ }` is the block's own binding.**
  Previously a block-level `let x` permanently clobbered an outer same-name
  binding on all three backends (each in its own way, which is why the bug
  hid); now it shadows for the body and disappears at the closing brace,
  C-style. The checker's `ck_blk` already had block scope, so type-level
  behavior is unchanged. Known boundary: line-granularity ranges cannot tell
  a use in the block's LAST statement line apart from a same-line statement
  AFTER the block; multi-line code is exact. Also fixed en route: block-level
  `type` declarations never actually worked (pass A registers top-level names
  only) — a nested `type` now registers into the struct table, and a nested
  `enum` is a clear early error. Downstream code that relied on the old
  clobber semantics needs review.

### Fixed

- **Top-level reads of built-in `pi`/`e` (P1-8).** The interpreter seeds its
  globals with the constants, but the compiling backends only resolved
  locals + gvars, so `let top = pi * 2.0 + e;` failed with `unknown variable
  'pi'` under `--compile-text`/`--compile` (in-function reads were fine).
  Both `cg_var` and both inference legs now fall back to the constant;
  a user `let pi` still shadows it.
- **Parser diagnostics printed wrong token names.** Adding `TOK_AMP`/
  `TOK_CARET` to the `TokenType` enum without extending the `TOKEN_NAMES`
  table shifted every punctuation name by two — `expected ), got {` was
  printed as `expected }, got [`. Parsing was correct; diagnostic-keyed
  negative tests failed on the mismatch. The table is fixed and a
  `_Static_assert` (table length == `TOK_MAX`) now turns "added a token,
  forgot the table" into a compile error.
- **Block-scoping save/restore pins saved values against the GC.** The save
  phase stored outer bindings' previous Values in a malloc'd C array; once
  the block's own `let` overwrote the env slot, that array was the ONLY
  remaining reference — but `gc_collect`'s roots are the VM value stack, the
  globals env and the active env chain, never the C heap. A collection
  triggered inside the block body therefore freed the saved Obj, and the
  restore wrote a dangling Value back (observed: a shadowed 36-char string
  returned as null after a 200k-iteration body). Saved values are now pinned
  on the VM value stack (`env_set`'s own idiom) and the pins are popped
  after the restore; the longjmp return path is safe (the call frame resets
  stack_count to its slot base).
- **Block-scoped top-level lets no longer become module globals.** A
  let/let-pat owned by a block at the module top level (an if/while/{}
  in the module body) carries a non-zero end_line from parse_block, but the
  scanner's scanning_top branch still pushed it into gvars as module
  storage — aliased onto the same `@lv_` slot as the outer global it
  shadows. That made the shadow leak past its block in both native emitters,
  so interp printed the restored outer value while compile-text/compile-llvm
  printed the shadowed one (backend-parity gate red). Only a genuine
  module-storage binding (end_line == 0) takes the global path now; every
  block-owned binding falls through to the local-only branch.
- **Cross-build darwin-x64 tarball ships `lib/`.** The native build stages
  staged `lib/` into the release archive but the darwin-x64 cross-build
  stage omitted it, so that archive shipped without the lib/*.lume standard
  library. Aligned with the native stages.
- **`make pack` now ships `lib/`.** The tarball carried only `bin/lume-core`
  plus docs and gate scripts, so every downstream project that writes
  `import "../lume-core/lib/peer.lume"` had to copy those sources out of a
  checkout by hand — and hand-copied trees drift silently. One image shipped a
  13 KB stale `peer.lume` while the source tree had 17 KB; the only symptom was
  `module 'peer' has no export 'config_warnings'`, which points at the call
  site, not at the stale file. Packaging `lib/` lets a project pin a version
  (`LUME_CORE_VERSION`) instead of copying, so the stale-copy failure mode
  disappears rather than being detected after the fact.
  Note this is source, not something compiled into the binary: the interpreter
  reads these files at `import` time.

## [0.12.0] - 2026-10-31

### Added

- **`lib/approval.lume` — multi-tier approval chain (duty separation, not role
  levels).** Roles are `agent_operator` / `agent_reviewer` /
  `agent_reviewer_second` / `human_admin`, each mapped to a **disjoint action
  set** — `human_admin` can `approve` but cannot `execute`, so the final
  approver cannot bypass the flow and act directly. A numeric `role_level`
  model would have granted exactly that by inheritance, which is what
  separation-of-duties forbids. Chains are chosen by risk (`peer`/`low` → one
  tier; `medium`/`high`/unknown → three tiers; **unknown risk is treated as
  strictest, never permissive**). The chain's state lives here; a stateless
  decision engine would only ever answer the single question "may this role
  act?", so the stateful flow is deliberately kept out of it. Mirrored in
  `lume-lan/scripts/a2a_worker.py` (the worker runs in Python), with a
  cross-implementation parity test feeding the same 8 scenarios to both and
  comparing `(ok, done, next_role, rejected)`.

- **`lib/identity.lume` — per-node signing keys (peer identity).** With a single
  shared `PEER_SHARED`, any holder could sign under another node's name, so the
  `node` in a signature proved nothing. Keys are now derived per node
  (`hmac_sha256(PEER_ROOT, "peer:" + node)`) and the server verifies against the
  key belonging to the **claimed** node — signing with your own key while
  claiming to be someone else fails. Unknown nodes are rejected before
  verification. Backward compatible: without `PEER_ROOT` the shared-key path
  still runs, but a server with `PEER_ROOT` will reject shared-key callers
  (fail-closed on purpose — mixing modes would leave a bypass).
  **Boundary, stated plainly:** this is *symmetric* derivation, so a node that
  knows the root can still forge. It stops misconfiguration and key mix-ups
  (the common failures), not a malicious node — that needs asymmetric signing,
  which lume has no builtin for yet.

- **`lib/domains.lume` — domain → review-chain mapping (cross-domain second
  reviewer).** A role alone is not enough: *who may review depends on what is
  being reviewed* — `lume-scanner` can judge stock data but not a blog post.
  So the registry is keyed by domain, and `review_second` is deliberately a
  node from **another** domain: two experts in the same field tend to share
  the same blind spot, which makes the second review redundant. The trade-off
  (the second reviewer may miss domain detail) is accepted, since its job is
  to ask "why should this be trusted" rather than to re-check the maths.
  Unregistered or malformed domains fall back to `human_admin` — **never** to
  "nobody reviews". Registry lives at `.data/domains.json` (one central file,
  because cross-domain review requires knowing the other domains' nodes).
  Mirrored in `lume-lan/scripts/a2a_worker.py` with a parity test.

### Added

- **Route-level SSE: a handler may return `{ sse: [...] }`.** The framework emits
  each array element as an `data: <json>` event over `text/event-stream`, without
  a `Content-Length` (SSE is close-delimited), and adds `X-Accel-Buffering: no`
  so a buffering proxy cannot silently defeat it. Two deliberate guards: the
  client must send `Accept: text/event-stream` — otherwise the same route
  degrades to a normal JSON body, because streaming into a client that does not
  expect it (a browser, a buffering middlebox) shows nothing until the end,
  which is worse than a single response — and elements that are already strings
  are sent verbatim, everything else is JSON-serialized. Embedded newlines are
  split into multiple `data:` lines per RFC. Security headers match
  `send_resp` (nosniff / frame-deny / referrer-policy); CSP is omitted since an
  event stream is not a document.

  Note this is *synchronous replay*: lume has no async primitive, so the handler
  builds the whole array before any byte is written. Clients see a conformant
  event order but not incremental progress.

### Fixed

- **Native backends SIGSEGV'd on any key access to a map/list function
  parameter (P12).** `func f(m) { return str(get(m, "k", "d")); }` spliced the
  map pointer into the callee as `i8* %p0`, but the read path then emitted
  `load i8*, i8** %p0` — treating the parameter as a stack cell and
  reinterpreting the first word of the LumeMap header as a pointer. The
  interpreter was always correct; both native legs crashed on the first `get`
  / `keys` / `[]` inside the callee. Fixed by marking opaque-pointer
  parameters (anonymous struct / list / enum / result / func) as "slot IS the
  value" and skipping the load — text in `cg_var` via the `%p` slot, libLLVM
  via a new `Asg.param` flag plus `ptr_like_param()`. Named-struct parameters
  keep their original address semantics. Pinned in
  `tests/native-consistency.lume`; the suite had **zero** map-parameter
  coverage before this, which is why the three-leg invariant never caught it.

### Added
- **`lib/peer.lume` — node-to-node peer protocol.** First module under a new
  `lib/` (thin-stdlib convention): HMAC-SHA256 signed request/response between
  lume nodes over LAN HTTP, built only from existing builtins
  (`http_*` + `hmac_sha256` + `server{}`), so it works on every backend's
  host path without new runtime. Exports `sign` / `verify` / `verify_get` /
  `verify_post` / `signed_url` / `get_peer` / `post_peer` / `const_eq` /
  `path_only` / `prefix_of` / `node_info` / `new_nonce`. Auth params ride the
  query string (route handlers cannot read request headers — `make_req_map`
  exposes only method/path/query/query_params/params/body/session), and the
  signature scope binds method+path+body so a tampered body or a replayed
  signature at another endpoint fails. Config via `PEER_KEY` / `PEER_NAME` /
  `PEER_SKEW_SECS`; an empty `PEER_KEY` disables the whole surface
  (fail-closed). Transport is plaintext HTTP (no custom CA support), so the
  signature guarantees integrity/authenticity but not confidentiality.

- **Technical-indicator sequence builtins (#54): `rolling_max` / `rolling_min` /
  `kdj` / `williams_r` / `atr` / `obv`.** Adds the two trailing-window
  extremum primitives KDJ / Williams %R / ATR build from, plus the multi-
  sequence OHLC indicators that a Python pandas ETL computes. Signatures:
  `rolling_max(list, window)` / `rolling_min(list, window)` → float list
  (window−1 leading NANs, twin of `rolling_mean`); `kdj(high, low, close,
  period)` → `{rsv, k, d, j}` map of full-length float lists (rsv is the
  close's position in the trailing high/low band — a flat band answers 50 so
  no NAN leaks into k/d; k/d are 1/3-EWMs seeded at the first valid rsv;
  j = 3k − 2d); `williams_r(high, low, close, period)` → float list (−100 at
  the band high, +100 at the band low, flat band 0); `atr(high, low, close,
  period)` → float list (true range max(h−l, |h−prevC|, |l−prevC|) then the
  rolling mean); `obv(close, volume)` → float list (on-balance volume, seeded
  0, first element's NaN diff matches pandas `fillna(0)`). The three-list
  forms are a new multi-`LumeList*` input shape (mirrors `alpha_beta`'s two-
  list dispatch). Interpreted in `builtins_math_quant.inc`, mirrored in
  `rt.c` (`lume_bi_rolling_max/min/kdj/williams_r/atr/obv`), wired through
  both native emitters (text + LLVM `cg_builtin`/`cg_call`, `type_anon_struct`
  boundary for `kdj`, `type_list(float)` for the rest), the `typecheck`
  name + arity tables, and `interp` dispatch. Pinned by a new `#54` section in
  `tests/quant-consistency.lume` (deterministic linear prices keep KDJ/Williams
  constant so all three legs print byte-identically).

## [0.11.0] - 2026-10-25

### Added

- **Refactor: `src/builtins_math.c` split into domain `.inc` fragments.**
  The 2824-line file (grown from 328 over the quant development) is now a
  27-line hub that `#include`s `builtins_math_basic.inc` (fundamental
  numerics), `builtins_math_stochastic.inc` (random / distribution /
  sampling / financial paths / Black-Scholes / hypothesis tests / copula),
  and `builtins_math_quant.inc` (quant statistics / portfolio / risk /
  technical indicators / time series / trading stats). Single translation
  unit, byte-identical behaviour, no build-list (`SRCS`) change, no
  symbol/registry change; verified by `quant-consistency` and the
  three-backend `native-consistency` harness.

- **F-test family: `f_stat` / `f_pvalue`.** `f_stat(a, b)` answers the
  sample-variance ratio s1²/s2² (n−1 denominators via `lume_bi_variance`,
  so df = n−1 on each side); a zero-variance denominator answers NAN (data
  property, matching the #48 contract). `f_pvalue(F, df1, df2)` answers
  the F upper tail 1 − I_x(df1/2, df2/2) with x = F·df1/(F·df1+df2)
  through `lume_bi_ibeta`, ULP-clamped at 0. Both are emitted as a
  two-list → double hand-written block (text + LLVM, `chisq_stat`'s
  pattern) with `f_pvalue` also in the scalar-driven stats table
  (3 doubles → double). New cross-backend rows in
  `quant-consistency.lume/.expected`, 9 pinned Python references
  (`quant-refcheck.py`: `f_stat_ref` from `statistics.variance`, the
  p-value against a definition-based F-density integration in log-x,
  independently verified via the F(1,d2) = t(d2)² identity), and 2 fuzz
  rows appended at the dataset tail (RPP 149 → 151, absolute row-numbered
  property assertions untouched). Runtime note: rt.c forward-declares
  `lume_bi_variance` for the native-backend compile, and the LLVM
  `f_stat` block must not free the LLVMValueRef operands (heap
  corruption); both fixed during bring-up.
- **Statistical builtins infer `float` and emit on the native backends.**
  `normcdf` / `erf` / `gamma` / `lgamma` / `igamma` / `ibeta` /
  `tdist_cdf` / `chisq_cdf` had interpreter support and a text-backend Bi
  table but no inference entry and no libLLVM emit leg, so an unannotated
  `let p = tdist_cdf(...)` refused to compile natively (the P4
  counter-example). All eight now infer `TY_FLOAT` (`codegen_scan.c` +
  `llvm_cg_scan.inc`) and emit through `rt.c`'s `lume_bi_*` helpers
  (`llvm_cg_call.inc`, arity-checked). `tests/native_backends.sh` gains a
  stats cross-backend block; the AI-gate counter-example flipped to the
  type mismatch `let p: string = tdist_cdf(...)`.
- **P6 sql surface joins the AI self-verification loop.** `gen-sql-tx`
  seed (tx open → write → query → commit) joins the produce manifest, and
  `verify-ai-lume.sh` gains an availability probe: a sql-bearing program
  is judged only where the build has libsqlite3 (scratch `SQLITE_DB`,
  same protocol as `native_backends.sh`'s sql block) and skipped with a
  note elsewhere. The ai-verify CI job installs `libsqlite3-dev` so the
  seed is genuinely judged there.
- **Quant-analysis builtins: mean / variance / stddev / median /
  percentile / covariance / correlation / linreg / pct_change /
  max_drawdown.** Ten list-argument statistics and time-series helpers
  with the same three-leg contract as the CDFs: interpreter wrappers
  (`builtins_math.c` native_*, validated with vm_set_error), native
  runtime (`rt.c` lume_bi_*), and type inference + emission on both
  native backends (arity table in `typecheck.c`, inference in
  `codegen_scan.c` / `llvm_cg_scan.inc`, list-arg emit branches in
  `codegen_call.c` / `llvm_cg_call.inc` — sort()'s pattern).
  `variance` / `stddev` are sample (n-1); `percentile(p)` linearly
  interpolates for p∈[0,100]; `linreg` returns a fresh `{slope,
  intercept, r2}` map; `pct_change` returns a fresh percentage list
  (n-1, NAN over a zero previous value); `max_drawdown` answers a
  positive percentage. `tests/quant-consistency.lume` pins byte-identical
  output across the interpreter / text / LLVM legs, and
  `examples/quant.lume` walks a price/benchmark study.
  `tests/quant-refcheck.py` cross-checks the pinned values against Python's
  `statistics` module, and `tests/quant-fuzz.py` runs seeded random series
  through all three legs, verifying every printed number against Python
  reference implementations plus math-property assertions; both are wired
  into `tests/native_backends.sh` and skipped when no python is found.
  `variance`/`stddev`/`covariance`/`correlation`/`linreg` use Welford's
  single-pass recurrences (identical on both the interpreter and native
  sides) so sums of squares never run through a large precomputed mean —
  the naive two-pass form degrades on data riding a large offset, which
  the fuzz's large-offset distribution family now pins down.
- **Quant builtins grow a distribution-shape and rolling/EWMA family.**
  `skew` (adjusted Fisher-Pearson sample skewness, n≥3), `kurtosis`
  (sample excess Fisher kurtosis, n≥4), `rolling_mean` / `rolling_stddev`
  (list + window; window not yet full answers NAN; `rolling_stddev` uses
  ddof=1 like pandas), and `ewma` (list + alpha∈(0,1], recursive
  alpha·x + (1−alpha)·prev, out[0]=x[0]) join the ten existing quant
  helpers with the same three-leg contract: interpreter `native_*` in
  `builtins_math.c`, `lume_bi_*` in `rt.c`, inference + list-arg
  emission in `codegen_scan.c` / `codegen_call.c` and `llvm_cg_scan.inc`
  / `llvm_cg_call.inc`. A float window truncates through the new
  `lume_bi_ftoi` helper on both native backends (matching the
  interpreter's `(int64_t)` cast); the scalar form of `ewma` alpha
  widens through the existing `lume_bi_float`. `tests/quant-refcheck.py`
  now carries 39 fixed cases (Python-verified skew/kurtosis/rolling/ewma
  references) and `tests/quant-fuzz.py` 380 checks (10 series × 38 rows,
  one dataset row per printed value) — all green, byte-identical across
  the interpreter / text / LLVM legs.
- **`norminv(p)` — inverse standard-normal CDF joins the distribution
  family.** Acklam's rational approximation (2011, max |error| ~1.15e-9)
  with dedicated low/high-tail branches, implemented identically in
  `builtins_math.c` (`bi_norminv`) and `rt.c` (`lume_bi_norminv`) and
  registered like the other float-only builtins (BUILTINS table +
  inference in both scan files). `p` outside (0,1) reports an error on
  the interpreter and answers NAN on the native backends. The reverse
  round-trip `normcdf(norminv(p)) == p` is exercised at every fuzz
  dataset (390 checks now) plus fixed values in quant-refcheck (45 cases)
  and quant-consistency.
- **Monte Carlo RNG builtins — `seed`/`rand`/`rand_range`/`rand_int`/
  `rand_normal` (2026-10-24).** Deterministic PCG32 (O'Neill PCG-XSH-RR)
  with a fixed default seed and increment, so the same program produces the
  same stream on every run and byte-identically across the interpreter /
  text / LLVM legs. `seed(n)` re-bases the stream (state=n, default inc) for
  reproducible experiments; `rand()` maps the top 24 bits to [0,1);
  `rand_range(lo,hi)` = lo + (hi−lo)·rand; `rand_int(lo,hi)` draws 64 bits
  (two outputs, low word first) and reduces mod span; `rand_normal(µ,σ)` is
  Box-Muller with a 2⁻²⁵ bias keeping u1/u2 out of log(0). All five carry
  explicit arities (rand 0 args; the rest 1–2, int/float mixed), so they
  live as hand-emitted declares in both native emitters (ints widen via
  `lume_bi_float`, floats truncate via `lume_bi_ftoi`) rather than the
  BUILTINS table; the interpreter mirrors the same constants and consume
  order. `tests/quant-consistency.lume` pins the seed-42 stream (8 rows,
  three legs byte-identical); `tests/quant-refcheck.py` adds 8 fixed PCG32
  cases cross-checked against an independent Python implementation (53
  total); `tests/quant-fuzz.py` grows to 470 checks (10 series × 47 rows)
  with rand/rand_range/rand_int bound assertions and a re-seed round-trip
  (last row must equal the first) under every distribution kind.
- **Monte Carlo distribution family 鈥?`rand_bool`/`rand_exponential`/
  `rand_poisson`/`shuffle` (2026-10-25).** The RNG surface grows a
  Bernoulli draw, an exponential sampler, a Poisson sampler and a
  Fisher-Yates shuffler, all on the same deterministic PCG32 stream:
  `rand_bool(p)` answers 1 with probability p (p outside [0,1] reports
  an error on the interpreter and answers 0 natively);
  `rand_exponential(rate)` is the inverse-CDF `-ln(u)/rate` (rate 鈮?0
  likewise errors / NAN); `rand_poisson(lambda)` runs Knuth's
  multiplicative method with an `exp(-lambda)` underflow guard (errors /
  -1); `shuffle(list)` returns a fresh permutation, leaving its input
  untouched and consuming `rand_int(0,i)`'s two PCG32 draws per step so
  every backend stays byte-identical. `rand_bool`/`rand_poisson` infer
  `TY_INT`, `rand_exponential` `TY_FLOAT` and `shuffle` a float list,
  all with explicit arities like the base five.
  `tests/quant-consistency.lume` pins 9 more seed-42 rows (52 total,
  three legs byte-identical); `tests/quant-refcheck.py` adds 9 fixed
  cases against the independent Python PCG32 (62 total);
  `tests/quant-fuzz.py` grows to 560 checks (10 series 脳 56 rows) with
  bool/exponential/poisson bound assertions and a second re-seed
  round-trip after the distribution rows.
- **Continuous-distribution samplers on the deterministic stream:
  `rand_cauchy` / `rand_gamma` / `rand_beta` / `rand_chisq` /
  `rand_student_t`.** Five more Monte Carlo builtins with the same
  three-leg contract. `rand_gamma` is Marsaglia-Tsang 2000 (ACM TOMS
  algorithm 679): shape<1 boosts via a shape+1 draw raised to 1/shape,
  shape>=1 runs the rejection loop (Box-Muller z, then one u per round)
  — the loop count is data-dependent but the fixed PCG32 stream keeps
  the accepted value and the next consumer's stream position identical
  across backends; `rand_beta(a,b)` = Ga/(Ga+Gb) from two sequential
  gamma draws; `rand_chisq(k)` = twice gamma(k/2); `rand_student_t(df)`
  = a standard normal over sqrt(chisq/df); `rand_cauchy(loc,scale)` is
  the one-draw inverse-CDF tan. All five infer `TY_FLOAT` (both scans)
  and emit through rt.c's `lume_bi_*` (both call emitters, extending the
  2-param and 1-param RNG branches); invalid parameters error in the
  interpreter and answer NAN natively. `tests/quant-consistency.lume`
  pins 7 more rows (59 total, three legs byte-identical);
  `tests/quant-refcheck.py` adds 7 cases against the independent
  absolute-k Python Marsaglia-Tsang (69 total); `tests/quant-fuzz.py`
  grows to 630 checks (10 series × 63 rows) with positivity, range and
  finiteness assertions on the new samplers.
- **Inverse-transform samplers: `rand_geometric` / `rand_weibull` /
  `rand_logistic` / `rand_pareto` / `rand_laplace`.** Five more Monte
  Carlo builtins, each consuming exactly one 2^-25-biased draw (every
  formula has a log pole at the endpoints, so the anti-zero bias that
  rand_normal / rand_exponential already carry is reused). `rand_geometric`
  answers the failure count `floor(ln(ub)/ln(1-p))` for p∈(0,1] (TY_INT);
  the four continuous ones are closed-form inverse CDFs (TY_FLOAT).
  Invalid parameters error on the interpreter / answer -1 or NAN
  natively. Both scans infer, both call emitters extend the 2-param and
  1-param RNG branches. `tests/quant-consistency.lume` pins 7 more rows
  (66 total); `tests/quant-refcheck.py` adds 7 absolute-k cases (76
  total); `tests/quant-fuzz.py` grows to 700 checks (10 series × 70 rows)
  with non-negativity, positivity and finiteness assertions on the new
  samplers.
- **Mixed-arity samplers: `rand_binomial` / `rand_lognormal` /
  `rand_gumbel` / `rand_rayleigh` / `rand_triangular`.** Five more Monte
  Carlo builtins on the deterministic PCG32 stream. `rand_binomial(n, p)`
  is the first builtin with a mixed signature `(int64_t, double)` — n
  truncates through `lume_bi_ftoi`, p widens through `lume_bi_float`, and
  both call emitters gained a dedicated mixed-arity branch — answering the
  success count of n independent Bernoulli draws (n plain draws, TY_INT;
  n<0 or p∉[0,1] errors / answers -1). `rand_lognormal(mu, sigma)` is
  exp(Box-Muller) on two biased draws; `rand_gumbel(mu, beta)` and
  `rand_rayleigh(scale)` are closed-form draws on one biased draw (the
  inner double log has no pole inside the biased domain); `rand_triangular
  (lo, hi)` is the symmetric inverse CDF on one plain draw (no poles, so
  the unbiased draw is reused). `tests/quant-consistency.lume` pins 7 more
  rows (74 total); `tests/quant-refcheck.py` adds 7 absolute-k cases (83
  total); `tests/quant-fuzz.py` grows to 770 checks (10 series × 77 rows)
  with binomial range, positivity and finiteness assertions on the new
  samplers.
- **Advanced samplers: `rand_zipf` / `rand_negative_binomial` /
  `rand_erlang` / `rand_von_mises` / `rand_multinomial`.** Five more
  Monte Carlo builtins on the deterministic PCG32 stream.
  `rand_zipf(n, s)` precomputes the i^-s weights once per call and answers
  one plain draw against the cumulative mass (O(n) setup, TY_INT);
  `rand_negative_binomial(r, p)` sums r geometric failure counts (r biased
  draws, TY_INT); `rand_erlang(k, rate)` sums k exponentials (k biased
  draws); `rand_von_mises(mu, kappa)` runs the Best-Fisher rejection loop
  (each round exactly two draws — one plain for z, one biased for the
  acceptance test — so the data-dependent round count stays byte-identical
  across backends; kappa = 0 and the vanishing-rho case fall back to one
  plain draw on the uniform circle); `rand_multinomial(n, probs)` runs n
  weighted draws against the probs list and answers a fresh int list —
  the first list-returning sampler, emitting through the shuffle-shaped
  i8* branch with n truncated via `lume_bi_ftoi`. All five infer (zipf /
  negative-binomial TY_INT, erlang / von Mises TY_FLOAT, multinomial a
  TY_INT list); the (i64, double) mixed-arity emit block now serves four
  samplers. Invalid parameters error on the interpreter / answer -1, NAN
  or an empty list natively. `rand_zipf`'s exact value is not pinned in
  the Python reference (a 1-ULP libm difference between mingw pow and
  Python's UCRT pow can flip the discrete rank at a bucket boundary), so
  quant-fuzz keeps a [1,n] range property on every dataset instead.
  `tests/quant-consistency.lume` pins 7 more rows (81 total);
  `tests/quant-refcheck.py` adds 5 absolute-k cases (88 total);
  `tests/quant-fuzz.py` grows to 840 checks (10 series × 84 rows).
- **Financial paths + Black-Scholes: `sim_gbm` / `sim_bridge` /
  `sim_ou` / `sim_merton` + `bs_call` / `bs_put` / `bs_delta_call` /
  `bs_delta_put` / `bs_gamma` / `bs_vega`.** Ten builtins that turn the
  Monte Carlo stream into a pricing toolkit. The four path simulators
  answer n+1-point float lists (index 0 = the start value) on the same
  deterministic PCG32 stream: `sim_gbm` = geometric Brownian motion
  (`S·exp((μ−σ²/2)dt + σ√dt·Z)` per step, each Z a Box-Muller pair);
  `sim_bridge` accumulates σ√dt·Z increments and linearly bridges them
  so the endpoint lands exactly on the target (each path step consumes a
  Box-Muller pair, and the final value reproduces the target to the last
  ULP on every backend); `sim_ou` = the exact Ornstein-Uhlenbeck
  recurrence `μ+(x−μ)e^(−θdt)+σ√((1−e^(−2θdt))/(2θ))·Z`;
  `sim_merton` layers Poisson jumps on the GBM diffusion (per step: one
  Box-Muller pair for diffusion, Knuth's Poisson on λ·dt — consuming
  nj+1 draws including the mandatory first — and, when nj > 0, one joint
  Box-Muller pair scaled by √nj·σ_j for the jump size). The six
  Black-Scholes helpers are scalars sharing one `bi_normcdf`
  (0.5(1+erf(x/√2))) so all three backends agree to the last ULP:
  call/put prices (S·N(d1)−K·e^(−rT)·N(d2) and the mirror), delta
  call/put (N(d1), N(d1)−1), gamma (φ(d1)/(S·σ√T)) and vega
  (S·φ(d1)·√T). Invalid parameters return an empty list / NAN natively
  and error on the interpreter. All ten emit through dedicated
  hand-built declare blocks (sim_* return i8* with an int/double-mixed
  tail — the step count truncates via `lume_bi_ftoi`; bs_* are pure
  double×5→double). `tests/quant-consistency.lume` pins 12 more seed-42
  rows (93 total, three legs byte-identical, including a re-seeded GBM
  replay); `tests/quant-refcheck.py` adds 13 absolute-k cases (101
  total); `tests/quant-fuzz.py` grows to 950 checks (10 series × 95
  rows) with endpoint/pricing/delta range and re-seed round-trip
  assertions. This closes the fixture-layout audit started this round:
  the linreg slope row lives inside a `let fit = linreg(...); print(...)`
  compound statement, so per-dataset print counts that scan for
  `print(`-prefixed lines undercount by one — the fuzz rows-per-dataset
  constant and every row-position assertion now use the fixture's true
  95-row layout with absolute positions instead of tail-relative
  offsets.
- **Hypothesis-testing builtins: `z_test` / `z_pvalue` / `tstat` /
  `ttest_p` / `chisq_stat` / `chisq_p`.** Six builtins that close the
  loop between the distribution CDFs and the quant list helpers: the
  one-sample z-statistic `(mean−μ)/(σ/√n)` (n≥1, σ>0), its two-sided
  p-value `2(1−Φ(|z|))` (clamped at 1), the one-sample t-statistic
  `(mean−μ)/(s/√n)` (n≥2, s>0; a zero-variance sample answers NAN),
  the two-sided t p-value `2(1−F_t(|t|, df))` (clamped at 1), the
  chi-square statistic `Σ(o−e)²/e` (equal-length lists, e>0, all
  finite) and its upper-tail p-value `1−F_χ²(x, df)` (clamped at 0).
  All three p-values reuse the interpreter's CDFs (`lume_bi_normcdf`
  / `lume_bi_tdist_cdf` / `lume_bi_chisq_cdf`), so the three legs
  agree to the last ULP; invalid parameters error on the interpreter
  and answer NAN natively. The list-arg statistics emit through the
  percentile-style special-case blocks on both native backends (int
  scalars widen via `lume_bi_float`), and the pure-scalar p-values sit
  in the BUILTINS Bi table / LLVM stats table. The new rt.c block sits
  before the `lume_bi_mean`/`lume_bi_stddev` definitions it reuses, so
  it carries forward declarations to keep C99 implicit-declaration
  warnings out of the text backend.
  `tests/quant-consistency.lume` pins 14 more rows (107 total, three
  legs byte-identical; z_test answers √3, chisq_p(3.84146,1) = 0.05
  and z_pvalue(2.5758) = 0.0100008 on the classic critical values);
  `tests/quant-refcheck.py` adds 14 cases (115 total) whose p-value
  references are definition-based — the Student-t CDF by numerical
  integration of its density, the chi-square CDF by closed forms
  (erf / exponential / gamma by parts) or integration — so agreement
  is independent of rt.c's ibeta/igamma formulas;
  `tests/quant-fuzz.py` grows to 1010 checks (10 series × 101 rows)
  with finiteness and (0,1] p-value assertions on the new rows.
- **Multivariate-distribution / copula samplers: `rand_dirichlet` /
  `rand_binormal` / `rand_gauss_copula` / `rand_t_copula`.** Four
  builtins that move the Monte-Carlo layer from univariate samplers to
  dependent vectors: `rand_dirichlet(alphas)` turns iid Gamma(αᵢ, 1)
  draws (the existing `bi_gamma_sample`, one stream draw per round plus
  the boost draw below shape 1) into a normalized simplex share and
  returns a flat float list; `rand_binormal(mu1,mu2,sd1,sd2,rho,n)`
  samples n pairs `x1 = μ1+σ1·z1`, `x2 = μ2+σ2·(ρ·z1+√(1−ρ²)·z2)` from
  two Box-Muller pairs each; `rand_gauss_copula(rho,n)` feeds the same
  correlated normal pair through `lume_bi_normcdf`, so both marginals
  answer probabilities in (0,1) and the row U(0,1)-marginality is exact;
  `rand_t_copula(rho,df,n)` scales the pair by a shared
  `√(df/chisq(df))` draw (`2·bi_gamma_sample(df/2)`) and pushes the
  result through `lume_bi_tdist_cdf`, adding the common-tail dependence
  the Gaussian copula lacks. Invalid parameters answer an empty list
  (n<1, rho outside (−1,1), NAN shapes); the interp / text / LLVM
  emitters mirror the sim_* list-argument blocks (flat list for
  dirichlet, scalar→list with a trailing count for the rest), and the
  LLVM blocks keep the calloc'd carrier free / reference-free pattern.
  `tests/quant-consistency.lume` pins 13 more rows (120 total, three
  legs byte-identical; every call re-seeds 42 so the rows replay from
  the absolute start of the stream); `tests/quant-refcheck.py` adds 12
  cases (127 total) whose references replay the same absolute stream
  position-by-position — `pcg_dirichlet` via the existing `pcg_gamma`,
  the copulas via `pcg_rand_normal` + `_bs_ncdf` / the definition-based
  `tdist_cdf_ref` integration — so agreement is independent of rt.c's
  gamma loop and ibeta CDF; `tests/quant-fuzz.py` grows to 1050 checks
  (10 series × 105 rows) with (0,1) simplex-share / probability and
  finiteness assertions on the four new rows.
- **Time series & ratios: `autocorrelation` / `treynor_ratio` /
  `omega_ratio`.** The dependence and distribution-risk layer.
  `autocorrelation(series, lag)` answers the lag-k ACF on the aligned
  segment — cov(x[0..n−lag], x[lag..n])/var(x[0..n−lag]), both sample
  via the shared joint-Welford (lag ∈ [1, n−2], n ≥ 3) — the
  reproducible white-noise / strategy-residual check.
  `treynor_ratio(returns, benchmark, rf)` answers (mean_r − rf)/β with
  the exact alpha_beta β (joint-Welford) — reward per unit of
  systematic risk; zero-variance benchmark or β = 0 answers NAN (data
  property). `omega_ratio(returns, threshold)` answers
  mean(max(x−t,0))/mean(max(t−x,0)) — the full-distribution gain/loss
  ratio that Sharpe cannot see; a zero loss side answers NAN. Emission:
  omega_ratio joins the percentile (list, scalar) → double block,
  autocorrelation gets the (list, i64) → double block (lag truncates
  through lume_bi_ftoi), treynor_ratio the (list, list, double) →
  double block (rf widens through lume_bi_float) — text and LLVM, with
  the inference twin in codegen_scan/llvm_cg_scan. Verification:
  `tests/r54-smoke.lume` (3 legs byte-identical; Python recomputes ACF
  −0.72093 / 0.147059, Treynor 0.0066667, Omega 3 / 0.25 and the NAN
  data properties), `tests/quant-consistency.lume` grows to 170 rows,
  `tests/quant-refcheck.py` to 161 cases, `tests/quant-fuzz.py` to
  1330 checks (10 series × 133 rows).
- **Rank statistics & signal evaluation: `rank` / `spearman` / `ic`.**
  The monotonicity and forecast-quality layer.
  `rank(list)` answers 1-based average ranks — ties share the mean of
  their rank range (binary-search rank assignment over the sorted
  copy), the primitive behind monotone transforms and IC. `spearman(x,
  y)` answers the Pearson over the rank pairs via the shared
  joint-Welford — the scale-free correlation that survives outliers and
  monotone transforms; a constant side answers NAN (data property).
  `ic(signal, returns, lag)` answers the rank correlation between a
  signal and its forward returns lagged k periods —
  spearman(signal[0..n−lag], returns[lag..n]), the standard
  forecast-quality measure in factor research; lag outside [1, n−2]
  answers NAN. Emission: rank joins the pct_change (i8*) → i8* float
  list block, spearman joins the covariance (i8*, i8*) → double block,
  ic gets a (i8*, i8*, i64) → double block (lag truncates through
  lume_bi_ftoi) — text and LLVM, with the inference twin in
  codegen_scan/llvm_cg_scan; the text leg declares the three new rt
  entries. Verification: `tests/r55-smoke.lume` (3 legs byte-identical;
  Python recomputes ranks [3.5,1,2,3.5] / [2,2,2], Spearman −1 /
  0.833333, IC 1 / 0.8 and the NAN data properties),
  `tests/quant-consistency.lume` grows to 178 rows,
  `tests/quant-refcheck.py` to 166 cases, `tests/quant-fuzz.py` to
  1360 checks (10 series × 136 rows).
- **Annualization & return families: `annualized_return` /
  `annualized_volatility` / `sharpe_annualized` / `cumulative_return`.**
  The industry-standard reporting layer.
  `annualized_return(prices)` answers the geometric per-period
  annualization end/start^(1/(n−1))−1 on strictly positive prices
  (non-positive price → NAN); `annualized_volatility(returns)` scales
  the #33 sample standard deviation by √252 (the daily→yearly
  convention); `sharpe_annualized(returns, rf)` reuses the #48
  Sharpe and applies the same scale (zero-volatility series → NAN);
  `cumulative_return(prices)` answers last/first−1 with NAN on
  non-positive endpoints. Emission: the three price/return scalars join
  the mean (i8*) → double block, sharpe_annualized joins the
  bootstrap_se_mean (i8*, double) → double block — text and LLVM, with
  the inference twin and the text-leg declares. Verification:
  `tests/r56-smoke.lume` (3 legs byte-identical; Python recomputes
  0.0192449 / 0.332986 / 7.56787 / 6.0543 / 0.1 / 0.125 and the two NAN
  data properties), `tests/quant-consistency.lume` grows to 186 rows,
  `tests/quant-refcheck.py` to 171 cases, `tests/quant-fuzz.py` to
  1400 checks (10 series × 140 rows).
- **Volatility & risk derivatives: `semivariance` /
  `downside_deviation` / `param_var` / `kelly_fraction`.**
  The lower-part-moment and model-based risk layer.
  `semivariance(returns)` answers the mean-based lower-part moment
  Σmin(0, x−μ)²/n — the variance that only the losses contribute (a
  flat series answers 0); `downside_deviation(returns, threshold)`
  answers √(Σmin(0, x−t)²/n) — the Sortino denominator exposed on its
  own; `param_var(returns, level)` answers the normal-model value at
  risk −(μ + z(level)·σ) with the #37 norminv z-score and the #48
  positive-loss convention; `kelly_fraction(returns)` answers the
  continuous Kelly bet μ/σ² (sample variance; zero variance → NAN).
  Emission: semivariance/kelly join the mean (i8*) → double block,
  downside_deviation/param_var join the bootstrap_se_mean (i8*,
  double) → double block — text and LLVM, with the inference twin and
  the text-leg declares. Verification: `tests/r57-smoke.lume` (3 legs
  byte-identical; Python recomputes 0.000216667 / 0.00912871 /
  0.0245027 / 22.7273 / 0 / 0 / −0.01 / NAN),
  `tests/quant-consistency.lume` grows to 194 rows,
  `tests/quant-refcheck.py` to 176 cases, `tests/quant-fuzz.py` to
  1440 checks (10 series × 144 rows).
- **Trading statistics: `profit_factor` / `win_rate` / `avg_win` /
  `avg_loss` / `max_consecutive_losses`.**
  The backtest-quality layer of the quant surface.
  `profit_factor(returns)` answers gross wins / |gross losses| (a
  no-loss series → NAN; an all-loss series → 0);
  `win_rate(returns)` answers the fraction of strictly positive
  returns (0-returns are not wins); `avg_win` / `avg_loss` answer the
  mean of the strictly positive / strictly negative returns (NAN when
  the side is empty); `max_consecutive_losses(returns)` answers the
  longest run of strictly negative returns (a no-loss series → 0).
  Emission: all five are one-list scalars and join the mean (i8*) →
  double block in both emitters, with the inference twin and the
  text-leg declares. Verification: `tests/r58-smoke.lume` (3 legs
  byte-identical; Python recomputes 2.33333 / 0.571429 / 0.035 /
  −0.02 / 2 and the degenerate 0 / NAN / NAN / NAN / 0),
  `tests/quant-consistency.lume` grows to 204 rows,
  `tests/quant-refcheck.py` to 181 cases, `tests/quant-fuzz.py` to
  1490 checks (10 series × 149 rows).
- **Quant surface spec: `docs/SPEC.md` §6.7 量化与统计.**
  The quant builtins (100+, #29–#58) had no normative documentation —
  only CHANGELOG/TODO entries — while §6 claimed to be the normative
  builtin list. The new section covers all seven families (descriptive
  stats, distribution functions, deterministic RNG/samplers, financial
  paths + Black-Scholes, hypothesis tests, bootstrap, risk & trading
  statistics) with the cross-cutting contracts: every value is float;
  `nan` is a data property (zero sigma / downside / benchmark variance
  / beta / loss side / drawdown / non-positive price / empty side /
  zero Kelly variance), invalid parameters are the only errors
  (interpreter raises, native answers nan); rolling families pad the
  first window−1 slots with nan; the RNG is deterministic PCG32 so the
  same `seed()` reproduces identical streams on all three backends.
  Existing section cross-references were renumbered (§6.7 页面小工具 →
  §6.8, 工具台 → §6.9, HTTP → §6.10, 不可调用 → §6.11) and the stale
  §6.7 reference in §6.0 fixed. A worked example triple-checks
  profit_factor([0.05,-0.02,0.03]) = 0.08/0.02 = 4.
- **Regression harness: Windows python fallback in
  `tests/native_backends.sh`.** The python probe now falls back to the
  standard Windows installer layout under LOCALAPPDATA
  (Programs/Python/Python3*/python.exe) when the bare `python3`/`python`
  probes fail — an App-Execution-Alias stub would otherwise silently
  skip the quant reference leg on Windows; a Linux CI matches nothing
  and stays skipped.
- **Performance attribution — the benchmark-aware evaluation layer:
  `alpha_beta` / `information_ratio` / `calmar_ratio`.** Completes the
  risk/performance surface: #48's Sharpe/Sortino are risk-adjusted but
  benchmark-free; these three answer against a benchmark or a drawdown.
  `alpha_beta(returns, benchmark, rf)` answers `{alpha, beta}` — beta =
  cov(r,b)/var(b) via the joint-Welford twin of covariance, alpha =
  mean_r − rf − β·(mean_b − rf), per-period (matching sharpe_ratio, no
  annualization). A zero-variance benchmark answers NAN in both fields —
  a data property, not an error (the #48 zero-spread rule).
  `information_ratio(returns, benchmark)` answers
  (mean_r − mean_b)/std(r−b) with a sample (n−1, Welford) tracking
  error — NAN when the series are identical (zero tracking error).
  `calmar_ratio(prices)` answers mean of pct_change (per-period
  percent) divided by max_drawdown percent — NAN on a monotonic
  (zero-drawdown) path. Emission: alpha_beta joins the anon-struct
  group (i8* return, scalar widened through lume_bi_float),
  information_ratio joins the covariance (list, list) → double block,
  calmar_ratio joins the mean (list) → double block — text and LLVM,
  with the inference twin in codegen_scan/llvm_cg_scan. Verification:
  `tests/r53-smoke.lume` (3 legs byte-identical; Python recomputes
  alpha 0.0064 / beta 1.2 / IR 0.358057 / Calmar 1.0139 and the three
  NAN data properties), `tests/quant-consistency.lume` grows to 162
  rows, `tests/quant-refcheck.py` to 156 cases, `tests/quant-fuzz.py`
  to 1300 checks (10 series × 130 rows). New end-to-end demo
  `examples/portfolio.lume` runs one full strategy chain on all three
  backends: sim_gbm → pct_change → sim_portfolio → risk metrics →
  rolling evaluation → RSI signals → attribution.
- **Technical indicators — the signal layer: `rsi` / `macd` /
  `bollinger`.** Deterministic (no RNG), built on the #33 rolling /
  #48 risk family. `rsi(prices, window)` is Wilder's RSI: needs
  window+1 prices, so the first window rows answer NAN; after the
  initial simple average, gains/losses smooth with Wilder's alpha
  1/w; avgLoss == 0 answers 100 (no losing periods), an all-flat
  series answers 50. `macd(prices, fast, slow, signal)` answers an
  anonymous struct `{macd, signal, hist}`: the MACD line is
  EMA(fast) − EMA(slow) with alpha 2/(n+1), the signal line is EMA
  over the MACD line, hist = macd − signal — full-length columns,
  no leading NANs. `bollinger(prices, window, k)` answers
  `{mid, upper, lower}`: rolling mean ± k × sample stddev, the same
  window−1 leading NANs as rolling_mean/stddev; zero-spread windows
  collapse the band to mid. Emission: rsi joins the (list, i64) →
  float-list group; macd (i8*, i64, i64, i64) → i8* and bollinger
  (i8*, i64, double) → i8* join the anon-struct group beside linreg,
  on text and LLVM. **Bug fixed on the way**: `get(map, "k", [])`
  — a list default — used to answer the anon struct used for maps,
  so indexing it failed natively (`index read failed`); the list
  flavour now answers a `list<any>` (both emitters), matching the
  interpreter's dynamic read. `tests/r52-smoke.lume` pins preamble
  NAN + last-row values on all three legs (Python recomputes:
  80 / 81.132075 / 0.939072 / 0.652608 / 0.286465 / 103.333333 /
  106.388384 / 100.278283); `tests/quant-consistency.lume` grows to
  154 rows; `tests/quant-refcheck.py` adds rsi/macd/bollinger
  references (152 cases); `tests/quant-fuzz.py` grows to 1260
  checks (10 series × 126 rows). The quant surface now spans the
  full strategy chain: simulation → statistics → risk → portfolio →
  rolling evaluation → signals.
- **Rolling window portfolio evaluation: `rolling_sharpe` / `rolling_sortino`
  / `rolling_var` / `rolling_cvar`.** The backtesting shape called out after
  sim_portfolio: each builtin takes `(returns, window, scalar)` — window
  in [2, len], scalar is rf (Sharpe/Sortino) or level in (0,1)
  (VaR/CVaR) — and answers a fresh float list applying the exact #48
  formula to every window, so the first window−1 slots are NAN (rolling
  preamble) and zero-spread windows answer NAN (a data property, not an
  error; identical to the whole-series metrics). Invalid window /
  non-finite scalar errors on the interpreter and answer an empty list
  natively. Emission shape is a new (list, i64, double) → fresh float
  list group on both backends (window truncates through `lume_bi_ftoi`,
  the scalar widens through `lume_bi_float`); inference joins the float
  list group. `tests/r51-smoke.lume` pins preamble NAN + last-window
  values on all three legs (Python recomputes the last window:
  0.264906 / 0.57735 / 0.005 / 0.02); `tests/quant-consistency.lume`
  grows to 145 rows; `tests/quant-refcheck.py` adds five cases (149
  total) with `rolling_*_ref` window recomputation; `tests/quant-fuzz.py`
  grows to 1230 checks (10 series × 123 rows).
- **Transaction read-your-writes: `sql_tx_query(tx, sql[, params])`.**
  The missing P6 follow-up: `sql_query` opens a fresh read-only
  connection per call, so rows written (but not committed) by
  `sql_tx_exec` on the transaction's private connection are invisible to
  it — `sql_tx_query` prepares the SELECT on the transaction's own
  connection instead, returns the same row-map list shape (200-row cap,
  optional params list), and shares the `sql_query` read whitelist, so a
  write statement is rejected while the transaction stays OPEN exactly
  like `sql_tx_exec`. All three backends: interpreter
  (`native_sql_tx_query` in builtins_sql.c), native runtime
  (`lume_bi_sql_tx_query` in bridge_native.c), and both emitters
  (text/LLVM: two/three `i8*` args → fresh `i8*` row list; registered,
  whitelisted, arity 2–3). `tests/txq-smoke.lume` pins the semantics on
  all three legs (uncommitted read-back with params → visible; rollback
  → 0 rows everywhere; commit → visible to an independent `sql_query`);
  `tests/sqlite.lume` adds six check() cases (read-back, params bind,
  out-of-tx invisibility, write-guard reject, tx stays open, closed
  handle rejects); `tests/native-sql-consistency.lume/.expected` grows
  to 12 rows and passes interp/text/LLVM byte-identical.
- **Portfolio layer: `sim_portfolio(paths, weights)`.** A deterministic
  (no RNG) combination of several equal-length price paths into one
  portfolio-return series: `paths` is a list of strictly-positive finite
  price paths (each a list, length ≥ 2), `weights` one finite number per
  path (the sum is NOT normalised — equal weight means passing
  `[1/n]*n`), and the answer is a fresh float list of
  `r_t = Σᵢ wᵢ·(pᵢ,ₜ/pᵢ,ₜ₋₁ − 1)` for t = 1..len−1 — designed to feed
  directly into the #48 risk metrics and `max_drawdown`. Invalid shapes
  (empty / mismatched lengths / non-positive or non-finite prices /
  non-finite weights) error on the interpreter and answer an empty list
  natively. Nested-list reading on the native side walks
  `LUME_SLOT_OBJ` slots through a new `bi_list_at_list` helper, and the
  emission shape is two `i8*` list arguments returning a fresh `i8*`
  list on both backends (inference joined to the sim_* list group).
  `tests/pf-smoke.lume` pins 6 rows across all three legs;
  `tests/quant-consistency.lume` grows to 137 rows (deterministic, no
  re-seeding); `tests/quant-refcheck.py` adds six cases (144 total) —
  `sim_portfolio_ref` recomputes the weighted returns in Python;
  `tests/quant-fuzz.py` grows to 1190 checks (10 series × 119 rows)
  with two seeded positive price paths per series.
- **Portfolio / risk metrics: `value_at_risk` / `expected_shortfall` /
  `sharpe_ratio` / `sortino_ratio`.** Four deterministic metrics over a
  return series (no RNG — pure functions of the list, so no stream
  bookkeeping): `value_at_risk` answers the negative of the
  level-quantile (pandas linear interpolation, the same percentile rule
  pinned by `lume_bi_percentile`) — a positive loss figure;
  `expected_shortfall` the negative mean of every observation at or below
  that quantile (the tail conditional expectation); `sharpe_ratio` is
  (mean − rf) over the sample stddev (n−1, Welford); `sortino_ratio` is
  (mean − rf) over the downside deviation √(Σ min(0, x−rf)² / n)
  (population n). Zero volatility / zero downside deviation (no
  observation below rf) is a data property, so both ratios answer NAN on
  the interpreter exactly like the native backends instead of aborting
  the run; invalid parameters (level ∉ (0,1), n < 2, non-finite rf) still
  error. The four share the (list, scalar) → double emit shape with
  `bootstrap_se_mean` on both native backends (inference joined to the
  FLOAT group, `fn` dispatch in the shared emit block).
  `tests/va-smoke.lume` pins 6 rows across all three legs;
  `tests/quant-consistency.lume` grows to 131 rows (deterministic, no
  re-seeding); `tests/quant-refcheck.py` adds six cases (138 total) —
  `es_tail` / `sharpe_ratio_ref` / `sortino_ratio_ref` recompute the
  statistics in Python; `tests/quant-fuzz.py` grows to 1140 checks
  (10 series × 114 rows) with finite / NAN agreement on the four new
  rows.
- **Bootstrap / resampling family: `bootstrap_mean_ci` /
  `bootstrap_median_ci` / `bootstrap_stddev_ci` / `bootstrap_se_mean`.**
  The percentile-method bootstrap now sits on the deterministic PCG32
  stream: each replicate resamples the input by drawing exactly n iid
  plain uniform indices `(int64)(u·n)` (u is the top-24 unbiased draw, so
  the index stays in [0, n−1] and every call is a pure function of the
  stream position), evaluates the statistic (mean / median with the even
  count averaged / Welford sample stddev, n−1), sorts the n_iter
  replicate values and answers the α/2 and 1−α/2 quantiles with the
  pandas linear interpolation already pinned by `lume_bi_percentile`
  (`r = p/100·(m−1)`, `v[lo] + frac·(v[lo+1]−v[lo])`); the CIs return a
  fresh two-element float list, `bootstrap_se_mean` returns the sample
  stddev (n−1) of the replicate means (Efron convention) as a double.
  Invalid parameters (n<2, n_iter<1, α∉(0,1), non-finite) answer an
  empty list / NAN. `tests/bs-smoke.lume` pins 7 rows of one continuous
  seed-42 stream across all three legs; `tests/quant-consistency.lume`
  re-seeds 42 before every call so the five new rows (125 total) replay
  from the absolute start of the stream, byte-identical on interp / text
  / LLVM; `tests/quant-refcheck.py` adds five cases (132 total) —
  `pcg_bootstrap_ci` / `pcg_bootstrap_se` replay the same absolute stream
  position-by-position (`idx = int(u·n)`, sorted, linear-interpolated
  quantiles), so agreement is independent of rt.c's qsort and Welford
  loops; `tests/quant-fuzz.py` grows to 1100 checks (10 series × 110
  rows) with positivity / finite assertions on the new rows.
- **`map` type annotations bind correctly on the native backends.** A
  `let m: map = ...` annotation was parsed as a phantom named struct
  ("map" with no definition), so the native emitters bound through the
  named-struct aggregate path and stored the map's length where the
  pointer belonged — `print(m)` answered 2 for a two-key map and
  `get(m, k)` read null. The parser now redirects `map` to
  `type_anon_struct()` (list's existing redirect), and `type_compat`
  accepts any anonymous struct against a bare `map` annotation while
  named structs stay strict.

### Fixed

- **Sanitizer build: the while-shadow scope-mark array leaked on every
  program with a `while` loop.** `wh_saved` (e13e420, while 条件读外层绑定)
  is `xrealloc`'d on the first N_WHILE scan (16 ints, 64 B) and nothing
  owned it afterwards — `cg_free` never released it, so the ASan CI job
  failed `make asan-compile` with `Direct leak of 64 byte(s)` on
  `tests/native-consistency.lume` (which has a while) while
  `examples/native-fact.lume` (no while) stayed clean. Both emitters'
  cleanup now free it (`codegen.c` `cg_free`, `llvm_codegen.c` both error
  and success paths).
- **Native `sql_tx` handles are reclaimed at the serve request boundary
  (P6 close-out, 2026-10-23).** The interpreter's tx handle is an
  `OBJ_SQLTX` with a GC finalizer; the native handle is a plain heap
  struct, so a transaction a handler abandoned (never committed or
  rolled back) pinned its sqlite connection — and the BEGIN lock — for
  the life of the process: a real leak in long-running `server{}`
  deployments. `bridge_native.c` now keeps an open-handle registry
  (`g_open_tx[64]`, register/unregister in `lume_bi_sql_tx_begin` /
  `sql_tx_end`) and `lume_bi_sql_tx_cleanup()` rolls back + closes every
  still-open handle after each request. Regression:
  `tests/native_backends.sh` serve leg (`tests/native-sql-tx-serve.lume`
  — two sequential /open requests both get 200 with a fresh "ok" body;
  without the reclaim the second BEGIN would time out on SQLITE_BUSY).
- **LLVM backend: `(Val){ NULL, NULL, 0 }` initialised the 2-field Val
  with 3 elements** — `-Wexcess-initializers` (13 warnings on the
  clang/mingw build) since the LLVM-side struct shrank. All `llvm_cg_*.inc`
  sites now use `{ NULL, NULL }`; the text backend's 3-field Val is
  unchanged. The LLVM-23 `LLVMAppendBasicBlock` deprecation is also
  resolved (`LLVMAppendBasicBlockInContext` with the CG's context) —
  the mingw/clang build is warning-free.
- **Cast accessors (`int/float/str/bool(m, "k"[, d])`) answer in the cast's
  own type on every backend.** 86cb959's `get()` default fix had routed the
  accessor sugar through `emit_get_call`, whose shape branch refuses a
  default whose type differs from the key's declared type — but for an
  accessor that mismatch is the normal case (`int(acc, "n", 0)` reading the
  string `"42"` is the point of the sugar), and CI went red on
  `examples/lang-basics.lume` for five runs. The desugar moved to its own
  emitter (`emit_acc_call` + `rt.c`'s `lume_map_acc_*` / `lume_slot_acc_*`,
  which carry the interpreter's whole `value_from_map` table), and the
  interpreter now converts a fallback default over the same bridge the
  direct cast builds instead of handing it back verbatim
  (`int(m, "k", true)` used to answer `true`, `int(m, "k", null)` — `null`).
- **`/` on two integers types as float in the checker too** — it always was
  in the interpreter and both emitters. `arith_result` answered INT, so
  `{ ok: a / b }` typed the slot int and `str()` then rendered the slot's
  double bits as an integer (`"21 / 7 = 4613937818241073152"`, 3.0's
  IEEE-754 pattern). Latent behind the accessor compile error above.
- Text backend: double free in `acc_default`'s bool-default widening
  (`coerce()` had already consumed the intermediate value).
- `tests/native-consistency.lume`: +57 pinned lines covering the whole
  accessor table (found string/bool/container, cross-type defaults,
  any-receiver slot path, bool accessor, named-struct boxing).
- **ASan leak in `--compile-text`.** Two emit sites returned the `emit_instrf`
  result through `val_make` (which copies the register name) and never freed
  the original: `cg_index`'s tagged-any subscript (`j["k"]` / `j[i]`) and
  `cg_builtin`'s `json()` lowerer. Each leaked one ~7-byte `%tNNN` name per
  call; LSan reported 28 bytes / 4 allocations when compiling
  `tests/native-consistency.lume`. Both now use `val_take` (transfer
  ownership, no extra copy), matching `rt_call` / the binary-arith loads.
- **`tests/native_backends.sh` ns-chain leg skipped — not failed — without
  libLLVM.** The ns-chain block hardcoded `for leg in text llvm` while every
  other block walks `RAN` (the availability-filtered leg set), so a build
  with no libLLVM still attempted `--compile-llvm` and failed. It now
  iterates `RAN` with the same `text`/`llvm`/`*`-skip `case`, so an
  unavailable llvm leg is skipped like the `propagate` block already did.
- **Named LSan emitter gate + Mac blind spot closed (CI/docs).** The
  `--compile-text` / `--compile-llvm` / `native_backends.sh` LSan checks were
  inlined in `make asan`; they are now a dedicated `make asan-compile` target
  that `make asan` delegates to (single source of truth, no drift). LSan only
  fires on Linux — a Mac local `make asan` runs the emitter paths but its leak
  detection is a silent no-op — so the `test` job now also runs `make
  asan-compile` on Linux as a redundant gate, and `CONTRIBUTING.md` documents
  the rule plus the `scripts/rebuild-linux-build.sh` + Docker `gcc:12` local
  flow for Mac devs.
- **Windows CI: stdout/stderr binary mode for redirected output.** The
  Windows CRT defaults the C runtime's stdout/stderr to text mode, translating
  a written `\n` into `\r\n`. Program output redirected to a file (the pattern
  every `native-text` / `native-consistency` / `ai-verify` / `regex-smoke`
  test uses) therefore differed from the LF-terminated `tests/*.expected`
  files, and `diff` failed every such leg on the `Windows (MSYS2)` job while
  the same binaries passed on macOS/Linux — a hidden, platform-only breakage
  (the job went red before even reaching fuzz/ai-verify). `rt.c` now installs
  a `__attribute__((constructor))` that switches any non-TTY stdout/stderr to
  `_O_BINARY` on `_WIN32` (TTY stays text mode, so interactive display is
  unaffected). This lifts the per-entry `_setmode` calls already in
  `bridge_mcp.c` / `bridge_lsp.c` into the shared runtime, so the interpreter
  and every `--compile-*` native program (both link `rt.o`) are covered from
  one place.
- **AI gate: the gen-sql-tx seed read back inside the transaction.** `sql_query`
  opens its own read-only connection per call, so rows written in an open tx
  are invisible to it until commit; `make ai-produce` judged the seed a verdict
  violation on every platform (reproduced locally: "no such table: t"). The
  seed now commits before the read-back; `make ai-produce` passes 10/10
  verdicts (9 ready, 1 rejected-as-expected). The "read your writes inside a
  transaction" gap is recorded in TODO.md (P6 leftovers).

## [0.10.0] - 2026-10-22

### Added — namespace multi-file modules

- `import` across files now works end to end on all three backends: module
  functions, type declarations and top-level bindings join the build. Every
  referenced alias (entry `as` plus module-side `import`s) is registered per
  module, module member variables resolve to per-module top-level bindings,
  and module function cnames carry the module index so cross-file lambdas
  never collide. Previously `module A import B` only registered B under the
  entry alias — `b.double` failed with `unknown function`.
- Module bodies may contain lambdas and local functions (bare-name calls
  resolve to the module's own `<ns>.<name>` first), and the signature pass
  reads a lambda's real-time return type instead of the AST slot written
  after the loop, so `twice(g(n))` arguments type correctly.
- Pinned by `tests/ns-chain-main.lume` (entry→A→B) and
  `ns-lf.lume`/`ns-lib-lf.lume`; interpreter/text/libLLVM agree, wired into
  `native_backends.sh`.

### Added — server{} and env() on the native backends

- `server {}` compiles through the LLVM backend: route-table emission,
  handler `req.*` member access, `get(req.query_params)`/`int` calls,
  `now()`/`run()`, verb-group route expansion, and a default response when
  no handler matches. Handler parameters are type-checked with the same
  shape on the interpreter and text backends.
- `env()` is three-backend uniform; compiled binaries can read the same
  masked environment the interpreter exposes.

### Added — sql transaction builtins (P6)

- `sql_tx_begin/exec/commit/rollback` on all three backends: a runtime
  transaction object (OBJ_SQLTX with GC mark+release), text/LLVM emitters
  with the TEXT volatile-pointer lifetime fix, and bool parity (TY_BOOL +
  `i1` trunc). The native sqlite runtime links via `-DLUME_HAS_SQLITE=1`;
  a three-backend sql parity leg runs in `native_backends.sh` and CI
  (libsqlite3-dev on Linux, mingw-w64 sqlite3 on Windows).

### Added — statistical distribution builtins

- `normcdf` / `erf` / `tdist_cdf` / `chisq_cdf` / gamma family, with
  `examples/stats.lume` exercising them; a unary-minus literal-element
  inference gap in the signature pass was fixed on the way.

### Added — argv() in compiled binaries

- LLVM-compiled mains take `i32 (i32, ptr)` and initialize through
  `lume_cli_init(argc, argv)`; `argv()` returns trailing arguments as
  `list<string>` with interpreter/text-identical semantics.
  `infer_node_type` gained the argv branch on both `codegen_scan.c` and
  `llvm_cg_scan.inc`, and the 0-argument builtin path needed a special case
  past the table's `argc<1` guard.

### Added — compile-time builtin arity contract

- A `LUME_BUILTIN_SIG` signature table (exact / variadic / min-max) drives
  compile-time call-shape validation: wrong builtin arity is a named error
  at compile time instead of a runtime crash. `type_func` was split into
  `type_func_arity`, and the `str/int/float(map, key)` three-argument
  accessor forms compile three-backend uniform.

### Added — AI self-verification gate (P4)

- `scripts/ai-verify-loop.sh` + `make ai-verify-loop`: must-pass/must-reject
  seed sets are asserted every run, and each violation appends the file +
  stderr counter-example to `out/ai-rejects.log` for LLM retry feedback.
  Wired into `ci.yml` and `windows.yml` (`ai-verify` job);
  `assert_semantic()` converged to a static declaration contract
  (`verify-ai-semantics.sh`). The host-side producer (`ai_verify` exec
  tool) ships in agent-httpd.

### Fixed — for-in over an inline temporary loses the GC root (P9)

- `for x in range(60000)`-style inline-iterable loops crashed under
  allocation pressure: the iterable was `vm_pop`ped before the body ran, so
  the GC only rooted the stack below it, and any body allocation past the
  2 MiB threshold collected the iterable mid-iteration (use-after-free,
  reproduced as 0xC0000005 on a real server.lume workload). The iterable
  now stays on the stack across the whole loop — body stack balance keeps
  the slot valid, and every exit pops it.
- Regression: `tests/for-in-gc.lume` + `make for-in-gc-test`
  (interpreter-only; native backends have no GC) + the CI ASan job re-runs
  the fixture. Containers embedding lume should rebuild to pick this up.

### Fixed — build & portability

- asan/pack/fuzz variant builds drop `-DLUME_HAS_SQLITE=1` for
  `bridge_native.o` like the main build (the flag pulls references into
  rt.c symbols the variants do not link).
- `compile_mods` no longer uses GNU nested functions, so clang builds work.
- Windows/LLVM: the mingw32 triple normalises to windows-gnu/COFF (mingw
  lld rejects ELF), and the LLVM sql emitters no longer free LLVMValueRef
  operands (heap corruption).
- `LUME_CORE_VERSION` bumped `0.7.0` → `0.10.0` (single source for
  `lume --version`; the macro had been stale across the 0.8/0.9 releases).

### Changed — three-backend consistency sweep

- String family (upper/lower/capitalize/trim/contains/split/join/replace/
  substr), `exp`/`log`/`ln`, `bool()`, and int/float casts ported to the
  native backends; `any` dual-track `get`/`index`/`print`/`==` aligned —
  with a default value a literal-struct get resolves to the typed getter,
  without one it takes the boxed-any dynamic read.
- `make test` / `make asan` green (183 tests, 0 failed) with expected files
  regenerated from the interpreter.

### Fixed — sql guardrail: CTE bodies are read-only; top-level RETURNING writes work

- The write-CTE whitelist (0.9.4) opened a "RETURNING DML" head inside WITH
  subqueries on the assumption that SQLite 3.35 had added data-modifying
  CTEs. It had not — 3.35 added RETURNING on *top-level* DML only. Verified
  against the system library (3.51.0): even the documented
  PostgreSQL-style shape `WITH u AS (UPDATE … RETURNING …) SELECT …` fails
  at prepare with `near "UPDATE": syntax error`, on every release. The
  guard now rejects any write verb inside a CTE body outright ("write
  keyword in read-only WITH subquery"), so the impossible shape gets a
  named rejection instead of an engine syntax error at prepare time.
- `sql_write` / `sql_tx_exec` stepped the statement once and required
  `SQLITE_DONE`, so a top-level `UPDATE … RETURNING` / `INSERT …
  RETURNING` (valid since 3.35) failed with sqlite3's "not an error".
  Both runtimes now drain the RETURNING rows before the DONE check; the
  return value stays the affected-row count.
- `tests/sqlite.lume`: the three cases that encoded the impossible
  DML-in-CTE shape (`with update-returning atomic` and its two visibility
  checks — previously misattributed to a host sqlite < 3.35) are rewritten
  to the real thing: top-level `UPDATE … RETURNING` and
  `INSERT … SELECT … RETURNING` single-statement atomic writes, plus a
  negative case pinning the new CTE-body rejection.

### Added — sort() on the native backends

- `sort(l)` is now three-backend uniform: `--compile-text` / `--compile-llvm`
  emit a call to the rt helper `lume_list_sort` (src/rt.c), which mirrors the
  interpreter's `native_sort` by scanning the element slots — all int (exact
  i64 compare), all float (double), or all string (`strcmp` byte order);
  empty and single-element lists return unchanged. Mixed or bool/container
  elements fail at run time with the interpreter's exact error wordings.
- On the native backends the argument must be a statically typed `list`; an
  `any` value (e.g. a `json()` result) needs a `get()`/annotation step first,
  like the `m["k"]` scalar-read boundary. `sort(42)` is a compile-time error.
- `tests/native-consistency.lume` gained a sort probe segment (int, float,
  string, big-int exact, empty, in-place + return, index after sort, `str()`);
  `tests/native_backends.sh` is now line-ending agnostic (CRLF-normalized
  diffs), so the three-way suite runs green on Windows builds too.

### Fixed — native HOF element reads follow the list's real element type

- A `let d = map(...)` binding could be typed `list(any)` when the signature
  pass collected it before the lambda's return was pinned, and every later
  reduce/map/filter element read degraded that to INT — a double list was then
  read by its i64 slots, surfacing as garbage on the native backends
  (`examples/stats.lume` printed `stddev = 2.1474e+09` instead of `2.08713`;
  the interpreter was correct). The signature pass now walks a HOF
  initializer before typing the binding, and a placeholder pinned from an
  any/empty list is upgraded once the real element type resolves.
- A closure consumed by lists of two different element types is now a
  compile-time "one closure shape per lambda" error instead of silently
  reading one of them wrong.

### Added — write-CTE whitelist for sql_write (P6 gray zone)

- `sql_write` now accepts a single `WITH` prefix: `WITH [RECURSIVE] name
  [(cols)] AS (…) [, …]` followed by one whitelisted write statement.
  Subqueries must be SELECT/VALUES (a nested WITH is allowed) and are
  checked read-only at any depth; DML inside a CTE (SQLite 3.35+
  data-modifying CTE) requires a top-level RETURNING, and an UPDATE/DELETE
  inside a WITH must carry a top-level WHERE before that RETURNING — a
  WHERE inside a nested expression never exempts it. The trailing statement
  still passes the exact single-statement whitelist (INSERT/UPDATE/DELETE/
  CREATE TABLE), so the whole CTE write stays one atomic statement with no
  transaction API changes; `;` multi-statement and `WITH`-prefixed
  CREATE/ALTER are rejected.
- `tests/sqlite.lume` gained a write-CTE regression segment (SELECT/VALUES/
  multi-CTE accepts, WHERE-in-CTE does not exempt a WHERE-less body,
  DML-in-CTE RETURNING/WHERE rules, dangerous words, no-trailing-statement
  and multi-statement rejects, atomic UPDATE…RETURNING…INSERT).

## [0.9.3] - 2026-10-19

### Added — lexer scientific notation support

- `lexer.c` now supports scientific notation (`e`/`E` exponent) in numeric
  literals, matching the usual `1e5`, `2.3E-4` style numeric constants.
- Added `tests/sci.lume` (11 assertions) and `tests/sci-bad/incomplete-exp.lume`,
  wired as the `sci-test` Makefile target.

## [0.9.2] - 2026-10-19

### Fixed — CI test-infrastructure stability (no library/runtime change)

- The `route-cap` integration test bound port `18893`, which the GitHub
  macOS runner also occupies — so the server failed to listen and the probe
  failed intermittently. Moved the test server to the cold high port `39184`
  (Makefile target + `tests/route-cap-srv.lume`), and added a 30s readiness
  wait with up to 5 curl retries (1s apart) so transient bind/listen races no
  longer read as a product regression. These are test-harness-only changes;
  the committed `lume-core` binary is byte-identical to `v0.9.1`.

## [0.9.1] - 2026-10-19

### Fixed — two hygiene bugs caught by CI (absent from every prior tag)

- `typecheck.c` leaked the Pass-C parameter scratch (40 bytes per module
  that declares functions): since P2 Stage 1 `type_func()` copies the
  caller's `params`, the `calloc`'d scratch had no owner and was never
  freed — caught by LeakSanitizer on the CI seed replay (`make fuzz-ci`,
  live since `e6896b9`). Now `arena_alloc` + `memset`, abandoned, matching
  the existing `N_FUNC_LIT` path.
- `lexer.c` `lex_istr`'s `EXPR_STR` branch skipped a backslash escape with
  an unguarded `p += 2`; a trailing backslash as the last source byte
  walked `p` past the NUL terminator and read one byte past the allocation
  (ASan heap-buffer-overflow, originally surfaced by the v0.8.0 fuzz
  campaign and minimized to `s!"{"a\`). Guard added (mirroring
  `lex_string`); regression fixture
  `tests/interp2-bad/istr-esc-at-eof.lume` added.

## [0.9.0] - 2026-10-19

### Added — bump-arena allocator for the AST (P2)

- One bump arena per compilation unit. `nalloc` and every parser-owned
  string route into it; the free-path patches (`ecd7afc` / `7e5d2f8`)
  and the orphan journal are deleted — journaling existed solely to
  reclaim mid-parse garbage, which an arena reclaims wholesale at reset.
- The tree death points are unchanged in count: the five former
  `node_free` call sites (compile/run CLI, `--dump`, fuzz cycle per
  input, loader module destroy, LSP per document version) become arena
  resets. The loader's per-request AST read stays reset-free; teardown
  is module-set granularity (watch reload / full unload).
- `type_func` copies its `params` into the arena so the Type graph keeps
  its own teardown regime (`type_release_all` unchanged — out of scope
  for v1, per `docs/ARENA.md`, which records the design and the hazard
  enumeration).
- Gates: `make test`; the ASan suite at 182 tests with zero leaks; the
  native-backend three-leg suite (interp / text IR / libLLVM); fuzz seed
  replay (94 seeds) under the standalone fuzz driver. The P2 Done-when
  audit is closed: the free-path patches were deleted without the suite
  noticing.

### Changed — codegen Asg / arm-scope strings move into the arena

- The `name` / `slot` strings bound per assignment record and switch-arm
  scope are now allocated from the arena (`arena_strdup`). The four
  hand-copied variants (`codegen.c` / `llvm_codegen.c` / `codegen_scan.c`
  / `llvm_cg_stmt.inc`) changed in one commit to preserve text/llvm
  case parity.
- `asg_truncate` / `arm_scope_truncate` degenerate to counter resets.
  The LTys tables (globals / sigs / structs) keep the malloc regime, as
  do the emitter temporaries (`free(r.v)`).

### Verified — Windows CI and Linux llvm legs (P3 / P4)

- P3 closed: the native-backend three-leg suite (interp / text IR /
  libLLVM) is green on Windows CI (run 39216687894).
- P4: `tests/llvm-json` verified on a real Linux machine (OrbStack
  Docker, clang 18), including the gotcha that the tree copied into the
  container must exclude host build artifacts (`bin` / `build` /
  `build-asan` / `out`) or the stale Mach-O mtimes shadow a rebuild.

## [0.8.0] - 2026-10-19

### Added — `sha256()` / `hmac_sha256()` message-digest builtins

- Two general-purpose digest builtins on the interpreter path:
  `sha256(s)` returns the SHA-256 of a string as 64 lowercase hex chars;
  `hmac_sha256(key, msg)` returns HMAC-SHA256 the same way. Strings are
  hashed by explicit length, so embedded NUL bytes are safe.
- Motivation: payment integration (request signing, callback verification)
  needed a message digest; the tree previously had only `crypt_sha512`
  (one-way password hashing via system `crypt(3)`), which cannot sign.
- The SHA-256 implementation is vendored under `src/compat/sha256/`
  (public domain, no external dependency — the tree stays OpenSSL-free
  for this, cf. `src/compat/regex`). HMAC is the standard RFC 2104
  construction over it (64-byte block; keys longer than the block are
  pre-hashed).
- Same scope as `crypt_sha512` / `sql_*` / `http_*`: interpreter-path
  builtins. The compiled native backends (text IR / libLLVM) do not lower
  these calls — `--compile` reports "call to unknown function", exactly as
  it already does for `crypt_sha512`. Server/DSL scripts run interpreted,
  so this does not affect them.
- `tests/test-crypto.lume` (wired as `make crypto-test`, included in
  `make check` and `make test`) covers FIPS 180-4 / RFC 4231 known
  vectors, the multi-block streaming path, the long-key (>64B) HMAC
  branch, empty key/message edge cases, output shape, and four rejection
  cases (non-string args, wrong arity).

### Added — `base64_encode()` / `base64_decode()` builtins

- RFC 4648 base64 on the interpreter path: `base64_encode(s)` and
  `base64_decode(s)`. Binary-safe in both directions — embedded NUL and
  non-UTF-8 bytes survive roundtrips; encode pads with `=` to a multiple
  of 4.
- `base64_decode` validates strictly: length must be a multiple of 4,
  characters outside the alphabet are rejected, and padding is only
  accepted at the end (at most two `=`, never mid-string); failures raise
  a catchable VM error (usable under `try()`).
- Motivation: PayPal integration needs HTTP Basic credentials
  (`base64(client_id:client_secret)`). Same interpreter-path scope as
  `sha256` / `hmac_sha256` — the compiled native backends do not lower
  these calls.
- Covered by `tests/test-crypto.lume` (RFC 4648 known vectors, NUL-byte
  and multibyte roundtrips, three rejection cases).

### Added — `sql_write` accepts additive `ALTER TABLE ... ADD COLUMN`

- `sql_write`'s guardrail allowed INSERT / UPDATE (WHERE) / DELETE (WHERE)
  and CREATE TABLE only. Apps that evolve their schema against an existing
  database had no way to add a column: `ALTER TABLE` was rejected
  wholesale, so a "regenerate against an old database" flow died on
  `no such column`.
- The one ALTER form now allowed is strictly shaped:
  `ALTER TABLE <ident> ADD [COLUMN] <ident> <typedef>` — bare or
  double-quoted identifiers, and a typedef restricted to identifiers,
  numbers, spaces, parens and commas (TEXT / INTEGER / REAL /
  VARCHAR(120) / DECIMAL(10,2)). Every other ALTER (DROP/RENAME COLUMN,
  ALTER COLUMN, table constraints) is still rejected, as are string
  literals in the typedef and multi-statement tricks. SQLite
  independently refuses the shapes that would be unsafe here (ADD COLUMN
  takes no PRIMARY KEY/UNIQUE and no CURRENT_TIMESTAMP default).
- Read-side probing for such migrations rides the existing SELECT-only
  channel: `SELECT name FROM pragma_table_info('<tbl>')` (table-valued
  pragma function) returns the live column list over a read-only
  connection. `PRAGMA table_info(...)` as a statement stays rejected.
- `tests/sqlite.lume` covers the new path (probe, add, old rows read
  NULL, writes to the new column, table still usable afterwards) plus
  five rejection cases.

### Fixed — Windows build no longer needs the libgnurx package

- The MinGW/Windows build linked `-lregex` for the POSIX regex builtins
  (str_match/regex), provided by the MSYS2 package
  `mingw-w64-ucrt-x86_64-libgnurx`. That package is no longer resolvable
  from the MSYS2 repositories (the Windows CI started failing with
  "target not found"), and its LGPL license would not be compatible with
  vendoring into this MIT project.
- The build now vendors a self-contained POSIX regex implementation —
  musl libc's (itself trimmed TRE, BSD-style licensed) — under
  `src/compat/regex/` and compiles it into the binary on Windows. The
  include path makes `<regex.h>` resolve to the vendored header, so no
  external package and no link flag are needed. Three portability edits
  were made to the vendored code, each annotated in place: a
  self-contained `regex.h` (musl's includes `bits/alltypes.h`), a `hidden`
  visibility shim (musl internal macro), and `ALIGN()` casting through
  `uintptr_t` instead of `long` (32-bit `long` on Windows/LLP64 would
  misalign allocations).
- Verified two ways: the vendored implementation matches the system regex
  behavior on a 19-case probe (patterns, capture groups, error codes), and
  a full mingw-w64 cross-build produces a PE binary with
  regcomp/regexec/regfree/regerror defined inside it and no `-lregex` in
  the link line. The Windows CI workflow drops the libgnurx install step.

### Fixed — LeakSanitizer clean under `make asan` (native backends)

- Scope exits in both native emitters reset a locals table by shrinking its
  count only, which stranded the discarded entries' `xstrdup`'d strings
  (match-arm binds, if-let binds, let-expression bindings). The emitters now
  truncate through `asg_truncate` (text: frees name + slot; llvm: frees name,
  the slot being an LLVM-owned `LLVMValueRef`), mirroring `asgs_free`.
- The scan-phase match inference had the same shape of bug: its arm-bind scope
  was reset between arms by count, and the end-of-match `arm_scope_clear` only
  saw the already-truncated table — so every match binding's name leaked.
  It now truncates through `arm_scope_truncate` (both backends).
- `emit_struct_to_map` leaked the throwaway result of each map-put runtime
  call; it is now freed (the map is mutated in place).
- Verified in a Linux container (LLVM 18, matching CI) with
  `make asan`: every leg — examples `--check`, lang-basics, native-fact both
  backends, `native_backends.sh` (interp/text/llvm), smoke — reports zero
  leaked bytes. Follows `ecd7afc`, which fixed the same class of leak on the
  interpreter path (let-expression nodes, local-function synthetic names).

### Fixed — SQLite connections arm a busy timeout (concurrent writers)

- `sql_query` / `sql_write` open a fresh connection per call, and sqlite3's
  default busy timeout is 0 — under prefork workers (`WORKERS > 1`) or any
  second process touching the same file, a write arriving while another
  connection held the write lock failed instantly with
  `database is locked`. Empirically: 8 concurrent processes × 60 guarded
  `UPDATE`s lost 7 of 8 runners and 84% of the writes.
- Both open paths (read-only and read-write) now arm
  `sqlite3_busy_timeout(5000)`: contention becomes a bounded wait instead
  of a spurious failure. Single statements remain atomic either way — the
  timeout changes failure semantics, not isolation.
- Override with `LUME_SQLITE_BUSY_TIMEOUT_MS` (clamped to [0, 60000];
  `0` restores stock fail-fast; unparseable falls back to the default).
  With the timeout armed, the same 8×60 probe lands every write
  (0 failures, no lost updates).
- Does not change the statement guardrails: still single-statement only
  (`BEGIN`/`COMMIT` remain rejected), still parameter-bound values, same
  read/write DDL policy.

## [0.7.0] - 2026-10-14

### Added — let expressions: `let x = e1 in e2` (SPEC §4.15)

- `let` now has an expression form (Lean's let-in): `let x = e1 in e2` evaluates
  `e1`, binds `x` to its value, and evaluates `e2` — whose value is the whole
  expression's. The binding is visible only inside `e2`: it disappears after,
  it shadows an outer same-name binding for the body only (safe even on the
  same source line), and it nests. The body is a full expression and extends
  as far right as possible; `in` is required in expression position (a plain
  statement `let` still ends with `;`, and `let x = e1 in e2;` at statement
  position folds into an expression statement).
- Optional annotation: `let x: T = e1 in e2` constrains `e1` (checked at
  compile time) and types the binding; the expression's own type is the body's.
- Scoping is one mechanism per backend, all agreeing: the checker uses a child
  scope; both native emitters register the binding's slot at emit time and
  truncate the locals table when the body ends (the same mechanism match-arm
  binds use, which also keeps same-name nested let-expressions from aliasing
  one slot); the interpreter runs the body in a child env. The checker stamps
  the body's computed type onto the node so scan-time inference reads the
  stamp instead of descending into the body — where the binding's name would
  resolve against the outer scope and could disagree with what the emitter
  stores.
- `tests/letexpr.lume` (12 assertions, all three backends) +
  `tests/letexpr-bad/` (out-of-scope use, annotation mismatch, missing `in`)
  wired as `make letexpr-test`; a probe section was added to
  `tests/native-consistency.lume` (baseline now 408 lines).

### Added — local functions: `func` inside a function body (SPEC §4.14)

- A `func` declared inside a function body is a **local function**: it compiles
  like any module function (no capture — its body sees only its own parameters)
  but resolves nowhere except inside the function that declares it. Hoisting
  semantics: the local is visible throughout its enclosing function, including
  before its declaration (forward calls and recursion work in all three
  backends), and it shadows a same-named top-level function for the whole
  enclosing body while leaving top-level callers untouched.
- The mechanism is one rewrite run before the checker and re-run as a guard
  before each native emitter: every nested declaration gets a synthetic
  module-level name, and every call inside the enclosing function that spells
  the local's source name is rewritten to it (`lume_resolve_localfns`). Scope
  is therefore decided by one shared rewrite rather than four separate symbol
  tables — a call outside the enclosing function still spells the source name,
  which resolves to nothing, identically in the interpreter, the text backend
  and libLLVM.
- Two locals in one enclosing function may not share a name — diagnosed with a
  dedicated message, since the blanket rename would otherwise route both call
  sets to whichever synthetic name was assigned last. Same-named locals in
  different functions are independent.
- The interpreter pre-binds a frame's locals before the body runs (mirroring
  the native signature tables), which is what makes forward references agree.
- `tests/localfn.lume` (12 assertions, all three backends) +
  `tests/localfn-bad/` (duplicate name, out-of-scope call) wired as
  `make localfn-test`; a probe section was added to
  `tests/native-consistency.lume` (baseline now 398 lines).

### Added — `range()` on the native backends

- The interpreter always had `range(stop)` / `range(start, stop)` /
  `range(start, stop, step)`; both native emitters rejected iterating it
  ("can only iterate a list or a map") because the call had no static type.
  Both now lower it onto a new rt helper `lume_range(double, double, double)`
  that runs the same double arithmetic the interpreter's `native_range` does —
  whole values become INT slots, so `print`, `for-in`, `len`, indexing, `str`
  and `stringify` agree compiled or interpreted. `step == 0` reports the
  interpreter's run-time error.
- Element type is static: all-int arguments infer `int[]`, one float argument
  makes the whole range `float[]` (the interpreter's whole-value rule keeps
  every element readable through either accessor; `lume_list_at_f` now widens
  an INT slot instead of reinterpreting its bits). An argument without a
  static numeric type keeps the usual cannot-infer diagnostics.
- `len(x)` now infers `int` in both emitters' static type read (it previously
  had no branch, so `range(len(xs))` inside a `for-in` could not type).

### Added — tuples `(a, b, ...)` (SPEC §4.13)

- A tuple is an anonymous struct with positional fields `_0`, `_1`, … — zero new
  runtime representation. Three pieces of sugar, all folded at parse or lookup
  time: the literal `(a, b)` builds an `N_MAP_LIT` with auto-numbered keys
  (`(a)` without a comma stays a grouped expression; `(a,)` is a 1-tuple),
  `p.0` reads field `_0` (a member read like any other, so `._N` works too),
  and `let (x, y) = e` is a renaming `let { _0: x, _1: y } = e` reusing the
  §4.12 destructuring machinery (`fields[i]` vs `names[i]`, which also lands
  the `{ field: name }` rename form for plain records).
- **Context-only naming, everywhere** (fixes a latent cross-feature bug): a
  map/struct literal is a named struct *iff* its context says so — a `let`
  annotation, a return type, a parameter, a struct field, or (new) the other
  operand of `==` / `!=`. The old field-name shape scan in the two native
  emitters' `resolve_struct_lit` answered differently from `infer_node_type`
  inside one backend — under `type T2 = { _0: int, _1: int }`, the un-annotated
  `let rec = { u: 8, v: 9 }` stored a `%Rec` aggregate into the `i8*` slot the
  inference had allocated and the next `rec.u` handed the field value to
  `lume_map_get_i` as a pointer (SIGSEGV in both backends, pre-existing); the
  same disagreement also mis-built nested tuples. The scan is gone; call sites
  and the libLLVM `return` now pin `expect` from the parameter / return type,
  exactly where the checker threads it.
- Known lexical edge (documented, not a bug): a chained `p.1.0` fuses into the
  float literal `1.0`; nested positional access uses the underscore form
  `p._1._0`.
- Regression: `tests/tuple.lume` (15 assertions, interpreter + both native
  backends 15/15), `tests/tuple-bad/` (4 compile-time rejects with pinned
  diagnostics), and a tuple probe block in `tests/native-consistency.lume`
  (baseline 356 → 374 lines; interpreter / text / libLLVM all agree).

### Added — record destructuring `let { a, b } = e;`

- Binds every name in the pattern to the like-named field of `e` in the current
  scope, evaluating `e` exactly once — the emitter's spelling of
  `let a = e.a; let b = e.b;` with one `e` (SPEC §4.12). The MVP pattern is a
  plain comma-separated name list; the rename form `let { field: name, ... } = e`
  landed with the tuple work (§4.13), which needed exactly that machinery.
  The rules
  mirror `m.x` exactly: a shaped map (literal or named struct) must declare every
  pattern name, a dynamic `any` map is accepted at type-check but refused by both
  native emitters ("no known shape"), and an enum init is steered to `if let` /
  `match`.
- Named-struct field binding arrives as an *address* (`agg = 0`); the store now
  loads it into the value first. This fixes a latent cross-feature bug where
  `let v = o.inner` (and any struct field bound into a local) read garbage from a
  store of the un-loaded address in both native backends — ordinary `let` of a
  struct field benefits too.
- Regression: `tests/letpat.lume` (12 assertions, interpreter + both native
  backends 12/12), `tests/letpat-bad/` (7 compile-time rejects with pinned
  diagnostics), and a destructuring probe block in `tests/native-consistency.lume`
  (interpreter / text / libLLVM all agree).

### Added — trailing closures `f(args) { |x| body }`

- A closure written after a call's argument list is sugar for passing it as one
  more argument (Rust / Swift / Kotlin's trailing closure). `parse_postfix`
  folds it into an ordinary `N_FUNC_LIT` argument, so the checker and both
  emitters never learn the syntax exists — one grammar, three consumers.
- The body is a statement sequence whose final expression (the one with no
  trailing `;`) is the closure's value, Rust-style; a trailing `;` discards it
  (the closure returns null). `let` / `if` / `for` / `while` statements are all
  allowed in the body. Parameters are bare names with optional `: type`
  annotations, exactly as capable as the arrow form; the zero-parameter form is
  `{ || body }` (the lexer fuses the two pipes into one `TOK_OR` token).
- Recognition is a two-token lookahead: `{` must be followed by `|` (or `||`).
  A map literal's first token is a key, a structure update starts with the base
  name, and no statement or match arm starts with `|` — so the condition braces
  of `if (f()) { ... }`, `while (f()) { ... }` and the scrutinee brace of
  `match (f()) { ... }` can never be swallowed. A `{` not followed by `|` is not
  a trailing closure (pinned by a negative test).
- Covered by `tests/trailing-closure.lume` (16 checks: expression bodies,
  multi-statement bodies, discarded values, zero-parameter, nesting, return
  position, statement bodies, annotated parameters + capture, for-in position,
  and the brace-intactness regressions), `tests/trailing-closure-bad/` (5
  rejection cases wired into `trailing-closure-test`), and a probe block in
  `tests/native-consistency.lume` (`.expected` 337 → 346). SPEC §4.11 documents
  the semantics.

### Fixed — a void call result used as a value emitted the type name as the value

- Both native emitters carried the result of a call to a function with no
  return type as the literal token `void`. Used as a value (e.g. pushed into a
  list), the text emitter produced `i8* void` — not IR, and clang rejected the
  module with "expected value token"; the libLLVM emitter refused at the
  consumer ("push() needs a list and a scalar"). The interpreter's answer is
  `null`, and both emitters now build a null `i8*` (`TY_NULL`), so
  `push(out, f(x))` with a value-less closure prints `[null,null,null]` on all
  three backends. Found by the trailing-closure probe, reachable with the arrow
  form too.

### Fixed — `get(m, k)` read every value through the int getter (native)

- The two-argument form of `get()` dispatched on the *default's* type, and with
  no default it always used `lume_map_get_i`. A string value then read back as
  `0` (`print(get(m, "name"))` printed `0`, the interpreter printed `lume`), and
  a default of a different type than the key's value was silently mis-read.
- Both emitters now dispatch on the key's **static shape** — the key set a map
  literal carries, or a declared struct's fields — so the value at a key the
  shape declares reads through the getter its type needs (`_s` / `_f` / `_i` /
  `_obj`). `infer_node_type`'s `N_MAP_LIT` keeps that shape (both copies), and
  `let x = get(m, "name")` infers without an annotation. A default whose type
  conflicts with the key's declared type is a compile error (it could only ever
  fire for an absent key, and one static call cannot serve both).
- The libLLVM emitter also passed **two** operands to the three-operand runtime
  getters, so an absent key read whatever sat in the default's register/stack
  slot — `str(get(m, "missing"))` printed garbage such as `73896`. The call now
  always passes three operands, the third being the read flavour's zero.
- An absent key with no default still reads as the flavour's zero in the native
  backends (the interpreter says `null`); use `get(m, k, null)` for the null
  semantics, which all three backends share.
- `tests/native-consistency.lume` covers the matrix (string/int/float/bool,
  annotated and bare `let`, typed defaults, absent key, null default, inline
  literal); `tests/map-get-default-bad.lume` pins the conflict rejection, wired
  into `map-index-test`.

### Added — `if` as an expression (`if (cond) expr else expr`)

- The Lean if-then-else in expression position. `parse_primary` folds it onto the
  very same `N_TERNARY` the `? :` operator builds, so every §4.9 rule applies
  unchanged — only the taken branch is evaluated, branch types unify under the
  ternary rules (same type → that type; int/float mix → float; anything else is a
  type error), and else-if chains fold right. `let`, direct arguments, arithmetic
  operands and ternary mixing all work, and all three backends agree because they
  share `cg_ternary`.
- `else` is **required**: without it the false branch has no value, exactly as a
  bare `c ? a` is not a ternary. Missing `else` is a compile error
  (`an if-expression needs an else branch`), pinned in `tests/ternary-bad/`.
- **No braces** in the expression form: `{` already means a map literal /
  structure update in expression position, so `if (c) { 1 } else { 2 }` would be
  ambiguous. The statement form `if (cond) { ... }` keeps its braces and still
  allows a bare `if`.
- Covered by `tests/ternary.lume` (10 new checks), `tests/ternary-bad/` (2
  rejection cases wired into `ternary-test`), and the if-expression block in
  `tests/native-consistency.lume` (`.expected` 318 → 328). SPEC §4.10 documents
  the semantics.

### Added — ternary conditional `cond ? then : else` (SPEC §4.9)

- Right-associative, sitting between `or` and assignment; only the taken branch
  evaluates (lazy in the interpreter, three-block alloca+br+load in both native
  emitters). Branch types unify under the ternary rules: same type → that type,
  int/float mix widens to float, anything else is a type error.
- Coexists with the result-propagation suffix via an adjacency-first rule:
  a tight `f()?` is always propagate; a spaced `?` defers to a paired-colon
  lookahead scan, so `divide(8, 2)? > 3 ? "big" : "small"` stays legal.
- `tests/ternary.lume` (16 checks: precedence, right-assoc, int/float widening,
  map-value colons, call conditions, propagate interplay, multiline, lazy
  branch) wired as `ternary-test`; native-consistency probes with all three
  legs agreeing.

### Fixed — `TOKEN_NAMES` was missing four entries, shifting every diagnostic

- `src/token.c`'s `TOKEN_NAMES[]` predated the `TOK_ISTR`, `TOK_ENUM`, `TOK_MATCH`
  and `TOK_PIPE` tokens, so every token after `TOK_STRING` reported the *next*
  token's name: `if` printed as `else`, `while` as `for`, `(` as `}`, `;` as `?`,
  and so on. Every "unexpected token" / "expected X, got Y" diagnostic was
  misleading. The four names are restored and the table is 1:1 with `TokenType`
  again.

### Fixed — bare `list` type annotation (`let x: list = ...`)

- The type-annotation parser used to route the bare `list` keyword through the
  `TOK_IDENT` branch and build `type_struct("list")` — a *named struct* with no
  definition. The native emitters then read `llvm_type_of` / `ty_of` off the
  annotation and saw "no codegen type" for `let x: list = null`,
  `let x: list = [...]` and friends, while the interpreter (which uses the
  checker-resolved type) tolerated it. `parse_type` now recognizes `list` and
  builds `type_list(any_type())` — the same `TY_LIST` representation list
  literals already carry — so all three backends agree byte-for-byte. (`map`
  stays a struct reference: a map is an anonymous struct at runtime and there
  is no singleton `TY_MAP` to annotate.) Pinned by the `: list` block in
  `tests/native-consistency.lume` (`.expected` 295 → 299). Also added the
  `any_type` declaration to `parser_internal.h` (it lived only as a
  backend-local forward declaration before).

### Fixed — for-in over a list holding nulls (`list<any>`)

- A list literal whose elements include `null` (`[null, 2, null]`) decays to
  `list<any>`; the for-in loop variable then carries a boxed `LumeSlot*`
  (`i8*`). Both native emitters used to reject this — `llvm_type_of` /
  `ty_of` had no `TY_ANY` case (returned NULL → "no codegen type"),
  `list_at_fn(any)` returned NULL (→ "cannot be iterated"), and `cg_print`
  fell through to "print() cannot print this value". The element is now
  spelled as `i8*` in both emitters (`case TY_ANY` in `llvm_type_of` and
  `ty_of`), `cg_for_in` selects the new `lume_list_at_slot` accessor when the
  element type is `any`, `cg_print` dispatches `TY_ANY` to the new
  `lume_print_slot` runtime helper (which reuses `slot_emit` for tag-based
  rendering), and both `declare` blocks name the new runtime functions. Two
  runtime helpers added to `rt.c`: `lume_list_at_slot` (returns a pointer to
  the boxed slot so any tag survives the iteration) and `lume_print_slot`
  (renders it via `slot_emit` + newline). Pinned by the for-in-over-nulls
  block in `tests/native-consistency.lume` (`.expected` 299 → 307).

### Fixed — map field dot access (`m.x`)

- A runtime map (anonymous struct) answering `.x` used to be refused by both
  native emitters with "field access on a non-struct value", while the
  interpreter read it with a plain `map_get`. The type checker already
  requires `x` to be a *declared* key (typecheck_expr.c rejects unknown keys
  at compile time), so the value is always present at run time. `cg_member`
  now lowers `m.x` onto the same `lume_map_get_*` family the `?` unwrap and
  the index read use, dispatched by the field's value type (`map_get_fn`),
  with a zero of the right type as the default. `member_field_type` was
  taught the map case too, so `let v = m.x` infers the value type. A bool
  value travels out of `lume_map_get_i` as an `i64` (0/1) and is narrowed to
  the backend's `i1` bool representation. Pinned by the map-field block in
  `tests/native-consistency.lume` (`.expected` 307 → 313). `m["k"]` indexing
  remains a separate, intentional boundary (native returns an opaque value).

### Fixed — null values inside containers in the native backends

- A map or list literal with a `null` value (`{ "b": null }`, `[1, null]`),
  plus `put`/`push` with a null, `{ base with k: null }` and a null default
  in `get(m, k, null)`, used to be refused at compile time by both native
  emitters while the interpreter accepted them. A null now rides the existing
  obj slot with a null payload: the value-dispatch tables route `TY_NULL` to
  `lume_*_push_obj` / `lume_map_put_obj` / `lume_map_get_obj`, and the
  runtime's obj paths already rendered a null payload as the bare word
  `null` — so print/str/stringify/eq/get are three-backend consistent.
  `lume_map_print` / `lume_list_print` on a null pointer now print `null`
  (not `{}` / `[]`, which remain what a live empty container prints).
- `str(null)` / `stringify(null)` work natively too (the serializer's null
  entry point). The bare `let x: list = null` refusal is fixed separately
  (see the `: list` annotation entry above); the one remaining native-only
  refusal is for-in over a list holding nulls (the element decays to
  `list<any>`, same refusal class as a heterogeneous list). Pinned by the null
  probe block in `tests/native-consistency.lume` (`.expected` 267 → 282) and
  ten interpreter assertions in `tests/interp2.lume` (54 → 64).

### Fixed — named-struct print() / str() / stringify() in the native backends

- A named struct (`type P = { ... }`; a bare GEP aggregate with no runtime
  header) used to be refused at compile time by both native emitters for
  `print()` / `str()` / `stringify()`, while the interpreter serialized it as
  JSON. The emitter now builds a `LumeMap` from the struct's declared fields
  — the `Type` already carries their names and types, so no runtime
  reflection is needed — and serializes that map through the existing writer.
  `print()` routes to `lume_map_print`; `str()` / `stringify()` route to
  `lume_rt_to_json_obj`. Each field is read by GEP+load and stored with the
  same `lume_map_put_*` helpers a map literal uses; a nested named struct is
  converted recursively. Output matches the interpreter byte-for-byte
  (`native-consistency.lume` and `interp2.lume` pin it).
- Known sibling gap, **out of scope here**: constructing a struct literal
  whose *field* is itself a named struct is still refused by the native
  emitters (`cg_struct_lit` cannot yet build a struct value holding a nested
  struct). Once that lands, the serializer above already handles it. The same
  applies to `o.inner` style two-level member access on a struct value, which
  the native backends do not type yet.

### Fixed — bools inside containers in the native backends

- A container bool used to be stored with the int slot tag, so print()/str()
  rendered it as `1`/`0` where the interpreter prints `true`/`false`. The
  native runtime now has a dedicated `LUME_SLOT_BOOL` tag with
  `lume_list_push_b` / `lume_map_put_b`, and both renderers (print and JSON)
  plus the structural-equality slot walker handle it. Literals, `push`/`put`
  builtins and `map`/`filter` with bool results are all three-backend
  consistent now, pinned by the bool-container probe block in
  `tests/native-consistency.lume` (which also revives the bool-valued
  structural-equality probes from the eq round — `.expected` 259 → 267).
- The container-helper dispatch tables (`list_push_fn` / `map_put_fn` /
  `map_get_fn`) are dual copies like `infer_node_type`; they are now covered
  by `tests/case-parity.sh` as well (5 label-set comparisons, negative
  control verified).

### Added — `json()` / `stringify()` serialization in the native backends

- The two native emitters (`--compile-text`, `--compile-llvm`) now support
  `stringify(x)` for every representable type and `json(x)` for serialization
  (non-string argument): scalars via the existing `lume_bi_str_*` flavours,
  a bare string via the new `lume_rt_quote_str` (quotes + escapes, matching the
  interpreter's `json_append_value`), containers via `lume_rt_to_json_obj`.
  `let`-bound results type as `string` in both emitters' `infer_node_type`.
- `jb_escape` now emits `\b`/`\f` short escapes like the interpreter does
  (previously `\u0008`/`\u000c`), so `str()`/`stringify()` over containers
  agree byte-for-byte on those too.
- **Boundary kept honest**: `json(str)` — the parse direction — stays
  interpreter-only. The parse result's type is dynamic and the statically
  typed emitters cannot spell it; both backends now reject it at emit time
  with a clear diagnostic instead of "unknown function". Documented in
  SPEC §6 and pinned by the json/stringify probe block in
  `tests/native-consistency.lume`; interpreter-side round-trip assertions in
  `tests/interp2.lume` (now 54 checks).

### Added — string interpolation `s!"..."` and structure update `{ base with ... }` (SPEC §3.8 / §3.9)

- **String interpolation `s!"..."`** — `s!"text {expr} text"` splices an
  expression into a string; `{` enters expression mode (bracket-depth tracked,
  `}` inside a string literal does not count), so nested interpolation, indexing,
  calls and even `with` updates may appear in a segment. The segment is converted
  with `str()` and concatenated with the literal parts; `{{`/`}}` escape to a
  literal brace. Three-backend consistent (interpreter / `--compile-text` /
  `--compile-llvm`), pinned by the interpolation probe in
  `tests/native-consistency.lume`.
- **Structure update `{ base with f: e, ... }`** — shallow-copies `base` (a map
  or an annotated named struct) and overrides the listed fields, producing a new
  value (the base is untouched). Map bases yield an anonymous map read back with
  `get()`; annotated named-struct bases yield the same struct read back with
  `.f`. Rejected shapes: non-map/struct base (`'with' update requires a map or
  struct base`), unknown field (`unknown field 'f' in struct update (T)`),
  duplicate field (`duplicate field 'f' in with update`), empty update
  (`with update needs at least one field`) and field type mismatch
  (`struct field: cannot use a value of type ...`). Three-backend consistent,
  pinned by the update probe in `tests/native-consistency.lume`; interpreter-only
  assertions (incl. `.f` dynamic read on an unannotated map base) live in
  `tests/interp2.lume` (+ 8 negative cases in `tests/interp2-bad/`).

### Fixed — `str()` over containers in the native backends (2026-10-13)

- **`str(map)` / `str(list)` now work in `--compile-text` and `--compile-llvm`**,
  producing the same JSON the interpreter renders (`{"a":1,"b":2}`, `[1,2,3]`,
  nested containers and escaped strings included). The SPEC §6 table already
  promised `map/list→JSON`; only the interpreter delivered it — both native
  emitters rejected the call with `str() cannot convert this value`, which also
  made `s!"m={m}"` unusable in compiled binaries. Backed by a new runtime
  helper `lume_rt_to_json_obj` (rt.c) that serializes a container into a
  malloc'd JSON string with a private growable buffer (nested strings cannot
  clobber earlier output the way `slot_emit`'s shared static buffer can).
- **Scope boundary**: a *named* struct is a raw GEP struct with no runtime
  header natively, so `str()`/`print()` on one stays native-rejected
  (`str() cannot convert a named struct value`) — the interpreter still
  renders it. Also kept out of the consistency fixture: bool values inside
  containers (the native runtime has no bool slot tag and renders them as `1`,
  `print()` included) and null map values (native emitters reject them at
  compile time). All three boundaries are documented in the
  `tests/native-consistency.lume` header and pinned by its new str-container
  probe block.

### Changed — structural `==` / `!=` (SPEC §1.8)

- **`==` / `!=` on containers are structural comparisons** — never pointer
  luck and never a flat `false`. Before this the three backends each answered
  differently: the interpreter's `value_eq` compared map/list pointers (so
  `[1,2] == [1,2]` was `false`), and both native emitters sent an `icmp` on
  two `i8*`s (pointer identity — and invalid IR for mixed-type operands).
  Semantics, now uniform across all three backends:
  - `list`: same length + element-wise recursion (order sensitive);
  - `map`: same key count + every key present in the other with equal
    values, **key order independent**;
  - `enum`: an ordinary map whose `"$"` tag is just another key — tag and
    payload compare together;
  - `struct`: structure only, **not the type name** — same field set means
    field-by-field;
  - `func`: pointer identity; `null` against an i8\*-lowered value: null
    pointer identity.
- **The type checker now gates equality classes** (it previously checked
  nothing for `==`/`!=`). Cross-class comparisons are rejected at compile
  time with `'==' does not apply to X and Y` (`1 == "x"`, `true == 1`,
  `[1] == 1`, `1 == null`, ...). `null` compares only against i8\*-lowered
  kinds (string / containers / func / any / null) — an `int`, `float` or
  `bool` is never null, which the native backends already enforced by
  refusing to build null scalars. `any` stays the wildcard class.
- **Native lowering**: `string × string` → `lume_str_eq` (byte compare);
  container × container → `lume_value_eq` (rt.c walks the slots — the
  interpreter's `values_equal` mirrored); `any` against an i8\*-lowered
  value → `lume_any_eq` (runtime kind probe: two containers structurally, a
  container vs a non-container never equal, otherwise bytes). A **named
  struct is the one shape that never reaches rt.c** — it lowers to a typed
  aggregate `%P = type {...}`, not the i8\* heap map — so two named structs
  compare field by field (GEP + load, AND over fields, recursive through
  `cg_val_eq`/`cg_struct_eq`, mirrored in both emitters); a field-set
  mismatch is the constant answer `false` (`true` for `!=`), matching the
  interpreter's key-set rule. A named struct against a map is refused by
  the native backends (no runtime bridge between the two representations).
- **Parity fix found on the way**: `bool == bool` was `icmp eq i64` on two
  i1 values in the IR-text backend — clang rejected the module outright
  while the libLLVM backend accepted it. Both now compare as i1.
- **Diagnostic fix (pre-existing)**: `ty_str` spelled every type into one
  static buffer that the *next* call cleared — even one answering from a
  string literal — so any diagnostic naming two types printed an empty
  name for the container side (`'' is not assignable to the declared type
  'int'`). It now uses a ring of buffers. `ty_str` also gained the missing
  `list` / `map` / `func` spellings (`int[]` when the element type is
  known), which the same class of message had been rendering as `<?>`.
- Regression suite: `tests/eq2.lume` (43 assertions) + `tests/eq2-bad/`
  (7 rejection cases with pinned diagnostics), wired into `make test` via
  `eq2-test`; an equality probe section was added to
  `tests/native-consistency.lume` (list / order-free map / struct GEP /
  enum vs map literal / null identity) and the `.expected` regenerated.
  SPEC §1.8 documents the full rule table; §3.7's "enum values do not
  participate in `==`" stance is retired.

### Added — or-patterns, match guards and `if let` (Lean borrowings)

- **Or-patterns**: `match (c) { Red | Green | Blue => "warm", ... }` — several
  variants share one arm. Coverage unions the alternatives' variant sets; with
  payloads every alternative must bind the **same names with the same types**
  (stricter than arm-body unification: no int/float widening — write two arms
  for that). Duplicate variants inside one or-list are rejected.
- **Match guards**: `Circle(r) if r > 1.0 => ...`. Evaluated after the binds,
  before the body; a false guard falls through to the next arm. A guarded arm
  does **not** count toward exhaustiveness (same rule as Lean), and duplicate-arm
  detection only considers unconditional arms. A guarded last arm falling off a
  forged map traps (`unreachable` natively, `no match arm` in the interpreter).
- **`if let P [| P] = e { ... } else { ... }`** — a statement (not an
  expression) with single-arm match semantics and no exhaustiveness
  requirement. Binds are block-scoped (then-branch only); or-patterns allowed,
  guards not; the scrutinee must be an enum value. Assigning an outer local
  from inside the then-block updates the outer variable on all three backends.
- Interpreter fix found on the way: assignment inside a match arm / if-let
  body used to shadow the outer variable instead of updating it (the arm runs
  in a child env and `env_set` never walked the chain). `N_ASSIGN` now reuses
  the nearest visible binding **within the current function/module frame** —
  the walk stops at a new `Env.is_boundary` flag, so "assigning a top-level
  name inside a function defines a local" and "a module assigning a
  global/builtin name stays module-local" both keep working.
- Regression suite: `tests/match2.lume` (20 checks) + `tests/match2-bad/`
  (9 rejection cases with pinned diagnostics), wired into `make test` via
  `match2-test`; match probes extended in `tests/native-consistency.lume`.
  SPEC §3.7 documents the semantics.

### Tests — three-way coverage of `match` as an expression

- `match` already lowers to a value in all three backends: the native
  emitters allocate a result slot, each arm stores through `coerce`, and the
  join loads it (`cg_match` in `codegen_match.c` and `llvm_cg_expr.inc`
  return a `Val`). It was only exercised as a `return` value in
  `tests/match2.lume` and `tests/native-consistency.lume`, so the bare
  expression contexts were unguarded. `tests/native-consistency.lume` now also
  pins `let r = match {..}`, `print(match {..})`, arithmetic on the result,
  and a nested `match`, with the interpreter's stdout regenerated
  (`.expected` 313 → 318). No emitter change was needed — the feature was
  already consistent across backends; this only adds the cross-backend
  assertion.

### Added — collection + string-search builtins

- `sort(list)` — sort a list **in place** and return it. Homogeneous lists
  only: all numbers (ascending; all-int compares exactly as i64, any float
  falls back to double) or all strings (byte/lexicographic via `strcmp`).
  Mixed-kind or container-holding lists raise a VM error.
- `str_match(pattern, text)` / `regex(pattern, text)` — POSIX extended-regex
  findall. Returns a list of match records, each
  `{ text: matched substring, index: 0-based offset, groups: [capture groups] }`.
  No match → `[]`; invalid pattern → VM error (catchable with `try()`).
- These join `json()` as interpreter-path builtins (the compiled native
  backends do not yet lower them), closing the parse → extract → sort loop
  for JSON/CLI tooling. Regression suite: `tests/builtins-sort-regex.lume`
  (17 checks, wired into `make check` / `make test`).

### Added — self-contained SQLite builtins and two-way `json()`

- `sql_query` / `sql_write` now live in the standalone tree (`src/builtins_sql.c`),
  fully self-contained: no db_layer, no agent-httpd. Guardrails are host-identical —
  single statement, SELECT-only reads (opened READONLY), INSERT/UPDATE/DELETE-with-WHERE
  /CREATE TABLE writes, `?` placeholders bound as text (values never enter the SQL
  string), rows capped at 200, empty or relative DSN falls back to env `SQLITE_DB`.
- libsqlite3 is probed with a compile test at build time; without it the build still
  succeeds and the builtins fail clearly at runtime (same pattern as `http_*`
  without `LUME_HAS_HTTP`).
- `json()` now also serializes non-string values (the `stringify()` direction);
  strings keep parsing, and `json(map)` / `stringify(map)` produce identical output.
- Tests: probe-gated `sql-test` (SKIPs on stub builds) and `json()` direction
  assertions in `builtins-test`, both wired into `make test`.

### Added — serve: docroot static files and `:name` route segments

- `server { docroot = "..." }` serves route-miss GETs from disk: URL-decoded
  (encoded `%2e%2e` traversal attempts rejected), `index.html` for directory-shaped
  paths, extension MIME table, 64 MB size cap.
- Dynamic route patterns (`"/api/user/:id"`) capture segments into `req.params` as
  a map; literal matches still win, patterns are tried in registration order, and
  `req.params` is always present (empty map on literal routes).
- Response float serialization moved from `%.17g` to `%g`, matching `value.c`'s
  `json_append_value` (1234.56, not 1234.5599999999999).
- Tests: `docroot-test` (curl probes including traversal attempts and a dynamic
  route) wired into `make test`.

### Added — NO_PROXY bypass for outbound HTTP

- Outbound `http_get/post/put/patch/delete` now honor `NO_PROXY` / `no_proxy`
  (comma/space separated; supports `.domain` suffix matching, `*` wildcard,
  optional `:port`). Hosts listed there connect **directly, bypassing the
  proxy**. `LUME_NO_PROXY` takes highest precedence and wins even when
  `LUME_HTTP_PROXY` is set — intranet hosts must be able to reach directly.
- Regression suite: `tests/builtins-http-noproxy.lume` + `tests/http_noproxy_srv.py`
  (dead-proxy control on `:9` + real server on `:18891`), wired into
  `make test` via `http-noproxy-test`.

### Fixed — accurate error for unannotated scalar `m["k"]` on native backends

- A map value read of an **unannotated variable map** whose value is a scalar
  (int / float / bool) lowers to the `i8*` pointer accessor, which can only
  carry string / container values. It used to fail with the misleading
  `no such key in this map` — the key is present, the value is simply a scalar
  the pointer accessor cannot return. `src/rt.c` now tags the failure reason
  (`g_index_fail_kind`) and `lume_index_error` reports:
  `map value at this key is a scalar; bind m["k"] to a typed variable
  (let v: int = m["k"]) or use get(m, k)`.
- The interpreter is unaffected (it carries runtime types and prints the
  scalar directly); the compliant native forms — `get(m, k)`, a typed binding
  `let v: int = m["k"]`, or a value-type-resolvable literal map — all work.
- Regression suite: `tests/map-index-scalar.lume` (compliant paths, three
  backends agree) + `tests/map-index-scalar-bad.lume` (asserts the accurate
  message on both native backends), wired into `make test` via `map-index-test`.

### Fixed — `install.sh` crash when the release tarball shipped no examples

- The one-line installer no longer fails when the tarball it unpacks carries no
  `examples/` directory.

### Fixed — Windows build / CI follow-ups

- MSYS2 environment migrated MINGW64 → UCRT64 (checkout action bumped to v5);
  parse-time `$(shell cmd /c …)` calls replaced with idempotent recipes and the
  `build/bin` directories created via parse-time `mkdir -p`, so a cold Windows
  tree builds cleanly.

## [0.5.1] - 2026-10-09

### Added — standalone install + version reporting

- Standalone installer `install.sh`: one-line `curl …/install.sh | sh`
  drops the binary in `~/.local/bin/lume-core` and carries `examples/` +
  `docs/` to `~/.local/share/lume-core`. Supports `LUME_CORE_VERSION` /
  `LUME_CORE_PREFIX` / `LUME_CORE_SHA256` / `LUME_CORE_REPO` overrides.
- `.github/workflows/release.yml`: push a `v*` tag to build on
  linux-x64 / linux-arm64 / darwin-arm64 (+ darwin-x64 cross) and attach
  the per-platform tarballs to the GitHub Release; `ci.yml` gained a
  `release-build` guard job.
- `lume-core --version` / `-V` prints the build version; the previously
  hardcoded `0.5.0` in the LSP/MCP `serverInfo` handshake now reads the
  same `LUME_CORE_VERSION` macro (single source of truth).

## [0.5.0] - 2026-10-08

### Added — string tools (codegen-oriented)

- New string builtins in `builtins_str.c`: `upper(s)`, `lower(s)`,
  `capitalize(s)` (ASCII; non-ASCII bytes pass through unchanged),
  `trim(s)` (ASCII whitespace), `contains(s, sub)` (empty sub → true),
  `split(s, sep)` → list (empty sep → `[s]`), `join(list, sep)`
  (16 MiB cap, elements stringified via `str_of_value`), and
  `substr(s, start, len?)` (byte-based; negative start counts from the
  end, len clamps). These cover the string-transform needs of
  code-generation tooling (e.g. `capitalize(controller)` in CRUD
  generators).

### Added — LSP language server (`--lsp`)

- New `--lsp` mode: a stdio Language Server Protocol server
  (Content-Length framing) with the initialize/shutdown/exit lifecycle,
  `didOpen`/`didChange` → parse + typecheck → `publishDiagnostics`
  (the `line N:` error prefix maps onto 0-based LSP lines; no columns
  yet), builtin hover notes and completion over the builtin table.
  Editor wiring: point a client at `lume-core --lsp` (SPEC §12).
- The builtin name table is exported (`LUME_BUILTIN_NAMES` / count) and
  `json_esc` moved into lume.h, shared with bridge_mcp.c.

### Added — MCP tools/call argument validation

- `tools/call` now rejects arguments whose type does not match the tool's
  declared schema (`{"k":"string",...}`): a mismatch returns -32602 with
  the offending field name. Missing keys stay fine (handlers fall back via
  `get(params, k, def)`).
- JSON integers (no `.`, `e`, `E`) now decode as `int` instead of `float`
  (SPEC §6.1), so an `int` schema actually matches a JSON integer and
  64-bit precision is preserved.
- `examples/`: `mcp_fs.lume` (fs_read / fs_list / fs_write) and
  `mcp_math.lume` (math_add / math_fact / math_stats) show scripts
  exposing builtins as MCP tools with zero C-side changes.

### Added — serve() cookie sessions

- Every HTTP request now gets a session: `req.session` is a map shared
  across requests for the same `lume_sid` cookie, and `req.session_id` names
  it. A fresh session is handed to the browser via
  `Set-Cookie: lume_sid=<id>; Path=/; HttpOnly; SameSite=Lax` (no Set-Cookie
  when an existing session is resumed). The session table is VM-owned and
  GC-rooted, so session data lives for the process lifetime (cleared on
  restart). Sessions are created eagerly per request; a future
  `server { sessions = off }` can disable them.

### Added — MCP stdio server (`--mcp`)

- `lume-core --mcp <script.lume>` runs the script (so `tool "name", "desc",
  {schema}, handler;` statements register their handlers), then serves the
  Model Context Protocol over stdio: newline-delimited JSON-RPC 2.0 on
  stdin/stdout. Methods: `initialize` (capabilities), `tools/list`, and
  `tools/call` (runs the handler with one decoded-arguments map; string
  results return as plain text, other values as JSON). JSON-RPC errors use
  the spec codes (-32700/-32600/-32601/-32602); notifications get no reply.
- Windows: stdin/stdout are switched to binary mode so \n framing is exact.
- `tools/list` normalises the shorthand params map (`{"k":"string",...}`)
  into a standard JSON Schema object (`{"type":"object","properties":...}`),
  so mainstream MCP clients (e.g. Claude Desktop) can validate arguments.
  All properties are optional; handlers fall back via `get(params, k, def)`.
- Startup/shutdown diagnostics go to stderr (`lume-mcp: N tool(s)
  registered...` / `stdin EOF, exiting`) — stdout stays a clean protocol
  stream for the client.

### Fixed — write_file() replacing an existing file on Windows

- MSVCRT `rename()` refuses to overwrite, so `write_file()` to an existing
  path silently failed to update it (e.g. regenerating hello-gen output).
  The old file is now removed before the rename, restoring the
  atomic-replace contract on Windows.

### Added — default security headers on serve() responses

- Every HTTP response now carries `X-Content-Type-Options: nosniff`,
  `X-Frame-Options: DENY`, `Referrer-Policy: no-referrer` and
  `Content-Security-Policy: default-src 'self'` by default. Hardcoded for
  now; a `server { csp = ... }` option is the planned escape hatch for apps
  that need inline scripts or external resources.

### Added — CLI script arguments (`argv()`)

- `lume-core script.lume a b` now collects everything after the script name
  into `argv()` — a `string[]` (empty when the run carried none). Previously
  extra non-flag arguments were silently swallowed; the **last** one even
  overwrote the script path. The first non-flag argument is the script now,
  and the rest are script arguments.
- Interpreter only; both native backends report `argv` as not supported yet
  (SPEC §6.5).

### Added — recursive `files(dir, 1)`

- A second truthy argument walks the tree depth-first: entries become
  relative paths (`sub/file.txt`, `sub/dir/`) ready for `read_file()`, with
  directories still carrying the trailing `/`. Single-argument `files(dir)`
  is unchanged (SPEC §6.4).
- Depth capped at 64 and each directory's own entry count at 1024 (the
  single-level listing's cap), so a hostile deep tree cannot blow the stack
  or the list.

### Fixed — `json()` documentation (SPEC §6.1)

- The table said `json(x)` was serialization-only; the builtin has always
  been the reverse — `json()` parses **JSON text into a value**, while
  `stringify()` is the serializer. Both rows now document the real
  directions, including the parse-failure VM error catchable with `try()`.

## [0.4.0] - 2026-10-08

### Added — index syntax `m["k"]` / `l[0]` (规范变更)

- `m["k"]` and `l[0]` now **exist** — SPEC §6.2 replaces the line that said they
  do not. Subscripts live in the postfix loop, so they **chain** (`m["a"][0]`,
  `rows[i]["name"]`), and the subscript is a **full expression**, not just a
  literal — `m[k]` with a variable is the shape worth having.
- ⚠️ **Strict** — that is the only difference from `get()` / `el()` and the
  reason the syntax exists: a missing key or an out-of-range index is an
  **error**, where `get()` silently answers `null` and `el()` answers its
  default. **Negative indices count from the end**: `l[-1]` is the last item.
- Interpreter support landed first (parser, type checker, `src/rt.c`'s strict
  `lume_*_at_strict*` accessors), then **both native backends** (§6.2): `N_INDEX`
  lowers through unified `lume_index_int/float/ptr` runtime entry points, with
  the container kind field dispatching list vs map at runtime (needed for
  opaque chains like `m["p"][1]`). List indexing is fully typed and prints
  directly; map reads return an opaque `i8*`, so the portable native shape is
  binding to a typed variable (`let c: string = m[k]`) — a direct print of an
  opaque result is guarded to print `(opaque value)` rather than a raw pointer.

### Added — native containers nest

- `{ a: { b: 1 } }` and `[[1, 2], [3]]` used to be refused by both emitters
  ("map values must be int, float or string") while the interpreter had always
  accepted them. It was not a missing feature so much as a missing
  representation: every `LumeSlot` held a scalar. A new `LUME_SLOT_OBJ` tag
  carries a nested container's address in the slot's `num` field
  (`lume_list_push_obj` / `lume_map_put_obj`), and both container structs grew
  a `kind` (`LUME_CTR_LIST` / `LUME_CTR_MAP`) at the same offset, so the
  printer reads one field to know what it is holding.
- Printing stopped going through a buffer: `slot_emit` now writes straight out
  and recurses (`container_body()` is the single place elements are walked, so
  the three paths cannot drift). That surfaced a latent bug fixed along the
  way — the string branch wrote the closing quote but no NUL, so a short
  string rendered after a longer one into the same static buffer printed the
  old one's tail. **Maps in maps, lists in lists — four levels deep — now
  agree across all three backends** (regression in
  `tests/native-consistency.lume`, verified by mutation).
- Remaining refusal, unchanged and predating this work: `get()` with no
  default still cannot return a container (its flavour follows the default's
  type and the checker does not type `get()`'s result).

### Added — an in-tree HTTP server, on every path

- `run()` in the standalone interpreter no longer refuses: `bridge_run()` serves
  `vm->routes` through a minimal single-threaded HTTP/1.1 server on POSIX
  sockets. `server{}` config carries host/port; a handler returning a string
  answers `text/html`, a map answers JSON, `null` answers 204, an unmatched
  path answers 404, a handler error answers 500. `req` carries
  `method` / `path` / `query` / `query_params` (URL-decoded) / `body` / `label`.
- The `--compile-text` path gets the same thing **VM-free**: `bridge_native.c`
  (`lume_srv_init` / route / run, query-param lookup, JSON accumulation) is
  compiled per build like `rt.o` and linked into the binary; `server{}` lowers
  to init and route handlers compile as FFI functions reading `req` through
  `SrvReq` fields.
- **Windows**: the winsock port covers both the native and the interpreter
  servers — `winsock2`/`ws2tcpip` glue (`SOCKET` vs `int`, `closesocket`,
  `WSAStartup`), `localtime_s`/`strtok_s` shims, and a `TokenType` shim around
  `windows.h` (winnt.h's enum member clash). `backend.c` gained `LUME_TARGET`
  cross-compilation (`LUME_TARGET=x86_64-windows-gnu` produces a working
  PE32+ exe via zig cc; cross objects go to `build/*_win.o` so a windows COFF
  never poisons the native link), and the mingw branch links `-lws2_32`.
- The route-handler buffer is freed in `cg_free` (not only when it has
  content) — a leak found on the way.

### Build & platform

- `build_core.bat` (Windows build helper) reads its toolchain paths from a
  local `.env` (`LUME_RT_SRC` / `MINGW_BIN`) instead of hardcoding them; the
  file and the build log are gitignored.
- CI: the Windows native-text leg and an asan leak are fixed.

### Added — no-capture closures as first-class values on all three backends (§4.8)

- **无捕获 lambda 三后端通用**：`let f = (x) => x * 2` 在解释器、`--compile-text`、
  `--compile-llvm` 下行为逐字一致——装箱、存变量、调用。§4.8 原「闭包只在解释器可用」
  的口径作废；自由变量捕获与 `try` 仍是解释器独占。
- 运行时新增 `LumeClosure { fn, cap }` 与 `lume_closure_make`（`src/rt.c`），闭包以不透明
  `i8*` 穿过两个发射器。
- 共享签名推断（`codegen_sig.c`）为每个 lambda 定参定返并指派 mangled 名，两个
  `infer_node_type` 副本据此把 `N_FUNC_LIT` 推成带 AST 回指针的 `TY_FUNC`。
- 文本后端（`codegen_*.c`）与 libLLVM 后端（`llvm_codegen.c`）各实现两阶段发射：
  字面量处装箱，lambda 体以 `define @__lume_clo_N(i8* %cap, ...)` 追加在模块尾；
  闭包调用拆记录取 fn/cap 后带 cap 调用。
- **`map` / `filter` / `reduce` 成为原生 HOF**：两个发射器把循环内联展开（迭代长度只
  快照一次，循环体内的 `push` 不延长迭代），filter 有 push/skip 分块，reduce 用累加器
  槽。一阶段拒绝项：自由变量捕获、`try`、filter 返回非 bool/int/float、struct 累加器、
  容器元素列表。
- `tests/native-consistency.lume` 新增闭包 + HOF 差分段（9 行输出），`.expected` 刷新；
  `docs/SPEC.md` §4.8 重写，`docs/LUME.md` 的过时口径同步更正。
- 排查过程修掉两个发射器级缺陷：`Sig.is_lambda` 未在 `sig_push` 清零（realloc 尾巴的
  垃圾把具名函数错走 lambda 回写分支，经 union 偏移踩坏 `param_types`，表现为
  `native-fact.lume` 的 UAF）；libLLVM reduce 把 `Val[]` 误作 `LLVMValueRef[]` 传参
  （第二实参拿到 `Type*`，验证器打印该 call 时段错误）。

### Fixed — top-level bindings visible inside function bodies (SPEC 8.1 #10)

- 每个顶层 `let` / 顶层 for-in 变量提升为一个模块级槽（文本后端 `@lv_<name>` 全局、
  libLLVM `LLVMAddGlobal`），顶层语句与函数体读写同一份存储，两后端镜像同步。语义逐点
  对齐解释器：函数调用时读到顶层最后写入的值（非定义时快照）；函数体内对顶层名赋值新建
  函数级局部（不穿透写全局，赋值行之前的读仍解析到全局——沿 §8.1 #12 的行号规则）；
  参数遮蔽顶层名。
- 驱动在签名推断后新增 pass 1.7 预扫描顶层语句，L_top 复用该预扫描表（不再二次扫描）；
  函数体名字解析顺序 = 位置感知 locals → 顶层表兜底。
- `native-consistency.lume` 新增顶层绑定差分段（调用时读、顶层改值后调用、函数内赋值
  不穿透、参数遮蔽），`.expected` 刷新；SPEC §8.1 #10 开放 → 已修。
- **边缘形态排查后的签名 pass 加固**：① lambda 预注册 pre-pass——`f = (x) => ...` 赋值
  右侧、lambda 体调用另一 lambda 等从未被调用点触及的 lambda 原先到达发射器时没有
  mangled 名，报 `internal:` 级消息；现在推断开始前全 AST 预注册（同时消除 mid-round
  `sig_push` realloc 悬垂 `Sig*` 的隐患）；② 函数体作用域并入顶层 `let` 类型（每 body
  拷贝一份 globals），顶层闭包变量在 lambda 体内可解析；③ 尾部校验消息对 lambda 说
  「the lambda」而非内部名。
- **同轮定界的开放缺口（SPEC §8.1 #9–#12，均有干净拒绝或记录）**：闭包变量重赋值在原生
  路径显式拒绝（运行期盒子与类型回指针的签名可能错配，防静默错签名调用）；顶层/外层绑定
  在函数体内不可见（预先存在，含标量）；空列表字面量直接进 HOF 拒绝（标注变量替代写法
  三后端一致）；locals 表类型查找位置盲（§8.1 #4 的尾巴，后绑定同名可让先前 for-in 拿错
  元素类型）。
- **§8.1 #12 已修（2026-10-08）**：`Asg` 记录声明行号，`asg_find` 位置感知（使用点只见
  不晚于自己行号的声明，取最新一条），与解释器的 set-or-define 重绑语义逐点对齐；
  两后端镜像同步。回归用例：`native-consistency.lume` 的 `sz()`（sibling 块同名异型，
  旧实现首块读到未初始化槽）与 `w2`（for-in 重绑穿透，循环后保持重绑值）。

### Fixed — two §8.1 native-backend consistency gaps (#1 / #2)

- **#1 `float %` 的报错位置**：`--compile-llvm` 原在下游 `cg_print` 处把
  `cg_binary` 先发出的 `'%' does not apply to floats` 覆盖成
  `print() cannot print this value`。`llvm_codegen.c` 的错误宏改为「首错优先」
  （`g->err` 已有内容时不覆盖），根因错误不再被吞；同时 `infer_node_type`
  新增 `N_BINARY` 分支，在类型推断阶段就把 `float %` 直接判为非法，与
  `--compile-text` 及解释器一致。
- **#2 `let x = -7` 在 libLLVM 下不可打印**：预扫描 `infer_node_type` 当时没有
  `N_UNARY` / `N_BINARY` 分支，导致 `let neg = -7` / `let d = 0 - 7` 推不出类型
  （`print() cannot print this value`）。现新增这两类分支（`not`→bool，负号→操作数
  类型；逻辑/比较→bool，算术按浮点/整型推算，`string+string`→string），三后端一致。
  回归用例见 `tests/native-consistency.lume` 的 `neg` / `diff`。
- `tests/native-consistency.expected` 刷新（新增 `-7` / `-7` 两行）。
- §8.1 #3 was **verified already consistent**: its legality check already
  lives in the typechecker (`src/typecheck_expr.c:297/299/303`), and all three
  backends emit the same clear message — the SPEC's "lands in the parser" claim
  was stale, so no code change was needed for it.
- Investigating #3 surfaced a **new, real gap (§8.1 #6)**: a *legal* `call?`
  (error propagation) compiles and runs only in the interpreter; both native
  backends fail to codegen it (`variable 'q' has no codegen type`) because the
  `?` payload type is `any_type()` at check time and there is no native `Result`
  type. Deferred as a large feature (needs runtime-value boxing, like closures).
- **Fixed the native backends rejecting `null` literals** (§8.1 #7): both
  emitters' `infer_node_type` now handles `LIT_NULL` (→ `TY_NULL`); `TY_NULL`
  lowers to an opaque `i8*` null pointer (`llvm_type_of` / `ty_of`); `cg_literal`
  emits `null` / `LLVMConstNull(i8*)`; and a new `lume_print_null` runtime helper
  prints `null`. All three backends now agree on `null` and `print(null)`
  (regression added to `tests/native-consistency.lume`, `.expected` refreshed).
- **Fixed `null` with a scalar annotation silently becoming a wrong value**
  (§8.1 #8) — the worst shape a backend divergence can take, because it is
  silent. `let x: int = null; print(x)` prints `null` under the interpreter,
  **failed to compile** under `--compile-text`, and printed **`0`** under
  `--compile-llvm`, whose `coerce` had an `i8* → i64` `ptrtoint` edge that
  turned the opaque null pointer into an integer. The type checker is right to
  accept it (`type_compat`: "all types nullable" — the language has no
  nullable-type distinction); the emitters disagreed about what to do with it.
  With a `string` annotation both emitters compiled and emitted
  `call i64 @lume_print_str(ptr null)` — a null pointer into `snprintf`'s
  `%s`, which is undefined behaviour (glibc happened to print `(null)`).
  Both `coerce` implementations now reject `TY_NULL` flowing into a scalar,
  with one shared wording (`cannot use 'null' as a int value in the native
  backend`; the type name comes from a new shared `src_type_name()` helper,
  since `ty_str()` lives behind `typecheck_internal.h` and an emitter has no
  business depending on the checker). Pointer-shaped targets stay legal, and
  `rt.c`'s `lume_print_str` now guards a null pointer and prints the bare word
  `null`, matching the interpreter.
- **Hardened a pre-existing weakness of the same shape**: a failing `coerce`
  returns an empty `Val`, but 4 of its 6 call sites used it without checking —
  libLLVM would `LLVMBuildStore(NULL)` and segfault (ASan pinned it in
  `CreateAlignedStore`). Every call site now bails on `g->err[0]` first.
- Regression assertions live in `tests/native_backends.sh` as `null-as-scalar`
  (every emitter must refuse, with identical wording) and `null-as-string`
  (every leg must print `null`). They cannot live in
  `native-consistency.lume`: that fixture only diffs programs all three legs
  *accept*, and what needs asserting here is precisely that the program does
  not run. Verified by mutation — removing the guard makes the suite fail with
  `null-as-scalar: llvm compiled 'let x: int = null'`.
- Docs: dropped the now-stale "known divergence" note on `float %` in §1.6
  (fixed by #1) and recorded #8 in §8.1.
- **Implemented `?` error propagation in both native backends** (SPEC 8.1 #6,
  second half). The recorded diagnosis said the payload type is `any_type()`
  at check time and that fixing it needed generics or runtime-value boxing.
  Neither turned out to be necessary: the payload is knowable statically from
  the callee's own `return { ok: X }` statements.

  The type checker now walks function bodies twice. The first walk records each
  Result annotation's `ok` payload onto that function's *own* Result type object
  (`record_ok_payload` writes `Type.elem`); the second walk reports and lets a
  call site read `callee_t->ret->elem`. Two walks are required, not tidy: in
  `later()?` where `later` is defined further down the file, a single walk sees
  an empty payload. During the collecting walk `ck_fail` only records instead of
  stopping -- a diagnostic must not cut the walk short, since the rest of that
  body may hold the very `return { ok: X }` a `?` elsewhere needs -- and the
  collecting walk gets a top-level scope of its own, or the second walk would
  see the first walk's `let` bindings as duplicate declarations.

  Two `return { ok: X }` in one function whose X disagree is now an error
  rather than first-wins or a silent widening: the function has no single
  payload type, and picking either one mistypes whichever call site read the
  other.

  Both emitters lower `?` to the same thing the interpreter does (interp.c's
  propagate branch): call, test `lume_map_has(res, "err")`, and on a hit return
  that Result unchanged -- `?` moves the failure out, it does not rewrite it --
  otherwise read `ok` through the accessor the payload type picks.

  Three things had to line up that all read as one bug:
    - codegen_scan.c's and llvm_codegen.c's `infer_node_type` both return the
      callee's *declared* return type for an N_CALL, so `let v = f()?` alloca'd
      a pointer for an int payload. The text backend then emitted
      `store i64 %c10, i64* %lv_v` into an `i8*` slot (clang assembles it, the
      program segfaults); libLLVM instead printed the integer through
      lume_map_print. Both infer_node_type copies need the `propagate` case.
    - `cg_string_val` returns a name in a caller-owned buffer, not heap memory.
      Freeing it aborts with "pointer being freed was not allocated".
    - the text backend needs a real basic-block branch, the libLLVM one needs
      three blocks with the payload parked in an alloca (the shape its
      short-circuit and/or lowering already uses).

  native_backends.sh's `propagate` assertion is flipped rather than deleted: it
  used to require both emitters to *refuse* `f()?`, which was the only honest
  answer while `?` was unimplemented. It now requires every leg to run it and
  match the interpreter, on both the ok and the err path, since those fail
  differently (the ok path used to print the whole Result, the err path used to
  run the statements the error was supposed to skip). Verified by mutation:
  dropping the payload-type case fails it with "propagate: text disagrees with
  the interpreter".

  Still refused by both emitters, with the reason stated: a callee that only
  ever returns `err` has no `return { ok: X }` to read a payload type from. The
  interpreter runs it fine.

- **Gave `Result` a native representation** (§8.1 #6, partially fixed). The
  gap's recorded diagnosis was wrong: it blamed the `?` propagation suffix and
  called the fix "a large runtime-value-boxing job". Measuring it showed the
  opposite — **`Result` had no codegen type at all**. `llvm_type_of()` and
  `ty_of()` had no `TY_RESULT` branch, so both returned NULL and even
  `let r = divide(21, 7);` with no `?` anywhere failed with `variable 'r' has
  no codegen type`. The "boxing" framing came from reading a compile failure as
  a missing representation.
  No new representation was needed either: `Result` is `{ ok: ... }` /
  `{ err: ... }` and the interpreter already treats it as an ordinary map
  (`interp.c`'s `propagate` branch looks both keys up with `map_get`), so
  natively it is the same heap map. Both backends map `TY_RESULT → i8*` (the
  same shape as an anonymous map; `LumeSlot` is a tagged union, so one map
  holds an int `ok` and a string `err` side by side) and route `print` through
  the existing `lume_map_print`. Round-tripping `{ok:int}` / `{err:string}`
  now agrees across all three backends (regression added to
  `tests/native-consistency.lume`, `.expected` refreshed).
- **Fixed a pre-existing IR defect that `Result` was the first to trigger**:
  `codegen_stmt.c`'s fallback `ret %s 0` emits `ret i8* 0` for a pointer return
  type, which is not a legal pointer constant — clang rejected it with
  `integer constant must have integer type`. Any pointer-returning function
  that fell out of its body hit this; a `Result` function is simply the first
  one to get there. Now handled like the existing `double` special case:
  pointers emit `ret %s null`.
- `?` propagation is **still unsupported by both native backends** and remains
  tracked as the remaining half of §8.1 #6 — there the recorded diagnosis does
  hold up: the payload type is `any_type()` at check time (`typecheck_expr.c`:
  `/* payload type is unknown without generics */`), so the emitters cannot
  type the unwrapped value. It needs generics or runtime-value boxing.
  Verified by mutation — removing the `TY_RESULT` branch fails the suite with
  `variable 'good' has no codegen type`.
- Also corrected §5, which still described `?`'s legality check as living in
  the parser and reporting `expected ;, got ? ('?')` with a jumping position.
  It lives in the typechecker and reports `'?' used on a call that does not
  return Result` (verified on the current build).
- A **pre-existing** limitation, untouched here and not introduced by this
  work: native map values must be scalar (`map values must be int, float or
  string`), so `{ ok: <Result> }` is rejected by both emitters while the
  interpreter accepts it. Confirmed against the pre-change tree via
  `git stash` before claiming otherwise.

## [0.3.0] - 2026-10-07

### Fixed — `int` is a real 64-bit integer (规范变更)

The single most consequential fix in this tree's history, and the reason
`docs/SPEC.md` now exists. `int` was **carried in a C `double`**
(`val_int()` did `val_num((double)i)`, and the lexer ran *every* numeric
literal through `strtod`). Consequences, all silent:

- Any integer past 2^53 was rounded. `9007199254740993` became
  `9007199254740992`, and the type checker reported `parse OK`.
- Integer overflow **saturated** in the interpreter while both native
  backends wrapped in i64, so the same program meant two different numbers
  depending on how it was run. `m = 9223372036854775807; m + 1` printed
  `9223372036854775807` under the interpreter and `-9223372036854775808`
  compiled.
- Unary minus widened to float, so `let neg = -7; neg % 3` was refused with
  `'%' does not apply to floats` even though the type checker types `-7` as
  an int.

`int` is now `VAL_INT` carrying an i64, distinct from `VAL_FLOAT`, mirroring
the `TY_INT` / `TY_FLOAT` the type checker already had. Integers are lexed
with `strtoll`, wrapped in arithmetic like the emitters' unadorned `add i64`,
printed from their i64, and serialized to JSON without a detour through
`double`. An integer literal too large for i64 is now a **lexical error**
rather than a silent rounding; `2^63` is accepted only as the operand of a
unary minus, which makes `-9223372036854775808` the minimum i64.

`%` on a float is now refused by the interpreter too (it used to answer with
`fmod`), so all three backends agree.

### Added — a language spec, and a three-way invariant to keep it honest

- **`docs/SPEC.md`**, the first normative document for the language: numeric
  types (int is i64, overflow wraps, `/` is float division, `%` is integer
  with C signs, unary minus preserves the type), left-to-right evaluation
  order, the type system, `Result` / `?`, module resolution and circular
  imports, and the three-backend invariant. It documents what the language
  **is**, not how the code is organised.
- **The int cases are now pinned in CI.** `tests/native-consistency.lume`
  gained literals past 2^53, both i64 extremes, wrap behaviour and signed
  modulo, and `tests/smoke.c` gained 11 interpreter-level assertions
  (146 tests total). The three-way target is the thing that would have caught
  the divergence in the first place.
- **`docs/SPEC.md` gained a complete builtin reference (§5), verified by execution.**
  The previous version documented the *language* but not its 55 builtins, so
  the only written record was `LUME.md`'s name list — no signatures, no return
  types, no failure modes. Writing §5 meant running every builtin, and that
  turned up behaviour no document had recorded, several of which is a trap:

  - `map` / `filter` / `reduce` take **`(fn, list)`** — the reverse of nearly
    every other language.
  - `put` / `push` return **the collection**, not `null`, so they chain.
  - `min` / `max` are **variadic** (not two-argument) and, like `abs`, always
    answer `float` — they go through `double` internally.
  - `round` is **half-to-even**: `round(2.5) = 3`, `round(3.5) = 4`.
  - `int("abc")`, `float("x")`, `len(5)`, `read_file(<missing>)` and
    `env(<unset>)` all answer **silently** (`0` / `0.0` / `0` / `null` / `null`)
    instead of failing.
  - `strftime` takes `(format, timestamp)`, not the reverse.
  - `html`'s slots are **`{N}`** with N from 0; `{{` / `}}` are literal-brace
    escapes. Its result is flagged **trusted**, so `html(html(...))` injects
    raw and skips escaping — an injection channel, now documented as such.
  - `.len` reads a **declared struct field** when the struct has one, but the
    **key count** on an anonymous map; `.length` works on string/list/map only.

- **`docs/SPEC.md` gained control flow, closures and struct semantics (§4, §3.6),
  and two of the gaps found are severe enough to call out separately.**
  Documenting these meant running every construct, which turned up behaviour
  nothing had recorded:

  - **The loop variable is not block-scoped.** `for (let x in [1, 2]) { }` leaves
    `x` bound to `2` afterwards, and a nested `for` reusing the name **overwrites
    the outer variable** — the outer read after the inner loop sees `9`, not `1`.
  - **Closure capture is asymmetric: reads follow the outer variable, writes do
    not.** `let f = () => x; x = 99; f()` answers `99`, but `let c = () => { x =
    x + 1; return x; }` never writes `x` back — each call restarts from the
    captured value. Mutable state has to live in a map or list, which are
    reference values. The same rule applies to named `func`.
  - Every closure made inside a loop shares the one loop variable, so they all
    answer the last value — the opposite of JavaScript's per-iteration `let`.
  - `for` walks lists and maps only; strings and ints are refused. Map iteration
    is in insertion order.
  - A struct is a named map, not a record: `len`/`keys` still count keys, but
    **assignment is by reference** (mutating the copy mutates the original), and
    there is no method syntax at all.

Two **pre-existing backend bugs** were found while pinning this down, both now
in §8.1. Neither is introduced by this work, and both are worse than the
diagnostic-only gaps already listed there:

  - **Any two same-named bindings in one function break the IR text backend.**
    Locals are named `%lv_<name>` per *name* rather than per *binding*
    (`asg_push` in codegen.c), so they collide and it refuses to assemble. This
    covers nested *and* sequential same-name loops — which the loop-variable
    leak makes easy to write.
  - **`push` to the list being iterated OOM-kills both native backends**
    (exit 137). Their for-in never snapshots the iteration length, so a growing
    list means the loop never ends. The interpreter is correct. This is the only
    gap in the spec that does not merely refuse but takes the process down.

16 new assertions in `tests/smoke.c` (179 total), plus a new `reject_syntax`
helper for constructs that must not parse at all (struct methods). The loop
cases that both backends *can* run went into `tests/native-consistency.lume`;
the two broken ones are excluded with a comment saying why.

  17 assertions in `tests/smoke.c` pin those (163 total at that point). Two
  claims written from memory were wrong and are now corrected against the
  implementation: `put`/`push` do not return `null`, and `abs` does not
  preserve `int`.

- `docs/SPEC.md` §7.1 records three **known** backend gaps that are not
  errors — most notably that the libLLVM backend cannot type a variable
  initialised from a unary minus (`let neg = -7; print(neg)`), which is why
  that particular case lives in the smoke suite rather than the three-way
  target.

### Fixed — two native-backend codegen bugs (the §8.1 #4 / #5 gaps)

Both were found while pinning the spec and excluded from the three-way target
at the time; both are now fixed in this commit.

- **Same-named bindings broke the IR text backend.** Locals were named
  `%lv_<name>` per *name*, so two bindings sharing one name (nested *or*
  sequential same-name `for` loops — easy to write because the loop variable
  leaks past the loop) collided and the module failed to assemble. `asg_push`
  now stamps a process-wide binding counter onto the name (`%lv_a_0`,
  `%lv_a_1`), and `codegen_stmt.c` / `codegen_expr.c` emit `store`s through the
  `a->slot` returned by `asg_find` instead of re-spelling `%lv_<name>`. The
  three backends now agree on `seq_same` / `nest_same` in
  `tests/native-consistency.lume`.
- **`push` inside `for ... in` OOM-killed both native backends** (exit 137).
  Their for-in re-read `len(list)` every iteration, so a `push` in the body
  grew the bound forever. Both `cg_for_in` emitters now snapshot the length
  into a dedicated alloca before the loop and load that snapshot in the
  condition, matching the interpreter (which captures `list.count` at loop
  entry). `tests/native-consistency.lume`'s `pt` case now visits only the
  original three elements instead of spinning.

### Fixed — build: guard OpenSSL includes and SSL calls behind HAVE_OPENSSL

`<openssl/err.h>` was included unconditionally, so a machine without
`libssl-dev` (e.g. a bare Debian) failed to compile. It now lives inside the
`HAVE_OPENSSL` guard, an opaque `SSL` typedef is provided for the no-OpenSSL
path so `Conn.ssl` still compiles, and the `SSL_write` / `SSL_read` /
`SSL_free` calls are wrapped in the same guard.

### Changed — the tree itself is named lume-core

- **The directory is now `lume-core`** (previously `lume-lang`).
  The artifact, the PATH entry and the package name had already become
  `lume-core`, so the tree, its binary and its tarball went by two different
  names and every doc had to spell out which was which. `core` also reads
  truer than `lang` while there is no spec, no tag and a thin standard
  library: this is the language's reference core, not a finished language.
  It also settles the submodule name in advance, should the tree ever be
  nested under the host.
- **Everything was rebuilt with `make -B`.** `Makefile` bakes `$(CURDIR)` into
  `-DLUME_RT_SRC="$(CURDIR)/src/rt.c"`, so a plain `make` leaves binaries
  pointing at a `.../lume-lang/src/rt.c` that no longer exists — the paths sit
  in the DWARF of all 33 `build-asan/*.o` and in both `smoke-bin` targets.
  This also caught a stale `bin/lume-asan` surviving from the previous rename,
  and the PATH binary was reinstalled for the same reason.

### Added — a real release path

- **The artifact has its own name.** `make` now links **`bin/lume-core`**
  (previously `bin/lume`, as in the host tree). Two trees that both emit
  `bin/lume` on one machine could not be told apart — that is how a stale PATH
  binary ended up answering for a fresh tree once already. The sanitizer build
  follows suit: `bin/lume-core-asan`. Only the link line changed, so a plain
  `make` suffices (`make -B` is for directory moves / macro changes, not this).
- **`make pack`.** There was previously *no* packaging target and `.gitignore`
  ignored `/bin/`, so "ship a language build" meant a hand `cp` with no manifest
  and no way to reproduce the bytes. `make pack` now writes
  `dist/lume-core-<os>-<arch>.tar.gz` with the binary plus `README.md` /
  `README.zh.md` / `CHANGELOG.md`. Override the name with `make pack PKG_NAME=…`.

### Added — Windows / mingw-w64 native port

- **lume-core now builds as a native Windows executable** under MSYS2 /
  mingw-w64 (a `.github/workflows/windows.yml` CI job compiles and tests it on
  `windows-latest`). The five platform-specific spots are guarded with
  `#ifdef _WIN32` shims rather than dropping the platform:
  - `--watch` (dev hot reload) is compiled out — it depends on `fork` / `exec`
    / `kqueue`, which Windows lacks; passing `--watch` prints an error and
    exits instead of crashing.
  - `mkdir` / `flock` map to `_mkdir` / `LockFileEx`; `realpath` maps to
    `_fullpath`.
  - Outbound HTTP (`http_get` / `http_post` / …) is **opted out** on Windows:
    `src/builtins_http.c` is excluded from the build and `LUME_HAS_HTTP=0` is
    compiled in, so the `b_http_*` wrappers bind to `native_http_unavailable`
    stubs in `builtins.c` (they still type-check, but fail at runtime with a
    clear message). Winsock wiring is not wired up in this first port.
  - `Makefile` detects Windows via `uname -s` (`MINGW*` / `MSYS*` / `CYGWIN*`)
    and sets `PKG_OS := windows`; a `make pack` on Windows therefore names the
    tarball `lume-core-windows-<arch>`.
- **Fixed a latent break exposed by the rename.** `tests/native_backends.sh`
  defaulted its compiler to `bin/lume` and `make native-consistency` never
  passed `LUME_BIN`, so the leg died on `bin/lume missing — run make first`
  while looking like "you forgot to run make". The Makefile now injects
  `LUME_BIN=./$(TARGET)` (what the `asan` leg already did), and the script's
  default follows the artifact name.
- **`make packcheck`.** The tarball was leaking the build machine, in two
  copies: `CFLAGS` keeps `-g`, so DWARF records the working directory, *and*
  the Makefile passes `-DLUME_RT_SRC="$(CURDIR)/src/rt.c"`, which bakes the
  same path into `.rodata` as a string literal. `strip` only removes the
  first. `make pack` now removes both (relink with a package-relative
  runtime path, then strip) and `packcheck` greps the finished tarball, so a
  future change cannot quietly re-introduce either one.
- **`make treecheck`** (also part of `make test`). `packcheck` only ever
  looked at the tarball, and a packed binary is stripped and relinked first,
  so it structurally cannot see an *unstripped* build product — and two
  `backups/lume-core.bak-*` blobs (each holding the compile path 65 times,
  as DWARF) were committed while every guard stayed green, because
  `.gitignore` never covered them. `scripts/check-tree-privacy.sh` closes
  that gap by scanning the blobs reachable from HEAD, which is the question
  the pack guard cannot ask. Those two blobs are now untracked (moved to
  `~/.lume-core-backups/`, outside any repo) and `/backups/` is ignored.
  `--history` additionally walks the object database; it stays red until the
  repo is pushed and rewritten, which is deliberate. Note that the guard
  flags prose too, so comments must write `/Users/<user>/...` in placeholder
  form — it failed on its own header the first time it ran.
- **`LUME_HAS_HTTP` gates the `http_get` registration.** The builtin lives in
  `builtins_http.c`, which not every downstream compiles. A downstream that
  lacks it can now pass `-DLUME_HAS_HTTP=0` and take this `interp.c` as-is
  instead of pinning its own copy.

### Changed — this tree is the host-independent standalone compiler

`lume-core` starts as a two-file research sketch and now carries
the language itself (moved over **without** the host's history, on top of the
existing `594648b` initial commit). The host tree `lume` keeps
the `agent-httpd` embedding and is untouched; this fork is the tree that owns
the language from here on, and it links **libc + optional libLLVM only** — no
HTTP server, no agent runtime, no Docker, no submodules:

- **agent-httpd is gone.** `src/bridge.c`, `src/iquest.{c,h}` and
  `src/builtins_sql.c` (the one builtin file that talked to the host's
  `db_layer.h`) are not carried over. The `AH_LIB` / `AH_INC` lines, the
  `agent-httpd` gitlink and `-lsqlite3` are out of the `Makefile`; so are every
  demo/server/container target (`dev`, `invest`, `demo-sqlite`, `query-demo`,
  `modules`, `abac`, `react-ssr`, `hub`, `run`, `ui`, `vsix`, `image`, …) and
  the `docker`/compose frontend layers. `bin/lume-core` is ~270 KB here against
  ~1.7–2 MB in the host tree — the difference is `libagenthttpd.a`.
- **`src/sbuf.h` is a fork-local stand-in for the `sbuf` half of the host's
  `minijson.h`.** Same contract on the append side (`p` is NULL before the
  first append, the buffer is always NUL-terminated, `oom` latches): the fork
  cannot include a JSON library it does not have. `lume.h` includes it, so
  `vdom.c` / `value.c` / `interp.c` keep working through `lume.h`.
- **`src/bridge_stub.c` replaces the bridge.** `bridge_init` is a no-op,
  `bridge_define_route` / `bridge_define_tool` record the DSL's route/tool into
  the VM's own tables (the same GC roots the host bridge filled), and
  `bridge_run` prints that this tree has no agent-httpd service and
  `exit(2)` — it must fail loudly, not return, or a script that calls `run()`
  would look like it had served something.
- **Tools/skills discovery is a fork-local, empty registry** in
  `src/builtins_catalog.c` (`tools_count`/`tools_get`/`skills_count`/
  `skills_get`, same names and semantics as the host's, plus
  `tool_register`/`skill_register` for later use). Discovery builtins
  `tools()` / `skills()` / `catalog()` therefore return an empty list instead
  of the host's table — kept on purpose so the language surface has no holes,
  the functions exist and behave, they just have nothing to enumerate.
- **`tests/smoke.c` drops the `sql_query`/`sql_write` block** and the
  `tools: registry enumerates …` / `skills: index enumeration includes the
  scratch skill` cases: both seeded from the host runtime
  (`skills_init()` + `SQLITE_DB`), which this tree cannot provide. 106 checks,
  0 failures.
- **`docs/` was rewritten to the fork's shape** (`ARCHITECTURE.md`,
  `DEVELOPMENT.md`, `NATIVE.md` no longer describe the embedded host runtime;
  the server/frontend/iquest chapters are gone).

Everything the guards protect still works here, unchanged: `make test` runs
backend parity (28 `N_*` labels, read from both sides), `tests/native_backends.sh`
(interp / text / llvm three-way), `native-consistency`, `native`,
`native-text`; `make asan` is clean.

### Added

- **The other four HTTP verbs.** `http_post` / `http_put` / `http_patch` /
  `http_delete` now sit beside `http_get`, all five with the same shape —
  `verb(url, opts) -> { ok, status, body, err }` — so a script that writes
  needs a different call and not a different error handling. They share one
  implementation (`http_call()` in `src/builtins_http.c`); what differs is the
  verb and whether the call may carry a body: `post` / `put` / `patch` read
  `opts.body` (a string, capped at 1 MiB) and emit `Content-Length`, the
  others do not take a body at all. Every gate the first verb introduced
  covers all five — the SSRF check, the proxy chain, `--no-net`, the per-hop
  redirect re-check, the timeout.
  `typecheck.c`'s name table lists them, which is what makes the type checker
  accept them; a verb added without that entry compiles and then fails on the
  first call.
- **Eight offline cases pin the malformed-URL branch** all five verbs share.
  `"not a url"`, `""`, `"http://"` and a non-HTTP scheme each answer with
  `ok: false` and a message naming the URL, on every verb — reachable without
  a socket, so the suite holds on a host with no network. Three of the eight
  assert the exact message; the rest assert the `ok:false` shape only, so a
  wording change reports a failure instead of a red build.

### Fixed

- `resolve_redirect()` dropped a **root-relative `Location`**. The
  "same scheme and host, new path" branch took the first `/` of the base as
  the separator, but that is the *second* slash of `http://`, so it rebuilt
  `http:/final` and threw it away — a `Location: /anything` hop never
  followed, with no diagnostic, on `http_get` and on every verb since. The
  host boundary is now located after `//`. Covered: a `POST` that answers
  `301` with a root-relative `Location` now reaches the target and comes back
  `200`.
- A request whose caller supplied `Content-Length` in `headers` sent it
  **twice** — once by the caller, once by the automatic emitter — which a
  server may read as request smuggling. The automatic header now only appears
  when the caller has not set it.
- `obj_string()` was declared `const char *` although the bytes it returns are
  inline in the object and writable, which forced every caller that releases
  or reinterprets them to cast the const away first. One of those casts was
  `memcpy()` from `as.str.data`, which is always `NULL` — the string body
  lives at `obj_string(o)`, so `http_call()` dereferenced null on its first
  `http_post` and died with SIGSEGV before ASan was brought in. The
  declaration is `char *` now, matching the object layout, and the two casts
  it had been provoking are gone.
- `files()` collected its `strdup()`ed names into a `const char *[]`, so
  releasing them needed `free((void *)…)`. They are `char *[]` now.

### Changed

- **`tests/smoke.c`: 120 → 128 checks**, and the three counts in
  `README.md` / `docs/DEVELOPMENT.md` follow (they said 110/120 while the
  binary printed 128 — a stale number in a green build is a worse signal than
  no number). `make test` and `make asan` are clean; the sanitizer build
  still reports `SUMMARY: 0 byte`.

### Added

- **`make lint`.** The project's own `CFLAGS` stop at `-Wall -Wextra`, and
  `src/rt.c` is not even compiled with warnings — `src/backend.c` shells out
  to a bare `cc -O2 -c` to build it, so that file's signatures have never
  been checked against anything. `make lint` now runs `-fsyntax-only` over
  `rt.c` plus every source but the optional `llvm_codegen.c` with a stricter
  set (the project flags plus `-Wshadow -Wstrict-prototypes`): 32 files,
  clean today. The two exclusions are deliberate — `rt.c` sits outside the
  normal build, `llvm_codegen.c` needs the LLVM headers.
- The flags carry **`-Werror`**, which is the point and not a matter of
  taste: `cc` exits 0 when it has only printed warnings (`cc -fsyntax-only
  -Wall` on a file with one unused variable returns 0), so a lint target
  without `-Werror` stays green no matter what accumulates. Checked both
  ways — a clean tree exits 0, and injecting one warning makes the target
  fail with `Error 1`.

### Fixed

- **Two more field declarations were lying about ownership.** `Node`'s
  `lit.text` was `const char *` with a comment saying it points into the
  source buffer and is never owned; the only place it is ever assigned is
  `parser_expr.c`, from a `strdup`, and `parser.c` frees it — so the type
  forced `free((char *)…)` and the comment was simply wrong. `VM.load_stack`
  was `char **` although it only ever holds a `const char *` path, which
  needed a cast at its one assignment. Both are honest types now and the
  casts that depended on them are gone; `node_free_own()` and the import
  cycle check behave the same.

### Added

- **`http_get(url, opts) -> { ok, status, body, err }`** (`src/builtins_http.c`):
  the outbound HTTP the host tree could only do from inside `agent-httpd`. Raw
  sockets, no libcurl, so the builder stays at "libc + optional libLLVM +
  optional libssl":
  - **SSRF gate is on by default** — loopback, `localhost`, link-local
    (`169.254/16`), RFC1918, CGNAT and friends are refused *before* any socket
    is opened; `http://ok@127.0.0.1/` (real target hidden in userinfo) is
    refused too; names are resolved and every returned IP is checked, so a
    Round-Robin answer gets no second chance. `allow_private: true` opts out.
  - **Proxy follows the environment**: `LUME_HTTP_PROXY` → `https_proxy` /
    `http_proxy` → `HTTPS_PROXY` / `HTTP_PROXY`; `https://` targets get a
    `CONNECT` tunnel and then a verified handshake (SNI set, system CAs).
  - Redirects are followed up to 5 hops, re-checked at every hop; body is
    capped (1 MiB default, `max_bytes`), everything is bounded by a `timeout`
    **in seconds** (default 10, cap 60) that covers the whole request.
  - The request always says `Accept-Encoding: identity` — this build does not
    decompress, so anything else turns the body into binary.
  - `--no-net` / `LUME_NO_NET=1` is the master switch: no packet leaves.
  Example: `examples/http-get.lume`.
- OpenSSL is now a *detected* optional dependency (`HAVE_OPENSSL`): the
  `Makefile` tries `pkg-config` and falls back to `brew --prefix openssl`
  (then `openssl@3`), and only links `-lssl -lcrypto` when
  `<prefix>/include/openssl/ssl.h` exists. Without it, `https://` targets
  return `needs libssl` instead of failing to compile.

### Fixed

- `host_resolves_private()` returned "private" whenever `getaddrinfo` produced
  *any* address — every public host was rejected as an SSRF attempt. Only a
  genuinely private answer refuses, now.
- `getaddrinfo(host, NULL, …)` never resolved an IP-literal host (the proxy
  address), and when patched to `"0"` it returned a `sin_port == 0` sockaddr,
  so `connect()` failed with `EADDRNOTAVAIL`. The service argument is now the
  real port.
- `poll()` returning `EINTR` aborted the connection wait, which looked like
  "proxy sent no CONNECT reply". `EINTR` now retries; so does the handshake.
- The CONNECT response status was read at a hardcoded offset; it now parses the
  three digits after `HTTP/x.y `, which also holds for `HTTP/1.0`.
- `body` was `free()`d twice on the success path (`exit 134`, SIGABRT). All
  releases now go through `body_done()`, which frees *and* resets, and the
  buffer is only released after the result string has copied it.
- `tls_attach` handed a relative 15000 ms to waiters that expect an absolute
  deadline, so every TLS handshake timed out immediately.
- `tests/smoke-bin` had **no build rule** after the agent-httpd detach:
  `make test` referenced it but nothing ever compiled it, so the interpreter
  unit tests ran whatever stale binary was on disk. Restored
  (`CORE_OBJS` + `build/tests`) and added four offline assertions for the
  `http_get` gates (110 tests, 0 failed).
- `examples/hello.lume` was still the host tree's server example — `server {}`
  with a `docroot`, routes, a `tool` and `run()`. `make check` only ran
  `--check` on it, so it stayed green while `lume examples/hello.lume` exited
  **2** on `run() needs the agent-httpd host build`. Rewritten as a plain
  script (function + `print` + `get()` map reads), which is also what
  `docs/LUME.md` always promised it was.

### Changed

- The text backend's 2782-line `src/codegen.c` is cut along the section
  boundaries it already had, into one tu per stage:

  | file | what it owns |
  |---|---|
  | `src/codegen.c` (+ `codegen_internal.h`) | the entry, the CG context, the container helpers, `codegen_emit_ir` |
  | `src/codegen_types.c` | `Type` -> LLVM spelling (the struct interning table) |
  | `src/codegen_expr.c` | every expression form, the `Val` helpers, the builtin table |
  | `src/codegen_scan.c` | static types of expressions; block scanning |
  | `src/codegen_sig.c` | signature inference (`codegen_infer_signatures`) |
  | `src/codegen_stmt.c` | statements, loops, function bodies |

  Pure move: no logic changed, and the verdict is that `--compile-text` on all
  14 example/test scripts produces byte-identical `.ll` (and the same messages
  on the paths that are rejected today). A function is visible through
  `codegen_internal.h` exactly when another tu calls it; everything else stays
  `static`, so the text backend still exports only `codegen_emit_ir` and
  `codegen_infer_signatures`. `scripts/check-backend-parity.sh` now reads
  `src/codegen*.c` as one side — without that a `case N_...` living in
  `codegen_stmt.c` would read as a divergence instead of a hit.

### Added

- Opt-in `--no-fs` runtime lock (also `LUME_NO_FS`, any value but `0`/`off`/
  `false`). `read_file` / `write_file` / `files` / `mkdir` / `lock_file` were
  completely unguarded on the path, so an untrusted script could exfiltrate
  exactly the credentials `env()` masks (`read_file(".env")`) — masking the
  variable and then leaving a door next to it is not a boundary. With the
  switch on those builtins fail loudly at run time instead of touching disk;
  type checking is unaffected. Off by default: the product toolchain writes
  `frameworks/autogen-pse/.env` and `.data/` from outside the cwd. See
  `docs/LUME.md` ("安全边界:解释器不是沙箱"). Four cases in `tests/smoke.c`
  plus both directions of `tests/fixtures/no-fs.lume` in `tests/run_all.sh`
  (off => it runs, on => it aborts with the guard's message) pin it down.

- `make asan` now drives `tests/run_all.sh` as its last leg, so the end-to-end
  suite runs against the sanitized binaries (see the entry further down).

- Route handlers now see `req.query` (raw query string without the `?`;
  null when absent) and `req.query_params` (URL-decoded map; a segment
  without `=` gets an empty value, repeated keys last-wins, `+` decodes
  to space).

- Tests for the 15 builtins that had none: the whole math family
  (`abs`/`sqrt`/`exp`/`log`/`ln`/`pow`/`floor`/`ceil`/`round`/`min`/`max`) plus
  `now` / `push` / `catalog` / `discovery_endpoints`. Twelve cases in
  `tests/smoke.c`, among them a new `check_err()` helper for the paths the type
  checker cannot reject — the domain guards (`sqrt(-1)`, `log(0)`,
  `abs("3")`, `min()`) only fire at run time, so they were unreachable from the
  existing `check`/`reject` pair.

- The end-to-end suite runs against the sanitized binaries: `tests/run_all.sh`
  takes `LUME_BIN` / `SMOKE_BIN` / `TOOLS_BIN`, and `LUME_SKIP_MAKE` stops it
  from rebuilding the plain ones. `make asan` never started a server, so live
  HTTP, the forked request workers and the fork/exec `--watch` reload were all
  running unsanitized. It used to be a separate opt-in target because it
  failed (below); the fix landed in the submodule, so the leg now runs inside
  `asan` and the extra target is gone — sanitized coverage of the request path
  is worth more than the minute it costs, and an opt-in that can fail is a
  place for regressions to hide.

- `editor/lume-vscode/scripts/gen-builtins.py` now covers every registry
  builtin. Entries without a `SIG` key were skipped silently, so
  `builtins.lume` stopped at 39 declarations and the math builtins could not be
  jumped to from the editor; the script now emits all 51 and still refuses to
  run when its tables disagree with the registry.

- `examples/react-ssr.lume` (:8085, `make react-ssr`): a React SSR content
  page driven by a resident node backend — the `server` block sets
  `react_socket` (`./.data/react-ssr.sock`) and the built-in HTTP engine
  FastCGI-relays `/react/*` to `bin/react-ssr-server` (built from
  `frontend/react-ssr/` TSX by `pnpm install` + `scripts/build-react-ssr.sh`;
  `make react-ssr` builds, starts the backend, then runs lume). React components render with `react-dom/server`
  `renderToString` + `StaticRouter` — `/react`, `/react/about`,
  `/react/counter` all server-render; query strings (`?name=Ada&message=hi`)
  are relayed and echoed. No CGI fork, no Lume vdom. Without the backend,
  `/react` degrades to the static `www/react/home.html` shell.

- Experimental native backend: `--compile` turns a `.lume` script into a real
  executable (typechecked AST → LLVM IR → native binary), now with a
  **libLLVM default**: when `bin/lume` was built with libLLVM, the IR is built
  through the C API (`src/llvm_codegen.c`) so LLVM verifies its shape where it
  is produced; `--compile-text` opts out and goes back to handwritten IR text
  (`src/codegen.c`) with `clang -O2`. libLLVM stays optional — the Makefile
  probes `llvm-config`, and a host without it gets a `bin/lume` whose default
  path is the text one. New targets `make native` / `make native-text` /
  `make native-llvm` / `make native-bench`, plus `examples/native-fact.lume`
  and `examples/native-bench.lume` with their expected outputs. Covered: the
  core subset — scalars, structs, functions, `if`/`while`/`for`, arithmetic and
  comparisons, and `print`/`abs`/`min`/`max`/`sqrt`/`pow`/`floor`/`ceil`/
  `round`/`str`/`int`/`float`/string `+`. `server {}`/`route`/`tool`/`run()`
  remain interpreter-only for now.

- Documented cost of the libLLVM default: `LLVMRunPasses` cannot be used from a
  pure-C TU on this libLLVM build (a minimal probe reproduces the abort for
  every pass string and every code model), so the libLLVM path runs no
  optimization pass and is one to two orders of magnitude slower than
  `--compile-text` on a loop-heavy target. Run `make native-bench` for the
  numbers.

- Cross-backend consistency test (`make native-consistency`, part of
  `make test`): `tests/native_backends.sh` compiles
  `tests/native-consistency.lume` through both IR emitters (`--compile-text`
  and `--compile-llvm`), runs each binary, diffs both against
  `tests/native-consistency.expected` and against each other. Any compiler
  output on stderr counts as a failure, so IR that clang or LLVM's verifier
  rejects does not count as "it compiled". Missing clang or a libLLVM-free
  build skips that leg instead of failing. The fixture now also covers struct
  fields (pass, return, read, write, literal and call-result) and a top-level
  statement, which is what pins the struct and entry-point fixes below.

- Static backend-parity guard (`make backend-parity`, part of `make test`):
  `scripts/check-backend-parity.sh` diffs the `case N_*` labels handled by
  `src/codegen.c` and `src/llvm_codegen.c`, so a new AST node implemented in
  only one emitter now fails the suite instead of silently falling into that
  emitter's `default:` branch. A node deliberately absent from one side goes
  in the script's `KNOWN_DIFF` list. The script also refuses to "pass" when a
  side matched no case at all, which is how a silently-empty grep used to
  look.

- `asan` leaks one knob instead of eight: the sanitizer runtime options now
  come from `ASAN_BASE_OPTS`, shared by all eight legs, so the leak policy is
  a single documented default and no future leg can quietly reintroduce the
  hardcoded flag. LeakSanitizer is on by default (`ASAN_BASE_OPTS` ships
  empty); `make asan ASAN_BASE_OPTS="detect_leaks=0"` is the way to exempt a
  single investigation. Why it used to be off, and what it cost, is recorded
  under Fixed — that reason no longer holds.

### Added

- The native backend gained the container types: list literals (`[1, 2, 3]`),
  string-keyed map literals (`{"a": 1}`), `len` / `push` / `get` / `put` /
  `keys`, `.len` / `.length` on a list, a map or a string, and `for (x in xs)`
  over a list (elements) or a map (keys, insertion order). In native code
  there is no GC and no `Value` layout, so both emitters represent a list or a
  map as a **heap object behind an opaque pointer** (`i8*`) and store tagged
  slots (`int` / `float` / `string`), picking one of the `lume_list_*` /
  `lume_map_*` helpers from the *static* type at the call site.

- `and` / `or` short-circuit in the native backends, and the result is the
  constant on the short path: `d == 0 or 10 / d > 1` is `true` even though the
  division is never evaluated. Both emitters use three blocks (short / long /
  join) because two labels make the join block be emitted twice, which clang
  rejects as a terminator in the middle of a basic block.

### Added

- The native backends now infer what the source leaves out: a parameter or a
  return type that is not annotated is resolved from the call sites and from
  the body, and the result is written back onto the AST, so both emitters read
  the same signature. `codegen_infer_signatures()` is run once by the driver
  *before* it decides which emitter to use, and both backends run it again as a
  safety net — implementing the fixed-point pass twice is how two emitters
  drift. A name gets exactly one signature: `f(1)` then `f("s")` is an error
  reported at the offending line ("argument 1 of 'f' is a string, but the
  parameter was already resolved as a int"), not a first-call-wins guess. The
  struct comparison used by the pass treats an anonymous struct as matching any
  named one, so `sq_dist({ x: 3, y: 4 })` against a `Point` parameter holds.

- `main()`'s return value is now the process exit status, on all three paths.
  Only a `main()` the *top level* calls counts: the synthesised `L_top`
  becomes int-typed and forwards that call, the C entry does
  `call i64 @L_top()` → `trunc i64 %r to i32` → `ret i32 %t`, and the
  interpreter records the same value for the entry module only (an imported
  module that happens to call `main()` is an ordinary call). A program whose
  top level never calls `main()` still exits 0. Pinned by the new exit-status
  leg of `tests/native_backends.sh`, which asks all three legs for the status
  of a `main()` returning 3 and of a program with no top-level `main()`.

- An opt-out for the optimisation pipeline itself: `LUME_NO_PASS=1` (any value)
  skips the `LLVMRunPasses` call before lowering, so the effect of the pipeline
  is measurable instead of assumed. `make native-bench` gained a `nopass-ms`
  column built on it — the llvm leg runs 9ms with the pipeline and ~215ms
  without, which is what keeps "mem2reg is really running" an observable fact
  rather than a note in a comment.
- The same opt-out as a flag rather than an environment variable: `lume
  --compile --no-pass` and `--compile-llvm --no-pass` skip the pipeline, with
  `LUME_NO_PASS=1` kept as the equivalent spelling for scripted runs (the
  `nopass-ms` column of `make native-bench` uses the flag). The switch is
  probed once per process, so it cannot leak between compiles.

### Fixed

- `--no-pass` is accepted rather than rejected by a build without libLLVM. It
  prints a note saying there is no pipeline to skip, instead of falling through
  to the usage message with status 2 — a switch that means "no pipeline here"
  should still compile. (While checking the no-libLLVM build also compiled, the
  flag pushed its way into that path, and `use_llvm` had to move inside the
  HAVE_LIBLLVM guard to stop the build warning about an unused variable.)

- A for-in loop over a list whose element type cannot be inferred — a `let xs =
  [];` that is only filled inside a loop, say — used to SEGV the compiler on the
  libLLVM leg (exit 139, no message at all). The loop variable is registered
  with whatever `for_in_elem_type` found, and when it finds nothing that NULL
  reached `LLVMBuildAlloca` in the entry block. The alloca pass now refuses to
  build a slot it has no type for and says so; `llvm_codegen_module` already
  turns `g->err` into a clean exit 1, so both emitters now print the same kind
  of diagnostic for the same source instead of one of them dying.

- Once the pipeline landed, `make native-bench`'s `run-ms` column stopped
  meaning what its name says: the target is a pure arithmetic loop, and O2 folds
  it into vector arithmetic (`<2 x i64>`, `mul i64 %n, 1000`), so 1e8 iterations
  disappear before codegen and the column only reports whether the optimiser ran
  at all — a number the two backends now agree on for the wrong reason. The new
  `nopass-ms` column is the honest signal (see above).

- An integer value handed back through a float slot used to reach clang as
  `ret double 1` — LLVM reads that as an integer constant, and the error points
  nowhere near the statement. The return statement now widens through `coerce`,
  which materialises the `sitofp` as its own instruction (`ret double sitofp
  i64 %t0 to double` is rejected outright: constexpr operands are gone), so
  `func f(v: int): float { return v; }` compiles on both emitters.

- The libLLVM backend now runs the optimisation pipeline (`default<O2>`) before
  lowering, which is the one thing the default path used to be unable to do.
  The alloca-heavy IR was emitted without mem2reg, so `make native-bench`
  reported 220ms against the text backend's ~7ms on the same loop; it is now
  5ms against 9ms, i.e. the two are in the same band again. The runner is
  `LLVMRunPasses` from `llvm-c/Transforms/PassBuilder.h`. The long note in
  `backend_llvm.c` concluding that it "aborts when used from a C-only TU" was
  wrong twice over, and both halves are recorded where the code now stands:
  the header was already included by that file (the standalone probe did not
  pull it in, so `LLVMRunPasses` compiled as an *implicit declaration*
  returning `int` and was stored into `LLVMErrorRef`, a pointer — that was the
  SIGSEGV), and it is opt level `None`, not `Default`, that dies. The stderr
  note that used to warn about the cost is gone with its premise.

- The default backend was put to the question and left alone: `--compile` still
  uses libLLVM when it is linked in. The option was to make text the default
  (the binary would come out an order of magnitude faster — the cost is all on
  the run side, compiling is even slightly cheaper) and to fall back to
  heuristics per script, both rejected: clang is already a dependency of both
  paths, so switching the default buys speed but costs the visibility of the
  optional dependency, and a per-script choice would make two machines pick
  different backends for one file. `docs/NATIVE.md` records the decision with
  the alternatives, so a later session reopens it with `make native-bench` in
  hand rather than the table quoted above.

### Unresolved

- The two SSR-relay assertions in agent-httpd's own `make test` fail on this
  machine, before and after this change: "SSR relay document carries
  Cache-Control: no-store" and "SSR relay document asks for the
  fingerprinted bundle". Both are cache/bundle-relay behaviour and unrelated
  to `status_text`, so lume's suites do not touch them.

### Changed

- The interpreter's two dispatch tables were the widest functions in the
  tree (`eval_expr` and `exec_statement`, ~300 lines each); the heavy cases
  now live in their own functions (`eval_expr_literal` / `_member` /
  `_binary` / `_call`, `exec_statement_for` / `_route` / `_verbs` / `_tool`)
  and the dispatchers are a switch of one-line calls. Behaviour is unchanged;
  the end-to-end suite, the tool registry test and the three-way native
  consistency check all still pass.

- `src/typecheck.c`: `is_builtin_name()` and the "builtins are loose" scope
  seeding each carried their own copy of the builtin name list (same names,
  different order and comments). They now share one `LUME_BUILTIN_NAMES`, so a
  new builtin only has to be added once instead of twice.

- Docs catch up with the code: `docs/ARCHITECTURE.md` now lists the five
  flags its CLI table was missing (`--compile` / `--compile-text` /
  `--compile-llvm` / `-o` / `--help`) and the gitlink (`fcb80e07`, recorded
  three different ways before), `docs/DEVELOPMENT.md` drops a duplicated
  section and its stale test counts, and `docs/LUME.md` gives the editor
  builtin file the right number of declarations.

- `make ui` / `make ui-items` chained the dependency install and the build in
  one shell line (`{ [ -d node_modules ] || pnpm install; } && pnpm run
  build`). A failed install did not stop it: pnpm ran anyway, failed on the
  missing binary, and what a reader got was a wall of module-not-found rather
  than the real cause. Both targets now give the install its own recipe line
  and exit on failure. `make test-all`'s comment also called the five legs
  `test` pulls in "the three legs" with no list; it names them now.
  `scripts/build-react-ssr.sh` likewise stopped hardcoding `:8085` in its
  header: that port is `SSR_CONTENT_PORT` overridable from the Makefile.

### Fixed

- A failing parse aborted the compiler instead of reporting itself. Any script
  that had parsed at least one statement before the error died with SIGABRT and
  no diagnostic at all — the message `lume: line N: ...` never printed, because
  the process died on the way out of `parse_program()`. Two were double frees
  against the orphan journal:

  * the failure path called `node_free(prog)`, which walks the whole partial
    tree, and then let `orphan_release_all()` free the very same nodes — every
    node the parser allocated is in that batch; `prog` is not, it is the one
    `orphan_remove()`d up front. Now the sweep is the only thing that releases
    the statements and `prog` only gives up its own shell.
  * `parse_postfix()` freed the argument node it had just built (`free(args)`)
    after moving its items array to the call, and `parse_expression()` did the
    same with the left-hand side of an assignment. Those nodes stay in the
    batch, so the sweep reached them again. They now go through the new
    `node_unjournal()` first — the matching release is the *shell* only, since
    whatever the node owned already moved to a node that outlives it
    (`node_free()` on `args` would have freed the items array a second time).

  `tests/fixtures/parse-error.lume` pins the whole contract: non-zero exit, a
  message naming line 10, and no abort.

- The libLLVM emitter did not implement `.len` on a string, so
  `print(s.len)` compiled under the interpreter and under `--compile-text` and
  failed on `--compile-llvm` with `print() cannot print this value` — a
  diagnostic on line 3 about something line 3 never did. The `.len` branch in
  `cg_member()` now covers `TY_STRING` (`lume_bi_len_s`) next to the list and
  map cases.

- Leak detection is real now instead of excused. `ASAN_BASE_OPTS` ships
  empty, so LeakSanitizer runs on every `asan` leg by default; it used to be
  pinned to `detect_leaks=0`. On CI's platform (gcc:12, Ubuntu bookworm
  arm64, 2026-10-03) every leg is clean — `SUMMARY: 0 byte(s) leaked` —
  after the compiler-side object chart was actually freed rather than
  suppressed. The baseline that did not move was
  `6091427 byte(s) leaked in 42939 allocation(s)` in the smoke binary: the
  old flag made a red CI a certainty.

  * `parser.c` keeps an orphan journal — `nalloc()` records every node and
    `parse_program()` releases the batch when it gives up — which is where a
    rejected script used to strand a half-built tree. That only works
    because `node_free()` is two passes now (`node_free_kids` /
    `node_free_own`): a sweep may already have freed the child of the node
    being swept, and walking into it is a use-after-free. Hence
    `node_free_orphan()` for the batch, which never descends.
  * `value.c`'s `gc_collect()` called `free(o)` without `obj_release(o)`,
    so every collection stranded the `gc_cstr` names and the map/env keys
    the object owned. Only the `--compile-*` legs grow a heap big enough to
    reach a collection; `--check` and both unit tests read as clean
    throughout, which is why this one hid for so long.
  * `main.c`'s `--compile-llvm` refusal returned 1 *after* `vm_init()`,
    skipping `vm_teardown` and leaking an entire VM — every builtin native,
    the globals env, the loaded module table — on a path that never
    produced a binary.
  * `codegen.c`: `val_make()` already copies its string, so the outer
    `xstrdup()` at ten call sites was a double allocation nothing could
    reach; `val_take()` takes ownership instead. `cg_free()` releases the
    signature and struct tables from one place on both exits.

  A suppression file was the alternative and is not needed: it would
  swallow every new leak and rot with the code it names.

  The platform asymmetry is unchanged and still worth knowing: on macOS
  LeakSanitizer does not exist, so `make asan` cannot prove leaks clean
  locally — it only proves UB and out-of-bounds clean. CI (ubuntu-latest,
  `make -j4 asan`) is where a new leak will surface.

- `codegen.c` freed the synthetic `top` node along with the pass-2 arrays it
  shares (`fns` / `tops`), which is before the entry point reads it: `if
  (top_fn)` then tested freed memory, and `main()` stopped emitting
  `call void @L_top()`. The result was a program that compiled, linked,
  exited 0 and printed nothing — `make test` caught it, because the
  cross-backend consistency check diffs every leg against
  `tests/native-consistency.expected`; `make asan` did not, because its
  `--compile-*` legs only looked at the exit code. The node is now released
  after the entry point has read it, and the consistency check itself runs
  inside `make asan` as well (through `LUME_BIN`, the same env knob the
  e2e leg already takes), so a backend that is leak-clean and wrong fails
  there too instead of only on the plain build.

- `set_error_response` (agent-httpd) no longer copies into
  `response->status_text` from that same field: three call sites — the
  keep-alive fill in `http.c`, `fast_serve` in `event.c` and the FastCGI path
  — hand the field in as the `status_text` argument, so the `strncpy` had
  src == dst, UB the plain build gets away with and ASan rejects as
  `strncpy-param-overlap` (this ASan build has no flag for that check). The
  new `copy_status_text` memmoves, which tolerates the overlap, and writes the
  terminator itself — the old `strncpy(..., sizeof - 1)` never did, so a phrase
  long enough to fill the 64-byte field left it unterminated. That is what
  let the sanitized e2e leg abort on the first 404; with the gitlink bumped,
  `make asan` drives the live suite and passes.

- `/api/reports/<name>` read the target path with `stat()`, which follows
  symlinks: a link planted in the reports directory (pointing at `/etc/passwd`
  or a dotfile) satisfied the `S_ISREG` check and was returned through the API.
  It is now `lstat()`, and `S_ISLNK` is refused. `tests/run_all.sh` plants such
  a link and asserts a 404, so the hole cannot come back unnoticed.

- Makefile: `make test-all` silently ran a weaker suite than `make test` (the
  `backend-parity` / `crypt-test` / `native-consistency` legs were missing),
  `make asan` never exercised the two IR emitters under a sanitizer (no
  `--compile-*` leg), `tests/native_backends.sh` could only ever be driven by
  the plain binary (`TARGET` was hardcoded, so the sanitized legs could not
  reuse it), and `make native-bench` used BSD-only `stat -f%z`, which fails on
  Linux.

- `tests/native_backends.sh`: `curl … | grep -q` in the e2e leg of
  `tests/run_all.sh` closed the pipe early and the shell reported the
  `curl` as failing with SIGPIPE (exit 141) under `pipefail`, which read as
  "React bundle marker missing"; the body is now written to a file first.
  Its process check matched `bin/lume` only, so the sanitized build — which
  runs `bin/lume-asan` — never found "any server processes".

- `src/loader.c`: silenced the last `-Wextra` warning in the tree.

- `--compile-llvm` on a build without libLLVM used to fall through to the text
  backend silently, behind a note on stderr: the caller got a binary from an
  emitter it did not ask for. It now exits 1 with a message pointing at
  `--compile-text` / `LLVM_CONFIG=`.

- The `llvm-config` probe no longer reports success for a path that does not
  work. `HAVE_LLVM` used to be "the path is non-empty", so a stale
  `/opt/homebrew/opt/llvm/...` symlink (or a hand-passed `LLVM_CONFIG`)
  produced a hard `fatal error: 'llvm-c/Core.h' file not found` instead of the
  documented text-backend fallback. The probe now asks for `--version`.

- A build without libLLVM did not build at all: `main.c` called
  `backend_llvm_native()` without a declaration, which the compiler rejects.
  The whole libLLVM branch is now behind `#ifdef HAVE_LIBLLVM`, which is what
  makes "optional libLLVM" true rather than aspirational.

- The libLLVM backend gave a `void`-returning call a name (`%t = call void
  @L_top()`), which the verifier rejects with "Instruction has a name, but
  provides a void value". A void call now gets an *empty* name instead: `NULL`
  is not an option on this libLLVM build (the C API turns the name into a
  `Twine` and dereferences it, so a script with any top-level statement
  segfaulted the compiler), and `"c"` is exactly the malformed one the verifier
  complained about.

- Struct field access. It was known-broken on the libLLVM backend and now
  works on both: (1) the field `getelementptr` was spelled with a struct type
  recovered from the pointer, which on LLVM 23's opaque pointers yields `half`
  and is rejected outright — the struct type now comes from the frontend;
  (2) a struct *value* (a literal, a call that returns one) had no address, so
  `f().x` indexed the aggregate as if it held a pointer — a `struct_addr()`
  helper now slots such a value before indexing it; (3) `p.x = e` as a bare
  statement had no `N_ASSIGN_MEMBER` case in either backend's `cg_expr`, and
  both read `n->as.member.type` off a union member that does not exist there.

- The libLLVM backend segfaulted on any script with a top-level statement
  (`run();`, `let x: int = f();`): the C entry point's `call void @L_top()`
  passed `NULL` as the call's name to `LLVMBuildCall2`, which crashes on this
  libLLVM build. See the previous entry.

- Route handler lookup now matches the path with the query string stripped
  (the framework already dispatched on the stripped path, but the DSL shim
  compared the full URI, so any `/echo?a=1` request fell through to a 404).

- Call-argument lists now accept a trailing comma (`f(a, b,)`), matching
  list and map literals; previously the extra comma made the parser try to
  parse the closing paren as another expression.

- Fix locals declared inside a nested block in both native backends:
  `scan_stmt` fell through to `default` for block nodes, so a `let` in any
  `if`/`while`/`for` body was never registered in the codegen locals table —
  `--check` passed while `--compile` failed with `bad operands` /
  `unknown variable` for a variable that is plainly in scope.

- Fix a dropped call result in the libLLVM backend: the return value of
  `LLVMBuildCall2` was not captured and codegen fell back to `LLVMGetUndef`,
  emitting `mul i64 %v1, undef`. `LLVMVerifyModule` accepted it, so the wrong
  answer only showed up at runtime.

- `tests/native_backends.sh` advertised three legs but only compared the two IR
  emitters: the interpreter never ran, so a backend that agreed with the text
  backend while disagreeing with the language itself still passed. The
  interpreter is now the first leg of the comparison and every pair of legs is
  diffed against each other, so "three-way consistency" no longer reduces to a
  two-way one. The interpreter's cosmetic `note: script completed without
  run()` line is stripped before the diff; anything else it writes to stderr is
  a failure like any other leg's.

- String concatenation in `eval_expr_binary` never checked its `malloc`, and
  the very next lines write `buf[total] = '\0'` — on a NULL return that is a
  null write. It now reports out of memory instead.

- Two guards in `tests/native_backends.sh` were decoration, not guards. The
  `[ ${#RAN[@]:-0} -ge 2 ]` leg-count check is not an expansion bash accepts:
  the shell rejected it with `bad substitution`, so the check never ran and the
  one-leg case passed having compared nothing (missing clang and no libLLVM was
  enough to get there). The length takes no `:-` default, so it is
  `${#RAN[@]}` now. The libLLVM skip branch matched the refusal text with an
  exact phrase as its only build-time signal, so rewording the refusal in
  `main.c` would have failed every build *without* libLLVM for a reason that
  has nothing to do with the code under test; the wording change is now
  reported as a skip with a note instead of a failure.

- The `asan` job in `.github/workflows/ci.yml` now uploads `lume/logs/` as an
  artifact on failure, like the `test` job already did. That matters more than
  it sounds now that LeakSanitizer is on by default and the report is one long
  block at the tail of a very long log.

- The libLLVM backend was the one leg nobody had ever run under a leak check,
  so its leaks had no reason to show: the first time LSan saw it, it reported
  `18524 byte(s) in 85 allocation(s)`. Two roots. `llvm_codegen_module` made a
  fresh `LLVMContext` per call and handed back the module alone — the context
  is not the module's to own, and the failure path disposed it while the
  success path did not, so every `--compile-llvm` stranded it together with
  everything that context holds. It is handed back through an explicit
  out-parameter now and disposed by the caller, *after* the module, which is
  the only order that is safe. The remaining `66 byte(s) in 11 allocation(s)`
  were lume's own: the signature and struct tables xstrdup the names they are
  given and only their array shells were freed, and `cg_function` never
  released its parameter-type and parameter-slot vectors. Both are zero, on
  LLVM 14 and 16.

- `HAVE_LIBLLVM` is a compile-time macro baked into `main.o`, so a build that
  had just found `llvm-config` had to rebuild *everything*: linking a fresh
  `llvm_codegen.o` against the old `main.o` yields a half-fresh binary whose
  `--compile-llvm` still answers "needs a build with libLLVM". The probe
  result is a prerequisite of every object, sanitized ones included.

- `/` was integer division in both native backends and floating-point division
  in the interpreter: `10 / 4` answered `3`-and-a-bit-wrong (`3` from `sdiv`,
  `2.5` from the interpreter) with no error to point at it. The operands are
  now widened with `sitofp` before the `fdiv`, and the result type is float in
  both emitters — the language's `/` is float division regardless of operand
  types. Pinned by three lines in `tests/native-consistency.lume`, which is
  where the drift could only ever have been caught: the fixture compares the
  interpreter against both emitters, and a wrong answer matches nothing.

- `m.len` on a map was accepted by both native backends and refused by the
  type checker, so the same script failed under `--compile` and ran under the
  interpreter. `.len` / `.length` is now a property of the container in all
  three legs: string, list, and anonymous struct (a runtime map).

- The libLLVM emitter had no notion of a forward call. IR text declares a
  symbol the moment it sees a call, but through the C API a `main` that calls
  a helper defined below it needed the symbol to exist already, and
  `LLVMAddFunction` answers by uniquing the name (`L_g.1`) — so a forward call
  either failed codegen with `print() cannot print this value` or linked with
  `Undefined symbols`. `cg_call` now creates the symbol on demand and
  `cg_function` reuses it instead of adding a second one.

- `tests/native_backends.sh` accepted the sanitizer's own stderr as the
  libLLVM refusal text. On a sanitized binary the leak summary says
  `libLLVM-14.so`, the skip branch matched it, and the script reported
  `libLLVM backend skipped` on runs that *did* have libLLVM — the libLLVM leg
  was never run under `make asan`, the one place it was added for. Sanitizer
  output is stripped from the probe now, and the suppression table ASan
  always echoes has to go as well (`print_suppressions=0`); it was being read
  as a compiler diagnostic and failing the leg for not being one.

- What the probe is a prerequisite of was a path, not a resolution. Passing a
  bare name (`make LLVM_CONFIG=llvm-config-18`, on PATH but not in the working
  directory) or one that no package has installed yet made make stop with
  "No rule to make target 'llvm-config-18'" — a harder failure than the
  half-fresh binary the prerequisite exists to prevent. The prerequisite is a
  resolved path now (an existing file first, then `command -v`), so the
  rebuild still happens and the bare name still builds.

### Changed

- `--compile` now follows the libLLVM backend when the binary has one instead of
  always taking the text path; the old behaviour is one flag away with
  `--compile-text` (and `make native-text`). `--check`/`--dump`/the interpreter
  are untouched.

- `make test` no longer requires the frontend. It used to depend on `make ui`
  (pnpm), so on a host without pnpm the whole regression died within a second,
  before the suite had run at all — the end-to-end script itself was fine. The
  React bundle is now opt-in behind `make test-all`. `tests/run_all.sh` also
  probes `/sum` after the GC-stress loop instead of counting `ps` output; the
  old count reported zero and failed the run on hosts where `ps` is not
  permitted, even with the server alive and serving.

- The native entry point no longer calls `main()` for the program. It runs the
  top level and nothing else, so `main` is an ordinary function under
  `--compile` exactly as it has always been under the interpreter: a script
  that wants `main()` to run calls it from the top level, in source order.
  The entry used to run `main` *after* the top level, which ran it twice for
  any program whose top level called it (the interpreter ran it once) and ran
  it where the interpreter printed "script completed without run()".
  `examples/native-fact.lume` and `examples/native-bench.lume` now end with
  `main();`. Consequence: `main()`'s return value is no longer the process
  exit code; the native binary always exits 0.

- `tests/run_all.sh` asserts on the two frontend build products (`/app.css`
  and `/invest/app.js`) that `git` does not track — `.gitignore` ignores
  `/www/**/*.css` and `/www/**/*.js` and only `make ui` produces them. On a
  cold checkout, which is what CI gets, they are simply absent and the static
  handler answers 404, so the suite's first red on a fresh clone was about a
  file no one had built. Both assertions now run when the bundle is present and
  report `skip` when it is not, so CI says what it did not exercise instead of
  claiming green.

- `tests/run_all.sh` grew a case for the iquest cross-origin guard
  (`src/iquest.c`, `origin_ok`). `/api/reports` and `/api/settings` are
  registered in C, not from any `.lume` source, so nothing ever called them
  and nothing asserted that a cross-origin request is rejected. The probe was
  run before the guard assertions on purpose: if even a bare request were
  refused, every 403 below would prove nothing.

### Fixed

- `tests/run_all.sh` had a `pkill` to reap the `--watch` service that could
  never match anything: the process is started as `./bin/lume --watch <script>`,
  and the pattern it searched for put the script path immediately after the
  binary, with `--watch` in between. Only the port-based cleanup trap had ever
  done the work; the `pkill` line pretended otherwise.

- `tests/run_all.sh` used one fixed `/tmp` path per service and fixed ports
  8996/8997/8999, so a second suite (or a stale instance from an interrupted
  run) could collide with it. The scripts now come from `mktemp` and each port
  is picked by probing for a free loopback port, falling back to the old fixed
  numbers where `lsof` is unavailable.

- `examples/native-fact.lume` and `examples/native-bench.lume` were not in
  `EXAMPLES`, so `make check` and `make asan` type-checked every other script
  but not the two that exercise the `--compile-*` emitters. They are in now.
  `Makefile`'s `.PHONY` was also missing 18 targets, including the whole
  `native-*`/`crypt-test`/`modules-*` set.

### Changed

- Documentation corrections, all found by reading the docs against the code:
  `docs/DEVELOPMENT.md` counted the smoke tests as "53 check + 11 reject"
  (they are 78 + 15, plus 7 module cases) and pointed at
  `scripts/gen-builtins.py`, which lives at
  `editor/lume-vscode/scripts/gen-builtins.py`; `docs/ARCHITECTURE.md` said
  `make invest` allows 11 tools when `INVEST_TOOLS` lists 14 (the three
  `sql_*` read channels were missing); `docs/LUME.md` still documented
  `mcps()` as returning `null` for a missing catalog, but `tests/smoke.c`
  pins it returning an empty list — `null` is what made the hub pages throw
  on `data.mcps.length`. The same file's builtin table was missing the whole
  numeric family (`abs`/`sqrt`/`exp`/`log`/`ln`/`pow`/`floor`/`ceil`/`round`/
  `min`/`max`) along with `push`/`put`/`replace`/`strftime`/`try`; they are
  documented now, with the shapes the implementations actually have —
  numeric builtins accept only real numbers and always return float,
  `push`/`put` return the container itself, `strftime` takes the format
  first, and `try` takes a function and hands back `{ ok, err }`.

### Added — the privacy guard can now ask the remote

- **`scripts/check-tree-privacy.sh --remote <sha> [<sha>...]`.** A force-push
  only makes a leaked blob *unreachable*; GitHub keeps it readable in its
  object database until its own GC runs, and there is no probe that separates
  "gone" from "private repo" — an unauthenticated request answers 404 for both,
  which is a false negative, not a clean verdict. The new mode asks with a
  token and looks at `has("content")`: every probe gone is rc=0 ("may flip
  back to public"), any probe still present is rc=1 ("stay private"), and a
  probe that cannot be read downgrades to a warning **and still fails**, so
  "could not tell" is never read as "clean". It pre-flights
  `gh api repos/<owner>/<repo>` first, so a dead `gh` fails loudly instead of
  being mistaken for a passing check.

### Fixed — the filesystem unit test depended on the working directory

- `tests/smoke.c` probed `files("docs")` and `read_file("docs/LUME.md")`,
  which pinned the case to the repository root: started from anywhere else the
  listing is empty and the suite reported "128 tests, 1 failed" even though
  the builtins were fine. CI stayed green only because it runs from the
  checkout root. The fixture is now built under `/tmp/lume-smoke-files` (the
  way the other filesystem cases already do) and addressed by absolute path,
  so the verdict holds from any cwd — verified from the repo root, from
  `tests/`, and from `/tmp`.
- `.gitignore` ignored `/.data/` but not `tests/.data/`, which `smoke.c`
  leaves behind whenever it runs from anywhere but the root, so `git status`
  grew a stray untracked directory right after a test run.

### Changed — the README no longer claims the host tree's capabilities

- `## SQLite support` and `## Text2SQL` read as features of this tree while
  both in fact describe the host `lume` tree. The warnings were already there,
  but the headings themselves carried the wrong claim. They are now
  `## SQLite support (host tree only — not in this one)` and
  `## Text2SQL (host tree only — not in this one)`.
- `README.zh.md` gained the Chinese versions of `## Containers`,
  `## SQLite support` and `## Text2SQL`, so the two READMEs carry the same
  sections again.

### Fixed — the Linux CI legs, which had never passed

- **`--compile-llvm` asked for a large code model on a PIE link.** On x86-64 a
  large code model cannot be combined with PIC, so the backend fell back to
  absolute addressing and the relocations landed in the read-only text section.
  GNU ld says so —
  `warning: relocation in read-only section '.ltext'` plus
  `warning: creating DT_TEXTREL in a PIE` — and `tests/native_backends.sh`
  reads *any* stderr from an emitter as a failed emit, so `test (ubuntu-latest)`
  and `asan (ubuntu)` went red on objects that linked and ran correctly. ld64
  is silent, which is why `test (macos-latest)` and every local run stayed
  green on the same source. `make_target_machine` now asks for
  `LLVMRelocPIC` + `LLVMCodeModelDefault`: PIC because clang links that object
  into a PIE by default on Linux, so a static relocation model would be the
  wrong answer even without the warning.
- **`make pack` shelled out to `strip -u -r`, which is an ld64 spelling.**
  GNU binutils has no `-u`; it printed its usage and exited 1, so
  `pack (ubuntu)` died at the strip step and `packcheck` never ran. The flags
  are now chosen per platform — `-u -r` on darwin, `--strip-debug` elsewhere.
  Both mean "drop the DWARF that carries the build directory, keep a loadable
  binary", and `packcheck` is what proves it either way.
- The smoke-suite size quoted in `README.md` (128), `README.zh.md` (113) and
  `docs/DEVELOPMENT.md` (128) had drifted from the suite's actual 134. All
  three say 134 now, and `docs/DEVELOPMENT.md` records where the number comes
  from, since nothing tests it.

## [0.2.0] - 2026-09-25

### Security

- `env()` masks credential-named environment variables (`*API_KEY`, `*TOKEN`,
  `*SECRET`, `*PASSWORD`, `*CREDENTIAL`, case-insensitive, word-boundary
  match) from `.lume` scripts — they read as `null`. The runtime still reads
  them itself; config-like names (`HTPASSWD_FILE`, ...) are unaffected.
- Startup prints a one-time stderr WARNING when the server binds a
  non-loopback address with Basic Auth off, noting that /chat, /dsl and the
  SQL data behind them are reachable by any host that can reach the port.
- Session retention is configurable via `SESSION_TTL_DAYS` (default 30,
  `0` disables the sweep; memory.json is never pruned).
- README/README.zh.md document the privacy posture: chat + SQLite schema ride
  along to the configured `LLM_API_URL` endpoint; `.lume` files are trusted
  code (only run authored/audited scripts); data backup/deletion is
  user-managed.

### Changed

- /dsl page UI overhaul: sections now render as cards, a status badge
  shows data readiness / row count / errors, tables get styled headers,
  zebra striping, right-aligned numeric columns and monospace symbol
  cells, and the code sample sits in a proper code panel. The page's
  Tailwind utilities were previously never emitted because `dsl.tsx`
  was missing from `app.css` `@source` — tables and the bare `<pre>`
  had no styles at all; the source list now includes it.

## [0.1.2] - 2026-09-25

### Added

- `for` loops in both forms: C-style `for (init; cond; incr)` (all three
  optional) and iteration `for (x in xs)` / `for (let x in xs)` over a
  list's items or a map's keys (sorted). `for (;;)` is an infinite loop.
- `break` / `continue` in `for` and `while`; both are statically rejected
  outside a loop (typechecker tracks loop nesting, function-local).
- Collection builtins: `range(stop)` / `range(start, stop, step)`,
  `map(fn, list)`, `filter(fn, list)`, `reduce(fn, list, init)` — the fn
  forms accept named functions and lambdas and run through the shared call
  machinery (GC-rooted, `return`/`?` unwinding intact).
- Adjacent string literals merge JS-style: `"a" "b"` is `"ab"` (merged at
  parse time pre-escape, so `\n` / `\"` inside either part keep meaning
  across the join). Non-string neighbours still error as before.
- SQL builtins: `sql_query(sql[, params])` / `sql_query(path, sql[, params])`
  (read-only SELECT returning a list of row maps) and `sql_write(sql[,
  params])` / `sql_write(path, sql[, params])` (guarded INSERT / UPDATE /
  DELETE with mandatory WHERE, or CREATE TABLE for a new table; returns
  affected rows, 0 for DDL). `params` binds `?` placeholders via
  sqlite3_bind_* — values never enter the SQL text, so the guardrails see
  only the statement skeleton and injection through a parameter value is
  impossible (quotes, `;`, `--`, DDL keywords in a value are inert). The
  single-statement checks, SELECT-only read and write allow-list are shared
  with the agent chat tools via agent-httpd's exported `sqlite_query_json`
  / `sqlite_write_exec` — one guardrail implementation, no duplication. The
  default database comes from env `SQLITE_DB`; an explicit path opens any
  SQLite file (read-only for queries).
- Typecheck: un-annotated list literals may mix element types (element
  type falls back to `any`), needed for heterogeneous `?` parameter lists
  like `[3, "c"]`; annotated lists stay homogeneous.
- `sqlite-write` example grows a /dsl demo page (chat UI gains a DSL entry
  in the shared nav) and the page migrated from Lume SSR to a React
  client that fetches the `/dsl/data` JSON API.

### Changed

- Release assets are now tarballs (`lume-<os>-<arch>.tar.gz`) containing
  `bin/lume` plus the web UI (`www`, including the esbuild bundles that
  are gitignored in the repo), `examples/`, `docs/` and the READMEs —
  a bare binary alone cannot serve /chat /dsl because the docroot
  resolves `./www` from the working directory. Each tarball ships with a
  `.sha256` sidecar; `install.sh` downloads the tarball, puts the binary
  in `~/.local/bin` and the web UI/examples/docs in `~/.local/share/lume`.
- `install.sh`: installs from the tarball (needs `tar`), still honors
  `LUME_VERSION` / `LUME_PREFIX` / `LUME_SHA256` (checksum now applies to
  the tarball).

## [0.1.1] - 2026-09-25

### Added

- `--help` / `-h` CLI flag: prints usage and exits 0 (previously fell into
  the unknown-flag error path and exited 2).
- One-command installer `install.sh`
  (`curl -sSfL https://raw.githubusercontent.com/erishen/lume/main/install.sh | sh`)
  — downloads the platform binary from GitHub Releases to `~/.local/bin/lume`;
  `LUME_VERSION` / `LUME_PREFIX` / `LUME_SHA256` overrides.
- Prebuilt binaries for all four platforms (linux-x64/arm64, darwin-x64/arm64)
  as `lume-<os>-<arch>`, built by a GitHub Actions matrix and attached to the
  release on tag push; the same matrix runs on push/PR to catch cross-platform
  build failures before a tag is cut. (darwin-x64 was delayed on 0.1.1 by a
  starved macos-13 runner and shipped with 0.1.2 via cross-compilation.)

## [0.1.0] - 2026-09-24

Initial release — a self-contained agent DSL server (one C11 binary serving
static sites, JSON APIs, SSE chat, agent tools and SSR pages).

### Added

- Lume DSL: lexer/parser/type-checker/tree-walking interpreter with `el()`
  and `html()` page builders, agent-httpd bridge (HTTP, chat SSE, MCP, tools).
- Product API (`iquest`): weekly report archive + approval settings endpoint
  with whitelisted keys, same-origin CSRF guard, atomic .env write-back.
- Native SQLite: `sql_query` (read-only, physically enforced via
  `SQLITE_OPEN_READONLY`), opt-in guarded `sql_write`, `sql_tables`,
  `sql_schema` — no Python, no MCP stdio process.
- Text2SQL: live schema + data discipline injected into the chat system
  prompt (DataPulse-style describe), cached by db mtime.
- `lock_file(path, wait_ms?)` / `unlock_file()` built-ins: flock-based
  advisory lock (auto-released on process death), serializing invest ledger
  read-modify-write across workers.
- `write_file` is atomic: payload goes to a sibling `.tmp.<pid>` file renamed
  over the target; created files are `fchmod`'d 0600.
- invest weekly reports get a `YYYYMMDD_HHMM` timestamp — same-day
  regenerations no longer overwrite each other.
- Kubernetes manifests (`docker/k8s/`): invest / hub deployments with Basic
  Auth from a Kubernetes Secret.
- Six examples: demo / hello / invest / hub / lang-basics / sqlite-write.
- Tooling: `make dev|invest|hub|demo-sqlite|test|check|clean`, `make asan`
  (ASan/UBSan), `make vsix` (VS Code extension pack), `make ui` (esbuild /
  Tailwind frontend bundles).
- CI: GitHub Actions (test + asan) with agent-httpd vendored as a git
  submodule pinned by gitlink.
- Docker: two-stage image rebuilding the C binary inside a Linux container;
  compose stack for invest / hub behind Basic Auth.

### Changed

- `examples/invest.lume` and the frontend report/date handling accept the new
  timestamped report names.
- invest default tool whitelist is read-only; `sql_write` is opt-in via the
  whitelist (`HARNESS_TOOLS_ALLOW`).

### Security

- Same-origin guard covers **GET and POST** product endpoints
  (`/api/reports`, `/api/reports/*`, `/api/settings`): cross-origin browser
  reads are rejected 403 (DNS-rebinding style theft), `Origin: null`
  rejected, origin-less curl / local scripts still work.
- invest server binds `127.0.0.1` by default (loopback only); dead
  `write_file` entry removed from the invest tool allow-list; cross-border
  data disclosure banner + privacy policy added to the settings page.
- Settings endpoint redacts `env_file` and upstream URLs (`configured`/`null`),
  provider control characters rejected (400), write-back refused when
  `IQUEST_ENV_FILE` is unset.
- Portfolio ledger write path: per-process flock + atomic rename; load
  failure prints an explicit corruption warning instead of silently
  continuing with an empty ledger.
- Private data permissions: `.data` 0700 via `mkdir`, mcp config written with
  `fchmod 0600`, session files 0600, access logs never record query strings.
- Frontend has zero third-party calls; `read_file` jailed to web root; MCP
  children get LLM keys unset; sessions TTL 30 days.
