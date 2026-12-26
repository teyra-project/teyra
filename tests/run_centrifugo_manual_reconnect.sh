#!/usr/bin/env bash
set -euo pipefail

task_dir="$(cd "$(dirname "$0")/.." && pwd)"
compiler="$(command -v "${TEYRA:-teyra}")" || { echo "Set TEYRA to a compiler executable" >&2; exit 2; }
centrifugo="$(command -v "${CENTRIFUGO_BIN:-centrifugo}")" || { echo "Set CENTRIFUGO_BIN to a server executable" >&2; exit 2; }
work_root="$task_dir/.build/test-locks"
mkdir -p "$work_root"
slot="$work_root/native-slot-F.lock"
if ! mkdir "$slot" 2>/dev/null; then echo "native slot F is busy" >&2; exit 90; fi
printf 'task=DB08-MANUAL-RECONNECT slot=F pid=%s\n' "$$" > "$slot/owner"
umask 077
tmp="$(mktemp -d "${TMPDIR:-/tmp}/db08-manual-reconnect.XXXXXX")"
server_pid=""
port=27884
probe="$tmp/probe"
client="$probe/out/manual-reconnect"
logs="$task_dir/logs"
trace="$logs/db-08-manual-reconnect-runner-trace.log"
cleanup() {
  local code=$?
  printf 'cleanup code=%s server_pid_set=%s\n' "$code" "$([[ -n "$server_pid" ]] && echo yes || echo no)" >> "$trace" 2>/dev/null || true
  if [[ -n "$server_pid" ]]; then kill "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi
  lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db-08-manual-reconnect-post-cleanup-listener.txt" 2>&1 || true
  rm -rf "$tmp"
  rm -f "$slot/owner"
  rmdir "$slot" 2>/dev/null || true
  printf '%s\n' "$code" > "$logs/db-08-manual-reconnect-group.exit"
}
trap cleanup EXIT
printf 'stage=lock-acquired tmp=%s\n' "$tmp" > "$trace"
mkdir -p "$logs" "$probe/std/net" "$probe/tests" "$probe/out"
cp "$task_dir/std/net/websocket/frame.te" "$probe/std/net/websocket_frame.te"
cp "$task_dir/std/net/websocket/handshake.te" "$probe/std/net/websocket_handshake.te"
cp "$task_dir/std/net/websocket/client.te" "$probe/std/net/websocket_client.te"
cp "$task_dir/std/net/centrifugo.te" "$probe/std/net/centrifugo.te"
sed 's#"std/net/websocket/frame"#"./websocket_frame.te"#g; s#"std/net/websocket/handshake"#"./websocket_handshake.te"#g' "$probe/std/net/websocket_client.te" > "$probe/std/net/websocket_client.te.tmp"
mv "$probe/std/net/websocket_client.te.tmp" "$probe/std/net/websocket_client.te"
sed 's#"std/net/websocket/client"#"./websocket_client.te"#g; s#"std/net/websocket/frame"#"./websocket_frame.te"#g' "$probe/std/net/centrifugo.te" > "$probe/std/net/centrifugo.te.tmp"
mv "$probe/std/net/centrifugo.te.tmp" "$probe/std/net/centrifugo.te"
sed 's#../../std/net/centrifugo.te#../std/net/centrifugo.te#g; s#../../std/net/websocket/client.te#../std/net/websocket_client.te#g' "$task_dir/tests/fixtures/centrifugo_manual_reconnect.te" > "$probe/tests/manual_reconnect.te"
printf 'stage=overlay-ready\n' >> "$trace"
shasum -a 256 "$task_dir/std/net/centrifugo.te" "$task_dir/tests/fixtures/centrifugo_manual_reconnect.te" > "$logs/db-08-manual-reconnect-source.sha256"
shasum -a 256 "$compiler" > "$logs/db-08-manual-reconnect-compiler.sha256"
shasum -a 256 "$centrifugo" > "$logs/db-08-manual-reconnect-server.sha256"
shasum -a 256 "$task_dir/tests/run_centrifugo_manual_reconnect.sh" > "$logs/db-08-manual-reconnect-runner.sha256"
"$compiler" --version > "$logs/db-08-manual-reconnect-compiler.txt" 2>&1
set +e
"$compiler" check "$probe/tests/manual_reconnect.te" > "$logs/db-08-manual-reconnect-source-check.log" 2>&1
status=$?; printf '%s\n' "$status" > "$logs/db-08-manual-reconnect-source-check.exit"
if [[ $status -ne 0 ]]; then exit "$status"; fi
rm -f "$client"
"$compiler" build "$probe/tests/manual_reconnect.te" -o "$client" > "$logs/db-08-manual-reconnect-build.log" 2>&1
status=$?; printf '%s\n' "$status" > "$logs/db-08-manual-reconnect-build.exit"
if [[ $status -ne 0 ]]; then exit "$status"; fi
set -e
shasum -a 256 "$client" > "$logs/db-08-manual-reconnect-client.sha256"
secret="$(openssl rand -hex 32)"
cat > "$tmp/centrifugo.json" <<JSON
{
  "client": {"token": {"hmac_secret_key": "$secret"}},
  "http_api": {"insecure": true},
  "http_server": {"address": "127.0.0.1", "port": "$port"},
  "channel": {"namespaces": [{"name": "db08", "history_size": 2, "history_ttl": "300s", "force_recovery": true}]}
}
JSON
shasum -a 256 "$tmp/centrifugo.json" > "$logs/db-08-manual-reconnect-config-template.sha256"
"$centrifugo" gentoken --config "$tmp/centrifugo.json" --user db08-user --ttl -1 --quiet > "$tmp/connection.jwt"
"$centrifugo" gensubtoken --config "$tmp/centrifugo.json" --user db08-user --channel db08:test --ttl 300 --quiet > "$tmp/subscription.jwt"
connection_token="$(cat "$tmp/connection.jwt")"
subscription_token="$(cat "$tmp/subscription.jwt")"
"$centrifugo" --config "$tmp/centrifugo.json" > "$logs/db-08-manual-reconnect-server.log" 2>&1 &
server_pid=$!
printf '%s\n' "$server_pid" > "$logs/db-08-manual-reconnect-server.pid"
ready=0
for _ in $(seq 1 100); do
  if ! kill -0 "$server_pid" 2>/dev/null; then break; fi
  if curl --silent --output /dev/null --max-time 1 "http://127.0.0.1:$port/health"; then ready=1; break; fi
  sleep 0.1
done
if [[ $ready -ne 1 ]]; then echo "Centrifugo did not become ready" >&2; exit 91; fi
lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db-08-manual-reconnect-listener.txt" 2>&1

run_client() {
  local mode="$1" log="$2" epoch="${3:-}"; shift 3
  set +e
  TEYRA_CENTRIFUGO_CONNECTION_TOKEN="$connection_token" TEYRA_CENTRIFUGO_SUBSCRIPTION_TOKEN="$subscription_token" TEYRA_MANUAL_RECONNECT_MODE="$mode" TEYRA_MANUAL_RECONNECT_EPOCH="$epoch" "$client" > "$logs/$log" 2>&1
  local result=$?
  set -e
  printf '%s\n' "$result" > "$logs/$log.exit"
  return "$result"
}
set +e
TEYRA_CENTRIFUGO_CONNECTION_TOKEN="$connection_token" TEYRA_CENTRIFUGO_SUBSCRIPTION_TOKEN="$subscription_token" TEYRA_MANUAL_RECONNECT_MODE=start "$client" > "$logs/db-08-manual-reconnect-start.log" 2>&1
status=$?
printf '%s\n' "$status" > "$logs/db-08-manual-reconnect-start.exit"
set -e
if [[ $status -ne 0 ]]; then exit 92; fi
position_line="$(rg '^POSITION ' "$logs/db-08-manual-reconnect-start.log")"
read -r marker epoch offset <<< "$position_line"
if [[ "$marker" != POSITION || -z "$epoch" || "$offset" != 0 ]]; then exit 93; fi
publish() {
  local n="$1"
  curl --fail --silent --show-error --max-time 3 -H 'Content-Type: application/json' --data "{\"channel\":\"db08:test\",\"data\":{\"n\":$n}}" "http://127.0.0.1:$port/api/publish" > "$tmp/publish-$n.json"
  rg -q '"result"' "$tmp/publish-$n.json"
}
publish 1
publish 2
run_client recover db-08-manual-reconnect-replay.log "$epoch"
if ! rg -q '^CENTRIFUGO_MANUAL_RECONNECT_OK$' "$logs/db-08-manual-reconnect-replay.log"; then exit 94; fi
publish 3
publish 4
publish 5
run_client gap db-08-manual-reconnect-gap.log "$epoch"
if ! rg -q '^CENTRIFUGO_MANUAL_RECONNECT_GAP_OK$' "$logs/db-08-manual-reconnect-gap.log"; then exit 95; fi
for credential in "$secret" "$connection_token" "$subscription_token"; do
  if rg -F -q -- "$credential" "$logs"/*.log; then echo "credential material was found in a captured log" >&2; exit 96; fi
done
printf 'caller_reconnect=ok replay=ok gap=ok; logs contain no credentials\n' > "$logs/db-08-manual-reconnect-outcome.txt"
printf 'stage=peer-cases-passed\n' >> "$trace"
