#!/bin/sh
# Run every checked-in conformance suite and fixture validator.
#
# Usage:
#   [VEYRA=/path/to/veyra] tools/conformance_all.sh [--receipt-dir PATH]
#
# Receipts are written to a temporary directory and removed on success or
# failure. Pass --receipt-dir to keep the detailed JSON receipts in a caller
# selected directory. Exit 0 means every suite passed or reported only declared
# known failures.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"
veyra=${VEYRA:-"$root/bin/veyra"}
if [ ! -x "$veyra" ]; then
    echo "conformance: compiler is not executable: $veyra" >&2
    exit 2
fi

receipt_dir=""
if [ "$#" -gt 0 ]; then
    if [ "$#" -ne 2 ] || [ "$1" != "--receipt-dir" ]; then
        echo "usage: tools/conformance_all.sh [--receipt-dir PATH]" >&2
        exit 2
    fi
    receipt_dir=$2
    mkdir -p "$receipt_dir"
else
    receipt_dir=$(mktemp -d "${TMPDIR:-/tmp}/veyra-conformance.XXXXXX")
    trap 'rm -rf "$receipt_dir"' EXIT HUP INT TERM
fi

run_suite() {
    name=$1
    shift
    echo "== $name =="
    "$@"
    echo
}

run_suite json \
    "$veyra" run tools/conformance.ve -- \
    --manifest tests/conformance/manifest.json \
    --receipt "$receipt_dir/json.json"

run_suite http1 \
    "$veyra" run tools/http1_conformance.ve -- \
    --manifest tests/conformance/http1/manifest.json \
    --receipt "$receipt_dir/http1.json"

run_suite http2 \
    "$veyra" run tools/http2_conformance.ve -- \
    --manifest tests/conformance/http2/manifest.json \
    --receipt "$receipt_dir/http2.json"

run_suite protobuf \
    "$veyra" run tools/protobuf_conformance.ve -- \
    --manifest tests/conformance/protobuf/manifest.json \
    --receipt "$receipt_dir/protobuf.json"

run_suite sql-plan \
    "$veyra" run tools/sql_plan_conformance.ve -- \
    --manifest tests/conformance/sql-plan/manifest.json \
    --receipt "$receipt_dir/sql-plan.json"

run_suite unicode \
    "$veyra" run tools/unicode_conformance.ve -- \
    --manifest tests/conformance/unicode-manifest.json \
    --receipt "$receipt_dir/unicode.json"

run_suite memory-spec \
    "$veyra" run tools/memory_spec_fixtures.ve -- --root "$root"

echo "conformance: all suites passed"
if [ -n "${receipt_dir:-}" ]; then
    echo "receipts: $receipt_dir"
fi
