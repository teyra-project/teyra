#!/bin/bash
set -euo pipefail
umask 077
export LC_ALL=C
unset HTTP_PROXY http_proxy HTTPS_PROXY https_proxy ALL_PROXY all_proxy
server=${1:?Veyra streaming server executable}
grpcurl=${2:?pinned grpcurl executable}
pki=${3:?private fixture certificate directory}
schema=${4:?schema path}
out=${5:?new run directory}
group=${6:-all}
for path in "$server" "$grpcurl" "$pki" "$schema" "$out"; do [[ "$path" == /* ]] || exit 64; done
case "$group" in all|bidi|upload|wrong-client) ;; *) exit 64;; esac
mkdir "$out"
server_pid= client_pid= fifo= input_open=0
cleanup(){
    if [[ "$input_open" == 1 ]]; then exec 3>&-; fi
    for child in "$client_pid" "$server_pid"; do
        if [[ -n "$child" ]]; then kill -TERM "$child" 2>/dev/null || true; wait "$child" 2>/dev/null || true; fi
    done
    if [[ -n "$fifo" ]]; then rm -f -- "$fifo"; fi
}
trap cleanup EXIT
trap 'exit 143' TERM HUP INT

await_line(){
    local file=$1 pattern=$2 pid=$3 attempt=
    for attempt in {1..140}; do
        if grep -Eq "$pattern" "$file"; then return 0; fi
        kill -0 "$pid" 2>/dev/null || break
        sleep .02
    done
    tail -n 24 "$file" >&2
    return 1
}

run_case(){
    local mode=$1
    local case_out="$out/$mode" method=Chat identity=approved port= status=0
    mkdir "$case_out"
    local server_log="$case_out/server.log" client_log="$case_out/client.log" wire_log="$case_out/wire.log"
    local ordered="$case_out/order.log"
    if [[ "$mode" == upload ]]; then method=Upload; fi
    if [[ "$mode" == wrong-client ]]; then identity=other; fi
    timeout --kill-after=2 14 "$server" "$pki" "$schema" "$mode" > "$server_log" 2>&1 &
    server_pid=$!
    await_line "$server_log" '^ready [0-9]+$' "$server_pid"
    port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$server_log")
    [[ "$port" =~ ^[1-9][0-9]{0,4}$ ]] && (( port <= 65535 ))
    local target="127.0.0.1:$port"
    printf '%s\n' "$target" > "$case_out/listener.txt"
    local common=(-authority localhost -cacert "$pki/ca.pem" -cert "$pki/$identity.pem" -key "$pki/$identity.key"
        -import-path "$(dirname "$schema")" -proto "$(basename "$schema")")

    if [[ "$mode" == wrong-client ]]; then
        GODEBUG=http2debug=2 timeout --kill-after=2 10 "$grpcurl" -v -max-time 8 "${common[@]}" \
            -d '{"label":"alpha"}' "$target" "proof.Streaming/$method" > "$client_log" 2> "$wire_log" || status=$?
        if (( status == 0 || status == 124 || status == 137 )); then cat "$wire_log" >&2; return 1; fi
        grep -E '^[[:space:]]*Code: PermissionDenied$' "$wire_log"
        grep -F 'decoded hpack field header field "grpc-status" = "7"' "$wire_log"
    else
        fifo="$case_out/input.fifo"
        mkfifo "$fifo"
        GODEBUG=http2debug=2 timeout --kill-after=2 10 "$grpcurl" -v -max-time 8 "${common[@]}" \
            -d @ "$target" "proof.Streaming/$method" < "$fifo" > "$client_log" 2> "$wire_log" &
        client_pid=$!
        exec 3>"$fifo"
        input_open=1
        printf '%s\n' '{"label":"alpha"}' >&3
        await_line "$server_log" '^received alpha$' "$server_pid"
        printf '%s\n' 'alpha received with input open' > "$ordered"
        if [[ "$mode" == bidi ]]; then
            await_line "$client_log" '^[[:space:]]*"label": "reply-alpha"$' "$client_pid"
            printf '%s\n' 'reply-alpha received before beta was sent' >> "$ordered"
        fi
        printf '%s\n' '{"label":"beta"}' >&3
        await_line "$server_log" '^received beta$' "$server_pid"
        printf '%s\n' 'beta received with input open' >> "$ordered"
        if [[ "$mode" == bidi ]]; then
            await_line "$client_log" '^[[:space:]]*"label": "reply-beta"$' "$client_pid"
            printf '%s\n' 'reply-beta received with input open' >> "$ordered"
        else
            sleep .1
        fi
        kill -0 "$client_pid"
        if grep -Fxq 'received input half-close' "$server_log" ||
            grep -Eq '"label": "(after-half-close|alpha\+beta)"' "$client_log"; then
            cat "$server_log" >&2
            return 1
        fi
        printf '%s\n' 'closing grpcurl input' >> "$ordered"
        exec 3>&-
        input_open=0
        if ! wait "$client_pid"; then client_pid=; tail -n 24 "$wire_log" "$server_log" >&2; return 1; fi
        client_pid=
        local actual expected
        actual=$(sed -n 's/^[[:space:]]*"label": "\([^"]*\)"$/\1/p' "$client_log")
        expected=alpha+beta
        if [[ "$mode" == bidi ]]; then expected=$'reply-alpha\nreply-beta\nafter-half-close'; fi
        test "$actual" = "$expected"
        grep -E ': read HEADERS flags=END_STREAM\|END_HEADERS stream=1 ' "$wire_log"
        grep -F 'decoded hpack field header field "grpc-status" = "0"' "$wire_log"
        rm -f -- "$fifo"
        fifo=
    fi
    if ! wait "$server_pid"; then server_pid=; cat "$server_log" >&2; return 1; fi
    server_pid=
    if [[ "$mode" == wrong-client ]]; then
        grep -Fx 'wrong leaf rejected before handler' "$server_log"
        if grep -Eq '^received |"label":' "$server_log" "$client_log"; then return 1; fi
    else
        grep -Fx 'received input half-close' "$server_log"
        grep -Fx 'stream output, receive credit and route lease retired' "$server_log"
        cat "$ordered"
    fi
}

if [[ "$group" == all ]]; then
    for mode in bidi upload wrong-client; do run_case "$mode"; done
else
    run_case "$group"
fi
