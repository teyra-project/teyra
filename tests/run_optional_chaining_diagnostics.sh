#!/usr/bin/env bash
# Run the optional-chaining negative fixtures with a Teyra compiler.
# Usage: tests/run_optional_chaining_diagnostics.sh [compiler]
set -eu
root="$(cd "$(dirname "$0")/.." && pwd)"
compiler="${1:-$root/build/teyra-ergonomic-ops}"
if [ ! -x "$compiler" ]; then
    echo "compiler not found: $compiler" >&2
    exit 2
fi
failures=0
check() {
    fixture="$1"
    expected="$2"
    output="$("$compiler" check "$root/tests/fixtures/optional_chaining/$fixture.te" 2>&1 || true)"
    if printf '%s\n' "$output" | grep -F "$expected" >/dev/null; then
        echo "ok: $fixture"
    else
        echo "FAIL: $fixture" >&2
        echo "expected: $expected" >&2
        printf '%s\n' "$output" >&2
        failures=$((failures + 1))
    fi
}
check non_nullable_receiver "optional field access requires a nullable 'T | null' receiver"
check ambiguous_union "optional field access receiver is ambiguous"
check optional_callable "optional call 'callee?.()' is not supported"
check mutable_method "optional method call requires a read-only '&self' receiver"
check void_method "optional method call has a void result"
check nullish_non_nullable "'??' left operand requires a nullable 'T | null' receiver"
check nullish_right_nullable "'??' right operand has an incompatible type"
check nullish_right_terminates "'??' right operand terminates"
check nullish_assign_non_nullable "'??=' left operand requires a nullable 'T | null' receiver"
check nullish_assign_right_nullable "'??=' right operand must be non-null"
if [ "$failures" -ne 0 ]; then
    echo "$failures optional-chaining diagnostic fixtures failed" >&2
    exit 1
fi
echo "optional-chaining diagnostics passed"
