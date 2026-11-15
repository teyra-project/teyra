#!/bin/bash
# Build a standalone simulator .app or an unsigned arm64 device .app.
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
compiler="${VEYRA:?set VEYRA to an absolute compiler executable}"
out="${1:?supply a fresh absolute output directory}"
sdk="${2:-iphonesimulator}"
case "$sdk" in
  iphonesimulator) target=aarch64-apple-ios15.0-simulator ;;
  iphoneos) target=aarch64-apple-ios15.0 ;;
  *) exit 2 ;;
esac
case "$out" in /*) ;; *) exit 2 ;; esac
mkdir "$out"
app="$out/VeyraMobile.app"
mkdir "$app"
export SDKROOT="$(xcrun --sdk "$sdk" --show-sdk-path)"
export VEYRA_CLANG="$(xcrun --sdk "$sdk" --find clang)"
"$compiler" build "$repo/native/ios/navigation_example.ve" --target "$target" --release -o "$out/VeyraMobile"
cp "$out/VeyraMobile" "$app/VeyraMobile"
cp "$repo/native/ios/Info.plist" "$app/Info.plist"
plutil -lint "$app/Info.plist"
if [[ "$sdk" == iphonesimulator ]]; then codesign --force --sign - "$app"; fi
printf '%s\n' "$app"
