# Lume — a strongly-typed research language whose native path is libLLVM.
# This tree is the host-independent fork of lume: same front
# end, same emitters, but no dependency on agent-httpd / libagenthttpd.a.
# Nothing here links against anything besides libc, libLLVM (optional),
# libssl/libcrypto (optional) and libsqlite3 (optional — probed, and only
# linked when src/builtins_sql.c is compiled in).
# 与宿主版的区别只有一处: 摘掉了 agent-httpd 桥(bridge.c / iquest.*)与
# 依赖宿主 db layer 的 builtins_sql.c(sqlite 后端已自包含下沉进本树,
# 见 src/builtins_sql.c; 探测不到 libsqlite3 的构建出运行时 stub)。
CC       ?= cc
CFLAGS   ?= -std=c11 -Wall -Wextra -O2 -g
CFLAGS   += -I src
# 原生后端(--compile)的两个编译期常量:
#  - TARGET_TRIPLE:手写 IR 不打 triple 的话 LLVM 按通用目标降级,ABI 选错,
#    printf 会直接打印乱码(不是报错,是乱码)。
#  - LUME_RT_SRC:runtime helper 的源码绝对路径。它只在 --compile 时被 clang
#    单独编译,不会进 build/,所以不能写成相对路径(运行时 cwd 不可知)。
TARGET_TRIPLE := $(shell $(CC) -print-target-triple 2>/dev/null)
TARGET_TRIPLE_DEFS := -DTARGET_TRIPLE=\"$(TARGET_TRIPLE)\"
# RT_DEFS 必须单独拎成一个变量, 不能跟上一行挤在一起: make pack 要靠
# filter-out 把它摘掉、换成一个不含本机路径的字面量再重链(见 PACK_RT_DEFS)。
# 字面量是 strip 去不掉的 —— DWARF 里的编译目录能被 strip 抹掉, 但 -D 烤进
# 代码段的那串 /Users/<user>/... 不会。
# (注释里一律写 /Users/<user> 这种占位写法: scripts/check-tree-privacy.sh
#  会把注释中的真实字面量也判成泄漏, 守卫生效时这里必须是绿的。)
RT_DEFS            := -DLUME_RT_SRC=\"$(CURDIR)/src/rt.c\" -DLUME_NATIVE_SRC=\"$(CURDIR)/src/bridge_native.c\"
CFLAGS   += $(TARGET_TRIPLE_DEFS) $(RT_DEFS)

# 版本号单一来源: lume-core --version 与 LSP/MCP serverInfo 都读这个宏,
# 不再让 0.5.0 在 main.c / bridge_lsp.c / bridge_mcp.c 多处硬编码漂移。
# 打 release 前在此递增值, 保证二进制自报与 GitHub Release tag 一致
# (make pack 走 PACK_CFLAGS, 这个 -D 不在 RT_DEFS 里, 会一并带进去)。
LUME_CORE_VERSION ?= 0.17.4
CFLAGS   += -DLUME_CORE_VERSION=\"$(LUME_CORE_VERSION)\"

# --- 平台 feature-test: 与宿主版/agent-httpd/Makefile:8-22 同口径, 但这里不 ---
# main.c 用 sigaction/sigemptyset (--watch 热重载的信号处理), 它们是 POSIX
# 199309 定义; glibc 不会默认放行, 要 -D_GNU_SOURCE 才显; macOS clang 则
# 默认全量 BSD 声明 (宿主 make 从不需要)。行为两侧必须一致 —— 宿主 make
# 编出的 bin/lume 与容器内重编的 bin/lume 都要能编, 所以两家都带, 而不是
# 只在镜像侧补 (镜像侧补 = macOS 宿主永远测不到这条平台差异)。
UNAME_S := $(shell uname -s)
# Windows (MSYS2 / mingw-w64 / Cygwin) is detected by substring because
# `uname -s` reports MINGW64_NT-..., MSYS_NT-... or CYGWIN_NT-.... The native
# Windows port targets mingw-w64: the source carries #ifdef _WIN32 shims for
# the platform-specific spots, and HTTP/TLS is opted out (see below).
# The $(OS) check comes first: it is a cmd.exe environment variable and stays
# reliable even when uname is not on PATH (mingw32-make + plain cmd).
IS_WINDOWS :=
ifeq ($(OS),Windows_NT)
IS_WINDOWS := 1
else ifneq ($(findstring MINGW,$(UNAME_S)),)
IS_WINDOWS := 1
else ifneq ($(findstring MSYS,$(UNAME_S)),)
IS_WINDOWS := 1
else ifneq ($(findstring CYGWIN,$(UNAME_S)),)
IS_WINDOWS := 1
endif
# HTTP/TLS is on by default; the Windows/mingw port turns it off and excludes
# src/builtins_http.c (the always-compiled b_http_* wrappers then bind to the
# native_http_unavailable stubs in builtins.c). Defining it globally (not just
# inside interp.c) lets every TU agree on whether the real http builtins exist.
LUME_HAS_HTTP := 1
# P14: src/builtins_spawn.c is POSIX-only (pipe/fork/execvp/waitpid). The
# Windows port excludes it and compiles the stubs in builtins.c; declaring
# the flag globally keeps interp.c and builtins.c in agreement.
LUME_HAS_SPAWN := 1
# 节点间点对点通讯 (builtins_peer.c): 依赖 HTTP 出站/入站, 所以与 LUME_HAS_HTTP
# 同门禁(HTTP opt-out 时 peer 也一并关闭, 名字由 interp.c 的 stub 顶上)。
LUME_HAS_PEER := $(LUME_HAS_HTTP)
# 任务委派观察 (builtins_delegate.c): 依赖 HTTP 出站(外部 executor), 同门禁。
LUME_HAS_DELEGATE := $(LUME_HAS_HTTP)
# zlib (DEFLATE/zlib/gzip 内建, src/builtins_zlib.c, 2026-12-05): xlsx/zip 纯
# Lume 解包, 之前只能借外部 Node 旁路。它要 -lz, 而 mingw 侧的 zlib 不保证在,
# 所以 Windows 默认关掉, 名字由 interp.c 的 stub 顶上(先例: LUME_HAS_HTTP)。
# auto = 「按平台定」;命令行给死值即可在本机复现另一条 lane ——
# `make LUME_ZLIB=0` 编出的就是 Windows 那份 opt-out 构建。
LUME_ZLIB ?= auto
ifeq ($(LUME_ZLIB),auto)
LUME_ZLIB := $(if $(IS_WINDOWS),0,1)
endif
ifeq ($(UNAME_S),Linux)
    CFLAGS_EXTRA += -D_GNU_SOURCE
    # glibc fortify 与 agent-httpd 同开: Ubuntu 默认注入, 显式开启使本地
    # Linux 构建与 CI 一致(realpath 等 _chk 调用会校验 PATH_MAX)。
    CFLAGS_EXTRA += -D_FORTIFY_SOURCE=2
    # stringop-truncation: fortify 下 strncpy 会报可截断告警(此处用法安全:
    # 64B 零初始化缓冲 + 复制 63B, 尾部 NUL 保底); 与 agent-httpd 同款豁免。
    CFLAGS_EXTRA += -Wno-stringop-truncation
    LDFLAGS_EXTRA += -lcrypt -lm
else ifeq ($(UNAME_S),Darwin)
    CFLAGS_EXTRA += -D_DARWIN_C_SOURCE
else ifeq ($(IS_WINDOWS),1)
    # MinGW/mingw-w64 has no POSIX regex in its C runtime (str_match's
    # regcomp/regexec/regfree). This used to come from the libgnurx package
    # (-lregex), but that package is no longer resolvable from the MSYS2
    # repositories, and vendoring its LGPL sources into this MIT project is
    # not license-compatible. Instead a self-contained POSIX regex
    # implementation (musl libc's, itself trimmed TRE, BSD-style licensed) is
    # vendored under src/compat/regex and compiled into the binary; the
    # include path makes <regex.h> resolve to the vendored header there
    # instead of any system one.
    CFLAGS_EXTRA += -Isrc/compat/regex
endif
# BSD stat takes the format as -f%z, GNU stat as -c%s. Hardcoding one of them
# (native-bench used to) makes that target fail on the other platform.
STAT_SIZE := $(if $(filter Darwin,$(UNAME_S)),stat -f %z,stat -c %s)
CFLAGS  += $(CFLAGS_EXTRA)
# pthread: matmul's row parallelism (src/rt_05_stats_tests.inc and
# builtins_math_quant_linalg.inc both spawn workers). Generated executables
# get the same flag on their link line -- see backend.c / backend_llvm.c.
# Windows is excluded: that lane has no pthread and stays serial.
ifneq ($(IS_WINDOWS),1)
    LDFLAGS_EXTRA += -pthread
endif

LDFLAGS += $(LDFLAGS_EXTRA)

LLVM_CONFIG ?= $(shell command -v llvm-config 2>/dev/null)
ifeq ($(strip $(LLVM_CONFIG)),)
    # brew 的 llvm-config 不在 PATH 上(darwin/ARM 常见),但 opt/ 里的版本
    # 符号链接是稳定的 —— 没有再绕一层 find 的必要。
    LLVM_CONFIG := $(firstword $(wildcard /opt/homebrew/opt/llvm/bin/llvm-config))
endif
# 「llvm-config 路径非空」不等于「llvm-config 能用」:brew 升级会把 opt/ 下的
# 符号链接换掉, 有人也可能手传了一个不存在的 LLVM_CONFIG。这两种情况下按旧
# 口径 HAVE_LLVM=1, 接着编 src/llvm_codegen.c 就是一记
# "fatal error: 'llvm-c/Core.h' file not found" —— 看着像缺依赖, 其实是探测
# 写活了。真的能问出版本号才算探测到, 否则老老实实走纯文本后端。
# 还有第三种情况: LLVM_CONFIG 整个为空(没装 llvm-dev 的 CI 腿 / 开发机)。
# 原来无条件执行 $(shell $(LLVM_CONFIG) --version ...) 会退化成
# `/bin/sh --version 2>/dev/null`, 每次 make 都在解析期打一行
# "/bin/sh: --: invalid option" + GNU long options 用法, 看着像构建失败。
# $(if) 只展开命中的分支, 所以空路径时这里根本不会起 shell。
HAVE_LLVM := $(if $(strip $(LLVM_CONFIG)),$(if $(strip $(shell $(LLVM_CONFIG) --version 2>/dev/null)),1,0),0)
# LLVM_CONFIG 要进依赖图: HAVE_LIBLLVM 是编译期宏、烧在 main.o 里, 探测结果
# 一变(比如容器里刚装完 llvm-dev)必须整批重编, 否则链接出的是「半新」二进制:
# llvm_codegen.o 是新编的, main.o 还是没那个宏的, --compile-llvm 照样拒绝。
# 但直接把 $(LLVM_CONFIG) 当目标名不行 —— 传裸名(在 PATH 上、当前目录里没这
# 个文件)或者路径还没装好时, make 报 "No rule to make target 'llvm-config-16'"
# 直接挂, 比不重编还糟。先归一成一个落地路径(存在的优先, 其次 PATH 解析)。
# 同上: 空路径时别白起一次 `command -v` 的 shell, 也让依赖图保持为空。
LLVM_CONFIG_PATH := $(if $(strip $(LLVM_CONFIG)),$(or $(wildcard $(LLVM_CONFIG)),$(shell command -v $(LLVM_CONFIG) 2>/dev/null)),)

# 产物名刻意不叫 lume: 宿主 lume 编出来的也叫 bin/lume, 两棵树摆
# 在同一台机器上时能撞成「分不清哪个是哪个」(旧事故: PATH 上那个 lume 是旧产物、
# 不认新语法, 报错却怪到新代码头上)。这里统一加 -core 后缀, 宿主与语言本体一眼
# 分得开。另: 只改链接产物名, 不动 Makefile:17 那两个编译期 -D, 所以普通 make
# 就够, 不必 make -B —— 全量重建只在改目录名/改宏/改源文件时才必要。
TARGET   := bin/lume-core
# Windows PE files need the .exe extension for CreateProcess to load them,
# and MSYS2 bash (windows.yml's shell) refuses to exec an extension-less
# binary — `./bin/lume-core` was a hard 127. mingw gcc does not append the
# extension by itself, so the Windows branch names it explicitly; every
# recipe that runs $(TARGET) then resolves to the loadable file.
ifeq ($(IS_WINDOWS),1)
    TARGET := bin/lume-core.exe
endif
# The fork ships the language-only examples. The server/demo examples from the
# host tree (hub.lume, invest.lume, react-ssr, abac, the sqlite demos) live in
# lume and are deliberately not carried over.
HELLO    := examples/hello.lume
MODULE_APP := examples/modules/app.lume
# --check on every example the suite type-checks. The native-* pair lives
# here too: they are the two scripts that exercise the --compile-* emitters,
# and without them a type error in a native example (a struct field, a member
# assignment) only showed up when someone hand-ran `make native-bench`.
# A wildcard, not a list: the hand-kept version named eight of the 24 examples
# and would have kept naming eight, so a type error in (say) quant.lume or
# sci_demo.lume only surfaced when someone ran it by hand. `--check` is
# parse+type check and costs milliseconds per file, so there is no reason to
# curate. Negative cases live in /tmp, not here.
EXAMPLES := $(sort $(wildcard examples/*.lume) $(MODULE_APP))
# make native / make native-llvm 的靶子: 纯计算脚本(不含 server/route/tool),
# 原生后端覆盖得到。make native-bench 换成长循环的那个(显优化差别)。
NATIVE_EX := examples/native-fact.lume
BENCH_EX  := examples/native-bench.lume
# dev / dev-minimal 用的默认端口 (echo 与启动前清端口用)。
PORT ?= 8082
HUB_PORT ?= 8083

# $(call KILL_SERVER,port,bracket-stem) — 启动前清场:杀掉当前监听着 :port 的
# 进程,也按进程名杀掉仍在伺服该示例的旧 lume(bracket-stem 如 [h]ub.lume,
# 使 grep 模式匹配真正的进程,又不会匹配到杀手自己这条 sh)。普通与 --watch
# 两种启动形式都覆盖(模式里 .* 兼容 --watch 标志),然后轮询直到端口确实
# 释放,保证下一行能直接 bind,不会 "Address already in use"。
define KILL_SERVER
	@echo "==> freeing :$(1): killing stale lume ($(2))"; \
	{ lsof -ti tcp:$(1) 2>/dev/null; pgrep -f '$(TARGET).*$(2)' 2>/dev/null; } | sort -nu | xargs kill -9 2>/dev/null || true; \
	i=0; while lsof -ti tcp:$(1) >/dev/null 2>&1; do \
		lsof -ti tcp:$(1) 2>/dev/null | xargs kill -9 2>/dev/null || true; \
		i=$$((i+1)); [ $$i -ge 10 ] && break; sleep 0.3; \
	done
endef
SRCS     := src/main.c src/lexer.c src/parser.c src/parser_stmt.c src/parser_expr.c \
            src/arena.c \
            src/value.c src/typecheck.c src/typecheck_expr.c src/typecheck_stmt.c \
            src/interp.c src/builtins.c src/builtins_fs.c src/builtins_sys.c src/os_win32.c \
            src/builtins_catalog.c src/builtins_hof.c src/builtins_str.c src/builtins_math.c src/builtins_crypt.c src/builtins_zlib.c src/loader.c src/vdom.c \
            src/token.c src/bridge_stub.c src/bridge_serve.c src/bridge_mcp.c src/bridge_lsp.c src/bridge_native.c src/builtins_http.c src/builtins_spawn.c src/builtins_peer.c src/builtins_delegate.c \
            src/codegen.c src/codegen_types.c src/codegen_expr.c src/codegen_scan.c src/codegen_sig.c src/codegen_stmt.c src/codegen_lit.c src/codegen_call.c src/codegen_match.c src/codegen_print.c src/irbuf.c src/backend.c \
            src/compat/sha256/sha256.c src/compat/sha512/sha512.c \
            src/compat/ed25519/ed25519.c src/compat/chacha20poly1305/chacha20poly1305.c
# --- 第二个原生后端:libLLVM C API(可选) ---------------------------------
# 手写 IR 文本那条路(codegen*.c + clang)不依赖 LLVM:bin/lume-core 保持 ~2MB。
# codegen.c 只是入口,发射器按区段拆在 codegen_{types,expr,scan,sig,stmt}.c,
# 共享面在 src/codegen_internal.h(Makefile 的 INT_HDRS 会通配到它)。
# 探测到 llvm-config 就额外编 src/llvm_codegen.c + src/backend_llvm.c, 用 LLVM
# 的 C API 建 IR、用 LLVMTargetMachineEmitToFile 自己出目标文件(--compile-llvm,
# 见 native-llvm)。探测不到就当它不存在, --compile 照旧可用。
# --- 出站 TLS(可选):http_get() 的 https:// --------------------------------
# 与 libLLVM 同款「有就用、没有只是缺」的口径:探测到 openssl 就把
# src/builtins_http.c 里 TLS 那段编进去(-DHAVE_OPENSSL=1 + -lssl -lcrypto);
# 探测不到时本树照样能编,http_get 对 https:// 直接报 "needs libssl" 而不是
# 悄悄退化成明文。传输层仍是裸 socket —— libssl 只负责 TLS 那一段。
# 与 LLVM 段一样用 +=,且必须待在 SRCS := 之后。
# pkg-config 在 macOS 上默认不存在(这台机器上 command -v pkg-config 是空),
# 所以不能只认它:没有它时退回 brew 的 openssl 前缀,再按前缀落盘地查头文件。
# 两条路都查不到就 HAVE_OPENSSL=0 —— build 照旧,只是 https:// 报 needs libssl。
OPENSSL_PKG := $(shell command -v pkg-config 2>/dev/null)
ifeq ($(strip $(OPENSSL_PKG)),)
    OPENSSL_PREFIX := $(shell brew --prefix openssl 2>/dev/null)
    ifeq ($(strip $(OPENSSL_PREFIX)),)
        OPENSSL_PREFIX := $(shell brew --prefix openssl@3 2>/dev/null)
    endif
else
    OPENSSL_PREFIX := $(shell pkg-config --variable=prefix openssl 2>/dev/null)
endif
HAVE_OPENSSL := $(if $(IS_WINDOWS),0,$(if $(and $(strip $(OPENSSL_PREFIX)),\
    $(wildcard $(OPENSSL_PREFIX)/include/openssl/ssl.h)),1,0))
ifeq ($(HAVE_OPENSSL),1)
    CFLAGS   += -I$(OPENSSL_PREFIX)/include -DHAVE_OPENSSL=1
    LDFLAGS  += -L$(OPENSSL_PREFIX)/lib -lssl -lcrypto
    # brew 的 dylib 在 opt/ 里,运行时 dyld 未必找得到:${prefix}/lib 显式加 rpath,
    # 免得链接过了、跑起来才 "image not found"。
    LDFLAGS  += -Wl,-rpath,$(OPENSSL_PREFIX)/lib
endif

# --- SQL(可选):sql_query / sql_write 的 SQLite 后端 ----------------------
# 与 openssl 同款「有就用、没有只是缺」的口径:能用 $(CC) 编过
# `#include <sqlite3.h>` 就把 src/builtins_sql.c 编进去(-DHAVE_SQLITE=1 +
# -lsqlite3);探测不到时本树照样能编,sql_* 仍在类型检查与运行时注册,
# 调用时明确报 "built without libsqlite3" 而不是静默缺失或 undefined。
# 探测用编译试编而不是 wildcard:macOS 的 SDK 头不在 /usr/include 下,
# Linux 只有装了 libsqlite3-dev 才有头文件,一条试编把两种口径都盖住。
# 注意 conftest 里不能出现 '#': make 解析期把它当注释吃掉会砍断 $(shell),
# 所以用 -include sqlite3.h 让编译器代为预包含。
# Windows/mingw 的 sysroot 没有 sqlite3,自然落进 stub 分支(与宿主
# Makefile 摘 -lsqlite3 的口径一致)。
# SQLITE_PREFIX points at a dev tree holding include/sqlite3.h and
# lib/libsqlite3.a (e.g. a vendored mingw64 opt tree). Empty = the
# compiler's default include/link paths (Linux libsqlite3-dev, macOS SDK).
SQLITE_PREFIX ?=
SQLITE_INC   := $(if $(SQLITE_PREFIX),-I$(SQLITE_PREFIX)/include,)
SQLITE_LIBS  := $(if $(SQLITE_PREFIX),-L$(SQLITE_PREFIX)/lib -lsqlite3,-lsqlite3)
SQLITE_CONF := $(shell printf 'int main(void){return 0;}\n' > build_conftest.c 2>/dev/null && $(CC) $(CFLAGS) $(SQLITE_INC) -include sqlite3.h -c build_conftest.c -o build_conftest.o 2>/dev/null && echo 1; rm -f build_conftest.c build_conftest.o)
HAVE_SQLITE := $(if $(strip $(SQLITE_CONF)),1,0)
ifeq ($(HAVE_SQLITE),1)
    SRCS     += src/builtins_sql.c
    CFLAGS   += -DHAVE_SQLITE=1 -DLUME_HAS_SQLITE=1 $(SQLITE_INC)
    LDFLAGS  += $(SQLITE_LIBS)
    # Native backends (--compile-text / --compile): the runtime helper and
    # the link step are built by backend.c / backend_llvm.c at lume-core
    # runtime, so they need the sqlite include/lib flags spelled at build
    # time. Backslash-escaped quotes (like LUME_RT_SRC above) survive the
    # Windows command line; the library dir travels separately (no embedded
    # spaces), and the backends append -lsqlite3 themselves.
    CFLAGS += -DLUME_SQLITE_INC=\"$(SQLITE_INC)\" \
              -DLUME_SQLITE_LIBDIR=\"$(if $(SQLITE_PREFIX),$(SQLITE_PREFIX)/lib,)\"
endif
CFLAGS += -DLUME_HAS_SQLITE=$(HAVE_SQLITE)

# --- Windows / mingw-w64 native port -----------------------------------
# HTTP/TLS is opted out: builtins_http.c is excluded and LUME_HAS_HTTP is
# forced off, so the always-compiled b_http_* wrappers bind to the
# native_http_unavailable stubs in builtins.c instead of the (excluded)
# real implementation. --watch is already compiled out by #ifdef _WIN32 in
# main.c. The remaining platform spots (mkdir/flock/realpath) are handled
# with shims in the source, so a plain `make` in an MSYS2 mingw64 shell
# builds bin/lume-core.exe.
ifeq ($(IS_WINDOWS),1)
    SRCS := $(filter-out src/builtins_http.c src/builtins_spawn.c src/builtins_peer.c src/builtins_delegate.c,$(SRCS))
    HAVE_OPENSSL := 0
    LUME_HAS_HTTP := 0
    LUME_HAS_SPAWN := 0
    LUME_HAS_PEER := 0
    LUME_HAS_DELEGATE := 0
    # bridge_serve.c / bridge_native.c link against winsock (winsock2.h).
    LDFLAGS_EXTRA += -lws2_32
    # builtins_crypt.c 的 ed25519_keypair() 在 Windows 走 BCryptGenRandom。
    # -lbcrypt 只是 bcrypt.dll 的 import lib, 系统自带, 不引入新运行时依赖。
    # 注意 LDFLAGS 是递归展开($(LDFLAGS_EXTRA)), 在这里追加仍会进链接命令。
    LDFLAGS_EXTRA += -lbcrypt
    # POSIX regex for str_match/regex, vendored (see the IS_WINDOWS CFLAGS
    # branch above): compiled into the binary instead of linking -lregex.
    SRCS += src/compat/regex/regcomp.c src/compat/regex/regexec.c \
            src/compat/regex/regerror.c src/compat/regex/tre-mem.c
endif
# Propagate the http flag to every TU so builtins.c emits the native_http_*
# stubs exactly when builtins_http.c is excluded (Windows) and not otherwise.
CFLAGS += -DLUME_HAS_HTTP=$(LUME_HAS_HTTP)
CFLAGS += -DLUME_HAS_SPAWN=$(LUME_HAS_SPAWN)
CFLAGS += -DLUME_HAS_PEER=$(LUME_HAS_PEER)
CFLAGS += -DLUME_HAS_DELEGATE=$(LUME_HAS_DELEGATE)

# zlib 的开关按值走, 不按平台走: Windows 在上面已经由 auto 解成 0, 而本机
# `make LUME_ZLIB=0` 会走完全相同的一条 opt-out lane —— 同一段 SRCS 滤除、
# 同一份 interp.c stub, 所以 unavailable-builtins-gate 在 Linux/macOS 上也能
# 验到 Windows 那条路径, 不必等 mingw runner。必须写在 OBJS := 之前。
ifeq ($(LUME_ZLIB),0)
    SRCS := $(filter-out src/builtins_zlib.c,$(SRCS))
else
    # builtins_zlib.c 需要 libz: Linux/macOS 系统自带。交叉构建(NDK 等)由
    # 各自的构建脚本决定 sysroot 里有没有 libz —— 本 Makefile 没有安卓腿。
    LDFLAGS_EXTRA += -lz
endif
CFLAGS += -DLUME_ZLIB=$(LUME_ZLIB)

# 注意:这段必须在 SRCS := 之后 —— 这里用的是 +=,提前写会被上面的 := 盖掉。
ifeq ($(HAVE_LLVM),1)
    SRCS     += src/llvm_codegen.c src/backend_llvm.c
    CFLAGS   += $(shell $(LLVM_CONFIG) --cflags) -DHAVE_LIBLLVM=1
    LDFLAGS  += $(shell $(LLVM_CONFIG) --ldflags) $(shell $(LLVM_CONFIG) --libs core)
endif
OBJS     := $(SRCS:src/%.c=build/%.o)
# everything except main.o: the headless smoke driver calls the VM directly
CORE_OBJS := $(filter-out build/main.o, $(OBJS))

# bridge_native.o inside lume-core.exe must NOT carry the native-sql block
# (-DLUME_HAS_SQLITE): the sql_* runtime references rt.c's container helpers
# (lume_list_*/lume_map_*/lume_error_set), which exist only in the backend's
# link (rt.o + bridge_native.o). The interpreter's copy of bridge_native.o
# exists for the serve{} runtime (lume_srv_*, self-contained). The backends
# recompile bridge_native.c themselves with -DLUME_HAS_SQLITE=1 (backend.c),
# so the real sql symbols are built exactly once, at compile time.
build/bridge_native.o: src/bridge_native.c | build
	$(CC) $(filter-out -DLUME_HAS_SQLITE=1,$(CFLAGS)) -c $< -o $@

# 变体构建(build-asan / build-pack / build-fuzz)的 bridge_native.o 也必须摘掉
# -DLUME_HAS_SQLITE=1: 与 build/ 同口径。否则解释器那份 bridge_native.o 会引用
# rt.c 的容器助手(lume_error_set 等, 仅 backend 链接里存在), HAVE_SQLITE=1 时
# 变体二进制链接报 undefined reference。普通 build/ 早这么做了, 这里补齐三处。
# 不能把 filter-out 撒到整条变体 CFLAGS 上 —— 那样会把 builtins_sql.c 需要的
# -DLUME_HAS_SQLITE=1 也摘掉, 反而是另一种断链。
build-asan/bridge_native.o: src/bridge_native.c | build-asan
	$(CC) $(filter-out -DLUME_HAS_SQLITE=1,$(CFLAGS)) $(ASAN_CFLAGS) -c $< -o $@
build-pack/bridge_native.o: src/bridge_native.c | build-pack
	$(CC) $(filter-out -DLUME_HAS_SQLITE=1,$(PACK_CFLAGS)) -c $< -o $@
build-fuzz/bridge_native.o: src/bridge_native.c | build-fuzz
	$(FUZZ_CC) $(filter-out -DLUME_HAS_SQLITE=1,$(CFLAGS)) -fsanitize=fuzzer-no-link,address,undefined -c $< -o $@

# 内部头:任一 * 片的共享声明变化,所有依赖它的 .o 都要重建
INT_HDRS := $(wildcard src/*_internal.h)

# 默认目标必须显式钉死: 73bf046 引入的 build/bridge_native.o 显式规则排在
# 文件最前(原第一条规则是这里的 all), make 会把第一条规则当 .DEFAULT_GOAL ——
# 裸 `make` 只编一个 .o 就退出 0。本机 build/ bin/ 常驻掩盖了这一点,
# 只有干净副本(git archive | tar)能暴露。
.DEFAULT_GOAL := all

all: bin $(TARGET)

# Directory targets: on non-Windows (sh) `mkdir -p` is idempotent and stays
# in the recipe. On Windows, mingw32-make may run recipes under cmd.exe where
# mkdir has no -p and errors on existing directories (and the SHELL env var
# is unreliable - Git Bash injects sh paths even when cmd runs the recipe),
# so the Windows branch creates build/ and bin/ at parse time via a plain
# `$(shell mkdir -p build bin 2>/dev/null)`. The previous form used
# `$(shell cmd /c "if not exist build mkdir build & if not exist bin mkdir
# bin")`, whose `cmd`/`&`/quoting confused the CI make/SHELL into
# "/bin/sh: --: invalid option" + "missing separator" at parse time. CI's
# $(shell) runs /bin/sh, so a bare POSIX `mkdir -p` is robust and needs no
# quoting. The `build: ;` / `bin: ;` empty recipes keep `make -B` from
# failing on directories that already exist.
ifeq ($(strip $(IS_WINDOWS)),)
build:
	mkdir -p build
bin:
	mkdir -p bin
else
$(shell mkdir -p build bin 2>/dev/null)
build: ;
bin: ;
endif

build/%.o: src/%.c src/lume.h $(INT_HDRS) Makefile | build $(AH_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# llvm_codegen.c 文本包含 llvm_cg_{expr,lit,call,stmt,scan}.inc(不是独立 TU,
# 静态符号不变式因此不受影响)。.inc 不是 *_internal.h,INT_HDRS 通配抓不到,
# 显式挂依赖: 改任一 .inc 必须重建 llvm_codegen.o, 否则又是"绿了没生效"。
# 四个构建目录全挂: 变体复刻 build-asan/pack/fuzz/%.o 模式规则时最初没带上这条,
# 改 .inc 后变体二进制继续链旧 .o —— asan 的 libLLVM 腿就这么跑过一次
# "string 别名已在源码里、报错却照旧"的幻绿(实测: src/llvm_cg_call.inc
# 20:41 改完, build-asan/llvm_codegen.o 停在 20:30)。HAVE_LLVM=0 时
# llvm_codegen.c 不在 SRCS, 这条纯前置规则不产生目标, 无害。
LLVM_INCS := $(wildcard src/llvm_cg_*.inc)
build/llvm_codegen.o build-asan/llvm_codegen.o \
build-pack/llvm_codegen.o build-fuzz/llvm_codegen.o: $(LLVM_INCS)

# codegen_call.c 同理拆成 src/cgcall_*.inc(单 TU, 静态符号不变式不受影响)。
# 同样挂四个构建目录: 变体规则漏了这条就还是"改了片段、变体跑旧 .o"。
CG_CALL_INCS := $(wildcard src/cgcall_*.inc)
build/codegen_call.o build-asan/codegen_call.o \
build-pack/codegen_call.o build-fuzz/codegen_call.o: $(CG_CALL_INCS)

# codegen_sig.c 同样是一层索引 + src/csig_*.inc(单 TU)。四个构建目录都要挂:
# 漏一个, 改片段后那个变体就会继续链旧 .o(见上面 LLVM_INCS 的教训)。
CSIG_INCS := $(wildcard src/csig_*.inc)
build/codegen_sig.o build-asan/codegen_sig.o \
build-pack/codegen_sig.o build-fuzz/codegen_sig.o: $(CSIG_INCS)

# builtins_math.c 早就是聚合层(头部注释里列着四个 .inc), 但一直没挂依赖:
# 改 builtins_math_*.inc 里任何一行, builtins_math.o 都不会重建。量化那几个
# 片段本身又各自拆成了子片段, 所以这里用两级通配一起兜住。
MATH_INCS := $(wildcard src/builtins_math*.inc)
build/builtins_math.o build-asan/builtins_math.o \
build-pack/builtins_math.o build-fuzz/builtins_math.o: $(MATH_INCS)

# codegen_expr.c 同理拆成 src/cgexpr_*.inc(单 TU)。四个构建目录都要挂。
CGEXPR_INCS := $(wildcard src/cgexpr_*.inc)
build/codegen_expr.o build-asan/codegen_expr.o \
build-pack/codegen_expr.o build-fuzz/codegen_expr.o: $(CGEXPR_INCS)

# interp.c 是八段 interp_*.inc 的索引(单 TU)。同理:漏挂就会改片段后链旧对象。
INTERP_INCS := $(wildcard src/interp_*.inc)
build/interp.o build-asan/interp.o \
build-pack/interp.o build-fuzz/interp.o: $(INTERP_INCS)

# bridge_serve.c 是七段 bridge_serve_*.inc 的索引(单 TU)。同理。
BSERVE_INCS := $(wildcard src/bridge_serve_*.inc)
build/bridge_serve.o build-asan/bridge_serve.o \
build-pack/bridge_serve.o build-fuzz/bridge_serve.o: $(BSERVE_INCS)

# builtins_http.c 是八段 builtins_http_*.inc 的索引(单 TU)。关掉 HTTP 时整个
# 文件连同片段一起不进 SRCS,这条规则就只对启用 HTTP 的目录有意义。
HTTP_INCS := $(wildcard src/builtins_http_*.inc)
build/builtins_http.o build-asan/builtins_http.o \
build-pack/builtins_http.o build-fuzz/builtins_http.o: $(HTTP_INCS)

# bridge_native.c 是七段 bridge_native_*.inc 的索引(单 TU)。它只在 native/服务端
# 路径上、且 g_sql_http 片段整段受 LUME_HAS_SQLITE 守卫。
BNATIVE_INCS := $(wildcard src/bridge_native_*.inc)
build/bridge_native.o build-asan/bridge_native.o \
build-pack/bridge_native.o build-fuzz/bridge_native.o: $(BNATIVE_INCS)

# typecheck.c 是七段 typecheck_*.inc 的索引(单 TU)。typecheck_expr.c /
# typecheck_stmt.c 不在这套片段里 —— 它们是独立 TU, 有自己的 .o。
TYPECHECK_INCS := $(wildcard src/typecheck_*.inc)
build/typecheck.o build-asan/typecheck.o \
build-pack/typecheck.o build-fuzz/typecheck.o: $(TYPECHECK_INCS)

# parser_expr.c 是六段 parser_expr_*.inc 的索引(单 TU)。片段按优先级链切,
# 与 codegen_expr 的 cgexpr_*.inc、typecheck 的规则段同一套切面对位。
PEXPR_INCS := $(wildcard src/parser_expr_*.inc)
build/parser_expr.o build-asan/parser_expr.o \
build-pack/parser_expr.o build-fuzz/parser_expr.o: $(PEXPR_INCS)

# codegen_stmt.c 是六段 codegen_stmt_*.inc 的索引(单 TU)。d_route/e_ret 两段
# 只在 native server 那条路径上被调用到，但都在同一个 TU 里编。
CGSTMT_INCS := $(wildcard src/codegen_stmt_*.inc)
build/codegen_stmt.o build-asan/codegen_stmt.o \
build-pack/codegen_stmt.o build-fuzz/codegen_stmt.o: $(CGSTMT_INCS)

# codegen.c 是五段 codegen_*.inc 的索引(单 TU)。codegen_stmt_*.inc 是另一个
# TU(codegen_stmt.c)的片段, 用 filter-out 排掉, 否则改语句后端会连累这里重编。
CG_INCS := $(filter-out src/codegen_stmt_%.inc,$(wildcard src/codegen_*.inc))
build/codegen.o build-asan/codegen.o \
build-pack/codegen.o build-fuzz/codegen.o: $(CG_INCS)

# builtins.c 是七段 builtins_*.inc 的索引(单 TU)。builtins_http_*.inc 与
# builtins_math*.inc 属于另两个 TU，filter-out 排掉，否则改 HTTP 或数学内建会
# 连累这里重编。
BUILTINS_INCS := $(filter-out src/builtins_http_%.inc src/builtins_math%.inc,\
                  $(wildcard src/builtins_*.inc))
build/builtins.o build-asan/builtins.o \
build-pack/builtins.o build-fuzz/builtins.o: $(BUILTINS_INCS)

# codegen_scan.c 是七段 codegen_scan_*.inc 的索引(单 TU)。其中 c_call/d_str/
# e_tail 三段切在 infer_node_type 同一个函数体内的语句边界上。
CSCAN_INCS := $(wildcard src/codegen_scan_*.inc)
build/codegen_scan.o build-asan/codegen_scan.o \
build-pack/codegen_scan.o build-fuzz/codegen_scan.o: $(CSCAN_INCS)

# 两个源树卫生门禁。check-frag-refs：每个 src/*.inc 必须恰好被一个文件
# include（孤儿片段不进任何编译，悬空 include 只在编到那个 TU 时才炸）；
# check-file-size：任何一个 .c/.inc 不得超过 1000 行 —— 拆分的目的就是不让
# 单个文件大到读不完，这条线放在门禁里而不是注释里。
check-frag-refs:
	@chmod +x tests/check-frag-refs.sh
	@./tests/check-frag-refs.sh

check-file-size:
	@chmod +x tests/check-file-size.sh
	@./tests/check-file-size.sh

# check-errv-frees：类型门拒绝一个「已经求值出来」的值时，必须先把那个 %tN 名字
# 释放掉（`Val a = cg_expr(...)` 之后 `if (!a.v || !a.ty || 类型不对) ERRV` 就是
# 典型形状）。这类泄漏真跑 `lume build` 看不见——进程随即退出——但在 fuzz 里是实打
# 实的 4 字节漏，2026-12-13 三轮战役手工找出 20 多个同型点。改成门禁的意思是：下
# 一个内建的类型门写错，红在 `make check`，而不是红在 CI 的 fuzz 战役上。
# 覆盖面有意收窄到 `!x.v ||` 这一种形状：`!x.v`（求值就失败，没东西可放）和
# `if (!fn)`（`map_put_fn` 那种按目标类型判断的）都不在此列。
check-errv-frees:
	@if ! command -v python3 >/dev/null 2>&1; then \
	  echo "errv-frees: python3 not found, skipped"; exit 0; fi
	@python3 tests/check-errv-frees.py --self-test
	@python3 tests/check-errv-frees.py

# 片段依赖全靠 $(wildcard)：模式里拼错一个字符，集合就静默变成空，依赖随之
# 消失，变体目录会链旧 .o —— 正是这套 *_INCS 一开始要防的幻绿。下面这条门禁
# 只问一件事：每个集合是否至少解析到一个文件（新增集合记得加进 INCS_SETS）。
INCS_SETS := LLVM_INCS CG_CALL_INCS CSIG_INCS MATH_INCS CGEXPR_INCS \
             INTERP_INCS BSERVE_INCS HTTP_INCS BNATIVE_INCS \
             TYPECHECK_INCS PEXPR_INCS CGSTMT_INCS CG_INCS BUILTINS_INCS CSCAN_INCS

# 循环交给 make 的 foreach 展开：集合名是 make 变量名，$($(v)) 只有在
# foreach 里才取得到值（写成 shell 的 for v 时 $(v) 是空的，会把全部集合当成空）。
check-inc-globs:
	@fail=0; \
	$(foreach v,$(INCS_SETS),set -- $($(v)); \
	  if [ $$# -eq 0 ]; then echo "FAIL check-inc-globs: $(v) resolved to no files -- wildcard typo?"; fail=1; fi; ) \
	if [ $$fail -eq 0 ]; then echo "ok check-inc-globs: $(words $(INCS_SETS)) fragment sets resolve"; else exit 1; fi

# The vendored regex sources share tre.h + regex.h; INT_HDRS (src/*_internal.h)
# does not reach into src/compat/regex, so wire the dependency explicitly —
# otherwise editing tre.h (e.g. the `hidden` compatibility shim) leaves stale
# objects behind, the "green but not in effect" failure mode again.
build/compat/regex/%.o: src/compat/regex/tre.h src/compat/regex/regex.h

# Same wiring for the vendored SHA-256 (sha256.h shared by the one .c here);
# INT_HDRS cannot see it, so editing the header would leave a stale object.
build/compat/sha256/%.o: src/compat/sha256/sha256.h

# SHA-512 与 Ed25519 同理：各自一个 .c + 一个头，头改了必须重编。
build/compat/sha512/%.o: src/compat/sha512/sha512.h
build/compat/ed25519/%.o: src/compat/ed25519/ed25519.h src/compat/sha512/sha512.h
build/compat/chacha20poly1305/%.o: src/compat/chacha20poly1305/chacha20poly1305.h

# HAVE_LIBLLVM is a compile-time macro, so it is baked into main.o, not only
# into llvm_codegen.o. Rebuilding only the libLLVM translation units after
# llvm-config showed up (or after a version bump) links a half-fresh binary:
# the new IR emitter, the old refusal branch, and `--compile-llvm` still
# answering "needs a build with libLLVM". Making the probe result a prerequisite
# rebuilds the whole batch the moment it changes — including the first time it
# goes from empty to found, which is the case above.
$(OBJS): $(LLVM_CONFIG_PATH)

$(TARGET): $(OBJS) $(AH_LIB) | bin
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(AH_LIB) $(LDFLAGS) -lm

# fsroot-test 依赖 POSIX /tmp 的 realpath 语义, Windows 上不适用(见该目标
# 注释)。windows.yml 同样跑 `make check`, 以前 crypto-test 先红把它挡住了;
# crypto 修好后它就成了下一个红灯。按平台摘掉, Linux/macOS 仍真跑。
ifeq ($(IS_WINDOWS),1)
CHECK_UNIT_TESTS := crypt-test crypto-test ed25519-test builtins-test multipart-test vm-reuse-test
else
CHECK_UNIT_TESTS := crypt-test crypto-test ed25519-test builtins-test multipart-test vm-reuse-test fsroot-test
endif
# Opted-out builtins only have a diagnostic to assert on the Windows lane:
# POSIX builds compile builtins_http.c / builtins_spawn.c and seed the real
# implementations, while Windows forces LUME_HAS_HTTP=0 / LUME_HAS_SPAWN=0.
ifeq ($(IS_WINDOWS),1)
UNAVAILABLE_GATE := unavailable-builtins-gate
else
UNAVAILABLE_GATE :=
endif
# P14 emitter gate is part of the fast leg on every lane (ci.yml / release.yml
# / windows.yml all run `make check`). It is command-only and needs no binary
# beyond `all`, so it cannot be skipped by a stale target file.
# `lint` is a prerequisite rather than a separate CI step: it is cheap (one
# -fsyntax-only pass, no objects) and every lane that runs `make check` then
# covers the warning set of whichever compiler it uses — gcc on ubuntu,
# clang on macOS, gcc 13 in the bookworm container. Leaving it out of here is
# what let the target stay red for two months (2026-10).
check: all lint ir-check check-rt-parts check-quant-pairs check-inc-globs check-frag-refs check-file-size check-errv-frees backend-parity special-fn-parity $(CHECK_UNIT_TESTS) spawn-native-gate stream-native-gate sse-native-gate peer-native-gate delegate-native-gate chacha20poly1305-gate stats-numeric-gate check-run-gate typecheck-empty-list-arg-gate vm-stats-native-gate gc-request-boundary-gate $(UNAVAILABLE_GATE)
	@for f in $(EXAMPLES); do ./$(TARGET) --check $$f || exit 1; done

# 原生后端端到端: --compile 产出可执行, 跑一遍再和解释器口径下的期望比对。
# 产物落在 out/<stem>, 同时落 out/<stem>.ll / .o, 链接失败时可以直接看 IR。
# 默认原生路径。--compile 现在走的是「默认后端」:编进 libLLVM 就用 libLLVM
# (IR 由 LLVM 自己校验形状),没编就用文本后端;想固定用文本走 make native-text。
native: all
	@set -e; \
	stem=$$(basename "$(NATIVE_EX)" .lume); \
	./$(TARGET) --compile $(NATIVE_EX); \
	./out/$$stem > out/$$stem.log; \
	if diff -u tests/$$stem.expected out/$$stem.log > out/$$stem.diff; then \
	    echo "PASS native $$stem"; \
	else \
	    echo "FAIL native $$stem"; cat out/$$stem.diff; exit 1; \
	fi

# 文本后端端到端(--compile-text): 手写 IR 文本 + clang -O2 收尾。显式指定,
# 这样即使本机编进了 libLLVM 也能固定走这条回归路径。
native-text: all
	@set -e; \
	stem=$$(basename "$(NATIVE_EX)" .lume); \
	./$(TARGET) --compile-text $(NATIVE_EX); \
	./out/$$stem > out/$$stem.log; \
	if diff -u tests/$$stem.expected out/$$stem.log > out/$$stem.diff; then \
	    echo "PASS native-text $$stem"; \
	else \
	    echo "FAIL native-text $$stem"; cat out/$$stem.diff; exit 1; \
	fi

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

# The TODO file marks closed decisions with [x] as well as landed work, so an
# unchecked box is the only thing that means "pending here". This prints that
# queue and nothing else -- the file is long on purpose (the reasoning for what
# we decided *against* is the useful part), and reading it end to end to find
# out whether anything is left is exactly what went wrong before.
todo:
	@grep -n '^ *- \[ \]' TODO.md || echo "TODO.md: nothing pending"

# `build` / `bin` / `build-asan` are listed too even though they are also real
# directory names: their recipe is just `mkdir -p`, so claiming them phony
# costs nothing and stops make from ever trying to "rebuild" the directory
# after a `make clean` removed it.
# The *-test / lint / parity legs below are command-only targets: without
# .PHONY, a stray file with the same name silently makes make skip the whole
# test.  `out` / `build-fuzz` are order-only prerequisites (`| out`), so
# claiming them phony costs nothing and keeps them in the same list as the
# other mkdir-only directory targets above.
.PHONY: all build bin build-asan build-pack check dump vscode-cpp test clean asan native native-text \
         native-llvm native-bench native-consistency crypt-test crypto-test ed25519-test backend-parity pack packcheck \
         treecheck privacycheck privacy-audit ir-check check-inc-globs check-frag-refs \
         check-file-size check-errv-frees special-fn-parity collection-key-parity try-parity bitops-parity print-parity ssrf-parity files-parity \
         letexpr-top-test letpat-test fuzz fuzz-ci fuzz-llvm fuzz-driver vm-reuse-test ai-verify ai-verify-loop for-in-gc-test \
         fsroot-test spawn-test check-rt-parts spawn-native-gate stream-native-gate unavailable-builtins-gate serve-sigpipe-gate http-stream-test check-version lib-compat lib-backends static-cache-test \
         ai-produce \
         arity-test asan-compile build-fuzz builtins-test multipart-test case-parity docroot-test enum-test eq2-test \
         http-noproxy-test interp2-test letexpr-test lint localfn-test map-index-test match2-test out \
         range-test route-cap-test sci-test sql-test ternary-test trailing-closure-test tuple-test zlib-test \
         todo check-run-gate typecheck-empty-list-arg-gate sweep
# crypt_sha512 内建单测（glibc 生成 $6$ / macOS 平台报错 都算 PASS）。
crypt-test: all
	@./$(TARGET) tests/test-crypt.lume > /tmp/lume-crypt-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-crypt-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-crypt-test.out; then \
		echo "==> crypt tests failed (rc=$$rc)"; exit 1; fi; \
	echo "==> crypt all tests passed"

# tests/test-zlib.lume —— inflate/deflate 五个内建的往返、容器魔数、外部
# gzip/zlib 流、内嵌 NUL 与坏输入。形状照 crypt-test(interp-only)。
# 外部产物是钉死进 .lume 的 base64 常量(python zlib/gzip 生成), 所以这条腿
# 不依赖 python, 也不会因为本机 zlib 版本不同而漂 —— 它验的是「容器口径对
# 外兼容」, 不是「我们自己能 round-trip 自己」。
# 第二条腿带 LUME_ZLIB_MAX=4096 重跑同一份用例: 文件里那个「放大样本」在默认
# 上限(64 MiB)下必须解得开、在 4096 下必须被拒。同一份输入两侧都断, 才证明
# 闸门真卡在中间, 而不是两边碰巧都过。
zlib-test: all
	@./$(TARGET) tests/test-zlib.lume > /tmp/lume-zlib-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-zlib-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-zlib-test.out; then \
		echo "==> zlib tests failed (rc=$$rc)"; exit 1; fi; \
	env LUME_ZLIB_MAX=4096 ./$(TARGET) tests/test-zlib.lume > /tmp/lume-zlib-cap.out 2>&1; \
	rc=$$?; grep -E 'LUME_ZLIB_MAX|放大样本' /tmp/lume-zlib-cap.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-zlib-cap.out; then \
		echo "==> zlib LUME_ZLIB_MAX leg failed (rc=$$rc)"; exit 1; fi; \
	echo "==> zlib all tests passed (default + capped leg)"

# sha256 / hmac_sha256 内建单测（已知向量 + 负例；纯 C 实现，全平台一致）。
crypto-test: all
	@./$(TARGET) tests/test-crypto.lume > /tmp/lume-crypto-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-crypto-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-crypto-test.out; then \
		echo "==> crypto tests failed (rc=$$rc)"; exit 1; fi; \
	echo "==> crypto all tests passed"

# Ed25519 内建单测（RFC 8032 官方向量 + 伪造拒绝 + 长消息）。
# 与 crypto-test 分开: 后者是纯哈希, 这里是公钥签名, 失败时的排查路径不同。
ed25519-test: all
	@./$(TARGET) tests/test-crypto.lume > /tmp/lume-ed25519-test.out 2>&1; \
	rc=$$?; grep -E "ed25519|FAIL" /tmp/lume-ed25519-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-ed25519-test.out; then \
		echo "==> ed25519 tests failed (rc=$$rc)"; exit 1; fi; \
	echo "==> ed25519 all tests passed"

# LUME_FS_ROOT allowlist 单测（P3 2026-11-04）。Linux leg: Windows 没有
# /tmp 的 realpath 语义, 本地验证用真实目录路径手工跑（见提交说明）。预置
# root 内容后以 LUME_FS_ROOT 跑两轮: 读写全允许; LUME_FS_RO=1 时写拒绝、读
# 仍允许。逃逸路径（.. 解析出 root 外）断言运行时错误。
fsroot-test: all
	@rm -rf /tmp/lume-fsroot; mkdir -p /tmp/lume-fsroot/sub; \
	printf 'secret\n' > /tmp/lume-fsroot/inside.txt; \
	touch /tmp/lume-fsroot/sub/a.txt; \
	LUME_FS_ROOT=/tmp/lume-fsroot ./$(TARGET) tests/test-fs-root.lume /tmp/lume-fsroot > /tmp/lume-fsroot-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-fsroot-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-fsroot-test.out; then \
		echo "==> fsroot tests failed (rc=$$rc)"; exit 1; fi; \
	LUME_FS_ROOT=/tmp/lume-fsroot LUME_FS_RO=1 ./$(TARGET) tests/test-fs-root.lume /tmp/lume-fsroot ro > /tmp/lume-fsroot-ro.out 2>&1; \
	rc=$$?; cat /tmp/lume-fsroot-ro.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-fsroot-ro.out; then \
		echo "==> fsroot ro tests failed (rc=$$rc)"; exit 1; fi; \
	echo "==> fsroot all tests passed"

# P14 gated spawn 单测（2026-11-08）。全程离线、非网络沙箱：只执行
# echo / cat / sleep，不开 socket。三轮缺一不可：
#   locked     — 无 --spawn / LUME_SPAWN，纯 lume-core 二进制必须拒绝一切
#   emptyallow — 只开总闸、不给 LUME_SPAWN_ALLOW，仍须全部拒绝（fail closed）
#   open       — 双闸齐全，走 spawn/proc_read/proc_wait/proc_kill 全链路
# 每轮都同时看 rc 与输出里的 FAIL，防「脚本报 FAIL 但 exit 0」的假绿。
# P14 step 2: trusted executable directories (both macOS split /bin:/usr/bin
# and Linux usrmerge resolve here). SPAWN_ABS is passed to the script for the
# "explicit absolute path" assertions. Do NOT derive it with
# `dirname $(command -v cat)`: a shell shim/brokered-bin earlier in PATH can
# make that point at a wrapper directory that has no echo, which silently
# turns these assertions into a false red. /bin/echo exists on both platforms
# (on usrmerge systems it realpath's into /usr/bin, still inside the roots).
# GH Actions runner images (2026-11) broke that assumption: they replaced
# GNU coreutils with rust coreutils under /usr/lib/cargo/bin, so /bin/echo
# there realpath's OUT of /bin:/usr/bin and rooted resolution refuses it
# (correctly). The spawn-test recipe therefore probes /bin/echo's real
# directory at run time — from the binary itself, never from PATH, so shims
# cannot skew it — and, when it sits outside the defaults, extends the root
# set and points ABS at it. Done in the recipe, not via $(shell): make ends
# a function call at the first unmatched `)`, and shell `case` patterns
# would truncate the probe mid-statement.
SPAWN_ROOTS := /bin:/usr/bin
SPAWN_ABS   := /bin

# P14 emitter gate (decision (a), 2026-11-08): spawn stays interpreter-only.
# A statically compiled lume binary has no VM policy to consult, so a helper
# in rt.c / the two emitters would be an UNGATED child-process primitive. The
# gate asserts no spawn token exists there, that --compile-text still refuses
# the fixture, and (POSIX) that the interpreter leg can still spawn when the
# VM gate is opened. It also self-checks its own matcher. Windows runs the
# static + negative half and skips the POSIX positive control.
# See TODO.md P14 and tests/spawn-native-gate.sh.
spawn-native-gate: all
	@sh tests/spawn-native-gate.sh

# vm_stats() 发射器回归（2026-12-19）：三条腿都要编译并读出字段。这个内置
# 曾经只在解释器里注册，两个发射器一调用就是 "call to unknown function"
# （下游 cicdkit-lume 的 metrics.lume 因此一直红）；接上之后检查器不知道
# 返回形状，m.pid 又会按不透明的 map 读法编出 icmp ptr vs i64。夹具只打印
# 布尔，见 tests/vm-stats.lume。
vm-stats-native-gate: all
	@sh tests/vm-stats-native-gate.sh

# 请求边界回收（2026-12-20）：LUME_GC_REQUEST_BYTES 这个旋钮以前只是报了个 0，
# 机制本身不存在。门禁是一对正负对照 —— 阈值 1 字节时计数必须随请求涨，
# 阈值 0 时必须停在 0 —— 见 tests/gc-request-boundary-gate.sh。
gc-request-boundary-gate: all
	@sh tests/gc-request-boundary-gate.sh

# P17 emitter gate (decision (a) extended to inbound SSE): http_stream stays
# interpreter-only, exactly like spawn. Asserts no stream token exists in the
# emitters/rt.c, that --check still knows http_stream_open, and that
# --compile-text rejects it with "call to unknown function". See TODO.md P17
# and tests/stream-native-gate.sh.
stream-native-gate: all
	@sh tests/stream-native-gate.sh

# P18 emitter gate: server-side SSE push (sse_open/sse_send/sse_close) stays
# interpreter-only, exactly like spawn (P14) and the inbound http_stream_*
# (P17). Asserts no SSE token exists in the emitters/rt.c, that --check still
# knows the names, and that --compile-text rejects them with "call to unknown
# function". See TODO.md P18 and tests/sse-native-gate.sh.
sse-native-gate: all
	@sh tests/sse-native-gate.sh

# P peer 内建 emitter gate（2026-12-17）：peer_* 是 interpreter-only,
# 两个原生后端必须无 peer token 且编译期干净拒绝（call to unknown function）。
peer-native-gate: all
	@sh tests/peer-native-gate.sh

# C delegate 内建 emitter gate（2026-12-17）：delegate_* 是 interpreter-only,
# 两个原生后端必须无 delegate token 且编译期干净拒绝（call to unknown function）。
delegate-native-gate: all
	@sh tests/delegate-native-gate.sh

# ChaCha20-Poly1305（RFC 8439, src/compat/chacha20poly1305）向量门禁：独立编译
# tests/chacha20poly1305_test.c + compat .c（不经主构建, 不依赖 OpenSSL）, 钉死
# §2.8.2 AEAD 向量（ct+tag 与 RFC 一致, 期望值用 Python cryptography 交叉验证）
# + 篡改/错钥/AAD/nonce 断言。对应 docs/PII_AT_REST.md §3.3 的「pinned vectors」。
chacha20poly1305-gate:
	@cc -std=c11 -O2 -Wall -Wextra -Isrc/compat/chacha20poly1305 \
	  tests/chacha20poly1305_test.c src/compat/chacha20poly1305/chacha20poly1305.c \
	  -o /tmp/lume-chacha-gate 2>&1; \
	rc=$$?; \
	if [ $$rc -ne 0 ]; then echo "==> chacha20poly1305-gate: compile failed (rc=$$rc)"; exit 1; fi; \
	/tmp/lume-chacha-gate > /tmp/lume-chacha.out 2>&1; \
	rc=$$?; cat /tmp/lume-chacha.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-chacha.out; then \
	  echo "==> chacha20poly1305-gate: RFC 8439 vectors failed (rc=$$rc)"; exit 1; fi; \
	echo "==> chacha20poly1305-gate: RFC 8439 vectors green"

# Windows lane regression (2026-11-09): when LUME_HAS_HTTP / LUME_HAS_SPAWN
# are off, the names must still be seeded and fail with the clear "unavailable"
# error instead of `undefined variable`. See TODO.md P17 and
# tests/unavailable-builtins-gate.sh.
unavailable-builtins-gate: all
	@sh tests/unavailable-builtins-gate.sh

# P20-3: --check must warn when the script declares a service entrypoint
# (route/server/tool/verbs) but has no top-level run() call. Warning only —
# rc stays 0, so library files that merely declare routes are not broken.
# See TODO.md P20-3 and tests/check-run-gate.sh.
check-run-gate: all
	@sh tests/check-run-gate.sh

# 统计/风险内建的数值口径回归：tests/stats-numeric.lume 断言 skew/kurtosis 的
# G1/G2 调整式、分布函数、相关/回归与 semivariance/sortino/年化口径。脚本只打印
# "stats ok N"，断言失败仅少算一条、rc 仍是 0，所以这里比 N 而不是看 rc——
# skew 少 sqrt(n)、kurtosis 漏 (n-1)^2 那两个 bug 就是这样静默活下来的。
STATS_NUMERIC_OK ?= 23
STATS_FORMAT_OK ?= 14
stats-numeric-gate: all
	@out=$$(./$(TARGET) tests/stats-numeric.lume 2>&1); \
	printf '%s\n' "$$out" | grep -Fq "stats ok $(STATS_NUMERIC_OK)" \
		|| { echo "stats-numeric-gate: expected 'stats ok $(STATS_NUMERIC_OK)'"; printf '%s\n' "$$out"; exit 1; }
	@out=$$(./$(TARGET) tests/strftime-format.lume 2>&1); \
	printf '%s\n' "$$out" | grep -Fq "format ok $(STATS_FORMAT_OK)" \
		|| { echo "stats-numeric-gate: expected 'format ok $(STATS_FORMAT_OK)'"; printf '%s\n' "$$out"; exit 1; }

# 2026-12-13: an argument with no list element type (?[] -- the empty literal or
# an unpinned `let a = [];`) must be rejected where the callee's signature has
# already fixed one. The compiled backends always rejected it; --check did not,
# so it passed programs that would not build. See the script's header.
typecheck-empty-list-arg-gate: all
	@sh tests/typecheck-empty-list-arg-gate.sh

# rt.c 的正文拆在 src/rt_*.inc 里，清单在 src/rt_parts.h（backend.c 用它判
# build/rt.o 是否陈旧）。两边漂移的后果是"改了片段不重建、测试跑旧运行时",
# 而那种幻绿只有对着符号表才发现得了——所以这条门禁必须常驻 check。
check-rt-parts:
	@sh tests/check-rt-parts.sh

# 量化内置的 interp ↔ rt 成对门禁：新增或改名 native_* 却忘了写 lume_bi_*
# 会在这里红（公式漂移另由 quant-consistency / quant-fuzz 覆盖）。
check-quant-pairs:
	@sh tests/check-quant-pairs.sh

# 2026-11-09 SIGPIPE regression: a client that hung up before the response
# used to kill serve() (send_resp_full writes header and body separately, so
# the second send raised SIGPIPE with the default disposition). Windows has
# no SIGPIPE, hence the gate lives in `make test` where the POSIX lanes --
# notably the gcc:13-bookworm container -- actually exercise it. See
# TODO.md P17 and tests/serve-sigpipe-gate.sh.
serve-sigpipe-gate: all
	@sh tests/serve-sigpipe-gate.sh

spawn-test: all
	@ROOTS="/bin:/usr/bin"; ABS="/bin"; \
	for e in /bin/echo /usr/bin/echo; do \
	  d=$$(dirname $$(realpath $$e 2>/dev/null) 2>/dev/null); \
	  if [ -n "$$d" ] && ! printf '%s' "$$d" | grep -qE '^/(bin|usr/bin)(/|$$)'; then ROOTS="$${ROOTS}:$$d"; ABS="$$d"; break; fi; \
	done; \
	env -u LUME_SPAWN -u LUME_SPAWN_ALLOW -u LUME_SPAWN_ROOT ./$(TARGET) tests/spawn-smoke.lume locked > /tmp/lume-spawn-locked.out 2>&1; \
	rc=$$?; cat /tmp/lume-spawn-locked.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-spawn-locked.out; then \
	  echo "==> spawn locked tests failed (rc=$$rc)"; exit 1; fi; \
	env -u LUME_SPAWN_ALLOW -u LUME_SPAWN_ROOT LUME_SPAWN=1 ./$(TARGET) tests/spawn-smoke.lume emptyallow > /tmp/lume-spawn-empty.out 2>&1; \
	rc=$$?; cat /tmp/lume-spawn-empty.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-spawn-empty.out; then \
	  echo "==> spawn emptyallow tests failed (rc=$$rc)"; exit 1; fi; \
	LUME_SPAWN=1 LUME_SPAWN_ALLOW=echo,cat,sleep LUME_SPAWN_ROOT=$$ROOTS ./$(TARGET) tests/spawn-smoke.lume open > /tmp/lume-spawn-open.out 2>&1; \
	rc=$$?; cat /tmp/lume-spawn-open.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-spawn-open.out; then \
	  echo "==> spawn open tests failed (rc=$$rc)"; exit 1; fi; \
	outside=$$(mktemp -d); \
	printf '#!/bin/sh\necho ESCAPED\n' > $$outside/evil; chmod +x $$outside/evil; \
	P14_SECRET=must-not-leak LUME_SPAWN=1 \
	  LUME_SPAWN_ALLOW=echo,env,$$ABS/echo,$$outside/evil,/etc/hosts \
	  LUME_SPAWN_ROOT=$$ROOTS \
	  ./$(TARGET) tests/spawn-smoke.lume rooted $$ABS $$outside > /tmp/lume-spawn-rooted.out 2>&1; \
	rc=$$?; cat /tmp/lume-spawn-rooted.out; rm -rf $$outside; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-spawn-rooted.out; then \
	  echo "==> spawn rooted tests failed (rc=$$rc)"; exit 1; fi; \
	env -u LUME_SPAWN_ROOT LUME_SPAWN=1 \
	  LUME_SPAWN_ALLOW=echo,$$ABS/echo \
	  ./$(TARGET) tests/spawn-smoke.lume abspath $$ABS > /tmp/lume-spawn-abspath.out 2>&1; \
	rc=$$?; cat /tmp/lume-spawn-abspath.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-spawn-abspath.out; then \
	    echo "==> spawn abspath tests failed (rc=$$rc)"; exit 1; fi; \
	LUME_SPAWN=1 LUME_SPAWN_ALLOW=sh LUME_SPAWN_ROOT=$$ROOTS ./$(TARGET) tests/spawn-smoke.lume stream > /tmp/lume-spawn-stream.out 2>&1; \
	rc=$$?; cat /tmp/lume-spawn-stream.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-spawn-stream.out; then \
	  echo "==> spawn stream tests failed (rc=$$rc)"; exit 1; fi; \
	LUME_SPAWN_ROOT=/definitely/not/a/lume-root ./$(TARGET) --check tests/spawn-smoke.lume > /tmp/lume-spawn-badroot.out 2>&1; \
	if [ $$? -eq 0 ] || ! grep -q 'does not resolve' /tmp/lume-spawn-badroot.out; then \
	  echo "==> spawn invalid LUME_SPAWN_ROOT not rejected at startup"; cat /tmp/lume-spawn-badroot.out; exit 1; fi; \
	echo "ok   spawn: invalid LUME_SPAWN_ROOT fails at startup"; \
	echo "==> spawn all tests passed (locked + emptyallow + open + rooted + abspath + stream + badroot)"

# P peer_* 内建（builtins_peer.c, 2026-12-17）：门禁 fail-closed + 单测 +
# 已见 nonce 表（§7.2 防重放加强）+ 双节点 e2e。各步断言, 任何 FAIL / 非零退出即红。
peer-test: all
	@env -u LUME_PEER ./$(TARGET) tests/peer-gate.lume > /tmp/lume-peer-gate.out 2>&1; \
	rc=$$?; cat /tmp/lume-peer-gate.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-peer-gate.out; then \
	  echo "==> peer gate test failed (rc=$$rc)"; exit 1; fi; \
	PEER_SHARED=unit-key PEER_NAME=unit-node ./$(TARGET) --peer tests/peer.lume > /tmp/lume-peer-unit.out 2>&1; \
	rc=$$?; cat /tmp/lume-peer-unit.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-peer-unit.out; then \
	  echo "==> peer unit test failed (rc=$$rc)"; exit 1; fi; \
	NDIR=$$(mktemp -d); \
	PEER_SHARED=unit-key PEER_NAME=unit-node PEER_NONCE_DIR=$$NDIR ./$(TARGET) --peer tests/peer-nonce-table.lume > /tmp/lume-peer-nonce.out 2>&1; \
	rc=$$?; cat /tmp/lume-peer-nonce.out; \
	rm -rf $$NDIR; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-peer-nonce.out; then \
	  echo "==> peer nonce-table test failed (rc=$$rc)"; exit 1; fi; \
	./tests/peer-e2e.sh > /tmp/lume-peer-e2e.out 2>&1; \
	rc=$$?; cat /tmp/lume-peer-e2e.out; \
	if [ $$rc -ne 0 ]; then \
	  echo "==> peer e2e test failed (rc=$$rc)"; exit 1; fi; \
	echo "==> peer all tests passed (gate + unit + nonce-table + e2e)"

# C delegate_* 内建（builtins_delegate.c, 2026-12-17）：门禁 fail-closed + 单测
# + 假 executor 往返。三步各断言, 任何 FAIL / 非零退出即红。
delegate-test: all
	@env -u LUME_DELEGATE ./$(TARGET) tests/delegate-gate.lume > /tmp/lume-delegate-gate.out 2>&1; \
	rc=$$?; cat /tmp/lume-delegate-gate.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-delegate-gate.out; then \
	  echo "==> delegate gate test failed (rc=$$rc)"; exit 1; fi; \
	DELEGATE_TASK_DIR=/tmp/lume-delegate-unit ./$(TARGET) --delegate tests/delegate.lume > /tmp/lume-delegate-unit.out 2>&1; \
	rc=$$?; cat /tmp/lume-delegate-unit.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-delegate-unit.out; then \
	  echo "==> delegate unit test failed (rc=$$rc)"; exit 1; fi; \
	./tests/delegate-e2e.sh > /tmp/lume-delegate-e2e.out 2>&1; \
	rc=$$?; cat /tmp/lume-delegate-e2e.out; \
	if [ $$rc -ne 0 ]; then \
	  echo "==> delegate e2e test failed (rc=$$rc)"; exit 1; fi; \
	./tests/delegate-enc.sh > /tmp/lume-delegate-enc.out 2>&1; \
	rc=$$?; cat /tmp/lume-delegate-enc.out; \
	if [ $$rc -ne 0 ]; then \
	  echo "==> delegate enc test failed (rc=$$rc)"; exit 1; fi; \
	echo "==> delegate all tests passed (gate + unit + e2e + enc)"

# 编译期 arity 闸门回归（2026-10-21）：builtin 参数个数契约在 typecheck 阶段
# 闭环，三后端一致。tests/arity-bad/*.lume 按分支故意少参，必须被 --check 拒绝
# 且诊断关键字钉死（改措辞/改分支都会在这里红）。
arity-test: all
	@set -e; \
	check_arity() { f=$$1; key=$$2; \
	  rc=0; ./$(TARGET) --check tests/arity-bad/$$f.lume > /tmp/lume-arity-bad.out 2>&1 || rc=$$?; \
	  if [ $$rc -eq 0 ] || ! grep -q "$$key" /tmp/lume-arity-bad.out; then \
	    echo "==> arity NEGATIVE $$f not rejected or wrong diag (rc=$$rc):"; cat /tmp/lume-arity-bad.out; exit 1; fi; \
	  echo "ok   arity-bad $$f: rejected with accurate diag"; }; \
	check_arity fixed-1 "expects 1 argument(s), got 0"; \
	check_arity fixed-2 "expects 2 argument(s), got 1"; \
	check_arity fixed-3 "expects 3 argument(s), got 2"; \
	check_arity variadic-1 "expects at least 1 argument(s), got 0"; \
	check_arity variadic-2 "expects at least 2 argument(s), got 1"; \
	check_arity bounded-over "expects at most 3 argument(s), got 4"; \
	echo "==> arity compile-time gate regression passed"

# sort() / str_match() / regex() 通用内建回归(解释器路径, 与 json() 一致)。
builtins-test: all
	@./$(TARGET) tests/builtins-sort-regex.lume > /tmp/lume-builtins-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-builtins-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-builtins-test.out; then \
		echo "==> builtins tests failed (rc=$$rc)"; exit 1; fi; \
	echo "==> builtins all tests passed"

# tests/nul-binary-safe.lume — 内嵌 NUL / 二进制字符串断言合集（P13 header
# ABI + regex_nul.h + builtins_str.c 长度贯穿的收口回归）。三条腿各自跑
# 一遍、各自断言零 FAIL：len/比较/拼接/substr、base64/sha256/hmac、
# const_time_eq、ed25519、str_match/regex、multipart，以及 split/join/
# replace/upper/lower/trim/contains。这些语义横跨解释器与两个原生后端，
# 任何一处 strlen 回归都应在这里先红。
NUL_LEGS := interp text
ifeq ($(HAVE_LLVM),1)
NUL_LEGS += llvm
endif

nul-test: all
	@mkdir -p out; \
	for leg in $(NUL_LEGS); do \
		case $$leg in \
			interp) \
				./$(TARGET) tests/nul-binary-safe.lume > /tmp/lume-nul-interp.out 2>&1 \
				|| { echo "==> nul-test interp leg crashed:"; cat /tmp/lume-nul-interp.out; exit 1; } ;; \
			text) \
				./$(TARGET) --compile-text tests/nul-binary-safe.lume -o out/nul-text \
					>/tmp/lume-nul-text-build.out 2>&1 \
				|| { echo "==> nul-test text compile failed:"; tail -30 /tmp/lume-nul-text-build.out; exit 1; } ; \
				./out/nul-text > /tmp/lume-nul-text.out 2>&1 \
				|| { echo "==> nul-test text leg crashed"; exit 1; } ;; \
			llvm) \
				./$(TARGET) --compile-llvm tests/nul-binary-safe.lume -o out/nul-llvm \
					>/tmp/lume-nul-llvm-build.out 2>&1 \
				|| { echo "==> nul-test llvm compile failed:"; tail -30 /tmp/lume-nul-llvm-build.out; exit 1; } ; \
				./out/nul-llvm > /tmp/lume-nul-llvm.out 2>&1 \
				|| { echo "==> nul-test llvm leg crashed"; exit 1; } ;; \
		esac; \
		if grep -q '^FAIL' /tmp/lume-nul-$$leg.out; then \
			echo "==> nul-test $$leg leg failed:"; grep '^FAIL' /tmp/lume-nul-$$leg.out; exit 1; fi; \
	done; \
	echo "==> nul all tests passed ($(NUL_LEGS))"

# multipart(body, content_type) — P13 item (a)。解释器侧完整回归(含 128 KiB
# body 与 NUL-safe part); 三后端值一致性另由 native-consistency 的
# multipart 腿覆盖。make check 与 make test 都挂这个 target: Windows lane
# 只跑 check, POSIX CI 跑 test, 两条路径都要固定 interpreter 实现; 后者
# 再叠加编译产物一致性, 不能只靠 native-consistency 的那一个 fixture。
multipart-test: all
	@./$(TARGET) tests/multipart.lume > /tmp/lume-multipart-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-multipart-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-multipart-test.out; then \
		echo "==> multipart tests failed (rc=$$rc)"; exit 1; fi; \
	echo "==> multipart all tests passed"

# 三元运算符 (2026-10-12): 值/优先级/右结合/int-float 加宽/map 值位置/
# 与 `f()?` 传播后缀的前瞻消歧/惰性分支。解释器口径; 三后端一致值由
# native-consistency 覆盖。
ternary-test: all
	@./$(TARGET) tests/ternary.lume > /tmp/lume-ternary-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-ternary-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-ternary-test.out; then \
		echo "==> ternary tests failed (rc=$$rc)"; exit 1; fi; \
	set -e; \
	check_bad_t() { f=$$1; key=$$2; \
	  rc=0; ./$(TARGET) --check tests/ternary-bad/$$f.lume > /tmp/lume-ternary-bad.out 2>&1 || rc=$$?; \
	  if [ $$rc -eq 0 ] || ! grep -q "$$key" /tmp/lume-ternary-bad.out; then \
	    echo "==> ternary NEGATIVE $$f not rejected or wrong diag (rc=$$rc):"; cat /tmp/lume-ternary-bad.out; exit 1; fi; \
	  echo "ok   ternary-bad $$f: rejected with accurate diag"; }; \
	check_bad_t if-no-else "an if-expression needs an else branch"; \
	check_bad_t if-arm-type "ternary branches have different types"; \
	echo "==> ternary all tests passed"

# 尾随闭包 f(args) { |x| body } (2026-10-14): 纯解析器层糖, 折叠成普通
# N_FUNC_LIT 实参——表达式体(隐式 return)/多语句体+末尾值/尾随 ; 弃值/
# 零参 { || expr }(lexer 把两个 | 融合成 TOK_OR)/嵌套/return 位置/语句体/
# 注解参数/捕获, 以及条件位花括号不被吞的回归。三后端一致值(含 void 结果
# 取 null 的修复)由 native-consistency 覆盖。
trailing-closure-test: all
	@./$(TARGET) tests/trailing-closure.lume > /tmp/lume-tc-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-tc-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-tc-test.out; then \
		echo "==> trailing-closure tests failed (rc=$$rc)"; exit 1; fi; \
	if [ $$(grep -c PASS /tmp/lume-tc-test.out) -ne 16 ]; then \
		echo "==> trailing-closure assertion count is not 16"; exit 1; fi; \
	set -e; \
	check_bad_tc() { f=$$1; key=$$2; \
	  rc=0; ./$(TARGET) --check tests/trailing-closure-bad/$$f.lume > /tmp/lume-tc-bad.out 2>&1 || rc=$$?; \
	  if [ $$rc -eq 0 ] || ! grep -q "$$key" /tmp/lume-tc-bad.out; then \
	    echo "==> trailing-closure NEGATIVE $$f not rejected or wrong diag (rc=$$rc):"; cat /tmp/lume-tc-bad.out; exit 1; fi; \
	  echo "ok   trailing-closure-bad $$f: rejected with accurate diag"; }; \
	check_bad_tc no-pipe "expected ), got {"; \
	check_bad_tc bad-param "trailing closure parameters must be plain names"; \
	check_bad_tc unclosed "expected }, got end of input"; \
	check_bad_tc bad-annotation "unknown type 'nosuchtype'"; \
	check_bad_tc extra-arg "function expects 0 argument(s), got 1"; \
	echo "==> trailing-closure all tests passed"

# enum + match (2026-10-12): 解释器 19 断言全 PASS; 8 个编译期拒绝各断言
# 自己的诊断句(穷尽性/未知变体/重复臂/arity/载荷类型/非 enum match/构造名
# 遮蔽/bind 数); 双原生后端同文件跑出同一份输出。值语义的横向一致由
# native-consistency.lume 的 enum 探针段覆盖。
enum-test: all
	@./$(TARGET) tests/enum.lume > /tmp/lume-enum-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-enum-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-enum-test.out; then \
		echo "==> enum tests failed (rc=$$rc)"; exit 1; fi; \
	set -e; \
	check_bad() { f=$$1; key=$$2; \
	  rc=0; ./$(TARGET) --check tests/enum-bad/$$f.lume > /tmp/lume-enum-bad.out 2>&1 || rc=$$?; \
	  if [ $$rc -eq 0 ] || ! grep -q "$$key" /tmp/lume-enum-bad.out; then \
	    echo "==> enum NEGATIVE $$f not rejected or wrong diag (rc=$$rc):"; cat /tmp/lume-enum-bad.out; exit 1; fi; \
	  echo "ok   enum-bad $$f: rejected with accurate diag"; }; \
	check_bad bad-arity "expects 1 argument(s), got 2"; \
	check_bad bad-payload-type "cannot use a value of type string where float is expected"; \
	check_bad dup-arm "duplicate match arm"; \
	check_bad match-non-enum "expected variant name in pattern"; \
	check_bad missing-variant "does not cover variant"; \
	check_bad shadow-ctor "shadows an enum constructor"; \
	check_bad unknown-variant "has no variant"; \
	check_bad wrong-binds "payload field(s), arm binds"; \
	for be in text llvm; do \
	  if [ "$$be" = llvm ] && ./$(TARGET) --compile-llvm tests/enum.lume -o /dev/null 2>&1 | grep -q "needs a build with libLLVM"; then \
	    echo "ok   enum: libLLVM backend skipped (no libLLVM)"; continue; fi; \
	  if [ "$$be" = llvm ]; then flag=--compile-llvm; else flag=--compile-text; fi; \
	  ./$(TARGET) $$flag tests/enum.lume -o /tmp/enum_$$be > /dev/null 2>&1 || { echo "==> enum $$be compile failed"; exit 1; }; \
	  /tmp/enum_$$be > /tmp/enum_$$be.out 2>&1; rc=$$?; \
	  if [ $$rc -ne 0 ] || grep -q FAIL /tmp/enum_$$be.out || [ $$(grep -c PASS /tmp/enum_$$be.out) -ne 19 ]; then \
	    echo "==> enum $$be output mismatch (rc=$$rc):"; cat /tmp/enum_$$be.out; exit 1; fi; \
	  echo "ok   enum: $$be backend 19/19"; \
	done; \
	echo "==> enum tests passed"

# or 模式 / 匹配守卫 / if-let 单测(tests/match2.lume + tests/match2-bad/*)。
# 正向: 解释器 20 条断言 + 两个原生后端各编各跑, 输出必须全 PASS 无 FAIL;
# 负例: 9 个 --check 拒绝, 诊断关键字逐个钉死(改名/改措辞都会在这里红)。
match2-test: all
	@./$(TARGET) tests/match2.lume > /tmp/lume-match2-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-match2-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-match2-test.out; then \
		echo "==> match2 tests failed (rc=$$rc)"; exit 1; fi; \
	if [ $$(grep -c PASS /tmp/lume-match2-test.out) -ne 20 ]; then \
		echo "==> match2 assertion count mismatch (expected 20)"; exit 1; fi; \
	set -e; \
	check_bad() { f=$$1; key=$$2; \
	  rc=0; ./$(TARGET) --check tests/match2-bad/$$f.lume > /tmp/lume-match2-bad.out 2>&1 || rc=$$?; \
	  if [ $$rc -eq 0 ] || ! grep -q "$$key" /tmp/lume-match2-bad.out; then \
	    echo "==> match2 NEGATIVE $$f not rejected or wrong diag (rc=$$rc):"; cat /tmp/lume-match2-bad.out; exit 1; fi; \
	  echo "ok   match2-bad $$f: rejected with accurate diag"; }; \
	check_bad or-bind-names "or-pattern alternatives must bind the same names"; \
	check_bad or-bind-types "or-pattern binding .* has conflicting types"; \
	check_bad guard-only "does not cover variant"; \
	check_bad guard-non-bool "expected bool, got float"; \
	check_bad iflet-non-enum "if-let needs an enum value"; \
	check_bad iflet-binds "payload field(s), arm binds"; \
	check_bad iflet-scope "undefined variable"; \
	check_bad iflet-unknown "has no variant"; \
	check_bad or-dup "duplicate match pattern"; \
	for be in text llvm; do \
	  if [ "$$be" = llvm ] && ./$(TARGET) --compile-llvm tests/match2.lume -o /dev/null 2>&1 | grep -q "needs a build with libLLVM"; then \
	    echo "ok   match2: libLLVM backend skipped (no libLLVM)"; continue; fi; \
	  if [ "$$be" = llvm ]; then flag=--compile-llvm; else flag=--compile-text; fi; \
	  ./$(TARGET) $$flag tests/match2.lume -o /tmp/match2_$$be > /dev/null 2>&1 || { echo "==> match2 $$be compile failed"; exit 1; }; \
	  /tmp/match2_$$be > /tmp/match2_$$be.out 2>&1; rc=$$?; \
	  if [ $$rc -ne 0 ] || grep -q FAIL /tmp/match2_$$be.out || [ $$(grep -c PASS /tmp/match2_$$be.out) -ne 20 ]; then \
	    echo "==> match2 $$be output mismatch (rc=$$rc):"; cat /tmp/match2_$$be.out; exit 1; fi; \
	  echo "ok   match2: $$be backend 20/20"; \
	done; \
	echo "==> match2 tests passed"

# 结构性相等单测(tests/eq2.lume + tests/eq2-bad/*)。SPEC §1.8:
# == / != 对容器是结构比较(list 逐元素、map 键顺序无关、enum 比 "$"+载荷、
# struct 按字段), null 只与 i8* 类比较, 跨等价类静态拒绝。
# 正向: 解释器 43 条断言 + 两个原生后端各编各跑全 PASS;
# 负例: 7 个 --check 拒绝, 诊断逐个钉死(改名/改措辞都会在这里红)。
eq2-test: all
	@./$(TARGET) tests/eq2.lume > /tmp/lume-eq2-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-eq2-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-eq2-test.out; then \
		echo "==> eq2 tests failed (rc=$$rc)"; exit 1; fi; \
	if [ $$(grep -c PASS /tmp/lume-eq2-test.out) -ne 43 ]; then \
		echo "==> eq2 assertion count mismatch (expected 43)"; exit 1; fi; \
	set -e; \
	check_bad() { f=$$1; key=$$2; \
	  rc=0; ./$(TARGET) --check tests/eq2-bad/$$f.lume > /tmp/lume-eq2-bad.out 2>&1 || rc=$$?; \
	  if [ $$rc -eq 0 ] || ! grep -q "$$key" /tmp/lume-eq2-bad.out; then \
	    echo "==> eq2 NEGATIVE $$f not rejected or wrong diag (rc=$$rc):"; cat /tmp/lume-eq2-bad.out; exit 1; fi; \
	  echo "ok   eq2-bad $$f: rejected with accurate diag"; }; \
	check_bad num-str "does not apply to int and string"; \
	check_bad bool-num "does not apply to bool and int"; \
	check_bad str-bool "does not apply to string and bool"; \
	check_bad ctr-num "does not apply to int\[\] and int"; \
	check_bad map-str "does not apply to map and string"; \
	check_bad num-null "does not apply to int and null"; \
	check_bad bool-null "does not apply to bool and null"; \
	for be in text llvm; do \
	  if [ "$$be" = llvm ] && ./$(TARGET) --compile-llvm tests/eq2.lume -o /dev/null 2>&1 | grep -q "needs a build with libLLVM"; then \
	    echo "ok   eq2: libLLVM backend skipped (no libLLVM)"; continue; fi; \
	  if [ "$$be" = llvm ]; then flag=--compile-llvm; else flag=--compile-text; fi; \
	  ./$(TARGET) $$flag tests/eq2.lume -o /tmp/eq2_$$be > /dev/null 2>&1 || { echo "==> eq2 $$be compile failed"; exit 1; }; \
	  /tmp/eq2_$$be > /tmp/eq2_$$be.out 2>&1; rc=$$?; \
	  if [ $$rc -ne 0 ] || grep -q FAIL /tmp/eq2_$$be.out || [ $$(grep -c PASS /tmp/eq2_$$be.out) -ne 43 ]; then \
	    echo "==> eq2 $$be output mismatch (rc=$$rc):"; cat /tmp/eq2_$$be.out; exit 1; fi; \
	  echo "ok   eq2: $$be backend 43/43"; \
	done; \
	echo "==> eq2 tests passed"

# --- tuple: 元组 (a, b) + .N 访问 + let (x, y) = e 解构 (SPEC §4.13) ---
# 元组 = 位置字段 _0/_1/... 的匿名 struct, 无新运行时表示。解释器 15 断言 +
# 4 负例诊断键 + text/llvm 双腿 15/15。
tuple-test: all
	@./$(TARGET) tests/tuple.lume > /tmp/lume-tuple-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-tuple-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-tuple-test.out; then \
		echo "==> tuple tests failed (rc=$$rc)"; exit 1; fi; \
	if [ $$(grep -c PASS /tmp/lume-tuple-test.out) -ne 15 ]; then \
		echo "==> tuple assertion count mismatch (expected 15)"; exit 1; fi; \
	set -e; \
	check_bad_tup() { f=$$1; key=$$2; \
	  rc=0; ./$(TARGET) --check tests/tuple-bad/$$f.lume > /tmp/lume-tuple-bad.out 2>&1 || rc=$$?; \
	  if [ $$rc -eq 0 ] || ! grep -q "$$key" /tmp/lume-tuple-bad.out; then \
	    echo "==> tuple NEGATIVE $$f not rejected or wrong diag (rc=$$rc):"; cat /tmp/lume-tuple-bad.out; exit 1; fi; \
	  echo "ok   tuple-bad $$f: rejected with accurate diag"; }; \
	check_bad_tup dup-name "pattern binds 'x' twice"; \
	check_bad_tup non-struct "destructuring needs a map value (got int)"; \
	check_bad_tup missing-field "type has no field '_0'"; \
	check_bad_tup type-annot "expected a type, got ("; \
	for be in text llvm; do \
	  if [ "$$be" = llvm ] && ./$(TARGET) --compile-llvm tests/tuple.lume -o /dev/null 2>&1 | grep -q "needs a build with libLLVM"; then \
	    echo "ok   tuple: libLLVM backend skipped (no libLLVM)"; continue; fi; \
	  if [ "$$be" = llvm ]; then flag=--compile-llvm; else flag=--compile-text; fi; \
	  ./$(TARGET) $$flag tests/tuple.lume -o /tmp/tuple_$$be > /dev/null 2>&1 || { echo "==> tuple $$be compile failed"; exit 1; }; \
	  /tmp/tuple_$$be > /tmp/tuple_$$be.out 2>&1; rc=$$?; \
	  if [ $$rc -ne 0 ] || grep -q FAIL /tmp/tuple_$$be.out || [ $$(grep -c PASS /tmp/tuple_$$be.out) -ne 15 ]; then \
	    echo "==> tuple $$be output mismatch (rc=$$rc):"; cat /tmp/tuple_$$be.out; exit 1; fi; \
	  echo "ok   tuple: $$be backend 15/15"; \
	done; \
	echo "==> tuple tests passed"

# --- interp2: 字符串插值 s!"..." + 结构体更新 { base with ... } (仅解释器) ---
# 三后端一致由 native-consistency 的插值/更新探针段覆盖, 这里只验解释器腿的
# 39 条断言 + 8 个负例诊断键。
interp2-test: all
	@./$(TARGET) tests/interp2.lume > /tmp/lume-interp2-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-interp2-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-interp2-test.out; then \
		echo "==> interp2 tests failed (rc=$$rc)"; exit 1; fi; \
	if [ $$(grep -c PASS /tmp/lume-interp2-test.out) -ne 68 ]; then \
		echo "==> interp2 assertion count mismatch (expected 68)"; exit 1; fi; \
	check_bad() { f=$$1; key=$$2; \
	  rc=0; ./$(TARGET) --check tests/interp2-bad/$$f.lume > /tmp/lume-interp2-bad.out 2>&1 || rc=$$?; \
	  if [ $$rc -eq 0 ] || ! grep -q "$$key" /tmp/lume-interp2-bad.out; then \
	    echo "==> interp2 NEGATIVE $$f not rejected or wrong diag (rc=$$rc):"; cat /tmp/lume-interp2-bad.out; exit 1; fi; \
	  echo "ok   interp2-bad $$f: rejected with accurate diag"; }; \
	check_bad istr-bad-expr "unexpected token 'end-of-file' in expression"; \
	check_bad istr-noquote "unterminated interpolated string literal"; \
	check_bad istr-unclosed "unterminated interpolation segment (missing '}')"; \
	check_bad with-dup-field "duplicate field 'x' in with update"; \
	check_bad with-empty "with update needs at least one field"; \
	check_bad with-scalar "'with' update requires a map or struct base"; \
	check_bad with-type-mismatch "struct field: cannot use a value of type string where int is expected"; \
	check_bad with-unknown-field "unknown field 'z' in struct update"; \
	echo "==> interp2 tests passed"

# 科学计数法词法单测(tests/sci.lume + tests/sci-bad/*)。
# 正向: 解释器 11 条断言全 PASS 无 FAIL; 负例: 不完整指数 `1e` 被拒,
# 诊断关键字钉死(改词会让修复前的"expected ), got identifier ('e')"回归)。
sci-test: all
	@./$(TARGET) tests/sci.lume > /tmp/lume-sci-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-sci-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-sci-test.out; then \
		echo "==> sci tests failed (rc=$$rc)"; exit 1; fi; \
	if [ $$(grep -c PASS /tmp/lume-sci-test.out) -ne 11 ]; then \
		echo "==> sci assertion count mismatch (expected 11)"; exit 1; fi; \
	set -e; \
	check_bad() { f=$$1; key=$$2; \
	  rc=0; ./$(TARGET) --check tests/sci-bad/$$f.lume > /tmp/lume-sci-bad.out 2>&1 || rc=$$?; \
	  if [ $$rc -eq 0 ] || ! grep -q "$$key" /tmp/lume-sci-bad.out; then \
	    echo "==> sci NEGATIVE $$f not rejected or wrong diag (rc=$$rc):"; cat /tmp/lume-sci-bad.out; exit 1; fi; \
	  echo "ok   sci-bad $$f: rejected with accurate diag"; }; \
	check_bad incomplete-exp "expected ), got identifier ('e')"; \
	echo "==> sci tests passed"

# 记录解构 `let { a, b } = e;` (SPEC §4.12): 解释器 12 条断言全 PASS; 两个原生
# 后端各编各跑，输出必须同为 12/12 无 FAIL; 7 个编译期拒绝各断言自己的诊断句
# (空模式 / 非名 / 容器属性名 / 重名 / 非 map / 缺字段 / enum init)，改名或
# 改措辞都会在这里红。动态 any map 的解构在原生后端被拒(与 m.x 同边界),
# 三后端一致值由 native-consistency 探针段覆盖。
letpat-test: all
	@./$(TARGET) tests/letpat.lume > /tmp/lume-letpat-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-letpat-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-letpat-test.out; then \
		echo "==> letpat tests failed (rc=$$rc)"; exit 1; fi; \
	if [ $$(grep -c PASS /tmp/lume-letpat-test.out) -ne 12 ]; then \
		echo "==> letpat assertion count mismatch (expected 12)"; exit 1; fi; \
	set -e; \
	check_bad() { f=$$1; key=$$2; \
	  rc=0; ./$(TARGET) --check tests/letpat-bad/$$f.lume > /tmp/lume-letpat-bad.out 2>&1 || rc=$$?; \
	  if [ $$rc -eq 0 ] || ! grep -q "$$key" /tmp/lume-letpat-bad.out; then \
	    echo "==> letpat NEGATIVE $$f not rejected or wrong diag (rc=$$rc):"; cat /tmp/lume-letpat-bad.out; exit 1; fi; \
	  echo "ok   letpat-bad $$f: rejected with accurate diag"; }; \
	check_bad empty "a destructuring pattern needs at least one name"; \
	check_bad not-name "expected a name in the destructuring pattern"; \
	check_bad len-name "'len' is a container property, not a map key"; \
	check_bad dup-name "pattern binds 'a' twice"; \
	check_bad non-map "destructuring needs a map value (got int)"; \
	check_bad missing-field "type has no field 'z'"; \
	check_bad enum-init "destructuring needs a map value (got E)"; \
	for be in text llvm; do \
	  if [ "$$be" = llvm ] && ./$(TARGET) --compile-llvm tests/letpat.lume -o /dev/null 2>&1 | grep -q "needs a build with libLLVM"; then \
	    echo "ok   letpat: libLLVM backend skipped (no libLLVM)"; continue; fi; \
	  if [ "$$be" = llvm ]; then flag=--compile-llvm; else flag=--compile-text; fi; \
	  ./$(TARGET) $$flag tests/letpat.lume -o /tmp/letpat_$$be > /dev/null 2>&1 || { echo "==> letpat $$be compile failed"; exit 1; }; \
	  /tmp/letpat_$$be > /tmp/letpat_$$be.out 2>&1; rc=$$?; \
	  if [ $$rc -ne 0 ] || grep -q FAIL /tmp/letpat_$$be.out || [ $$(grep -c PASS /tmp/letpat_$$be.out) -ne 12 ]; then \
	    echo "==> letpat $$be output mismatch (rc=$$rc):"; cat /tmp/letpat_$$be.out; exit 1; fi; \
	  echo "ok   letpat: $$be backend 12/12"; \
	done; \
	echo "==> letpat tests passed"

# for-in 临时表达式 iterable 的 GC root 回归（interp-only: 原生后端无 GC）。
# 修复前: iterable pop 出栈后不再被 GC root, 循环体内分配触发回收 ->
# use-after-free (0xC0000005); 修复后 iterable 留在栈上跨整个循环。
# 三腿都跑：这个夹具曾经只能在解释器下跑（print() 变参未补之前，原生直接拒编），
# 于是「for-in 的 GC 根」这个回归只有一条腿在看着。print 补好、bool 读修好之后
# 两腿都能编能跑，这里把它们一并钉住——夹具自己的 PASS 行是判据，两腿都要打出来。
for-in-gc-test: all
	@legs="interp text llvm"; \
	if ! ./$(TARGET) --compile-llvm /dev/null -o /tmp/lume-for-in-gc-probe.bin >/dev/null 2>&1; then \
	  if ./$(TARGET) --compile-llvm /dev/null -o /tmp/lume-for-in-gc-probe.bin 2>&1 \
	      | grep -q "needs a build with libLLVM"; then \
	    legs="interp text"; echo "note for-in GC: no libLLVM, llvm leg skipped"; \
	  fi; \
	fi; \
	ok=1; \
	for leg in $$legs; do \
	  if [ "$$leg" = interp ]; then \
	    ./$(TARGET) tests/for-in-gc.lume > /tmp/lume-for-in-gc-$$leg.out 2>&1; rc=$$?; \
	  else \
	    ./$(TARGET) --compile-$$leg -o /tmp/lume-for-in-gc-$$leg.bin tests/for-in-gc.lume \
	      > /tmp/lume-for-in-gc-$$leg.log 2>&1 || { \
	        echo "==> for-in GC ($leg) did not compile:"; sed 's/^/    /' /tmp/lume-for-in-gc-$$leg.log; ok=0; continue; }; \
	    /tmp/lume-for-in-gc-$$leg.bin > /tmp/lume-for-in-gc-$$leg.out 2>&1; rc=$$?; \
	  fi; \
	  cat /tmp/lume-for-in-gc-$$leg.out; \
	  if [ $$rc -ne 0 ] || ! grep -q "^PASS for-in GC root regression" /tmp/lume-for-in-gc-$$leg.out; then \
	    echo "==> for-in GC root regression failed on $$leg (rc=$$rc)"; ok=0; \
	  fi; \
	done; \
	[ $$ok -eq 1 ] || exit 1; \
	echo "==> for-in GC root regression passed ($$legs)"


# NO_PROXY 绕过代理、直连内网地址。起一个本地 server(127.0.0.1:18891),
# 把 HTTP_PROXY 指到死端口 127.0.0.1:9 作对照:绕过失效会撞死代理 => FAIL。
http-noproxy-test: all
	@PORT=18891; \
	 python3 tests/http_noproxy_srv.py $$PORT > /tmp/lume-http-noproxy-srv.log 2>&1 & \
	 SRV=$$!; \
	 if ! python3 tests/wait_port.py $$PORT 15; then \
	   echo "==> noproxy server not ready in 15s (port busy/python3 failure?)"; \
	   cat /tmp/lume-http-noproxy-srv.log; \
	   kill $$SRV 2>/dev/null; exit 1; fi; \
	 HTTP_PROXY=http://127.0.0.1:9 LUME_HTTP_PROXY= NO_PROXY=127.0.0.1 \
	   ./$(TARGET) tests/builtins-http-noproxy.lume > /tmp/lume-http-noproxy.out 2>&1; \
	 rc=$$?; \
	 kill $$SRV 2>/dev/null; \
	 cat /tmp/lume-http-noproxy.out; \
	 if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-http-noproxy.out; then \
	   echo "==> http no_proxy tests failed (rc=$$rc)"; \
	   echo "==> server log:"; cat /tmp/lume-http-noproxy-srv.log; \
	   echo "==> proxy-related env vars:"; env | grep -i proxy || echo "(none)"; \
	   exit 1; fi; \
	 echo "==> http no_proxy tests passed"

# P17 入站 SSE 流式（2026-11-08）。起本地 SSE server（tests/http_stream_srv.py，
# 127.0.0.1 仅推两个事件、中间睡 1s），验证 http_stream_read 是真流式：
# 第一次非空读只含 FIRST、不含 LAST。再跑 locked 模式（LUME_NO_NET=1）确认
# open/read 被网络闸门拒绝。沿用 noproxy 测试的 server 生命周期与 NO_PROXY 直连。
http-stream-test: all
	@PORT=18895; \
	 python3 tests/http_stream_srv.py $$PORT > /tmp/lume-http-stream-srv.log 2>&1 & \
	 SRV=$$!; \
	 if ! python3 tests/wait_port.py $$PORT 15; then \
	   echo "==> SSE server not ready in 15s (port busy/python3 failure?)"; \
	   cat /tmp/lume-http-stream-srv.log; \
	   kill $$SRV 2>/dev/null; exit 1; fi; \
	 LUME_HTTP_PROXY= HTTP_PROXY= HTTPS_PROXY= NO_PROXY=127.0.0.1 \
	   ./$(TARGET) tests/http-stream-smoke.lume stream $$PORT > /tmp/lume-http-stream.out 2>&1; \
	 rc=$$?; \
	 kill $$SRV 2>/dev/null; \
	 cat /tmp/lume-http-stream.out; \
	 if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-http-stream.out; then \
	   echo "==> http_stream streaming tests failed (rc=$$rc)"; \
	   echo "==> server log:"; cat /tmp/lume-http-stream-srv.log; \
	   exit 1; fi; \
	 LUME_NO_NET=1 ./$(TARGET) tests/http-stream-smoke.lume locked > /tmp/lume-http-stream-locked.out 2>&1; \
	 rc=$$?; \
	 cat /tmp/lume-http-stream-locked.out; \
	 if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-http-stream-locked.out; then \
	   echo "==> http_stream locked tests failed (rc=$$rc)"; exit 1; fi; \
	 echo "==> http_stream streaming tests passed (stream + locked)"

# P18 server-side SSE push: 起一个 lume 本地 server（run() 阻塞在 accept 循环，
# 路由 /progress 通过 sse_open/sse_send/sse_close 增量推送进度事件），再用
# python 客户端（sse_stream_srv.py）断言事件按序到达、连接最后关闭。
# POSIX-only：依赖 python3 客户端 + localhost server，与 http-stream-test 同理。
sse-stream-test: all
	@PORT=18907; \
	 ./$(TARGET) tests/sse-stream.lume > /tmp/lume-sse-srv.log 2>&1 & \
	 SRV=$$!; \
	 if ! python3 tests/wait_port.py $$PORT 15; then \
	   echo "==> SSE server not ready in 15s (port busy/python3 failure?)"; \
	   cat /tmp/lume-sse-srv.log; \
	   kill $$SRV 2>/dev/null; exit 1; fi; \
	 python3 tests/sse_stream_srv.py $$PORT > /tmp/lume-sse-client.out 2>&1; \
	 rc=$$?; \
	 kill $$SRV 2>/dev/null; \
	 cat /tmp/lume-sse-client.out; \
	 if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-sse-client.out; then \
	   echo "==> sse-stream tests failed (rc=$$rc)"; \
	   echo "==> server log:"; cat /tmp/lume-sse-srv.log; \
	   exit 1; fi; \
	 echo "==> sse-stream tests passed"

# 集合访问器的键类型门 + 容器答案三后端一致。以前 get(m, 2) / put(m, 2, v)
# 把 i64 塞进 i8* 键槽(clang 报 "Call parameter type does not match"、libLLVM
# 卡在 verify), put([1,2], "a", 3) 直接把列表当 map 写, len(map 字面量) 解释器
# 给 2、原生给 0, keys(命名 struct) 原生拒绝而 SPEC §3.6 的示例是合法的。
# 见 tests/collection-key-parity.sh 与 src/cgcall_d_collections.inc 的门。
collection-key-parity: all
	@chmod +x tests/collection-key-parity.sh && LUME_BIN=./$(TARGET) ./tests/collection-key-parity.sh

# SSRF 闸门：私网/回环/元数据地址在三后端必须同样被拒，allow_private 仍可放行。
ssrf-parity: all
	@chmod +x tests/ssrf-parity.sh && LUME_BIN=./$(TARGET) ./tests/ssrf-parity.sh

# try() 捕获的消息与除零/取模守卫：两原生后端的真缺陷（段错误 / 报 inf），
# 见 tests/try-parity.sh 与 src/rt_02_values_render.inc 的 lume_error_end_str。
try-parity: all
	@chmod +x tests/try-parity.sh && LUME_BIN=./$(TARGET) ./tests/try-parity.sh

# map 下标标量读: 合规路径(get()/标注/可解析字面量)三后端一致; 未标注的
# 「变量 map」标量读在原生后端给出准确、可操作的错误(不再是误导性的
# "no such key")。见 tests/map-index-scalar*.lume 与 src/rt.c 的
# g_index_fail_kind。
map-index-test: all
	@printf '7\nlume\n2\n' > /tmp/mi_expected; \
	 for be in text llvm; do \
	   if [ "$$be" = llvm ]; then \
	     flag=--compile-llvm; \
	     if ./$(TARGET) --compile-llvm tests/map-index-scalar.lume -o /tmp/mi_p 2>&1 | grep -q "needs a build with libLLVM"; then \
	       echo "ok   map-index: libLLVM backend skipped (no libLLVM)"; continue; fi; \
	   else flag=--compile-text; fi; \
	   ./$(TARGET) $$flag tests/map-index-scalar.lume -o /tmp/mi_$$be > /dev/null 2>&1 || { echo "==> map-index $$be compliant-path compile failed"; exit 1; }; \
	   /tmp/mi_$$be > /tmp/mi_$$be.out 2>&1; rc=$$?; \
	   if [ $$rc -ne 0 ] || ! diff -q /tmp/mi_expected /tmp/mi_$$be.out > /dev/null; then \
	     echo "==> map-index $$be compliant-path output mismatch (rc=$$rc):"; cat /tmp/mi_$$be.out; exit 1; fi; \
	   ./$(TARGET) $$flag tests/map-index-scalar-bad.lume -o /tmp/mib_$$be > /dev/null 2>&1 || true; \
	   /tmp/mib_$$be > /tmp/mib_$$be.out 2>&1; rc=$$?; \
	   if [ $$rc -eq 0 ] || ! grep -q "map value at this key is a scalar" /tmp/mib_$$be.out; then \
	     echo "==> map-index $$be unannotated scalar read did not give accurate error (rc=$$rc):"; cat /tmp/mib_$$be.out; exit 1; fi; \
	   ./$(TARGET) $$flag tests/map-get-default-bad.lume -o /tmp/mgb_$$be > /tmp/mgb_$$be.out 2>&1; rc=$$?; \
	   if [ $$rc -eq 0 ] || ! grep -q "get() default is int but key" /tmp/mgb_$$be.out; then \
	     echo "==> map-index $$be get() default/shape conflict not rejected at compile time (rc=$$rc):"; cat /tmp/mgb_$$be.out; exit 1; fi; \
	   echo "ok   map-index: $$be compliant path correct + scalar read error accurate"; \
	 done; \
	 echo "==> map-index tests passed"

# SQLite (2026-10-12): tests/sqlite.lume 自带可用性探针, stub 构建整段 SKIP。
sql-test: all
	@./$(TARGET) tests/sqlite.lume > /tmp/lume-sql-test.out 2>&1; \
	rc=$$?; cat /tmp/lume-sql-test.out; \
	if [ $$rc -ne 0 ] || grep -q FAIL /tmp/lume-sql-test.out; then \
		echo "==> sqlite tests failed (rc=$$rc)"; exit 1; fi; \
	echo "==> sqlite tests passed"

# docroot 静态服务 (2026-10-12): 路由优先; 静态 200/404; 穿越路径(含
# URL 编码 %2e%2e)一律 404。--path-as-is 防 curl 把 ../ 归一化掉。
docroot-test: all
	@./$(TARGET) tests/docroot-srv.lume > /tmp/lume-docroot-srv.log 2>&1 & \
	 SRV=$$!; sleep 1; \
	 fail=0; \
	 probe() { url="$$1"; want_code="$$2"; want_sub="$$3"; \
	   out=$$(curl -s --noproxy '*' --path-as-is -w '\n%{http_code}' "http://127.0.0.1:18892$$url"); \
	   code=$$(printf '%s\n' "$$out" | tail -1); \
	   body=$$(printf '%s\n' "$$out" | sed '$$d'); \
	   if [ "$$code" != "$$want_code" ]; then echo "FAIL docroot $$url: code=$$code want=$$want_code"; fail=1; \
	   elif [ -n "$$want_sub" ] && printf '%s' "$$body" | grep -q "$$want_sub"; then echo "ok   docroot $$url"; \
	   elif [ -n "$$want_sub" ]; then echo "FAIL docroot $$url: body missing '$$want_sub'"; printf '%s\n' "$$body"; fail=1; \
	   else echo "ok   docroot $$url ($$code)"; fi; }; \
	 probe "/" 200 docroot-ok; \
	 probe "/index.html" 200 docroot-ok; \
	 probe "/app.css" 200 "color: #333"; \
	 probe "/sub/" 200 sub-index-ok; \
	 probe "/api" 200 '"src":"route"'; \
	 probe "/api/item/42" 200 '"id":"42"'; \
	 probe "/missing.txt" 404 ""; \
	 probe "/../secret.txt" 404 ""; \
	 probe "/%2e%2e/secret.txt" 404 ""; \
	 probe "/sub/../../secret.txt" 404 ""; \
	 kill $$SRV 2>/dev/null; \
	 if [ $$fail -ne 0 ]; then echo "==> docroot tests failed"; exit 1; fi; \
	 echo "==> docroot tests passed"

# 路由表上限回归 (2026-10-17): 40 条路由越过旧上限 32。解释器侧
# MAX_AL_ROUTES / 原生侧 NATIVE_ROUTES_MAX 必须同步——只改一边,
# "解释器跑得起来、编译后少路由" 比撞上限更难查。
route-cap-test: all
	@./$(TARGET) tests/route-cap-srv.lume > /tmp/lume-route-cap-srv.log 2>&1 & \
	SRV=$$!; \
	if ! python3 tests/wait_port.py 39184 30; then \
	  echo "==> route-cap server not ready in 30s (route registration failed?)"; cat /tmp/lume-route-cap-srv.log; kill $$SRV 2>/dev/null; exit 1; fi; \
	fail=0; \
	probe() { url="$$1"; want="$$2"; \
	  code="000"; body=""; \
	  for i in 1 2 3 4 5; do \
	    out=$$(curl -sS --noproxy '*' --max-time 5 -w '\n%{http_code}' "http://127.0.0.1:39184$$url"); \
	    code=$$(printf '%s\n' "$$out" | tail -1); \
	    body=$$(printf '%s\n' "$$out" | sed '$$d'); \
	    if [ "$$code" = "200" ] && printf '%s' "$$body" | grep -q "$$want"; then break; fi; \
	    sleep 1; \
	  done; \
	  if [ "$$code" != "200" ]; then echo "FAIL route-cap $$url: code=$$code"; cat /tmp/lume-route-cap-srv.log; fail=1; \
	  elif ! printf '%s' "$$body" | grep -q "$$want"; then echo "FAIL route-cap $$url: body missing '$$want'"; printf '%s\n' "$$body"; fail=1; \
	  else echo "ok   route-cap $$url"; fi; }; \
	probe "/r1" '"n":1'; \
	probe "/r32" '"n":32'; \
	probe "/r40" '"n":40'; \
	kill $$SRV 2>/dev/null; \
	if [ $$fail -ne 0 ]; then echo "==> route-cap tests failed"; exit 1; fi; \
	echo "==> route-cap tests passed (40/40 route registrations)"

# 静态检查：两个原生后端 (text / libLLVM) 必须覆盖同一组 AST 节点类型，
# 否则单边新增节点会静默漂移（另一端掉进 default:）。见脚本内注释。
backend-parity:
	@chmod +x scripts/check-backend-parity.sh
	@./scripts/check-backend-parity.sh

# 随机/特殊函数的数值核心在两侧各有一份手抄副本：解释器用
# builtins_math_stoch_*.inc（不链 rt.c），编译产物用 rt_0*.inc。文件头写着
# "byte-for-byte in step"，此前只靠自觉。这条门禁逐函数比对（忽略注释、
# 折叠 rng_next/bi_rng_next 的命名差），单侧改动会直接失败。
special-fn-parity:
	@chmod +x tests/special-fn-parity.sh
	@./tests/special-fn-parity.sh

# release.yml 的 tag 断言只读 Makefile 的版本。CHANGELOG.md 的标题是第二处
# 手写的版本号, 每次 push/PR 都对齐一次, 免得发版时才发现问题。
check-version:
	@python3 scripts/check-release-version.py
	@python3 scripts/release-notes.py "v$(LUME_CORE_VERSION)" | grep -q . || \
	  { echo "release-notes.py printed nothing for v$(LUME_CORE_VERSION) - has the CHANGELOG heading drifted?"; exit 1; }
