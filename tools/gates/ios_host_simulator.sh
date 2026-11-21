#!/bin/bash
# Test one explicitly chosen, already booted simulator. Refuse to replace an
# existing installation; remove only this gate's installation on exit.
set -euo pipefail
device="${1:?supply a booted simulator UDID}"
app="${2:?absolute path to the freshly built VeyraMobile.app}"
out="${3:?new absolute receipt directory}"
bundle="$(plutil -extract CFBundleIdentifier raw "$app/Info.plist")"
case "$app:$out" in /*:/*) ;; *) exit 2 ;; esac
[[ "$(plutil -extract CFBundleIdentifier raw "$app/Info.plist")" == "$bundle" ]]
mkdir "$out"
xcrun simctl list devices booted | grep -F "($device) (Booted)" > "$out/device.txt"
if xcrun simctl get_app_container "$device" "$bundle" app >"$out/preexisting.log" 2>&1; then
  echo 'probe bundle already installed' >&2; exit 2
fi
xcrun simctl install "$device" "$app"
trap 'xcrun simctl uninstall "$device" "$bundle" > "$out/uninstall.log" 2>&1' EXIT
SIMCTL_CHILD_VEYRA_IOS_HOST_GATE=1 xcrun simctl launch --stdout="$out/stdout.txt" --stderr="$out/stderr.txt" "$device" "$bundle" > "$out/launch.txt"
ready=0
for ((i=0;i<40;i++)); do
  if grep -Fq 'ios.window.tabs' "$out/stdout.txt" && grep -Fq 'ios.controls.focus.input.push.tabs.pop' "$out/stdout.txt"; then ready=1;break;fi
  sleep 0.25
done
[[ "$ready" == 1 ]] || { cat "$out/stderr.txt" >&2;exit 1; }
xcrun simctl io "$device" screenshot "$out/ui.png"
xcrun simctl terminate "$device" "$bundle"
shasum -a 256 "$app/VeyraMobile" "$app/Info.plist" "$out/ui.png" > "$out/sha256.txt"
