#!/bin/bash
set -euo pipefail
umask 077
export LC_ALL=C
unset HTTP_PROXY http_proxy HTTPS_PROXY https_proxy ALL_PROXY all_proxy

gateway=${1:?cross-origin gateway executable}
upstream=${2:?authenticated service executable}
chrome=${3:?headless Chrome executable}
bundle=${4:?released grpc-web 1.5.0 index.js}
schema=${5:?Metadata service schema}
pki=${6:?private browser and upstream fixture certificate directories}
out=${7:?new output directory}
checker=${8:?built Veyra trace checker}
ssl=${9:-openssl}
scenario=${10:-all}
transport=${11:-h2}
browser_flags=(--disable-quic)
case "$transport" in
    h2) ;;
    http1) browser_flags+=(--disable-http2) ;;
    *) exit 64 ;;
esac
case "$scenario" in
    all) modes=(allowed denied cancel) ;;
    allowed|denied|cancel|baseline) modes=("$scenario") ;;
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
    local file=$1 pid=$2 key=$3 port=
    for attempt in {1..160}; do
        port=$(awk -v key="$key" '$1 == key && $2 ~ /^[0-9]+$/ {print $2; exit}' "$file")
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
    service_mode= service_port=0 forwarded=0 reset=0 siblings=0
    case "$mode" in
        allowed) service_mode=ok; forwarded=1; expected='PASS cross-origin one before release, then two OK, header denied, 400' ;;
        denied) expected='PASS denied origin, zero messages' ;;
        cancel) service_mode=cancel; forwarded=1; reset=1; siblings=1; expected='PASS cross-origin one, cancelled, sibling 204' ;;
        baseline) expected='BASELINE cross-origin client decoded zero messages' ;;
    esac
    result="$out/$mode"
    gate="$result/decoded-first"
    profile="$result/chrome-profile"
    mkdir "$result" "$profile"
    if [[ -n "$service_mode" ]]; then
        "$upstream" "$pki/upstream" "$schema" "$service_mode" "$gate" > "$result/upstream.log" 2>&1 &
        upstream_pid=$!
        service_port=$(await_port "$result/upstream.log" "$upstream_pid" ready)
    fi
    gateway_mode="$mode"
    if [[ "$transport" == http1 ]]; then gateway_mode="origins-$mode"; fi
    "$gateway" "$pki" "$schema" "$gateway_mode" "$bundle" "$service_port" "$gate" > "$result/gateway.log" 2>&1 &
    gateway_pid=$!
    page_port=$(await_port "$result/gateway.log" "$gateway_pid" ready)
    gateway_port=$(await_port "$result/gateway.log" "$gateway_pid" gateway)
    test "$page_port" != "$gateway_port"
    timeout --kill-after=2 20 "$chrome" \
        --headless --disable-background-networking --disable-component-update --disable-default-apps \
        "${browser_flags[@]}" --disable-sync --no-first-run --no-default-browser-check --no-proxy-server \
        '--host-resolver-rules=MAP localhost 127.0.0.1, MAP * ~NOTFOUND' \
        "--ignore-certificate-errors-spki-list=$spki" --log-net-log="$result/netlog.json" \
        --user-data-dir="$profile" --virtual-time-budget=10000 --dump-dom \
        "https://localhost:$page_port/" > "$result/dom.html" 2> "$result/browser.log"
    grep -Fxq "<pre id=\"receipt\">$expected</pre>" "$result/dom.html"
    wait "$gateway_pid"
    gateway_pid=
    if [[ "$transport" == http1 ]]; then
        grep -Fxq "retired $mode protocol=http/1.1 opened=$forwarded cancelled=$reset" "$result/gateway.log"
    else
        grep -Fxq "forwarded=$forwarded reset=$reset siblings=$siblings pending=false" "$result/gateway.log"
    fi
    if [[ -n "$upstream_pid" ]]; then
        wait "$upstream_pid"
        upstream_pid=
        grep -Fxq "released $service_mode active=0 producers=0 credited=11 pending=false" "$result/upstream.log"
        grep -Fxq 'service sent one before browser gate' "$result/upstream.log"
    fi
    if [[ "$mode" == allowed ]]; then
        grep -Fxq 'decoded one' "$gate"
        grep -Fxq 'browser released gate after decoding one' "$result/upstream.log"
        grep -Fxq 'service sent two' "$result/upstream.log"
    else
        test ! -e "$gate"
    fi
    if [[ "$transport" == http1 ]]; then
        "$checker" "$result/netlog.json" "$page_port" "$gateway_port" "$mode" http1 > "$result/wire.json"
    else
        "$checker" "$result/netlog.json" "$page_port" "$gateway_port" "$mode" > "$result/wire.json"
    fi
    rm -- "$result/netlog.json"
    rm -rf -- "$profile"
    profile=
    printf '%s\n' "$mode browser cross-origin transport and retirement passed"
done
