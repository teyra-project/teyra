#!/usr/bin/env bash
set -euo pipefail

task_dir="$(cd "$(dirname "$0")/.." && pwd)"
compiler="$(command -v "${TEYRA:-teyra}")" || { echo "Set TEYRA to a compiler executable" >&2; exit 2; }
centrifugo="$(command -v "${CENTRIFUGO_BIN:-centrifugo}")" || { echo "Set CENTRIFUGO_BIN to a server executable" >&2; exit 2; }
work_root="$task_dir/.build/test-locks"
mkdir -p "$work_root"
slot="$work_root/native-slot-F.lock"
if ! mkdir "$slot" 2>/dev/null; then
    echo "native slot E is busy" >&2
    exit 90
fi
printf 'task=DB-08-SUBSCRIPTION-TOKEN-REFRESH slot=F pid=%s\n' "$$" > "$slot/owner"

umask 077
tmp="$(mktemp -d "${TMPDIR:-/tmp}/db08-subscription-token.XXXXXX")"
server_pid=""
port=27882
client="$tmp/subscription-token-client"
logs="$task_dir/logs"
secret=""
connection_token=""
initial_token=""
tampered_token=""
expired_token=""
replacement_token=""

cleanup() {
    local code=$?
    if [[ -n "$server_pid" ]]; then
        kill "$server_pid" 2>/dev/null || true
        wait "$server_pid" 2>/dev/null || true
    fi
    lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db-08-subauth-post-cleanup-listener.txt" 2>&1 || true
    rm -rf "$tmp"
    rm -f "$slot/owner"
    rmdir "$slot" 2>/dev/null || true
    printf '%s\n' "$code" > "$logs/db-08-subauth-group.exit"
}
trap cleanup EXIT

mkdir -p "$logs" "$(dirname "$client")"
shasum -a 256 "$task_dir/std/net/centrifugo.te" "$task_dir/tests/fixtures/centrifugo_subscription_token_refresh.te" > "$logs/db-08-subauth-source.sha256"
shasum -a 256 "$compiler" > "$logs/db-08-subauth-compiler.sha256"
shasum -a 256 "$centrifugo" > "$logs/db-08-subauth-server.sha256"
shasum -a 256 "$task_dir/tests/run_centrifugo_subscription_token_refresh.sh" > "$logs/db-08-subauth-runner.sha256"
"$compiler" --version > "$logs/db-08-subauth-compiler.txt" 2>&1

set +e
"$compiler" check "$task_dir/tests/fixtures/centrifugo_subscription_token_refresh.te" > "$logs/db-08-subauth-source-check.log" 2>&1
status=$?
printf '%s\n' "$status" > "$logs/db-08-subauth-source-check.exit"
if [[ $status -ne 0 ]]; then exit "$status"; fi
rm -f "$client"
"$compiler" build "$task_dir/tests/fixtures/centrifugo_subscription_token_refresh.te" -o "$client" > "$logs/db-08-subauth-build.log" 2>&1
status=$?
printf '%s\n' "$status" > "$logs/db-08-subauth-build.exit"
if [[ $status -ne 0 ]]; then exit "$status"; fi
set -e
shasum -a 256 "$client" > "$logs/db-08-subauth-client.sha256"

secret="$(openssl rand -hex 32)"
cat > "$tmp/centrifugo.json" <<JSON
{
  "client": {"token": {"hmac_secret_key": "$secret"}},
  "http_server": {"address": "127.0.0.1", "port": "$port"},
  "channel": {"namespaces": [{"name": "db08"}]}
}
JSON
shasum -a 256 "$tmp/centrifugo.json" > "$logs/db-08-subauth-config-template.sha256"

"$centrifugo" gentoken --config "$tmp/centrifugo.json" --user db08-user --ttl -1 --quiet > "$tmp/connection.jwt"
"$centrifugo" gensubtoken --config "$tmp/centrifugo.json" --user db08-user --channel db08:test --ttl 60 --quiet > "$tmp/initial-subscription.jwt"
"$centrifugo" gensubtoken --config "$tmp/centrifugo.json" --user db08-user --channel db08:test --ttl 600 --quiet > "$tmp/replacement-subscription.jwt"
"$centrifugo" gensubtoken --config "$tmp/centrifugo.json" --user db08-user --channel db08:test --ttl 1 --quiet > "$tmp/expired-subscription.jwt"
python3 - "$tmp/initial-subscription.jwt" "$tmp/tampered-subscription.jwt" <<'PY'
import pathlib, sys
source, destination = map(pathlib.Path, sys.argv[1:])
token = source.read_text().strip()
header, payload, signature = token.split(".")
replacement = "B" if signature[0] != "B" else "C"
destination.write_text(header + "." + payload + "." + replacement + signature[1:])
PY
connection_token="$(cat "$tmp/connection.jwt")"
initial_token="$(cat "$tmp/initial-subscription.jwt")"
tampered_token="$(cat "$tmp/tampered-subscription.jwt")"
expired_token="$(cat "$tmp/expired-subscription.jwt")"
replacement_token="$(cat "$tmp/replacement-subscription.jwt")"
sleep 2

"$centrifugo" --config "$tmp/centrifugo.json" > "$logs/db-08-subauth-server.log" 2>&1 &
server_pid=$!
printf '%s\n' "$server_pid" > "$logs/db-08-subauth-server.pid"
ready=0
for _ in $(seq 1 100); do
    if ! kill -0 "$server_pid" 2>/dev/null; then break; fi
    if curl --silent --output /dev/null --max-time 1 "http://127.0.0.1:$port/health"; then ready=1; break; fi
    sleep 0.1
done
if [[ $ready -ne 1 ]]; then echo "Centrifugo did not become ready" >&2; exit 91; fi
lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db-08-subauth-listener.txt" 2>&1

set +e
TEYRA_CENTRIFUGO_CONNECTION_TOKEN="$connection_token" TEYRA_CENTRIFUGO_SUBSCRIPTION_TOKEN="$initial_token" TEYRA_CENTRIFUGO_TAMPERED_TOKEN="$tampered_token" TEYRA_CENTRIFUGO_EXPIRED_TOKEN="$expired_token" TEYRA_CENTRIFUGO_REPLACEMENT_TOKEN="$replacement_token" "$client" > "$logs/db-08-subauth-client.log" 2>&1
status=$?
printf '%s\n' "$status" > "$logs/db-08-subauth-client.exit"
set -e
if [[ $status -ne 0 ]] || ! rg -q '^CENTRIFUGO_SUBSCRIPTION_REFRESH_OK$' "$logs/db-08-subauth-client.log"; then exit 92; fi

for credential in "$secret" "$connection_token" "$initial_token" "$tampered_token" "$expired_token" "$replacement_token"; do
    if rg -F -q -- "$credential" "$logs"/*.log; then
        echo "credential material was found in a captured log" >&2
        exit 93
    fi
done
printf 'initial token rejected on tamper and expiry; replacement refreshed TTL; captured logs contain no credentials\n' > "$logs/db-08-subauth-outcome.txt"
