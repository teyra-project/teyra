#!/usr/bin/env bash
# Dynamic-array `at` contract: Result semantics, removed compatibility names,
# and native tree-shaking. Usage: tests/run_array_at_contract.sh [compiler]
set -eu
root="$(cd "$(dirname "$0")/.." && pwd)"
compiler="${1:-$root/build/teyra-at-bounds}"
if [ ! -x "$compiler" ]; then
    echo "compiler not found: $compiler" >&2
    exit 2
fi
work="$(mktemp -d "${TMPDIR:-/tmp}/teyra-array-at.XXXXXX")"
trap 'rm -rf "$work"' EXIT
failures=0
fail() {
    echo "FAIL: $1" >&2
    failures=$((failures + 1))
}

# Positive/negative/past-end/empty runtime coverage lives in the normal test
# file; this script keeps the API and IR checks next to it.
if ! "$compiler" test "$root/tests/collections_result_test.te" >/dev/null 2>&1; then
    fail "collections_result_test.te"
fi

cat > "$work/used.te" <<'EOF'
import { print } from "std/io";
fn main(): int {
    const values = [10, 20];
    match values.at(1) { Ok(value) => { print(value); }, Err(_) => { print(0); } }
    return 0;
}
EOF
cat > "$work/unused.te" <<'EOF'
import { print } from "std/io";
fn main(): int {
    const values = [10, 20];
    print(values.length);
    return 0;
}
EOF
"$compiler" emit-ir "$work/used.te" -o "$work/used.ll" >/dev/null 2>&1 || fail "emit-ir at user"
"$compiler" emit-ir "$work/unused.te" -o "$work/unused.ll" >/dev/null 2>&1 || fail "emit-ir at non-user"
# Symbol names hex-encode the declaration identity. This is the suffix for
# "@standard:15:std/collections:at".
at_symbol="7374642f636f6c6c656374696f6e733a6174"
if ! grep -F "$at_symbol" "$work/used.ll" >/dev/null; then fail "used at specialization missing from IR"; fi
if grep -F "$at_symbol" "$work/unused.ll" >/dev/null; then fail "unused at specialization was emitted"; fi
# tryAt and atOrNull are removed rather than tree-shaken hidden aliases.
if grep -F "7472794174" "$work/used.ll" >/dev/null; then fail "tryAt symbol emitted"; fi
if grep -F "61744f724e756c6c" "$work/used.ll" >/dev/null; then fail "atOrNull symbol emitted"; fi
if grep -q '"tryAt"' "$root/tools/standard_exports.json"; then fail "tryAt remains in the standard export manifest"; fi
if grep -q '"atOrNull"' "$root/tools/standard_exports.json"; then fail "atOrNull entered the standard export manifest"; fi

for removed in tryAt atOrNull; do
    cat > "$work/removed.te" <<EOF
fn main(): int {
    const values = [1, 2];
    match values.$removed(0) { Ok(_) => { return 0; }, Err(_) => { return 1; } }
}
EOF
    output="$("$compiler" check "$work/removed.te" 2>&1 || true)"
    if ! printf '%s\n' "$output" | grep -F "unknown field '$removed' or method '$removed'" >/dev/null; then
        fail "$removed is still callable"
    fi
done

if [ "$failures" -ne 0 ]; then
    echo "$failures array-at contract checks failed" >&2
    exit 1
fi
echo "array-at contract passed (Result API, removed aliases, tree-shaking)"
