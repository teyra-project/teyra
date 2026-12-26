#!/bin/sh
# Local WebSocket clients and portable async API gate.
# Usage: tools/gates/websocket_wss_client.sh <compiler> <output-directory>
set -eu

ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
COMPILER=${1:-$ROOT/build/teyra-wss-client}
OUT=${2:-$ROOT/build/websocket-wss-client-gate}
OPENSSL_LIB=${OPENSSL_LIB:-/opt/homebrew/opt/openssl@3/lib}

case "$COMPILER" in
    /*) ;;
    *) COMPILER="$ROOT/$COMPILER" ;;
esac
case "$OUT" in
    /*) ;;
    *) OUT="$ROOT/$OUT" ;;
esac
mkdir -p "$OUT"
cd "$ROOT"

export DYLD_LIBRARY_PATH="$OPENSSL_LIB${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}"

cleanup() {
    for pid in ${WSS_PEER_PID:-} ${WS_PEER_PID:-} ${WS_DEADLINE_PEER_PID:-}; do
        kill "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    done
}
trap cleanup EXIT INT TERM

wait_ready() {
    log=$1
    attempts=0
    while [ "$attempts" -lt 300 ]; do
        if grep -q '^READY' "$log" 2>/dev/null; then
            return 0
        fi
        sleep 0.1
        attempts=$((attempts + 1))
    done
    echo "peer did not become ready: $log" >&2
    cat "$log" >&2 || true
    return 1
}

echo "== build WSS peer"
"$COMPILER" build tests/fixtures/websocket_wss_peer.te --release -o "$OUT/wss-peer"

echo "== WSS URL validation and limits"
"$COMPILER" test tests/websocket_client_test.te --release --jobs 1

echo "== WSS provider absent"
env -u DYLD_LIBRARY_PATH -u DYLD_FALLBACK_LIBRARY_PATH -u DYLD_FRAMEWORK_PATH \
    "$COMPILER" test tests/websocket_wss_provider_test.te --release --jobs 1

echo "== WSS live peer"
"$OUT/wss-peer" tests/fixtures/tls/localhost.pem tests/fixtures/tls/localhost-key.pem \
    tests/fixtures/tls/otherhost.pem tests/fixtures/tls/otherhost-key.pem > "$OUT/wss-peer.log" 2>&1 &
WSS_PEER_PID=$!
wait_ready "$OUT/wss-peer.log"
TEYRA_WSS_CLIENT_FIXTURE=wss-local-57885 \
    "$COMPILER" test tests/websocket_wss_client_test.te --release --jobs 1 --memory-check
wait "$WSS_PEER_PID"
WSS_PEER_PID=
cat "$OUT/wss-peer.log"

echo "== WSS cross-target source checks"
for target in x86_64-pc-windows-msvc aarch64-pc-windows-msvc \
    aarch64-apple-ios15.0 aarch64-apple-ios15.0-simulator x86_64-apple-ios15.0-simulator \
    aarch64-linux-android33 x86_64-linux-android33; do
    echo "   $target"
    "$COMPILER" check tests/fixtures/websocket_wss_cross_target_check.te --target "$target"
    "$COMPILER" check tests/fixtures/websocket_async_portable.te --target "$target"
done
for target in x86_64-pc-windows-msvc aarch64-pc-windows-msvc; do
    echo "   $target connectWebSocketTls"
    "$COMPILER" check tests/fixtures/websocket_wss_windows_tls_check.te --target "$target"
done

echo "== plaintext WS regression"
"$COMPILER" build tests/fixtures/websocket_client_peer.te --release -o "$OUT/ws-peer"
"$COMPILER" build tests/fixtures/websocket_client_runner.te --release -o "$OUT/ws-client"
"$OUT/ws-peer" > "$OUT/ws-peer.log" 2>&1 &
WS_PEER_PID=$!
wait_ready "$OUT/ws-peer.log"
"$OUT/ws-client"
wait "$WS_PEER_PID"
WS_PEER_PID=
grep -q '^PEER_OK' "$OUT/ws-peer.log"

echo "== plaintext WS deadline/frame regression"
"$COMPILER" build tests/fixtures/websocket_deadline_peer.te --release -o "$OUT/ws-deadline-peer"
"$OUT/ws-deadline-peer" > "$OUT/ws-deadline-peer.log" 2>&1 &
WS_DEADLINE_PEER_PID=$!
wait_ready "$OUT/ws-deadline-peer.log"
TEYRA_STRONG14_WS_FIXTURE=owned-deadline-57884 \
    "$COMPILER" test tests/websocket_deadline_live_test.te --release --jobs 1
wait "$WS_DEADLINE_PEER_PID"
WS_DEADLINE_PEER_PID=
grep -q '^PEER_OK' "$OUT/ws-deadline-peer.log"

echo "websocket client gate passed"
