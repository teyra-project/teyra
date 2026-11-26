#!/bin/bash
set -euo pipefail
ulimit -c 0
services_server=${1:?server binary required}
services_client=${2:?client binary required}
services_run=$(mktemp -d "${TMPDIR:-/tmp}/teyra-grpc-recovery.XXXXXXXX")
services_child=
cleanup() {
    if [[ -n "$services_child" ]]; then
        kill "$services_child" 2>/dev/null || true
        wait "$services_child" 2>/dev/null || true
    fi
    rm -rf -- "$services_run"
}
trap cleanup EXIT

for services_mode in loss recover; do
    services_ready="$services_run/$services_mode.port"
    services_log="$services_run/$services_mode.server.log"
    "$services_server" "$services_mode" "$services_run/journal.db" "$services_ready" "$services_run/committed.txt" > "$services_log" 2>&1 &
    services_child=$!
    for ((services_attempt=0; services_attempt<400; services_attempt++)); do
        if [[ -s "$services_ready" ]]; then break; fi
        if ! kill -0 "$services_child" 2>/dev/null; then break; fi
        sleep 0.025
    done
    if [[ ! -s "$services_ready" ]]; then
        cat "$services_log" >&2
        printf '%s\n' 'The loopback server did not publish a port.' >&2
        exit 1
    fi
    services_port=$(cat "$services_ready")
    [[ "$services_port" =~ ^[0-9]{1,5}$ ]]
    "$services_client" "$services_mode" "$services_port" 2>&1 | tee "$services_run/$services_mode.client.log"
    services_exit=0
    wait "$services_child" || services_exit=$?
    services_child=
    cat "$services_log"
    if [[ "$services_mode" == loss ]]; then
        [[ "$services_exit" == 137 && $(cat "$services_run/committed.txt") == 'committed before reply' ]]
        grep -Fxq 'Loopback client observed the lost response' "$services_run/loss.client.log"
    else
        [[ "$services_exit" == 0 ]]
        grep -Fxq 'Loopback client received the retained gRPC reply' "$services_run/recover.client.log"
        grep -Fxq 'Restart verified business revision 1 and the committed outbox event' "$services_log"
    fi
    printf '%s server exit %s\n' "$services_mode" "$services_exit"
done
