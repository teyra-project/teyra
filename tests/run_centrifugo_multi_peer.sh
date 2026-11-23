#!/usr/bin/env bash
set -euo pipefail

task_dir="$(cd "$(dirname "$0")/.." && pwd)"
work_root="$(cd "$task_dir/../.." && pwd)"
slot_name="${VEYRA_NATIVE_SLOT:-E}"
slot="$work_root/native-slot-$slot_name.lock"
if ! mkdir "$slot" 2>/dev/null; then echo "native slot $slot_name is busy" >&2; exit 90; fi
printf 'task=DB08-MULTI-SUBSCRIPTIONS slot=%s pid=%s\n' "$slot_name" "$$" > "$slot/owner"
umask 077
tmp="$(mktemp -d "${TMPDIR:-/tmp}/db08-multi-peer.XXXXXX")"
probe="$task_dir/.multi-probe"
logs="$task_dir/logs"
port=27887
peer_pid=""
compiler="$work_root/verify-pipeline-006-attempt-3-continuation/generation-2"
mkdir -p "$logs"
cleanup() {
  local result=$?
  if [[ -n "$peer_pid" ]]; then kill "$peer_pid" 2>/dev/null || true; wait "$peer_pid" 2>/dev/null || true; fi
  lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-multi-peer-post-cleanup-listener.txt" 2>&1 || true
  rm -rf "$tmp" "$probe"
  rm -f "$slot/owner"
  rmdir "$slot" 2>/dev/null || true
  printf 'cleanup_result=%s\n' "$result" > "$logs/db08-multi-peer.trace"
  printf '%s\n' "$result" > "$logs/db08-multi-peer-group.exit"
}
trap cleanup EXIT
mkdir -p "$probe/std/net" "$probe/tests" "$probe/out"
cp "$task_dir/std/net_websocket_frame.ve" "$probe/std/net/websocket_frame.ve"
cp "$task_dir/std/net_websocket_handshake.ve" "$probe/std/net/websocket_handshake.ve"
cp "$task_dir/std/net_websocket_client.ve" "$probe/std/net/websocket_client.ve"
cp "$task_dir/std/net_centrifugo.ve" "$probe/std/net/centrifugo.ve"
sed 's#"std/net/websocket/frame"#"./websocket_frame.ve"#g; s#"std/net/websocket/handshake"#"./websocket_handshake.ve"#g' "$probe/std/net/websocket_client.ve" > "$probe/std/net/websocket_client.ve.tmp"
mv "$probe/std/net/websocket_client.ve.tmp" "$probe/std/net/websocket_client.ve"
sed 's#"std/net/websocket/client"#"./websocket_client.ve"#g; s#"std/net/websocket/frame"#"./websocket_frame.ve"#g' "$probe/std/net/centrifugo.ve" > "$probe/std/net/centrifugo.ve.tmp"
mv "$probe/std/net/centrifugo.ve.tmp" "$probe/std/net/centrifugo.ve"
cp "$task_dir/tests/fixtures/centrifugo_multi_peer.ve" "$probe/tests/centrifugo_multi_peer.ve"
cp "$task_dir/tests/fixtures/centrifugo_multi_peer_client.ve" "$probe/tests/centrifugo_multi_peer_client.ve"
shasum -a 256 "$compiler" > "$logs/db08-multi-peer.compiler.sha256"
shasum -a 256 "$task_dir/std/net_centrifugo.ve" "$task_dir/tests/fixtures/centrifugo_multi_peer.ve" "$task_dir/tests/fixtures/centrifugo_multi_peer_client.ve" "$task_dir/tests/run_centrifugo_multi_peer.sh" "$task_dir/docs/db08-multi-subscription-contract.md" > "$logs/db08-multi-peer.source.sha256"
"$compiler" check "$probe/tests/centrifugo_multi_peer.ve" > "$logs/db08-multi-peer-check.log" 2>&1
"$compiler" check "$probe/tests/centrifugo_multi_peer_client.ve" >> "$logs/db08-multi-peer-check.log" 2>&1
"$compiler" build "$probe/tests/centrifugo_multi_peer.ve" -o "$probe/out/peer" > "$logs/db08-multi-peer-build.log" 2>&1
"$compiler" build "$probe/tests/centrifugo_multi_peer_client.ve" -o "$probe/out/client" >> "$logs/db08-multi-peer-build.log" 2>&1
shasum -a 256 "$probe/out/peer" "$probe/out/client" > "$logs/db08-multi-peer-binaries.sha256"
"$probe/out/peer" > "$logs/db08-multi-peer-server.log" 2>&1 &
peer_pid=$!
printf '%s\n' "$peer_pid" > "$logs/db08-multi-peer-server.pid"
ready=0
for _ in $(seq 1 100); do
  if ! kill -0 "$peer_pid" 2>/dev/null; then break; fi
  if rg -q '^READY$' "$logs/db08-multi-peer-server.log"; then ready=1; break; fi
  sleep 0.1
done
if [[ "$ready" != 1 ]]; then echo "multi mock peer did not become ready" >&2; cat "$logs/db08-multi-peer-server.log" >&2; exit 91; fi
lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-multi-peer-listener.txt" 2>&1
if ! rg -q '127\.0\.0\.1:' "$logs/db08-multi-peer-listener.txt"; then echo "multi mock peer is not confirmed loopback-only" >&2; exit 92; fi
"$probe/out/client" > "$logs/db08-multi-peer-client.log" 2>&1
wait "$peer_pid"
peer_pid=""
rg -q '^CENTRIFUGO_MULTI_PEER_OK$' "$logs/db08-multi-peer-client.log"
rg -q '^MULTI_PEER_OK$' "$logs/db08-multi-peer-server.log"
printf 'single_socket_multi_channel=pass per_channel_token_refresh=pass sibling_unsubscribe_isolation=pass channel_cap=pass\n' > "$logs/db08-multi-peer-outcome.txt"
