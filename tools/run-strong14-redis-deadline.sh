#!/bin/bash
set -eu
repo=$(cd "$(dirname "$0")/.." && pwd -P)
compiler="${TEYRA:-teyra}"
locks="$repo/.build/test-locks"
mkdir -p "$locks" "$repo/logs/strong14-data"
tmp_root=${TMPDIR:-/tmp};tmp_root=${tmp_root%/}
bundle=$repo/build/strong14-redis-deadline
mkdir -p "$bundle"
cp "$repo/tests/fixtures/redis-deadline-manifest.json" "$bundle/manifest.json"
for source in net/tcp db/redis/client db/redis/pipeline db/redis/streams; do
 cp "$repo/std/$source.te" "$bundle/${source//\//_}.te"
done
lease=
for lane in I J C D G H; do
 candidate=$locks/native-slot-$lane.lock
 if mkdir "$candidate" 2>/dev/null; then lease=$candidate; break; fi
done
test -n "$lease" || { echo 'eligible native slots busy'; exit 2; }
echo "Redis deadlines $$" > "$lease/owner"
pid=
db=
cleanup(){
 rc=$?;trap - EXIT
 if test -n "$pid"; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" || true; fi
 if test -n "$db"; then
  cp "$db/redis.log" "$repo/logs/strong14-data/redis-deadline-server-$$.txt" 2>/dev/null || true
  case "$db" in "$tmp_root"/strong14-owned-rd.??????) rm -rf -- "$db";; esac
 fi
 rm -f "$lease/owner";rmdir "$lease";exit "$rc"
}
trap cleanup EXIT
redis=${REDIS_SERVER:-$(command -v redis-server)}
expected=0ae0fb617e1a2ef0190f88098d55e87b9f847630b6db1e36499c4d6a69c5fe08
test "$(shasum -a 256 "$redis" | awk '{print $1}')" = "$expected"
if /usr/bin/nc -z -w1 127.0.0.1 56381; then echo 'private fixture port occupied'; exit 3; fi
db=$(mktemp -d "$tmp_root/strong14-owned-rd.XXXXXX")
export VECLIB_MAXIMUM_THREADS=1 OMP_NUM_THREADS=1
"$redis" --bind 127.0.0.1 --port 56381 --protected-mode yes --dir "$db" --save "" --appendonly no --daemonize no --io-threads 1 --maxmemory 64mb --logfile "$db/redis.log" >"$db/stdout" 2>&1 &
pid=$!
echo "server_pid=$pid bind=127.0.0.1:56381 fixture=$db binary_sha256=$expected"
ready=0
for i in {1..100}; do
 kill -0 "$pid" 2>/dev/null || break
 if /usr/sbin/lsof -nP -a -p "$pid" -iTCP@127.0.0.1:56381 -sTCP:LISTEN >/dev/null && rg -q 'Ready to accept connections' "$db/redis.log"; then ready=1; break; fi
 sleep .1
done
test "$ready" = 1 || { cat "$db/redis.log"; exit 4; }
export TEYRA_STD_MANIFEST="$bundle/manifest.json"
"$compiler" test "$repo/tests/db_redis_deadline_server_test.te" --jobs 1 --memory-check
