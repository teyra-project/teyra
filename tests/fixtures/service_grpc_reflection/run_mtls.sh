#!/bin/bash
set -euo pipefail
umask 077
server=${1:?fixture server}
grpcurl=${2:?grpcurl executable}
schemas=${3:?official schema directory}
pki=${4:?fixture credentials}
out=${5:?new proof directory}
mkdir "$out"
pid=
cleanup(){
    if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
}
trap cleanup EXIT

run_case(){
    local name=$1 mode=normal identity=approved denied= released='v1=1 alpha=0 check=0 list=0'
    local rc=0 port= attempt=
    case "$name" in
        check) released='v1=1 alpha=0 check=1 list=0';;
        missing) released='v1=1 alpha=0 check=1 list=0'; denied=NotFound;;
        health-list) released='v1=1 alpha=0 check=0 list=1';;
        legacy-describe) mode=legacy; released='v1=1 alpha=1 check=0 list=0';;
        wrong-client) identity=other; released='v1=0 alpha=0 check=0 list=0'; denied=PermissionDenied;;
    esac
    local server_log="$out/$name-server.log" client_log="$out/$name-client.log"
    timeout --kill-after=2 11 "$server" "$schemas" "$pki" "$mode" > "$server_log" 2>&1 &
    pid=$!
    for attempt in {1..200}; do
        port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$server_log")
        if [[ -n "$port" ]]; then break; fi
        kill -0 "$pid" 2>/dev/null || break
        sleep .02
    done
    if [[ ! "$port" =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then cat "$server_log" >&2; return 1; fi
    local endpoint="127.0.0.1:$port"
    local flags=(-max-time 6 -authority localhost -cacert "$pki/ca.pem" -cert "$pki/$identity.pem" -key "$pki/$identity.key")
    case "$name" in
        list|wrong-client) flags+=("$endpoint" list);;
        describe|legacy-describe) flags+=("$endpoint" describe grpc.health.v1.Health);;
        check) flags+=(-d '{"service":"demo.Service"}' "$endpoint" grpc.health.v1.Health/Check);;
        missing) flags+=(-d '{"service":"demo.Missing"}' "$endpoint" grpc.health.v1.Health/Check);;
        health-list) flags+=(-d '{}' "$endpoint" grpc.health.v1.Health/List);;
    esac
    timeout --kill-after=1 8 "$grpcurl" "${flags[@]}" > "$client_log" 2>&1 || rc=$?
    if ! wait "$pid"; then pid=; cat "$server_log" "$client_log" >&2; return 1; fi
    pid=
    if ! grep -Fxq "released $released" "$server_log"; then cat "$server_log" "$client_log" >&2; return 1; fi
    if [[ -n "$denied" ]]; then
        if (( rc == 0 )) || ! grep -Fq "$denied" "$client_log"; then cat "$client_log" >&2; return 1; fi
    else
        if (( rc != 0 )); then cat "$client_log" >&2; return 1; fi
        case "$name" in
            list) test "$(cat "$client_log")" = grpc.health.v1.Health;;
            describe|legacy-describe) grep -Eq 'rpc Check.*HealthCheckRequest.*HealthCheckResponse' "$client_log";;
            check) grep -Fq '"status": "SERVING"' "$client_log";;
            health-list) grep -Fq '"demo.Service": {' "$client_log"; grep -Fq '"status": "SERVING"' "$client_log";;
        esac
    fi
    printf '%s\n' "$name $released"
}

for scenario in list describe check missing health-list legacy-describe wrong-client; do
    run_case "$scenario"
done
