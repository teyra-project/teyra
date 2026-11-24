#!/bin/sh
# KERNEL-01 link gate: build the i686 freestanding runtime/startup objects and,
# when an ELF linker is available, link a minimal kernel image. The minimal
# kernel_start stub stands in for the compiler-emitted wrapper so the gate can
# check the boot/link shape without a completed build-manager path.
#
# This gate never installs or substitutes a linker. Without an ELF linker the
# object checks still run and the link step reports SKIP.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
clang=${CLANG:-clang}
out=${1:-"$root/.build/kernel-link"}
mkdir -p "$out"
receipt="$out/kernel-link.txt"
: > "$receipt"

printf 'kernel link gate\n' >> "$receipt"
printf 'clang: %s\n' "$("$clang" --version | head -1)" >> "$receipt"

runtime="$out/runtime_freestanding32.o"
startup_c="$out/startup_kernel32.o"
startup_s="$out/startup_kernel32_asm.o"
stub="$out/kernel_start_stub.o"
status=0

common_c_flags="--target=i686-unknown-none -std=c11 -c -O2 -g -ffreestanding -fno-builtin -fno-stack-protector"

if ! "$clang" $common_c_flags -DVEYRA_FREESTANDING_PROFILE=1 -DVEYRA_FREESTANDING32_ARENA_BYTES=0 \
    "$root/runtime/native/runtime_freestanding32.c" -o "$runtime" 2> "$out/runtime.err"; then
    cat "$out/runtime.err" >&2
    printf 'runtime: COMPILE FAILED\n' >> "$receipt"
    exit 1
fi
if ! "$clang" $common_c_flags "$root/runtime/native/startup_kernel32.c" -o "$startup_c" 2> "$out/startup.err"; then
    cat "$out/startup.err" >&2
    printf 'startup: COMPILE FAILED\n' >> "$receipt"
    exit 1
fi
if ! "$clang" --target=i686-unknown-none -c -O2 -g "$root/runtime/native/startup_kernel32.S" -o "$startup_s" 2> "$out/startup-asm.err"; then
    cat "$out/startup-asm.err" >&2
    printf 'startup assembly: COMPILE FAILED\n' >> "$receipt"
    exit 1
fi
cat > "$out/kernel_start_stub.c" <<'EOF'
typedef unsigned long long u64;
__attribute__((noreturn)) void kernel_start(u64 *boot) {
    (void)boot;
    for (;;) { __asm__ volatile ("cli; hlt" ::: "memory"); }
}
EOF
if ! "$clang" $common_c_flags "$out/kernel_start_stub.c" -o "$stub" 2> "$out/stub.err"; then
    cat "$out/stub.err" >&2
    printf 'kernel stub: COMPILE FAILED\n' >> "$receipt"
    exit 1
fi

check_symbol() {
    object=$1
    symbol=$2
    if ! nm "$object" 2>/dev/null | grep -q "[[:space:]]$symbol\$"; then
        printf '%s\tMISSING SYMBOL %s\n' "$object" "$symbol" >> "$receipt"
        printf 'missing symbol %s in %s\n' "$symbol" "$object" >&2
        status=1
    fi
}
check_symbol "$startup_s" "_reset"
check_symbol "$startup_c" "veyra_boot_main"
check_symbol "$stub" "kernel_start"
check_symbol "$runtime" "vr_fail"
check_symbol "$runtime" "vr_panic"
check_symbol "$runtime" "vr_kernel_returned"
check_symbol "$runtime" "vr_boot_invalid"
check_symbol "$runtime" "vr_kernel_exit"
check_symbol "$runtime" "vr_kernel_halt"
check_symbol "$runtime" "vr_page_allocator_init"
check_symbol "$runtime" "vr_allocator_box_new"
check_symbol "$runtime" "vr_allocator_box_load"
check_symbol "$runtime" "vr_allocator_box_store"
check_symbol "$runtime" "vr_allocator_box_drop"
check_symbol "$runtime" "vr_arena_open"
check_symbol "$runtime" "vr_arena_close"
check_symbol "$runtime" "vr_static_arena_init"
check_symbol "$runtime" "__udivdi3"
check_symbol "$runtime" "__umoddi3"
check_symbol "$runtime" "__divdi3"
check_symbol "$runtime" "__moddi3"
check_symbol "$runtime" "memcpy"
check_symbol "$runtime" "memset"

if command -v objdump >/dev/null 2>&1; then
    sections=$(objdump -h "$startup_s" 2>/dev/null || true)
    printf '%s\n' "$sections" | grep -q '[.]multiboot' || { printf 'missing .multiboot section\n' >&2; status=1; }
    printf '%s\n' "$sections" | grep -q '[.]text.entry' || { printf 'missing .text.entry section\n' >&2; status=1; }
    printf '%s\n' "$sections" | grep -q '[.]text ' || { printf 'missing .text section\n' >&2; status=1; }
    printf 'sections: .multiboot .text.entry .text\n' >> "$receipt"
fi
[ "$status" -eq 0 ] || exit "$status"

linker=${VEYRA_FREESTANDING_LINKER:-}
if [ -z "$linker" ]; then
    found=$(command -v ld.lld 2>/dev/null || true)
    if [ -n "$found" ]; then linker=$found; fi
fi
if [ -z "$linker" ]; then
    printf 'LINK: SKIP (no ELF linker; set VEYRA_FREESTANDING_LINKER or install ld.lld)\n' >> "$receipt"
    printf 'LINK: SKIP (no ELF linker)\n'
    exit 0
fi

artifact="$out/kernel-i686.elf"
script="$root/runtime/native/linker_kernel_i686.ld"
if ! "$linker" -nostdlib -static -T "$script" --no-undefined --fatal-warnings \
    "$startup_s" "$startup_c" "$runtime" "$stub" -o "$artifact" 2> "$out/link.err"; then
    cat "$out/link.err" >&2
    printf 'LINK: FAILED\n' >> "$receipt"
    exit 1
fi
printf 'artifact: %s\n' "$artifact" >> "$receipt"
if nm "$artifact" | grep -q '[[:space:]]main$'; then
    printf 'linked image unexpectedly defines main\n' >&2
    status=1
fi
if nm -u "$artifact" | grep -q .; then
    printf 'linked image has undefined symbols:\n' >&2
    nm -u "$artifact" >&2
    status=1
fi
if command -v objdump >/dev/null 2>&1; then
    objdump -h "$artifact" | tee -a "$receipt" | grep -q '[.]multiboot' || { printf 'linked image lost .multiboot\n' >&2; status=1; }
    objdump -f "$artifact" | tee -a "$receipt" | grep -q '0x00100000' || { printf 'linked image entry is not 0x00100000\n' >&2; status=1; }
fi
if [ "$status" -eq 0 ]; then printf 'LINK: OK\n' >> "$receipt"; fi
exit "$status"
