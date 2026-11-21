#!/bin/sh
# Copy the pinned OpenSSL 3 runtime beside a Veyra Windows PE and verify the
# DLL architecture and optional pinned hashes. Usage:
#   tools/package_windows_runtime.sh <openssl-dir> <output-dir> <executable>...
# Optional: VEYRA_OPENSSL_SSL_SHA256, VEYRA_OPENSSL_CRYPTO_SHA256.
set -eu

openssl_dir=${1:?usage: package_windows_runtime.sh <openssl-dir> <output-dir> <executable>...}
out=${2:?usage: package_windows_runtime.sh <openssl-dir> <output-dir> <executable>...}
shift 2

ssl="$openssl_dir/libssl-3-x64.dll"
crypto="$openssl_dir/libcrypto-3-x64.dll"
for file in "$ssl" "$crypto"; do
    [ -f "$file" ] || { echo "missing Windows OpenSSL runtime: $file" >&2; exit 2; }
    file "$file" | grep -q 'PE32+ executable.*x86-64' || {
        echo "not an x86-64 Windows DLL: $file" >&2; exit 3;
    }
done
if [ -n "${VEYRA_OPENSSL_SSL_SHA256:-}" ]; then
    [ "$(shasum -a 256 "$ssl" | awk '{print $1}')" = "$VEYRA_OPENSSL_SSL_SHA256" ] || {
        echo "libssl-3-x64.dll SHA-256 mismatch" >&2; exit 4;
    }
fi
if [ -n "${VEYRA_OPENSSL_CRYPTO_SHA256:-}" ]; then
    [ "$(shasum -a 256 "$crypto" | awk '{print $1}')" = "$VEYRA_OPENSSL_CRYPTO_SHA256" ] || {
        echo "libcrypto-3-x64.dll SHA-256 mismatch" >&2; exit 5;
    }
fi

mkdir -p "$out"
cp "$ssl" "$crypto" "$out/"
for binary in "$@"; do
    file "$binary" | grep -q 'PE32+ executable' || {
        echo "not a Windows PE executable: $binary" >&2; exit 6;
    }
    cp "$binary" "$out/"
done

cat > "$out/runtime-manifest.json" <<EOF
{"schema":1,"runtime":"openssl-3.5.4","target":"x86_64-w64-windows-gnu","files":[
 {"name":"libssl-3-x64.dll","sha256":"$(shasum -a 256 "$ssl" | awk '{print $1}')"},
 {"name":"libcrypto-3-x64.dll","sha256":"$(shasum -a 256 "$crypto" | awk '{print $1}')"}]}
EOF
echo "WINDOWS_RUNTIME_BUNDLE_PASS $out"
