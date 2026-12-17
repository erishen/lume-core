#!/bin/sh
# tests/delegate-e2e.sh — delegate 往返（delegate_submit → 假 executor →
# delegate_observe 懒推进）。
#
# 起一个真实 lume server 当外部 HTTP executor（POST /exec/submit → {job_id,ok};
# GET /exec/status → {state,result}), 再跑一个 client 用 delegate_submit +
# delegate_status + delegate_observe。断言: submit 返回 task_id(32 hex)、
# status 读到 working、observe 推进到 completed 并回填 result、记录文件落盘。
#
# 两个进程都需 --delegate（client 真正调 delegate_*; server 只是 executor,
# 不调, 但同 gate 无害）。executor 契约 env: DELEGATE_EXECUTOR_URL +
# DELEGATE_TASK_DIR。对应设计文档 docs/LAN_AGENT_LANGUAGE.md §9 步骤。
set -eu

cd "$(dirname "$0")/.."

BIN=./bin/lume-core
if [ ! -x "${BIN}" ]; then
    echo "FAIL delegate-e2e: build the binary first (make all)"
    exit 1
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0
trap 'exit 1' 1 2 3 15

PORT=18098
export DELEGATE_EXECUTOR_URL="http://127.0.0.1:$PORT"
export DELEGATE_TASK_DIR="$tmp/delegate"

# fake executor (lume server): 按契约响应 submit/status。
cat > "$tmp/exec.lume" <<EOF
server {
  port = $PORT;
};
post "/exec/submit", func(req) {
  let b = json(get(req, "body", "{}"));
  return { job_id: "job-" + str(get(b, "task", "x")), ok: true };
};
get "/exec/status", func(req) {
  let j = get(get(req, "query_params", {}), "job_id", "");
  return { state: "completed", result: { done: true, job: j } };
};
run();
EOF

"${BIN}" "$tmp/exec.lume" > "$tmp/exec.log" 2>&1 &
EXEC_PID=$!
trap 'kill "$EXEC_PID" 2>/dev/null; rm -rf "$tmp"' 0 1 2 3 15

# wait for listen
i=0
while [ "$i" -lt 20 ]; do
    if curl -s --noproxy '*' -o /dev/null -m 2 "http://127.0.0.1:$PORT/exec/status?job_id=probe" 2>/dev/null; then
        break
    fi
    sleep 0.3
    i=$((i + 1))
done

# client
cat > "$tmp/cli.lume" <<EOF
let id = delegate_submit("executor-1", "analyze", { dataset: "x" });
print("id=" + id);
let st = delegate_status(id);
print("status=" + stringify(st));
let ob = delegate_observe(id);
print("observe=" + stringify(ob));
let ob2 = delegate_observe(id);
print("observe2=" + stringify(ob2));
EOF

OUT=$("${BIN}" --delegate "$tmp/cli.lume" 2>&1)
echo "$OUT"

# assertions
echo "$OUT" | grep -qE '^id=[0-9a-f]{32}$' || { echo "FAIL delegate-e2e: submit not task_id"; cat "$tmp/exec.log"; exit 1; }
echo "$OUT" | grep -q '"state":"working"' || { echo "FAIL delegate-e2e: initial not working"; cat "$tmp/exec.log"; exit 1; }
echo "$OUT" | grep -q '"state":"completed"' || { echo "FAIL delegate-e2e: observe not completed"; cat "$tmp/exec.log"; exit 1; }
echo "$OUT" | grep -q '"done":true' || { echo "FAIL delegate-e2e: result not filled"; cat "$tmp/exec.log"; exit 1; }
# 记录文件落盘（DELEGATE_TASK_DIR 下每 task_id 一个 .json）
if ! ls "$tmp/delegate"/*.json >/dev/null 2>&1; then
    echo "FAIL delegate-e2e: record file missing"; cat "$tmp/exec.log"; exit 1
fi

echo "ok   delegate-e2e: submit -> observe lazy-advance round-trip"
