#!/bin/sh
# Regenerates the embedded test SPIR-V header. Requires glslangValidator and
# xxd. The generated header is committed so the C harness has no shader
# compiler dependency at run time.
set -eu
cd "$(dirname "$0")"
GLSLANG=${GLSLANG:-glslangValidator}
for stage in triangle.vert triangle_indexed.vert triangle.frag increment.comp; do
    "$GLSLANG" -V --target-env vulkan1.2 "$stage" -o "$stage.spv"
done
{
    echo '// Generated from the GLSL sources in this directory with glslangValidator 16.6.0.'
    echo '// Regenerate with build_shaders.sh; do not hand edit.'
    echo '#ifndef TEYRA_GPU_VULKAN_TEST_SHADERS_H'
    echo '#define TEYRA_GPU_VULKAN_TEST_SHADERS_H'
    echo '#include <stdint.h>'
    for stage in triangle.vert triangle_indexed.vert triangle.frag increment.comp; do
        name=$(echo "$stage" | tr '.' '_')
        xxd -i -n "teyra_test_${name}_spv" "$stage.spv" \
            | sed 's/^unsigned char/static const unsigned char/; s/^unsigned int/static const unsigned int/' \
            | grep -v "_spv_len = [0-9]"
        echo "static const unsigned int teyra_test_${name}_spv_len = sizeof(teyra_test_${name}_spv);"
    done
    echo '#endif'
} > shaders.h
