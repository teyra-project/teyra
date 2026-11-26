#!/bin/bash
set -euo pipefail
umask 077
unset HTTP_PROXY http_proxy HTTPS_PROXY https_proxy ALL_PROXY all_proxy
server=${1:?compiled Teyra server}
mtls=${2:?stock grpc-go mTLS client}
tls=${3:?stock grpc-go TLS client}
pki=${4:?synthetic PKI directory}
out=${5:?new native run directory}
for value in "$server" "$mtls" "$tls" "$pki" "$out"; do [[ "$value" == /* ]] || exit 64; done
mkdir "$out"
pid=
cleanup(){
    if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
    find "$out" -type f -name client_key.pem -exec rm -f -- {} +
}
trap cleanup EXIT
trap 'exit 143' TERM HUP INT
export TEYRA_TEST_PEER="$server"

run_case(){
    local mode=$1 code=$2 label=$3 provider_count=$4
    local identity=$pki/approved client=$mtls
    if [[ "$mode" == wrong-peer ]]; then identity=$pki/other; fi
    if [[ "$mode" == anonymous ]]; then client=$tls; fi
    local run="$out/$mode"
    local peer_root="$run/client"
    local keys="$peer_root/google.golang.org/grpc/examples/data/x509"
    mkdir -p "$keys"
    cp "$pki/ca.pem" "$keys/ca_cert.pem"
    if [[ "$mode" != anonymous ]]; then
        cp "$identity.pem" "$keys/client_cert.pem"
        cp "$identity.key" "$keys/client_key.pem"
    fi
    timeout --kill-after=2 11 "$server" "$pki" "$mode" > "$run/server.log" 2>&1 &
    pid=$!
    local port= attempt= status=0
    for attempt in {1..160}; do
        port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$run/server.log")
        if [[ -n "$port" ]]; then break; fi
        kill -0 "$pid" 2>/dev/null || break
        sleep .025
    done
    if [[ ! "$port" =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then cat "$run/server.log" >&2; return 1; fi
    (cd "$peer_root" && GODEBUG=http2debug=2 timeout --kill-after=1 7 "$client" -addr "127.0.0.1:$port") \
        > "$run/client.log" 2>&1 || status=$?
    if ! wait "$pid"; then pid=; cat "$run/server.log" "$run/client.log" >&2; return 1; fi
    pid=
    if [[ "$mode" == echo ]]; then
        test "$status" -eq 0
        grep -Fx 'UnaryEcho:  registered hello world' "$run/client.log"
    else
        (( status > 0 && status < 124 ))
        grep -Fq "code = $label" "$run/client.log"
    fi
    if [[ "$mode" != anonymous ]]; then
        grep -Fq "header field \"grpc-status\" = \"$code\"" "$run/client.log"
    else
        grep -Fx 'anonymous TLS transport rejected the peer before HTTP/2 admission' "$run/server.log"
        if grep -Fq 'header field "grpc-status"' "$run/client.log"; then return 1; fi
    fi
    grep -Fx "case $mode provider $provider_count leases 0" "$run/server.log"
    printf '%s\n' "$mode stock grpc-go case passed"
}

run_case echo 0 '' 1
run_case wrong-peer 7 PermissionDenied 0
run_case wrong-route 12 Unimplemented 0
run_case field-limit 3 InvalidArgument 0
run_case provider-error 9 FailedPrecondition 1
run_case anonymous '' Unavailable 0
cleanup
trap - EXIT TERM HUP INT
test -z "$(find "$out" -type f -name client_key.pem -print)"
