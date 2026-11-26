# Builds the native GPU provider shims used by std/gpu internals.
#
# Usage: native/gpu/build.sh [output-directory] [test]
#
# macOS builds the Vulkan (MoltenVK) and OpenGL compatibility shims. Linux
# builds both shared libraries when the Vulkan loader headers are available;
# context creation outside macOS remains the host's responsibility.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
out=${1:-"$root/build/gpu-native"}
mkdir -p "$out"

case "$(uname -s)" in
    Darwin)
        vk_include=${VULKAN_INCLUDE:-/opt/homebrew/include}
        vk_library=${VULKAN_LIB:-/opt/homebrew/lib}
        vk_suffix=dylib
        vk_platform=-dynamiclib
        gl_suffix=dylib
        gl_platform=-dynamiclib
        gl_flags="-framework OpenGL -DGL_SILENCE_DEPRECATION"
        ;;
    Linux)
        vk_include=${VULKAN_INCLUDE:-/usr/include}
        vk_library=${VULKAN_LIB:-/usr/lib}
        vk_suffix=so
        vk_platform=-shared
        gl_suffix=so
        gl_platform=-shared
        gl_flags="-ldl -DGL_SILENCE_DEPRECATION"
        ;;
    *)
        echo "unsupported platform: $(uname -s)" >&2
        exit 1
        ;;
esac

if [ -f "$root/native/gpu/vulkan.c" ] && [ -f "$vk_include/vulkan/vulkan.h" ]; then
    "${CLANG:-clang}" -std=c11 -Wall -Wextra -Werror -fPIC -O2 $vk_platform \
        -I"$vk_include" -L"$vk_library" -lvulkan \
        -o "$out/libteyra_gpu_vulkan.$vk_suffix" "$root/native/gpu/vulkan.c"
    echo "$out/libteyra_gpu_vulkan.$vk_suffix"
else
    echo "vulkan shim skipped: headers or source unavailable" >&2
fi

"${CLANG:-clang}" -std=c11 -O2 -fPIC $gl_flags $gl_platform \
    "$root/native/gpu/opengl.c" -o "$out/libteyra_gpu_opengl.$gl_suffix"
echo "$out/libteyra_gpu_opengl.$gl_suffix"

if [ "${2:-}" = "test" ]; then
    if [ -f "$root/native/gpu/opengl_test.c" ]; then
        "${CLANG:-clang}" -std=c11 -O2 $gl_flags \
            "$root/native/gpu/opengl.c" "$root/native/gpu/opengl_test.c" \
            -o "$out/opengl-test"
        "$out/opengl-test"
    fi
    if [ -f "$root/native/gpu/tests/vulkan_harness.c" ]; then
        "${CLANG:-clang}" -std=c11 -Wall -Wextra -Werror -I"$vk_include" -L"$vk_library" -lvulkan \
            -o "$out/vulkan_harness" "$root/native/gpu/vulkan.c" "$root/native/gpu/tests/vulkan_harness.c"
        "$out/vulkan_harness"
    fi
fi
