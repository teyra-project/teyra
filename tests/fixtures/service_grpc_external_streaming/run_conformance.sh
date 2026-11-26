#!/bin/bash
set -euo pipefail
umask 077
export LC_ALL=C
unset HTTP_PROXY http_proxy HTTPS_PROXY https_proxy ALL_PROXY all_proxy
server=${1:?Teyra conformance fixture}
grpcurl=${2:?pinned grpcurl executable}
pki=${3:?private fixture certificates}
schema=${4:?streaming schema}
out=${5:?new output directory}
selection=${6:-all}

mkdir "$out"
server_pid= client_pid= fifo= input_open=0
cleanup() {
    if [[ "$input_open" == 1 ]]; then exec 3>&-; fi
    for pid in "$client_pid" "$server_pid"; do
        if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
    done
    if [[ -n "$fifo" ]]; then rm -f -- "$fifo"; fi
}
trap cleanup EXIT
trap 'exit 143' TERM HUP INT

await_line() {
    local file=$1 pattern=$2 pid=$3 attempt
    for attempt in {1..200}; do
        if grep -Eq "$pattern" "$file"; then return 0; fi
        kill -0 "$pid" 2>/dev/null || break
        sleep .02
    done
    tail -n 20 "$file" >&2
    return 1
}

awk 'BEGIN {
    for (i = 0; i < 600; i++) padding = padding "x"
    for (i = 0; i < 128; i++) {
        prefix = "row-" i ":"
        print prefix substr(padding, 1, 600 - length(prefix))
    }
}' > "$out/expected-rows.txt"
awk '{ print "{\"label\":\"" $0 "\"}" }' "$out/expected-rows.txt" > "$out/rows.jsonl"
head -n 1 "$out/rows.jsonl" > "$out/one-row.jsonl"
head -n 1 "$out/expected-rows.txt" > "$out/expected-one.txt"
printf '%s\n' 'received-128' > "$out/expected-upload.txt"
: > "$out/expected-empty.txt"

run_case() {
    local method=$1 mode=$2 iteration=$3
    local name="$method-$mode-$iteration"
    if [[ "$selection" != all && "$name" != "$selection" ]]; then return 0; fi
    local result="$out/$name"
    mkdir "$result"
    local server_log="$result/server.log" client_log="$result/client.log" wire_log="$result/wire.log"
    local input="$out/one-row.jsonl" expected="$out/expected-one.txt" port status=0
    "$server" "$pki" "$schema" "$method" "$mode" > "$server_log" 2>&1 &
    server_pid=$!
    await_line "$server_log" '^ready [0-9]+$' "$server_pid"
    port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$server_log")
    [[ "$port" =~ ^[1-9][0-9]{0,4}$ ]] && (( port <= 65535 ))
    local target="127.0.0.1:$port"
    local flags=(-max-time 8 -authority localhost -cacert "$pki/ca.pem"
        -cert "$pki/approved.pem" -key "$pki/approved.key"
        -import-path "$(dirname "$schema")" -proto "$(basename "$schema")"
        -d @ "$target" "proof.Streaming/$method")

    case "$mode" in
        steady)
            if [[ "$method" != Watch ]]; then input="$out/rows.jsonl"; fi
            expected="$out/expected-rows.txt"
            if [[ "$method" == Upload ]]; then expected="$out/expected-upload.txt"; fi
            env -u GODEBUG "$grpcurl" "${flags[@]}" < "$input" > "$client_log" 2> "$wire_log"
            ;;
        error)
            if [[ "$method" == Upload ]]; then expected="$out/expected-empty.txt"; fi
            GODEBUG=http2debug=2 "$grpcurl" "${flags[@]}" < "$input" > "$client_log" 2> "$wire_log" || status=$?
            (( status > 0 && status < 124 ))
            grep -Eq '^[[:space:]]*Code: Aborted$' "$wire_log"
            grep -Fq 'decoded hpack field header field "grpc-status" = "10"' "$wire_log"
            ;;
        disconnect)
            if [[ "$method" != Watch ]]; then
                fifo="$result/input.fifo"
                mkfifo "$fifo"
                GODEBUG=http2debug=2 "$grpcurl" "${flags[@]}" < "$fifo" > "$client_log" 2> "$wire_log" &
                client_pid=$!
                exec 3>"$fifo"
                input_open=1
                cat "$input" >&3
            else
                GODEBUG=http2debug=2 "$grpcurl" "${flags[@]}" < "$input" > "$client_log" 2> "$wire_log" &
                client_pid=$!
            fi
            await_line "$server_log" '^handler waiting for peer disconnect$' "$server_pid"
            if [[ "$method" == Upload ]]; then
                expected="$out/expected-empty.txt"
            else
                await_line "$client_log" '^[[:space:]]*"label": "row-0:x+"$' "$client_pid"
            fi
            kill -TERM "$client_pid"
            wait "$client_pid" 2>/dev/null || status=$?
            client_pid=
            test "$status" -eq 143
            if [[ "$input_open" == 1 ]]; then exec 3>&-; input_open=0; fi
            if [[ -n "$fifo" ]]; then rm -f -- "$fifo"; fifo=; fi
            ;;
    esac

    if ! wait "$server_pid"; then server_pid=; cat "$server_log" >&2; return 1; fi
    server_pid=
    sed -n 's/^[[:space:]]*"label": "\([^"]*\)"$/\1/p' "$client_log" > "$result/labels.txt"
    cmp "$expected" "$result/labels.txt"
    grep -Eq '^retired handler=1 leases=0 credited=[1-9][0-9]* peak=[1-9][0-9]* resets=[0-9]+$' "$server_log"
    if [[ "$mode" == steady ]]; then
        grep -Eq '^steady messages=128 label_bytes=600 duration_ns=[1-9][0-9]*$' "$server_log"
        grep -E '^steady ' "$server_log" | awk -v rpc="$method" -v repetition="$iteration" '{print rpc, repetition, $2, $3, $4}' >> "$out/steady.txt"
    fi
    if [[ "$mode" == disconnect ]]; then
        grep -Fxq 'peer disconnect retired before route deadline' "$server_log"
    fi
    printf '%s\n' "$name passed" >> "$out/results.txt"
    printf '%s\n' "$name passed"
}

for method in Watch Upload Chat; do
    for iteration in 1 2 3; do run_case "$method" steady "$iteration"; done
    run_case "$method" error 1
    run_case "$method" disconnect 1
done
test -s "$out/results.txt"
