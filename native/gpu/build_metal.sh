#!/bin/sh
# Build the bounded Metal C ABI shim and its plain-C harness.
#
# Usage:
#   native/gpu/build_metal.sh [output-directory] [--run] [--library-only] [--arch=arm64|x86_64]
#
# The default output directory is build/native at the repository root. The
# script prints the produced library and harness paths. --run executes the
# harness with the Metal debug layer when available.

set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$script_dir/../.." && pwd)
out="$root/build/native"
run_tests=0
library_only=0
arch_args=
for argument in "$@"; do
    case "$argument" in
        --run) run_tests=1 ;;
        --library-only) library_only=1 ;;
        --arch=arm64|--arch=x86_64) arch_args="-arch ${argument#--arch=}" ;;
        --*) echo "unknown option: $argument" >&2; exit 2 ;;
        *) out=$argument ;;
    esac
done

mkdir -p "$out"
sdk=$(xcrun --sdk macosx --show-sdk-path)
common="$arch_args -mmacosx-version-min=11.0 -isysroot $sdk -O2 -Wall -Wextra -Werror -Wno-unused-parameter"

# Objective-C manual retain/release keeps ownership explicit at the ABI edge.
# shellcheck disable=SC2086
clang $common -fno-objc-arc -fblocks \
    -framework Metal -framework CoreVideo -framework QuartzCore -framework Foundation \
    -dynamiclib -install_name @rpath/libteyra_metal.dylib \
    "$root/native/gpu/metal.m" \
    -o "$out/libteyra_metal.dylib"

if [ "$library_only" -eq 1 ]; then
    printf 'shim:    %s\n' "$out/libteyra_metal.dylib"
    exit 0
fi

# The harness is C, not Objective-C: it proves the ABI is usable without
# Objective-C or Metal headers.
# shellcheck disable=SC2086
clang $common \
    -I"$root/native/gpu" \
    "$root/native/gpu/metal_test.c" \
    -L"$out" -lteyra_metal -Wl,-rpath,"$out" \
    -o "$out/metal_test"

printf 'shim:    %s\n' "$out/libteyra_metal.dylib"
printf 'harness: %s\n' "$out/metal_test"

if [ "$run_tests" -eq 1 ]; then
    MTL_DEBUG_LAYER=1 MTL_SHADER_VALIDATION=1 "$out/metal_test"
fi
