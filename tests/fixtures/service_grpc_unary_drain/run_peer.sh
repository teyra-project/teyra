#!/bin/bash
set -euo pipefail
umask 077
server=${1:?server fixture}
grpcurl=${2:?grpcurl binary}
schema=${3:?Echo schema}
pki=${4:?synthetic certificate directory}
out=${5:?new proof directory}
veyra_client=${6-}
mkdir "$out"
server_pid= client_pid=
cleanup(){
    if [[ -n "$client_pid" ]]; then kill -TERM "$client_pid" 2>/dev/null || true; wait "$client_pid" 2>/dev/null || true; fi
    if [[ -n "$server_pid" ]]; then kill -TERM "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi
}
trap cleanup EXIT
gate="$out/release"
timeout --kill-after=2 14 "$server" "$pki" "$schema" "$gate" > "$out/server.log" 2>&1 &
server_pid=$!
port=
for attempt in {1..200}; do
    port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$out/server.log")
    if [[ -n "$port" ]]; then break; fi
    kill -0 "$server_pid" 2>/dev/null || break
    sleep .020
done
if [[ ! "$port" =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then cat "$out/server.log" >&2; exit 1; fi
flags=(-v -authority localhost -cacert "$pki/ca.pem" -cert "$pki/approved.pem" -key "$pki/approved.key"
       -import-path "$(dirname "$schema")" -proto "$(basename "$schema")" -d '{"value":42}')
endpoint="127.0.0.1:$port"
if [[ -n "$veyra_client" ]]; then
    timeout --kill-after=1 12 "$veyra_client" "$pki" "$port" > "$out/admitted.log" 2>&1 &
else
    GODEBUG=http2debug=2 timeout --kill-after=1 11 "$grpcurl" -connect-timeout 1 -max-time 9 "${flags[@]}" "$endpoint" grpc.v1.Demo/Call > "$out/admitted.log" 2>&1 &
fi
client_pid=$!
held=0
for attempt in {1..200}; do
    if grep -Fxq 'draining with one admitted unary call' "$out/server.log"; then held=1; break; fi
    kill -0 "$client_pid" 2>/dev/null || break
    sleep .020
done
if [[ "$held" != 1 ]]; then tail -n 24 "$out/server.log" "$out/admitted.log" >&2; exit 1; fi
status=0
timeout --kill-after=1 2 /bin/bash -c 'exec 3<>"/dev/tcp/127.0.0.1/$1"' _ "$port" > "$out/tcp-refusal.log" 2>&1 || status=$?
if (( status == 0 )) || ! grep -Fiq 'connection refused' "$out/tcp-refusal.log"; then cat "$out/tcp-refusal.log" >&2; exit 1; fi
status=0
timeout --kill-after=1 3 "$grpcurl" -connect-timeout 0.5 -max-time 2 "${flags[@]}" "$endpoint" grpc.v1.Demo/Call > "$out/refused.log" 2>&1 || status=$?
if (( status == 0 || status >= 124 )) || ! grep -Fq 'Failed to dial target host' "$out/refused.log"; then cat "$out/refused.log" >&2; exit 1; fi
kill -0 "$server_pid"
kill -0 "$client_pid"
test ! -e "$gate"
printf '%s\n' 'listener refused the second client while the first lease was held'
: > "$gate"
if ! wait "$client_pid"; then client_pid=; tail -n 24 "$out/server.log" "$out/admitted.log" >&2; exit 1; fi
client_pid=
if ! wait "$server_pid"; then server_pid=; tail -n 24 "$out/server.log" "$out/admitted.log" >&2; exit 1; fi
server_pid=
grep -Fxq 'releasing admitted unary reply' "$out/server.log"
grep -Fxq 'drain completed reply and released transport and route' "$out/server.log"
if [[ -n "$veyra_client" ]]; then
    grep -Fxq 'Veyra unary received admitted reply and trailers and retired its transport' "$out/admitted.log"
else
    grep -Eq '^[[:space:]]*"value": 84$' "$out/admitted.log"
    grep -Fxq 'x-drain-phase: retiring' "$out/admitted.log"
    grep -Fxq 'x-drain-completed: yes' "$out/admitted.log"
    grep -Fxq 'Sent 1 request and received 1 response' "$out/admitted.log"
    awk '
    /: read GOAWAY len=8 LastStreamID=1 ErrCode=NO_ERROR / { goaway=NR; seen++ }
    /: read HEADERS flags=END_HEADERS stream=1 / { headers=NR }
    /: read HEADERS .*END_STREAM.*stream=1/ { trailers=NR }
    END { if (seen!=1 || goaway>=headers || headers>=trailers) exit 1 }
' "$out/admitted.log"
fi
printf '%s\n' 'admitted client received reply and trailers before the server retired'
