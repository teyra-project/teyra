#!/usr/bin/env bash
set -euo pipefail

task_dir="$(cd "$(dirname "$0")/.." && pwd)"
compiler="$(command -v "${TEYRA:-teyra}")" || { echo "Set TEYRA to a compiler executable" >&2; exit 2; }
work_root="$task_dir/.build/test-locks"
mkdir -p "$work_root"
slot_name="${TEYRA_NATIVE_SLOT:-E}"
[[ "$slot_name" =~ ^[A-Z]$ ]] || { echo "Invalid TEYRA_NATIVE_SLOT" >&2; exit 2; }
slot="$work_root/native-slot-$slot_name.lock"
if ! mkdir "$slot" 2>/dev/null; then echo "native slot $slot_name is busy" >&2; exit 90; fi
printf 'task=DB08-PUSH-DELIVERY slot=%s pid=%s\n' "$slot_name" "$$" > "$slot/owner"
umask 077
tmp="$(mktemp -d "${TMPDIR:-/tmp}/db08-push-peer.XXXXXX")"
probe="$tmp/probe"
logs="$task_dir/logs"
mode="${1:-mock}"
peer_pid=""
port=27886
trace="$logs/db08-push-peer.trace"
cleanup() {
  local result=$?
  if [[ -n "$peer_pid" ]]; then kill "$peer_pid" 2>/dev/null || true; wait "$peer_pid" 2>/dev/null || true; fi
  lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-push-peer-post-cleanup-listener.txt" 2>&1 || true
  rm -rf "$tmp" "$probe"
  rm -f "$slot/owner"
  rmdir "$slot" 2>/dev/null || true
  printf '%s\n' "$result" > "$logs/db08-push-peer-group.exit"
  printf 'cleanup_result=%s\n' "$result" >> "$trace"
}
mkdir -p "$logs"
trap cleanup EXIT
if [[ "$mode" != mock ]]; then echo "usage: $0 mock" >&2; exit 2; fi
mkdir -p "$probe/std/net" "$probe/tests" "$probe/out"
cp "$task_dir/std/net/websocket/frame.te" "$probe/std/net/websocket_frame.te"
cp "$task_dir/std/net/websocket/handshake.te" "$probe/std/net/websocket_handshake.te"
cp "$task_dir/std/net/websocket/client.te" "$probe/std/net/websocket_client.te"
cp "$task_dir/std/net/centrifugo.te" "$probe/std/net/centrifugo.te"
sed 's#"std/net/websocket/frame"#"./websocket_frame.te"#g; s#"std/net/websocket/handshake"#"./websocket_handshake.te"#g' "$probe/std/net/websocket_client.te" > "$probe/std/net/websocket_client.te.tmp"
mv "$probe/std/net/websocket_client.te.tmp" "$probe/std/net/websocket_client.te"
sed 's#"std/net/websocket/client"#"./websocket_client.te"#g; s#"std/net/websocket/frame"#"./websocket_frame.te"#g' "$probe/std/net/centrifugo.te" > "$probe/std/net/centrifugo.te.tmp"
mv "$probe/std/net/centrifugo.te.tmp" "$probe/std/net/centrifugo.te"
sed 's#../std/net/centrifugo.te#../std/net/centrifugo.te#g; s#../std/net/websocket_client.te#../std/net/websocket_client.te#g' "$task_dir/tests/fixtures/centrifugo_push_peer.te" > "$probe/tests/centrifugo_push_peer.te"
sed 's#../std/net/centrifugo.te#../std/net/centrifugo.te#g; s#../std/net/websocket_client.te#../std/net/websocket_client.te#g' "$task_dir/tests/fixtures/centrifugo_push_peer_client.te" > "$probe/tests/centrifugo_push_peer_client.te"
shasum -a 256 "$compiler" > "$logs/db08-push-peer.compiler.sha256"
shasum -a 256 "$task_dir/std/net/centrifugo.te" "$task_dir/tests/fixtures/centrifugo_push_peer.te" "$task_dir/tests/fixtures/centrifugo_push_peer_client.te" "$task_dir/tests/run_centrifugo_push_peer.sh" > "$logs/db08-push-peer.source.sha256"
"$compiler" check "$probe/tests/centrifugo_push_peer.te" > "$logs/db08-push-peer-check.log" 2>&1
"$compiler" check "$probe/tests/centrifugo_push_peer_client.te" >> "$logs/db08-push-peer-check.log" 2>&1
"$compiler" build "$probe/tests/centrifugo_push_peer.te" -o "$probe/out/peer" > "$logs/db08-push-peer-build.log" 2>&1
"$compiler" build "$probe/tests/centrifugo_push_peer_client.te" -o "$probe/out/client" >> "$logs/db08-push-peer-build.log" 2>&1
shasum -a 256 "$probe/out/peer" "$probe/out/client" > "$logs/db08-push-peer-binaries.sha256"
"$probe/out/peer" > "$logs/db08-push-peer-server.log" 2>&1 &
peer_pid=$!
printf '%s\n' "$peer_pid" > "$logs/db08-push-peer-server.pid"
ready=0
for _ in $(seq 1 100); do
  if ! kill -0 "$peer_pid" 2>/dev/null; then break; fi
  if rg -q '^READY$' "$logs/db08-push-peer-server.log"; then ready=1; break; fi
  sleep 0.1
done
if [[ "$ready" != 1 ]]; then echo "mock peer did not become ready" >&2; cat "$logs/db08-push-peer-server.log" >&2; exit 91; fi
lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-push-peer-listener.txt" 2>&1
if ! rg -q '127\.0\.0\.1:' "$logs/db08-push-peer-listener.txt"; then echo "mock peer is not confirmed loopback-only" >&2; exit 92; fi
"$probe/out/client" > "$logs/db08-push-peer-client.log" 2>&1
wait "$peer_pid"
peer_pid=""
rg -q '^CENTRIFUGO_PUSH_PEER_OK$' "$logs/db08-push-peer-client.log"
rg -q '^PUSH_PEER_OK$' "$logs/db08-push-peer-server.log"
printf 'deterministic_mock=pass mode=%s\n' "$mode" > "$logs/db08-push-peer-outcome.txt"
