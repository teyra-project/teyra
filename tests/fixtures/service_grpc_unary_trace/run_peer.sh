#!/bin/bash
set -euo pipefail
umask 077
unset HTTP_PROXY http_proxy HTTPS_PROXY https_proxy ALL_PROXY all_proxy
server=${1:?Teyra unary trace fixture}
grpcurl=${2:?pinned grpcurl}
schema=${3:?existing metadata schema}
pki=${4:?synthetic client and server certificates}
out=${5:?new run directory}
for value in "$server" "$grpcurl" "$schema" "$pki" "$out"; do [[ "$value" == /* ]] || exit 64; done
mkdir "$out"
export TEYRA_TEST_PEER="$server"
trace_id=4bf92f3577b34da6a3ce929d0e0e4736
parent_id=00f067aa0ba902b7
trace_parent="00-$trace_id-$parent_id-01"
pid=
cleanup(){
    if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
}
trap cleanup EXIT
trap 'exit 143' TERM HUP INT

run_case(){
    local mode=$1 context=$2 status=$3 code=$4 identity=approved expected_calls=1
    local run="$out/$mode" port= attempt= result=0
    if [[ "$mode" == wrong-peer ]]; then identity=other; expected_calls=0; fi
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
    local options=(-v -max-time 5 -authority localhost -import-path "$(dirname "$schema")" -proto "$(basename "$schema")"
        -cacert "$pki/ca.pem" -cert "$pki/$identity.pem" -key "$pki/$identity.key")
    case "$mode" in
        valid|ambient|handler-error|wrong-peer) options+=(-H "traceparent: $trace_parent");;
        missing) ;;
        zero-trace) options+=(-H "traceparent: 00-00000000000000000000000000000000-$parent_id-01");;
        zero-parent) options+=(-H "traceparent: 00-$trace_id-0000000000000000-01");;
        malformed) options+=(-H "traceparent: 00-4BF92F3577B34DA6A3CE929D0E0E4736-$parent_id-01");;
        bad-flags) options+=(-H "traceparent: 00-$trace_id-$parent_id-0g");;
        unsupported) options+=(-H "traceparent: 01-$trace_id-$parent_id-01");;
        duplicate) options+=(-H "traceparent: $trace_parent" -H "traceparent: 00-$trace_id-$parent_id-00");;
        *) return 64;;
    esac
    GODEBUG=http2debug=2 timeout --kill-after=1 7 "$grpcurl" "${options[@]}" -d '{"value":"cGluZw=="}' \
        "127.0.0.1:$port" proof.Metadata/Echo > "$run/client.log" 2>&1 || result=$?
    if ! wait "$pid"; then pid=; cat "$run/server.log" "$run/client.log" >&2; return 1; fi
    pid=
    grep -Fx "case $mode provider $expected_calls leases 0 ambient restored" "$run/server.log"
    grep -Fq "header field \"grpc-status\" = \"$code\"" "$run/client.log"
    if [[ "$status" == OK ]]; then
        test "$result" -eq 0
        grep -Eq '^[[:space:]]*"value": "cGluZw=="$' "$run/client.log"
        grep -Fxq 'Sent 1 request and received 1 response' "$run/client.log"
    else
        (( result > 0 && result < 124 ))
        grep -Eq "^[[:space:]]*Code: $status$" "$run/client.log"
        grep -Fxq 'Sent 1 request and received 0 responses' "$run/client.log"
    fi
    case "$context" in
        remote)
            grep -Fxq "x-proof-trace-id: $trace_id" "$run/client.log"
            grep -Fxq "x-proof-parent-id: $parent_id" "$run/client.log"
            grep -Fxq 'x-proof-trace-flags: 1' "$run/client.log"
            ;;
        absent|ambient) grep -Fxq "x-proof-trace: $context" "$run/client.log";;
        denied) if grep -Eq '^[[:space:]]*x-proof-(trace|parent|trailer)' "$run/client.log"; then return 1; fi;;
    esac
    if [[ "$context" != denied ]]; then grep -Fxq 'x-proof-trailer: finished' "$run/client.log"; fi
    printf '%s\n' "$mode grpcurl trace case passed"
}

run_case valid remote OK 0
run_case ambient ambient OK 0
run_case missing absent OK 0
run_case zero-trace absent OK 0
run_case zero-parent absent OK 0
run_case malformed absent OK 0
run_case bad-flags absent OK 0
run_case unsupported absent OK 0
run_case duplicate absent OK 0
run_case handler-error remote Aborted 10
run_case wrong-peer denied PermissionDenied 7
cleanup
trap - EXIT TERM HUP INT
