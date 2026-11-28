#!/usr/bin/env bash
# Negative diagnostics for template syntax and interpolation type rules.
# Usage: tests/template_strings_diagnostics.sh <path-to-teyra>
set -euo pipefail
compiler="${1:?usage: template_strings_diagnostics.sh <teyra>}"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
fail() { echo "FAIL: $1" >&2; exit 1; }
reject() {
    local name="$1" expected="$2" source="$3"
    printf '%s\n' "$source" > "$tmp/$name.te"
    if "$compiler" check "$tmp/$name.te" > "$tmp/$name.out" 2> "$tmp/$name.err"; then
        fail "$name was accepted"
    fi
    if ! grep -Fq -- "$expected" "$tmp/$name.err"; then
        echo "--- $name stderr ---" >&2
        cat "$tmp/$name.err" >&2
        fail "$name did not report: $expected"
    fi
}
reject record 'template interpolation cannot convert a value of type Point to string' \
    'struct Point { x: int }
fn main(): int { const point = new Point { x: 1 }; const text = `p=${point}`; return 0; }'
reject array 'template interpolation cannot convert a value of type int[] to string' \
    'fn main(): int { const text = `${[1, 2]}`; return 0; }'
reject handle 'template interpolation cannot convert a value of type Shared<int> to string' \
    'import { share } from "std/memory";
fn main(): int { const cell = share(1); const text = `${cell}`; return 0; }'
reject result 'template interpolation cannot convert a value of type Result<int, string> to string' \
    'fn main(): int { const value: Result<int, string> = Ok(1); const text = `${value}`; return 0; }'
reject callable 'template interpolation cannot convert a value of type fn(int): int to string' \
    'fn main(): int { const callback = (value: int) => value; const text = `${callback}`; return 0; }'
reject enumeration 'template interpolation cannot convert a value of type Color' \
    'enum Color { Red, Blue }
fn main(): int { const text = `${Color.Red}`; return 0; }'
reject empty-interpolation 'template interpolation requires an expression' \
    'fn main(): int { const text = `x ${} y`; return 0; }'
reject unterminated-template 'unterminated template literal' \
    'fn main(): int { const text = `open; return 0; }'
reject unterminated-interpolation 'unterminated template interpolation' \
    'fn main(): int { const text = `x ${1'
reject bad-escape 'unsupported string escape \q' \
    'fn main(): int { const text = `bad \q`; return 0; }'
echo "template diagnostics passed"
