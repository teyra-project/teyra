#!/bin/bash
set -euo pipefail
umask 077
server=${1:?fixture server}
grpcurl=${2:?grpcurl executable}
schemas=${3:?official schema directory}
pki=${4:?fixture credentials}
out=${5:?new proof directory}
mkdir "$out" "$out/gates"
server_pid=
watch_pid=
cleanup(){
    for pid in "$watch_pid" "$server_pid"; do
        if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
    done
}
trap cleanup EXIT

start_server(){
    local mode=$1 attempt= port=
    timeout --kill-after=2 11 "$server" "$schemas" "$pki" "$mode" "$out/gates" > "$out/$mode-server.log" 2>&1 &
    server_pid=$!
    for attempt in {1..200}; do
        port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$out/$mode-server.log")
        if [[ -n "$port" ]]; then break; fi
        kill -0 "$server_pid" 2>/dev/null || break
        sleep .02
    done
    if [[ ! "$port" =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then
        cat "$out/$mode-server.log" >&2
        return 1
    fi
    endpoint="127.0.0.1:$port"
}

await_status(){
    local status=$1 attempt=
    for attempt in {1..200}; do
        if grep -Fq "\"status\": \"$status\"" "$out/watch.json"; then return 0; fi
        kill -0 "$watch_pid" 2>/dev/null || break
        sleep .02
    done
    cat "$out/watch.json" "$out/watch-client.log" "$out/watch-server.log" >&2
    return 1
}

finish_server(){
    local log=$1 rc=0
    wait "$server_pid" || rc=$?
    server_pid=
    if (( rc != 0 )); then cat "$log" >&2; return "$rc"; fi
}

common=(-authority localhost -cacert "$pki/ca.pem" -import-path "$schemas" -proto grpc/health/v1/health.proto
        -d '{"service":"demo.Watched"}')
approved=(-cert "$pki/approved.pem" -key "$pki/approved.key")
start_server watch
GODEBUG=http2debug=2 timeout --kill-after=1 7 "$grpcurl" -max-time 4 "${common[@]}" "${approved[@]}" \
    "$endpoint" grpc.health.v1.Health/Watch > "$out/watch.json" 2> "$out/watch-client.log" &
watch_pid=$!
await_status SERVICE_UNKNOWN
: > "$out/gates/serving"
await_status SERVING
: > "$out/gates/not-serving"
await_status NOT_SERVING
timeout --kill-after=1 3 "$grpcurl" -max-time 2 "${common[@]}" "${approved[@]}" \
    "$endpoint" grpc.health.v1.Health/Check > "$out/check.json" 2> "$out/check-client.log"
grep -Fq '"status": "NOT_SERVING"' "$out/check.json"

watch_rc=0
wait "$watch_pid" || watch_rc=$?
watch_pid=
finish_server "$out/watch-server.log"
(( watch_rc != 0 && watch_rc < 124 ))
grep -Eq 'DeadlineExceeded|context deadline exceeded' "$out/watch-client.log"
grep -Eq 'wrote RST_STREAM .*ErrCode=CANCEL|decoded hpack field header field "grpc-status" = "4"' "$out/watch-client.log"
test "$(awk -F'"' '/"status":/ {print $4}' "$out/watch.json")" = "$(printf '%s\n' SERVICE_UNKNOWN SERVING NOT_SERVING)"
grep -Ex 'Watch terminal=(reset|deadline|peer-close) released its lease and restored 64 subscriptions after a concurrent Check' "$out/watch-server.log"
printf '%s\n' 'Watch streamed three distinct statuses and concurrent Check agreed'

start_server watch-denied
denied_rc=0
timeout --kill-after=1 4 "$grpcurl" -max-time 3 "${common[@]}" -cert "$pki/other.pem" -key "$pki/other.key" \
    "$endpoint" grpc.health.v1.Health/Watch > "$out/watch-denied.json" 2> "$out/watch-denied-client.log" || denied_rc=$?
finish_server "$out/watch-denied-server.log"
(( denied_rc != 0 && denied_rc < 124 ))
grep -Fq 'PermissionDenied' "$out/watch-denied-client.log"
test ! -s "$out/watch-denied.json"
grep -Fxq 'Watch route denied before subscription' "$out/watch-denied-server.log"
printf '%s\n' 'CA-trusted unapproved certificate was denied before subscription'
