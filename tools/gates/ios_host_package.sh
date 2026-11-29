#!/bin/bash
# Build a standalone simulator .app or an unsigned arm64 device .app.
# usage: ios_host_package.sh <fresh-output-dir> [iphonesimulator|iphoneos] [profile]
# profiles: host (default), launch-link, scene, scene-links, surface, ui-host
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
compiler="${TEYRA:?set TEYRA to an absolute compiler executable}"
out="${1:?supply a fresh absolute output directory}"
sdk="${2:-iphonesimulator}"
profile="${3:-host}"
case "$sdk" in
  iphonesimulator) target=aarch64-apple-ios15.0-simulator ;;
  iphoneos) target=aarch64-apple-ios15.0 ;;
  *) exit 2 ;;
esac
case "$profile" in
  host) source=native/ios/navigation_example.te ;;
  launch-link) source=native/ios/launch_link_probe.te ;;
  scene) source=native/ios/scene_windows_probe.te ;;
  scene-links) source=native/ios/scene_window_links_probe.te ;;
  sender) source=native/ios/launch_link_sender.te ;;
  surface) source=native/ios/surface_probe.te ;;
  ui-host) source=native/ios/ui_host_probe.te ;;
  *) echo "unknown iOS app target profile: $profile" >&2; exit 2 ;;
esac
case "$out" in /*) ;; *) exit 2 ;; esac
mkdir "$out"
app="$out/TeyraMobile.app"
mkdir "$app"
export SDKROOT="$(xcrun --sdk "$sdk" --show-sdk-path)"
export TEYRA_CLANG="$(xcrun --sdk "$sdk" --find clang)"
"$compiler" build "$repo/$source" --target "$target" --release -o "$out/TeyraMobile"
cp "$out/TeyraMobile" "$app/TeyraMobile"
# Packaging asks the typed target renderer for the profile; it never copies a
# hand-maintained probe plist.
env -u SDKROOT -u TEYRA_CLANG "$compiler" build "$repo/native/ios/app_target_package.te" -o "$out/app-target-package"
package_profile="$profile"
if [[ "$profile" == "ui-host" ]]; then package_profile=host; fi
"$out/app-target-package" "$package_profile" "$app"
plutil -lint "$app/Info.plist"
if [[ "$sdk" == iphonesimulator ]]; then codesign --force --sign - "$app"; fi
printf '%s\n' "$app"
