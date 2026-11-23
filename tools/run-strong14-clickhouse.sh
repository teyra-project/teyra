#!/bin/bash
set -eu
repo=$(cd "$(dirname "$0")/.." && pwd -P)
wave=$(cd "$repo/../.." && pwd -P)
tmp_root=${TMPDIR:-/tmp};tmp_root=${tmp_root%/}
bundle=$repo/build/strong14-clickhouse
mkdir -p "$bundle"
cp "$repo/tests/fixtures/clickhouse/typed-manifest.json" "$bundle/full.json"
for source in db_clickhouse orm_clickhouse orm_provider_profiles orm_typed_fields orm_relational orm_checked_adapter orm_migrations; do
 cp "$repo/std/$source.ve" "$bundle/$source.ve"
done
lease=
for lane in I J C D G H; do
 candidate=$wave/native-slot-$lane.lock
 if mkdir "$candidate" 2>/dev/null; then lease=$candidate; break; fi
done
test -n "$lease" || { echo 'eligible native slots busy'; exit 2; }
echo "sol14_data ClickHouse $$" > "$lease/owner"
pid=
db=
receipt=$repo/logs/strong14-data/clickhouse-server-$$
cleanup(){
 rc=$?
 trap - EXIT
 if test -n "$pid"; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" || true; fi
 if test -n "$db"; then
  cp "$db/stderr.log" "$receipt-stderr.txt" 2>/dev/null || true
  cp "$db/clickhouse-server.err.log" "$receipt-errors.txt" 2>/dev/null || true
  case "$db" in "$tmp_root"/strong14-owned-ch.??????) rm -rf -- "$db";; esac
 fi
 rm -f "$lease/owner"
 rmdir "$lease"
 exit "$rc"
}
trap cleanup EXIT
ch=${CLICKHOUSE_BIN:-/tmp/veyra-clickhouse-db06/clickhouse}
expected=1b9d2e49aa14f280776da744df25a7d5852488fb4ba147bd902326e54bc7ecb6
test "$(shasum -a 256 "$ch" | awk '{print $1}')" = "$expected"
port=$((58000 + RANDOM % 1000))
tcp_port=$((port + 1000))
if /usr/bin/nc -z -w1 127.0.0.1 "$port" || /usr/bin/nc -z -w1 127.0.0.1 "$tcp_port"; then echo 'private fixture port occupied'; exit 3; fi
db=$(mktemp -d "$tmp_root/strong14-owned-ch.XXXXXX")
sed -e "s|@BASE@|$db|g" -e "s|<http_port>8123</http_port>|<http_port>$port</http_port>|" -e "s|<tcp_port>9000</tcp_port>|<tcp_port>$tcp_port</tcp_port>|" "$repo/tests/fixtures/clickhouse/config.xml.in" > "$db/config.xml"
sed -e 's|<max_threads>2</max_threads>|<max_threads>1</max_threads>|' "$repo/tests/fixtures/clickhouse/users.xml" > "$db/users.xml"
export VECLIB_MAXIMUM_THREADS=1 OMP_NUM_THREADS=1 CLICKHOUSE_WATCHDOG_ENABLE=0
"$ch" server --config-file="$db/config.xml" >"$db/stderr.log" 2>&1 &
pid=$!
echo "server_pid=$pid bind=127.0.0.1:$port fixture=$db binary_sha256=$expected"
ready=0
for i in {1..100}; do
 kill -0 "$pid" 2>/dev/null || break
 if /usr/sbin/lsof -nP -a -p "$pid" -iTCP@127.0.0.1:"$port" -sTCP:LISTEN >/dev/null; then ready=1; break; fi
 sleep .1
done
test "$ready" = 1 || { cat "$db/stderr.log"; exit 4; }
export VEYRA_STRONG14_CH_FIXTURE=owned-private-localhost
export VEYRA_STRONG14_CH_ENDPOINT=http://127.0.0.1:$port
export VEYRA_STD_MANIFEST="$repo/build/strong14-clickhouse/full.json"
"$wave/strong-preflight-341-recovery/veyra" test "$repo/tests/orm_clickhouse_group_live_test.ve" --jobs 1 --memory-check
for probe in private_field wrong_filter_value wrong_batch_values sql_mutation_unsupported; do
 if "$wave/strong-preflight-341-recovery/veyra" check "$repo/tests/fixtures/analytics/$probe.ve" >"$repo/logs/strong14-data/analytics-$probe.txt" 2>&1; then
  echo "negative analytics fixture unexpectedly compiled: $probe"; exit 5
 fi
done
rg -q 'absent or private' "$repo/logs/strong14-data/analytics-private_field.txt"
rg -q 'expected.*string|argument.*string|expected string' "$repo/logs/strong14-data/analytics-wrong_filter_value.txt"
rg -q 'expected i64, found string' "$repo/logs/strong14-data/analytics-wrong_batch_values.txt"
rg -q 'argument does not satisfy its specialized parameter type' "$repo/logs/strong14-data/analytics-sql_mutation_unsupported.txt"
