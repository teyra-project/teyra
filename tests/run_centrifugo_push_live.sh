#!/usr/bin/env bash
set -euo pipefail

task_dir="$(cd "$(dirname "$0")/.." && pwd)"
compiler="$(command -v "${TEYRA:-teyra}")" || { echo "Set TEYRA to a compiler executable" >&2; exit 2; }
centrifugo="$(command -v "${CENTRIFUGO_BIN:-centrifugo}")" || { echo "Set CENTRIFUGO_BIN to a server executable" >&2; exit 2; }
work_root="$task_dir/.build/test-locks"
mkdir -p "$work_root"
slot_name="${TEYRA_NATIVE_SLOT:-E}"
[[ "$slot_name" =~ ^[A-Z]$ ]] || { echo "Invalid TEYRA_NATIVE_SLOT" >&2; exit 2; }
slot="$work_root/native-slot-$slot_name.lock"
if ! mkdir "$slot" 2>/dev/null; then echo "native slot $slot_name is busy" >&2; exit 90; fi
printf 'task=DB08-PUSH-DELIVERY-LIVE slot=%s pid=%s\n' "$slot_name" "$$" > "$slot/owner"
umask 077
tmp="$(mktemp -d "${TMPDIR:-/tmp}/db08-push-live.XXXXXX")"
probe="$tmp/probe"
logs="$task_dir/logs"
port=27885
server_pid=""
client_pid=""
trace="$logs/db08-push-live.trace"
client="$probe/out/centrifugo-push-live"
mkdir -p "$logs"
cleanup() {
  local result=$?
  if [[ -n "$client_pid" ]]; then kill "$client_pid" 2>/dev/null || true; wait "$client_pid" 2>/dev/null || true; fi
  if [[ -n "$server_pid" ]]; then kill "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi
  lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-push-live-post-cleanup-listener.txt" 2>&1 || true
  rm -rf "$tmp" "$probe"
  rm -f "$slot/owner"
  rmdir "$slot" 2>/dev/null || true
  printf 'cleanup_result=%s\n' "$result" >> "$trace"
  printf '%s\n' "$result" > "$logs/db08-push-live-group.exit"
}
trap cleanup EXIT
printf 'task=DB08-PUSH-DELIVERY-LIVE pid=%s port=%s\n' "$$" "$port" > "$trace"
if [[ ! -x "$centrifugo" ]]; then echo "pinned Centrifugo executable is missing" >&2; exit 2; fi
mkdir -p "$probe/std/net" "$probe/tests" "$probe/out"
cp "$task_dir/std/net/websocket/frame.te" "$probe/std/net/websocket_frame.te"
cp "$task_dir/std/net/websocket/handshake.te" "$probe/std/net/websocket_handshake.te"
cp "$task_dir/std/net/websocket/client.te" "$probe/std/net/websocket_client.te"
cp "$task_dir/std/net/centrifugo.te" "$probe/std/net/centrifugo.te"
sed 's#"std/net/websocket/frame"#"./websocket_frame.te"#g; s#"std/net/websocket/handshake"#"./websocket_handshake.te"#g' "$probe/std/net/websocket_client.te" > "$probe/std/net/websocket_client.te.tmp"
mv "$probe/std/net/websocket_client.te.tmp" "$probe/std/net/websocket_client.te"
sed 's#"std/net/websocket/client"#"./websocket_client.te"#g; s#"std/net/websocket/frame"#"./websocket_frame.te"#g' "$probe/std/net/centrifugo.te" > "$probe/std/net/centrifugo.te.tmp"
mv "$probe/std/net/centrifugo.te.tmp" "$probe/std/net/centrifugo.te"
sed 's#../std/net/centrifugo.te#../std/net/centrifugo.te#g; s#../std/net/websocket_client.te#../std/net/websocket_client.te#g' "$task_dir/tests/fixtures/centrifugo_push_delivery.te" > "$probe/tests/centrifugo_push_delivery.te"
shasum -a 256 "$compiler" > "$logs/db08-push-live.compiler.sha256"
shasum -a 256 "$centrifugo" > "$logs/db08-push-live.server.sha256"
shasum -a 256 "$task_dir/std/net/centrifugo.te" "$task_dir/tests/fixtures/centrifugo_push_delivery.te" "$task_dir/tests/run_centrifugo_push_live.sh" "$task_dir/docs/db08-push-delivery-contract.md" > "$logs/db08-push-live.source.sha256"
"$centrifugo" version > "$logs/db08-push-live.server-version.txt" 2>&1
"$compiler" check "$probe/tests/centrifugo_push_delivery.te" > "$logs/db08-push-live-check.log" 2>&1
"$compiler" build "$probe/tests/centrifugo_push_delivery.te" -o "$client" > "$logs/db08-push-live-build.log" 2>&1
shasum -a 256 "$client" > "$logs/db08-push-live-client.sha256"
cat > "$tmp/centrifugo.json" <<JSON
{
  "client": {"insecure": true},
  "http_api": {"insecure": true},
  "http_server": {"address": "127.0.0.1", "port": "$port"},
  "channel": {"namespaces": [{"name": "db08"}]}
}
JSON
chmod 600 "$tmp/centrifugo.json"
shasum -a 256 "$tmp/centrifugo.json" > "$logs/db08-push-live.config.sha256"
"$centrifugo" --config "$tmp/centrifugo.json" > "$logs/db08-push-live.server.log" 2>&1 &
server_pid=$!
printf '%s\n' "$server_pid" > "$logs/db08-push-live.server.pid"
ready=0
for _ in $(seq 1 100); do
  if ! kill -0 "$server_pid" 2>/dev/null; then break; fi
  if curl --silent --output /dev/null --max-time 1 "http://127.0.0.1:$port/health"; then ready=1; break; fi
  sleep 0.1
done
if [[ "$ready" != 1 ]]; then echo "Centrifugo did not become ready" >&2; cat "$logs/db08-push-live.server.log" >&2; exit 91; fi
lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-push-live-listener.txt" 2>&1
if ! rg -q '127\.0\.0\.1:' "$logs/db08-push-live-listener.txt"; then echo "Centrifugo is not confirmed loopback-only" >&2; exit 92; fi
signal_one="$tmp/one"
signal_two="$tmp/two"
signal_overflow="$tmp/overflow"
TEYRA_PUSH_SIGNAL_ONE="$signal_one" TEYRA_PUSH_SIGNAL_TWO="$signal_two" TEYRA_PUSH_SIGNAL_OVERFLOW="$signal_overflow" "$client" > "$logs/db08-push-live.client.log" 2>&1 &
client_pid=$!
publish() {
  local n="$1"
  curl --fail --silent --show-error --max-time 3 -H 'Content-Type: application/json' --data "{\"channel\":\"db08:test\",\"data\":{\"n\":$n}}" "http://127.0.0.1:$port/api/publish" > "$tmp/publish-$n.json"
  rg -q '"result"' "$tmp/publish-$n.json"
}
wait_marker() {
  local marker="$1"
  for _ in $(seq 1 150); do
    if rg -q "^$marker$" "$logs/db08-push-live.client.log"; then return 0; fi
    if ! kill -0 "$client_pid" 2>/dev/null; then cat "$logs/db08-push-live.client.log" >&2; return 1; fi
    sleep 0.1
  done
  echo "client marker deadline elapsed: $marker" >&2
  return 1
}
wait_marker PUSH_PHASE_ONE_SUBSCRIBED
publish 101
touch "$signal_one"
wait_marker PUSH_PHASE_TWO_SUBSCRIBED
publish 202
touch "$signal_two"
wait_marker PUSH_OVERFLOW_SUBSCRIBED
n=300
while [[ "$n" -lt 365 ]]; do publish "$n"; n=$((n + 1)); done
touch "$signal_overflow"
set +e
wait "$client_pid"
client_result=$?
set -e
client_pid=""
printf '%s\n' "$client_result" > "$logs/db08-push-live.client.exit"
if [[ "$client_result" -ne 0 ]] || ! rg -q '^DB08_PUSH_DELIVERY_OK$' "$logs/db08-push-live.client.log"; then cat "$logs/db08-push-live.client.log" >&2; exit 93; fi
printf 'server_publish_before_reply_routing=pass caller_reconnect_delivery=pass queue_overflow=pass\n' > "$logs/db08-push-live-outcome.txt"
