#!/bin/bash
set -euo pipefail
umask 077
server=${1:?pinned grpc-go interop server}
client=${2:?Veyra outbound bidi fixture}
pki=${3:?synthetic certificate directory}
out=${4:?new evidence directory}
mkdir "$out" "$out/client-trust"
cp "$pki/"{ca.pem,rogue-ca.pem} "$out/client-trust"
server_pid=
client_pid=
retire(){
    for pid in "$client_pid" "$server_pid"; do
        if [[ -n "$pid" ]]; then
            kill -TERM "$pid" 2>/dev/null || true
            wait "$pid" 2>/dev/null || true
        fi
    done
    client_pid=
    server_pid=
}
trap retire EXIT
trap 'exit 143' TERM HUP INT
case $(uname -s) in
    Darwin)
        listeners(){ /usr/sbin/lsof -nP -a -p "$server_pid" -iTCP -sTCP:LISTEN -Fn 2>/dev/null | sed -n 's/^n//p'; }
        ;;
    Linux)
        listeners(){ ss -H -lntp | awk -v peer="pid=$server_pid," 'index($0,peer) {print $4}'; }
        ;;
    *) exit 65;;
esac
start(){
    local trace=$1 endpoint= attempt
    GRPC_GO_LOG_SEVERITY_LEVEL=info GRPC_GO_LOG_VERBOSITY_LEVEL=2 GODEBUG=http2debug=2 \
        "$server" -port 0 -use_tls -tls_cert_file "$pki/server.pem" -tls_key_file "$pki/server.key" > "$trace" 2>&1 &
    server_pid=$!
    for attempt in {1..160}; do
        endpoint=$(listeners || true)
        if [[ -n "$endpoint" ]]; then break; fi
        kill -0 "$server_pid" 2>/dev/null || break
        sleep .025
    done
    if [[ ! "$endpoint" =~ ^127\.0\.0\.1:([1-9][0-9]{0,4})$ ]]; then
        tail -n 25 "$trace" >&2
        return 1
    fi
    printf '%s\n' "$endpoint" > "$trace.listener"
    port=${BASH_REMATCH[1]}
    test "$port" -le 65535
}
await_frame(){
    local pattern=$1 trace=$2 attempt
    for attempt in {1..160}; do
        if grep -Eq "$pattern" "$trace"; then return 0; fi
        kill -0 "$server_pid" 2>/dev/null || break
        sleep .025
    done
    tail -n 25 "$trace" >&2
    return 1
}
absent(){
    if grep -Eq "$1" "$2"; then grep -E "$1" "$2" >&2; return 1; fi
}
stream_credit='read WINDOW_UPDATE .*stream=1 '
for mode in interleave credit early cancel deadline request-limit response-limit invalid-metadata shape open-cancel trust; do
    trace="$out/$mode.peer.log"
    gate="$out/$mode.resume"
    result="$out/$mode.log"
    start "$trace"
    timeout --kill-after=1 9 "$client" "$out/client-trust" "$port" "$mode" "$gate" > "$result" 2>&1 &
    client_pid=$!
    if [[ "$mode" == credit ]]; then
        for attempt in {1..160}; do
            if [[ -f "$gate.written" ]]; then break; fi
            kill -0 "$client_pid" 2>/dev/null || break
            sleep .025
        done
        if [[ ! -f "$gate.written" ]]; then tail -n 28 "$result" "$trace" >&2; exit 1; fi
        await_frame 'read WINDOW_UPDATE .*\(conn\) incr=[1-9]' "$trace"
        sleep .10
        absent "$stream_credit" "$trace"
        printf '%s\n' 'duplex input pump returned connection credit while application stream credit stayed at zero' > "$out/window.log"
        touch "$gate"
        await_frame "$stream_credit.*incr=45013$" "$trace"
        sleep .10
        test "$(grep -Ec "$stream_credit" "$trace")" = 1
        printf '%s\n' 'first duplex pull returned exactly 45013 stream bytes' >> "$out/window.log"
        touch "$gate-continue"
        await_frame "$stream_credit.*incr=43013$" "$trace"
        printf '%s\n' 'second duplex pull returned exactly 43013 stream bytes' >> "$out/window.log"
    fi
    if ! wait "$client_pid"; then
        tail -n 28 "$result" "$trace" >&2
        exit 1
    fi
    client_pid=
    case "$mode" in
        invalid-metadata|shape)
            grep -Fx "outbound bidi rejected $mode before request" "$result"
            absent 'read HEADERS .*stream=1 ' "$trace"
            ;;
        open-cancel)
            grep -Fx 'outbound bidi retired cancelled opening before request' "$result"
            absent 'read HEADERS .*stream=1 ' "$trace"
            ;;
        trust)
            grep -Fx 'outbound bidi rejected untrusted server' "$result"
            absent 'read HEADERS .*stream=1 ' "$trace"
            ;;
        *)
            grep -Fx "outbound bidi $mode terminal and TLS drain matched" "$result"
            grep -Fq 'header field ":path" = "/grpc.testing.TestService/FullDuplexCall"' "$trace"
            grep -Fq 'header field "grpc-timeout" = "' "$trace"
            grep -Fq 'header field "x-grpc-test-echo-trailing-bin" = "AAEC"' "$trace"
            if [[ "$mode" == interleave ]]; then
                grep -Eq 'wrote WINDOW_UPDATE .*stream=1 .*incr=[1-9]' "$trace"
            fi
            if [[ "$mode" == cancel ]]; then
                await_frame 'read RST_STREAM .*stream=1 .*ErrCode=CANCEL' "$trace"
            fi
            ;;
    esac
    retire
done
