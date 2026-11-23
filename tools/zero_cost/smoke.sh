#!/bin/sh
# GATE-01 smoke test. Builds the Veyra gate tool, checks every fixture, then
# runs all cases into an ignored work directory. Exit 0 means every positive
# case passed and every negative case was detected.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"

./bin/veyra check tools/zero_cost/run.ve
for fixture in tools/zero_cost/fixtures/*/*.ve; do
    ./bin/veyra check "$fixture"
done

work="$root/.build/zero-cost-smoke"
rm -rf "$work"
mkdir -p "$work"

./bin/veyra run tools/zero_cost/run.ve -- \
    --compiler "$root/bin/veyra" \
    --work "$work" \
    --manifest tools/zero_cost/cases.json

echo "zero-cost gate receipt: $work/receipt.json"
