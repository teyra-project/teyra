#!/bin/sh
# Start the aioquic WebTransport echo peer and run the live Veyra client tests.
#
# Usage:
#   tests/fixtures/webtransport/run_loopback.sh
#   VEYRA=build/veyra-dev PYTHON=.venv/bin/python tests/fixtures/webtransport/run_loopback.sh
#
# The peer uses a fresh self-signed ECDSA certificate for localhost and
# 127.0.0.1. The client trusts it only through its SHA-256 DER pin, the same
# value a browser receives in serverCertificateHashes. Temporary keys live in
# build/webtransport-live and are removed on exit.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
cd "$root"

veyra=${VEYRA:-"$root/build/veyra-dev"}
python=${PYTHON:-"$root/.venv/bin/python"}
work="$root/build/webtransport-live"
cert="$work/cert.pem"
key="$work/key.pem"
server_out="$work/server.out"
server_err="$work/server.err"

if [ ! -x "$veyra" ]; then
    echo "run_loopback: missing compiler: $veyra" >&2
    echo "run_loopback: VEYRA=/path/to/veyra $0" >&2
    exit 2
fi
if [ ! -x "$python" ]; then
    echo "run_loopback: missing Python environment: $python" >&2
    echo "run_loopback: python3 -m venv .venv && .venv/bin/pip install aioquic" >&2
    exit 2
fi
if ! "$python" -c 'import aioquic' 2>/dev/null; then
    echo "run_loopback: aioquic is not installed in $python" >&2
    echo "run_loopback: .venv/bin/pip install aioquic" >&2
    exit 2
fi

mkdir -p "$work"
rm -f "$cert" "$key" "$server_out" "$server_err"
openssl ecparam -name prime256v1 -genkey -noout -out "$key" >/dev/null 2>&1
openssl req -new -x509 -key "$key" -out "$cert" -days 14 -sha256 \
    -subj "/CN=localhost" \
    -addext "subjectAltName=DNS:localhost,IP:127.0.0.1" >/dev/null 2>&1

"$python" tests/fixtures/webtransport/echo_server.py \
    --cert "$cert" --key "$key" --host 127.0.0.1 --port 0 \
    >"$server_out" 2>"$server_err" &
server_pid=$!
cleanup() {
    kill "$server_pid" 2>/dev/null || true
    wait "$server_pid" 2>/dev/null || true
    rm -f "$cert" "$key"
}
trap cleanup EXIT INT TERM

port=""
pin=""
tries=0
while [ -z "$port" ]; do
    tries=$((tries + 1))
    if [ "$tries" -gt 100 ]; then
        echo "run_loopback: aioquic peer did not report a port" >&2
        cat "$server_err" >&2
        exit 1
    fi
    if [ -s "$server_out" ]; then
        port=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["port"])' "$server_out" 2>/dev/null || true)
        if [ -n "$port" ]; then
            pin=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["certificate_sha256"])' "$server_out")
        fi
    fi
    [ -n "$port" ] || sleep 0.1
done

echo "run_loopback: aioquic on 127.0.0.1:$port sha256=$pin"

VEYRA_WEBTRANSPORT_PORT="$port" VEYRA_WEBTRANSPORT_HASH="$pin" \
    "$veyra" test tests/webtransport_unit_test.ve tests/webtransport_loopback_test.ve --jobs 1
