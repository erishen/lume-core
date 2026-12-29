# make/verify.mk — split out of the top-level Makefile on 2026-12-29.
#
# A no-op move: this file is included at the exact place its rules used
# to occupy, so target order, conditional nesting and the parse-time
# expansion of prerequisites (e.g. check's $(CHECK_UNIT_TESTS)) are
# unchanged. Target names, comments and recipes are untouched.
#
# the P4 AI self-verification gate, the native-backend exercises (native-
# consistency / native-llvm / native-bench) and the two dev tooling
# targets (dump, vscode-cpp)

# --- P4 AI self-verification gate (make ai-verify) -----------------------
# Deterministic acceptance for an LLM-generated .lume program ("AI writes,
# machine verifies", TODO P4): type check + three-backend output
# equivalence (interpreter / IR-text / libLLVM, pairwise diff, any compiler
# diagnostic rejects) + the optional fuzz-driver crash leg. An AI program
# has no .expected baseline, so backend agreement IS the oracle. The LLM
# step itself lives in the host / an external CI script (scope guard: the
# core stays host-independent); this target is the machine verify half.
#   make ai-verify FILE=path/to/generated.lume
AI_VERIFY_FILE ?= examples/hello.lume
ai-verify: all
	@chmod +x scripts/verify-ai-lume.sh && LUME_BIN=./$(TARGET) ./scripts/verify-ai-lume.sh $(AI_VERIFY_FILE)

# Scripted entry point of the loop (docs/ai-verify.md): assert the
# expected verdicts over the shipped must-pass / must-reject seed sets,
# and append every counter-example to out/ai-rejects.log — the reason
# to hand back to the LLM for retry. The loop reads files only (no
# network, no LLM builtin): the host / an external producer drops
# candidates into the seed dirs (AI_PASS_DIR / AI_REJECT_DIR) and this
# target is the machine-verify half. Exit 0 all verdicts held, 1 a
# verdict was violated, 2 gate could not judge any program.
ai-verify-loop: all
	@chmod +x scripts/verify-ai-lume.sh scripts/ai-verify-loop.sh && LUME_BIN=./$(TARGET) ./scripts/ai-verify-loop.sh

# P4 producer half (docs/ai-verify.md, "Producer"): scripts/ai-gen-programs.sh
# is the scripted "prompt → .lume" stand-in for the host's LLM tool dispatch —
# a list of program intents, one template candidate per intent, each with a
# manifest row (name|expected accept|reject|prompt). scripts/ai-produce.sh
# runs every candidate through verify-ai-lume.sh and asserts the manifest
# verdict: accept → READY for tests/, reject → counter-example appended to
# out/ai-rejects.log (the LLM retry payload), anything else → violation.
# Exit 0 all verdicts held, 1 a violation, 2 the gate could not judge any
# candidate. Still no network / no LLM builtin (scope guard).
ai-produce: all
	@chmod +x scripts/ai-gen-programs.sh scripts/ai-produce.sh scripts/verify-ai-lume.sh && LUME_BIN=./$(TARGET) ./scripts/ai-produce.sh

# 两个 IR 发射器(手写文本 vs LLVM C API)的横向一致性。tests/native_backends.sh
# 跑 tests/native-consistency.lume 三种路径(解释器 / 文本 / libLLVM), 各自跟
# 基线比对, 再互比, 并且把编译器任何 stderr 都当失败 —— 让校验器抱怨的 IR 不算
# 「编译通过」。挂在 make test 上, 分叉就会被套件拦住而不是以后以错答案的形式
# 冒出来。
# LUME_BIN 必须显式注入: native_backends.sh 里那个默认值还是宿主的产物名
# bin/lume, 不传就会拿一个根本不存在的文件当编译器, 报 "bin/lume missing — run
# make first" —— 看着像没先 make, 其实是路径没对上。asan 那条腿早就这么传了,
# 这里把口径补齐; 以后再改产物名, 这条腿不会跟着哑掉。
native-consistency: all
	@chmod +x tests/native_backends.sh && LUME_BIN=./$(TARGET) ./tests/native_backends.sh

# libLLVM 后端端到端(--compile-llvm): IR 由 LLVM 的 C API 建出来, 目标文件
# 也由 LLVM 自己出。回归口径与 native 一致 —— 同一份期望基线, 两个后端都得对。
native-llvm: all
ifeq ($(HAVE_LLVM),1)
	@set -e; \
	stem=$$(basename "$(NATIVE_EX)" .lume); \
	./$(TARGET) --compile-llvm $(NATIVE_EX); \
	./out/$$stem > out/$$stem.log; \
	tr -d '\r' < out/$$stem.log > out/$$stem.norm; \
	if diff -u tests/$$stem.expected out/$$stem.norm > out/$$stem.diff; then \
	    echo "PASS native-llvm $$stem"; \
	else \
	    echo "FAIL native-llvm $$stem"; cat out/$$stem.diff; exit 1; \
	fi
else
	@echo "SKIP native-llvm: llvm-config not found (text backend still available)"; exit 0
endif

# 两个原生后端的横向对比。靶子是循环密集的 examples/native-bench.lume ——
# 局部变量都躺在 alloca 槽里,所以「能不能把 alloca 提升成寄存器」这件事
# 在这里直接表现为运行耗时(文本后端靠 clang -O2 的 mem2reg,libLLVM 后端
# 跑 LLVMRunPasses 的 default<O2>)。每一行做过输出校验,跑歪了直接 FAIL。
#
# 通了 pass 之后 run-ms 那一列基本只能说「两边都跑上了优化」,真正的哨兵是
# 最后一列 nopass-ms:它用 --no-pass 跳过 pipeline 再编一次同一份源码,
# 于是「mem2reg 到底有没有生效」又变成能看见的数字(实测 llvm 腿 6ms → 244ms)。
# 哪天 pipeline 悄悄失效,这一列会先跳起来,而 run-ms 那一列还傻乎乎地报很快。
# 列: 编译总耗时 / IR 体积 / 目标文件体积 / 可执行体积 / 运行耗时 / 无 pass 对照
# (3 次取中位)。
native-bench: all
	@set -e; \
	stem=$$(basename "$(BENCH_EX)" .lume); \
	kb() { if [ -f "$$1" ]; then echo $$(( `$(STAT_SIZE) "$$1"` / 1024 )); else echo 0; fi; }; \
	printf '%-9s %9s %8s %8s %8s %9s %10s\n' backend compile-ms ir-KiB obj-KiB bin-KiB run-ms nopass-ms; \
	for be in text llvm; do \
	    if [ "$$be" = llvm ] && [ "$(HAVE_LLVM)" != 1 ]; then \
	        printf '%-9s %9s\n' llvm "(skipped: no llvm-config)"; continue; \
	    fi; \
	    if [ "$$be" = text ]; then flag=--compile-text; else flag=--compile-llvm; fi; \
	    rm -f out/$$stem.ll out/$$stem.o out/$$stem; \
	    s=$$(date +%s%N); \
	    ./$(TARGET) $$flag "$(BENCH_EX)" >/dev/null; \
	    e=$$(date +%s%N); \
	    ./out/$$stem > out/$$stem.log; \
	    if ! diff -q tests/$$stem.expected out/$$stem.log >/dev/null; then \
	        echo "FAIL native-bench $$be"; diff -u tests/$$stem.expected out/$$stem.log; exit 1; \
	    fi; \
	    run=$$(i=0; while [ $$i -lt 3 ]; do a=$$(date +%s%N); \
	        ./out/$$stem >/dev/null; b=$$(date +%s%N); \
	        echo $$(( (b - a) / 1000000 )); i=$$((i+1)); done | sort -n | sed -n 2p); \
	    if [ "$$be" = text ]; then nop='-'; else \
	        rm -f out/$$stem; \
	        ./$(TARGET) --compile-llvm --no-pass "$(BENCH_EX)" >/dev/null; \
	        ./out/$$stem > out/$$stem.log; \
	        if ! diff -q tests/$$stem.expected out/$$stem.log >/dev/null; then \
	            echo "FAIL native-bench $$be (no-pass build)"; \
	            diff -u tests/$$stem.expected out/$$stem.log; exit 1; \
	        fi; \
	        nop=$$(i=0; while [ $$i -lt 3 ]; do a=$$(date +%s%N); \
	            ./out/$$stem >/dev/null; b=$$(date +%s%N); \
	            echo $$(( (b - a) / 1000000 )); i=$$((i+1)); done | sort -n | sed -n 2p); \
	    fi; \
	    printf '%-9s %9s %8s %8s %8s %9s %10s\n' "$$be" $$(( (e - s) / 1000000 )) \
	        "$$(kb out/$$stem.ll)" "$$(kb out/$$stem.o)" "$$(kb out/$$stem)" "$$run" "$$nop"; \
	done

dump: all
	./$(TARGET) --dump $(HELLO)

# The VS Code C/C++ extension reads its include path from
# .vscode/c_cpp_properties.json, not from this Makefile — so without it
# src/backend_llvm.h and src/llvm_codegen.c show
# "cannot find source file llvm-c/Core.h ... (1696)". The path is
# version-stamped, so it is generated, not hardcoded: re-run this after a brew
# upgrade of llvm (or on a fresh clone where LLVM lives elsewhere) instead of
# hand-editing the JSON. Needs python3.
vscode-cpp:
	@mkdir -p .vscode
	@python3 scripts/gen_c_cpp_properties.py "$(LLVM_CONFIG)"


# tests/tools-bin (tests/tools_driver.c) is not carried into this fork: that
# driver links the agent-httpd tool tables. The interpreter unit tests, the
# crypto unit test and both native emitters are what `test` covers here.
# Core regression: interpreter unit tests + crypto + both native paths. There
# is no server here, so there is no run_all.sh leg (that is the host tree's
# HTTP/e2e suite) and no `ui` bundle — those only exist in lume.
