# make/fuzz.mk — split out of the top-level Makefile on 2026-12-29.
#
# A no-op move: this file is included at the exact place its rules used
# to occupy, so target order, conditional nesting and the parse-time
# expansion of prerequisites (e.g. check's $(CHECK_UNIT_TESTS)) are
# unchanged. Target names, comments and recipes are untouched.
#
# the P1 libFuzzer legs, the Windows replay driver and the two memory-
# safety probes (vm-reuse, loader-hook)

# --- P1: Parser fuzzing (libFuzzer) -----------------------------------------
# Arbitrary bytes -> lexer -> parse_program (orphan-release path) -> type
# checker; no backend emission, keeps the corpus small and the target fast.
# Linux clang only: -fsanitize=fuzzer rejects the Windows GNU targets
# (x86_64-w64-windows-gnu), so the fuzzer binary is a Linux/asan-job build;
# the standalone driver shape (LUME_FUZZ_DRIVER in src/fuzz_target.c) covers
# any compiler for corpus smoke runs, Windows included.
# macOS: Apple's CommandLineTools clang ships no libclang_rt.fuzzer_osx, so a
# plain `make fuzz` there used to die at the link probe after building every
# object. Homebrew's LLVM does ship it, so prefer that binary when the caller
# did not name a compiler (`FUZZ_CC=...` still wins).
FUZZ_CC_DEFAULT := clang
ifneq ($(wildcard /opt/homebrew/opt/llvm/bin/clang),)
    FUZZ_CC_DEFAULT := /opt/homebrew/opt/llvm/bin/clang
else ifneq ($(wildcard /usr/local/opt/llvm/bin/clang),)
    FUZZ_CC_DEFAULT := /usr/local/opt/llvm/bin/clang
endif
FUZZ_CC     ?= $(FUZZ_CC_DEFAULT)
FUZZ_TARGET := out/fuzz_lume
FUZZ_LLVM_TARGET := out/fuzz_lume_llvm
FUZZ_CORPUS := out/fuzz-corpus
FUZZ_CORPUS_LLVM := out/fuzz-corpus-llvm
FUZZ_SRCS   := src/fuzz_target.c

# libFuzzer's RSS watchdog is a detached thread that is never joined, so on
# Darwin LSan reports its 56 bytes at exit and the seed-replay phase "fails"
# on a leak that belongs to the fuzzer, not to this tree (Apple's runtime,
# observed 2026-12-13). Keep leak detection, drop the watchdog there and hold
# the process to a malloc cap instead.
ifeq ($(shell uname -s),Darwin)
    FUZZ_MEM_FLAGS := -rss_limit_mb=0 -malloc_limit_mb=2048
else
    FUZZ_MEM_FLAGS := -rss_limit_mb=2048
endif

out:
	mkdir -p out

# The core objects must carry -fsanitize=fuzzer themselves: that flag is
# what makes clang emit SanCov edge counters, and a plain $(CFLAGS) build
# (asan+ubsan only) links into the driver with ZERO coverage feedback —
# libFuzzer then runs blind (a 2026-10-18 Linux campaign burned 54M inputs
# reporting cov: 5 and a 2-byte corpus, a green-looking number that was
# actually no fuzzing at all). build-fuzz/ keeps its own instrumented
# objects; nothing else uses them.
FUZZ_OBJS := $(SRCS:src/%.c=build-fuzz/%.o)

build-fuzz:
	@mkdir -p build-fuzz

# Switching FUZZ_CC must not reuse objects built by the other compiler. Apple
# clang and Homebrew's llvm each ship their own ASan runtime, and the mismatch
# surfaces only at link time as "___asan_version_mismatch_check_apple_clang_*"
# -- which reads like a source regression. The stamp holds the compiler string
# the objects were built with; changing it recompiles them.
FUZZ_CC_STAMP := build-fuzz/.cc
$(FUZZ_CC_STAMP): Makefile | build-fuzz
	@printf '%s\n' '$(FUZZ_CC)' > $@.tmp; \
	 if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; fi

build-fuzz/%.o: src/%.c src/lume.h $(INT_HDRS) Makefile $(FUZZ_CC_STAMP) | build-fuzz
	@mkdir -p $(dir $@)
	$(FUZZ_CC) $(CFLAGS) -fsanitize=fuzzer-no-link,address,undefined \
	    -c $< -o $@

# libFuzzer 要编译器自带 fuzzer 运行时。CommandLineTools 的 clang 没有
# libclang_rt.fuzzer_osx.a：所有对象都编完了，最后一步才是 ld 报 "library not
# found"，看起来像源码回归。链接前先用一个空靶探一次能力，失败就给可执行的建议。
$(FUZZ_TARGET): $(filter-out build-fuzz/main.o,$(FUZZ_OBJS)) $(FUZZ_SRCS) | out
	@printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n){(void)d;(void)n;return 0;}\n' \
	  | $(FUZZ_CC) -fsanitize=fuzzer -x c -o /dev/null - 2>/dev/null || { \
	    echo "fuzz: $(FUZZ_CC) cannot link a libFuzzer target (probe failed)."; \
	    case $$(uname -s) in \
	      Linux) \
	        echo "      Install a clang whose runtime includes libclang_rt.fuzzer," ; \
	        echo "      or pass FUZZ_CC=/path/to/that/clang." ;; \
	      Darwin) \
	        echo "      Not every macOS clang ships libclang_rt.fuzzer_osx (older" ; \
	        echo "      CommandLineTools ones do not). Homebrew's LLVM always does:" ; \
	        echo "      make fuzz FUZZ_CC=/opt/homebrew/opt/llvm/bin/clang" ; \
	        echo "      (this tree already prefers that binary when it exists)" ;; \
	      *) \
	        echo "      Replay the corpus with the driver shape instead:" ; \
	        echo "          make fuzz-driver" ;; \
	    esac; \
	    exit 1; }
	$(FUZZ_CC) $(CFLAGS) -fsanitize=fuzzer,address,undefined \
	    -o $@ $(filter-out build-fuzz/main.o,$(FUZZ_OBJS)) $(FUZZ_SRCS) $(LDFLAGS) -lm

# Same corpus, same sanitizers, other backend: -DLUME_FUZZ_LLVM=1 makes
# src/fuzz_target.c call backend_llvm_emit_ir instead of backend_emit_ir, so the
# libLLVM emitter (llvm_*.inc, ~8k lines of C-API refcounting) gets fuzzed too.
# Before this target the only automated memory-safety coverage it had was the
# hand-written set `make asan` compiles, which is why a shape outside that set
# could sit in the tree unnoticed. Skipped when the tree has no libLLVM: the
# backend is not linked in at all, so the symbol would not resolve.
ifeq ($(HAVE_LLVM),1)
$(FUZZ_LLVM_TARGET): $(filter-out build-fuzz/main.o,$(FUZZ_OBJS)) $(FUZZ_SRCS) | out
	$(FUZZ_CC) $(CFLAGS) -DLUME_FUZZ_LLVM=1 -fsanitize=fuzzer,address,undefined \
	    -o $@ $(filter-out build-fuzz/main.o,$(FUZZ_OBJS)) $(FUZZ_SRCS) $(LDFLAGS) -lm

# Slower per input than the text target (a context and a module per unit), so
# the exploratory budget is wall-clock and shorter. Findings land in the same
# artifact prefix, which makes `make fuzz` and `make fuzz-llvm` crashes
# indistinguishable by path — the stack says which backend produced it.
fuzz-llvm: $(FUZZ_LLVM_TARGET)
	@mkdir -p $(FUZZ_CORPUS_LLVM) out/fuzz-artifacts
	@cp tests/*.lume $(FUZZ_CORPUS_LLVM)/ 2>/dev/null || true
	@if ls tests/*-bad/*.lume >/dev/null 2>&1; then \
	    cp tests/*-bad/*.lume $(FUZZ_CORPUS_LLVM)/; fi
	@./$(FUZZ_LLVM_TARGET) $(FUZZ_CORPUS_LLVM) -max_total_time=60 $(FUZZ_MEM_FLAGS) \
	    -timeout=10 -artifact_prefix=out/fuzz-artifacts/ \
	    -print_final_stats=1
endif

# Seed the corpus from the hand-written fixtures (positive + -bad/ negatives),
# then fuzz for a bounded run. 30s was the pre-instrumentation placeholder;
# with real coverage feedback (2026-10-18) 300s is the meaningful local
# budget — one campaign at this depth historically surfaced a latent
# finding, so a local run should be long enough to expect one.
# Pinned campaign shape; see the fuzz-ci comment. Bump the run count (not a
# wall-clock budget) to widen coverage.
FUZZ_CI_RUNS ?= 20000
# The seed has to be *reproducible* but must not be one constant for ever: a
# pinned 20261213 meant every push mutated from the same RNG state, so after
# the first day the campaign stopped exploring new shapes and only re-ran the
# combinations it already knew (the 23-byte checker crash of 2026-12-13 was
# found by a local campaign, not by this gate). Deriving it from HEAD keeps
# both halves: the same commit always gets the same stream (a red run is
# reproducible: check out the commit, re-run, or pass the printed
# `FUZZ_CI_SEED=` back in), a new commit gets a new one, and a tag run and a
# main run of the same commit still agree. `cksum` is POSIX, so the value does
# not depend on which awk/sed the runner happens to have; a tree without git
# (a release tarball) falls back to the old constant.
ifndef FUZZ_CI_SEED
FUZZ_CI_SEED := $(shell h=$$(git rev-parse --short=8 HEAD 2>/dev/null); \
    if [ -n "$$h" ]; then s=$$(printf %s "$$h" | cksum | cut -d' ' -f1); \
        [ "$$s" = 0 ] && s=1; echo $$s; else echo 20261213; fi)
endif
# The libLLVM leg builds a context + module per unit, so it is slower per unit
# than the text one -- but it is also the thinner-trodden half: 4000 runs was
# where the metric-branch double free turned up, at unit 3538 of 4000
# (2026-12-14, the first HEAD-derived seed). A budget that a bug can exhaust is
# not a gate, so it is 8000 now, in its own CI job (timeout 40 min).
FUZZ_CI_LLVM_RUNS ?= 8000
fuzz: $(FUZZ_TARGET)
	@mkdir -p $(FUZZ_CORPUS)
	@cp tests/*.lume $(FUZZ_CORPUS)/ 2>/dev/null || true
	@if ls tests/*-bad/*.lume >/dev/null 2>&1; then \
	    cp tests/*-bad/*.lume $(FUZZ_CORPUS)/; fi
	@./$(FUZZ_TARGET) $(FUZZ_CORPUS) -max_total_time=30 $(FUZZ_MEM_FLAGS) \
	    -print_final_stats=1

# A longer exploratory run than `make fuzz`/`make fuzz-llvm`, and the shape
# that actually finds things: an unseeded, time-boxed campaign per backend,
# artifacts kept. 10 minutes is the documented default because that is what
# turned up the L_top double free (300 s) and what a nightly hunt can afford;
# FUZZ_CAMPAIGN_SECONDS=... widens it. Unlike fuzz-ci this is NOT a verdict --
# a clean campaign says nothing about the next one.
FUZZ_CAMPAIGN_SECONDS ?= 600
fuzz-campaign: $(FUZZ_TARGET) $(if $(filter 1,$(HAVE_LLVM)),$(FUZZ_LLVM_TARGET))
	@mkdir -p $(FUZZ_CORPUS) $(FUZZ_CORPUS_LLVM) out/fuzz-artifacts
	@for f in $$(find tests -name '*.lume'); do \
	    cp "$$f" "$(FUZZ_CORPUS)/$$(echo $$f | tr / _)"; \
	    cp "$$f" "$(FUZZ_CORPUS_LLVM)/$$(echo $$f | tr / _)"; done
	@echo "fuzz-campaign: text backend, $(FUZZ_CAMPAIGN_SECONDS)s"
	@./$(FUZZ_TARGET) $(FUZZ_CORPUS) -max_total_time=$(FUZZ_CAMPAIGN_SECONDS) \
	    $(FUZZ_MEM_FLAGS) -timeout=10 -artifact_prefix=out/fuzz-artifacts/ \
	    -print_final_stats=1
	@if [ "$(HAVE_LLVM)" = "1" ]; then \
	    echo "fuzz-campaign: libLLVM backend, $(FUZZ_CAMPAIGN_SECONDS)s"; \
	    ASAN_OPTIONS=detect_leaks=1 LSAN_OPTIONS="suppressions=$(CURDIR)/tests/lsan-suppressions.txt print_suppressions=0" \
	        ./$(FUZZ_LLVM_TARGET) $(FUZZ_CORPUS_LLVM) \
	        -max_total_time=$(FUZZ_CAMPAIGN_SECONDS) $(FUZZ_MEM_FLAGS) \
	        -timeout=10 -artifact_prefix=out/fuzz-artifacts/ \
	        -print_final_stats=1; \
	  else \
	    echo "fuzz-campaign: libLLVM leg skipped (no libLLVM in this tree)"; \
	  fi

# --- CI fuzz leg (make fuzz-ci) -------------------------------------------
# Two phases, deterministic per commit on purpose (the seed is derived from
# HEAD, so "same commit -> same verdict" still holds):
#   (1) -runs=1 replays every staged seed — free regression coverage for the
#       whole tests/ corpus (including the tests/*-bad/ negatives) against
#       ASan/UBSan/LSan, and fails on any fixture that ever regresses;
#   (2) a mutation campaign over those seeds with a PINNED seed and a PINNED
#       run count instead of -max_total_time. A wall-clock budget makes the
#       verdict machine-dependent: the same commit passed on the tag ref and
#       failed on main because the two runners got through different
#       mutations before the timer fired (2026-12-13, leak in cg_map_lit).
#       A pinned -runs gives every runner the same number of mutations, and
#       the seed derived from HEAD gives them the same starting RNG state;
#       what is left is corpus readdir order, which is why this is a steadier
#       gate and not a bit-exact replay. Exploratory fuzzing beyond that is
#       `make fuzz`, which stays time-boxed and unpinned -- that is the
#       mode meant to surprise.
# -artifact_prefix lands crashers in out/fuzz-artifacts/ for the CI step to
# upload. Ubuntu clang only, same constraint as `make fuzz` (gcc's
# libFuzzer is absent; macOS Homebrew clang ships no fuzzer runtime).
fuzz-ci: fuzz-ci-text fuzz-ci-llvm

# Phase 1+2: the text backend. Its own corpus dir, because the two legs must
# not feed each other: mutations grown by one backend are rarely useful to the
# other and the libLLVM leg pays for every oversized unit (a corpus the text
# leg had grown to ~600 units / 67 KB max cut the libLLVM leg to 12 units/s).
fuzz-ci-text: $(FUZZ_TARGET)
	@rm -rf $(FUZZ_CORPUS) out/fuzz-artifacts
	@mkdir -p $(FUZZ_CORPUS) out/fuzz-artifacts
	@for f in $$(find tests -name '*.lume'); do \
	    cp "$$f" "$(FUZZ_CORPUS)/$$(echo $$f | tr / _)"; done
	@echo "fuzz-ci: corpus=$$(ls $(FUZZ_CORPUS) | wc -l) seeds, phase 1 = seed replay"
	@ASAN_OPTIONS=detect_leaks=1 ./$(FUZZ_TARGET) $(FUZZ_CORPUS) -runs=1 \
	    -timeout=10 $(FUZZ_MEM_FLAGS) -error_exitcode=1
	@echo "fuzz-ci: phase 2 = $(FUZZ_CI_RUNS) runs, seed $(FUZZ_CI_SEED)"
	@ASAN_OPTIONS=detect_leaks=1 ./$(FUZZ_TARGET) $(FUZZ_CORPUS) \
	    -runs=$(FUZZ_CI_RUNS) -seed=$(FUZZ_CI_SEED) -timeout=10 \
	    $(FUZZ_MEM_FLAGS) -error_exitcode=1 \
	    -artifact_prefix=out/fuzz-artifacts/ -print_final_stats=1

# Phase 3+4: the libLLVM backend, same seed, its own corpus. Split out so CI
# can run it as a parallel job: 8000 units is ~10 min here and the text leg's
# 20k is ~4, and sharing one job made the pair's wall clock unpredictable.
fuzz-ci-llvm: $(if $(filter 1,$(HAVE_LLVM)),$(FUZZ_LLVM_TARGET))
	@if [ "$(HAVE_LLVM)" != "1" ]; then \
	    echo "fuzz-ci: libLLVM backend legs skipped (no libLLVM in this tree)"; \
	    exit 0; fi
	@mkdir -p out/fuzz-artifacts
	@rm -rf $(FUZZ_CORPUS_LLVM)
	@mkdir -p $(FUZZ_CORPUS_LLVM)
	@for f in $$(find tests -name '*.lume'); do \
	    cp "$$f" "$(FUZZ_CORPUS_LLVM)/$$(echo $$f | tr / _)"; done
	@echo "fuzz-ci: corpus=$$(ls $(FUZZ_CORPUS_LLVM) | wc -l) seeds, phase 3 = seed replay through the libLLVM backend"
	@ASAN_OPTIONS=detect_leaks=1 ./$(FUZZ_LLVM_TARGET) $(FUZZ_CORPUS_LLVM) -runs=1 \
	    -timeout=10 $(FUZZ_MEM_FLAGS) -error_exitcode=1
	@echo "fuzz-ci: phase 4 = libLLVM backend, $(FUZZ_CI_LLVM_RUNS) runs, seed $(FUZZ_CI_SEED)"
	@ASAN_OPTIONS=detect_leaks=1 ./$(FUZZ_LLVM_TARGET) $(FUZZ_CORPUS_LLVM) \
	    -runs=$(FUZZ_CI_LLVM_RUNS) -seed=$(FUZZ_CI_SEED) -timeout=10 \
	    $(FUZZ_MEM_FLAGS) -error_exitcode=1 \
	    -artifact_prefix=out/fuzz-artifacts/ -print_final_stats=1

# --- P1 Windows leg: standalone driver replay (make fuzz-driver) ----------
# libFuzzer (-fsanitize=fuzzer) rejects the Windows GNU targets, so the
# corpus smoke run on Windows uses the driver shape compiled out of the same
# translation unit (-DLUME_FUZZ_DRIVER, see src/fuzz_target.c): one main()
# reads every staged seed and pushes it through lexer -> parse_program ->
# type checker in one process. Any $(CC) can build it (mingw gcc included),
# and the replay doubles as a cheap regression sweep of the whole tests/
# corpus - positive fixtures and the -bad/ negatives alike. `make fuzz` /
# `make fuzz-ci` stay Linux-clang-only; this target is what windows.yml runs.
# Windows needs the .exe suffix for the same CreateProcess reason as TARGET.
ifeq ($(IS_WINDOWS),1)
    FUZZ_DRIVER := out/fuzz-driver.exe
else
    FUZZ_DRIVER := out/fuzz-driver
endif
$(FUZZ_DRIVER): src/fuzz_target.c $(CORE_OBJS) | out
	$(CC) $(CFLAGS) -DLUME_FUZZ_DRIVER -o $@ src/fuzz_target.c $(CORE_OBJS) $(LDFLAGS) -lm

fuzz-driver: $(FUZZ_DRIVER)
	@set -e; \
	files=$$(find tests -name '*.lume'); \
	n=$$(printf '%s\n' "$$files" | wc -l); \
	./$(FUZZ_DRIVER) $$files >/dev/null; \
	echo "ok fuzz-driver: $$n seeds replayed (standalone driver, any compiler)"

# --- P11 memory-safety audit: same-VM reuse contract (make vm-reuse-test) --
# Same standalone-driver shape as fuzz-driver: one main() that calls
# loader_run twice on a single VM handle — a rejected script first, a clean
# program second, a third after that — asserting the per-run reset
# (vm->error latch + value stack) holds for embedded hosts. Any $(CC).
ifeq ($(IS_WINDOWS),1)
    VM_REUSE := out/vm-reuse-test.exe
else
    VM_REUSE := out/vm-reuse-test
endif
$(VM_REUSE): tests/vm_reuse.c $(CORE_OBJS) | out
	$(CC) $(CFLAGS) -o $@ tests/vm_reuse.c $(CORE_OBJS) $(LDFLAGS) -lm

vm-reuse-test: $(VM_REUSE)
	@set -e; ./$(VM_REUSE); \
	echo "ok vm-reuse-test: failed run does not gate/poison the next run on the same VM"

# 内嵌模块 API（load_module_source / loader_exec_module / loader_set_pre_entry）
# 的回归。宿主的 `builtin://visits` 以前是 lang/loader.c 里的 fork，lume-core 的
# 加载器因此永远同步不进去；现在宿主改成「注册一个前入口钩子」，这份测试就是
# 那三个契约的证明：内存模块能加载、能被执行、必须在 entry 之前跑、路径 import
# 被拒、--check 不触发、同一 VM 第二次 run 仍触发。
LOADER_HOOK := $(if $(filter 1,$(IS_WINDOWS)),out/loader-hook-test.exe,out/loader-hook-test)
$(LOADER_HOOK): tests/loader_hook.c $(CORE_OBJS) | out
	$(CC) $(CFLAGS) -o $@ tests/loader_hook.c $(CORE_OBJS) $(LDFLAGS) -lm

loader-hook-test: $(LOADER_HOOK)
	@./$(LOADER_HOOK)
