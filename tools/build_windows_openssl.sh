#!/bin/sh
# Build a pinned OpenSSL 3 runtime for x86-64 Windows with LLVM-MinGW.
# Usage: LLVM_MINGW=<stage> tools/build_windows_openssl.sh <source.tar.gz> <output-parent>
set -eu

archive=${1:?usage: build_windows_openssl.sh <openssl-3.5.4.tar.gz> <output-parent>}
out=${2:?usage: build_windows_openssl.sh <openssl-3.5.4.tar.gz> <output-parent>}
toolchain=${LLVM_MINGW:?set LLVM_MINGW to the llvm-mingw stage directory}
prefix=${out%/}/openssl-3.5.4
work=${out%/}/openssl-3.5.4-build

expected=967311f84955316969bdb1d8d4b983718ef42338639c621ec4c34fddef355e99
actual=$(shasum -a 256 "$archive" | awk '{print $1}')
[ "$actual" = "$expected" ] || { echo "OpenSSL source SHA-256 mismatch: $actual" >&2; exit 2; }

rm -rf "$work"
mkdir -p "$work"
tar -C "$work" -xzf "$archive"
cd "$work/openssl-3.5.4"
PATH="$toolchain/bin:$PATH" ./Configure mingw64 \
    --cross-compile-prefix=x86_64-w64-mingw32- \
    --prefix="$prefix" --openssldir="$prefix/ssl" \
    no-tests no-docs no-apps
PATH="$toolchain/bin:$PATH" make -j4
mkdir -p "$prefix/bin"
cp libssl-3-x64.dll libcrypto-3-x64.dll "$prefix/bin/"
shasum -a 256 "$prefix/bin/libssl-3-x64.dll" "$prefix/bin/libcrypto-3-x64.dll"
echo "WINDOWS_OPENSSL_BUILD_PASS $prefix/bin"
