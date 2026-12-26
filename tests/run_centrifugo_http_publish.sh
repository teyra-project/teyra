#!/usr/bin/env bash
set -euo pipefail
task_dir="$(cd "$(dirname "$0")/.." && pwd)"
compiler="$(command -v "${TEYRA:-teyra}")" || { echo "Set TEYRA to a compiler executable" >&2; exit 2; }
centrifugo="$(command -v "${CENTRIFUGO_BIN:-centrifugo}")" || { echo "Set CENTRIFUGO_BIN to a server executable" >&2; exit 2; }
work_root="$task_dir/.build/test-locks"
mkdir -p "$work_root"
slot="$work_root/native-slot-F.lock"
if ! mkdir "$slot" 2>/dev/null; then echo "native slot F is busy" >&2; exit 90; fi
printf 'task=DB08-SERVER-PUBLISH slot=F pid=%s\n' "$$" > "$slot/owner"
umask 077
tmp="$(mktemp -d "${TMPDIR:-/tmp}/db08-http-publish.XXXXXX")"
logs="$task_dir/logs"
mkdir -p "$logs"
port=27896
server_pid=""
api_key=""
trace="$logs/db08-server-publish-runner.trace"
probe="$tmp/probe"
client="$probe/out/centrifugo-http-publish"
cleanup() {
  local task_exit=$?
  printf 'cleanup begin code=%s server_pid_set=%s\n' "$task_exit" "$([[ -n "$server_pid" ]] && echo yes || echo no)" >> "$trace" 2>/dev/null || true
  if [[ -n "$server_pid" ]]; then kill "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi
  lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-server-publish-post-cleanup-listener.txt" 2>&1 || true
  if [[ -n "$api_key" ]] && rg -F -q -- "$api_key" "$logs"/*.log "$logs"/*.txt 2>/dev/null; then
    printf 'credential_scan=LEAK\n' > "$logs/db08-server-publish-secret-scan.txt"
    task_exit=98
  else
    printf 'credential_scan=clean\n' > "$logs/db08-server-publish-secret-scan.txt"
  fi
  rm -rf "$tmp" "$probe"
  rm -f "$slot/owner"
  rmdir "$slot" 2>/dev/null || true
  printf '%s\n' "$task_exit" > "$logs/db08-server-publish-live.exit"
}
trap cleanup EXIT
printf 'stage=slot-claimed tmp=%s\n' "$tmp" > "$trace"
mkdir -p "$probe/out"
shasum -a 256 "$compiler" > "$logs/db08-server-publish-live.compiler.sha256"
shasum -a 256 "$centrifugo" > "$logs/db08-server-publish-live.server.sha256"
shasum -a 256 "$task_dir/std/net/centrifugo/http_api.te" "$task_dir/tests/fixtures/centrifugo_http_publish.te" "$task_dir/tests/net_centrifugo_http_api_test.te" "$task_dir/docs/db-08-server-publish-contract.md" "$task_dir/tests/run_centrifugo_http_publish.sh" > "$logs/db08-server-publish-live.source.sha256"
"$compiler" --version > "$logs/db08-server-publish-live.compiler.txt" 2>&1
"$centrifugo" version > "$logs/db08-server-publish-live.server-version.txt" 2>&1
set +e
"$compiler" check "$task_dir/tests/fixtures/centrifugo_http_publish.te" > "$logs/db08-server-publish-live.source-check.log" 2>&1
test_exit=$?
printf '%s\n' "$test_exit" > "$logs/db08-server-publish-live.source-check.exit"
set -e
if [[ $test_exit -ne 0 ]]; then cat "$logs/db08-server-publish-live.source-check.log"; exit "$test_exit"; fi
rm -f "$client"
set +e
"$compiler" build "$task_dir/tests/fixtures/centrifugo_http_publish.te" -o "$client" > "$logs/db08-server-publish-live.build.log" 2>&1
test_exit=$?
printf '%s\n' "$test_exit" > "$logs/db08-server-publish-live.build.exit"
set -e
if [[ $test_exit -ne 0 ]]; then cat "$logs/db08-server-publish-live.build.log"; exit "$test_exit"; fi
shasum -a 256 "$client" > "$logs/db08-server-publish-live.client.sha256"
api_key="$(openssl rand -hex 32)"
cat > "$tmp/centrifugo.json" <<JSON
{
  "http_api": {"key": "$api_key"},
  "http_server": {"address": "127.0.0.1", "port": "$port"},
  "channel": {"namespaces": [{"name": "db08"}]}
}
JSON
chmod 600 "$tmp/centrifugo.json"
shasum -a 256 "$tmp/centrifugo.json" > "$logs/db08-server-publish-live.config.sha256"
"$centrifugo" --config "$tmp/centrifugo.json" > "$logs/db08-server-publish-live.server.log" 2>&1 &
server_pid=$!
printf '%s\n' "$server_pid" > "$logs/db08-server-publish-live.server.pid"
printf 'stage=server-started pid=%s port=%s\n' "$server_pid" "$port" >> "$trace"
ready=0
for _ in $(seq 1 100); do
  if ! kill -0 "$server_pid" 2>/dev/null; then break; fi
  if curl --silent --output /dev/null --max-time 1 "http://127.0.0.1:$port/health"; then ready=1; break; fi
  sleep 0.1
done
if [[ $ready -ne 1 ]]; then echo "Centrifugo did not become ready" >&2; cat "$logs/db08-server-publish-live.server.log" >&2; exit 91; fi
lsof -nP -iTCP:"$port" -sTCP:LISTEN > "$logs/db08-server-publish-live.listener.txt" 2>&1
if ! rg -q '127\.0\.0\.1:' "$logs/db08-server-publish-live.listener.txt"; then echo "listener is not confirmed loopback-only" >&2; exit 92; fi
printf 'stage=server-ready-loopback\n' >> "$trace"
set +e
unauthorized_status="$(curl --silent --output "$tmp/unauthorized.body" --write-out '%{http_code}' --max-time 3 -H 'Content-Type: application/json' --data '{"channel":"db08:server-publish-proof","data":{"probe":"unauthorized"}}' "http://127.0.0.1:$port/api/publish")"
test_exit=$?
set -e
printf 'curl_exit=%s status=%s\n' "$test_exit" "$unauthorized_status" > "$logs/db08-server-publish-unauthorized.txt"
if [[ $test_exit -ne 0 || "$unauthorized_status" != 401 ]]; then echo "HTTP API without key did not receive expected 401" >&2; exit 93; fi
set +e
TEYRA_CENTRIFUGO_HTTP_ENDPOINT="http://127.0.0.1:$port/api/publish" TEYRA_CENTRIFUGO_HTTP_API_KEY="$api_key" "$client" > "$logs/db08-server-publish-live.client.log" 2>&1
test_exit=$?
printf '%s\n' "$test_exit" > "$logs/db08-server-publish-live.client.exit"
set -e
if [[ $test_exit -ne 0 ]] || ! rg -q '^CENTRIFUGO_HTTP_PUBLISH_OK$' "$logs/db08-server-publish-live.client.log"; then cat "$logs/db08-server-publish-live.client.log" >&2; exit 94; fi
printf 'stage=unauthorized-401-and-authenticated-publish-ok\n' >> "$trace"
