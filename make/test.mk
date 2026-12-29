# make/test.mk — split out of the top-level Makefile on 2026-12-29.
#
# A no-op move: this file is included at the exact place its rules used
# to occupy, so target order, conditional nesting and the parse-time
# expansion of prerequisites (e.g. check's $(CHECK_UNIT_TESTS)) are
# unchanged. Target names, comments and recipes are untouched.
#
# the interpreter unit tests, the `test` aggregator, the lib/ gates and
# the per-feature parity scripts (incl. `sweep`)

# --- range: 内建 range() 三后端统一 (2026-10-14) ---
# 解释器正例 10 断言; 三后端值语义由 native-consistency 的 range 探针段覆盖。
range-test: all
	@set -e; \
	./$(TARGET) tests/range.lume > /tmp/lume-range-test.out 2>&1; \
	if ! grep -q "^PASS" /tmp/lume-range-test.out; then \
		echo "==> range interpreter tests failed:"; cat /tmp/lume-range-test.out; exit 1; fi; \
	echo "ok   range interp 10/10"; \
	./$(TARGET) --compile-text tests/range.lume > /dev/null 2>&1; \
	./out/range | grep -q "^PASS" || { echo "==> range text backend failed"; exit 1; }; \
	echo "ok   range text 10/10"; \
	./$(TARGET) --compile-llvm tests/range.lume -o /dev/null > /tmp/lume-range-llvm.log 2>&1 || true; \
	if grep -q "needs a build with libLLVM" /tmp/lume-range-llvm.log; then \
		echo "ok   range: libLLVM backend skipped (no libLLVM)"; exit 0; fi; \
	./out/range | grep -q "^PASS" || { echo "==> range llvm backend failed"; exit 1; }; \
	echo "ok   range llvm 10/10"

localfn-test: all
	@set -e; \
	./$(TARGET) tests/localfn.lume > /tmp/lume-localfn-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-localfn-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-localfn-test.out; then \
		echo "==> localfn tests failed (rc=$$rc)"; exit 1; fi; \
	if [ $$(grep -c PASS /tmp/lume-localfn-test.out) -ne 12 ]; then \
		echo "==> localfn assertion count mismatch (expected 12)"; exit 1; fi; \
	check_bad_lf() { f=$$1; key=$$2; \
	  rc=0; ./$(TARGET) --check tests/localfn-bad/$$f.lume > /tmp/lume-localfn-bad.out 2>&1 || rc=$$?; \
	  if [ $$rc -eq 0 ] || ! grep -q "$$key" /tmp/lume-localfn-bad.out; then \
	    echo "==> localfn NEGATIVE $$f not rejected or wrong diag (rc=$$rc):"; cat /tmp/lume-localfn-bad.out; exit 1; fi; \
	  echo "ok   localfn-bad $$f: rejected with accurate diag"; }; \
	check_bad_lf dup-name "local function 'dup' is declared twice"; \
	check_bad_lf outside "undefined variable 'inner'"; \
	for be in text llvm; do \
	  if [ "$$be" = llvm ] && ./$(TARGET) --compile-llvm tests/localfn.lume -o /dev/null 2>&1 | grep -q "needs a build with libLLVM"; then \
	    echo "ok   localfn: libLLVM backend skipped (no libLLVM)"; continue; fi; \
	  if [ "$$be" = llvm ]; then flag=--compile-llvm; else flag=--compile-text; fi; \
	  ./$(TARGET) $$flag tests/localfn.lume -o /tmp/localfn_$$be > /dev/null 2>&1 || { echo "==> localfn $$be compile failed"; exit 1; }; \
	  /tmp/localfn_$$be > /tmp/localfn_$$be.out 2>&1; rc=$$?; \
	  if [ $$rc -ne 0 ] || grep -q FAIL /tmp/localfn_$$be.out || [ $$(grep -c PASS /tmp/localfn_$$be.out) -ne 12 ]; then \
	    echo "==> localfn $$be output mismatch (rc=$$rc):"; cat /tmp/localfn_$$be.out; exit 1; fi; \
	  echo "ok   localfn: $$be backend 12/12"; \
	done; \
	echo "==> localfn tests passed"

letexpr-test: all
	@set -e; \
	./$(TARGET) tests/letexpr.lume > /tmp/lume-letexpr-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-letexpr-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-letexpr-test.out; then \
		echo "==> letexpr tests failed (rc=$$rc)"; exit 1; fi; \
	if [ $$(grep -c PASS /tmp/lume-letexpr-test.out) -ne 12 ]; then \
		echo "==> letexpr assertion count mismatch (expected 12)"; exit 1; fi; \
	check_bad_le() { f=$$1; key=$$2; \
	  rc=0; ./$(TARGET) --check tests/letexpr-bad/$$f.lume > /tmp/lume-letexpr-bad.out 2>&1 || rc=$$?; \
	  if [ $$rc -eq 0 ] || ! grep -q "$$key" /tmp/lume-letexpr-bad.out; then \
	    echo "==> letexpr NEGATIVE $$f not rejected or wrong diag (rc=$$rc):"; cat /tmp/lume-letexpr-bad.out; exit 1; fi; \
	  echo "ok   letexpr-bad $$f: rejected with accurate diag"; }; \
	check_bad_le outside "undefined variable 'x'"; \
	check_bad_le annot-mismatch "is not assignable to the declared type"; \
	check_bad_le missing-in "needs 'in'"; \
	for be in text llvm; do \
	  if [ "$$be" = llvm ] && ./$(TARGET) --compile-llvm tests/letexpr.lume -o /dev/null 2>&1 | grep -q "needs a build with libLLVM"; then \
	    echo "ok   letexpr: libLLVM backend skipped (no libLLVM)"; continue; fi; \
	  if [ "$$be" = llvm ]; then flag=--compile-llvm; else flag=--compile-text; fi; \
	  ./$(TARGET) $$flag tests/letexpr.lume -o /tmp/letexpr_$$be > /dev/null 2>&1 || { echo "==> letexpr $$be compile failed"; exit 1; }; \
	  /tmp/letexpr_$$be > /tmp/letexpr_$$be.out 2>&1; rc=$$?; \
	  if [ $$rc -ne 0 ] || grep -q FAIL /tmp/letexpr_$$be.out || [ $$(grep -c PASS /tmp/letexpr_$$be.out) -ne 12 ]; then \
	    echo "==> letexpr $$be output mismatch (rc=$$rc):"; cat /tmp/letexpr_$$be.out; exit 1; fi; \
	  echo "ok   letexpr: $$be backend 12/12"; \
	done; \
	echo "==> letexpr tests passed"

# 顶层 let 表达式 vs L_top 预扫表的归属 —— 2026-12-13 自由 fuzz 战役抓到的
# double free: 顶层语句在 pass 1.7 被预扫成一张 locals 表, 发射 L_top 时 cg_def
# 以 preset 模式浅拷贝它(驱动侧与函数侧共用同一个 v); 顶层 let 表达式只在发射期
# asg_push, 推过容量后 xrealloc 搬走整块 -> 驱动侧还握着旧指针, 收尾 asgs_free
# 就二次释放(表为空时则是整块泄漏)。两个夹具分别钉住「刚好填满容量再来一条
# let 表达式」和「空表」两种形态, 且都对值做断言, 防止修好崩溃却错位槽位。
# 每条夹具自带 2 条 PASS; 两个后端各跑一遍, 三处(reference/text/llvm)口径一致。
letexpr-top-test: all
	@set -e; \
	for f in letexpr-top-capacity letexpr-top-sparse; do \
	  ./$(TARGET) tests/$$f.lume > /tmp/lume-$$f.out 2>&1; \
	  rc=$$?; cat /tmp/lume-$$f.out; \
	  if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-$$f.out || [ $$(grep -c PASS /tmp/lume-$$f.out) -ne 2 ]; then \
	    echo "==> $$f: reference run failed (rc=$$rc)"; exit 1; fi; \
	  for be in text llvm; do \
	    if [ "$$be" = llvm ] && ./$(TARGET) --compile-llvm tests/$$f.lume -o /dev/null 2>&1 | grep -q "needs a build with libLLVM"; then \
	      echo "ok   $$f: libLLVM backend skipped (no libLLVM)"; continue; fi; \
	    if [ "$$be" = llvm ]; then flag=--compile-llvm; else flag=--compile-text; fi; \
	    ./$(TARGET) $$flag tests/$$f.lume -o /tmp/$$f_$$be > /dev/null 2>&1 || { echo "==> $$f $$be compile failed"; exit 1; }; \
	    /tmp/$$f_$$be > /tmp/$$f_$$be.out 2>&1; rc=$$?; \
	    if [ $$rc -ne 0 ] || grep -q FAIL /tmp/$$f_$$be.out || [ $$(grep -c PASS /tmp/$$f_$$be.out) -ne 2 ]; then \
	      echo "==> $$f $$be output mismatch (rc=$$rc):"; cat /tmp/$$f_$$be.out; exit 1; fi; \
	    echo "ok   $$f: $$be backend 2/2"; \
	  done; \
	done; \
	echo "==> top-level let-expr ownership tests passed"

# P14 spawn 是 POSIX-only（pipe/fork/execvp/waitpid）；Windows 的 check lane
# 既不含 spawn-test，也不该把它塞进 make test 的依赖里。
ifeq ($(IS_WINDOWS),1)
SPAWN_TEST :=
else
SPAWN_TEST := spawn-test
endif

# P peer_* 是 POSIX-only（依赖 HTTP 出站 + 真实 socket server 做双节点往返）；
# 与 spawn-test 同理，Windows 的 check/test lane 不应把它塞进去。
ifeq ($(IS_WINDOWS),1)
PEER_TEST :=
else
PEER_TEST := peer-test
endif

# C delegate_* 是 POSIX-only（依赖 HTTP 出站 + 真实 socket executor 做往返）；
# 与 peer-test 同理，Windows 的 check/test lane 不应把它塞进去。
ifeq ($(IS_WINDOWS),1)
DELEGATE_TEST :=
else
DELEGATE_TEST := delegate-test
endif

# P17 http_stream 是 POSIX-only（python3 SSE server + localhost 连接），
# 与 spawn-test 同理：Windows 的 check lane 不应把它塞进 make test。
ifeq ($(IS_WINDOWS),1)
HTTP_STREAM_TEST :=
else
HTTP_STREAM_TEST := http-stream-test
endif

# P18 服务端 SSE 主动推送：与 HTTP_STREAM_TEST 同理，是 POSIX-only（python3
# 客户端 + localhost server）。Windows 的 check/test lane 不应把它塞进去。
ifeq ($(IS_WINDOWS),1)
SSE_TEST :=
else
SSE_TEST := sse-stream-test
endif

# HTTP/TLS 在 Windows 强制关掉（LUME_HAS_HTTP=0, builtins_http.c 不编入,
# 运行期 http_* 直接走 native_http_unavailable 桩）。任何依赖运行期 HTTP 的
# 单测在 Windows 都该跳过——与 http-stream-test 同理, 否则 make test 在 Windows
# 必红。POSIX(lume 带 HTTP) 全量照跑。
ifeq ($(IS_WINDOWS),1)
HTTP_TESTS :=
else
HTTP_TESTS := http-noproxy-test docroot-test route-cap-test serve-sigpipe-gate static-cache-test
endif

# zlib-test 断的是真压缩语义, 只在 LUME_ZLIB=1 的构建上成立: 关掉那份五个名字
# 只剩诊断 stub, 跑起来必红(Windows 默认就是那份构建)。opt-out lane 由
# unavailable-builtins-gate 断言, 与上面的 HTTP_TESTS / SPAWN_TEST 同理收窄。
ifeq ($(LUME_ZLIB),0)
ZLIB_TEST :=
else
ZLIB_TEST := zlib-test
endif

test: all backend-parity tests/smoke-bin crypt-test crypto-test nul-test arity-test builtins-test $(ZLIB_TEST) multipart-test ternary-test trailing-closure-test enum-test match2-test eq2-test tuple-test range-test localfn-test letexpr-test letexpr-top-test letpat-test interp2-test map-index-test sql-test native-consistency case-parity for-in-gc-test collection-key-parity try-parity bitops-parity print-parity ssrf-parity files-parity \
      native native-text treecheck sci-test $(SPAWN_TEST) $(PEER_TEST) $(DELEGATE_TEST) chacha20poly1305-gate $(HTTP_STREAM_TEST) $(SSE_TEST) lib-compat lib-backends lib-interp-gate std-import-gate loader-hook-test fs-fileops-parity $(HTTP_TESTS)

# `std:` 是 lib/ 的**名字**入口（`import "std:stats"`），让仓库外的程序不必按
# 相对路径跳到 ../lume-core/lib —— 那正是"每个仓各自 vendored 一份统计库"的
# 源头。这条门禁同时钉住 LUME_LIB 的优先级、越界拒绝与三后端一致，所以挂在
# make test 上：它改变的是**加载器**（三后端共用的那段），不只是某个库。
std-import-gate: all
	@bash tests/std-import.sh

# P16.1 — lib/ 必须能被旧 lume 0.12.2 加载。静态腿用块级重复 let 分析
# (CI 无 0.12 二进制时是唯一权威), 动态腿在本机找到「仍会拒绝重复
# for-init」的 0.12 基线时才真跑 import + 四个已知值。Windows lane 只跑
# make check, 不跑 POSIX-only 的 make test, 所以这里可以放心用 python3。
lib-compat:
	@python3 -S -u tests/lib-compat.py

# 这四个 *_backends.sh 以前是孤立脚本, make test 从未调用过它们 —— 改了 lib/
# 却没有任何自动门禁能证明三后端数值语义没漂移。无 libLLVM 时脚本自己降级为
# interp/text 两腿对比(仍然要求一致), 所以 CI 任何 lane 都可以挂。
# 文件操作家族(mkdir/write_file/unlink/rename/lock_file/unlock_file)的三后端
# 等价。不需要 lib/, 所以单独成目标而不是塞进 lib-backends 的库套件循环。
fs-fileops-parity: all
	@chmod +x tests/fs_fileops_backends.sh && LUME_BIN=./$(TARGET) ./tests/fs_fileops_backends.sh

# `<<` / `>>` 中缀与 shl()/shr() 内置的三后端等价。tests/bitops_backends.sh 长期
# 是孤立脚本（写了却没有任何 target 调用），LLVM 后端整块缺移位分支也就无人发现；
# 这条门禁把它接回 make test。
bitops-parity: all
	@chmod +x tests/bitops_backends.sh && LUME_BIN=./$(TARGET) ./tests/bitops_backends.sh

# 广谱对拍：把 examples/ 与 tests/ 下每个 .lume 都过三腿（interp / text / llvm），
# 只要求「stdout 逐字节一致 + 是否非零退出一致」，不知道文件本来该输出什么。
# 上面这些 *-parity 钉的是各自写的时候就想到的构造，这条网是它们的兜底 ——
# print 变参、llvm 缺移位、string+null、get() 读错槽、http 私网闸门、body 悬垂
# 全是它扫出来的（见 CHANGELOG）。
#
# 故意不进 make test / make check：它会真发网络请求（http 夹具）、单跑要几十分钟，
# 且 fs 夹具用固定临时目录，与 make test 并行会互相清目录。
# 已知会分叉的文件及其原因登记在 tests/sweep-expected.txt；新增分叉即红，
# 登记过的文件不再分叉也红（防止清单烂掉）。
#
# `--reset out/fs-fileops-tmp`：该夹具往固定目录里写，三条腿跑在同一个目录上，
# 后一腿看到的是前一腿留下的树 —— 不清就会报一条不存在的分叉（tests/
# fs_fileops_backends.sh 本来就是每腿前清一次才一致）。
sweep: all
	@python3 tools/backend-sweep.py --reset out/fs-fileops-tmp

# files() 三后端等价（单层/递归/缺目录/第二参数 truthiness）。此前只有解释器
# 有 files()，两个原生后端报 "call to unknown function 'files'"。
files-parity: all
	@chmod +x tests/files_backends.sh && LUME_BIN=./$(TARGET) ./tests/files_backends.sh

# print() 变参（解释器口径：空格分隔、行尾一个换行）在三后端逐字节一致。
print-parity: all
	@chmod +x tests/print_backends.sh && LUME_BIN=./$(TARGET) ./tests/print_backends.sh

lib-backends: all
	@for s in sci linalg optim pde ml pinn blas dist stats survival glm cmprisk samplesize agreement iptw rcs nri mixed mi robust ordinal paired psm subgroup pcor bland kmeans diag qc epi shape freq hcse complex sig graph collide; do \
	  bash tests/$${s}_backends.sh || exit 1; \
	done

# 四个信任类库（approval/domains/identity/peer）的函数签名缺参数类型标注，
# 文本/LLVM 原生后端无法编译 import（见 2026-12-21 日志），所以进不了上面的
# lib-backends 三后端对拍。这里退而求其次做解释器级语义回归：gate 造临时
# fixture + 固定 env，跑四个 *-consistency.lume；每个测试自己核对断言计数
# 并输出 "X ok N"，失败则打印 "FAIL <name>" 且计数不符。
lib-interp-gate: all
	@tmp=$$(mktemp -d); \
	trap 'rm -rf "$$tmp"' EXIT; \
	printf '%s' '{"domains":{"research":{"first":{"node":"scanner","why":"d"},"second":{"node":"blog","why":"x"}},"blog":{"first":{"node":"blog","why":"d"}},"bad":{"second":{"node":"scanner","why":"x"}}}}' > "$$tmp/domains.json"; \
	printf '%s' '{"peers":["scanner","blog","crm","scanner"],"profiles":{"scanner":{"domains":["research"],"can_review":["review_first"]}}}' > "$$tmp/peers.json"; \
	printf '%s' '{"scanner":"aabbccdd"}' > "$$tmp/pubkeys.json"; \
	mkdir -p "$$tmp/empty"; \
	out=$$(./$(TARGET) tests/approval-consistency.lume 2>&1); \
	printf '%s\n' "$$out" | grep -Fq "approval ok " || { printf '%s\n' "$$out"; exit 1; }; \
	printf '%s\n' "$$out" | tail -1; \
	out=$$(DOMAIN_REGISTRY="$$tmp/domains.json" ./$(TARGET) tests/domains-consistency.lume 2>&1); \
	printf '%s\n' "$$out" | grep -Fq "domains ok " || { printf '%s\n' "$$out"; exit 1; }; \
	printf '%s\n' "$$out" | tail -1; \
	out=$$(PEER_ROOT="test-root-123" PEERS="scanner, blog, crm" PEER_REGISTRY="$$tmp/peers.json" PEER_PUBKEYS="$$tmp/pubkeys.json" PEER_REG_DIR="$$tmp/empty" ./$(TARGET) tests/identity-consistency.lume 2>&1); \
	printf '%s\n' "$$out" | grep -Fq "identity ok " || { printf '%s\n' "$$out"; exit 1; }; \
	printf '%s\n' "$$out" | tail -1; \
	out=$$(PEER_SHARED="test-shared" PEER_NAME="test-node" PEER_SKEW_SECS=120 ./$(TARGET) tests/peer-consistency.lume 2>&1); \
	printf '%s\n' "$$out" | grep -Fq "peer ok " || { printf '%s\n' "$$out"; exit 1; }; \
	printf '%s\n' "$$out" | tail -1

# P16.2 — docroot 静态响应的 ETag / 304 / HEAD 回归。脚本自带临时 docroot
# 与独立端口 18893(docroot-test 用 18892), 因此 make -j4 test 并行不抢端口。
# Windows lane 只跑 make check, 不跑 POSIX-only 的 make test。
static-cache-test: all
	@sh tests/static-cache-test.sh

# --- 两后端 infer_node_type/str() 分派表 parity 闸门 -----------------------
# 两个原生后端是独立翻译单元，各持一份私有 infer_node_type；某个节点/类型
# kind 只加在一边 = "一边接受一边拒绝" 的静默漂移（struct-update 轮的
# N_STRUCT_UPDATE、str() 轮的 TY_STRING 都是这么进来的）。运行期三后端对拍
# 归 native-consistency 管，这里静态抓"缺 case"这一类。
case-parity:
	@bash tests/case-parity.sh
