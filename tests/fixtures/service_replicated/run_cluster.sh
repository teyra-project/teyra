#!/bin/bash
# Three owned physical PostgreSQL nodes. No production credentials or servers.
set -eu
worker=${1:?worker binary}; output=${2:?output directory}
pg=${PG_BIN:-/opt/homebrew/opt/postgresql@14/bin}
export DYLD_LIBRARY_PATH=${PG_LIB:-/opt/homebrew/opt/postgresql@14/lib/postgresql@14}
mkdir -p "$output"
tmp_root=${TMPDIR:-/tmp};tmp_root=${tmp_root%/}
cluster=$(mktemp -d "$tmp_root/teyra-replicated.XXXXXX")
cleanup(){
 for node in s2 s1 primary; do
  if test -f "$cluster/$node/postmaster.pid"; then "$pg/pg_ctl" -D "$cluster/$node" -m immediate -w -t 10 stop >> "$output/cleanup.log" 2>&1 || true; fi
 done
 case "$cluster" in "$tmp_root"/teyra-replicated.??????) rm -rf -- "$cluster";; esac
}
trap cleanup EXIT
export PGHOST=127.0.0.1 PGUSER=teyra PGDATABASE=postgres PGCONNECT_TIMEOUT=2
"$pg/initdb" -D "$cluster/primary" -U teyra -A trust --no-locale > "$output/init.log" 2>&1
base="-h 127.0.0.1 -c unix_socket_directories= -c shared_buffers=16MB -c max_connections=16 -c max_wal_senders=6 -c wal_keep_size=64MB -c fsync=on -c full_page_writes=on -c wal_level=replica"
"$pg/pg_ctl" -D "$cluster/primary" -w -t 10 -l "$output/primary.log" -o "$base -p 55481" start
for spec in s1:55482:teyra_s1 s2:55483:teyra_s2; do
 IFS=: read -r node port app <<< "$spec"
 "$pg/pg_basebackup" -h 127.0.0.1 -p 55481 -U teyra -D "$cluster/$node" -X stream -R > "$output/$node-backup.log" 2>&1
 printf "primary_conninfo = 'host=127.0.0.1 port=55481 user=teyra application_name=%s'\nwal_receiver_status_interval='100ms'\n" "$app" >> "$cluster/$node/postgresql.auto.conf"
 "$pg/pg_ctl" -D "$cluster/$node" -w -t 10 -l "$output/$node.log" -o "$base -p $port" start
done
primary='host=127.0.0.1 port=55481 user=teyra dbname=postgres connect_timeout=2'
promoted='host=127.0.0.1 port=55482 user=teyra dbname=postgres connect_timeout=2'
wait_worker(){
 local conn=$1 mode=$2 passed=0
 for i in {1..40}; do
  if "$worker" "$conn" "$mode" > "$output/$mode.latest.log" 2>&1; then passed=1; break; fi
  sleep .1
 done
 cat "$output/$mode.latest.log"; test "$passed" = 1
}
"$worker" "$primary" submit
"$worker" "$primary" finish
wait_worker "$primary" quorum
"$worker" 'host=127.0.0.1 port=55482 user=teyra dbname=postgres connect_timeout=2' reject-standby
"$worker" "$primary" invariants
"$pg/pg_ctl" -D "$cluster/s2" -m fast -w -t 10 stop
wait_worker "$primary" replay
echo 'one standby lost: quorum retained'
"$pg/pg_ctl" -D "$cluster/s1" -m fast -w -t 10 stop
"$worker" "$primary" partition
"$pg/pg_ctl" -D "$cluster/s1" -w -t 10 -l "$output/s1.log" -o "$base -p 55482" start
wait_worker "$primary" pending
wait_worker "$primary" quorum
echo 'both-standby outage: no quorum ACK; recovery replayed local commit'
"$pg/pg_ctl" -D "$cluster/primary" -m immediate -w -t 10 stop
"$pg/pg_ctl" -D "$cluster/s1" -w -t 10 promote
printf "primary_conninfo = 'host=127.0.0.1 port=55482 user=teyra application_name=teyra_s2'\n" >> "$cluster/s2/postgresql.auto.conf"
"$pg/pg_ctl" -D "$cluster/s2" -w -t 10 -l "$output/s2.log" -o "$base -p 55483" start
wait_worker "$promoted" replay
wait_worker "$promoted" pending
echo 'fenced primary crash: promoted witness retained reply, business revision, outbox and isolated request'
"$pg/psql" -h 127.0.0.1 -p 55482 -Atc "SELECT box,token,state,encode(reply,'hex') FROM public.teyra_service_quorum_v1 ORDER BY box,token"
"$pg/psql" -h 127.0.0.1 -p 55482 -Atc "SELECT tenant,key,revision,encode(value,'hex') FROM public.teyra_service_quorum_records_v1"
