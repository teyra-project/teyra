#!/bin/bash
set -euo pipefail
umask 077
peer=${1:?native HTTP/1 stream fixture}
client=${2:?local curl executable}
pki=${3:?private localhost fixture certificates}
out=${4:?new output directory}
mkdir "$out"
server_pid= client_pid=
cleanup() {
    for pid in "$client_pid" "$server_pid"; do
        if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
    done
}
trap cleanup EXIT
trap 'exit 143' TERM INT HUP

await_first_chunk() {
    local file=$1 log=$2 pid=$3
    for attempt in {1..140}; do
        if [[ -f "$file" ]] && grep -Fq 'one' "$file" && grep -Fxq 'second pull awaiting client gate' "$log"; then return 0; fi
        kill -0 "$pid" 2>/dev/null || break
        sleep .02
    done
    return 1
}

for mode in ok cancel deadline head; do
    result="$out/$mode"
    gate="$result/gate"
    mkdir "$result"
    "$peer" "$pki" "$mode" "$gate" > "$result/server.log" 2>&1 &
    server_pid=$!
    port=
    for attempt in {1..160}; do
        port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$result/server.log")
        if [[ -n "$port" ]]; then break; fi
        kill -0 "$server_pid" 2>/dev/null || break
        sleep .02
    done
    [[ "$port" =~ ^[1-9][0-9]{0,4}$ ]] && (( port <= 65535 ))
    flags=(--http1.1)
    if [[ "$mode" == head ]]; then flags+=(--head); fi
    "$client" --noproxy '*' --raw --silent --show-error --max-time 7 --no-buffer \
        --cacert "$pki/ca.pem" --resolve "localhost:$port:127.0.0.1" "${flags[@]}" \
        -D "$result/headers" "https://localhost:$port/events" > "$result/body" 2> "$result/client.log" &
    client_pid=$!
    case "$mode" in
        ok|cancel)
            await_first_chunk "$result/body" "$result/server.log" "$client_pid"
            printf '3\r\none\r\n' | cmp - "$result/body"
            if [[ "$mode" == ok ]]; then printf '%s\n' one > "$gate"; else kill -TERM "$client_pid"; fi
            ;;
    esac
    status=0
    wait "$client_pid" || status=$?
    client_pid=
    wait "$server_pid"
    server_pid=
    printf '%s\n' "$status" > "$result/client.exit"
    pulls=2
    if [[ "$mode" == head ]]; then pulls=0; fi
    grep -Fxq "retired $mode pulls=$pulls response=1 transport=closed" "$result/server.log"
    grep -Fq 'Transfer-Encoding: chunked' "$result/headers"
    case "$mode" in
        ok) [[ "$status" == 0 ]]; printf '3\r\none\r\n3\r\ntwo\r\n0\r\n\r\n' | cmp - "$result/body" ;;
        cancel) [[ "$status" == 143 ]]; test ! -e "$gate" ;;
        deadline) [[ "$status" == 18 || "$status" == 56 ]]; printf '3\r\none\r\n' | cmp - "$result/body" ;;
        head) [[ "$status" == 0 ]] ;;
    esac
    printf '%s\n' "HTTP/1.1 TLS $mode retired"
done
