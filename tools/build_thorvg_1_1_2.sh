#!/bin/bash
set -euo pipefail

if [[ $# -ne 2 ]]; then
  echo "usage: $0 <fresh-build-root> <task-local-meson-wheel>" >&2
  exit 64
fi

build_root="$1"
wheel="$2"
archive="${THORVG_ARCHIVE:-/tmp/thorvg-v1.1.2.tar.gz}"
expected_archive="cd466f4abf2522a6dcdc1a69a75d04a214b7163c89731fb8481eceaa6cb73842"
expected_wheel="930bc7542cbd9f57009e182fd014eba48cf1a0180a7b9006d2d32d8f168d8b02"
toolchain="${MESON_TOOLCHAIN:-/tmp/thorvg-package-toolchain/meson-1.12.1}"
python="${PYTHON_BIN:-python3}"
meson_version="1.12.1"

if [[ -e "$build_root" ]]; then
  echo "build root must be fresh: $build_root" >&2
  exit 73
fi
if [[ ! -f "$archive" || ! -f "$wheel" || ! -d "$toolchain" ]]; then
  echo "missing local archive or task-local Meson wheel installation" >&2
  exit 66
fi
if [[ "$(/usr/bin/shasum -a 256 "$archive" | /usr/bin/awk '{print $1}')" != "$expected_archive" || "$(/usr/bin/shasum -a 256 "$wheel" | /usr/bin/awk '{print $1}')" != "$expected_wheel" ]]; then
  echo "archive or Meson wheel SHA-256 mismatch" >&2
  exit 65
fi
if [[ "$(PYTHONPATH="$toolchain" "$python" -m mesonbuild.mesonmain --version)" != "$meson_version" ]]; then
  echo "unexpected local Meson version" >&2
  exit 65
fi

mkdir -p "$build_root/no-network/curl-bin" "$build_root/source"
cat > "$build_root/no-network/curl-bin/curl" <<'GUARD'
#!/bin/sh
echo "network access blocked by ThorVG source build" >&2
exit 97
GUARD
chmod 755 "$build_root/no-network/curl-bin/curl"
tool_bin=${THORVG_TOOL_BIN_DIR:-/usr/local/bin}
export PATH="$build_root/no-network/curl-bin:$tool_bin:/usr/bin:/bin"
export CC=/usr/bin/clang
export CXX=/usr/bin/clang++
/usr/bin/tar -xzf "$archive" -C "$build_root/source"

source_root="$build_root/source/thorvg-1.1.2"
build_dir="$build_root/build"
install_root="$build_root/install"
/bin/mkdir -p "$build_dir"
PYTHONPATH="$toolchain" "$python" -m mesonbuild.mesonmain setup "$build_dir" "$source_root" \
  --prefix=/usr/local \
  --buildtype=release \
  --default-library=shared \
  -Dengines=cpu \
  -Dpartial=true \
  -Dloaders=svg,lottie \
  -Dthreads=true \
  -Dsimd=false \
  -Dbindings=capi \
  -Dtools= \
  -Dtests=false \
  -Dstatic=false \
  -Dfile=false \
  -Dextra=
ninja_bin=${NINJA_BIN:-ninja}
"$ninja_bin" -C "$build_dir" -j 1

library="$build_dir/src/libthorvg-1.1.dylib"
if [[ ! -f "$library" ]]; then
  echo "expected installed ThorVG dylib was not produced" >&2
  exit 65
fi
if ! /usr/bin/otool -L "$library" | /usr/bin/awk 'NR > 1 { if ($1 !~ /^\/usr\/lib\// && $1 !~ /^\/System\/Library\// && $1 !~ /^@rpath\/libthorvg-1\.1\.dylib$/) bad=1 } END { exit bad }'; then
  echo "source-built ThorVG has unexpected dynamic dependencies" >&2
  exit 65
fi

{
  echo "source_archive=$archive"
  echo "source_archive_sha256=$expected_archive"
  echo "source_archive_tree=thorvg-1.1.2"
  echo "source_archive_top_level_contents_sha256=$(/usr/bin/shasum -a 256 "$source_root/LICENSE" "$source_root/src/bindings/capi/thorvg_capi.h" "$source_root/inc/thorvg.h" | /usr/bin/awk '{print $1 ":" $2}' | /usr/bin/tr '\n' ';')"
  echo "meson_source=https://pypi.org/project/meson/1.12.1/"
  echo "meson_version=$meson_version"
  echo "meson_wheel=$wheel"
  echo "meson_wheel_sha256=$expected_wheel"
  echo "meson_license=Apache-2.0"
  echo "meson_wheel_license_sha256=$(/usr/bin/shasum -a 256 "$toolchain/meson-1.12.1.dist-info/licenses/COPYING" | /usr/bin/awk '{print $1}')"
  echo "python=$python ($($python --version 2>&1))"
  echo "ninja_version=$("$ninja_bin" --version)"
  echo "clang_version=$(/usr/bin/clang --version | /usr/bin/head -n 1)"
  echo "meson_setup=--buildtype=release --default-library=shared -Dengines=cpu -Dpartial=true -Dloaders=svg,lottie -Dthreads=true -Dsimd=false -Dbindings=capi -Dtools= -Dtests=false -Dstatic=false -Dfile=false -Dextra="
  echo "network=blocked using task-local curl guard in PATH"
  echo "build_command=$ninja_bin -C $build_dir -j 1"
  echo "install_step=omitted to preserve @rpath install name; gate stages build-tree dylib plus archived headers/license"
  echo "built_library=$library"
  echo "built_library_sha256=$(/usr/bin/shasum -a 256 "$library" | /usr/bin/awk '{print $1}')"
  echo "built_library_install_name=$(/usr/bin/otool -D "$library" | /usr/bin/tail -n 1)"
  echo "built_library_dependencies=$(/usr/bin/otool -L "$library" | /usr/bin/tail -n +2 | /usr/bin/tr '\n' ';')"
} > "$build_root/build-receipt.txt"

echo "ThorVG 1.1.2 source build passed: $build_root"
