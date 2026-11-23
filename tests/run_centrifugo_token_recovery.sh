#!/usr/bin/env bash
set -euo pipefail

task_dir="$(cd "$(dirname "$0")/.." && pwd)"
work_root="$(cd "$task_dir/../.." && pwd)"
slot="$work_root/native-slot-F.lock"
if ! mkdir "$slot" 2>/dev/null; then echo "native slot F is busy" >&2; exit 90; fi
printf 'task=DB08-TOKEN-RECOVERY slot=F pid=%s\n' "$$" > "$slot/owner"
umask 077
tmp="$(mktemp -d "${TMPDIR:-/tmp}/db08-token-recovery.XXXXXX")"
server_pid=""
port=27883
compiler="$work_root/verify-pipeline-006-attempt-3-continuation/generation-2"
centrifugo="${CENTRIFUGO_BIN:-/tmp/veyra-centrifugo-db07/centrifugo}"
probe="$task_dir/.tokenrecover-probe"
client="$probe/out/token-recovery"
logs="$task_dir/logs"
trace="$logs/db-08-token-recovery-runner-trace.log"

cleanup() {
  local code=$?
  printf 'cleanup code=%s server_pid_set=%s\n' "$code" "$([[ -n "$server_pid" ]] && echo yes || echo no)" >> "$trace" 2>/dev/null || true
  if [[ -n "$server_pid" ]]; then kill "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi
  lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db-08-token-recovery-post-cleanup-listener.txt" 2>&1 || true
  rm -rf "$tmp"
  rm -f "$slot/owner"
  rmdir "$slot" 2>/dev/null || true
  printf '%s\n' "$code" > "$logs/db-08-token-recovery-group.exit"
}
trap cleanup EXIT
printf 'stage=lock-acquired tmp=%s\n' "$tmp" > "$trace"
printf 'stage=before-overlay-mkdir\n' >> "$trace"
mkdir -p "$logs" "$probe/std/net" "$probe/tests" "$probe/out"
printf 'stage=overlay-mkdir-complete\n' >> "$trace"
printf 'stage=before-overlay-copy\n' >> "$trace"
cp "$task_dir/std/net_websocket_frame.ve" "$probe/std/net/websocket_frame.ve"
cp "$task_dir/std/net_websocket_handshake.ve" "$probe/std/net/websocket_handshake.ve"
cp "$task_dir/std/net_websocket_client.ve" "$probe/std/net/websocket_client.ve"
cp "$task_dir/std/net_centrifugo.ve" "$probe/std/net/centrifugo.ve"
printf 'stage=before-overlay-rewrite\n' >> "$trace"
sed 's#"std/net/websocket/frame"#"./websocket_frame.ve"#g; s#"std/net/websocket/handshake"#"./websocket_handshake.ve"#g' "$probe/std/net/websocket_client.ve" > "$probe/std/net/websocket_client.ve.tmp"
mv "$probe/std/net/websocket_client.ve.tmp" "$probe/std/net/websocket_client.ve"
sed 's#"std/net/websocket/client"#"./websocket_client.ve"#g; s#"std/net/websocket/frame"#"./websocket_frame.ve"#g' "$probe/std/net/centrifugo.ve" > "$probe/std/net/centrifugo.ve.tmp"
mv "$probe/std/net/centrifugo.ve.tmp" "$probe/std/net/centrifugo.ve"
sed 's#../../std/net_centrifugo.ve#../std/net/centrifugo.ve#g; s#../../std/net_websocket_client.ve#../std/net/websocket_client.ve#g' "$task_dir/tests/fixtures/centrifugo_token_recovery.ve" > "$probe/tests/token_recovery.ve"

printf 'stage=overlay-ready\n' >> "$trace"
shasum -a 256 "$task_dir/std/net_centrifugo.ve" "$task_dir/tests/fixtures/centrifugo_token_recovery.ve" > "$logs/db-08-token-recovery-source.sha256"
shasum -a 256 "$compiler" > "$logs/db-08-token-recovery-compiler.sha256"
shasum -a 256 "$centrifugo" > "$logs/db-08-token-recovery-server.sha256"
shasum -a 256 "$task_dir/tests/run_centrifugo_token_recovery.sh" > "$logs/db-08-token-recovery-runner.sha256"
printf 'stage=before-compiler-version\n' >> "$trace"
"$compiler" --version > "$logs/db-08-token-recovery-compiler.txt" 2>&1
set +e
printf 'stage=before-source-check\n' >> "$trace"
"$compiler" check "$probe/tests/token_recovery.ve" > "$logs/db-08-token-recovery-source-check.log" 2>&1
status=$?; printf '%s\n' "$status" > "$logs/db-08-token-recovery-source-check.exit"
if [[ $status -ne 0 ]]; then exit "$status"; fi
printf 'stage=source-check-passed\n' >> "$trace"
rm -f "$client"
"$compiler" build "$probe/tests/token_recovery.ve" -o "$client" > "$logs/db-08-token-recovery-build.log" 2>&1
status=$?; printf '%s\n' "$status" > "$logs/db-08-token-recovery-build.exit"
if [[ $status -ne 0 ]]; then exit "$status"; fi
set -e
printf 'stage=build-passed\n' >> "$trace"
shasum -a 256 "$client" > "$logs/db-08-token-recovery-client.sha256"
printf 'stage=before-private-config\n' >> "$trace"
secret="$(openssl rand -hex 32)"
cat > "$tmp/centrifugo.json" <<JSON
{
  "client": {"token": {"hmac_secret_key": "$secret"}},
  "http_api": {"insecure": true},
  "http_server": {"address": "127.0.0.1", "port": "$port"},
  "channel": {"namespaces": [{"name": "db08", "history_size": 2, "history_ttl": "300s", "force_recovery": true}]}
}
JSON
shasum -a 256 "$tmp/centrifugo.json" > "$logs/db-08-token-recovery-config-template.sha256"
"$centrifugo" gentoken --config "$tmp/centrifugo.json" --user db08-user --ttl -1 --quiet > "$tmp/connection.jwt"
"$centrifugo" gensubtoken --config "$tmp/centrifugo.json" --user db08-user --channel db08:test --ttl 300 --quiet > "$tmp/subscription.jwt"
connection_token="$(cat "$tmp/connection.jwt")"
subscription_token="$(cat "$tmp/subscription.jwt")"
printf 'stage=before-server-start\n' >> "$trace"
"$centrifugo" --config "$tmp/centrifugo.json" > "$logs/db-08-token-recovery-server.log" 2>&1 &
server_pid=$!
printf '%s\n' "$server_pid" > "$logs/db-08-token-recovery-server.pid"
ready=0
for _ in $(seq 1 100); do
  if ! kill -0 "$server_pid" 2>/dev/null; then break; fi
  if curl --silent --output /dev/null --max-time 1 "http://127.0.0.1:$port/health"; then ready=1; break; fi
  sleep 0.1
done
if [[ $ready -ne 1 ]]; then echo "Centrifugo did not become ready" >&2; exit 91; fi
printf 'stage=server-ready\n' >> "$trace"
lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db-08-token-recovery-listener.txt" 2>&1

run_client() {
  local mode="$1" log="$2"; shift 2
  set +e
  VEYRA_CENTRIFUGO_CONNECTION_TOKEN="$connection_token" VEYRA_CENTRIFUGO_SUBSCRIPTION_TOKEN="$subscription_token" VEYRA_TOKEN_RECOVERY_MODE="$mode" "$@" "$client" > "$logs/$log" 2>&1
  local result=$?
  set -e
  printf '%s\n' "$result" > "$logs/$log.exit"
  return "$result"
}
set +e
VEYRA_CENTRIFUGO_CONNECTION_TOKEN="$connection_token" VEYRA_CENTRIFUGO_SUBSCRIPTION_TOKEN="$subscription_token" VEYRA_TOKEN_RECOVERY_MODE=start "$client" > "$logs/db-08-token-recovery-start.log" 2>&1
status=$?
printf '%s\n' "$status" > "$logs/db-08-token-recovery-start.exit"
set -e
if [[ $status -ne 0 ]]; then exit 92; fi
position_line="$(rg '^POSITION ' "$logs/db-08-token-recovery-start.log")"
read -r marker epoch offset <<< "$position_line"
if [[ "$marker" != POSITION || -z "$epoch" || "$offset" != 0 ]]; then exit 93; fi

publish() {
  local n="$1"
  curl --fail --silent --show-error --max-time 3 -H 'Content-Type: application/json' --data "{\"channel\":\"db08:test\",\"data\":{\"n\":$n}}" "http://127.0.0.1:$port/api/publish" > "$tmp/publish-$n.json"
  rg -q '"result"' "$tmp/publish-$n.json"
}
publish 1
publish 2
set +e
VEYRA_CENTRIFUGO_CONNECTION_TOKEN="$connection_token" VEYRA_CENTRIFUGO_SUBSCRIPTION_TOKEN="$subscription_token" VEYRA_TOKEN_RECOVERY_MODE=recover VEYRA_TOKEN_RECOVERY_EPOCH="$epoch" "$client" > "$logs/db-08-token-recovery-replay.log" 2>&1
status=$?
printf '%s\n' "$status" > "$logs/db-08-token-recovery-replay.exit"
set -e
if [[ $status -ne 0 ]] || ! rg -q '^CENTRIFUGO_TOKEN_RECOVERY_OK$' "$logs/db-08-token-recovery-replay.log"; then exit 94; fi
publish 3
publish 4
publish 5
set +e
VEYRA_CENTRIFUGO_CONNECTION_TOKEN="$connection_token" VEYRA_CENTRIFUGO_SUBSCRIPTION_TOKEN="$subscription_token" VEYRA_TOKEN_RECOVERY_MODE=gap VEYRA_TOKEN_RECOVERY_EPOCH="$epoch" "$client" > "$logs/db-08-token-recovery-gap.log" 2>&1
status=$?
printf '%s\n' "$status" > "$logs/db-08-token-recovery-gap.exit"
set -e
if [[ $status -ne 0 ]] || ! rg -q '^CENTRIFUGO_TOKEN_RECOVERY_GAP_OK$' "$logs/db-08-token-recovery-gap.log"; then exit 95; fi
for credential in "$secret" "$connection_token" "$subscription_token"; do
  if rg -F -q -- "$credential" "$logs"/*.log; then echo "credential material was found in a captured log" >&2; exit 96; fi
done
printf 'stage=peer-cases-passed\n' >> "$trace"
printf 'token_auth=ok replay=ok gap=ok; logs contain no credentials\n' > "$logs/db-08-token-recovery-outcome.txt"
