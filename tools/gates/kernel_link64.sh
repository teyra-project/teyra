#!/bin/sh
# KERNEL-02 link gate. Builds a loader32 + kernel64 payload pair from the
# checked runtime sources and asserts ELF32/ELF64 entry, section, PHDR and
# embedded-payload invariants. With TEYRA_BIN set it also builds the
# x86_64-boot fixture and checks the compiler-produced loader.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
out=${TEYRA_KERNEL_LINK64_OUT:-"$root/.build/kernel-link64"}
mkdir -p "$out"
receipt="$out/receipt.txt"
: > "$receipt"
mode=${TEYRA_KERNEL_LINK:-optional}

fail_or_skip() {
    message=$1
    if [ "$mode" = "optional" ]; then
        printf 'SKIP: %s (optional gate)\n' "$message" | tee -a "$receipt"
        exit 0
    fi
    printf 'FAIL: %s\n' "$message" | tee -a "$receipt" >&2
    exit 2
}

clang=${TEYRA_CLANG:-clang}
[ -x "$clang" ] || clang=$(command -v "$clang" 2>/dev/null || true)
[ -n "$clang" ] || fail_or_skip "clang is not available"
linker=${TEYRA_FREESTANDING_LINKER:-}
[ -z "$linker" ] && linker=$(command -v ld.lld 2>/dev/null || true)
[ -n "$linker" ] || fail_or_skip "ld.lld is not available"
_real=$(realpath "$linker" 2>/dev/null || true)
[ -n "$_real" ] && linker=$_real
objcopy=${TEYRA_OBJCOPY:-}
[ -z "$objcopy" ] && objcopy=$(command -v llvm-objcopy 2>/dev/null || true)
if [ -z "$objcopy" ] && [ -x /opt/homebrew/opt/llvm/bin/llvm-objcopy ]; then objcopy=/opt/homebrew/opt/llvm/bin/llvm-objcopy; fi
[ -n "$objcopy" ] || fail_or_skip "llvm-objcopy is not available"
readelf=${TEYRA_READELF:-}
[ -z "$readelf" ] && readelf=$(command -v llvm-readelf 2>/dev/null || true)
if [ -z "$readelf" ] && [ -x /opt/homebrew/opt/llvm/bin/llvm-readelf ]; then readelf=/opt/homebrew/opt/llvm/bin/llvm-readelf; fi
[ -n "$readelf" ] || fail_or_skip "llvm-readelf is not available"

flavor=""
case "$linker" in */lld|lld) flavor="-flavor gnu";; esac
printf 'compiler: %s\n' "${TEYRA_BIN:-manual-link-only}" >> "$receipt"
printf 'clang: %s\n' "$("$clang" --version | head -1)" >> "$receipt"
printf 'linker: %s\n' "$linker" >> "$receipt"

x64flags="--target=x86_64-unknown-none -std=c11 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-pie -mno-red-zone -mno-sse -mno-mmx -mno-80387 -mcmodel=small -O2 -g"
i686flags="--target=i686-unknown-none -std=c11 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-pie -fno-asynchronous-unwind-tables -mno-sse -mno-sse2 -mno-mmx -O2 -g"

"$clang" $x64flags -DTEYRA_FREESTANDING_PROFILE=1 -DTEYRA_FREESTANDING64_ARENA_BYTES=0 -c "$root/runtime/native/runtime_freestanding64.c" -o "$out/runtime64.o"
"$clang" $x64flags -c "$root/runtime/native/kernel_platform64.c" -o "$out/platform64.o"
"$clang" $x64flags -c "$root/runtime/native/startup_kernel64.c" -o "$out/startup64.o"
"$clang" --target=x86_64-unknown-none -c -O2 "$root/runtime/native/kernel64_entry.S" -o "$out/kernel64_entry.o"
"$clang" $i686flags -c "$root/runtime/native/loader32.c" -o "$out/loader32.o"
"$clang" --target=i686-unknown-none -c -O2 -fno-asynchronous-unwind-tables "$root/runtime/native/loader32.S" -o "$out/loader32_entry.o"
cat > "$out/kernel_start_stub.c" <<'EOF'
typedef unsigned long long u64;
__attribute__((noreturn)) void kernel_start(u64 *boot) {
    (void)boot;
    for (;;) { __asm__ volatile ("cli; hlt" ::: "memory"); }
}
EOF
"$clang" $x64flags -c "$out/kernel_start_stub.c" -o "$out/stub.o"

"$linker" $flavor -static -T "$root/runtime/native/linker_kernel64_payload.ld" --no-undefined --fatal-warnings \
    "$out/kernel64_entry.o" "$out/startup64.o" "$out/runtime64.o" "$out/platform64.o" "$out/stub.o" \
    -o "$out/kernel64.elf"
"$objcopy" -O binary "$out/kernel64.elf" "$out/kernel64.bin"
"$objcopy" --rename-section .data=.kernel64,alloc,load,readonly,code -I binary -O elf32-i386 \
    "$out/kernel64.bin" "$out/kernel64.bin.o"
"$linker" $flavor -m elf_i386 -static -T "$root/runtime/native/linker_loader32.ld" --no-undefined --fatal-warnings \
    "$out/loader32_entry.o" "$out/loader32.o" "$out/kernel64.bin.o" -o "$out/loader32.elf"

check_payload() {
    file=$1
    "$readelf" -h "$file" | grep -q 'ELF64' || { printf 'FAIL: %s is not ELF64\n' "$file" >&2; exit 1; }
    entry=$("$readelf" -h "$file" | sed -n 's/.*Entry point address: *//p')
    [ "$entry" = "0x200000" ] || { printf 'FAIL: payload entry %s\n' "$entry" >&2; exit 1; }
    if "$readelf" -l "$file" | grep -q 'RWE'; then printf 'FAIL: payload has an RWE segment\n' >&2; exit 1; fi
    if "$readelf" -S "$file" | grep -q '\.eh_frame'; then printf 'FAIL: payload has .eh_frame\n' >&2; exit 1; fi
    printf 'payload: ELF64 entry %s, no RWE, no .eh_frame\n' "$entry" >> "$receipt"
}
check_loader() {
    file=$1
    "$readelf" -h "$file" | grep -q 'ELF32' || { printf 'FAIL: %s is not ELF32\n' "$file" >&2; exit 1; }
    entry=$("$readelf" -h "$file" | sed -n 's/.*Entry point address: *//p')
    [ "$entry" = "0x101000" ] || { printf 'FAIL: loader entry %s\n' "$entry" >&2; exit 1; }
    "$objcopy" -O binary --only-section=.kernel64 "$file" "$out/embedded.bin"
    size=$(wc -c < "$out/embedded.bin" | tr -d ' ')
    printf 'loader: ELF32 entry %s, .kernel64 %s bytes\n' "$entry" "$size" >> "$receipt"
    if "$readelf" -S "$file" | grep -q '\.eh_frame'; then printf 'FAIL: loader has .eh_frame\n' >&2; exit 1; fi
}
check_payload "$out/kernel64.elf"
check_loader "$out/loader32.elf"
if ! cmp -s "$out/kernel64.bin" "$out/embedded.bin"; then
    printf 'FAIL: embedded .kernel64 differs from kernel64.bin\n' >&2
    exit 1
fi
printf 'embedded payload: byte-identical (%s)\n' "$(shasum -a 256 "$out/kernel64.bin" | cut -d' ' -f1)" >> "$receipt"

teyra=${TEYRA_BIN:-}
if [ -n "$teyra" ]; then
    [ -x "$teyra" ] || fail_or_skip "TEYRA_BIN is not executable"
    work="$out/work"
    rm -rf "$work"
    mkdir -p "$work"
    cp -R "$root/tests/kernel/positive/x86_64-boot" "$work/x86_64-boot"
    if ! TEYRA_FREESTANDING_LINKER="$linker" TEYRA_CLANG="$clang" TEYRA_OBJCOPY="$objcopy" \
        "$teyra" build "$work/x86_64-boot/main.te" -o "$out/compiler-loader32.elf" > "$out/compiler-build.log" 2>&1; then
        cat "$out/compiler-build.log" >&2
        printf 'FAIL: compiler x86_64 kernel build failed\n' >> "$receipt" >&2
        exit 1
    fi
    check_loader "$out/compiler-loader32.elf"
    printf 'compiler loader sha256: %s\n' "$(shasum -a 256 "$out/compiler-loader32.elf" | cut -d' ' -f1)" >> "$receipt"
fi

printf 'PASS: kernel64 link matrix\n' | tee -a "$receipt"
