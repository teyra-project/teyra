#!/bin/sh
# Exercise tools/conformance_all.sh with a fake compiler. The real suites are
# never built; the fake records pool concurrency and returns receipts that
# drive the success, stop, malformed-receipt and unexpected-pass paths.
set -eu

root=$1
tmp=$(mktemp -d "${TMPDIR:-/tmp}/teyra-conformance-runner-test.XXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

fake=$tmp/fake-teyra
mode_file=$tmp/mode
counter=$tmp/counter
maximum=$tmp/maximum
counter_lock=$tmp/counter.lock
printf 'pass\n' >"$mode_file"
printf '0\n' >"$counter"
printf '0\n' >"$maximum"

cat >"$fake" <<'FAKE'
#!/bin/sh
mode=$(cat "$FAKE_MODE_FILE")
base=$(basename "$2")
case $base in
    conformance.te) suite=json ;;
    http1_conformance.te) suite=http1 ;;
    http2_conformance.te) suite=http2 ;;
    protobuf_conformance.te) suite=protobuf ;;
    sql_plan_conformance.te) suite=sql-plan ;;
    unicode_conformance.te) suite=unicode ;;
    memory_spec_fixtures.te) suite=memory-spec ;;
    *) echo "unknown suite script $base" >&2; exit 3 ;;
esac
receipt=""
previous=""
for argument in "$@"; do
    if [ "$previous" = "--receipt" ]; then receipt=$argument; fi
    previous=$argument
done
enter() {
    while ! mkdir "$FAKE_COUNTER_LOCK" 2>/dev/null; do sleep 0.01; done
    current=$(cat "$FAKE_COUNTER")
    current=$((current + 1))
    printf '%s\n' "$current" >"$FAKE_COUNTER"
    high=$(cat "$FAKE_MAXIMUM")
    if [ "$current" -gt "$high" ]; then printf '%s\n' "$current" >"$FAKE_MAXIMUM"; fi
    rmdir "$FAKE_COUNTER_LOCK"
}
leave() {
    while ! mkdir "$FAKE_COUNTER_LOCK" 2>/dev/null; do sleep 0.01; done
    current=$(cat "$FAKE_COUNTER")
    current=$((current - 1))
    printf '%s\n' "$current" >"$FAKE_COUNTER"
    rmdir "$FAKE_COUNTER_LOCK"
}
enter
trap leave EXIT HUP INT TERM

case $mode in
    missing-json)
        if [ "$suite" = json ]; then echo "simulated missing manifest" >&2; rm -f "$receipt"; exit 1; fi
        ;;
    fail-http1)
        if [ "$suite" = http1 ]; then echo "simulated suite failure" >&2; rm -f "$receipt"; exit 1; fi
        ;;
    malformed-json)
        if [ "$suite" = json ]; then printf '{' >"$receipt"; exit 0; fi
        ;;
    missing-receipt-json)
        if [ "$suite" = json ]; then exit 0; fi
        ;;
    bad-counts-json)
        if [ "$suite" = json ]; then
            printf '{"version":1,"manifest":"tests/conformance/manifest.json","status":"pass","total":2,"passed":1,"failed":0,"known_failing":0,"unexpected_pass":0}\n' >"$receipt"
            exit 0
        fi
        ;;
    unexpected-json)
        if [ "$suite" = json ]; then
            printf '{"version":1,"manifest":"tests/conformance/manifest.json","status":"fail","total":1,"passed":0,"failed":0,"known_failing":0,"unexpected_pass":1}\n' >"$receipt"
            exit 1
        fi
        ;;
    slow)
        sleep 5
        ;;
esac

sleep 0.2
if [ "$suite" = memory-spec ]; then
    echo "memory spec fixtures: 2 reject, 3 accept"
    exit 0
fi
printf '{"version":1,"manifest":"tests/conformance/%s/manifest.json","status":"pass","total":1,"passed":1,"failed":0,"known_failing":0,"unexpected_pass":0}\n' "$suite" >"$receipt"
FAKE
chmod +x "$fake"

run() {
    name=$1
    mode=$2
    jobs=$3
    printf '%s\n' "$mode" >"$mode_file"
    printf '0\n' >"$counter"
    printf '0\n' >"$maximum"
    FAKE_MODE_FILE=$mode_file FAKE_COUNTER=$counter FAKE_MAXIMUM=$maximum FAKE_COUNTER_LOCK=$counter_lock \
        TEYRA=$fake /bin/sh "$root/tools/conformance_all.sh" --jobs "$jobs" --receipt-dir "$tmp/receipts-$name" \
        >"$tmp/$name.out" 2>"$tmp/$name.err" && rc=0 || rc=$?
    printf '%s\n' "$rc"
}

fail() {
    echo "conformance runner test: $1" >&2
    echo "--- stdout ---" >&2
    cat "$tmp/$2.out" >&2 || true
    echo "--- stderr ---" >&2
    cat "$tmp/$2.err" >&2 || true
    exit 1
}

if [ "$(run success pass 2)" != 0 ]; then fail "parallel success exited non-zero" success; fi
ordered=$(grep '^== ' "$tmp/success.out" | sed 's/^== //; s/ ==$//' | tr '\n' ' ')
if [ "$ordered" != "json http1 http2 protobuf sql-plan unicode memory-spec " ]; then
    fail "suite output order changed: $ordered" success
fi
if [ "$(cat "$maximum")" != 2 ]; then fail "pool concurrency was $(cat "$maximum"), expected 2" success; fi
if [ "$(grep -o '"manifest"' "$tmp/receipts-success/receipts.json" | wc -l | tr -d ' ')" != 6 ]; then
    fail "merged receipts did not include all six receipt-bearing suites" success
fi

if [ "$(run missing missing-json 1)" != 1 ]; then fail "missing manifest did not fail" missing; fi
if ! grep -q 'json(exit 1)' "$tmp/missing.err"; then fail "missing manifest was not reported" missing; fi
if ! awk '/^== http2 ==/{found=1} found && /not run/{ok=1} END{exit ok?0:1}' "$tmp/missing.out"; then
    fail "a later suite started after an earlier failure" missing
fi

if [ "$(run malformed malformed-json 1)" != 1 ]; then fail "malformed receipt did not fail" malformed; fi
if ! grep -q 'json(malformed receipt)' "$tmp/malformed.err"; then fail "malformed receipt was not reported" malformed; fi

if [ "$(run missingreceipt missing-receipt-json 1)" != 1 ]; then fail "missing receipt did not fail" missingreceipt; fi
if ! grep -q 'json(missing receipt)' "$tmp/missingreceipt.err"; then fail "missing receipt was not reported" missingreceipt; fi

if [ "$(run badcounts bad-counts-json 1)" != 1 ]; then fail "inconsistent receipt counts did not fail" badcounts; fi
if ! grep -q 'json(malformed receipt)' "$tmp/badcounts.err"; then fail "inconsistent receipt counts were not reported" badcounts; fi

if [ "$(run unexpected unexpected-json 1)" != 1 ]; then fail "unexpected pass did not fail" unexpected; fi
if ! grep -q 'json(unexpected-pass)' "$tmp/unexpected.err"; then fail "unexpected pass was not reported" unexpected; fi

if [ "$(run stopped fail-http1 1)" != 1 ]; then fail "suite failure did not fail" stopped; fi
if ! grep -q 'http1(exit 1)' "$tmp/stopped.err"; then fail "suite failure was not reported" stopped; fi
if ! awk '/^== http2 ==/{found=1} found && /not run/{ok=1} END{exit ok?0:1}' "$tmp/stopped.out"; then
    fail "scheduling continued after a suite failure" stopped
fi

printf 'slow\n' >"$mode_file"
printf '0\n' >"$counter"
printf '0\n' >"$maximum"
FAKE_MODE_FILE=$mode_file FAKE_COUNTER=$counter FAKE_MAXIMUM=$maximum FAKE_COUNTER_LOCK=$counter_lock \
    TEYRA=$fake /bin/sh "$root/tools/conformance_all.sh" --jobs 2 --receipt-dir "$tmp/receipts-slow" \
    >"$tmp/slow.out" 2>"$tmp/slow.err" &
runner=$!
sleep 0.8
kill -TERM "$runner" 2>/dev/null || true
wait "$runner" 2>/dev/null || true
sleep 0.2
if pgrep -f "$fake" >/dev/null 2>&1; then
    fail "signal cleanup left child processes" slow
fi

if TEYRA=$fake /bin/sh "$root/tools/conformance_all.sh" --jobs nope >"$tmp/badjobs.out" 2>"$tmp/badjobs.err"; then
    fail "invalid --jobs did not fail"
fi
if ! grep -q -- '--jobs needs a positive integer' "$tmp/badjobs.err"; then
    fail "invalid --jobs diagnostic changed"
fi

echo "conformance runner test: ok"
