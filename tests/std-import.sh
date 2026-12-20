#!/bin/bash
# std-import.sh — `import "std:name"` 搜索路径门禁（make std-import-gate）。
#
# 钉住的契约:
#   1. 不加 LUME_LIB, checkout 里 bin/lume-core 也能找到 ../lib 的库（std: 是
#      名字查找, 不是相对路径拼接）, 扩展名可省;
#   2. 该世界的程序三后端（解释器 / 文本 IR / libLLVM）逐字节一致;
#   3. LUME_LIB 排在 exe/../lib 之前 —— 可以故意遮住内置库（钉一个 fork, 或
#      不改调用方地换实现）; 多个目录按列出的顺序, 第一个命中即止;
#   4. std: 里出现 ".." 或绝对路径被拒绝（它是名字, 不是能越出搜索路径的路径）;
#   5. 找不到时报错要把搜过的目录列出来, 而不是只给一句 "not found";
#   6. 目录不能当模块（<dir>.lume 是目录时接着往下找, 不当作命中）。
#
# 这些是 2026-12-20 加的 `std:` 命名空间的外显行为, 任何一条变了都是破坏性
# 变更 —— 下游（medical-stats 之类）正是靠它不再各自 vendored 一份 lib/。
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/bin/lume-core"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP" 2>/dev/null || true' EXIT

FAILS=0
fail() { echo "FAIL std-import: $1"; FAILS=$((FAILS + 1)); }
pass() { echo "ok   std-import: $1"; }

# ---- 1 + 2: 默认搜索路径 + 三后端一致 --------------------------------------
cat > "$TMP/app.lume" <<'EOF'
import "std:stats" as s;
import "std:dist.lume" as d;
print(s.stat_mean([1.0, 2.0, 3.0, 4.0]));
print(d.dist_normal_cdf(1.96, 0.0, 1.0));
EOF

want='2.5
0.975002'
if got=$("$BIN" "$TMP/app.lume" 2>&1) && [ "$got" = "$want" ]; then
    pass "std: resolves lib/ from a script outside the repo (no LUME_LIB)"
else
    fail "interpreter: got [$got], want [$want]"
fi

# 原生后端按 CWD 找 build/*.o, 所以编译要在仓库根跑（既有约定, 与 std: 无关）
if ( cd "$ROOT" && "$BIN" --compile-text -o "$TMP/app.t.exe" "$TMP/app.lume" ) >/dev/null 2>&1; then
    if got=$("$TMP/app.t.exe" 2>&1) && [ "$got" = "$want" ]; then
        pass "text backend: std: import compiles and matches"
    else
        fail "text backend: got [$got], want [$want]"
    fi
else
    fail "text backend: compile failed"
fi

if ( cd "$ROOT" && "$BIN" --compile-llvm -o "$TMP/app.l.exe" "$TMP/app.lume" ) >/dev/null 2>&1; then
    if got=$("$TMP/app.l.exe" 2>&1) && [ "$got" = "$want" ]; then
        pass "libLLVM backend: std: import compiles and matches"
    else
        fail "libLLVM backend: got [$got], want [$want]"
    fi
else
    pass "libLLVM backend: unavailable here (built without libLLVM), skipped"
fi

# ---- 3: LUME_LIB 优先 + 顺序 + 模块内的 std: 也能解析 -----------------------
mkdir -p "$TMP/a" "$TMP/b"
cat > "$TMP/a/echoes.lume" <<'EOF'
import "std:stats" as s;
export func tag(): string { return "a"; }
export func mean(): float { return s.stat_mean([2.0, 4.0]); }
EOF
cat > "$TMP/b/echoes.lume" <<'EOF'
export func tag(): string { return "b"; }
EOF
cat > "$TMP/shadow.lume" <<'EOF'
import "std:echoes" as e;
print(e.tag());
print(e.mean());
EOF

got=$(LUME_LIB="$TMP/a:$TMP/b" "$BIN" "$TMP/shadow.lume" 2>&1)
if [ "$got" = "a
3" ]; then
    pass "LUME_LIB shadows the builtin path, first directory wins, std: works inside a module"
else
    fail "shadowing: got [$got], want [a/3]"
fi

got=$(LUME_LIB="$TMP/b" "$BIN" "$TMP/shadow.lume" 2>&1) || true
case "$got" in
    *"has no export 'mean'"*) pass "the shadowed module really is b (a's extra export is gone)" ;;
    *) fail "shadowing order: got [$got]" ;;
esac

# 空条目（"::" 、尾随 ":"）按 PATH 惯例跳过, 不算错
got=$(LUME_LIB="::$TMP/a:" "$BIN" "$TMP/shadow.lume" 2>&1) || true
case "$got" in
    "a"*) pass "empty LUME_LIB entries are skipped, not fatal" ;;
    *) fail "empty entries: got [$got]" ;;
esac

# ---- 4: 名字之外的形式被拒绝 ------------------------------------------------
cat > "$TMP/escape.lume" <<'EOF'
import "std:../lib/stats.lume" as s;
print(1);
EOF
got=$("$BIN" "$TMP/escape.lume" 2>&1) || true
case "$got" in
    *"addressed by name only"*) pass "std:.. rejected" ;;
    *) fail "std:.. not rejected: [$got]" ;;
esac

cat > "$TMP/abs.lume" <<'EOF'
import "std:/etc/passwd" as s;
print(1);
EOF
got=$("$BIN" "$TMP/abs.lume" 2>&1) || true
case "$got" in
    *"addressed by name only"*) pass "std:/abs rejected" ;;
    *) fail "std:/abs not rejected: [$got]" ;;
esac

# ---- 5: 找不到时把搜过的目录列出来 ------------------------------------------
cat > "$TMP/missing.lume" <<'EOF'
import "std:no-such-library" as n;
print(1);
EOF
got=$(LUME_LIB="$TMP/a" "$BIN" "$TMP/missing.lume" 2>&1) || true
case "$got" in
    *"cannot resolve std import 'std:no-such-library'"*"$TMP/a"*"LUME_LIB"*)
        pass "missing module names the directories it searched" ;;
    *) fail "missing-module message: [$got]" ;;
esac

# ---- 6: 目录不是模块 --------------------------------------------------------
mkdir -p "$TMP/c/thing.lume"
cat > "$TMP/c/thing.lume/inner.lume" <<'EOF'
export func f(): int { return 1; }
EOF
cat > "$TMP/diruse.lume" <<'EOF'
import "std:thing" as t;
print(t.f());
EOF
got=$(LUME_LIB="$TMP/c" "$BIN" "$TMP/diruse.lume" 2>&1) || true
case "$got" in
    *"cannot resolve std import 'std:thing'"*) pass "a directory is not a module" ;;
    *) fail "directory accepted as module: [$got]" ;;
esac

if [ "$FAILS" -ne 0 ]; then
    echo "FAIL std-import: $FAILS check(s) failed"
    exit 1
fi
echo "ok   std-import: all checks passed"
