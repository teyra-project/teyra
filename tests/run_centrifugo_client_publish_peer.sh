#!/usr/bin/env bash
set -euo pipefail

task_dir="$(cd "$(dirname "$0")/.." && pwd)"
compiler="$(command -v "${TEYRA:-teyra}")" || { echo "Set TEYRA to a compiler executable" >&2; exit 2; }
work_root="$task_dir/.build/test-locks"
mkdir -p "$work_root"
slot_name="${TEYRA_NATIVE_SLOT:-C}"
[[ "$slot_name" =~ ^[A-Z]$ ]] || { echo "Invalid TEYRA_NATIVE_SLOT" >&2; exit 2; }
slot="$work_root/native-slot-$slot_name.lock"
if ! mkdir "$slot" 2>/dev/null; then echo "native slot $slot_name is busy" >&2; exit 90; fi
printf 'task=DB08-CLIENT-PUBLISH-MOCK slot=%s pid=%s\n' "$slot_name" "$$" > "$slot/owner"
umask 077
tmp="$(mktemp -d "${TMPDIR:-/tmp}/db08-client-publish-peer.XXXXXX")"
probe="$tmp/probe"
logs="$task_dir/logs"
port=27890
peer_pid=""
mkdir -p "$logs"
cleanup() {
  local result=$?
  if [[ -n "$peer_pid" ]]; then kill "$peer_pid" 2>/dev/null || true; wait "$peer_pid" 2>/dev/null || true; fi
  lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-client-publish-peer-post-cleanup-listener.txt" 2>&1 || true
  rm -rf "$tmp" "$probe"
  rm -f "$slot/owner"; rmdir "$slot" 2>/dev/null || true
  printf 'cleanup_result=%s\n' "$result" > "$logs/db08-client-publish-peer.trace"
  printf '%s\n' "$result" > "$logs/db08-client-publish-peer-group.exit"
}
trap cleanup EXIT
mkdir -p "$probe/std/net" "$probe/tests" "$probe/out"
cp "$task_dir/std/net/websocket/frame.te" "$probe/std/net/websocket_frame.te"
cp "$task_dir/std/net/websocket/handshake.te" "$probe/std/net/websocket_handshake.te"
cp "$task_dir/std/net/websocket/client.te" "$probe/std/net/websocket_client.te"
cp "$task_dir/std/net/centrifugo.te" "$probe/std/net/centrifugo.te"
sed 's#"std/net/websocket/frame"#"./websocket_frame.te"#g; s#"std/net/websocket/handshake"#"./websocket_handshake.te"#g' "$probe/std/net/websocket_client.te" > "$probe/std/net/websocket_client.te.tmp"
mv "$probe/std/net/websocket_client.te.tmp" "$probe/std/net/websocket_client.te"
sed 's#"std/net/websocket/client"#"./websocket_client.te"#g; s#"std/net/websocket/frame"#"./websocket_frame.te"#g' "$probe/std/net/centrifugo.te" > "$probe/std/net/centrifugo.te.tmp"
mv "$probe/std/net/centrifugo.te.tmp" "$probe/std/net/centrifugo.te"
cp "$task_dir/tests/fixtures/centrifugo_client_publish_peer.te" "$task_dir/tests/fixtures/centrifugo_client_publish_peer_client.te" "$probe/tests/"
shasum -a 256 "$compiler" > "$logs/db08-client-publish-peer.compiler.sha256"
shasum -a 256 "$task_dir/std/net/centrifugo.te" "$task_dir/tests/fixtures/centrifugo_client_publish_peer.te" "$task_dir/tests/fixtures/centrifugo_client_publish_peer_client.te" "$task_dir/tests/run_centrifugo_client_publish_peer.sh" "$task_dir/docs/db08-client-publish-contract.md" > "$logs/db08-client-publish-peer.source.sha256"
"$compiler" check "$probe/tests/centrifugo_client_publish_peer.te" > "$logs/db08-client-publish-peer-check.log" 2>&1
"$compiler" check "$probe/tests/centrifugo_client_publish_peer_client.te" >> "$logs/db08-client-publish-peer-check.log" 2>&1
"$compiler" build "$probe/tests/centrifugo_client_publish_peer.te" -o "$probe/out/peer" > "$logs/db08-client-publish-peer-build.log" 2>&1
"$compiler" build "$probe/tests/centrifugo_client_publish_peer_client.te" -o "$probe/out/client" >> "$logs/db08-client-publish-peer-build.log" 2>&1
shasum -a 256 "$probe/out/peer" "$probe/out/client" > "$logs/db08-client-publish-peer-binaries.sha256"
"$probe/out/peer" > "$logs/db08-client-publish-peer.server.log" 2>&1 & peer_pid=$!
printf '%s\n' "$peer_pid" > "$logs/db08-client-publish-peer.server.pid"
ready=0
for _ in $(seq 1 100); do
  if ! kill -0 "$peer_pid" 2>/dev/null; then break; fi
  if rg -q '^READY$' "$logs/db08-client-publish-peer.server.log"; then ready=1; break; fi
  sleep 0.1
done
if [[ "$ready" != 1 ]]; then echo "client publish peer did not become ready" >&2; cat "$logs/db08-client-publish-peer.server.log" >&2; exit 91; fi
lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-client-publish-peer-listener.txt" 2>&1
if ! rg -q '127\.0\.0\.1:' "$logs/db08-client-publish-peer-listener.txt"; then echo "peer is not confirmed loopback-only" >&2; exit 92; fi
"$probe/out/client" > "$logs/db08-client-publish-peer.client.log" 2>&1
wait "$peer_pid"; peer_pid=""
rg -q '^DB08_CLIENT_PUBLISH_PEER_OK$' "$logs/db08-client-publish-peer.client.log"
rg -q '^CLIENT_PUBLISH_PEER_OK$' "$logs/db08-client-publish-peer.server.log"
printf 'deterministic_mock=pass local_invalid_not_submitted=pass server_rejection=pass push_interleave=pass publish_ack=pass\n' > "$logs/db08-client-publish-peer.outcome.txt"
