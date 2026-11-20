#!/bin/bash
set -euo pipefail
umask 077
export LC_ALL=C
unset HTTP_PROXY http_proxy HTTPS_PROXY https_proxy ALL_PROXY all_proxy

gateway=${1:?gateway executable}
upstream=${2:?ordinary gRPC peer executable}
chrome=${3:?headless Chrome executable}
bundle=${4:?released grpc-web 1.5.0 index.js}
schema=${5:?existing Metadata service schema}
pki=${6:?private fixture certificates}
out=${7:?new output directory}
selection=${8:-all}
case "$selection" in all|ok|aborted|cors|allowed|denied|text|text-ok|text-aborted|text-cors|text-allowed|text-denied) ;;
    *) exit 64 ;; esac
test "$(shasum -a 256 "$bundle" | cut -d' ' -f1)" = de214f3d40e1db2cde445a989a69256e5e4de961944a72510c5527f13e6b6900
mkdir "$out"
upstream_pid= gateway_pid= profile=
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

run_case() {
    local mode=$1 peer_mode=browser-ok expected upstream_port=0 web_port
    case "$mode" in
        ok) expected='OK controls=415,406,400,415,413' ;;
        aborted) peer_mode=error-binary; expected='ABORTED controls=415,406,400,415,413' ;;
        allowed) expected='cross-origin Echo 400 413 header denied' ;;
        denied) peer_mode=; expected='origin denied' ;;
        text-ok) expected='text OK controls=400,400,400,413,413,415' ;;
        text-aborted) peer_mode=error-binary; expected='text ABORTED controls=400,400,400,413,413,415' ;;
        text-allowed) expected='cross-origin text Echo 400 413 header denied' ;;
        text-denied) peer_mode=; expected='text origin denied' ;;
    esac
    local result="$out/$mode"
    mkdir "$result" "$result/chrome-profile"
    profile="$result/chrome-profile"
    if [[ -n "$peer_mode" ]]; then
        "$upstream" "$pki" "$schema" "$peer_mode" > "$result/upstream.log" 2>&1 &
        upstream_pid=$!
        upstream_port=$(await_port "$result/upstream.log" "$upstream_pid")
    fi
    "$gateway" "$pki" "$schema" "$mode" "$bundle" "$upstream_port" > "$result/gateway.log" 2>&1 &
    gateway_pid=$!
    web_port=$(await_port "$result/gateway.log" "$gateway_pid")

    timeout --kill-after=2 20 "$chrome" \
        --headless --disable-background-networking --disable-component-update --disable-default-apps \
        --disable-sync --no-first-run --no-default-browser-check --no-proxy-server \
        '--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1' \
        --user-data-dir="$profile" --virtual-time-budget=10000 --dump-dom \
        "http://127.0.0.1:$web_port/" > "$result/dom.html" 2> "$result/browser.log"
    grep -Fxq "<pre id=\"receipt\">PASS $expected</pre>" "$result/dom.html"
    if ! wait "$gateway_pid"; then gateway_pid=; cat "$result/gateway.log" >&2; return 1; fi
    gateway_pid=
    if [[ -n "$upstream_pid" ]]; then
        if ! wait "$upstream_pid"; then upstream_pid=; cat "$result/upstream.log" >&2; return 1; fi
        upstream_pid=
        grep -Fxq "released $peer_mode 1" "$result/upstream.log"
    fi
    case "$mode" in
        allowed|text-allowed)
            grep -Fxq 'allowed preflight, one upstream call, two bounded POSTs and one denied header retired' "$result/gateway.log"
            printf '%s\n' 'Chrome admitted one cross-origin Echo and two bounded controls after preflight'
            ;;
        denied|text-denied)
            grep -Fxq 'denied origin retired before POST and upstream' "$result/gateway.log"
            printf '%s\n' 'Chrome denied origin at preflight and forwarded zero requests'
            ;;
        text-ok|text-aborted)
            grep -Fxq 'browser sent one checked unary request upstream' "$result/gateway.log"
            printf '%s\n' "$mode browser unary and six text controls passed"
            ;;
        *)
            grep -Fxq 'browser sent one checked unary request upstream' "$result/gateway.log"
            printf '%s\n' "$mode browser unary and five bounded HTTP controls passed"
            ;;
    esac
    rm -rf -- "$profile"
    profile=
}

case "$selection" in
    all) run_case ok; run_case aborted ;;
    cors) run_case allowed; run_case denied ;;
    text) run_case text-ok; run_case text-aborted ;;
    text-cors) run_case text-allowed; run_case text-denied ;;
    *) run_case "$selection" ;;
esac
