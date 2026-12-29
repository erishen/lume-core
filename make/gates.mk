# make/gates.mk — split out of the top-level Makefile on 2026-12-29.
#
# A no-op move: this file is included at the exact place its rules used
# to occupy, so target order, conditional nesting and the parse-time
# expansion of prerequisites (e.g. check's $(CHECK_UNIT_TESTS)) are
# unchanged. Target names, comments and recipes are untouched.
#
# `todo`, the .PHONY roster and the crypto / unit-test / fail-closed gate
# targets (crypt, ed25519, fsroot, spawn, peer, delegate,
# chacha20poly1305, stats-numeric, ...)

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
