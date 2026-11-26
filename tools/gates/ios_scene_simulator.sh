#!/bin/bash
# Replay a packaged scene probe on one explicitly chosen, already booted
# simulator. The caller owns the simulator lifetime and must pass a fresh
# receipt directory. Expected markers are fixed strings in stdout order.
# usage: ios_scene_simulator.sh <udid> <app> <receipt-dir> <marker>...
# optional environment:
#   IOS_SCENE_URLS   newline-separated URLs opened after the first marker
#   IOS_SCENE_TIMEOUT seconds to wait for each marker (default 60)
set -euo pipefail
device="${1:?supply a booted simulator UDID}"
app="${2:?absolute path to the freshly built TeyraMobile.app}"
out="${3:?new absolute receipt directory}"
shift 3
[[ $# -ge 1 ]] || { echo 'supply at least one expected marker' >&2; exit 2; }
bundle="$(plutil -extract CFBundleIdentifier raw "$app/Info.plist")"
case "$app:$out" in /*:/*) ;; *) exit 2 ;; esac
mkdir "$out"
xcrun simctl list devices booted | grep -F "($device) (Booted)" > "$out/device.txt"
if xcrun simctl get_app_container "$device" "$bundle" app >"$out/preexisting.log" 2>&1; then
  echo 'probe bundle already installed' >&2; exit 2
fi
xcrun simctl install "$device" "$app"
trap 'xcrun simctl uninstall "$device" "$bundle" > "$out/uninstall.log" 2>&1' EXIT
SIMCTL_CHILD_TEYRA_IOS_HOST_GATE=1 xcrun simctl launch --stdout="$out/stdout.txt" --stderr="$out/stderr.txt" "$device" "$bundle" > "$out/launch.txt"
timeout="${IOS_SCENE_TIMEOUT:-60}"
wait_for() {
  local marker="$1"
  for ((i=0; i<timeout*4; i++)); do
    if grep -Fq "$marker" "$out/stdout.txt"; then return 0; fi
    sleep 0.25
  done
  echo "missing marker: $marker" >&2
  cat "$out/stderr.txt" >&2
  return 1
}
wait_for "$1"
if [[ -n "${IOS_SCENE_URLS:-}" ]]; then
  while IFS= read -r url; do
    [[ -n "$url" ]] || continue
    xcrun simctl openurl "$device" "$url" >> "$out/openurl.txt"
    sleep 1
  done <<< "$IOS_SCENE_URLS"
fi
shift
for marker in "$@"; do wait_for "$marker"; done
xcrun simctl io "$device" screenshot "$out/ui.png"
xcrun simctl terminate "$device" "$bundle"
shasum -a 256 "$app/TeyraMobile" "$app/Info.plist" "$out/ui.png" > "$out/sha256.txt"
