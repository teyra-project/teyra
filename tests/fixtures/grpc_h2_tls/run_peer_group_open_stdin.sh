#!/usr/bin/env bash
set -euo pipefail

# TEYRA_TLS_PEER_ROOT holds the prebuilt peer client and test PEM pair.
# TEYRA_OPENSSL and TEYRA_GTIMEOUT select the host TLS tools.
peer_root=${TEYRA_TLS_PEER_ROOT:-/tmp/root011-tls-peer}
client="$peer_root/peer-client"
cert="$peer_root/server.pem"
key="$peer_root/server.key"
openssl_bin=${TEYRA_OPENSSL:-openssl}
timeout_bin=${TEYRA_GTIMEOUT:-gtimeout}
logdir=${1:?expected log directory}
selected=${2:-all}
pin=2CFCC93C55EDDE4D6FC7ED9E36C07536AF2643A8177B2F971196D3656B7EC207
mkdir -p "$logdir"
server_pid=''
server_fifo=''
cleanup(){
  if [[ -n "$server_pid" ]]; then kill "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi
  exec 9>&- 2>/dev/null || true
  if [[ -n "$server_fifo" ]]; then rm -f "$server_fifo"; fi
}
trap cleanup EXIT

run_case(){
  local label="$1" mode="$2" host="$3" alpn="$4" case_pin="$5"
  local slog="$logdir/server-${label}.log" clog="$logdir/client-${label}.log"
  local ready=0 attempt=0 client_rc=0 server_rc=0
  server_fifo="$logdir/server-${label}.stdin"
  if [[ -e "$server_fifo" ]]; then echo "refusing existing stdin path: $server_fifo" >&2; return 2; fi
  mkfifo "$server_fifo"
  # The caller holds both FIFO ends so the background server never inherits
  # Bash's implicit /dev/null stdin and never sees an unintended input EOF.
  exec 9<>"$server_fifo"
  local alpn_args=()
  if [[ "$alpn" == yes ]]; then alpn_args=(-alpn h2); fi
  "$timeout_bin" 20s "$openssl_bin" s_server \
    -accept 127.0.0.1:50941 -cert "$cert" -key "$key" -naccept 1 \
    "${alpn_args[@]}" -ign_eof -state -msg <&9 > "$slog" 2>&1 &
  server_pid=$!
  while [[ $attempt -lt 100 ]]; do
    if rg -q '^ACCEPT$' "$slog" 2>/dev/null; then ready=1; break; fi
    if ! kill -0 "$server_pid" 2>/dev/null; then break; fi
    /bin/sleep 0.05
    attempt=$((attempt+1))
  done
  if [[ $ready -ne 1 ]]; then echo "${label}: server did not bind"; cat "$slog"; return 20; fi
  set +e
  "$timeout_bin" 10s "$client" "$mode" "$host" "$case_pin" "$cert" > "$clog" 2>&1
  client_rc=$?
  wait "$server_pid" 2>/dev/null
  server_rc=$?
  set -e
  server_pid=''
  exec 9>&-
  rm -f "$server_fifo"
  server_fifo=''
  echo "${label}: client_exit=${client_rc} server_exit=${server_rc}"
  if [[ $client_rc -ne 0 ]]; then cat "$clog"; cat "$slog"; return 21; fi
  if [[ $server_rc -ne 0 ]]; then cat "$slog"; return 22; fi
}

if [[ "$selected" == all || "$selected" == success ]]; then run_case success success grpc-tls.test yes "$pin"; fi
if [[ "$selected" == all || "$selected" == hostname ]]; then run_case hostname hostname wrong.grpc-tls.test yes "$pin"; fi
if [[ "$selected" == all || "$selected" == pin ]]; then run_case pin pin grpc-tls.test yes 2DFCC93C55EDDE4D6FC7ED9E36C07536AF2643A8177B2F971196D3656B7EC207; fi
if [[ "$selected" == all || "$selected" == alpn ]]; then run_case alpn alpn grpc-tls.test no "$pin"; fi
if [[ "$selected" != all && "$selected" != success && "$selected" != hostname && "$selected" != pin && "$selected" != alpn ]]; then echo "unknown case: $selected"; exit 23; fi
echo "peer_cases=${selected} passed"
