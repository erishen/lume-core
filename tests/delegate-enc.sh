#!/bin/sh
# tests/delegate-enc.sh — delegate 记录静态加密（DELEGATE_KEY, ChaCha20-Poly1305）。
#
# 无 executor：submit 用不可达 http URL（127.0.0.1:9）也会先写记录（state 落
# failed, executor 不可达）。断言: 加密落盘（LUME1 magic）/ 解密读回 / 明文旧
# 记录向后兼容 / 无 key 读加密记录 fail-closed / 篡改拒 / 未设 key 明文。
# 对应设计文档 docs/LAN_AGENT_LANGUAGE.md §9.4 安全 + §9.5 #1。
set -eu

cd "$(dirname "$0")/.."

# 权限位的读法在 BSD 与 GNU 之间不同（`stat -f %Lp` vs `stat -c %a`），而 `-f`
# 在 GNU 上是「文件系统状态」，带一个格式串照样返回 0 —— 探针式判断分不开，
# 只能按 uname 分派。写错这里的结果是 macOS 绿、Linux 红（2026-12-18 的
# delegate-enc 就是这么红的：CI 上每个 leg 都报 "record not 0600"）。
mode_of() {
    case "$(uname -s 2>/dev/null || echo unknown)" in
        Linux) stat -c '%a' "$1" ;;
        *)     stat -f '%Lp' "$1" ;;
    esac
}

BIN=./bin/lume-core
if [ ! -x "${BIN}" ]; then
    echo "FAIL delegate-enc: build the binary first (make all)"
    exit 1
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0
export DELEGATE_TASK_DIR="$tmp/delegate"
unset DELEGATE_EXECUTOR_URL
unset DELEGATE_KEY

# 提交客户端：executor 不可达但记录会写盘（state 落 failed）。
cat > "$tmp/cli.lume" <<'EOF'
let id = delegate_submit("http://127.0.0.1:9", "analyze", { dataset: "x" });
print("id=" + id);
let st = delegate_status(id);
print("status=" + stringify(st));
EOF

# ── Leg A: DELEGATE_KEY=sekrit → 加密落盘 + 解密读回 ──────────────────
rm -rf "$tmp/delegate"
OUT=$(DELEGATE_KEY=sekrit "$BIN" --delegate "$tmp/cli.lume" 2>&1)
echo "$OUT"
ID=$(echo "$OUT" | sed -n 's/^id=\([0-9a-f]\{32\}\)$/\1/p')
[ -n "$ID" ] || { echo "FAIL delegate-enc: leg A no id"; echo "$OUT"; exit 1; }
[ -f "$tmp/delegate/$ID.json" ] || { echo "FAIL delegate-enc: leg A record missing"; exit 1; }
# 首 5 字节 = LUME1 magic（加密）
if [ "$(head -c 5 "$tmp/delegate/$ID.json")" != "LUME1" ]; then
    echo "FAIL delegate-enc: leg A record not encrypted (no LUME1 magic)"
    xxd "$tmp/delegate/$ID.json" | head -2; exit 1
fi
# 不含明文 task_id
if grep -q 'task_id' "$tmp/delegate/$ID.json" 2>/dev/null; then
    echo "FAIL delegate-enc: leg A plaintext task_id leaked"; exit 1
fi
# 0600 属主只读（PII 多用户防读）
if [ "$(mode_of "$tmp/delegate/$ID.json")" != "600" ]; then
    echo "FAIL delegate-enc: leg A record not 0600 (owner-only)"; exit 1
fi
# status 解密读回 → state failed（executor 不可达）
echo "$OUT" | grep -q '"state":"failed"' || { echo "FAIL delegate-enc: leg A status not decryptable"; echo "$OUT"; exit 1; }
echo "ok   delegate-enc: encrypted at rest + decrypt round-trip"

# ── Leg B: 明文旧记录 + key 设置 → 仍可读（向后兼容）──────────────────
ID2="0123456789abcdef0123456789abcdef"
cat > "$tmp/delegate/$ID2.json" <<EOF
{"task_id":"$ID2","executor":"exec","job":"job-old","state":"completed","result":{"done":true},"error":null}
EOF
cat > "$tmp/status2.lume" <<EOF
let st = delegate_status("$ID2");
print(stringify(st));
EOF
OUT2=$(DELEGATE_KEY=sekrit "$BIN" --delegate "$tmp/status2.lume" 2>&1)
echo "$OUT2"
echo "$OUT2" | grep -q '"state":"completed"' || { echo "FAIL delegate-enc: leg B legacy plaintext not readable"; echo "$OUT2"; exit 1; }
echo "ok   delegate-enc: legacy plaintext readable with key (backward compat)"

# ── Leg C: 加密记录 + 无 key → fail-closed 拒 ─────────────────────────
cat > "$tmp/statusA.lume" <<EOF
let st = delegate_status("$ID");
print(stringify(st));
EOF
OUT3=$("$BIN" --delegate "$tmp/statusA.lume" 2>&1)
echo "$OUT3"
echo "$OUT3" | grep -q 'DELEGATE_KEY not set' || { echo "FAIL delegate-enc: leg C not fail-closed"; echo "$OUT3"; exit 1; }
echo "ok   delegate-enc: encrypted record without key fails closed"

# ── Leg D: 篡改密文 → 拒 ─────────────────────────────────────────────
cp "$tmp/delegate/$ID.json" "$tmp/delegate/$ID.json.bak"
python3 - "$tmp/delegate/$ID.json" <<'PY'
import sys
p = sys.argv[1]
b = bytearray(open(p, 'rb').read())
b[40] ^= 1   # ct 区（offset 33 起）翻一位 → tag 校验必败
open(p, 'wb').write(bytes(b))
PY
OUT4=$(DELEGATE_KEY=sekrit "$BIN" --delegate "$tmp/statusA.lume" 2>&1)
echo "$OUT4"
echo "$OUT4" | grep -q 'decrypt failed' || { echo "FAIL delegate-enc: leg D tampered not rejected"; echo "$OUT4"; exit 1; }
mv "$tmp/delegate/$ID.json.bak" "$tmp/delegate/$ID.json"
echo "ok   delegate-enc: tampered ciphertext rejected"

# ── Leg E: 未设 key → 明文落盘（旧行为保持）───────────────────────────
rm -rf "$tmp/delegate"
OUT5=$("$BIN" --delegate "$tmp/cli.lume" 2>&1)
echo "$OUT5"
ID5=$(echo "$OUT5" | sed -n 's/^id=\([0-9a-f]\{32\}\)$/\1/p')
[ -n "$ID5" ] || { echo "FAIL delegate-enc: leg E no id"; echo "$OUT5"; exit 1; }
if [ "$(head -c 1 "$tmp/delegate/$ID5.json")" = "L" ]; then
    echo "FAIL delegate-enc: leg E unexpectedly encrypted"; exit 1
fi
grep -q 'task_id' "$tmp/delegate/$ID5.json" || { echo "FAIL delegate-enc: leg E not plaintext"; exit 1; }
if [ "$(mode_of "$tmp/delegate/$ID5.json")" != "600" ]; then
    echo "FAIL delegate-enc: leg E record not 0600 (owner-only)"; exit 1
fi
echo "ok   delegate-enc: no key → plaintext (legacy) preserved"

echo "ok   delegate-enc: all legs (encrypted + backward compat + fail-closed + tamper + plaintext)"
