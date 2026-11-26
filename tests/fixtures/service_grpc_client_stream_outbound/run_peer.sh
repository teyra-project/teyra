#!/bin/bash
set -euo pipefail
umask 077
server=${1:?pinned grpc-go interop server}
client=${2:?Teyra TLS upload fixture}
pki=${3:?synthetic certificate directory}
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
absent(){
    if grep -Eq "$1" "$2"; then grep -E "$1" "$2" >&2; return 1; fi
}

for mode in aggregate empty limit response-limit early cancel cancel-send deadline shape membership open-cancel trust; do
    trace="$out/$mode.peer.log"
    gate="$out/$mode.resume"
    result="$out/$mode.log"
    start "$trace"
    timeout --kill-after=1 9 "$client" "$out/client-trust" "$port" "$mode" "$gate" > "$result" 2>&1 &
    client_pid=$!
    if [[ "$mode" == aggregate ]]; then
        for attempt in {1..160}; do
            if [[ -f "$gate.written" ]]; then break; fi
            kill -0 "$client_pid" 2>/dev/null || break
            sleep .025
        done
        if [[ ! -f "$gate.written" ]]; then tail -n 28 "$result" "$trace" >&2; exit 1; fi
        grep -Eq 'wrote WINDOW_UPDATE .*stream=1 .*incr=[1-9]' "$trace"
        sleep .10
        absent 'wrote HEADERS flags=END_STREAM.*stream=1 ' "$trace"
        printf '%s\n' 'peer restored upload credit while three sends retired and the request remained open' > "$out/credit.log"
        touch "$gate"
    fi
    if ! wait "$client_pid"; then
        tail -n 28 "$result" "$trace" >&2
        exit 1
    fi
    client_pid=
    case "$mode" in
        shape|membership)
            grep -Fx "outbound upload rejected $mode before request" "$result"
            absent 'read HEADERS .*stream=1 ' "$trace"
            ;;
        open-cancel)
            grep -Fx 'outbound upload retired cancelled opening before request' "$result"
            absent 'read HEADERS .*stream=1 ' "$trace"
            ;;
        trust)
            grep -Fx 'outbound upload rejected untrusted server' "$result"
            absent 'read HEADERS .*stream=1 ' "$trace"
            ;;
        *)
            grep -Fx "outbound upload $mode terminal and TLS drain matched" "$result"
            if [[ "$mode" == early ]]; then method=UnimplementedUpload; else method=StreamingInputCall; fi
            grep -Fq "header field \":path\" = \"/grpc.testing.TestService/$method\"" "$trace"
            grep -Fq 'header field "grpc-timeout" = "' "$trace"
            if [[ "$mode" == cancel ]]; then
                grep -Eq 'read RST_STREAM .*stream=1 .*ErrCode=CANCEL' "$trace"
            fi
            ;;
    esac
    retire
done
