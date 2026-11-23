#!/bin/bash
# Three owned physical PostgreSQL nodes for the replicated service profile.
# No production credentials or servers are used.
set -eu
peer=${1:?peer binary}; output=${2:?output directory}
pg=${PG_BIN:-/opt/homebrew/opt/postgresql@16/bin}
export DYLD_LIBRARY_PATH=${PG_LIB:-/opt/homebrew/opt/postgresql@16/lib}
mkdir -p "$output"
tmp_root=${TMPDIR:-/tmp};tmp_root=${tmp_root%/}
cluster=$(mktemp -d "$tmp_root/veyra-replicated.XXXXXX");chmod 700 "$cluster"
pid=
cleanup(){
    local result=$? stopped=true
    trap - EXIT
    set +e
    if test -n "$pid";then kill -TERM "$pid" 2>/dev/null || true;wait "$pid" 2>/dev/null || true;fi
    for node in s2 s1 primary;do if test -f "$cluster/$node/postmaster.pid";then "$pg/pg_ctl" -D "$cluster/$node" -m immediate -w -t 10 stop >> "$output/cleanup.log" 2>&1 || stopped=false;fi;done
    if test "$stopped" = true;then case "$cluster" in "$tmp_root"/veyra-replicated.??????) rm -rf -- "$cluster";;esac;fi
    printf '{"cleanup_complete":%s,"owned_path":"%s"}\n' "$stopped" "$cluster" > "$output/cleanup.json"
    if test "$stopped" != true;then result=86;fi
    exit "$result"
}
trap cleanup EXIT
port=$((59000+($$%500)*3));first=$((port+1));second=$((port+2))
printf '{"primary":%s,"first":%s,"second":%s}\n' "$port" "$first" "$second" > "$output/ports.json"
export PGHOST=127.0.0.1 PGUSER=veyra PGDATABASE=postgres PGCONNECT_TIMEOUT=2
"$pg/initdb" -D "$cluster/primary" -U veyra -A trust --no-locale > "$output/init.log" 2>&1
base="-h 127.0.0.1 -c unix_socket_directories= -c shared_buffers=16MB -c max_connections=32 -c max_wal_senders=8 -c wal_keep_size=64MB -c fsync=on -c full_page_writes=on -c wal_level=replica"
"$pg/pg_ctl" -D "$cluster/primary" -w -t 15 -l "$output/primary.log" -o "$base -p $port" start
for spec in s1:$first:veyra_s1 s2:$second:veyra_s2;do
 IFS=: read -r node listen app <<< "$spec"
 "$pg/pg_basebackup" -h 127.0.0.1 -p "$port" -U veyra -D "$cluster/$node" -X stream -R > "$output/$node-backup.log" 2>&1
 printf "primary_conninfo = 'host=127.0.0.1 port=%s user=veyra application_name=%s'\nwal_receiver_status_interval='100ms'\n" "$port" "$app" >> "$cluster/$node/postgresql.auto.conf"
 "$pg/pg_ctl" -D "$cluster/$node" -w -t 15 -l "$output/$node.log" -o "$base -p $listen" start
done
sql(){ "$pg/psql" -X -v ON_ERROR_STOP=1 -h 127.0.0.1 -p "$1" -Atc "$2"; }
sql_db(){ "$pg/psql" -X -v ON_ERROR_STOP=1 -h 127.0.0.1 -p "$1" -d "$2" -Atc "$3"; }
wait_members(){ local count=$1;for attempt in {1..200};do if test "$(sql "$port" "SELECT count(*) FROM pg_stat_replication WHERE application_name IN ('veyra_s1','veyra_s2') AND state='streaming' AND replay_lsn IS NOT NULL")" = "$count";then return 0;fi;sleep .05;done;return 1; }
wait_ready(){ local log=$1;for attempt in {1..300};do if test -f "$log" && IFS=' ' read -r tag ready_path < "$log" && [[ "$tag" == ready && -S "$ready_path" ]];then return 0;fi;kill -0 "$pid" 2>/dev/null || break;sleep .02;done;cat "$log" >&2;return 1; }
conninfo(){ printf 'host=127.0.0.1 port=%s user=veyra dbname=%s connect_timeout=2' "$port" "$1"; }
run_benchmark(){ local db=$1 label=$2
 sql "$port" "CREATE DATABASE $db" > "$output/$label-create.log"
 "$peer" server replicated "$(conninfo "$db")" > "$output/$label-server.log" 2>&1 & pid=$!
 wait_ready "$output/$label-server.log";local path
 IFS=' ' read -r tag path < "$output/$label-server.log"
 "$peer" client "$path" replicated > "$output/$label-client.json" 2>&1
 wait "$pid";pid=
 grep '^{' "$output/$label-server.log" > "$output/$label-server.json"
}

wait_members 2
run_benchmark benchdb quorum2
state=$(sql_db "$port" benchdb "SELECT (SELECT revision FROM public.veyra_service_quorum_records_v1 WHERE tenant='tenant' AND key='stock'),(SELECT count(*) FROM public.veyra_service_quorum_v1 WHERE box=1 AND state=1),(SELECT count(*) FROM public.veyra_service_quorum_v1 WHERE box=0 AND state=0)")
printf '%s\n' "$state" > "$output/quorum2-state.txt";test "$state" = '64|64|64'

"$pg/pg_ctl" -D "$cluster/s2" -m fast -w -t 15 stop > "$output/s2-stop.log" 2>&1
wait_members 1
run_benchmark benchdb1 one_standby
state=$(sql_db "$port" benchdb1 "SELECT (SELECT revision FROM public.veyra_service_quorum_records_v1 WHERE tenant='tenant' AND key='stock'),(SELECT count(*) FROM public.veyra_service_quorum_v1 WHERE box=1 AND state=1),(SELECT count(*) FROM public.veyra_service_quorum_v1 WHERE box=0 AND state=0)")
printf '%s\n' "$state" > "$output/one-standby-state.txt";test "$state" = '64|64|64'

"$pg/pg_ctl" -D "$cluster/s1" -m fast -w -t 15 stop > "$output/s1-stop.log" 2>&1
wait_members 0
sql "$port" "CREATE DATABASE faultdb" > "$output/faultdb-create.log"
fault_path=
"$peer" server replicated-fault "$(conninfo faultdb)" > "$output/fault-server.log" 2>&1 & pid=$!
wait_ready "$output/fault-server.log"
IFS=' ' read -r tag fault_path < "$output/fault-server.log"
if "$peer" client "$fault_path" replicated > "$output/fault-client.log" 2>&1;then echo 'fault client unexpectedly succeeded' >&2;exit 1;fi
fault_rc=0;wait "$pid" || fault_rc=$?;pid=
test "$fault_rc" != 0
grep -qx 'replication did not witness ACK before deadline' "$output/fault-server.log" 2>/dev/null || grep -q 'served call failed' "$output/fault-server.log"
state=$(sql_db "$port" faultdb "SELECT (SELECT count(*) FROM public.veyra_service_quorum_v1 WHERE box=1 AND state=0),(SELECT count(*) FROM public.veyra_service_quorum_records_v1),(SELECT count(*) FROM public.veyra_service_quorum_v1 WHERE box=0)")
printf '%s\n' "$state" > "$output/fault-state.txt";test "$state" = '1|0|0'

for spec in s1:$first:veyra_s1 s2:$second:veyra_s2;do
 IFS=: read -r node listen app <<< "$spec"
 "$pg/pg_ctl" -D "$cluster/$node" -w -t 15 -l "$output/$node.log" -o "$base -p $listen" start > "$output/$node-restart.log" 2>&1
done
wait_members 2
run_benchmark benchdb2 recovered
state=$(sql_db "$port" benchdb2 "SELECT (SELECT revision FROM public.veyra_service_quorum_records_v1 WHERE tenant='tenant' AND key='stock'),(SELECT count(*) FROM public.veyra_service_quorum_v1 WHERE box=1 AND state=1),(SELECT count(*) FROM public.veyra_service_quorum_v1 WHERE box=0 AND state=0)")
printf '%s\n' "$state" > "$output/recovered-state.txt";test "$state" = '64|64|64'

"$peer" maintenance "$(conninfo benchdb2)" > "$output/maintenance.log" 2>&1
grep -qx 'replicated maintenance passed' "$output/maintenance.log"
printf '{"status":"passed","nodes":3,"profiles":["quorum2","one_standby","fault","recovered"],"samples_each":64,"partition_state":"1|0|0","recovered_business_revision":64,"maintenance":true}\n' > "$output/report.json"
cat "$output/report.json"
