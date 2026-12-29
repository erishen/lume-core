# make/release.mk — split out of the top-level Makefile on 2026-12-29.
#
# A no-op move: this file is included at the exact place its rules used
# to occupy, so target order, conditional nesting and the parse-time
# expansion of prerequisites (e.g. check's $(CHECK_UNIT_TESTS)) are
# unchanged. Target names, comments and recipes are untouched.
#
# the release surface (`pack`) and the static checks that guard it (lint,
# ir-check, treecheck, privacycheck, privacy-audit)

# --- 发布面 (make pack) ---------------------------------------------------
# 这条路以前根本不存在: 没有任何 pack/release/tar 目标, .gitignore 连 /bin/ 都
# 忽略, 于是「发一个语言包」只能手工 cp —— 没有清单、没有版本、发完也复现不了。
# 产物名先改成 lume-core 就是为了跟宿主的 lume 分开, 现在顺手把通路补上。
# 包里带 README / README.zh / CHANGELOG: 解开就能看懂这是什么, 而不是一个裸
# 二进制加一句「用吧」。os/arch 从 uname 推, 要别的口径就 make pack PKG_NAME=…
# 覆盖。注意不要在这里用 tar 的 --transform/-s 做改名: macOS 是 bsdtar(认 -s)、
# 容器里是 GNU tar(不认 -s), 跨平台脚本会一条腿挂掉。
UNAME_M := $(shell uname -m)
ifeq ($(IS_WINDOWS),1)
    PKG_OS := windows
else ifeq ($(UNAME_S),Darwin)
    PKG_OS := darwin
else
    PKG_OS := linux
endif
PKG_NAME ?= lume-core-$(PKG_OS)-$(UNAME_M)
# 发布口径跟开发口径不是同一套, 差别只有一处: PACK_CFLAGS 把 rt.c 的绝对
# 路径摘掉了(filter-out RT_DEFS), backend.c 于是走它自己的 fallback 值
# "src/rt.c"。而且必须**整批重编**到 build-pack/, 光重链没用 ——
#   - 那个绝对路径先是 -DLUME_RT_SRC 在**编译期**烤进 backend.o rodata 的
#     字符串字面量(-g 又另存了一份在 DWARF 里)。重链换不掉字面量,
#     strip 也剥不掉字面量; 只有让 backend.c 带着新值重新编译才行。
#     strip 能剥掉的是 DWARF 那份, 不是字面量那份。
# 所以 strip 和 PACK_CFLAGS 都得在, packcheck 是唯一能证明两条都办到了的
# 东西: 只 strip 的包照样带着字面量。
# 不往 bin/lume-core 上重链: 那是开发产物, 得留着本机那份 rt 路径。
PACK_RT_DEFS  := -DLUME_RT_SRC=\"src/rt.c\"
PACK_CFLAGS   := $(filter-out $(RT_DEFS),$(CFLAGS)) $(PACK_RT_DEFS)
PACK_BIN      := build-pack/bin/lume-core
PACK_OBJS     := $(SRCS:src/%.c=build-pack/%.o)

# strip 的口径按平台分。ld64(cctools)的 `-u -r` 在 GNU binutils 上根本不存在
# ——`-u` 只有 cctools 有(实测 `strip --help` 里既无 `-u` 也无 `--keep-undefined`),
# GNU strip 见到它直接打 usage 退出(make 报 Error 1),而 CI 的 pack 腿就跑在
# ubuntu 上:一条 macOS 专用的开关让整条发布腿常年红。
# 两边要的东西是同一件:剥掉带编译目录的 DWARF,同时留下能正常加载的二进制。
#   - darwin: `-u -r` 保住未定义符号与重定位(裸 strip 会把动态链接要用的东西
#     一起削掉);被剥掉的仍是调试段那份路径。
#   - 其余: `--strip-debug` 就是「只去调试段」,语义与上面一一对应。用长选项
#     而不是 `-g`:GNU strip 与 llvm-strip 都认 `--strip-debug`(实测两家
#     `--help` 都在),写全名就不必赌哪家有哪些短别名。
ifeq ($(UNAME_S),Darwin)
    STRIP_FLAGS := -u -r
else
    STRIP_FLAGS := --strip-debug
endif

build-pack:
	mkdir -p build-pack

build-pack/%.o: src/%.c src/lume.h $(INT_HDRS) Makefile | build-pack
	@mkdir -p $(dir $@)   # 子目录型源 (compat/sha256, compat/regex) 同 build/%.o 的教训
	$(CC) $(PACK_CFLAGS) -c $< -o $@

$(PACK_BIN): $(PACK_OBJS) | bin
	@mkdir -p $(dir $@)   # 输出在 build-pack/bin/ 下, | bin 管不到它
	$(CC) $(PACK_CFLAGS) -o $@ $(PACK_OBJS) $(AH_LIB) $(LDFLAGS) -lm
	@strip $(STRIP_FLAGS) $@

pack: all $(PACK_BIN)
	@mkdir -p dist
	# tar 只能有一个 -C, 而文档在仓库根、产物在 build-pack/, 先归拢到同一处
	@cp README.md README.zh.md CHANGELOG.md build-pack/
	@mkdir -p build-pack/scripts build-pack/docs build-pack/examples build-pack/tests
	@cp scripts/verify-ai-lume.sh scripts/verify-ai-semantics.sh \
	    scripts/ai-verify-loop.sh scripts/ai-gen-programs.sh scripts/ai-produce.sh \
	    build-pack/scripts/
	@cp docs/ai-verify.md build-pack/docs/
	@cp -R examples/ai-generated build-pack/examples/
	@cp -R tests/ai-bad build-pack/tests/
	# lib/: 这是 .lume 源码库(peer/identity/graph/ml/sci/...), 不是编进
	# 二进制的东西 —— 应用侧写 `import "../lume-core/lib/peer.lume"`, 运行时
	# 由解释器按路径去磁盘读。所以不打进包, 下游就只能从源码树复制,
	# 而那正是"三份副本各自漂移"的根源(镜像里放着 13KB 的旧 peer.lume,
	# 报错却是 "module 'peer' has no export 'config_warnings'")。
	@mkdir -p build-pack/lib && cp lib/*.lume build-pack/lib/
	tar -czf dist/$(PKG_NAME).tar.gz -C build-pack \
	    README.md README.zh.md CHANGELOG.md bin/lume-core lib \
	    scripts/verify-ai-lume.sh scripts/verify-ai-semantics.sh \
	    scripts/ai-verify-loop.sh scripts/ai-gen-programs.sh scripts/ai-produce.sh \
	    docs/ai-verify.md examples/ai-generated tests/ai-bad
	@echo "==> packed dist/$(PKG_NAME).tar.gz (bin/lume-core + lib + docs + AI gate scripts + seeds)"
	@./scripts/check-pack-privacy.sh dist/$(PKG_NAME).tar.gz
	@echo "==> packcheck passed: no build-machine paths in dist/$(PKG_NAME).tar.gz"

# --- 严格静态检查 (make lint) ------------------------------------------------
# 项目自己的 CFLAGS 只到 -Wall -Wextra。lint 再往上加一层「诚实度」开关: 它们
# 不查逻辑 bug, 查的是**类型有没有撒谎** —— 字段声明成 const 却被写/被 free,
# 或者一个非 static 函数从来没被原型声明过(签名改了没人拦)。
# 现在刻意不含 -Wcast-qual / -Wwrite-strings: 全树只剩一处(codegen.c 与
# llvm_codegen.c 给合成的顶层函数赋 `as.func.name = "top"`), 而那个字段正是
# node_free_own() 会 free 的 —— 想消掉它只能再补一次「诚实地说这是谎」的强转,
# 那比留着一条告警更糟。等 parser 把 node_free_own 导出成可跨 TU 调用, 这里再补。
# -Werror 不是洁癖: cc 即使打了告警也返 0(实测 `cc -fsyntax-only -Wall` 撞一条
# unused-variable 退出码仍是 0),不加它这条 lint 永远绿 —— 等于没守。
LINT_FLAGS := -Wall -Wextra -Wshadow -Wstrict-prototypes -Wno-unused-parameter -Werror
# rt.c 平时是 backend.c 用裸 `cc -O2 -c`(零开关)在构建期单独编的, 所以它的签名
# 漂移从来没人查; 这里补上。llvm_codegen.c 要 LLVM 头文件, 不在 lint 范围内 ——
# 它本来也不在这个 fork 的默认构建里, 走 --compile-llvm 的人才编得到。
LINT_SRCS  := src/rt.c $(filter-out src/llvm_codegen.c,$(SRCS))
# Windows 例外: IS_WINDOWS 会把 vendored 的 musl/TRE 正则(src/compat/regex,
# 只在 mingw 下进 SRCS)拉进来, 而它是第三方代码 —— mingw gcc 12 的 -Wextra 对
# regexec.c 报 6 处 sign-compare, -Werror 下整条 lint 直接红, 与语言改动无关。
# 只在这个 lane 上摘掉 src/compat/%(实际就是那棵正则树), 不为它放松全局的
# -Wextra: Linux/mac 两条腿仍然把自家 compat(sha2/ed25519) 一起查。
ifeq ($(IS_WINDOWS),1)
LINT_SRCS  := $(filter-out src/compat/%,$(LINT_SRCS))
endif

lint:
	@echo "==> lint $(words $(LINT_SRCS)) source file(s)"
	@$(CC) $(CFLAGS) $(LINT_FLAGS) $(LINT_SRCS) -fsyntax-only

# 单独跑: 检查打好的包里没有构建机路径 (dist/ 被 gitignore, 日常构建不产包,
# 所以这条平时只在 make pack 之后、或 CI 里有意义)。
packcheck:
	@pkg="dist/$(PKG_NAME).tar.gz"; \
	if [ ! -f "$$pkg" ]; then \
	    echo "==> FAIL $$pkg not found, run 'make pack' first"; exit 1; \
	fi; \
	./scripts/check-pack-privacy.sh "$$pkg"

# 仓库自身(不是发布包)也不能带构建机路径。make pack 那条只覆盖 dist/, 而一个
# 未 strip 的开发二进制(packcheck 根本不看它)能把 /Users/<user>/... 直接 commit
# 进仓库 —— 2026-10-05 的 backups/*.bak 就是这么进来的。挂进 test, 挡在
# 「误把产物 commit 进来」这一层上。
treecheck:
	@chmod +x scripts/check-tree-privacy.sh
	@./scripts/check-tree-privacy.sh
	@echo "==> treecheck passed: no build-machine path tracked in HEAD"

# --- 文本后端 typed-pointer 静态检查 (make ir-check) ------------------------
# 文本后端 (HAVE_LLVM=0) 吐的 IR 是 typed pointer。本机 opaque-pointer 的 clang
# 把所有指针折成 ptr 而放行, 但 bookworm 的 LLVM 14 仍强查 —— 正是这一族 bug 红过
# bookworm (见 CHANGELOG "Text-IR backend declaration / call-site type family")。
# 这里用纯 python 静态检查在本地 / CI 早一步抓出, 不依赖 clang 版本。脚本对解析
# 不了的形状一律跳过 (绝不误报), 在真实语料上 0 误报。只扫能 --compile-text 成功
# 的文件 (少数纯解释器 / 故意不支持的构造跳过, 与 make test 的 native-text 腿一致)。
ir-check: all
	@if ! command -v python3 >/dev/null 2>&1; then \
	  echo "ir-check: python3 not found, skipped"; exit 0; \
	fi
	@mkdir -p out/ir-check
	@files=""; for f in $(wildcard tests/*.lume examples/*.lume); do \
	  s=$$(basename $$f .lume); \
	  ./$(TARGET) --compile-text $$f -o out/ir-check/$$s >/dev/null 2>&1 || true; \
	  [ -f out/ir-check/$$s.ll ] && files="$$files out/ir-check/$$s.ll"; \
	done; \
	if [ -z "$$files" ]; then echo "ir-check: no .ll compiled (text backend unavailable?), skipped"; exit 0; fi; \
	if python3 scripts/check-ir-typed-pointers.py $$files; then \
	  echo "==> ir-check passed: no typed-pointer clashes"; \
	else \
	  echo "==> ir-check FAILED: typed-pointer clashes listed above"; exit 1; \
	fi

# --- 扩展隐私闸门 (make privacycheck) --------------------------------------
# treecheck 只认 /Users|/home/<name>; 2026-11-07 审计发现公开历史里还有私有
# 工作区名混在编译过的 CGI 二进制中, 凭据形态与敏感文件名同样无人拦。
# check-repo-privacy.py 按字节扫 HEAD 全部 blob(含二进制)覆盖四类判据, 并
# 在每次运行前自检正则仍生效(防「绿但什么都没查」)。
# 历史口径是另一条 (make privacy-audit): 全对象库 + 一份显式基线
# scripts/privacy-historical-baseline.txt。已公开历史里那 19 个 CHANGELOG
# blob 清不掉(要 force-push), 但基线是按 blob id 认领的 —— id 是内容哈希,
# 新泄露必然是新 id, 于是「永远红」变成「只有新泄露才红」。基线永不作用于
# HEAD 口径(--baseline 不带 --all 会被直接拒绝)。
privacycheck:
	@python3 scripts/check-repo-privacy.py

privacy-audit:
	@python3 scripts/check-repo-privacy.py --all --baseline scripts/privacy-historical-baseline.txt
