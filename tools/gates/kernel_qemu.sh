#!/bin/sh
# KERNEL-01 QEMU gate. Runs a prepared multiboot 1 kernel image and asserts
# the serial boot marker plus the isa-debug-exit process status.
#
# Missing qemu-system-i386 is a gate failure by default. Set
# VEYRA_KERNEL_QEMU=optional to record an explicit SKIP instead. The script
# never installs QEMU or another tool.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
out=${VEYRA_KERNEL_OUT:-"$root/.build/kernel-qemu"}
mkdir -p "$out"
receipt="$out/kernel-qemu.txt"
: > "$receipt"

mode=${VEYRA_KERNEL_QEMU:-required}
qemu=$(command -v qemu-system-i386 2>/dev/null || true)
if [ -z "$qemu" ]; then
    if [ "$mode" = "optional" ]; then
        printf 'SKIP: qemu-system-i386 is not installed (optional gate)\n' | tee -a "$receipt"
        exit 0
    fi
    printf 'FAIL: qemu-system-i386 is not installed (set VEYRA_KERNEL_QEMU=optional to skip)\n' | tee -a "$receipt" >&2
    exit 2
fi

artifact=${VEYRA_KERNEL_ARTIFACT:-}
if [ -z "$artifact" ]; then
    printf 'FAIL: set VEYRA_KERNEL_ARTIFACT to a linked kernel image (the build-manager path is not wired in this slice)\n' | tee -a "$receipt" >&2
    exit 2
fi
if [ ! -f "$artifact" ]; then
    printf 'FAIL: kernel artifact not found: %s\n' "$artifact" | tee -a "$receipt" >&2
    exit 2
fi

expected_status=${VEYRA_KERNEL_STATUS:-85}
marker=${VEYRA_KERNEL_MARKER:-VEYRA-KERNEL-BOOT}
timeout=${VEYRA_KERNEL_TIMEOUT:-60}
serial="$out/serial.log"
: > "$serial"

printf 'qemu: %s\n' "$("$qemu" --version | head -1)" >> "$receipt"
printf 'artifact: %s\n' "$artifact" >> "$receipt"
printf 'marker: %s\n' "$marker" >> "$receipt"
printf 'status: %s\n' "$expected_status" >> "$receipt"

"$qemu" -machine pc -m 64M -display none -monitor none -serial "file:$serial" \
    -no-reboot -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
    -kernel "$artifact" > "$out/qemu.log" 2>&1 &
qpid=$!
( sleep "$timeout"; kill -TERM "$qpid" 2>/dev/null || true ) &
wpid=$!
if wait "$qpid"; then status=0; else status=$?; fi
kill "$wpid" 2>/dev/null || true
wait "$wpid" 2>/dev/null || true

printf 'observed status: %s\n' "$status" >> "$receipt"
if ! grep -q "$marker" "$serial"; then
    printf 'FAIL: serial marker %s is absent\n' "$marker" | tee -a "$receipt" >&2
    exit 1
fi
printf 'serial marker: %s\n' "$marker" >> "$receipt"
if [ "$status" -ne "$expected_status" ]; then
    printf 'FAIL: expected QEMU status %s, observed %s\n' "$expected_status" "$status" | tee -a "$receipt" >&2
    exit 1
fi
printf 'QEMU: OK\n' >> "$receipt"
cat "$receipt"
