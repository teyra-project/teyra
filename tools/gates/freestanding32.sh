#!/bin/sh
# PLATFORM-03: compile and, when a real ELF linker is available, link/run the
# freestanding 32-bit runtime. The gate never substitutes a 64-bit libc sysroot
# and never reports execution it did not perform.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
clang=${CLANG:-clang}
out=${1:-"$root/build/freestanding32"}
mkdir -p "$out"
summary="$out/freestanding32-gate.txt"
: > "$summary"

printf 'freestanding 32-bit gate\n' >> "$summary"
printf 'clang: %s\n' "$("$clang" --version | head -1)" >> "$summary"
printf 'linker: %s\n' "${TEYRA_FREESTANDING_LINKER:-<absent>}" >> "$summary"
printf 'runner: %s\n' "${TEYRA_FREESTANDING_RUNNER:-<absent>}" >> "$summary"

status=0
for triple in i686-unknown-none armv7-unknown-none riscv32-unknown-none; do
    runtime="$out/runtime-$triple.o"
    startup="$out/startup-$triple.o"
    if ! "$clang" --target="$triple" -std=c11 -ffreestanding -fno-builtin -fno-stack-protector \
        -c "$root/runtime/native/runtime_freestanding32.c" -o "$runtime" 2> "$out/$triple.err"; then
        if grep -q "No available targets" "$out/$triple.err"; then
            printf '%s\tSKIP: this clang has no backend for the target\n' "$triple" >> "$summary"
            printf '%s: SKIP (missing backend)\n' "$triple"
            continue
        fi
        cat "$out/$triple.err" >&2
        status=1
        continue
    fi
    if ! "$clang" --target="$triple" -std=c11 -ffreestanding -fno-builtin -fno-stack-protector \
        -c "$root/runtime/native/startup_freestanding32.c" -o "$startup" 2> "$out/$triple-startup.err"; then
        cat "$out/$triple-startup.err" >&2
        status=1
        continue
    fi
    printf '%s\truntime=%s\tstartup=%s\n' "$triple" "$(file -b "$runtime")" "$(file -b "$startup")" >> "$summary"
    printf 'sha256 %s  %s\n' "$(shasum -a 256 "$runtime" | cut -d' ' -f1)" "$runtime" >> "$summary"
    printf 'sha256 %s  %s\n' "$(shasum -a 256 "$startup" | cut -d' ' -f1)" "$startup" >> "$summary"
    printf '%s: objects compiled\n' "$triple"
done

linker=${TEYRA_FREESTANDING_LINKER:-}
if [ -z "$linker" ]; then
    printf 'LINK: SKIP (no ELF linker; set TEYRA_FREESTANDING_LINKER)\n' >> "$summary"
    printf 'LINK: SKIP (no ELF linker; set TEYRA_FREESTANDING_LINKER)\n'
    exit "$status"
fi

runner=${TEYRA_FREESTANDING_RUNNER:-}
# The startup calls main. Exercise the same guard used at generated entries
# and require the linker to resolve it without a hosted runtime.
cat > "$out/stack-entry.c" <<'EOF'
void vr_stack_check(void);
int main(int argc, void *argv) {
    (void)argc;
    (void)argv;
    vr_stack_check();
    return 0;
}
EOF
for triple in i686-unknown-none armv7-unknown-none riscv32-unknown-none; do
    runtime="$out/runtime-$triple.o"
    startup="$out/startup-$triple.o"
    [ -f "$runtime" ] || continue
    [ -f "$startup" ] || continue
    case "$triple" in
        i686-*) script="$root/runtime/native/linker_i686.ld" ;;
        armv7-*) script="$root/runtime/native/linker_armv7.ld" ;;
        *) script="$root/runtime/native/linker_riscv32.ld" ;;
    esac
    artifact="$out/app-$triple"
    entry="$out/stack-entry-$triple.o"
    "$clang" --target="$triple" -std=c11 -ffreestanding -fno-builtin -fno-stack-protector \
        -c "$out/stack-entry.c" -o "$entry"
    if ! "$linker" -nostdlib -static -T "$script" "$startup" "$entry" "$runtime" -o "$artifact" 2> "$out/$triple-link.err"; then
        printf '%s\tLINK FAILED: %s\n' "$triple" "$(head -1 "$out/$triple-link.err")" >> "$summary"
        status=1
        continue
    fi
    printf '%s\t%s\n' "$triple" "$(file -b "$artifact")" >> "$summary"
    if [ -n "$runner" ]; then
        if "$runner" "$artifact" >> "$summary" 2>&1; then
            printf '%s\tRUN OK\n' "$triple" >> "$summary"
        else
            printf '%s\tRUN FAILED\n' "$triple" >> "$summary"
            status=1
        fi
    else
        printf '%s\tRUN: SKIP (no runner)\n' "$triple" >> "$summary"
    fi
done
printf 'TEYRA_FREESTANDING32_GATE_DONE\n'
exit "$status"
