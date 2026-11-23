#!/bin/bash
# Two independent service processes plus one deployment client.
set -eu
peer=${1:?peer binary}; output=${2:?output directory}
mkdir -p "$output"
tmp_root=${TMPDIR:-/tmp};tmp_root=${tmp_root%/}
owned=$(mktemp -d "$tmp_root/veyra-deployment.XXXXXX");chmod 700 "$owned"
echo "$owned" > "$output/owned.path"
pids=
cleanup(){
    for pid in $pids;do kill -TERM "$pid" 2>/dev/null || true;wait "$pid" 2>/dev/null || true;done
    rm -f -- "$owned/echo.sock" "$owned/audit.sock"
    rmdir -- "$owned" 2>/dev/null || true
}
trap cleanup EXIT
wait_ready(){ local log=$1 tries=300;for ((i=0;i<tries;i++));do if test -f "$log" && grep -qx ready "$log";then return 0;fi;sleep .02;done;cat "$log" >&2;return 1; }
"$peer" server "$owned/echo.sock" Echo > "$output/echo.log" 2>&1 & echo_pid=$!;pids="$pids $echo_pid"
"$peer" server "$owned/audit.sock" Audit > "$output/audit.log" 2>&1 & audit_pid=$!;pids="$pids $audit_pid"
wait_ready "$output/echo.log"
wait_ready "$output/audit.log"
"$peer" client "$owned/echo.sock" "$owned/audit.sock" > "$output/client.log" 2>&1
wait "$echo_pid";wait "$audit_pid";pids=
grep -qx 'independent services, exact versions and restart passed' "$output/client.log"
rm -f -- "$owned/echo.sock" "$owned/audit.sock"
test ! -e "$owned/echo.sock"
test ! -e "$owned/audit.sock"
printf '{"status":"passed","services":2,"deployments":2,"roundtrips":4,"independent_stop":true,"restart":true}\n' > "$output/report.json"
cat "$output/report.json"
