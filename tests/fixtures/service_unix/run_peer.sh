#!/bin/bash
set -eu

peer=${1:?peer binary}
output=${2:?output directory}
mkdir -p "$output"
pid=
path=
cleanup() {
    if test -n "$pid"; then
        kill -TERM "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
    # The server normally removes both paths. Clean up its exact test endpoint
    # after an abnormal exit, leaving any unrelated directory entries intact.
    if [[ "$path" =~ ^/tmp/teyra-rpc\.[A-Za-z0-9]{6}/service\.sock$ ]]; then
        rm -f -- "$path"
        rmdir -- "${path%/service.sock}" 2>/dev/null || true
    fi
}
trap cleanup EXIT

: > "$output/server.log"
timeout --foreground --kill-after=2 8 "$peer" server > "$output/server.log" 2>&1 &
pid=$!
ready=0
for attempt in {1..100}; do
    if IFS= read -r path < "$output/server.log" &&
        [[ "$path" =~ ^/tmp/teyra-rpc\.[A-Za-z0-9]{6}/service\.sock$ ]] && test -S "$path"; then
        ready=1
        break
    fi
    kill -0 "$pid" 2>/dev/null || break
    sleep .02
done
if test "$ready" != 1; then cat "$output/server.log" >&2; exit 1; fi

timeout --foreground --kill-after=2 6 "$peer" client "$path" > "$output/client.log" 2>&1
wait "$pid"
pid=
test ! -e "$path"
test ! -e "${path%/service.sock}"
cat "$output/server.log" "$output/client.log"
