#!/usr/bin/env bash
set -euo pipefail

task_dir="$(cd "$(dirname "$0")/.." && pwd)"
work_root="$(cd "$task_dir/../.." && pwd)"
slot_name="${VEYRA_NATIVE_SLOT:-F}"
slot="$work_root/native-slot-$slot_name.lock"
if ! mkdir "$slot" 2>/dev/null; then echo "native slot $slot_name is busy" >&2; exit 90; fi
printf 'task=DB08-HISTORY-LIVE slot=%s pid=%s\n' "$slot_name" "$$" > "$slot/owner"
umask 077
tmp="$(mktemp -d "${TMPDIR:-/tmp}/db08-history-live.XXXXXX")"
probe="$task_dir/.history-live-probe"
logs="$task_dir/logs"
port=27892
server_pid=""
compiler="$work_root/verify-pipeline-006-attempt-3-continuation/generation-2"
centrifugo="${CENTRIFUGO_BIN:-/tmp/veyra-centrifugo-db07/centrifugo}"
client="$probe/out/centrifugo-history-live"
mkdir -p "$logs"
: > "$logs/db08-history-live.trace"
stage() { printf 'stage=%s\n' "$1" >> "$logs/db08-history-live.trace"; }
cleanup() {
  local result=$?
  if [[ -n "$server_pid" ]]; then kill "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi
  lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-history-live-post-cleanup-listener.txt" 2>&1 || true
  rm -rf "$tmp" "$probe"
  rm -f "$slot/owner"; rmdir "$slot" 2>/dev/null || true
  printf 'cleanup_result=%s\n' "$result" >> "$logs/db08-history-live.trace"
  printf '%s\n' "$result" > "$logs/db08-history-live-group.exit"
}
trap cleanup EXIT
if [[ ! -x "$centrifugo" ]]; then echo "pinned Centrifugo executable is missing" >&2; exit 2; fi
stage fixtures
mkdir -p "$probe/std/net" "$probe/tests" "$probe/out"
cp "$task_dir/std/net_websocket_frame.ve" "$probe/std/net/websocket_frame.ve"
cp "$task_dir/std/net_websocket_handshake.ve" "$probe/std/net/websocket_handshake.ve"
cp "$task_dir/std/net_websocket_client.ve" "$probe/std/net/websocket_client.ve"
cp "$task_dir/std/net_centrifugo.ve" "$probe/std/net/centrifugo.ve"
sed 's#"std/net/websocket/frame"#"./websocket_frame.ve"#g; s#"std/net/websocket/handshake"#"./websocket_handshake.ve"#g' "$probe/std/net/websocket_client.ve" > "$probe/std/net/websocket_client.ve.tmp"
mv "$probe/std/net/websocket_client.ve.tmp" "$probe/std/net/websocket_client.ve"
sed 's#"std/net/websocket/client"#"./websocket_client.ve"#g; s#"std/net/websocket/frame"#"./websocket_frame.ve"#g' "$probe/std/net/centrifugo.ve" > "$probe/std/net/centrifugo.ve.tmp"
mv "$probe/std/net/centrifugo.ve.tmp" "$probe/std/net/centrifugo.ve"
cp "$task_dir/tests/fixtures/centrifugo_history_live.ve" "$probe/tests/"
shasum -a 256 "$compiler" > "$logs/db08-history-live.compiler.sha256"
shasum -a 256 "$centrifugo" > "$logs/db08-history-live.server.sha256"
shasum -a 256 "$task_dir/std/net_centrifugo.ve" "$task_dir/tests/fixtures/centrifugo_history_live.ve" "$task_dir/tests/run_centrifugo_history_live.sh" "$task_dir/docs/db08-history-contract.md" > "$logs/db08-history-live.source.sha256"
"$centrifugo" version > "$logs/db08-history-live.server-version.txt" 2>&1
"$compiler" check "$probe/tests/centrifugo_history_live.ve" > "$logs/db08-history-live-check.log" 2>&1
stage build
"$compiler" build "$probe/tests/centrifugo_history_live.ve" -o "$client" > "$logs/db08-history-live-build.log" 2>&1
shasum -a 256 "$client" > "$logs/db08-history-live.client.sha256"
stage secret
secret="$(openssl rand -hex 32)"
stage config
printf '{\n  "client": {"token": {"hmac_secret_key": "%s"}},\n  "http_server": {"address": "127.0.0.1", "port": "%s"},\n  "channel": {"namespaces": [\n    {"name": "db08", "allow_subscribe_for_client": true, "allow_publish_for_client": true, "allow_history_for_subscriber": true, "history_size": 2, "history_ttl": "300s"},\n    {"name": "deny", "allow_subscribe_for_client": true, "allow_publish_for_client": true, "history_size": 2, "history_ttl": "300s"}\n  ]}\n}\n' "$secret" "$port" > "$tmp/centrifugo.json"
stage config-written
chmod 600 "$tmp/centrifugo.json"
shasum -a 256 "$tmp/centrifugo.json" > "$logs/db08-history-live.config.sha256"
stage token
"$centrifugo" gentoken --config "$tmp/centrifugo.json" --user db08-history-test --ttl -1 --quiet > "$tmp/connection.jwt"
connection_token="$(cat "$tmp/connection.jwt")"
stage server-start
"$centrifugo" --config "$tmp/centrifugo.json" > "$logs/db08-history-live.server.log" 2>&1 & server_pid=$!
printf '%s\n' "$server_pid" > "$logs/db08-history-live.server.pid"
ready=0
for _ in $(seq 1 100); do
  if ! kill -0 "$server_pid" 2>/dev/null; then break; fi
  if curl --silent --output /dev/null --max-time 1 "http://127.0.0.1:$port/health"; then ready=1; break; fi
  sleep 0.1
done
if [[ "$ready" != 1 ]]; then echo "Centrifugo did not become ready" >&2; cat "$logs/db08-history-live.server.log" >&2; exit 91; fi
stage server-ready
lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-history-live-listener.txt" 2>&1
if ! rg -q '127\.0\.0\.1:' "$logs/db08-history-live-listener.txt"; then echo "Centrifugo is not confirmed loopback-only" >&2; exit 92; fi
VEYRA_CENTRIFUGO_CONNECTION_TOKEN="$connection_token" "$client" > "$logs/db08-history-live.client.log" 2>&1
stage client-complete
rg -q '^DB08_HISTORY_LIVE_OK$' "$logs/db08-history-live.client.log"
if rg -F "$secret" "$logs"/db08-history-live*; then echo "HMAC secret leaked into logs" >&2; exit 94; fi
if rg -F "$connection_token" "$logs"/db08-history-live*; then echo "connection token leaked into logs" >&2; exit 95; fi
printf 'centrifugo_6_10_3=pass current_position=pass reverse_page=pass since_page=pass permission_rejection=pass\n' > "$logs/db08-history-live.outcome.txt"
