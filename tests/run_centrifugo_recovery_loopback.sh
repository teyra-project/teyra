#!/usr/bin/env bash
set -euo pipefail

task_dir="$(cd "$(dirname "$0")/.." && pwd)"
work_root="$(cd "$task_dir/../.." && pwd)"
slot="$work_root/native-slot-E.lock"
if ! mkdir "$slot" 2>/dev/null; then
    echo "native slot E is busy" >&2
    exit 90
fi
printf 'task=DB-08-RECOVERY-POSITION pid=%s\n' "$$" > "$slot/owner"

tmp="$(mktemp -d "${TMPDIR:-/tmp}/db08-recovery.XXXXXX")"
server_pid=""
port=27882
compiler="$work_root/verify-pipeline-006-attempt-3-continuation/generation-2"
centrifugo="${CENTRIFUGO_BIN:-/tmp/veyra-centrifugo-db07/centrifugo}"
client="$task_dir/.recover-probe/out/recovery-client"
logs="$task_dir/logs"

cleanup() {
    local code=$?
    if [[ -n "$server_pid" ]]; then
        kill "$server_pid" 2>/dev/null || true
        wait "$server_pid" 2>/dev/null || true
    fi
    lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db-08-recovery-post-cleanup-listener.txt" 2>&1 || true
    rm -rf "$tmp"
    rm -f "$slot/owner"
    rmdir "$slot" 2>/dev/null || true
    printf '%s\n' "$code" > "$logs/db-08-recovery-group.exit"
}
trap cleanup EXIT

mkdir -p "$logs" "$(dirname "$client")"
shasum -a 256 "$task_dir/std/net_centrifugo.ve" "$task_dir/tests/fixtures/centrifugo_recovery_position.ve" > "$logs/db-08-recovery-source.sha256"
shasum -a 256 "$compiler" > "$logs/db-08-recovery-compiler.sha256"
shasum -a 256 "$centrifugo" > "$logs/db-08-recovery-server.sha256"
"$compiler" --version > "$logs/db-08-recovery-compiler.txt" 2>&1

set +e
"$compiler" check .recover-probe/tests/recovery.ve > "$logs/db-08-recovery-source-check.log" 2>&1
status=$?
printf '%s\n' "$status" > "$logs/db-08-recovery-source-check.exit"
if [[ $status -ne 0 ]]; then exit "$status"; fi
"$compiler" build .recover-probe/tests/recovery.ve -o "$client" > "$logs/db-08-recovery-build.log" 2>&1
status=$?
printf '%s\n' "$status" > "$logs/db-08-recovery-build.exit"
if [[ $status -ne 0 ]]; then exit "$status"; fi
set -e
shasum -a 256 "$client" > "$logs/db-08-recovery-client.sha256"

cat > "$tmp/centrifugo.json" <<'JSON'
{
  "client": {"insecure": true},
  "http_api": {"insecure": true},
  "channel": {"namespaces": [{"name": "db08", "history_size": 2, "history_ttl": "300s", "force_recovery": true}]}
}
JSON
shasum -a 256 "$tmp/centrifugo.json" > "$logs/db-08-recovery-config-template.sha256"
"$centrifugo" --config "$tmp/centrifugo.json" --http_server.address 127.0.0.1 --http_server.port "$port" > "$logs/db-08-recovery-server.log" 2>&1 &
server_pid=$!
printf '%s\n' "$server_pid" > "$logs/db-08-recovery-server.pid"

ready=0
for _ in $(seq 1 100); do
    if ! kill -0 "$server_pid" 2>/dev/null; then break; fi
    if curl --silent --output /dev/null --max-time 1 "http://127.0.0.1:$port/health"; then ready=1; break; fi
    sleep 0.1
done
if [[ $ready -ne 1 ]]; then
    echo "Centrifugo did not become ready" >&2
    exit 91
fi
lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db-08-recovery-listener.txt" 2>&1

publish() {
    local number="$1"
    curl --fail --silent --show-error --max-time 3 \
        -H 'Content-Type: application/json' \
        --data "{\"channel\":\"db08:test\",\"data\":{\"n\":$number}}" \
        "http://127.0.0.1:$port/api/publish" > "$tmp/publish-$number.json"
    rg -q '"result"' "$tmp/publish-$number.json"
}
publish 0
set +e
VEYRA_RECOVERY_MODE=position "$client" > "$logs/db-08-recovery-position.log" 2>&1
status=$?
printf '%s\n' "$status" > "$logs/db-08-recovery-position.exit"
set -e
if [[ $status -ne 0 ]]; then exit "$status"; fi
position_line="$(rg '^POSITION ' "$logs/db-08-recovery-position.log")"
read -r marker epoch offset <<< "$position_line"
if [[ "$marker" != POSITION || -z "$epoch" || -z "$offset" ]]; then exit 92; fi

publish 1
publish 2
set +e
VEYRA_RECOVERY_MODE=recover VEYRA_RECOVERY_EPOCH="$epoch" VEYRA_RECOVERY_OFFSET="$offset" "$client" > "$logs/db-08-recovery-replay.log" 2>&1
status=$?
printf '%s\n' "$status" > "$logs/db-08-recovery-replay.exit"
set -e
if [[ $status -ne 0 ]] || ! rg -q '^CENTRIFUGO_RECOVERY_REPLAY_OK$' "$logs/db-08-recovery-replay.log"; then exit 93; fi

publish 3
publish 4
publish 5
set +e
VEYRA_RECOVERY_MODE=gap VEYRA_RECOVERY_EPOCH="$epoch" VEYRA_RECOVERY_OFFSET="$offset" "$client" > "$logs/db-08-recovery-gap.log" 2>&1
status=$?
printf '%s\n' "$status" > "$logs/db-08-recovery-gap.exit"
set -e
if [[ $status -ne 0 ]] || ! rg -q '^CENTRIFUGO_RECOVERY_GAP_OK$' "$logs/db-08-recovery-gap.log"; then exit 94; fi

printf 'replay=ok gap=ok epoch=%s initial_offset=%s\n' "$epoch" "$offset" > "$logs/db-08-recovery-outcome.txt"
