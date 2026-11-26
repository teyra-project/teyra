#!/bin/bash
set -euo pipefail
umask 077
export LC_ALL=C
unset HTTP_PROXY http_proxy HTTPS_PROXY https_proxy ALL_PROXY all_proxy
server=${1:?Teyra server with generated codecs}
grpcurl=${2:?pinned grpcurl executable}
protoc=${3:?pinned protoc executable}
artifacts=${4:?generated artifact directory}
pki=${5:?private fixture certificate directory}
out=${6:?new run directory}
for path in "$server" "$grpcurl" "$protoc" "$artifacts" "$pki" "$out"; do [[ "$path" == /* ]] || exit 64; done
mkdir "$out"
pid=
cleanup(){
    if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
}
trap cleanup EXIT
trap 'exit 143' TERM HUP INT

test "$("$protoc" --version)" = 'libprotoc 36.2'
for revision in baseline reordered; do
    (cd "$artifacts/$revision" && "$protoc" --descriptor_set_out="$out/$revision.protoc.pb" service.proto)
    cmp "$out/$revision.protoc.pb" "$artifacts/$revision/service.descriptor-set.pb"
done
printf '%s\n' 'both code-first descriptor sets match pinned protoc'

run_case(){
    local mode=$1 attempt= port=
    local server_log="$out/$mode-server.log" client_log="$out/$mode-client.log" wire_log="$out/$mode-wire.log"
    local definition=(-import-path "$artifacts/baseline" -proto service.proto)
    if [[ "$mode" == descriptor ]]; then definition=(-protoset "$artifacts/reordered/service.descriptor-set.pb"); fi
    timeout --kill-after=2 11 "$server" "$pki" "$artifacts/baseline/service.proto" > "$server_log" 2>&1 &
    pid=$!
    for attempt in {1..160}; do
        port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$server_log")
        if [[ -n "$port" ]]; then break; fi
        kill -0 "$pid" 2>/dev/null || break
        sleep .02
    done
    if [[ ! "$port" =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then cat "$server_log" >&2; return 1; fi
    if ! GODEBUG=http2debug=2 timeout --kill-after=1 7 "$grpcurl" -v -max-time 5 -authority localhost \
        -cacert "$pki/ca.pem" -cert "$pki/approved.pem" -key "$pki/approved.key" "${definition[@]}" \
        -d '{"message":"checked π","sequence":37}' "127.0.0.1:$port" demo.v1.EchoService/Call > "$client_log" 2> "$wire_log"; then
        tail -n 24 "$client_log" "$wire_log" "$server_log" >&2
        return 1
    fi
    if ! wait "$pid"; then pid=; cat "$server_log" >&2; return 1; fi
    pid=
    grep -Eq '^[[:space:]]*"message": "projected checked π",?$' "$client_log"
    grep -Eq '^[[:space:]]*"sequence": 38,?$' "$client_log"
    grep -Fq 'decoded hpack field header field "grpc-status" = "0"' "$wire_log"
    grep -Fx 'checked Teyra handler executed once and released its route' "$server_log"
    printf '%s\n' "$mode decoded typed projected response"
}

run_case proto
run_case descriptor
