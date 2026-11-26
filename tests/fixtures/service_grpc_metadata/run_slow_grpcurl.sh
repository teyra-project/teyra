#!/bin/bash
set -euo pipefail
umask 077
export LC_ALL=C
unset HTTP_PROXY http_proxy HTTPS_PROXY https_proxy ALL_PROXY all_proxy
server=${1:?Teyra server executable}
grpcurl=${2:?pinned grpcurl executable}
pki=${3:?private fixture certificate directory}
schema=${4:?schema path}
out=${5:?new run directory}
for path in "$server" "$grpcurl" "$pki" "$schema" "$out"; do [[ "$path" == /* ]] || exit 64; done
mkdir "$out"
server_pid= watch_pid= reader_pid=
fifo="$out/watch.fifo"
cleanup(){
    for child in "$watch_pid" "$reader_pid" "$server_pid"; do
        if [[ -n "$child" ]]; then kill -TERM "$child" 2>/dev/null || true; wait "$child" 2>/dev/null || true; fi
    done
    rm -f -- "$fifo"
}
trap cleanup EXIT
trap 'exit 143' TERM HUP INT

timeout --kill-after=2 16 "$server" "$pki" "$schema" > "$out/server.log" 2>&1 &
server_pid=$!
port=
for attempt in {1..160}; do
    port=$(awk '/^ready [0-9]+$/ {print $2; exit}' "$out/server.log")
    if [[ -n "$port" ]]; then break; fi
    kill -0 "$server_pid" 2>/dev/null || break
    sleep .02
done
if [[ ! "$port" =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then cat "$out/server.log" >&2; exit 65; fi
target="127.0.0.1:$port"
printf '%s\n' "$target" > "$out/listener.txt"
common=(-authority localhost -cacert "$pki/ca.pem" -cert "$pki/approved.pem" -key "$pki/approved.key"
        -import-path "$(dirname "$schema")" -proto "$(basename "$schema")" -d '{"value":"cGluZw=="}')

# The reader opens the FIFO and waits for the release signal before reading.
# grpcurl can still run its HTTP/2 transport while the response callback waits on stdout.
mkfifo "$fifo"
(
    for attempt in {1..400}; do
        if [[ -e "$out/drain" ]]; then exec cat; fi
        sleep .025
    done
    exit 70
) < "$fifo" > "$out/watch.log" &
reader_pid=$!
GODEBUG=http2debug=2 timeout --kill-after=2 12 "$grpcurl" -v -max-time 10 "${common[@]}" \
    "$target" proof.Metadata/Watch > "$fifo" 2> "$out/watch-wire.log" &
watch_pid=$!
position(){
    awk -v event="$1" 'NF==3 && $1=="watch" && $2==event && $3~/^[0-9]+$/ {last=$3} END{print last+0}' "$out/server.log"
}
credit(){
    grep -Ec ': wrote WINDOW_UPDATE stream=1 ' "$out/watch-wire.log" || true
}
held=0
previous=0
for attempt in {1..24}; do
    kill -0 "$watch_pid" 2>/dev/null || break
    sent=$(position retired)
    if (( sent > 0 && sent < 8 && sent == previous && $(position queued) == sent+1 )); then
        held=$sent
        break
    fi
    previous=$sent
    sleep .1
done
if (( held == 0 )); then
    tail -n 24 "$out/server.log" "$out/watch-wire.log" >&2
    exit 66
fi
sleep .25
test "$(position retired)" -eq "$held"
test "$(position queued)" -eq "$((held+1))"
held_credit=$(credit)
printf 'watch held after %d writes with %d stream credit updates\n' "$held" "$held_credit" > "$out/progress.log"

if ! timeout --kill-after=1 5 "$grpcurl" -max-time 4 "${common[@]}" \
    "$target" proof.Metadata/Echo > "$out/echo.log" 2>&1; then
    cat "$out/echo.log" "$out/server.log" >&2
    exit 67
fi
grep -Eq '^[[:space:]]*"value": "cGluZw=="$' "$out/echo.log"
grep -Fx 'echo dispatched during pending watch output' "$out/server.log"
test "$(position retired)" -eq "$held"
test "$(position queued)" -eq "$((held+1))"
test "$(credit)" -eq "$held_credit"

: > "$out/drain"
if ! wait "$watch_pid"; then
    watch_pid=
    tail -n 24 "$out/watch-wire.log" "$out/server.log" >&2
    exit 68
fi
watch_pid=
wait "$reader_pid"
reader_pid=
if ! wait "$server_pid"; then
    server_pid=
    cat "$out/server.log" >&2
    exit 69
fi
server_pid=
after_credit=$(credit)
test "$after_credit" -gt "$held_credit"
test "$(position retired)" -eq 8
grep -E ': read HEADERS flags=END_STREAM\|END_HEADERS stream=1 ' "$out/watch-wire.log"
grep -F 'decoded hpack field header field "grpc-status" = "0"' "$out/watch-wire.log"
grep -Fx 'watch retired all bodies and credit' "$out/server.log"
grep -Fx 'watch and echo leases retired' "$out/server.log"
printf 'watch completed eight writes with %d stream credit updates\n' "$after_credit" >> "$out/progress.log"

for marker in A B C D E F G H; do
    head -c 60000 /dev/zero | tr '\000' "$marker" | base64 | tr -d '\r\n'
    printf '\n'
done > "$out/expected.txt"
sed -n 's/^[[:space:]]*"value": "\([^"]*\)"$/\1/p' "$out/watch.log" > "$out/response.txt"
cmp "$out/expected.txt" "$out/response.txt"
cat "$out/progress.log"
