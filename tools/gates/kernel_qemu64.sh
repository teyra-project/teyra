#!/bin/sh
# KERNEL-02 x86_64 kernel QEMU gate. Builds the loader32 ELF with the branch
# compiler and boots it under QEMU q35/TCG. The receipt records the compiler,
# loader hash, QEMU version, marker and process status. Missing tools fail
# closed in required mode; optional mode records an explicit SKIP locally.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
out=${TEYRA_KERNEL64_OUT:-"$root/.build/kernel-qemu64"}
mkdir -p "$out"
receipt="$out/receipt.txt"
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

qemu=$(command -v qemu-system-x86_64 2>/dev/null || true)
[ -n "$qemu" ] || fail_or_skip "qemu-system-x86_64 is not installed"

linker=${TEYRA_FREESTANDING_LINKER:-}
[ -z "$linker" ] && linker=$(command -v ld.lld 2>/dev/null || true)
[ -n "$linker" ] || fail_or_skip "no ELF linker (ld.lld) is available"
_real=$(realpath "$linker" 2>/dev/null || true)
[ -n "$_real" ] && linker=$_real

objcopy=${TEYRA_OBJCOPY:-}
if [ -z "$objcopy" ]; then
    objcopy=$(command -v llvm-objcopy 2>/dev/null || true)
fi
if [ -z "$objcopy" ] && [ -x /opt/homebrew/opt/llvm/bin/llvm-objcopy ]; then
    objcopy=/opt/homebrew/opt/llvm/bin/llvm-objcopy
fi
[ -n "$objcopy" ] || fail_or_skip "llvm-objcopy/objcopy is not available (set TEYRA_OBJCOPY)"
export TEYRA_OBJCOPY="$objcopy"

readelf=${TEYRA_READELF:-}
if [ -z "$readelf" ]; then
    readelf=$(command -v llvm-readelf 2>/dev/null || true)
fi
if [ -z "$readelf" ] && [ -x /opt/homebrew/opt/llvm/bin/llvm-readelf ]; then
    readelf=/opt/homebrew/opt/llvm/bin/llvm-readelf
fi
[ -n "$readelf" ] || fail_or_skip "llvm-readelf is not available"

clang=${TEYRA_CLANG:-clang}
[ -x "$clang" ] || clang=$(command -v "$clang" 2>/dev/null || true)
[ -n "$clang" ] || fail_or_skip "clang is not available for the two-stage toolchain"
export TEYRA_CLANG="$clang"

teyra=${TEYRA_BIN:-}
if [ -z "$teyra" ] || [ ! -x "$teyra" ]; then
    fail_or_skip "TEYRA_BIN must name an executable branch compiler"
fi

printf 'compiler: %s\n' "$teyra" >> "$receipt"
printf 'compiler sha256: %s\n' "$(shasum -a 256 "$teyra" | cut -d' ' -f1)" >> "$receipt"
printf 'qemu: %s\n' "$("$qemu" --version | head -1)" >> "$receipt"
printf 'linker: %s\n' "$linker" >> "$receipt"
printf 'objcopy: %s\n' "$objcopy" >> "$receipt"
printf 'clang: %s\n' "$("$clang" --version | head -1)" >> "$receipt"

work="$out/work"
rm -rf "$work"
mkdir -p "$work"

build_one() {
    name=$1
    source=${2:-"$root/tests/kernel/positive/$name"}
    cp -R "$source" "$work/$name"
    if ! TEYRA_FREESTANDING_LINKER="$linker" TEYRA_CLANG="$clang" TEYRA_OBJCOPY="$objcopy" \
        "$teyra" build "$work/$name/main.te" -o "$out/$name.elf" > "$out/$name-build.log" 2>&1; then
        cat "$out/$name-build.log" >&2
        printf 'FAIL: %s build failed\n' "$name" >> "$receipt"
        exit 1
    fi
    [ -f "$out/$name.elf" ] || {
        printf 'FAIL: %s produced no artifact\n' "$name" >> "$receipt" >&2
        exit 1
    }
    printf 'loader %s sha256: %s\n' "$name" "$(shasum -a 256 "$out/$name.elf" | cut -d' ' -f1)" >> "$receipt"
}

run_one() {
    name=$1
    expected=$2
    markers=$3
    serial="$out/$name-serial.log"
    : > "$serial"
    "$qemu" -machine q35 -accel tcg,thread=multi -cpu max -m 256M \
        -display none -monitor none -serial "file:$serial" -no-reboot \
        -device isa-debug-exit,iobase=0xf4,iosize=0x04 -smp 1 \
        -kernel "$out/$name.elf" > "$out/$name-qemu.log" 2>&1 &
    qpid=$!
    ( sleep "${TEYRA_KERNEL_TIMEOUT:-60}"; kill -TERM "$qpid" 2>/dev/null || true ) &
    wpid=$!
    status=0
    wait "$qpid" || status=$?
    kill "$wpid" 2>/dev/null || true
    wait "$wpid" 2>/dev/null || true
    printf '%s: expected status %s, observed %s\n' "$name" "$expected" "$status" >> "$receipt"
    old_ifs=$IFS
    IFS='
'
    for marker in $markers; do
        if ! grep -Fq "$marker" "$serial"; then
            IFS=$old_ifs
            printf 'FAIL: %s serial marker %s is absent\n' "$name" "$marker" | tee -a "$receipt" >&2
            exit 1
        fi
        printf '%s: marker %s\n' "$name" "$marker" >> "$receipt"
    done
    IFS=$old_ifs
    if [ "$status" -ne "$expected" ]; then
        printf 'FAIL: %s expected QEMU status %s, observed %s\n' "$name" "$expected" "$status" | tee -a "$receipt" >&2
        exit 1
    fi
}

build_one x86_64-boot
run_one x86_64-boot 101 'TEYRA-LOADER-BOOT
TEYRA-KERNEL64-BOOT
TEYRA-KERNEL64-OK'

build_one mmio-hpet
run_one mmio-hpet 105 'TEYRA-LOADER-BOOT
TEYRA-KERNEL64-BOOT
TEYRA-MMIO-OK'

build_one mmio-bounds "$root/tests/kernel/runtime/mmio-bounds"
run_one mmio-bounds 67 'TEYRA-KERNEL64-BOOT
TEYRA-FAIL 33'

build_one mmio-readonly "$root/tests/kernel/runtime/mmio-readonly"
run_one mmio-readonly 67 'TEYRA-KERNEL64-BOOT
TEYRA-FAIL 33'

build_one mmio-closed "$root/tests/kernel/runtime/mmio-closed"
run_one mmio-closed 67 'TEYRA-KERNEL64-BOOT
TEYRA-FAIL 33'

build_one mmio-volatile-readonly "$root/tests/kernel/runtime/mmio-volatile-readonly"
run_one mmio-volatile-readonly 67 'TEYRA-KERNEL64-BOOT
TEYRA-FAIL 33'

build_one mmio-window "$root/tests/kernel/runtime/mmio-window"
run_one mmio-window 67 'TEYRA-KERNEL64-BOOT
TEYRA-FAIL 33'

printf 'PASS: x86_64 QEMU matrix\n' | tee -a "$receipt"
