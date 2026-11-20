#!/bin/bash
set -euo pipefail
umask 077
server=${1:?fixture executable}
grpcurl=${2:?grpcurl executable}
schemas=${3:?protobuf fixture directory}
out=${4:?new output directory}
alpha="$schemas/official_grpc_v1/source/grpc/reflection/v1alpha"
mkdir "$out"
pid=
cleanup(){
    if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
}
trap cleanup EXIT

run_case(){
    local name=$1 version=$2 port= attempt=
    local server_log="$out/$name-server.log" client_log="$out/$name-client.log"
    timeout --kill-after=2 10 "$server" "$schemas" > "$server_log" 2>&1 &
    pid=$!
    for attempt in {1..160}; do
        port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$server_log")
        if [[ -n "$port" ]]; then break; fi
        kill -0 "$pid" 2>/dev/null || break
        sleep .025
    done
    if [[ ! "$port" =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then cat "$server_log" >&2; return 1; fi
    local endpoint="127.0.0.1:$port"
    local flags=(-plaintext -max-time 5) target=grpc.reflection.v1alpha.ServerReflection/ServerReflectionInfo
    case "$name" in
        list) flags+=("$endpoint" list);;
        describe) flags+=("$endpoint" describe demo.v1.Greeter);;
        alpha-list) flags+=(-import-path "$alpha" -proto reflection.proto -d '{"listServices":""}' "$endpoint" "$target");;
        alpha-symbol) flags+=(-import-path "$alpha" -proto reflection.proto -d '{"fileContainingSymbol":"demo.v1.Greeter"}' "$endpoint" "$target");;
    esac
    if ! timeout --kill-after=1 7 "$grpcurl" "${flags[@]}" > "$client_log" 2>&1; then
        cat "$server_log" "$client_log" >&2
        return 1
    fi
    if ! wait "$pid"; then
        pid=
        cat "$server_log" "$client_log" >&2
        return 1
    fi
    pid=
    grep -Fxq "reflection path /grpc.reflection.$version.ServerReflection/ServerReflectionInfo" "$server_log"
    grep -Fxq 'reflection complete' "$server_log"
    case "$name" in
        list) test "$(cat "$client_log")" = demo.v1.Greeter;;
        describe) grep -Eq 'rpc SayHello.*HelloRequest.*HelloReply' "$client_log";;
        alpha-list) grep -Fq '"name": "demo.v1.Greeter"' "$client_log";;
        alpha-symbol) grep -Fq '"fileDescriptorProto": [' "$client_log";;
    esac
    printf '%s\n' "$name $version"
}

run_case list v1
run_case describe v1
run_case alpha-list v1alpha
run_case alpha-symbol v1alpha
