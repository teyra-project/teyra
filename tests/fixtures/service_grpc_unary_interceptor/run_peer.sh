#!/bin/bash
set -euo pipefail
umask 077
unset HTTP_PROXY http_proxy HTTPS_PROXY https_proxy ALL_PROXY all_proxy
server=${1:?Veyra unary interceptor fixture}
grpcurl=${2:?pinned grpcurl}
schema=${3:?existing metadata schema}
pki=${4:?synthetic client and server certificates}
out=${5:?new run directory}
for value in "$server" "$grpcurl" "$schema" "$pki" "$out"; do [[ "$value" == /* ]] || exit 64; done
mkdir "$out"
export VEYRA_TEST_PEER="$server"
pid=
cleanup(){
    if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
}
trap cleanup EXIT
trap 'exit 143' TERM HUP INT

run_case(){
    local mode=$1 decision=$2 expected_status=$3 checks=$4 providers=$5 identity=${6:-approved}
    local run="$out/$mode" port= attempt= result=0
    mkdir "$run"
    timeout --kill-after=2 11 "$server" "$pki" "$schema" "$mode" > "$run/server.log" 2>&1 &
    pid=$!
    for attempt in {1..180}; do
        port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$run/server.log")
        if [[ -n "$port" ]]; then break; fi
        kill -0 "$pid" 2>/dev/null || break
        sleep .025
    done
    if [[ ! "$port" =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then cat "$run/server.log" >&2; return 1; fi
    GODEBUG=http2debug=2 timeout --kill-after=1 7 "$grpcurl" -v -max-time 5 -authority localhost \
        -import-path "$(dirname "$schema")" -proto "$(basename "$schema")" \
        -cacert "$pki/ca.pem" -cert "$pki/$identity.pem" -key "$pki/$identity.key" \
        -H 'x-proof-id: first' -H 'x-proof-id: second' -H "x-proof-decision: $decision" \
        -d '{"value":"cGluZw=="}' "127.0.0.1:$port" proof.Metadata/Echo > "$run/client.log" 2>&1 || result=$?
    if ! wait "$pid"; then pid=; cat "$run/server.log" "$run/client.log" >&2; return 1; fi
    pid=
    grep -Fx "case $mode interceptor $checks provider $providers leases 0" "$run/server.log"
    if [[ "$expected_status" == OK ]]; then
        test "$result" -eq 0
        grep -Eq '^[[:space:]]*"value": "cGluZw=="$' "$run/client.log"
        grep -Eq '^[[:space:]]*x-proof-header: admitted$' "$run/client.log"
        grep -Eq '^[[:space:]]*x-proof-trailer: finished$' "$run/client.log"
        grep -Fxq 'Sent 1 request and received 1 response' "$run/client.log"
    else
        (( result > 0 && result < 124 ))
        grep -Eq "^[[:space:]]*Code: $expected_status$" "$run/client.log"
        grep -Fxq 'Sent 1 request and received 0 responses' "$run/client.log"
        if grep -Eq '^[[:space:]]*x-proof-(header|trailer):' "$run/client.log"; then return 1; fi
    fi
    printf '%s\n' "$mode grpcurl case passed"
}

run_case allow allow OK 1 1
run_case decline decline FailedPrecondition 1 0
run_case invalid invalid Internal 1 0
run_case wrong-peer allow PermissionDenied 0 0 other
run_case legacy allow OK 0 1
cleanup
trap - EXIT TERM HUP INT
