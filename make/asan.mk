# make/asan.mk — split out of the top-level Makefile on 2026-12-29.
#
# A no-op move: this file is included at the exact place its rules used
# to occupy, so target order, conditional nesting and the parse-time
# expansion of prerequisites (e.g. check's $(CHECK_UNIT_TESTS)) are
# unchanged. Target names, comments and recipes are untouched.
#
# `clean`, the ASan/UBSan build and its three gates (smoke-bin-asan, asan-
# compile, asan-corpus)

clean:
	rm -rf build build-pack bin build-asan

# --- ASan/UBSan 构建 (make asan) ------------------------------------------
# 独立构建目录 build-asan/,不污染正常 build/。检出 lume 侧代码的
# 堆/栈越界与 UB。
# 本树没有静态库的「不插桩」问题:全部对象都是这一个二进制的一部分,插桩覆盖
# 到每一处内存访问。原先 `asan-e2e` 单独存在,是因为它要覆盖 agent-httpd 的
# 静态库(宿主编译、不插桩);这条腿随 bridge/iquest 一起没迁过来,`asan` 现在
# 只跑语言侧。别因此以为「asan 绿 = 宿主侧也干净」。
# macOS clang 与 Linux gcc 均支持 -fsanitize=address,undefined。
ASAN_CFLAGS   := -fsanitize=address,undefined -fno-omit-frame-pointer
ASAN_LDFLAGS  := -fsanitize=address,undefined
# Sanitizer 运行期选项, `asan` 目标里 8 条腿共用这一处。**默认 LSan 就是开
# 的** (空值 = ASan 默认值 detect_leaks=1), 实测数字见 `asan` 目标上方。
# 想临时豁免某次排查: `make asan ASAN_BASE_OPTS="detect_leaks=0"`。
# 别去逐条删腿: 那 8 处必须同步, 漏一条那条腿就静默豁免了。
ASAN_BASE_OPTS ?=
# Exported rather than folded into ASAN_BASE_OPTS: LSan reads LSAN_OPTIONS, and
# doing it here means the flag survives without the 8 ASAN_OPTIONS call sites
# having to name a suppression file each (one of them missed it is how a leg
# silently stopped being leak-checked). Override with `make LSAN_OPTIONS=`.
# print_suppressions=0 because ASan echoes the suppression table on stderr
# whenever one is used, and tests/native_backends.sh reads stderr as compiler
# diagnostics — the table was failing the libLLVM leg for not being one.
# The suppressions= key has to live here rather than in ASAN_OPTIONS: passed
# that way it does not parse at all (LSan answers "failed to parse
# suppressions" and exits 1 even for a file holding nothing but the rule).
# This entry is load-bearing, not cosmetic: without it the libLLVM leg leaks
# one byte and fails.
LSAN_OPTIONS ?= $(if $(wildcard tests/lsan-suppressions.txt),suppressions=$(CURDIR)/tests/lsan-suppressions.txt print_suppressions=0)
export LSAN_OPTIONS
# 与主产物同款后缀, 免得 bin/lume-asan 和 bin/lume-core 混着看不出配套关系。
ASAN_TARGET   := bin/lume-core-asan
ASAN_OBJS     := $(SRCS:src/%.c=build-asan/%.o)
# Same reason as the $(OBJS) prerequisite above: swapping llvm-config in or
# changing its version changes -DHAVE_LIBLLVM, which main.o has to be rebuilt
# with. Without this the sanitized binary keeps its refusal branch and the
# libLLVM leg stays skipped under a build that does have libLLVM.
$(ASAN_OBJS): $(LLVM_CONFIG_PATH) | build-asan
ASAN_CORE_OBJS := $(filter-out build-asan/main.o, $(ASAN_OBJS))

build-asan:
	mkdir -p build-asan

build/tests:
	mkdir -p build/tests

build-asan/tests:
	mkdir -p build-asan/tests

build-asan/%.o: src/%.c src/lume.h $(INT_HDRS) Makefile | build-asan $(AH_LIB)
	@mkdir -p $(dir $@)   # 子目录型源 (compat/sha256, compat/regex) 的目录规则同 build/%.o
	$(CC) $(CFLAGS) $(ASAN_CFLAGS) -c $< -o $@

$(ASAN_TARGET): $(ASAN_OBJS) $(AH_LIB) | build-asan bin
	$(CC) $(CFLAGS) $(ASAN_CFLAGS) -o $@ $(ASAN_OBJS) $(AH_LIB) $(LDFLAGS) $(ASAN_LDFLAGS) -lm

# was missing in the agent-httpd detach: `test:` referenced tests/smoke-bin
# but nothing ever compiled it, so the interpreter unit tests kept running
# whatever stale binary happened to be on disk. Rebuilt whenever smoke.c
# changes now.
tests/smoke-bin: tests/smoke.c $(CORE_OBJS) build/tests | $(AH_LIB)
	$(CC) $(CFLAGS) -o $@ tests/smoke.c $(CORE_OBJS) $(AH_LIB) $(LDFLAGS) -lm

tests/smoke-bin-asan: tests/smoke.c $(ASAN_CORE_OBJS) build-asan/tests | $(AH_LIB)
	$(CC) $(CFLAGS) $(ASAN_CFLAGS) -o $@ tests/smoke.c $(ASAN_CORE_OBJS) $(AH_LIB) $(LDFLAGS) $(ASAN_LDFLAGS) -lm

# tests/tools-bin-asan is not carried in (same reason as tests/tools-bin).
asan: $(ASAN_TARGET) tests/smoke-bin-asan asan-compile asan-corpus
	@echo "==> ASan/UBSan: --check all examples + lang-basics direct-run + unit tests + tool dispatch"
	# LSan 现在是开着的 (ASAN_BASE_OPTS 默认为空 = ASan 默认 detect_leaks=1)。
	# 开放之前的实测基线, 2026-10-03 在 gcc:12 / Ubuntu bookworm arm64 容器里
	# 跑 LSan 全开: SUMMARY: 6091427 byte(s) leaked in 42939 allocation(s), rc=1
	# —— 也就是说 CI 一放开就是稳定红, 当时只能维持 detect_leaks=0。
	#
	# 归零靠的是把编译期对象图真的补上 free, 不是 suppression。收敛过程中:
	#   - smoke: 389 字节 / 24 块 -> 262 / 7 -> **0** (117 tests, 0 failed)
	#   - tools: 2500 -> **0**;  examples/*.lume --check: **0**; lang-basics: **0**
	#   - --compile-text: 222 / 32 -> **0**;  --compile-llvm: 13001 / 299 -> **0**
	# 六类腿现在都是 SUMMARY: 0 byte(s) leaked。
	# 其中三条根因值得记下来, 都不是「ck_expr 的中间 Type」那种误报:
	#   - parser.c 孤儿表: nalloc() 登记每个节点, parse_program() 放弃时整批
	#     node_free_orphan() 回收。递归下降在语句中途失败时 returns NULL, 沿途
	#     各自丢弃已经拼好的半棵树 —— `print("a" 1);` 就漏掉一个 call 节点。
	#   - node_free 拆成两趟 (kids / own) 才有孤儿表可用: 批量回收时子节点可能
	#     已被前一次回收释放, walk 进去就是 use-after-free。
	#   - value.c 的 gc_collect() 只 free(o) 不调 obj_release(), 于是每次 GC 都
	#     漏掉 Obj 内部的 gc_cstr 名与 map/env 键。只有 --compile-* 这种会反复
	#     触发 GC 的腿跑得够大能显形; --check 和单测一直绿着。
	# 另外两条: main.c 的 --compile-llvm 拒绝路径在 vm_init 之后 return 1, 漏了
	# vm_teardown (整堆); codegen_expr.c 的 val_make() 本来就 xstrdup 一次, 外面再
	# 套一层 xstrdup(name) 就是双重分配 (val_take 接手所有权 + cg_free 收尾)。
	# 剩下那条「写 suppression 豁免」的选项被否决: 代价是以后新增的泄漏被静默
	# 吞掉, suppression 自己也会随代码腐化 —— 而且真补完发现一个都不需要。
	#
	# ASAN_BASE_OPTS 是唯一开关, 别去逐条删腿: 那 8 处必须同步, 漏一条那条腿就
	# 静默豁免了。想临时豁免一次排查: make asan ASAN_BASE_OPTS="detect_leaks=0"。
	# --watch reload 走 fork+exec 子进程重启, 无累积路径, 那一维同样干净。
	#
	# 两个平台的 LSan 完全是两回事, 别混为一谈:
	#   - macOS: LSan 根本不可用 (ASan 打印 "detect_leaks is not supported on
	#     this platform"), 这条选项在这里是 no-op。别以为本地 leak 检测在跑;
	#     它从来没跑起来过, 也就没法在本地证明绿。
	#   - CI (.github/workflows/ci.yml 的 asan job 在 ubuntu-latest 跑
	#     `make -j4 asan`): LSan 可用。这正是之前那条 detect_leaks=0 唯一真正
	#     生效的地方, 现在它默认开着 —— CI 对泄漏有覆盖了, 也正是在 CI 上才会
	#     红。新增泄漏请在那边看。该 job 装了 llvm-dev, 所以 libLLVM 后端的腿
	#     是真的在跑, 不是 skip —— ubuntu-24.04 的 llvm-dev 解析到 LLVM 18
	#     (noble 上 llvm-dev = 1:18.0-59~exp2), 这条腿在 LLVM 14 / 16 / 18 上
	#     都实测过: 三后端输出互相对齐 + LSan 全开无 SUMMARY。CI 首次跑的就是 18。
	#
	# 全表只有一条 suppression (tests/lsan-suppressions.txt), 别当成「可以
	# 随手加」的口子: libLLVM 的 LLVMVerifyModule 在 LLVM 14 / 16 / 18 上都会
	# 丢一个 1 字节的空串, 那份指针 C API 不交出来, lume 侧无从释放 —— 用独立
	# 的最小 C 程序(只调 C API)复现过, 不是我们自己的分配。按函数名匹配而
	# 不是按库名, 所以 llvm_codegen.c / backend_llvm.c 自己的泄漏照样报。
	# 它是承重的: 抽掉这条, libLLVM 腿就漏这 1 字节并 fail。
	# 它经 LSAN_OPTIONS 导出, 不用去改那 8 处 ASAN_OPTIONS —— 反过来把
	# suppressions= 写进 ASAN_OPTIONS 是不认的 (LSan 直接 "failed to parse
	# suppressions" 并 exit 1, 连只有规则行的文件也一样)。
	@for f in $(EXAMPLES); do ASAN_OPTIONS=$(ASAN_BASE_OPTS) ./$(ASAN_TARGET) --check $$f || exit 1; done
	@ASAN_OPTIONS=$(ASAN_BASE_OPTS) ./$(ASAN_TARGET) examples/lang-basics.lume >/dev/null || exit 1
	# builtins_zlib.c 是本仓少见的「自己 malloc/realloc 扩容、再整体拷进 VM
	# 字符串」的代码, 正是 LSan 过去抓出六次清账通病的那一类(见 TODO.md P1/P2)。
	# 默认腿走完整流程; 带 LUME_ZLIB_MAX 的那条专门走「撞上限后 free(buf) 退出」
	# 的失败出口 —— 扩容失败与超限出口有没有漏掉 inflateEnd/free, 只有插桩腿看得见。
	@ASAN_OPTIONS=$(ASAN_BASE_OPTS) ./$(ASAN_TARGET) tests/test-zlib.lume >/dev/null || exit 1
	@ASAN_OPTIONS=$(ASAN_BASE_OPTS) LUME_ZLIB_MAX=4096 ./$(ASAN_TARGET) tests/test-zlib.lume >/dev/null || exit 1
	# Emitter / Val-ownership leak gate is delegated to the `asan-compile`
	# prerequisite (listed on the `asan:` line above): --compile-text,
	# --compile-llvm and native_backends.sh under LSan. macOS cannot run this
	# leg's leak detection (LSan unsupported); only CI's `asan` job on ubuntu
	# (and the .linux-build + Docker gcc:12 flow) can actually see leaks.
	@ASAN_OPTIONS=$(ASAN_BASE_OPTS) ./tests/smoke-bin-asan || exit 1
	# LSP bridge doc-lifetime gate (P11): initialize/open/change/switch/
	# hover/close/shutdown under LSan. didClose + exit cleanup are covered
	# here; a leaked LspDoc per uri shows up as a nonzero exit on Linux CI.
	@chmod +x tests/lsp_smoke.sh && ASAN_OPTIONS=$(ASAN_BASE_OPTS) LSP_BIN=./$(ASAN_TARGET) ./tests/lsp_smoke.sh || exit 1
	@echo "ok   ASan/UBSan all passed"

# Emitter / Val-ownership leak gate — the LSan subset of `asan` that exercises
# the two IR backends (--compile-text / --compile-llvm) and the cross-backend
# parity harness (native_backends.sh). This is the leg most likely to regress
# when codegen*.c or Val ownership is touched, and LSan only fires on Linux
# (macOS: "detect_leaks is not supported on this platform"). Mac devs must run
# this inside the .linux-build mirror + Docker gcc:12, or rely on CI's `asan`
# job. `asan` delegates its emitter checks here so they are defined in exactly
# one place (no drift between the full target and the named gate).
# 原生二进制要链的三份纯 C 密码学对象(见 backend.c 的 CRYPTO_OBJS)。backend.c
# 会在缺失时现场编译 rt.o / bridge_native_sql.o / compat regex,唯独这三份是
# "由 make all 顺带构建"的 —— 所以单独跑 asan-compile(CI 的 quick 作业就是
# 这么跑的)会走到 linking out/native-fact 才发现它们不存在。挂成前置依赖,
# 让这条门禁自带交代;它们不带 ASan 插桩,和正常构建链接进被编译程序的口径一致。
CRYPTO_OBJS := build/compat/sha256/sha256.o build/compat/sha512/sha512.o \
               build/compat/ed25519/ed25519.o

# 这三份对象既进解释器,又进 --compile-* 出来的原生二进制。Debian 系(CI 的
# gcc:13-bookworm)的 gcc 在 -c 时不默认出 PIE 兼容代码,而 backend.c 用 clang
# 链接,clang 默认又是 PIE —— 于是 bookworm 上那条腿一直停在
# "relocation R_X86_64_32S ... recompile with -fPIE"。显式 -fPIC 让对象在两种
# 链接方式下都成立,代价只有这几千行。
$(CRYPTO_OBJS): build/compat/%.o: src/compat/%.c src/lume.h $(INT_HDRS) Makefile | build
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

# 整个夹具语料在 ASan/LSan 下过一遍 --compile-text。asan-compile 只挑四个文件,
# 而 2026-12 的两处真泄漏都落在那四个之外(codegen_emit_ir 的拒绝路径 16 KB、
# main.c 签名推断失败路径 8+8+4 B), 判据只能看 sanitizer 的 stderr —— 泄漏不改
# 退出码。22 秒(229 个夹具), 挂进 `make asan`。
asan-corpus: $(ASAN_TARGET)
	@chmod +x tests/asan-corpus.sh && LUME_ASAN_BIN=./$(ASAN_TARGET) ./tests/asan-corpus.sh

asan-compile: $(ASAN_TARGET) $(CRYPTO_OBJS)
	@echo "==> ASan LSan emitter gate: --compile-text / --compile-llvm / native_backends"
	# The two IR emitters only run on --compile-*, so without this the native
	# backends (codegen.c / llvm_codegen.c) are never exercised under a
	# sanitizer at all.
	@ASAN_OPTIONS=$(ASAN_BASE_OPTS) ./$(ASAN_TARGET) --compile-text examples/native-fact.lume >/dev/null || exit 1
	# 顶层 let 表达式的表归属(preset 浅拷贝 + 发射期增长)只有 ASan/LSan 看得见:
	# 崩溃形态是 double free, 泄漏形态是整块丢失, 两者都不改变退出码。
	@ASAN_OPTIONS=$(ASAN_BASE_OPTS) ./$(ASAN_TARGET) --compile-text tests/letexpr-top-capacity.lume >/dev/null || exit 1
ifeq ($(HAVE_LLVM),1)
	@ASAN_OPTIONS=$(ASAN_BASE_OPTS) ./$(ASAN_TARGET) --compile-llvm examples/native-fact.lume >/dev/null || exit 1
	@ASAN_OPTIONS=$(ASAN_BASE_OPTS) ./$(ASAN_TARGET) --compile-llvm tests/letexpr-top-capacity.lume >/dev/null || exit 1
	@ASAN_OPTIONS=$(ASAN_BASE_OPTS) ./$(ASAN_TARGET) --compile-text tests/letexpr-top-sparse.lume >/dev/null || exit 1
endif
	# A backend can be leak-clean and still wrong in a way no exit code sees:
	# IR that compiles, links, exits 0 and prints nothing. native_backends.sh
	# diffs each leg against tests/native-consistency.expected and each pair
	# against the others, and treats any compiler diagnostic as a failure.
	@ASAN_OPTIONS=$(ASAN_BASE_OPTS) LUME_BIN=./$(ASAN_TARGET) \
		./tests/native_backends.sh || exit 1
	@echo "ok   ASan LSan emitter gate passed"
