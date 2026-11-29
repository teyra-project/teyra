#!/usr/bin/env bash
# Flow-fact diagnostics and runtime boundary checks.
# Usage: tests/run_flow_facts_diagnostics.sh [compiler]
set -eu
root="$(cd "$(dirname "$0")/.." && pwd)"
compiler="${1:-$root/build/teyra-flow-indexing}"
if [ ! -x "$compiler" ]; then
    echo "compiler not found: $compiler" >&2
    exit 2
fi
fixtures="$root/tests/fixtures/flow_facts"
failures=0
reject() {
    fixture="$1"
    expected="$2"
    output="$("$compiler" check "$fixtures/$fixture.te" 2>&1 || true)"
    if printf '%s\n' "$output" | grep -F "$expected" >/dev/null; then
        echo "ok: $fixture"
    else
        echo "FAIL: $fixture" >&2
        echo "expected: $expected" >&2
        printf '%s\n' "$output" >&2
        failures=$((failures + 1))
    fi
}
trap_case() {
    fixture="$1"
    if ! "$compiler" check "$fixtures/$fixture.te" >/dev/null 2>&1; then
        echo "FAIL: $fixture does not type-check" >&2
        failures=$((failures + 1))
    elif "$compiler" run "$fixtures/$fixture.te" >/dev/null 2>&1; then
        echo "FAIL: $fixture unexpectedly succeeded" >&2
        failures=$((failures + 1))
    else
        echo "ok: $fixture traps"
    fi
}
reject mutation_invalidates_length "incompatible type"
reject mutation_invalidates_membership "incompatible type"
reject mutable_argument_invalidates_length "incompatible type"
reject key_reassignment_invalidates_membership "incompatible type"
reject branch_join_widens_length "incompatible type"
reject constant_negative_index "array index must be nonnegative"
reject unproven_at_nullable "incompatible type"
reject dynamic_index_unproven "incompatible type"
trap_case dynamic_negative_trap
trap_case dynamic_past_end_trap
# The feature is platform-independent: all configured targets must type-check.
if "$compiler" check "$root/tests/flow_facts_test.te" --all-targets >/dev/null 2>&1; then
    echo "ok: flow facts cross-target check"
else
    echo "FAIL: flow facts cross-target check" >&2
    "$compiler" check "$root/tests/flow_facts_test.te" --all-targets >&2 || true
    failures=$((failures + 1))
fi
if [ "$failures" -ne 0 ]; then
    echo "$failures flow-fact diagnostic fixtures failed" >&2
    exit 1
fi
echo "flow-fact diagnostics passed"
