#!/bin/bash
set -u

TASK_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LOCK_DIR="$TASK_ROOT/.build/test-locks"
SLOT_LOCK="$LOCK_DIR/native-slot-B.lock"
CLICKHOUSE="${CLICKHOUSE_BIN:-$(command -v clickhouse)}"
BASE=""
EXPECTED_SHA256="1b9d2e49aa14f280776da744df25a7d5852488fb4ba147bd902326e54bc7ecb6"
COMPILER="${TEYRA:-teyra}"
RUNNER_LOG="$TASK_ROOT/logs/db-clickhouse-live-runner.log"
SERVER_STDERR="$TASK_ROOT/logs/db-clickhouse-live-server-stderr.log"
CLIENT_LOG="$TASK_ROOT/logs/db-clickhouse-live-client.log"
SERVER_PID=""

mkdir -p "$TASK_ROOT/logs" "$LOCK_DIR" || exit 2
mkdir "$SLOT_LOCK" 2>/dev/null || { echo "B is occupied" >&2; exit 2; }
printf 'ClickHouse loopback pid=%s\n' "$$" > "$SLOT_LOCK/owner"
printf 'binary_sha256=%s\n' "$EXPECTED_SHA256" > "$RUNNER_LOG"
cleanup() {
    local rc=$?
    if [[ -n "$SERVER_PID" ]]; then
        kill -TERM "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID"
        printf 'server_exit=%s\n' "$?" >> "$RUNNER_LOG"
    fi
    if [[ -n "$BASE" ]]; then rm -rf -- "$BASE"; fi
    printf 'cleanup=temporary data/config directory removed\n' >> "$RUNNER_LOG"
    rm -f "$SLOT_LOCK/owner"
    rmdir "$SLOT_LOCK" 2>/dev/null || true
    exit "$rc"
}
trap cleanup EXIT

if [[ ! -x "$CLICKHOUSE" ]]; then echo "pinned ClickHouse binary is missing" >&2; exit 3; fi
actual_sha="$(shasum -a 256 "$CLICKHOUSE" | awk '{print $1}')"
if [[ "$actual_sha" != "$EXPECTED_SHA256" ]]; then echo "pinned ClickHouse binary hash mismatch" >&2; exit 4; fi
if nc -z -w1 127.0.0.1 8123 >/dev/null 2>&1; then echo "127.0.0.1:8123 is already occupied" >&2; exit 5; fi
BASE="$(mktemp -d "${CLICKHOUSE_RUN_DIR:-${TMPDIR:-/tmp}}/teyra-clickhouse.XXXXXX")" || exit 2
sed "s|@BASE@|$BASE|g" "$TASK_ROOT/tests/fixtures/clickhouse/config.xml.in" > "$BASE/config.xml"
cp "$TASK_ROOT/tests/fixtures/clickhouse/users.xml" "$BASE/users.xml"
printf 'verified_binary_sha256=%s\n' "$actual_sha" >> "$RUNNER_LOG"
"$CLICKHOUSE" server --version >> "$RUNNER_LOG" 2>&1
"$CLICKHOUSE" server --config-file="$BASE/config.xml" > "$SERVER_STDERR" 2>&1 &
SERVER_PID=$!
printf 'server_pid=%s\nserver_bind=127.0.0.1:8123\n' "$SERVER_PID" >> "$RUNNER_LOG"
ready=0
for _ in $(seq 1 40); do
    if nc -z -w1 127.0.0.1 8123 >/dev/null 2>&1; then ready=1; break; fi
    if ! kill -0 "$SERVER_PID" 2>/dev/null; then break; fi
    sleep 0.25
done
printf 'server_ready=%s\n' "$ready" >> "$RUNNER_LOG"
if [[ "$ready" -ne 1 ]]; then cat "$SERVER_STDERR" >> "$RUNNER_LOG"; exit 6; fi

cd "$TASK_ROOT"
"$COMPILER" test --jobs 1 --memory-check tests/db_clickhouse_live_test.te > "$CLIENT_LOG" 2>&1
test_exit=$?
printf 'client_exit=%s\n' "$test_exit" >> "$RUNNER_LOG"
cat "$CLIENT_LOG" >> "$RUNNER_LOG"
cat "$SERVER_STDERR" >> "$RUNNER_LOG"
exit "$test_exit"
