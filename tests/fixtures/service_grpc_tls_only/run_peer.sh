#!/bin/bash
set -euo pipefail
umask 077
server=${1:?Teyra server executable}
grpcurl=${2:?pinned grpcurl executable}
pki=${3:?synthetic fixture certificates}
proto=${4:?echo.proto path}
out=${5:?new run directory}
for path in "$server" "$grpcurl" "$pki" "$proto" "$out"; do [[ "$path" == /* ]] || exit 64; done
mkdir "$out"
pid=
cleanup(){
    if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
}
trap cleanup EXIT
trap 'exit 143' TERM HUP INT

run_case(){
    local mode=$1 ca=$2 server_status=0 client_status=0 port= attempt=
    local server_log="$out/$mode-server.log" client_log="$out/$mode-client.log"
    timeout --kill-after=2 10 "$server" "$pki" "$mode" > "$server_log" 2>&1 &
    pid=$!
    for attempt in {1..160}; do
        port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$server_log")
        if [[ -n "$port" ]]; then break; fi
        kill -0 "$pid" 2>/dev/null || break
        sleep .02
    done
    if [[ ! "$port" =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then
        cat "$server_log" >&2
        return 1
    fi
    timeout --kill-after=1 7 "$grpcurl" -v -max-time 5 -authority localhost -cacert "$ca" \
        -import-path "$(dirname "$proto")" -proto "$(basename "$proto")" -d '{"value":42}' \
        "127.0.0.1:$port" grpc.v1.Demo/Call > "$client_log" 2>&1 || client_status=$?
    wait "$pid" || server_status=$?
    pid=
    if (( server_status != 0 )); then cat "$server_log" "$client_log" >&2; return 1; fi
    if [[ "$mode" == success ]]; then
        if (( client_status != 0 )); then cat "$client_log" >&2; return 1; fi
        grep -Fx 'TLS-only unary handler completed once and acknowledged seven bytes' "$server_log"
        grep -E '^[[:space:]]*"value": 84$' "$client_log"
        grep -Fx 'x-proof-header: tls-only' "$client_log"
        grep -Fx 'x-proof-trailer: finished' "$client_log"
    else
        if (( client_status == 0 || client_status == 124 || client_status == 137 )); then
            cat "$client_log" >&2
            return 1
        fi
        grep -F 'certificate signed by unknown authority' "$client_log"
        grep -Fx 'untrusted server CA reached no HTTP/2 handler' "$server_log"
    fi
}

run_case success "$pki/ca.pem"
run_case wrong-server-ca "$pki/rogue-ca.pem"
