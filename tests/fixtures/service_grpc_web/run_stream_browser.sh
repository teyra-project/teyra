#!/bin/bash
set -euo pipefail
umask 077
export LC_ALL=C
unset HTTP_PROXY http_proxy HTTPS_PROXY https_proxy ALL_PROXY all_proxy

gateway=${1:?stream gateway executable}
upstream=${2:?authenticated service executable}
chrome=${3:?headless Chrome executable}
bundle=${4:?released grpc-web 1.5.0 index.js}
schema=${5:?Metadata service schema}
pki=${6:?private browser and upstream fixture certificate directories}
out=${7:?new output directory}
ssl=${8:-openssl}
transport=${10:-h2}
browser_flags=(--disable-quic)
case "$transport" in
    h2) ;;
    http1) browser_flags+=(--disable-http2) ;;
    *) exit 64 ;;
esac
case "${9:-all}" in
    all) modes=(ok aborted cancel limit) ;;
    ok|aborted|cancel|limit) modes=("$9") ;;
    *) exit 64 ;;
esac
test "$(shasum -a 256 "$bundle" | cut -d' ' -f1)" = de214f3d40e1db2cde445a989a69256e5e4de961944a72510c5527f13e6b6900
spki=$("$ssl" x509 -in "$pki/browser/server.pem" -pubkey -noout |
    "$ssl" pkey -pubin -outform DER | "$ssl" dgst -sha256 -binary | "$ssl" base64 -A)
mkdir "$out"
gateway_pid= upstream_pid= profile=
cleanup() {
    for pid in "$gateway_pid" "$upstream_pid"; do
        if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
    done
    if [[ -n "$profile" ]]; then rm -rf -- "$profile"; fi
}
trap cleanup EXIT
trap 'exit 143' TERM HUP INT

await_port() {
    local file=$1 pid=$2 port= attempt
    for attempt in {1..160}; do
        port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$file")
        if [[ "$port" =~ ^[1-9][0-9]{0,4}$ ]] && (( port <= 65535 )); then
            printf '%s\n' "$port"
            return 0
        fi
        kill -0 "$pid" 2>/dev/null || break
        sleep .02
    done
    tail -n 20 "$file" >&2
    return 1
}

for mode in "${modes[@]}"; do
    result="$out/$mode"
    gate="$result/decoded-first"
    profile="$result/chrome-profile"
    mkdir "$result" "$profile"
    "$upstream" "$pki/upstream" "$schema" "$mode" "$gate" > "$result/upstream.log" 2>&1 &
    upstream_pid=$!
    service_port=$(await_port "$result/upstream.log" "$upstream_pid")
    "$gateway" "$pki" "$schema" "$mode" "$bundle" "$service_port" "$gate" > "$result/gateway.log" 2>&1 &
    gateway_pid=$!
    browser_port=$(await_port "$result/gateway.log" "$gateway_pid")
    timeout --kill-after=2 20 "$chrome" \
        --headless --disable-background-networking --disable-component-update --disable-default-apps \
        "${browser_flags[@]}" --disable-sync --no-first-run --no-default-browser-check --no-proxy-server \
        '--host-resolver-rules=MAP localhost 127.0.0.1, MAP * ~NOTFOUND' \
        "--ignore-certificate-errors-spki-list=$spki" \
        --user-data-dir="$profile" --virtual-time-budget=10000 --dump-dom \
        "https://localhost:$browser_port/" > "$result/dom.html" 2> "$result/browser.log"

    reset=0
    case "$mode" in
        cancel) expected='decoded one before cancel'; reset=1 ;;
        limit) expected='decoded one before release; messages=one status=limit' ;;
        *) expected="decoded one before release; messages=one,two status=$mode" ;;
    esac
    grep -Fxq "<pre id=\"receipt\">PASS $expected</pre>" "$result/dom.html"
    wait "$gateway_pid"
    gateway_pid=
    wait "$upstream_pid"
    upstream_pid=
    if [[ "$transport" == http1 ]]; then
        count=4
        if [[ "$mode" == ok ]]; then count=8; fi
        grep -Fxq "retired $mode protocol=http/1.1 opened=1 cancelled=$reset transports=$count" "$result/gateway.log"
    else
        grep -Fxq "browser retired $mode open=1 reset=$reset pending=false" "$result/gateway.log"
    fi
    grep -Fxq "released $mode active=0 producers=0 credited=11 pending=false" "$result/upstream.log"
    grep -Fxq 'service sent one before browser gate' "$result/upstream.log"
    if [[ "$mode" == cancel ]]; then
        test ! -e "$gate"
    else
        grep -Fxq 'decoded one' "$gate"
        grep -Fxq 'browser released gate after decoding one' "$result/upstream.log"
        grep -Fxq 'service sent two' "$result/upstream.log"
    fi
    rm -rf -- "$profile"
    profile=
    printf '%s\n' "$mode browser stream and upstream retirement passed"
done
