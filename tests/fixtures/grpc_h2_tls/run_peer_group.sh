#!/usr/bin/env bash
set -euo pipefail
# VEYRA_TLS_PEER_ROOT holds the prebuilt peer client and test PEM pair.
# VEYRA_OPENSSL selects the OpenSSL CLI used to host the test server.
peer_root=${VEYRA_TLS_PEER_ROOT:-/tmp/root011-tls-peer}
client="$peer_root/peer-client"
cert="$peer_root/server.pem"
key="$peer_root/server.key"
openssl_bin=${VEYRA_OPENSSL:-openssl}
logdir=${1:?expected log directory}
selected=${2:-all}
pin=2CFCC93C55EDDE4D6FC7ED9E36C07536AF2643A8177B2F971196D3656B7EC207
mkdir -p "$logdir"
server_pid=''
cleanup(){
  if [[ -n "$server_pid" ]]; then kill "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi
}
trap cleanup EXIT
run_case(){
  label="$1"; mode="$2"; host="$3"; alpn="$4"
  slog="$logdir/server-${label}.log"; clog="$logdir/client-${label}.log"
  if [[ "$alpn" == yes ]]; then
    "$openssl_bin" s_server -accept 127.0.0.1:50941 -cert "$cert" -key "$key" -naccept 1 -alpn h2 -ign_eof -state -msg >"$slog" 2>&1 &
  else
    "$openssl_bin" s_server -accept 127.0.0.1:50941 -cert "$cert" -key "$key" -naccept 1 -ign_eof -state -msg >"$slog" 2>&1 &
  fi
  server_pid=$!
  ready=0; attempt=0
  while [[ $attempt -lt 100 ]]; do
    if /usr/sbin/lsof -nP -a -p "$server_pid" -iTCP:50941 -sTCP:LISTEN >/dev/null 2>&1; then ready=1; break; fi
    if ! kill -0 "$server_pid" 2>/dev/null; then break; fi
    /bin/sleep 0.05; attempt=$((attempt+1))
  done
  if [[ $ready -ne 1 ]]; then echo "${label}: server did not bind"; cat "$slog"; return 20; fi
  set +e
  "$client" "$mode" "$host" "$pin" "$cert" >"$clog" 2>&1
  client_rc=$?
  wait "$server_pid" 2>/dev/null
  server_rc=$?
  set -e
  server_pid=''
  echo "${label}: client_exit=${client_rc} server_exit=${server_rc}"
  if [[ $client_rc -ne 0 ]]; then cat "$clog"; cat "$slog"; return 21; fi
  return 0
}
if [[ "$selected" == all || "$selected" == success ]]; then run_case success success grpc-tls.test yes; fi
if [[ "$selected" == all || "$selected" == hostname ]]; then run_case hostname hostname wrong.grpc-tls.test yes; fi
if [[ "$selected" == all || "$selected" == pin ]]; then run_case pin pin grpc-tls.test yes; fi
if [[ "$selected" == all || "$selected" == alpn ]]; then run_case alpn alpn grpc-tls.test no; fi
if [[ "$selected" != all && "$selected" != success && "$selected" != hostname && "$selected" != pin && "$selected" != alpn ]]; then echo "unknown case: $selected"; exit 22; fi
echo "peer_cases=${selected} passed"
