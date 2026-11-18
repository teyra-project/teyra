#!/bin/bash
set -euo pipefail

peer=$1
output=$2
wine=$3
mkdir -p "$output"
pid=
cleanup() {
    if [[ -n "$pid" ]]; then
        kill -TERM "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
}
trap cleanup EXIT

run_pair() {
    local server=$1 client=$2 nonce=$3 marker=$4
    local server_log="$output/$server.log" client_log="$output/$server-client.log"
    local server_pid= birth= sid= tag= extra= ready=0
    : > "$server_log"
    timeout --kill-after=3 25 "$wine" "$peer" "$server" "$nonce" > "$server_log" 2>&1 &
    pid=$!
    for attempt in {1..200}; do
        while IFS=' ' read -r tag server_pid birth sid extra; do
            sid=$(printf '%s' "$sid" | tr -d '\r')
            if [[ "$tag" == ready && "$server_pid" =~ ^[0-9]+$ && "$birth" =~ ^[0-9]+$ && "$sid" =~ ^S-1-[0-9-]+$ && -z "$extra" ]]; then
                ready=1
                break
            fi
        done < "$server_log"
        if [[ "$ready" == 1 ]]; then break; fi
        kill -0 "$pid" 2>/dev/null || break
        sleep .02
    done
    if [[ "$ready" != 1 ]]; then cat "$server_log" >&2; return 1; fi
    if ! timeout --kill-after=3 20 "$wine" "$peer" "$client" "$nonce" "$server_pid" "$birth" "$sid" > "$client_log" 2>&1; then
        cat "$server_log" "$client_log" >&2
        return 1
    fi
    if ! wait "$pid"; then
        pid=
        cat "$server_log" "$client_log" >&2
        return 1
    fi
    pid=
    tr -d '\r' < "$client_log" | grep -Fx "$marker"
    tr -d '\r' < "$client_log" | grep -Fx 'PIPE_HANDLE_EQUAL=1'
    tr -d '\r' < "$server_log" | grep -Fx 'PIPE_HANDLE_EQUAL=1'
}

nonce="$(date +%s)-$$"
# The same namespace is reused after every joined server/client pair.
run_pair server client "$nonce" 'PIPE_CLIENT_AUTHORIZED_MAX_FRAME=65536'
run_pair server-pid client-pid "$nonce" 'PIPE_KERNEL_PID_MISMATCH=1'
run_pair server-sid client-denied "$nonce" 'PIPE_CLIENT_NO_ADMISSION=1'
run_pair server-route client-denied "$nonce" 'PIPE_CLIENT_NO_ADMISSION=1'
for mode in accept partial cancel oversized; do
    log="$output/$mode.log"
    if ! timeout --kill-after=3 20 "$wine" "$peer" "$mode" "$nonce" > "$log" 2>&1; then
        cat "$log" >&2
        exit 1
    fi
    tr -d '\r' < "$log" | grep -Fx 'PIPE_HANDLE_EQUAL=1'
done
tr -d '\r' < "$output/accept.log" | grep -Fx 'PIPE_ACCEPT_DEADLINE=1'
tr -d '\r' < "$output/partial.log" | grep -Fx 'PIPE_PARTIAL_FRAME_DEADLINE=1'
tr -d '\r' < "$output/cancel.log" | grep -Fx 'PIPE_SUBMITTED_READ_CANCEL=1'
tr -d '\r' < "$output/oversized.log" | grep -Fx 'PIPE_OVERSIZED_FRAME_DENIED=1'
