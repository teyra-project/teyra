#!/usr/bin/env bash
set -euo pipefail

task_dir="$(cd "$(dirname "$0")/.." && pwd)"
work_root="$(cd "$task_dir/../.." && pwd)"
slot_name="${VEYRA_NATIVE_SLOT:-F}"
slot="$work_root/native-slot-$slot_name.lock"
if ! mkdir "$slot" 2>/dev/null; then echo "native slot $slot_name is busy" >&2; exit 90; fi
printf 'task=DB08-CLIENT-PUBLISH-LIVE slot=%s pid=%s\n' "$slot_name" "$$" > "$slot/owner"
umask 077
tmp="$(mktemp -d /private/tmp/db08-client-publish-live.XXXXXX)"
probe="$task_dir/.client-publish-live-probe"
logs="$task_dir/logs"
port=27891
server_pid=""
compiler="$work_root/verify-pipeline-006-attempt-3-continuation/generation-2"
centrifugo="/private/tmp/veyra-centrifugo-db07/centrifugo"
client="$probe/out/centrifugo-client-publish-live"
mkdir -p "$logs"
cleanup() {
  local result=$?
  if [[ -n "$server_pid" ]]; then kill "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi
  lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-client-publish-live-post-cleanup-listener.txt" 2>&1 || true
  rm -rf "$tmp" "$probe"
  rm -f "$slot/owner"; rmdir "$slot" 2>/dev/null || true
  printf 'cleanup_result=%s\n' "$result" > "$logs/db08-client-publish-live.trace"
  printf '%s\n' "$result" > "$logs/db08-client-publish-live-group.exit"
}
trap cleanup EXIT
if [[ ! -x "$centrifugo" ]]; then echo "pinned Centrifugo executable is missing" >&2; exit 2; fi
mkdir -p "$probe/std/net" "$probe/tests" "$probe/out"
cp "$task_dir/std/net_websocket_frame.ve" "$probe/std/net/websocket_frame.ve"
cp "$task_dir/std/net_websocket_handshake.ve" "$probe/std/net/websocket_handshake.ve"
cp "$task_dir/std/net_websocket_client.ve" "$probe/std/net/websocket_client.ve"
cp "$task_dir/std/net_centrifugo.ve" "$probe/std/net/centrifugo.ve"
sed 's#"std/net/websocket/frame"#"./websocket_frame.ve"#g; s#"std/net/websocket/handshake"#"./websocket_handshake.ve"#g' "$probe/std/net/websocket_client.ve" > "$probe/std/net/websocket_client.ve.tmp"
mv "$probe/std/net/websocket_client.ve.tmp" "$probe/std/net/websocket_client.ve"
sed 's#"std/net/websocket/client"#"./websocket_client.ve"#g; s#"std/net/websocket/frame"#"./websocket_frame.ve"#g' "$probe/std/net/centrifugo.ve" > "$probe/std/net/centrifugo.ve.tmp"
mv "$probe/std/net/centrifugo.ve.tmp" "$probe/std/net/centrifugo.ve"
cp "$task_dir/tests/fixtures/centrifugo_client_publish_live.ve" "$probe/tests/"
shasum -a 256 "$compiler" > "$logs/db08-client-publish-live.compiler.sha256"
shasum -a 256 "$centrifugo" > "$logs/db08-client-publish-live.server.sha256"
shasum -a 256 "$task_dir/std/net_centrifugo.ve" "$task_dir/tests/fixtures/centrifugo_client_publish_live.ve" "$task_dir/tests/run_centrifugo_client_publish_live.sh" "$task_dir/docs/db08-client-publish-contract.md" > "$logs/db08-client-publish-live.source.sha256"
"$centrifugo" version > "$logs/db08-client-publish-live.server-version.txt" 2>&1
"$compiler" check "$probe/tests/centrifugo_client_publish_live.ve" > "$logs/db08-client-publish-live-check.log" 2>&1
"$compiler" build "$probe/tests/centrifugo_client_publish_live.ve" -o "$client" > "$logs/db08-client-publish-live-build.log" 2>&1
shasum -a 256 "$client" > "$logs/db08-client-publish-live.client.sha256"
cat > "$tmp/centrifugo.json" <<JSON
{
  "client": {"insecure": true},
  "http_server": {"address": "127.0.0.1", "port": "$port"},
  "channel": {"namespaces": [
    {"name": "db08", "allow_subscribe_for_client": true, "allow_publish_for_client": true},
    {"name": "deny", "allow_subscribe_for_client": true}
  ]}
}
JSON
chmod 600 "$tmp/centrifugo.json"
shasum -a 256 "$tmp/centrifugo.json" > "$logs/db08-client-publish-live.config.sha256"
"$centrifugo" --config "$tmp/centrifugo.json" > "$logs/db08-client-publish-live.server.log" 2>&1 & server_pid=$!
printf '%s\n' "$server_pid" > "$logs/db08-client-publish-live.server.pid"
ready=0
for _ in $(seq 1 100); do
  if ! kill -0 "$server_pid" 2>/dev/null; then break; fi
  if curl --silent --output /dev/null --max-time 1 "http://127.0.0.1:$port/health"; then ready=1; break; fi
  sleep 0.1
done
if [[ "$ready" != 1 ]]; then echo "Centrifugo did not become ready" >&2; cat "$logs/db08-client-publish-live.server.log" >&2; exit 91; fi
lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-client-publish-live-listener.txt" 2>&1
if ! rg -q '127\.0\.0\.1:' "$logs/db08-client-publish-live-listener.txt"; then echo "Centrifugo is not confirmed loopback-only" >&2; exit 92; fi
"$client" > "$logs/db08-client-publish-live.client.log" 2>&1
rg -q '^DB08_CLIENT_PUBLISH_LIVE_OK$' "$logs/db08-client-publish-live.client.log"
rg -q '^LIVE_REJECTION_PRESERVED_SESSION$' "$logs/db08-client-publish-live.client.log"
printf 'centrifugo_6_10_3=pass local_rejection=pass permitted_publish_ack=pass subscriber_push=pass\n' > "$logs/db08-client-publish-live.outcome.txt"
