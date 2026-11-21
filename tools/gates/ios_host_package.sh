#!/bin/bash
# Build a standalone simulator .app or an unsigned arm64 device .app.
# usage: ios_host_package.sh <fresh-output-dir> [iphonesimulator|iphoneos] [profile]
# profiles: host (default), launch-link, scene, scene-links
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
compiler="${VEYRA:?set VEYRA to an absolute compiler executable}"
out="${1:?supply a fresh absolute output directory}"
sdk="${2:-iphonesimulator}"
profile="${3:-host}"
case "$sdk" in
  iphonesimulator) target=aarch64-apple-ios15.0-simulator ;;
  iphoneos) target=aarch64-apple-ios15.0 ;;
  *) exit 2 ;;
esac
case "$profile" in
  host) source=native/ios/navigation_example.ve ;;
  launch-link) source=native/ios/launch_link_probe.ve ;;
  scene) source=native/ios/scene_windows_probe.ve ;;
  scene-links) source=native/ios/scene_window_links_probe.ve ;;
  sender) source=native/ios/launch_link_sender.ve ;;
  surface) source=native/ios/surface_probe.ve ;;
  *) echo "unknown iOS app target profile: $profile" >&2; exit 2 ;;
esac
case "$out" in /*) ;; *) exit 2 ;; esac
mkdir "$out"
app="$out/VeyraMobile.app"
mkdir "$app"
export SDKROOT="$(xcrun --sdk "$sdk" --show-sdk-path)"
export VEYRA_CLANG="$(xcrun --sdk "$sdk" --find clang)"
"$compiler" build "$repo/$source" --target "$target" --release -o "$out/VeyraMobile"
cp "$out/VeyraMobile" "$app/VeyraMobile"
# Packaging asks the typed target renderer for the profile; it never copies a
# hand-maintained probe plist.
env -u SDKROOT -u VEYRA_CLANG "$compiler" build "$repo/native/ios/app_target_package.ve" -o "$out/app-target-package"
"$out/app-target-package" "$profile" "$app"
plutil -lint "$app/Info.plist"
if [[ "$sdk" == iphonesimulator ]]; then codesign --force --sign - "$app"; fi
printf '%s\n' "$app"
