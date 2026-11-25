#!/bin/sh
# Build the compiler with the optimized development profile: O2 native code,
# no debug metadata, split LLVM units and the content-addressed object cache.
# Release artifacts keep their separate --release path.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
out=${1:-"$root/build/veyra-dev"}
exec "$root/bin/veyra" build "$root/compiler/main.ve" --dev -o "$out"
