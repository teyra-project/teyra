#!/bin/sh
# Build and run the Teyra WebTransport server, then exercise it with both the
# Teyra client tests and the aioquic client. Uses only loopback UDP and a
# temporary self-signed ECDSA certificate.
#
#   TEYRA=build/teyra-dev PYTHON=.venv/bin/python \
#       tests/fixtures/webtransport/run_server_loopback.sh
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
cd "$root"

teyra=${TEYRA:-"$root/build/teyra-dev"}
python=${PYTHON:-"$root/.venv/bin/python"}
work="$root/build/webtransport-server-live"
cert="$work/cert.pem"
key="$work/key.pem"
server_bin="$root/build/webtransport-server"
server_out="$work/server.out"
server_err="$work/server.err"

if [ ! -x "$teyra" ]; then
    echo "run_server_loopback: missing compiler: $teyra" >&2
    exit 2
fi
if [ ! -x "$python" ] || ! "$python" -c 'import aioquic' 2>/dev/null; then
    echo "run_server_loopback: missing Python aioquic environment: $python" >&2
    exit 2
fi

mkdir -p "$work"
rm -f "$cert" "$key" "$server_bin" "$server_out" "$server_err"
openssl ecparam -name prime256v1 -genkey -noout -out "$key" >/dev/null 2>&1
openssl req -new -x509 -key "$key" -out "$cert" -days 14 -sha256 \
    -subj "/CN=localhost" \
    -addext "subjectAltName=DNS:localhost,IP:127.0.0.1" >/dev/null 2>&1
pin=$(openssl x509 -in "$cert" -outform der | shasum -a 256 | awk '{print $1}')

"$teyra" build tests/fixtures/webtransport/teyra_server.te -o "$server_bin"

start_server() {
    port_file=$1
    max_streams=$2
    rm -f "$port_file"
    "$server_bin" --cert "$cert" --key "$key" --path /echo \
        --origin https://allowed.example --max-streams "$max_streams" \
        >"$port_file" 2>"$server_err" &
    server_pid=$!
    tries=0
    port=""
    while [ -z "$port" ]; do
        tries=$((tries + 1))
        if [ "$tries" -gt 100 ]; then
            echo "run_server_loopback: server did not report a port" >&2
            cat "$server_err" >&2
            exit 1
        fi
        if [ -s "$port_file" ]; then
            port=$(sed -n 's/^port=//p' "$port_file" | head -n 1)
        fi
        [ -n "$port" ] || sleep 0.1
    done
}

cleanup() {
    if [ -n "${server_pid:-}" ]; then
        kill "$server_pid" 2>/dev/null || true
        wait "$server_pid" 2>/dev/null || true
    fi
    rm -f "$cert" "$key"
}
trap cleanup EXIT INT TERM

start_server "$server_out" 32
echo "run_server_loopback: Teyra server on 127.0.0.1:$port sha256=$pin"

"$teyra" test tests/webtransport_server_unit_test.te --jobs 1 --memory-check
TEYRA_SERVER_PORT="$port" TEYRA_SERVER_HASH="$pin" \
    "$teyra" test tests/webtransport_server_loopback_test.te --jobs 1

"$python" tests/fixtures/webtransport/aioquic_client.py \
    --port "$port" --path /echo --origin https://allowed.example
"$python" tests/fixtures/webtransport/aioquic_client.py \
    --port "$port" --path /wrong --origin https://allowed.example --expect-status 404
"$python" tests/fixtures/webtransport/aioquic_client.py \
    --port "$port" --path /echo --origin https://evil.example --expect-status 403
"$python" tests/fixtures/webtransport/aioquic_client.py \
    --port "$port" --path /echo --origin https://allowed.example --close-code 7
"$python" tests/fixtures/webtransport/aioquic_client.py \
    --port "$port" --path /echo --method GET --expect-status 400

if "$python" tests/fixtures/webtransport/aioquic_client.py \
    --port "$port" --path /echo --origin https://allowed.example --alpn h2 --timeout 2 \
    >/dev/null 2>&1; then
    echo "run_server_loopback: wrong ALPN was accepted" >&2
    exit 1
fi
echo "run_server_loopback: wrong ALPN rejected"

kill "$server_pid" 2>/dev/null || true
wait "$server_pid" 2>/dev/null || true
server_pid=""
echo "run_server_loopback: server log"
sed -n '1,80p' "$server_out"
if [ -s "$server_err" ]; then
    echo "run_server_loopback: server stderr" >&2
    sed -n '1,80p' "$server_err" >&2
fi
