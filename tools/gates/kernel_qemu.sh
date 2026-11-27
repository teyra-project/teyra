#!/bin/sh
# KERNEL-01 QEMU gate. Builds the fixture kernel images with the branch
# compiler and asserts the serial boot marker plus the isa-debug-exit status.
#
# The gate fails closed when qemu-system-i386, an ELF linker or the compiler
# under test is absent. Set TEYRA_KERNEL_QEMU=optional to record an explicit
# SKIP instead. This script never installs or substitutes a tool.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
out=${TEYRA_KERNEL_OUT:-"$root/.build/kernel-qemu"}
mkdir -p "$out"
receipt="$out/kernel-qemu.txt"
: > "$receipt"
mode=${TEYRA_KERNEL_QEMU:-required}

fail_or_skip() {
    message=$1
    if [ "$mode" = "optional" ]; then
        printf 'SKIP: %s (optional gate)\n' "$message" | tee -a "$receipt"
        exit 0
    fi
    printf 'FAIL: %s (set TEYRA_KERNEL_QEMU=optional to skip)\n' "$message" | tee -a "$receipt" >&2
    exit 2
}

qemu=$(command -v qemu-system-i386 2>/dev/null || true)
[ -n "$qemu" ] || fail_or_skip "qemu-system-i386 is not installed"

linker=${TEYRA_FREESTANDING_LINKER:-}
if [ -z "$linker" ]; then
    linker=$(command -v ld.lld 2>/dev/null || true)
fi
[ -n "$linker" ] || fail_or_skip "no ELF linker (ld.lld) is available"
_real=$(realpath "$linker" 2>/dev/null || true)
[ -n "$_real" ] && linker=$_real

clang=${TEYRA_CLANG:-clang}
if [ ! -x "$clang" ]; then
    resolved_clang=$(command -v "$clang" 2>/dev/null || true)
    [ -n "$resolved_clang" ] || fail_or_skip "clang is not available for the freestanding toolchain"
    clang=$resolved_clang
fi

printf 'qemu: %s\n' "$("$qemu" --version | head -1)" >> "$receipt"
printf 'linker: %s\n' "$linker" >> "$receipt"
printf 'clang: %s\n' "$("$clang" --version | head -1)" >> "$receipt"

artifact=${TEYRA_KERNEL_ARTIFACT:-}
if [ -n "$artifact" ]; then
    [ -f "$artifact" ] || fail_or_skip "kernel artifact not found: $artifact"
    printf 'compiler: prebuilt artifact\n' >> "$receipt"
    cases="artifact:${TEYRA_KERNEL_STATUS:-85}:${TEYRA_KERNEL_MARKER:-TEYRA-KERNEL-BOOT}:$artifact"
else
    teyra=${TEYRA_BIN:-}
    if [ -z "$teyra" ]; then
        fail_or_skip "TEYRA_BIN is unset; build a branch compiler (for example build/teyra-inline) instead of testing the seed"
    fi
    if [ ! -x "$teyra" ]; then
        fail_or_skip "TEYRA_BIN is not executable: $teyra"
    fi
    printf 'compiler: %s\n' "$teyra" >> "$receipt"
    printf 'compiler sha256: %s\n' "$(shasum -a 256 "$teyra" 2>/dev/null | cut -d' ' -f1)" >> "$receipt"
    work="$out/work"
    rm -rf "$work"
    mkdir -p "$work"
    build_one() {
        name=$1
        source="$root/tests/kernel/positive/$name"
        cp -R "$source" "$work/$name"
        if ! TEYRA_FREESTANDING_LINKER="$linker" TEYRA_CLANG="$clang" \
            "$teyra" build "$work/$name/main.te" -o "$out/$name.elf" > "$out/$name-build.log" 2>&1; then
            cat "$out/$name-build.log" >&2
            printf 'FAIL: %s kernel build failed\n' "$name" >> "$receipt"
            exit 1
        fi
        [ -f "$out/$name.elf" ] || {
            printf 'FAIL: %s kernel build produced no artifact\n' "$name" >> "$receipt" >&2
            exit 1
        }
        printf 'artifact %s: %s\n' "$name" "$(shasum -a 256 "$out/$name.elf" 2>/dev/null | cut -d' ' -f1)" >> "$receipt"
    }
    build_one boot-hello
    build_one panic-halt
    cases="boot-hello:85:TEYRA-KERNEL-BOOT:$out/boot-hello.elf
panic-halt:141:TEYRA-PANIC:$out/panic-halt.elf"
fi

timeout=${TEYRA_KERNEL_TIMEOUT:-60}
old_ifs=$IFS
IFS='
'
for line in $cases; do
    IFS=$old_ifs
    name=$(printf '%s' "$line" | cut -d: -f1)
    expected=$(printf '%s' "$line" | cut -d: -f2)
    marker=$(printf '%s' "$line" | cut -d: -f3)
    image=$(printf '%s' "$line" | cut -d: -f4-)
    serial="$out/$name-serial.log"
    : > "$serial"
    "$qemu" -machine pc -m 64M -display none -monitor none -serial "file:$serial" \
        -no-reboot -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
        -kernel "$image" > "$out/$name-qemu.log" 2>&1 &
    qpid=$!
    ( sleep "$timeout"; kill -TERM "$qpid" 2>/dev/null || true ) &
    wpid=$!
    if wait "$qpid"; then status=0; else status=$?; fi
    kill "$wpid" 2>/dev/null || true
    wait "$wpid" 2>/dev/null || true
    printf '%s: expected status %s, observed %s\n' "$name" "$expected" "$status" >> "$receipt"
    if ! grep -Fq "$marker" "$serial"; then
        printf 'FAIL: %s serial marker %s is absent\n' "$name" "$marker" | tee -a "$receipt" >&2
        exit 1
    fi
    printf '%s: marker %s\n' "$name" "$marker" >> "$receipt"
    if [ "$status" -ne "$expected" ]; then
        printf 'FAIL: %s expected QEMU status %s, observed %s\n' "$name" "$expected" "$status" | tee -a "$receipt" >&2
        exit 1
    fi
    IFS='
'
done
IFS=$old_ifs
printf 'QEMU: OK\n' >> "$receipt"
cat "$receipt"
