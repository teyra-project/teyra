#!/bin/bash
set -euo pipefail
umask 077
server=${1:?pinned grpc-go interop server with client CA}
client=${2:?Veyra mTLS bidi fixture}
pki=${3:?synthetic certificate directory}
out=${4:?new evidence directory}
mkdir "$out"
server_pid=
cleanup(){
    if [[ -n "$server_pid" ]]; then
        kill -TERM "$server_pid" 2>/dev/null || true
        wait "$server_pid" 2>/dev/null || true
        server_pid=
    fi
}
trap cleanup EXIT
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
fingerprint=$(od -An -tx1 -v "$pki/approved.sha256" | tr -d ' \n')
[[ "$fingerprint" =~ ^[[:xdigit:]]{64}$ ]]
for identity in anonymous rogue approved; do
    trace="$out/$identity.peer.log"
    GRPC_GO_LOG_SEVERITY_LEVEL=info GRPC_GO_LOG_VERBOSITY_LEVEL=2 GODEBUG=http2debug=2 \
        "$server" -port 0 -use_tls -tls_cert_file "$pki/server.pem" -tls_key_file "$pki/server.key" \
        -tls_client_ca "$pki/ca.pem" > "$trace" 2>&1 &
    server_pid=$!
    endpoint=
    for attempt in {1..160}; do
        endpoint=$(listeners || true)
        if [[ -n "$endpoint" ]]; then break; fi
        kill -0 "$server_pid" 2>/dev/null || break
        sleep .025
    done
    if [[ ! "$endpoint" =~ ^127\.0\.0\.1:([1-9][0-9]{0,4})$ ]]; then tail -n 24 "$trace" >&2; exit 1; fi
    port=${BASH_REMATCH[1]}
    test "$port" -le 65535
    printf '%s\n' "$endpoint" > "$trace.listener"
    if ! timeout --kill-after=1 6 "$client" "$pki" "$port" "$identity" > "$out/$identity.log" 2>&1; then
        tail -n 26 "$out/$identity.log" "$trace" >&2
        exit 1
    fi
    if [[ "$identity" == approved ]]; then
        grep -Fx 'mTLS bidi accepted approved client and drained typed exchange' "$out/$identity.log"
        grep -Fq "verified client leaf CN=approved sha256=$fingerprint" "$trace"
        grep -Fq 'header field ":path" = "/grpc.testing.TestService/FullDuplexCall"' "$trace"
        grep -Eq 'wrote HEADERS flags=END_STREAM.*stream=1' "$trace"
    else
        grep -Fx "mTLS bidi rejected $identity client" "$out/$identity.log"
        if grep -Eq '(verified client leaf|read HEADERS .*stream=1)' "$trace"; then
            tail -n 26 "$trace" >&2
            exit 1
        fi
        grep -Ei 'client did not provide a certificate|client didn.t provide a certificate|failed to verify certificate|certificate required|unknown authority' "$trace"
    fi
    cleanup
done
