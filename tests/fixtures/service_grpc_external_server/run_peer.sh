#!/bin/bash
set -euo pipefail
umask 077
server=${1:?upstream grpc-go server}
client=${2:?Teyra client}
pki=${3:?synthetic fixture certificates}
out=${4:?new run directory}
group=${5:-standard}
case "$group" in standard|cancel|detailed-cancel) ;; *) exit 64;; esac
for path in "$server" "$client" "$pki" "$out"; do [[ "$path" == /* ]] || exit 64; done
mkdir "$out"
peer_root="$out/peer-root"
cert_path="$peer_root/google.golang.org/grpc/examples/data/x509"
server_pid= client_pid=
cleanup(){
    if [[ -n "$client_pid" ]]; then kill -TERM "$client_pid" 2>/dev/null || true; wait "$client_pid" 2>/dev/null || true; fi
    if [[ -n "$server_pid" ]]; then
        kill -CONT "$server_pid" 2>/dev/null || true
        kill -TERM "$server_pid" 2>/dev/null || true
        wait "$server_pid" 2>/dev/null || true
    fi
    rm -f -- "$cert_path/server_key.pem"
}
trap cleanup EXIT
trap 'exit 143' TERM HUP INT
mkdir -p "$cert_path"
cp "$pki/server.pem" "$cert_path/server_cert.pem"
cp "$pki/server.key" "$cert_path/server_key.pem"
cp "$pki/ca.pem" "$cert_path/client_ca_cert.pem"

case $(uname -s) in
    Darwin)
        addresses(){ /usr/sbin/lsof -nP -a -p "$server_pid" -iTCP -sTCP:LISTEN -Fn 2>/dev/null | sed -n 's/^n//p'; }
        ;;
    Linux)
        addresses(){ ss -H -lntp | awk -v peer="pid=$server_pid," 'index($0,peer) {print $4}'; }
        ;;
    *) exit 65;;
esac
(
    cd "$peer_root"
    export GRPC_GO_LOG_SEVERITY_LEVEL=info GRPC_GO_LOG_VERBOSITY_LEVEL=2
    if [[ "$group" != standard ]]; then export GODEBUG=http2debug=2; fi
    exec "$server" -port 0
) > "$out/server.log" 2>&1 &
server_pid=$!
endpoint=
for attempt in {1..160}; do
    endpoint=$(addresses || true)
    if [[ -n "$endpoint" ]]; then break; fi
    kill -0 "$server_pid" 2>/dev/null || break
    sleep .025
done
if [[ ! "$endpoint" =~ ^127\.0\.0\.1:([1-9][0-9]{0,4})$ ]]; then
    printf '%s\n' "$endpoint" >&2
    cat "$out/server.log" >&2
    exit 66
fi
port=${BASH_REMATCH[1]}
test "$port" -le 65535
printf '%s\n' "$endpoint" > "$out/listener.txt"
gate="$out/held-peer-gate"

run_case(){
    local mode=$1 log_name=$2 expected=$3 status=0
    timeout --kill-after=2 10 "$client" "$pki" "$port" "$mode" "$gate" > "$out/$log_name.log" 2>&1 || status=$?
    if (( status != 0 )); then
        printf 'client exit %d for %s\n' "$status" "$mode" >&2
        tail -n 24 "$out/$log_name.log" "$out/server.log" >&2
        return 1
    fi
    grep -Ex "$expected" "$out/$log_name.log"
}

run_held_case(){
    local mode=$1 expected=$2 state= ready=0 attempt=
    local log="$out/$mode.log"
    timeout --kill-after=2 10 "$client" "$pki" "$port" "$mode" "$gate" > "$log" 2>&1 &
    client_pid=$!
    for attempt in {1..120}; do
        if grep -Fxq 'TLS ready' "$log" &&
            { [[ "$mode" == deadline ]] || grep -Eq ': wrote SETTINGS ' "$out/server.log"; }; then
            ready=1
            break
        fi
        kill -0 "$client_pid" 2>/dev/null || break
        sleep .015
    done
    if [[ "$ready" != 1 ]]; then tail -n 24 "$log" "$out/server.log" >&2; return 1; fi
    if [[ "$mode" != deadline ]]; then
        # grpc-go traces SETTINGS immediately before flushing them, then waits for the client preface.
        sleep .05
    fi
    kill -STOP "$server_pid"
    for attempt in {1..120}; do
        state=$(ps -o state= -p "$server_pid")
        if [[ "$state" == *T* ]]; then break; fi
        sleep .01
    done
    [[ "$state" == *T* ]]
    printf '%s\n' 'upstream peer stopped after client TLS ready' > "$out/$mode-control.log"
    : > "$gate"
    if ! wait "$client_pid"; then
        client_pid=
        tail -n 24 "$log" "$out/server.log" >&2
        return 1
    fi
    client_pid=
    grep -Fx "$expected" "$log"
    kill -CONT "$server_pid"
}

if [[ "$group" != standard ]]; then
    run_held_case "$group" 'explicit cancellation matched and retired unary task once'
    grep -Fx 'unary occupied client and remained pending' "$out/$group.log"
    retired='Closing: (EOF|read tcp 127\.0\.0\.1:[0-9]+->127\.0\.0\.1:[0-9]+: read: connection reset by peer)$'
    for attempt in {1..120}; do
        if grep -Eq "$retired" "$out/server.log"; then break; fi
        kill -0 "$server_pid" 2>/dev/null || break
        sleep .015
    done
    grep -E ': read HEADERS .*stream=1' "$out/server.log"
    grep -E "$retired" "$out/server.log"
    run_case echo echo-after-cancel 'typed echo matched'
else
    run_case echo echo 'typed echo matched'
    run_case status status 'remote status matched'
    run_case wrong-pin wrong-pin 'pin rejected'
    run_case no-cert no-cert 'client identity rejected (during handshake|before gRPC reply)'
    run_case untrusted-client untrusted-client 'client identity rejected (during handshake|before gRPC reply)'
    run_held_case deadline 'deadline matched'
    run_case echo echo-after-deadline 'typed echo matched'
fi
cleanup
trap - EXIT TERM HUP INT
test ! -e "$cert_path/server_key.pem"
