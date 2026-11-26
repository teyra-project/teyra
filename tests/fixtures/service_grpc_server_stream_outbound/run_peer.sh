#!/bin/bash
set -euo pipefail
umask 077
server=${1:?pinned grpc-go interop server}
client=${2:?Teyra TLS server-stream fixture}
pki=${3:?synthetic server certificate directory}
out=${4:?new evidence directory}
mkdir "$out" "$out/client-trust"
cp "$pki/"{ca.pem,rogue-ca.pem} "$out/client-trust"
server_pid=
client_pid=
retire(){
    if [[ -n "$client_pid" ]]; then
        kill -TERM "$client_pid" 2>/dev/null || true
        wait "$client_pid" 2>/dev/null || true
        client_pid=
    fi
    if [[ -n "$server_pid" ]]; then
        kill -TERM "$server_pid" 2>/dev/null || true
        wait "$server_pid" 2>/dev/null || true
        server_pid=
    fi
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

started(){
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
    if grep -Eq "$1" "$2"; then
        grep -E "$1" "$2" >&2
        return 1
    fi
}

for mode in ordered remote-status cancel deadline limit shape open-cancel trust empty; do
    trace="$out/$mode.peer.log"
    gate="$out/$mode.resume"
    started "$trace"
    timeout --kill-after=1 9 "$client" "$out/client-trust" "$port" "$mode" "$gate" > "$out/$mode.log" 2>&1 &
    client_pid=$!
    if [[ "$mode" == ordered ]]; then
        await_frame 'wrote HEADERS flags=END_HEADERS stream=1 ' "$trace"
        sleep .10
        absent '(read WINDOW_UPDATE .*stream=1 |wrote HEADERS flags=END_STREAM.*stream=1 )' "$trace"
        printf '%s\n' 'held application pulls with zero stream credit and incomplete gRPC response' >> "$out/credit.log"
        touch "$gate"
        await_frame 'read WINDOW_UPDATE .*stream=1 .*incr=45013$' "$trace"
        sleep .10
        test "$(grep -Ec 'read WINDOW_UPDATE .*stream=1 ' "$trace")" = 1
        absent 'wrote HEADERS flags=END_STREAM.*stream=1 ' "$trace"
        printf '%s\n' 'first application pull released exactly 45013 bytes of stream credit' >> "$out/credit.log"
        touch "$gate-continue"
        await_frame 'read WINDOW_UPDATE .*stream=1 .*incr=43013$' "$trace"
        printf '%s\n' 'second application pull released exactly 43013 bytes of stream credit' >> "$out/credit.log"
    fi
    if ! wait "$client_pid"; then
        tail -n 30 "$out/$mode.log" "$trace" >&2
        exit 1
    fi
    client_pid=
    case "$mode" in
        shape)
            grep -Fx 'outbound stream rejected bidi method and retired TLS' "$out/$mode.log"
            absent 'read HEADERS .*stream=1 ' "$trace"
            ;;
        open-cancel)
            grep -Fx 'outbound stream retired cancelled opening before request' "$out/$mode.log"
            absent 'read HEADERS .*stream=1 ' "$trace"
            ;;
        trust)
            grep -Fx 'outbound stream rejected untrusted server' "$out/$mode.log"
            absent 'read HEADERS .*stream=1 ' "$trace"
            ;;
        *)
            grep -Fx "outbound stream $mode terminal and TLS drain matched" "$out/$mode.log"
            if [[ "$mode" == remote-status ]]; then method=UnimplementedStream; else method=StreamingOutputCall; fi
            grep -Fq "header field \":path\" = \"/grpc.testing.TestService/$method\"" "$trace"
            grep -Fq 'header field "grpc-timeout" = "' "$trace"
            if [[ "$mode" == cancel ]]; then
                await_frame 'read RST_STREAM .*stream=1 .*ErrCode=CANCEL' "$trace"
            fi
            ;;
    esac
    retire
done
