#!/bin/bash
set -euo pipefail
peer=${1:?fixture executable}
root=${2:?fixture certificates}
out=${3:?log directory}
mkdir -p "$out"
pid=
cleanup() {
    if [[ -n "$pid" ]]; then
        kill -TERM "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
}
trap cleanup EXIT

run_case() {
    local mode=$1 server_marker=$2 client_marker=$3 port= line= ready=0
    : > "$out/$mode-server.log"
    timeout --kill-after=2 11 "$peer" server "$mode" "$root" > "$out/$mode-server.log" 2>&1 &
    pid=$!
    for attempt in {1..200}; do
        while IFS= read -r line; do
            if [[ "$line" =~ ^ready\ ([0-9]+)$ ]]; then port="${BASH_REMATCH[1]}"; ready=1; break; fi
        done < "$out/$mode-server.log"
        if [[ "$ready" == 1 ]]; then break; fi
        kill -0 "$pid" 2>/dev/null || break
        sleep .02
    done
    if [[ "$ready" != 1 ]]; then cat "$out/$mode-server.log" >&2; return 1; fi
    test "$port" -ge 1 && test "$port" -le 65535
    if [[ "$mode" == stall ]]; then
        # Keep a real loopback transport open while sending no TLS bytes.
        timeout --kill-after=1 3 /bin/bash -c 'exec 3<>"/dev/tcp/127.0.0.1/$1"; sleep 2' _ "$port" > "$out/$mode-client.log" 2>&1
    else
        if ! timeout --kill-after=2 8 "$peer" client "$mode" "$root" "$port" > "$out/$mode-client.log" 2>&1; then
            cat "$out/$mode-server.log" "$out/$mode-client.log" >&2
            return 1
        fi
        grep -Fx "$client_marker" "$out/$mode-client.log"
    fi
    if ! wait "$pid"; then
        pid=
        cat "$out/$mode-server.log" "$out/$mode-client.log" >&2
        return 1
    fi
    pid=
    grep -Fx "$server_marker" "$out/$mode-server.log"
}

run_case success HANDLER_EXECUTED_EXACTLY_ONCE MTLS_UNARY_BINARY_ROUNDTRIP
for denied in wrong-client wrong-authority wrong-route; do
    run_case "$denied" "HANDLER_UNREACHED=$denied" "CLIENT_PERMISSION_DENIED=$denied"
done
run_case wrong-method HANDLER_UNREACHED=wrong-method CLIENT_METHOD_REJECTED
run_case body-deadline HANDLER_UNREACHED=body-deadline BODY_DEADLINE_EXCEEDED
for refused in missing-cert untrusted-client wrong-server-ca; do
    run_case "$refused" "TLS_REFUSED_BEFORE_H2=$refused" "CLIENT_TLS_REFUSED=$refused"
done
run_case stall TLS_REFUSED_BEFORE_H2=stall ''
