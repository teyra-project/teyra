#!/bin/bash
set -euo pipefail
umask 077
server=${1:?pinned grpc-go interop server}
client=${2:?Veyra TLS unary fixture}
grpcurl=${3:?pinned grpcurl wire reference}
schema=${4:?local interop unary schema}
pki=${5:?synthetic server certificate directory}
out=${6:?new evidence directory}
group=${7:-legacy}
case "$group" in legacy|detailed) ;; *) exit 64;; esac
mkdir "$out" "$out/client-trust"
cp "$pki/"{ca.pem,rogue-ca.pem,server.sha256,other.sha256} "$out/client-trust"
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
GRPC_GO_LOG_SEVERITY_LEVEL=info GRPC_GO_LOG_VERBOSITY_LEVEL=2 GODEBUG=http2debug=2 \
    "$server" -port 0 -use_tls -tls_cert_file "$pki/server.pem" -tls_key_file "$pki/server.key" > "$out/server.log" 2>&1 &
server_pid=$!
endpoint=
for attempt in {1..160}; do
    endpoint=$(listeners || true)
    if [[ -n "$endpoint" ]]; then break; fi
    kill -0 "$server_pid" 2>/dev/null || break
    sleep .025
done
if [[ ! "$endpoint" =~ ^127\.0\.0\.1:([1-9][0-9]{0,4})$ ]]; then
    cat "$out/server.log" >&2
    exit 1
fi
port=${BASH_REMATCH[1]}
test "$port" -le 65535
printf '%s\n' "$endpoint" > "$out/listener.txt"

exercise(){
    local name=$1 mode=$2 expected=$3
    shift 3
    if ! timeout --kill-after=1 7 "$client" "$out/client-trust" "$port" "$mode" "$@" > "$out/$name.log" 2>&1; then
        tail -n 22 "$out/$name.log" "$out/server.log" >&2
        return 1
    fi
    grep -Fx "$expected" "$out/$name.log"
}
exercise echo echo 'TLS-only typed unary reply and application header matched'
exercise application-error application-error 'TLS-only remote ABORTED matched'
exercise trailers-only trailers-only 'TLS-only trailers-only NOT_FOUND matched'
exercise bad-trust trust 'server trust rejected'
exercise bad-hostname hostname 'server hostname rejected'
exercise bad-pin pin 'server pin rejected'
exercise echo-after-rejections echo 'TLS-only typed unary reply and application header matched'

test "$(grep -Ec ': read HEADERS .*stream=1' "$out/server.log")" = 4
printf '%s\n' 'peer received four application requests from seven Veyra connections'
if [[ "$group" == detailed ]]; then
    exercise detailed-echo echo 'detailed TLS-only unary success matched' detailed
    exercise detailed-aborted application-error 'detailed TLS-only ABORTED retained its header and decoded message' detailed
    exercise detailed-not-found trailers-only 'detailed TLS-only trailers-only NOT_FOUND retained its decoded message' detailed
    test "$(grep -Ec ': read HEADERS .*stream=1' "$out/server.log")" = 7
fi

status=0
GODEBUG=http2debug=2 timeout --kill-after=1 6 "$grpcurl" -max-time 4 -authority localhost -cacert "$pki/ca.pem" \
    -import-path "$(dirname "$schema")" -proto "$(basename "$schema")" \
    -H 'x-grpc-test-echo-initial: wire-proof' -H 'x-grpc-test-echo-trailing-bin: AAEC' \
    -d '{"responseStatus":{"code":10,"message":"planned unary refusal π"}}' \
    "$endpoint" grpc.testing.TestService/UnaryCall > "$out/wire-reference.log" 2>&1 || status=$?
(( status != 0 && status < 124 ))
grep -Eq 'Code: Aborted|code = Aborted' "$out/wire-reference.log"
grep -Fq 'header field "x-grpc-test-echo-initial" = "wire-proof"' "$out/wire-reference.log"
grep -Fq 'header field "x-grpc-test-echo-trailing-bin" = "AAEC"' "$out/wire-reference.log"
grep -Fq 'header field "grpc-status" = "10"' "$out/wire-reference.log"
grep -Fq 'header field "grpc-message" = "planned unary refusal %CF%80"' "$out/wire-reference.log"
printf '%s\n' 'grpcurl received non-OK headers, binary trailers, and percent-encoded grpc-message'
