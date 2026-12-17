#!/bin/sh
# tests/peer-e2e.sh — 双节点 peer 往返（peer_send → server peer_verify）。
#
# 起一个真实 lume server（/peer/echo GET + /peer/echo2 POST, 都调 peer_verify),
# 再跑一个 client 用 peer_send 打过去。断言: GET/POST 都 200、签名验证通过、
# node 提取正确、json 字段解析正确。清理 server。
#
# 两个进程都需 --peer + PEER_SHARED(共享 HMAC 密钥) + PEER_NAME。对应设计
# 文档 docs/LAN_AGENT_LANGUAGE.md §5 步骤 4（双节点 e2e）。

set -eu

cd "$(dirname "$0")/.."

BIN=./bin/lume-core
if [ ! -x "${BIN}" ]; then
    echo "FAIL peer-e2e: build the binary first (make all)"
    exit 1
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0
trap 'exit 1' 1 2 3 15

PORT=18097
KEY="peer-e2e-shared-key"
export PEER_SHARED="$KEY"

# server
cat > "$tmp/srv.lume" <<EOF
server {
  port = $PORT;
}
get "/peer/echo", func(req) {
  let v = peer_verify(req, "GET");
  if (get(v, "ok", false)) {
    return { ok: true, node: get(v, "node", ""), msg: "hello " + str(get(v, "node", "")) };
  }
  return { ok: false, error: get(v, "error", "") };
};
post "/peer/echo2", func(req) {
  let v = peer_verify(req, "POST");
  if (get(v, "ok", false)) {
    return { ok: true, got: str(get(req, "body", "")) };
  }
  return { ok: false, error: get(v, "error", "") };
};
run();
EOF

PEER_NAME="e2e-server" "${BIN}" --peer "$tmp/srv.lume" > "$tmp/srv.log" 2>&1 &
SRV_PID=$!
trap 'kill "$SRV_PID" 2>/dev/null; rm -rf "$tmp"' 0 1 2 3 15

# wait for listen
i=0
while [ "$i" -lt 20 ]; do
    if curl -s --noproxy '*' -o /dev/null -m 2 "http://127.0.0.1:$PORT/peer/echo?node=x&ts=1&nonce=y&sig=z" 2>/dev/null; then
        break
    fi
    sleep 0.3
    i=$((i + 1))
done

# client
cat > "$tmp/cli.lume" <<EOF
let r1 = peer_send("127.0.0.1:$PORT", "/peer/echo");
let r2 = peer_send("127.0.0.1:$PORT", "/peer/echo2", "{\"text\":\"hi\"}");
print("GET ", stringify(r1));
print("POST ", stringify(r2));
EOF

OUT=$(PEER_NAME="e2e-client" "${BIN}" --peer "$tmp/cli.lume" 2>&1)
echo "$OUT"

# assertions
echo "$OUT" | grep -q '"ok":true' || { echo "FAIL peer-e2e: GET/POST not ok"; cat "$tmp/srv.log"; exit 1; }
echo "$OUT" | grep -q '"status":200' || { echo "FAIL peer-e2e: status not 200"; cat "$tmp/srv.log"; exit 1; }
echo "$OUT" | grep -q '"node":"e2e-client"' || { echo "FAIL peer-e2e: node not e2e-client"; cat "$tmp/srv.log"; exit 1; }
echo "$OUT" | grep -q '"json":' || { echo "FAIL peer-e2e: json field missing"; cat "$tmp/srv.log"; exit 1; }
# POST 回显 body（签名含 body → 对端收到原文）
echo "$OUT" | grep -q 'hi' || { echo "FAIL peer-e2e: POST body not echoed"; cat "$tmp/srv.log"; exit 1; }

echo "ok   peer-e2e: two-node signed round-trip (GET+POST)"
