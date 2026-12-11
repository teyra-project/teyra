#!/bin/bash
set -euo pipefail

if [[ $# -ne 3 ]]; then
  echo "usage: $0 <accepted-teyra-executable> <task-root> <fresh-output-root>" >&2
  exit 64
fi

teyra_bin="$1"
task_root="$2"
out_root="$3"
archive="${THORVG_ARCHIVE:-/tmp/thorvg-v1.1.2.tar.gz}"
source_tree="${THORVG_SOURCE_TREE:-/tmp/thorvg-src-1.1.2}"
local_library="${THORVG_LIBRARY_PATH:-/tmp/thorvg-build-1.1.2/src/libthorvg-1.1.dylib}"
expected_archive="cd466f4abf2522a6dcdc1a69a75d04a214b7163c89731fb8481eceaa6cb73842"
expected_library="${THORVG_EXPECTED_LIBRARY_SHA256:-e2ed31bdf7fd88168ec9fb99e8584a0fcc9fc538da56a4858ea3ae7334041bd6}"

if [[ ! -x "$teyra_bin" || ! -d "$task_root/std" || ! -f "$archive" || ! -d "$source_tree" || ! -f "$local_library" ]]; then
  echo "missing accepted compiler, task std source, pinned archive, source tree, or local library" >&2
  exit 66
fi
if [[ -z "${THORVG_BUILD_RECEIPT:-}" || ! -f "$THORVG_BUILD_RECEIPT" ]]; then
  echo "set THORVG_BUILD_RECEIPT to the successful task-local source-build receipt" >&2
  exit 66
fi
if [[ -e "$out_root" ]]; then
  echo "output path must be fresh: $out_root" >&2
  exit 73
fi

mkdir -p "$out_root/no-network/curl-bin" "$out_root/archive-source" "$out_root/package/lib" "$out_root/package/include/thorvg-1" "$out_root/package/licenses" "$out_root/package/tests" "$out_root/package/fixtures"
cat > "$out_root/no-network/curl-bin/curl" <<'GUARD'
#!/bin/sh
echo "network access blocked by ThorVG package gate" >&2
exit 97
GUARD
chmod 755 "$out_root/no-network/curl-bin/curl"
tool_bin=${THORVG_TOOL_BIN_DIR:-/usr/local/bin}
export PATH="$out_root/no-network/curl-bin:$tool_bin:/usr/bin:/bin"

archive_hash="$(/usr/bin/shasum -a 256 "$archive" | /usr/bin/awk '{print $1}')"
library_hash="$(/usr/bin/shasum -a 256 "$local_library" | /usr/bin/awk '{print $1}')"
compiler_hash="$(/usr/bin/shasum -a 256 "$teyra_bin" | /usr/bin/awk '{print $1}')"
if [[ "$archive_hash" != "$expected_archive" || "$library_hash" != "$expected_library" ]]; then
  echo "pinned local archive or dylib hash mismatch" >&2
  exit 65
fi

/usr/bin/tar -xzf "$archive" -C "$out_root/archive-source"
archive_source="$out_root/archive-source/thorvg-1.1.2"
if [[ ! -f "$archive_source/LICENSE" || ! -f "$archive_source/src/bindings/capi/thorvg_capi.h" || ! -f "$archive_source/inc/thorvg.h" ]]; then
  echo "source archive lacks expected release files" >&2
  exit 65
fi
/usr/bin/diff -qr "$source_tree" "$archive_source" > "$out_root/source-tree-diff.txt"

/bin/cp "$local_library" "$out_root/package/lib/libthorvg-1.1.dylib"
/bin/cp "$archive_source/src/bindings/capi/thorvg_capi.h" "$out_root/package/include/thorvg-1/thorvg_capi.h"
/bin/cp "$archive_source/inc/thorvg.h" "$out_root/package/include/thorvg-1/thorvg.h"
/bin/cp "$archive_source/LICENSE" "$out_root/package/licenses/LICENSE"
/bin/cp "$THORVG_BUILD_RECEIPT" "$out_root/package/BUILD-RECEIPT.txt"

library_id="$(/usr/bin/otool -D "$out_root/package/lib/libthorvg-1.1.dylib" | /usr/bin/tail -n 1)"
if [[ "$library_id" != "@rpath/libthorvg-1.1.dylib" ]]; then
  echo "unexpected install name: $library_id" >&2
  exit 65
fi
library_archs="$(/usr/bin/lipo -archs "$out_root/package/lib/libthorvg-1.1.dylib")"
if [[ "$library_archs" != "arm64" ]]; then
  echo "unexpected library architecture: $library_archs" >&2
  exit 65
fi
/usr/bin/nm -gU "$out_root/package/lib/libthorvg-1.1.dylib" > "$out_root/package-symbols.txt"
for symbol in _tvg_engine_init _tvg_engine_version _tvg_swcanvas_create _tvg_picture_load_data _tvg_animation_set_frame _tvg_lottie_animation_new; do
  if ! /usr/bin/grep -q " $symbol$" "$out_root/package-symbols.txt"; then
    echo "required public C API symbol is missing: $symbol" >&2
    exit 65
  fi
done
/usr/bin/otool -L "$out_root/package/lib/libthorvg-1.1.dylib" > "$out_root/package-dependencies.txt"
if /usr/bin/awk 'NR > 1 { if ($1 !~ /^\/usr\/lib\// && $1 !~ /^\/System\/Library\// && $1 !~ /^@rpath\/libthorvg-1\.1\.dylib$/) bad=1 } END { exit !bad }' "$out_root/package-dependencies.txt"; then
  echo "package has non-system or unexpected dynamic dependencies" >&2
  exit 65
fi

# This test overlay changes only the ThorVG library identifier to a relative
# staged path and the two newly collected module imports to task-local paths.
# Production source and shared catalogs are untouched.
/bin/cp "$task_root/std/media/svg.te" "$out_root/package/tests/media_svg.te"
/bin/cp "$task_root/std/media/lottie.te" "$out_root/package/tests/media_lottie.te"
/bin/cp "$task_root/std/media/tests/media_svg_test.te" "$out_root/package/tests/svg_test.te"
/bin/cp "$task_root/std/media/tests/media_lottie_test.te" "$out_root/package/tests/lottie_test.te"
/usr/bin/perl -pi -e 's/from "thorvg"/from "\.\.\/lib\/libthorvg-1.1.dylib"/g' "$out_root/package/tests/media_svg.te" "$out_root/package/tests/media_lottie.te"
/usr/bin/perl -pi -e 's/from "std\/media\/svg"/from "\.\/media_svg"/g' "$out_root/package/tests/svg_test.te"
/usr/bin/perl -pi -e 's/from "std\/media\/lottie"/from "\.\/media_lottie"/g' "$out_root/package/tests/lottie_test.te"
/bin/cp "$task_root/fixtures/lottie-two-color-layers.json" "$out_root/package/fixtures/lottie-two-color-layers.json"

if [[ "${DYLD_LIBRARY_PATH+x}" == x || "${DYLD_FRAMEWORK_PATH+x}" == x || "${DYLD_FALLBACK_LIBRARY_PATH+x}" == x ]]; then
  echo "dynamic loader override variables must be unset before gate execution" >&2
  exit 65
fi

receipt="$out_root/receipt.txt"
{
  echo "source_archive=$archive"
  echo "source_archive_sha256=$archive_hash"
  echo "compiler=$teyra_bin"
  echo "compiler_sha256=$compiler_hash"
  echo "compiler_version_output=$($teyra_bin --version 2>&1 | /usr/bin/tr '\n' ' ')"
  echo "clang_version_output=$(/usr/bin/clang --version 2>&1 | /usr/bin/head -n 1)"
  echo "ninja_version=$(${NINJA_BIN:-ninja} --version)"
  echo "source_archive_extraction=byte-identical to $source_tree (diff -qr exit 0)"
  echo "source_pin=ThorVG v1.1.2 tag b004a77"
  echo "source_license=MIT; package/licenses/LICENSE"
  echo "license_sha256=$(/usr/bin/shasum -a 256 "$out_root/package/licenses/LICENSE" | /usr/bin/awk '{print $1}')"
  echo "c_api_header_sha256=$(/usr/bin/shasum -a 256 "$out_root/package/include/thorvg-1/thorvg_capi.h" | /usr/bin/awk '{print $1}')"
  echo "cpp_header_sha256=$(/usr/bin/shasum -a 256 "$out_root/package/include/thorvg-1/thorvg.h" | /usr/bin/awk '{print $1}')"
  echo "library_sha256=$library_hash"
  echo "library_archs=$library_archs"
  echo "library_install_name=$library_id"
  echo "feature_profile=cpu,shared,capi,threads,svg,lottie; Meson 1.12.1 profile recorded in build receipt"
  echo "build_input=$local_library"
  echo "relocation=package tree copied to a fresh directory and loaded via module-relative dlopen path; DYLD_* overrides unset"
  echo "test_command=$teyra_bin test $out_root/relocated/tests/svg_test.te $out_root/relocated/tests/lottie_test.te --jobs 1 --memory-check"
  echo "gate_source_commit=$(/usr/bin/git -C "$task_root" rev-parse HEAD)"
  echo "build_script_sha256=$(/usr/bin/shasum -a 256 "$task_root/tools/build_thorvg_1_1_2.sh" | /usr/bin/awk '{print $1}')"
  echo "package_gate_script_sha256=$(/usr/bin/shasum -a 256 "$task_root/tools/thorvg_package_relocation_gate.sh" | /usr/bin/awk '{print $1}')"
  echo "svg_module_sha256=$(/usr/bin/shasum -a 256 "$task_root/std/media/svg.te" | /usr/bin/awk '{print $1}')"
  echo "lottie_module_sha256=$(/usr/bin/shasum -a 256 "$task_root/std/media/lottie.te" | /usr/bin/awk '{print $1}')"
  echo "lottie_fixture_sha256=$(/usr/bin/shasum -a 256 "$task_root/fixtures/lottie-two-color-layers.json" | /usr/bin/awk '{print $1}')"
} > "$receipt"

# Re-copy the complete package to a different path so the test cannot rely on
# the initial packaging location. The native import path is resolved relative
# to the task-local test-module directory, which is stable inside the package.
/bin/cp -R "$out_root/package" "$out_root/relocated"
cd "$out_root/relocated"
unset DYLD_LIBRARY_PATH DYLD_FRAMEWORK_PATH DYLD_FALLBACK_LIBRARY_PATH
export TEYRA_STD_SOURCE_DIR="$task_root/std"
"$teyra_bin" test "$out_root/relocated/tests/svg_test.te" "$out_root/relocated/tests/lottie_test.te" --jobs 1 --memory-check 2>&1 | /usr/bin/tee "$out_root/runtime.log"

echo "runtime_result=passed" >> "$receipt"
echo "runtime_log_sha256=$(/usr/bin/shasum -a 256 "$out_root/runtime.log" | /usr/bin/awk '{print $1}')" >> "$receipt"
/bin/rm -rf "$out_root/package/tests" "$out_root/package/fixtures" "$out_root/relocated/tests" "$out_root/relocated/fixtures"
echo "test_harness=removed after proof; final package contains only dylib, public headers, MIT license, and build receipt" >> "$receipt"
echo "package_tree_sha256_list_begin" >> "$receipt"
(/usr/bin/find "$out_root/relocated" -type f -print | /usr/bin/sort | while IFS= read -r file; do /usr/bin/shasum -a 256 "$file"; done) >> "$receipt"
echo "package_tree_sha256_list_end" >> "$receipt"
