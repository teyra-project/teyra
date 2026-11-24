#!/bin/sh
# Builds the Veyra Vulkan provider shim as a shared library. The library is
# loaded by std/gpu/internal/vulkan_loader; it is not linked into portable code.
#
# Usage: native/gpu/build.sh [output-directory]
# Environment: CLANG (default clang), VULKAN_INCLUDE (default /opt/homebrew/include),
#              VULKAN_LIB (default /opt/homebrew/lib)
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
out=${1:-"$root/build/gpu-vulkan"}
mkdir -p "$out"
case "$(uname -s)" in
    Darwin)
        suffix=dylib
        platform=-dynamiclib
        include=${VULKAN_INCLUDE:-/opt/homebrew/include}
        library=${VULKAN_LIB:-/opt/homebrew/lib}
        flags="-I$include -L$library -lvulkan"
        ;;
    Linux)
        suffix=so
        platform=-shared
        include=${VULKAN_INCLUDE:-/usr/include}
        library=${VULKAN_LIB:-/usr/lib}
        flags="-I$include -L$library -lvulkan -Wl,-rpath,$library"
        ;;
    *)
        echo "unsupported platform: $(uname -s)" >&2
        exit 1
        ;;
esac
"${CLANG:-clang}" -std=c11 -Wall -Wextra -Werror -fPIC -O2 $platform \
    $flags -o "$out/libveyra_gpu_vulkan.$suffix" "$root/native/gpu/vulkan.c"
echo "$out/libveyra_gpu_vulkan.$suffix"
