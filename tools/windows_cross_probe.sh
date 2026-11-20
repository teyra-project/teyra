#!/bin/sh
# Reproducible LLVM-MinGW Windows cross-build probe. Wine execution is Wine
# evidence, not a physical Windows run.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
compiler=${VEYRA:-"$root/bin/veyra"}
toolchain=${LLVM_MINGW:?set LLVM_MINGW to the llvm-mingw stage directory}
clang="$toolchain/bin/x86_64-w64-mingw32-clang"
wine=${WINE:-wine}
out=${OUT:-"$root/build/windows_cross_probe.exe"}

test -x "$compiler" || { echo "missing Veyra compiler: $compiler" >&2; exit 2; }
test -x "$clang" || { echo "missing cross clang: $clang" >&2; exit 2; }

VEYRA_CLANG="$clang" "$compiler" build "$root/tools/windows_cross_probe.ve" \
    --target x86_64-w64-windows-gnu -o "$out"
printf 'artifact: %s\n' "$out"
file "$out"
"$wine" "$out" | tee "$out.log" | grep -q 'WINDOWS_CROSS_OK'
printf 'WINDOWS_CROSS_PROBE_PASS\n'
