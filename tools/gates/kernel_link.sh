#!/bin/sh
# KERNEL-01 link gate. Compiles the freestanding runtime and profile startup
# objects, then links kernel and embedded images. With TEYRA_BIN set the images
# come from the branch compiler's freestanding build path; otherwise a minimal
# kernel_start stub exercises the same linker script and startup shape.
#
# The gate never installs or substitutes a linker. Without an ELF linker the
# object checks still run and the link step reports an explicit SKIP, unless
# TEYRA_KERNEL_LINK=required is set.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
clang=${TEYRA_CLANG:-${CLANG:-clang}}
out=${1:-"$root/.build/kernel-link"}
mkdir -p "$out"
receipt="$out/kernel-link.txt"
: > "$receipt"
mode=${TEYRA_KERNEL_LINK:-optional}

printf 'kernel link gate\n' >> "$receipt"
printf 'clang: %s\n' "$("$clang" --version | head -1)" >> "$receipt"

runtime="$out/runtime_freestanding32.o"
startup_c="$out/startup_kernel32.o"
startup_s="$out/startup_kernel32_asm.o"
stub="$out/kernel_start_stub.o"
status=0

common_c_flags="--target=i686-unknown-none -std=c11 -c -O2 -g -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-pie -mno-sse -mno-sse2 -mno-mmx"

if ! "$clang" $common_c_flags -DTEYRA_FREESTANDING_PROFILE=1 -DTEYRA_FREESTANDING32_ARENA_BYTES=0 \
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
check_symbol "$startup_c" "teyra_boot_main"
check_symbol "$stub" "kernel_start"
check_symbol "$runtime" "vr_fail"
check_symbol "$runtime" "vr_panic"
check_symbol "$runtime" "vr_kernel_returned"
check_symbol "$runtime" "vr_boot_invalid"
check_symbol "$runtime" "vr_kernel_exit"
check_symbol "$runtime" "vr_kernel_halt"
check_symbol "$runtime" "vr_platform_write"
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

linker=${TEYRA_FREESTANDING_LINKER:-}
if [ -z "$linker" ]; then
    found=$(command -v ld.lld 2>/dev/null || true)
    if [ -n "$found" ]; then linker=$found; fi
fi
if [ -z "$linker" ]; then
    if [ "$mode" = "required" ]; then
        printf 'FAIL: no ELF linker; set TEYRA_FREESTANDING_LINKER or install ld.lld\n' >> "$receipt"
        printf 'FAIL: no ELF linker\n' >&2
        exit 1
    fi
    printf 'LINK: SKIP (no ELF linker; set TEYRA_FREESTANDING_LINKER or install ld.lld)\n' >> "$receipt"
    printf 'LINK: SKIP (no ELF linker)\n'
    exit 0
fi
printf 'linker: %s\n' "$linker" >> "$receipt"

check_image() {
    image=$1
    wrapper=$2
    kernel=$3
    before=$status
    if ! nm "$image" 2>/dev/null | grep -q "[[:space:]]_reset\$"; then
        printf '%s\tMISSING SYMBOL _reset\n' "$image" >> "$receipt"; status=1
    fi
    if ! nm "$image" 2>/dev/null | grep -q "[[:space:]]$wrapper\$"; then
        printf '%s\tMISSING SYMBOL %s\n' "$image" "$wrapper" >> "$receipt"; status=1
    fi
    if nm "$image" 2>/dev/null | grep -q '[[:space:]]main$'; then
        printf '%s\tUNEXPECTED main\n' "$image" >> "$receipt"; status=1
    fi
    if nm -u "$image" 2>/dev/null | grep -q .; then
        printf '%s\tUNDEFINED SYMBOLS\n' "$image" >> "$receipt"
        nm -u "$image" >> "$receipt" 2>/dev/null || true
        status=1
    fi
    if command -v objdump >/dev/null 2>&1; then
        sections=$(objdump -h "$image" 2>/dev/null || true)
        printf '%s\n' "$sections" | grep -q '[.]eh_frame' && { printf '%s\tHAS .eh_frame\n' "$image" >> "$receipt"; status=1; }
        printf '%s\n' "$sections" | grep -q '[.]stack' || { printf '%s\tMISSING .stack\n' "$image" >> "$receipt"; status=1; }
        if [ "$kernel" = "1" ]; then
            printf '%s\n' "$sections" | grep -q '[.]multiboot' || { printf '%s\tMISSING .multiboot\n' "$image" >> "$receipt"; status=1; }
            # The entry is _reset in .text.entry, which follows the 12-byte
            # multiboot header, so it is not the load address 0x00100000.
            # Compare the ELF entry with the actual _reset symbol instead.
            entry=$(objdump -f "$image" 2>/dev/null | sed -n 's/^[[:space:]]*start address:*[[:space:]]*0x//p' | head -1)
            reset=$(nm "$image" 2>/dev/null | awk '$3 == "_reset" { print $1; exit }')
            if [ -z "$entry" ] || [ -z "$reset" ] || [ "$((0x$entry))" -ne "$((0x$reset))" ]; then
                printf '%s\tENTRY IS NOT _reset (%s != %s)\n' "$image" "${entry:-missing}" "${reset:-missing}" >> "$receipt"
                status=1
            fi
            multiboot=$(printf '%s\n' "$sections" | awk '$2 == ".multiboot" { print $4; exit }')
            if [ -z "$multiboot" ] || [ "$((0x$multiboot))" -lt 1048576 ] || [ "$((0x$multiboot))" -ge 1056768 ]; then
                printf '%s\tMULTIBOOT HEADER OUTSIDE FIRST 8 KiB (%s)\n' "$image" "${multiboot:-missing}" >> "$receipt"
                status=1
            fi
        else
            printf '%s\n' "$sections" | grep -q '[.]arena' && { printf '%s\tUNEXPECTED .arena\n' "$image" >> "$receipt"; status=1; }
        fi
    fi
    if [ "$status" -eq "$before" ]; then
        printf 'image %s: ok\n' "$image" >> "$receipt"
    else
        printf 'image %s: FAILED\n' "$image" >> "$receipt"
    fi
}

teyra=${TEYRA_BIN:-}
if [ -n "$teyra" ]; then
    if [ ! -x "$teyra" ]; then
        printf 'FAIL: TEYRA_BIN is not executable: %s\n' "$teyra" >&2
        exit 1
    fi
    work="$out/work"
    rm -rf "$work"
    mkdir -p "$work"
    cp -R "$root/tests/kernel/positive/boot-hello" "$work/boot-hello"
    cp -R "$root/tests/embedded/positive/no-alloc" "$work/no-alloc"
    if ! TEYRA_FREESTANDING_LINKER="$linker" TEYRA_CLANG="$clang" \
        "$teyra" build "$work/boot-hello/main.te" -o "$out/kernel-i686.elf" > "$out/kernel-build.log" 2>&1; then
        cat "$out/kernel-build.log" >&2
        printf 'KERNEL BUILD: FAILED\n' >> "$receipt"
        exit 1
    fi
    if ! TEYRA_FREESTANDING_LINKER="$linker" TEYRA_CLANG="$clang" \
        "$teyra" build "$work/no-alloc/main.te" -o "$out/embedded-armv7.elf" > "$out/embedded-build.log" 2>&1; then
        cat "$out/embedded-build.log" >&2
        printf 'EMBEDDED BUILD: FAILED\n' >> "$receipt"
        exit 1
    fi
    printf 'compiler: %s\n' "$teyra" >> "$receipt"
    printf 'artifact: %s\n' "$out/kernel-i686.elf" >> "$receipt"
    printf 'artifact: %s\n' "$out/embedded-armv7.elf" >> "$receipt"
    check_image "$out/kernel-i686.elf" "kernel_start" "1"
    check_image "$out/embedded-armv7.elf" "_start" "0"
else
    artifact="$out/kernel-i686.elf"
    script="$root/runtime/native/linker_kernel_i686.ld"
    # A plain `lld` executable is a multi-flavor driver. argv[0] selects the
    # flavor for `ld.lld`, but the real Cellar `lld` path needs `-flavor gnu`.
    set -- -static -T "$script" --no-undefined --fatal-warnings \
        "$startup_s" "$startup_c" "$runtime" "$stub" -o "$artifact"
    case "$linker" in
        */lld|lld) set -- -flavor gnu "$@" ;;
    esac
    if ! "$linker" "$@" 2> "$out/link.err"; then
        cat "$out/link.err" >&2
        printf 'LINK: FAILED\n' >> "$receipt"
        exit 1
    fi
    printf 'artifact: %s\n' "$artifact" >> "$receipt"
    check_image "$artifact" "kernel_start" "1"
fi
if [ "$status" -eq 0 ]; then printf 'LINK: OK\n' >> "$receipt"; fi
exit "$status"
