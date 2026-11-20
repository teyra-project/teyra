#!/bin/bash
set -euo pipefail
umask 077
unset HTTP_PROXY http_proxy HTTPS_PROXY https_proxy ALL_PROXY all_proxy
server=${1:?pinned grpc-go server}
pki=${2:?synthetic fixture certificates}
out=${3:?new run directory}
shift 3
generated_live=false
if [[ "${1:-}" == --generated-live ]]; then generated_live=true; shift; fi
(( $# > 0 )) || exit 64
for path in "$server" "$pki" "$out" "$@"; do [[ "$path" == /* ]] || exit 64; done
mkdir "$out"
peer_root="$out/peer-root"
cert_path="$peer_root/google.golang.org/grpc/examples/data/x509"
pid=
cleanup(){
    if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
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
        addresses(){ /usr/sbin/lsof -nP -a -p "$pid" -iTCP -sTCP:LISTEN -Fn 2>/dev/null | sed -n 's/^n//p'; }
        ;;
    Linux)
        addresses(){ ss -H -lntp | awk -v peer="pid=$pid," 'index($0,peer) {print $4}'; }
        ;;
    *) exit 65;;
esac
(
    cd "$peer_root"
    export GODEBUG=http2debug=2
    exec "$server" -port 0
) > "$out/server.log" 2>&1 &
pid=$!
endpoint=
for attempt in {1..160}; do
    endpoint=$(addresses || true)
    if [[ -n "$endpoint" ]]; then break; fi
    kill -0 "$pid" 2>/dev/null || break
    sleep .025
done
if [[ ! "$endpoint" =~ ^127\.0\.0\.1:([1-9][0-9]{0,4})$ ]]; then cat "$out/server.log" >&2; exit 66; fi
port=${BASH_REMATCH[1]}
test "$port" -le 65535
printf '%s\n' "$endpoint" > "$out/listener.txt"

for client in "$@"; do
    name=$(basename "$client")
    log="$out/$name.log"
    if ! VEYRA_TEST_PEER="$client" timeout --kill-after=2 10 "$client" "$pki" "$port" > "$log" 2>&1; then
        tail -n 24 "$log" "$out/server.log" >&2
        exit 67
    fi
    if $generated_live; then
        grep -Fx 'generated unary admitted one typed mTLS Echo after local rejection and cancellation' "$log"
        grep -Fx 'generated unary enforced reply field limits after the peer answered' "$log"
        grep -Fx 'generated unary retained typed UNIMPLEMENTED and the independent Go status message' "$log"
    else
        grep -Fx 'imported generated Echo request and reply matched the external peer' "$log"
    fi
    printf '%s\n' "$name passed"
done
unary_calls=$#
if $generated_live; then
    unary_calls=$((2 * $#))
    test "$(grep -Fc 'header field ":path" = "/grpc.examples.echo.Echo/FutureEcho"' "$out/server.log")" -eq "$#"
    test "$(grep -Fc 'header field "x-veyra-generated" = "checked-dto"' "$out/server.log")" -eq "$((3 * $#))"
    test "$(grep -Fc 'header field "grpc-timeout" = "1600m"' "$out/server.log")" -eq "$((3 * $#))"
fi
test "$(grep -Fc 'header field ":path" = "/grpc.examples.echo.Echo/UnaryEcho"' "$out/server.log")" -eq "$unary_calls"
cleanup
trap - EXIT TERM HUP INT
test ! -e "$cert_path/server_key.pem"
