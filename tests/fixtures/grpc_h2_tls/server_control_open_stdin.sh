#!/usr/bin/env bash
set -euo pipefail

logdir=${1:?usage: server_control_open_stdin.sh <log-directory>}
port=50941
# VEYRA_TLS_PEER_ROOT holds the test PEM pair.
# VEYRA_OPENSSL and VEYRA_GTIMEOUT select the host TLS tools.
peer_root=${VEYRA_TLS_PEER_ROOT:-/tmp/root011-tls-peer}
cert="$peer_root/server.pem"
key="$peer_root/server.key"
openssl_bin=${VEYRA_OPENSSL:-openssl}
timeout_bin=${VEYRA_GTIMEOUT:-gtimeout}
fifo="$logdir/server.stdin"
server_pid=''

mkdir -p "$logdir"
if [[ -e "$fifo" ]]; then echo "refusing existing stdin path: $fifo" >&2; exit 2; fi
mkfifo "$fifo"
# Keep both ends open in the parent so the asynchronous s_server inherits a
# real, non-EOF stdin instead of Bash's implicit /dev/null redirection.
exec 9<>"$fifo"

cleanup(){
  if [[ -n "$server_pid" ]]; then kill "$server_pid" 2>/dev/null || true; wait "$server_pid" 2>/dev/null || true; fi
  exec 9>&-
  rm -f "$fifo"
}
trap cleanup EXIT

shasum -a 256 "$(command -v "$openssl_bin")" "$cert" "$key" > "$logdir/inputs.sha256"
"$timeout_bin" 20s "$openssl_bin" s_server \
  -accept "127.0.0.1:$port" -cert "$cert" -key "$key" -naccept 1 \
  -alpn h2 -ign_eof -state -msg <&9 > "$logdir/server.log" 2>&1 &
server_pid=$!

ready=0
attempt=0
while [[ $attempt -lt 100 ]]; do
  if /usr/sbin/lsof -nP -iTCP:"$port" -sTCP:LISTEN >/dev/null 2>&1; then ready=1; break; fi
  if ! kill -0 "$server_pid" 2>/dev/null; then break; fi
  /bin/sleep 0.05
  attempt=$((attempt+1))
done
if [[ $ready -ne 1 ]]; then echo 'server_bind=failed' > "$logdir/result.txt"; cat "$logdir/server.log"; exit 20; fi

set +e
"$timeout_bin" 15s "$openssl_bin" s_client \
  -connect "127.0.0.1:$port" -servername grpc-tls.test -alpn h2 \
  -verify_hostname grpc-tls.test -verify_return_error -CAfile "$cert" \
  -brief -state -msg < /dev/null > "$logdir/client.log" 2>&1
client_rc=$?
wait "$server_pid"
server_rc=$?
server_pid=''
set -e
printf 'client_exit=%s server_exit=%s\n' "$client_rc" "$server_rc" > "$logdir/result.txt"
