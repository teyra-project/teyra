#!/bin/bash
# SERVER CLIENT OUTPUT_DIR tls|mutual|no-cert|untrusted [GRPCURL]
set -euo pipefail
[[ $# -eq 4 || $# -eq 5 ]] || exit 64
server=$1; client=$2; out=$3; mode=$4; grpcurl=${5:-}
case "$mode" in tls|mutual|no-cert|untrusted) ;; *) exit 64;; esac
fixture_dir=$(cd "$(dirname "$0")" && pwd)
timeout_bin=${TIMEOUT_BIN:-/opt/local/bin/gtimeout}
ossl=${OPENSSL_BIN:-openssl}
mkdir -p "$out"; umask 077
creds=$(mktemp -d "${TMPDIR:-/tmp}/veyra-grpc-test.XXXXXXXX")
peer=''
cleanup() {
  if [[ -n "$peer" ]]; then kill "$peer" 2>/dev/null || true; wait "$peer" 2>/dev/null || true; fi
  rm -rf "$creds"
}
trap cleanup EXIT
cert() {
  "$ossl" req -x509 -nodes -newkey rsa:2048 -days 1 -subj "/CN=$1" -addext "subjectAltName=DNS:$1" -addext "extendedKeyUsage=$2" -keyout "$creds/$1.key" -out "$creds/$1.pem" >>"$out/certgen.log" 2>&1
}
cert grpc-tls.test serverAuth
ca="$creds/grpc-tls.test.pem"
pin=$("$ossl" x509 -in "$ca" -outform DER | "$ossl" dgst -sha256 | awk '{print $NF}')
sargs=("$ca" "$creds/grpc-tls.test.key"); cargs=("$ca" "$pin"); gargs=(-authority grpc-tls.test -cacert "$ca")
if [[ "$mode" != tls ]]; then
  cert trusted-client.test clientAuth
  sargs+=("$creds/trusted-client.test.pem")
  if [[ "$mode" != no-cert ]]; then
    cn=trusted-client.test
    if [[ "$mode" == untrusted ]]; then cn=other-client.test; cert "$cn" clientAuth; fi
    cargs+=("$creds/$cn.pem" "$creds/$cn.key"); gargs+=(-cert "$creds/$cn.pem" -key "$creds/$cn.key")
  fi
fi
"$timeout_bin" 25s "$server" "${sargs[@]}" >"$out/server.log" 2>&1 & peer=$!
ready=0
for ((i=0;i<250;i++)); do
  if rg -q '^TLS_H2_UNARY_LISTENING$' "$out/server.log"; then ready=1; break; fi
  kill -0 "$peer" 2>/dev/null || break
  sleep .02
done
if [[ $ready != 1 ]]; then cat "$out/server.log"; exit 70; fi
client_rc=0; server_rc=0
if [[ -n "$grpcurl" ]]; then
  "$timeout_bin" 15s "$grpcurl" "${gargs[@]}" -import-path "$fixture_dir" -proto echo.proto -H 'x-client-proof: ok' -d '{"value":42}' 127.0.0.1:50942 grpc.v1.Demo/Call >"$out/client.log" 2>&1 || client_rc=$?
else
  "$timeout_bin" 15s "$client" "${cargs[@]}" >"$out/client.log" 2>&1 || client_rc=$?
fi
wait "$peer" || server_rc=$?; peer=''
cat "$out/server.log" "$out/client.log"
case "$mode" in
  no-cert|untrusted)
    [[ $server_rc == 1 && $client_rc != 0 && $client_rc != 124 ]]
    rg -q 'TLS accept or ALPN negotiation failed' "$out/server.log"
    ! rg -q '^TLS_H2_UNARY_CLIENT_OK$' "$out/client.log";;
  *)
    [[ $server_rc == 0 && $client_rc == 0 ]]
    rg -q '^TLS_H2_UNARY_SERVER_OK$' "$out/server.log"
    if [[ -n "$grpcurl" ]]; then rg -q '"value": *42' "$out/client.log"; else rg -q '^TLS_H2_UNARY_CLIENT_OK$' "$out/client.log"; fi;;
esac
echo "TLS_H2_UNARY_PEER_OK mode=$mode"
