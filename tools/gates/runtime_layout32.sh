#!/bin/sh
# Compile the checked native ABI layout contract for 32-bit and freestanding
# targets. This is source/ABI evidence, not a 32-bit runtime execution claim.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
clang=${CLANG:-clang}
out=${1:-"$root/build/runtime-layout32"}
mkdir -p "$out"

triples="i686-unknown-none armv7-unknown-none riscv32-unknown-none x86_64-unknown-none"
printf 'runtime layout gate\n' > "$out/layout-gate.txt"
printf 'clang: %s\n' "$("$clang" --version | head -1)" >> "$out/layout-gate.txt"
for triple in $triples; do
    object="$out/$triple.o"
    if ! "$clang" --target="$triple" -std=c11 -ffreestanding -fno-builtin -c \
        "$root/runtime/native/runtime_layout_probe.c" -o "$object" 2> "$out/$triple.err"; then
        # The checked layout remains declared in compiler/target_abi.ve; only
        # the local backend is missing. Never report a compiled object.
        if grep -q "No available targets" "$out/$triple.err"; then
            printf '%s\tSKIP: this clang has no backend for the target\n' "$triple" >> "$out/layout-gate.txt"
            printf '%s: SKIP (missing backend)\n' "$triple"
            continue
        fi
        cat "$out/$triple.err" >&2
        exit 1
    fi
    line=$(file -b "$object")
    printf '%s\t%s\n' "$triple" "$line" >> "$out/layout-gate.txt"
    printf 'sha256 %s  %s\n' "$(shasum -a 256 "$object" | cut -d' ' -f1)" "$object" >> "$out/layout-gate.txt"
    printf '%s: %s\n' "$triple" "$line"
done
printf 'VEYRA_RUNTIME_LAYOUT_GATE_PASS\n'
