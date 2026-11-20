#!/bin/bash
# Two/three owned processes. Fast and local durable profiles use the real Unix
# socket transport; the local crash case sends SIGKILL after the durable commit
# and before the reply is written.
set -eu
peer=${1:?peer binary}; output=${2:?output directory}
mkdir -p "$output"
pid=
path=
cleanup() {
    if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
    if [[ "$path" =~ ^/tmp/veyra-rpc\.[A-Za-z0-9]{6}/service\.sock$ ]]; then
        rm -f -- "$path"; rmdir -- "${path%/service.sock}" 2>/dev/null || true
    fi
}
trap cleanup EXIT
wait_ready() {
    local log=$1 tries=200
    for ((i=0;i<tries;i++)); do
        if test -f "$log" && IFS=' ' read -r tag ready_path < "$log" && [[ "$tag" == ready && -S "$ready_path" ]]; then path=$ready_path; return 0; fi
        kill -0 "$pid" 2>/dev/null || break
        sleep .02
    done
    cat "$log" >&2; return 1
}
run_benchmark() {
    local profile=$1 log="$output/$1-server.log"
    timeout --foreground --kill-after=3 60 "$peer" server "$profile" > "$log" 2>&1 & pid=$!
    wait_ready "$log"
    timeout --foreground --kill-after=3 60 "$peer" client "$path" "$profile" > "$output/$1-client.json" 2>&1
    wait "$pid"; pid=
    grep '^{' "$log" > "$output/$1-server.json"
    test ! -e "$path"
}
run_benchmark fast
DB="$output/local.db"
timeout --foreground --kill-after=3 90 "$peer" server local "$DB" > "$output/local-server.log" 2>&1 & pid=$!
wait_ready "$output/local-server.log"
timeout --foreground --kill-after=3 90 "$peer" client "$path" local > "$output/local-client.json" 2>&1
wait "$pid"; pid=
grep '^{' "$output/local-server.log" > "$output/local-server.json"

# Lost reply: the handler commits the reply, business edit and outbox event,
# then SIGKILLs the server before serveUnary can write the terminal frame.
CRASH_DB="$output/crash.db"
timeout --foreground --kill-after=3 15 "$peer" server local-drop "$CRASH_DB" > "$output/local-drop-server.log" 2>&1 & pid=$!
wait_ready "$output/local-drop-server.log"
timeout --foreground --kill-after=3 10 "$peer" client "$path" expect-lost > "$output/local-drop-client.log" 2>&1
drop_rc=0; wait "$pid" || drop_rc=$?; pid=
test "$drop_rc" = 137
grep -qx 'lost reply observed' "$output/local-drop-client.log"

timeout --foreground --kill-after=3 20 "$peer" server local-recover "$CRASH_DB" > "$output/local-recover-server.log" 2>&1 & pid=$!
wait_ready "$output/local-recover-server.log"
timeout --foreground --kill-after=3 15 "$peer" client "$path" recover > "$output/local-recover-client.log" 2>&1
wait "$pid"; pid=
grep -qx 'lost reply replayed once' "$output/local-recover-client.log"

"$peer" inspect "$CRASH_DB" > "$output/local-inspect.json" 2>&1
grep -qx '{"phase":"inspect","revision":1,"outbox":1}' "$output/local-inspect.json"
printf '{"status":"passed","profiles":["fast","local"],"samples_each":64,"lost_reply_sigkill":1,"recovered_reply":1,"business_revision":1,"outbox_event":1}\n' > "$output/report.json"
cat "$output/report.json"
