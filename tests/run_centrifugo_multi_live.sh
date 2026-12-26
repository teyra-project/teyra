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
printf 'task=DB08-MULTI-SUBSCRIPTIONS slot=%s pid=%s\n' "$slot_name" "$$" > "$slot/owner"
umask 077
tmp="$(mktemp -d "${TMPDIR:-/tmp}/db08-multi-live.XXXXXX")"
probe="$tmp/probe"
logs="$task_dir/logs"
port=27888
server_pid=""
client_pid=""
client="$probe/out/centrifugo-multi-live"
mkdir -p "$logs"
cleanup() {
  local result=$?
  if [[ -n "$client_pid" ]]; then kill "$client_pid" 2>/dev/null || true; wait "$client_pid" 2>/dev/null || true; fi
  if [[ -n "$server_pid" ]]; then kill "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi
  lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-multi-live-post-cleanup-listener.txt" 2>&1 || true
  rm -rf "$tmp" "$probe"
  rm -f "$slot/owner"
  rmdir "$slot" 2>/dev/null || true
  printf 'cleanup_result=%s\n' "$result" > "$logs/db08-multi-live.trace"
  printf '%s\n' "$result" > "$logs/db08-multi-live-group.exit"
}
trap cleanup EXIT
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
cp "$task_dir/tests/fixtures/centrifugo_multi_live.te" "$probe/tests/centrifugo_multi_live.te"
shasum -a 256 "$compiler" > "$logs/db08-multi-live.compiler.sha256"
shasum -a 256 "$centrifugo" > "$logs/db08-multi-live.server.sha256"
shasum -a 256 "$task_dir/std/net/centrifugo.te" "$task_dir/tests/fixtures/centrifugo_multi_live.te" "$task_dir/tests/run_centrifugo_multi_live.sh" "$task_dir/docs/db08-multi-subscription-contract.md" > "$logs/db08-multi-live.source.sha256"
"$centrifugo" version > "$logs/db08-multi-live.server-version.txt" 2>&1
"$compiler" check "$probe/tests/centrifugo_multi_live.te" > "$logs/db08-multi-live-check.log" 2>&1
"$compiler" build "$probe/tests/centrifugo_multi_live.te" -o "$client" > "$logs/db08-multi-live-build.log" 2>&1
shasum -a 256 "$client" > "$logs/db08-multi-live-client.sha256"
cat > "$tmp/centrifugo.json" <<JSON
{
  "client": {"insecure": true},
  "http_api": {"insecure": true},
  "http_server": {"address": "127.0.0.1", "port": "$port"},
  "channel": {"namespaces": [{"name": "db08"}]}
}
JSON
chmod 600 "$tmp/centrifugo.json"
shasum -a 256 "$tmp/centrifugo.json" > "$logs/db08-multi-live.config.sha256"
"$centrifugo" --config "$tmp/centrifugo.json" > "$logs/db08-multi-live.server.log" 2>&1 &
server_pid=$!
printf '%s\n' "$server_pid" > "$logs/db08-multi-live.server.pid"
ready=0
for _ in $(seq 1 100); do
  if ! kill -0 "$server_pid" 2>/dev/null; then break; fi
  if curl --silent --output /dev/null --max-time 1 "http://127.0.0.1:$port/health"; then ready=1; break; fi
  sleep 0.1
done
if [[ "$ready" != 1 ]]; then echo "Centrifugo did not become ready" >&2; cat "$logs/db08-multi-live.server.log" >&2; exit 91; fi
lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-multi-live-listener.txt" 2>&1
if ! rg -q '127\.0\.0\.1:' "$logs/db08-multi-live-listener.txt"; then echo "Centrifugo is not confirmed loopback-only" >&2; exit 92; fi
signal_one="$tmp/first"
signal_two="$tmp/second"
TEYRA_MULTI_SIGNAL_ONE="$signal_one" TEYRA_MULTI_SIGNAL_TWO="$signal_two" "$client" > "$logs/db08-multi-live.client.log" 2>&1 &
client_pid=$!
publish() {
  local channel="$1" n="$2"
  curl --fail --silent --show-error --max-time 3 -H 'Content-Type: application/json' --data "{\"channel\":\"$channel\",\"data\":{\"n\":$n}}" "http://127.0.0.1:$port/api/publish" > "$tmp/publish-$n.json"
  rg -q '"result"' "$tmp/publish-$n.json"
}
wait_marker() {
  local marker="$1"
  for _ in $(seq 1 150); do
    if rg -q "^$marker$" "$logs/db08-multi-live.client.log"; then return 0; fi
    if ! kill -0 "$client_pid" 2>/dev/null; then cat "$logs/db08-multi-live.client.log" >&2; return 1; fi
    sleep 0.1
  done
  echo "client marker deadline elapsed: $marker" >&2
  return 1
}
wait_marker MULTI_SUBSCRIBED
publish db08:first 10
publish db08:second 20
touch "$signal_one"
wait_marker MULTI_FIRST_REMOVED
publish db08:second 21
touch "$signal_two"
set +e
wait "$client_pid"
client_result=$?
set -e
client_pid=""
printf '%s\n' "$client_result" > "$logs/db08-multi-live.client.exit"
if [[ "$client_result" -ne 0 ]] || ! rg -q '^DB08_MULTI_CHANNEL_OK$' "$logs/db08-multi-live.client.log"; then cat "$logs/db08-multi-live.client.log" >&2; exit 93; fi
printf 'two_channels_one_connection=pass unsubscribe_isolation=pass sibling_push=pass\n' > "$logs/db08-multi-live-outcome.txt"
