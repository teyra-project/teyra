#!/bin/bash
set -euo pipefail
umask 077
quota_server=${1:?pinned grpc-go error-details server}
binary_server=${2:?Veyra metadata server}
client=${3:?detailed unary client}
schema=${4:?metadata fixture schema}
pki=${5:?synthetic mTLS certificates}
out=${6:?new evidence directory}
mkdir "$out"
server_pid=
cleanup(){
    if [[ -n "$server_pid" ]]; then kill -TERM "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi
}
trap cleanup EXIT
trap 'exit 143' TERM HUP INT
case $(uname -s) in
    Darwin)
        listeners(){ /usr/sbin/lsof -nP -a -p "$server_pid" -iTCP -sTCP:LISTEN -Fn 2>/dev/null | sed -n 's/^n//p'; }
        ;;
    Linux)
        listeners(){ ss -H -lntp | awk -v peer="pid=$server_pid," 'index($0,peer) {print $4}'; }
        ;;
    *) exit 65;;
esac

GODEBUG=http2debug=2 GRPC_GO_LOG_SEVERITY_LEVEL=info GRPC_GO_LOG_VERBOSITY_LEVEL=2 \
    "$quota_server" -port 0 > "$out/quota-server.log" 2>&1 &
server_pid=$!
endpoint=
for attempt in {1..160}; do
    endpoint=$(listeners || true)
    if [[ -n "$endpoint" ]]; then break; fi
    kill -0 "$server_pid" 2>/dev/null || break
    sleep .025
done
if [[ ! "$endpoint" =~ ^127\.0\.0\.1:([1-9][0-9]{0,4})$ ]]; then
    cat "$out/quota-server.log" >&2
    exit 1
fi
port=${BASH_REMATCH[1]}
test "$port" -le 65535
printf '%s\n' "$endpoint" > "$out/quota-listener.txt"
if ! timeout --kill-after=1 9 "$client" quota "$port" > "$out/quota-client.log" 2>&1; then
    tail -n 25 "$out/quota-client.log" "$out/quota-server.log" >&2
    exit 1
fi
grep -Fx 'grpc-go QuotaFailure code, message, type URL and payload matched' "$out/quota-client.log"
grep -Fx 'legacy grpc-go quota call retained its status-only result' "$out/quota-client.log"
test "$(grep -Ec ': read HEADERS .*stream=1' "$out/quota-server.log")" = 3
cleanup
server_pid=

timeout --kill-after=1 11 "$binary_server" "$pki" "$schema" error-binary > "$out/binary-server.log" 2>&1 &
server_pid=$!
port=
for attempt in {1..200}; do
    port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$out/binary-server.log")
    if [[ -n "$port" ]]; then break; fi
    kill -0 "$server_pid" 2>/dev/null || break
    sleep .02
done
if [[ ! "$port" =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then
    cat "$out/binary-server.log" >&2
    exit 1
fi
if ! timeout --kill-after=1 9 "$client" binary "$port" "$pki" > "$out/binary-client.log" 2>&1; then
    tail -n 25 "$out/binary-client.log" "$out/binary-server.log" >&2
    exit 1
fi
if ! wait "$server_pid"; then server_pid=; cat "$out/binary-server.log" >&2; exit 1; fi
server_pid=
grep -Fx 'detailed mTLS ABORTED retained ordered application metadata and binary trailer' "$out/binary-client.log"
grep -Fx 'released error-binary 1' "$out/binary-server.log"
