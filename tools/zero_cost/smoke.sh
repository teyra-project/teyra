#!/bin/sh
# GATE-01 smoke test. Builds the Teyra gate tool, checks every fixture, then
# runs all cases into an ignored work directory. Exit 0 means every positive
# case passed and every negative case was detected.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"

# Use the built compiler under test when TEYRA is set; otherwise use the seed.
compiler="${TEYRA:-$root/bin/teyra}"

"$compiler" check tools/zero_cost/run.te
for fixture in tools/zero_cost/fixtures/*/*.te; do
    "$compiler" check "$fixture"
done

work="$root/.build/zero-cost-smoke"
rm -rf "$work"
mkdir -p "$work"

"$compiler" run tools/zero_cost/run.te -- \
    --compiler "$compiler" \
    --work "$work" \
    --manifest tools/zero_cost/cases.json

echo "zero-cost gate receipt: $work/receipt.json"
