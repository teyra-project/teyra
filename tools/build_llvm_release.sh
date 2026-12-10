#!/bin/sh
# Build the optional native release helper against the companion LLVM tools.
set -eu

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    printf 'usage: %s <output> [llvm-config]\n' "$0" >&2
    exit 2
fi

output=$1
config=$(command -v "${2:-llvm-config}")
root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
bin=$("$config" --bindir)
include=$("$config" --includedir)
library=$("$config" --link-shared --libfiles)
libdir=$("$config" --libdir)
version=$("$config" --version)
stage=$(mktemp -d "${output}.build.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
"$bin/clang++" -std=c++17 -O2 -isystem "$include" "$root/llvm_release.cpp" \
    "$library" -Xlinker -rpath -Xlinker "$libdir" -o "$stage/teyra-llvm-release"
test "$("$stage/teyra-llvm-release" --version)" = "teyra-llvm-release/v2 $version"
mv -f -- "$stage/teyra-llvm-release" "$output"
