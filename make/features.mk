# make/features.mk — split out of the top-level Makefile on 2026-12-29.
#
# A no-op move: this file is included at the exact place its rules used
# to occupy, so target order, conditional nesting and the parse-time
# expansion of prerequisites (e.g. check's $(CHECK_UNIT_TESTS)) are
# unchanged. Target names, comments and recipes are untouched.
#
# the language-feature regression targets (arity, tuple, enum, interp2,
# ...) plus the trailing parity and version gates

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

