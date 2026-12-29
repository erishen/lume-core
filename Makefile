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
LUME_CORE_VERSION ?= 0.17.5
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

# ----------------------------------------------------------------
# Target groups, split out on 2026-12-29 (no-op move). Each file is
# included where its rules used to sit, so the parse order is the one
# this tree has always had: `check` at line 577 expands
# $(CHECK_UNIT_TESTS) at parse time, and moving that definition below
# it would silently drop six legs from the gate.
#
# The 1000-line ceiling in tests/check-file-size.sh covers this file and
# make/*.mk now too: "it is only an include list" was the state the rule
# was written to prevent, not an exemption.
include make/fuzz.mk
include make/verify.mk
include make/test.mk
include make/release.mk
include make/asan.mk
include make/gates.mk
include make/features.mk
