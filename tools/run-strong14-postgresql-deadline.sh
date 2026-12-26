#!/bin/bash
set -eu
repo=$(cd "$(dirname "$0")/.." && pwd -P)
compiler="${TEYRA:-teyra}"
locks="$repo/.build/test-locks"
mkdir -p "$locks" "$repo/logs/strong14-data"
profile=${1:-deadline}
case "$profile" in deadline|pool) ;; *) echo 'expected deadline or pool profile';exit 1;; esac
tmp_root=${TMPDIR:-/tmp};tmp_root=${tmp_root%/}
bundle=$repo/build/strong14-pg-$profile
mkdir -p "$bundle"
cp "$repo/tests/fixtures/postgresql-$profile-manifest.json" "$bundle/manifest.json"
cp "$repo/std/db/postgresql.te" "$bundle/db_postgresql.te"
if test "$profile" = pool; then cp "$repo/std/db/postgresql/pool.te" "$bundle/db_postgresql_pool.te"; fi
lease=
for lane in I J C D G H; do
 candidate=$locks/native-slot-$lane.lock
 if mkdir "$candidate" 2>/dev/null; then lease=$candidate; break; fi
done
test -n "$lease" || { echo 'eligible native slots busy'; exit 2; }
echo "PostgreSQL $profile $$" > "$lease/owner"
pid=
db=
cleanup(){
 rc=$?;trap - EXIT
 if test -n "$pid"; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" || true; fi
 if test -n "$db"; then
  cp "$db/postgres.log" "$repo/logs/strong14-data/pg-deadline-server-$$.txt" 2>/dev/null || true
  case "$db" in "$tmp_root"/strong14-owned-pgd.??????) rm -rf -- "$db";; esac
 fi
 rm -f "$lease/owner";rmdir "$lease";exit "$rc"
}
trap cleanup EXIT
if /usr/bin/nc -z -w1 127.0.0.1 55473; then echo 'private fixture port occupied'; exit 3; fi
db=$(mktemp -d "$tmp_root/strong14-owned-pgd.XXXXXX")
pg=/opt/homebrew/opt/postgresql@14/bin
export VECLIB_MAXIMUM_THREADS=1 OMP_NUM_THREADS=1
export DYLD_LIBRARY_PATH=/opt/homebrew/opt/postgresql@14/lib/postgresql@14
export TEYRA_STD_MANIFEST="$bundle/manifest.json"
export TEYRA_STRONG14_PG_FIXTURE=owned-$profile-55473
"$pg/initdb" -D "$db/data" -U teyra -A trust --no-locale >"$db/init.log" 2>&1
"$pg/postgres" -D "$db/data" -h 127.0.0.1 -p 55473 -c unix_socket_directories= -c max_connections=12 -c shared_buffers=16MB -c statement_timeout=5000 >"$db/postgres.log" 2>&1 &
pid=$!
echo "server_pid=$pid bind=127.0.0.1:55473 fixture=$db"
ready=0
for i in {1..100}; do
 kill -0 "$pid" 2>/dev/null || break
 if /usr/sbin/lsof -nP -a -p "$pid" -iTCP@127.0.0.1:55473 -sTCP:LISTEN >/dev/null && rg -q 'ready to accept connections' "$db/postgres.log"; then ready=1; break; fi
 sleep .1
done
test "$ready" = 1 || { cat "$db/postgres.log"; exit 4; }
"$compiler" test "$repo/tests/db_postgresql_${profile}_live_test.te" --jobs 1 --memory-check
