#!/bin/bash
set -euo pipefail
umask 077
server=${1:?server executable}
grpcurl=${2:?grpcurl executable}
pki=${3:?fixture certificate directory}
out=${4:?new log directory}
group=${5:-existing}
fixture=$(cd "$(dirname "$0")" && pwd -P)
mkdir "$out"
pid=
cleanup() {
    if [[ -n "$pid" ]]; then
        kill -TERM "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
}
trap cleanup EXIT

run_case() {
    local mode=$1 method=Echo identity=approved denied= matches=1 status=0 port= attempt=
    local server_log="$out/$mode-server.log" client_log="$out/$mode-client.log"
    case "$mode" in
        reserved|combined-limit|error-reserved|error-combined-limit|error-invalid-success) denied=Internal;;
        wrong-client|error-wrong-client) identity=other; denied=PermissionDenied; matches=0;;
        error-metadata) denied=Aborted;;
        error-trailers-only) denied=NotFound;;
        watch) method=Watch;;
    esac
    timeout --kill-after=2 10 "$server" "$pki" "$fixture/schema.proto" "$mode" > "$server_log" 2>&1 &
    pid=$!
    for attempt in {1..200}; do
        port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$server_log")
        if [[ -n "$port" ]]; then break; fi
        kill -0 "$pid" 2>/dev/null || break
        sleep .02
    done
    if [[ ! "$port" =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then
        cat "$server_log" >&2
        return 1
    fi
    timeout --kill-after=1 7 "$grpcurl" -v -max-time 5 -authority localhost \
        -import-path "$fixture" -proto schema.proto -cacert "$pki/ca.pem" \
        -cert "$pki/$identity.pem" -key "$pki/$identity.key" \
        -H 'x-proof-id: first' -H 'x-proof-id: second' -d '{"value":"cGluZw=="}' \
        "127.0.0.1:$port" "proof.Metadata/$method" > "$client_log" 2>&1 || status=$?
    if ! wait "$pid"; then
        pid=
        cat "$server_log" "$client_log" >&2
        return 1
    fi
    pid=
    grep -Fx "released $mode $matches" "$server_log"
    if [[ -n "$denied" ]]; then
        if (( status == 0 )) || ! grep -Eq "^[[:space:]]*Code: $denied$" "$client_log" ||
            grep -Eq '^[[:space:]]*"value":' "$client_log"; then
            cat "$client_log" >&2
            return 1
        fi
        grep -Fxq 'Sent 1 request and received 0 responses' "$client_log"
        case "$mode" in
            error-metadata)
                test "$(awk '/^Response headers received:/{section=1} /^Response trailers received:/{section=2} section==1 && /^x-proof-header: /{print $2}' "$client_log")" = $'first\nsecond'
                test "$(application_trailers "$client_log")" = $'finished\nreported'
                ;;
            error-trailers-only)
                if grep -Eq '^[[:space:]]*x-proof-header:' "$client_log"; then cat "$client_log" >&2; return 1; fi
                test "$(application_trailers "$client_log")" = $'finished\nreported'
                ;;
            *) if grep -Eq '^[[:space:]]*x-proof-(header|trailer):' "$client_log"; then cat "$client_log" >&2; return 1; fi;;
        esac
        return 0
    fi
    if (( status != 0 )); then cat "$client_log" >&2; return 1; fi
    local payloads
    payloads=$(sed -n 's/^[[:space:]]*"value": "\([^"]*\)"$/\1/p' "$client_log")
    if [[ "$method" == Watch ]]; then
        test "$payloads" = $'b25l\ndHdv'
    else
        test "$payloads" = cGluZw==
        test "$(sed -n 's/^[[:space:]]*x-proof-header: //p' "$client_log")" = $'first\nsecond'
        if [[ "$mode" == outcome-success ]]; then
            test "$(application_trailers "$client_log")" = $'finished\nreported'
        else
            grep -Eq '^[[:space:]]*x-proof-trailer: finished$' "$client_log"
        fi
    fi
}

application_trailers(){
    awk '/^Response trailers received:/{trailing=1} trailing && /^x-proof-trailer: /{print $2}' "$1"
}
case "$group" in
    existing) modes=(echo reserved combined-limit wrong-client watch);;
    errors) modes=(error-metadata error-trailers-only error-reserved error-combined-limit error-invalid-success error-wrong-client outcome-success);;
    *) exit 64;;
esac
for mode in "${modes[@]}"; do
    run_case "$mode"
done
