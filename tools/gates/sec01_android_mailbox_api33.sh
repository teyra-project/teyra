#!/bin/bash
set -euo pipefail

task_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
work_root="$task_root/.build/test-locks"
mkdir -p "$work_root"
sdk=${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$HOME/Library/Android/sdk}}
ndk="$sdk/ndk/27.1.12297006"
compiler="$(command -v "${TEYRA:-teyra}")"
clang="$ndk/toolchains/llvm/prebuilt/darwin-x86_64/bin/aarch64-linux-android21-clang"
adb="$sdk/platform-tools/adb"
emulator="$sdk/emulator/emulator"
build_tools="$sdk/build-tools/36.0.0"
android_jar="$sdk/platforms/android-33/android.jar"
java_home="${JAVA_HOME:-$(/usr/libexec/java_home)}"
javac="$java_home/bin/javac"
d8="$build_tools/d8"
avd="${TEYRA_ANDROID_AVD:-$("$emulator" -list-avds | awk '/[Aa][Pp][Ii][-_ ]?(33|Tiramisu)/ && !found { print; found=1 }')}"
[[ -n "$avd" ]] || { echo "Set TEYRA_ANDROID_AVD to an API 33 virtual device" >&2; exit 2; }
device="emulator-5554"
package="dev.teyra.mob01host"
lock="$work_root/native-slot-B.lock"

tmp="$(mktemp -d "${TMPDIR:-/tmp}/sec01-mailbox-api33.XXXXXX")"
emulator_pid=""
started_device=0

if ! mkdir "$lock"; then
  rm -rf "$tmp"
  printf 'native slot B is busy\n' >&2
  exit 73
fi
printf 'pid=%s\ncheck=android-callback-mailbox\n' "$$" > "$lock/owner"

bounded_command() {
  local output_path="$1"
  shift
  "$@" > "$output_path" 2>&1 &
  local command_pid=$!
  local poll=0
  while kill -0 "$command_pid" 2>/dev/null; do
    if [[ "$poll" -ge 30 ]]; then
      printf 'cleanup command exceeded 15-second deadline: %s\n' "$*" >> "$output_path"
      kill -TERM "$command_pid" 2>/dev/null || true
      wait "$command_pid" 2>/dev/null || true
      return 124
    fi
    sleep 0.5
    poll=$((poll + 1))
  done
  wait "$command_pid"
}

cleanup() {
  local exit_code=$?
  printf 'exit=%s shell_pid=%s emulator_pid=%s started_device=%s\n' \
    "$exit_code" "$$" "$emulator_pid" "$started_device" > "$tmp/exit-status.txt"
  trap - EXIT HUP INT TERM
  if [[ "$started_device" == "1" ]]; then
    bounded_command "$tmp/cleanup-uninstall.log" "$adb" -s "$device" uninstall "$package" || true
    bounded_command "$tmp/cleanup-emulator.log" "$adb" -s "$device" emu kill || true
  fi
  if [[ -n "$emulator_pid" ]]; then
    kill "$emulator_pid" 2>/dev/null || true
    wait "$emulator_pid" 2>/dev/null || true
  fi
  rm -f "$lock/owner"
  rmdir "$lock" 2>/dev/null || true
  printf 'receipt_dir=%s\n' "$tmp"
  exit "$exit_code"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
exec > "$tmp/run.log" 2>&1
PS4='+${BASH_SOURCE}:${LINENO}: '
set -x

cd "$task_root"
export JAVA_HOME="$java_home"
"$compiler" run tools/generate_native_sdk.te -o "$tmp/generate-native-sdk" -- --check .
"$compiler" run compiler/tests/sec01_android_host_source_check.te -o "$tmp/host-build-runner" -- \
  21 build "$clang" "$tmp/native-build"
so="$tmp/native-build/libteyra_sec01.so"
test -s "$so"
"$compiler" run tools/android_biometric_callback_dex.te -o "$tmp/dex-generator" -- \
  "$tmp/callback-dex" "$android_jar" "$javac" "$d8"
test -s "$tmp/callback-dex/dex/classes.dex"

mkdir -p "$tmp/apk/lib/arm64-v8a" "$tmp/stage"
cp "$so" "$tmp/apk/lib/arm64-v8a/libteyra_mob01_host.so"
cp "$tmp/callback-dex/dex/classes.dex" "$tmp/apk/classes.dex"
"$build_tools/aapt" package -f -M "$task_root/native/android/AndroidManifest.xml" \
  -S "$task_root/native/android/res" -I "$sdk/platforms/android-36/android.jar" \
  -F "$tmp/base.apk"
cp "$tmp/base.apk" "$tmp/stage/base.apk"
(cd "$tmp/apk" && zip -q -r "$tmp/stage/base.apk" classes.dex lib)
unzip -l "$tmp/stage/base.apk" > "$tmp/package-contents.txt"
rg -q 'lib/arm64-v8a/libteyra_mob01_host\.so' "$tmp/package-contents.txt"
rg -q 'classes\.dex' "$tmp/package-contents.txt"
"$build_tools/zipalign" -f 4 "$tmp/stage/base.apk" "$tmp/aligned.apk"
keytool -genkeypair -keystore "$tmp/test-key.jks" -storepass sec01-test-only \
  -keypass sec01-test-only -alias sec01 -dname 'CN=Teyra SEC-01 test, O=Local' \
  -keyalg RSA -keysize 2048 -validity 3650 -noprompt
"$build_tools/apksigner" sign --ks "$tmp/test-key.jks" --ks-key-alias sec01 \
  --ks-pass pass:sec01-test-only --key-pass pass:sec01-test-only \
  --out "$tmp/sec01-mailbox.apk" "$tmp/aligned.apk"
"$build_tools/apksigner" verify --verbose "$tmp/sec01-mailbox.apk" > "$tmp/apksigner-verify.log" 2>&1
unzip -l "$tmp/sec01-mailbox.apk" > "$tmp/signed-package-contents.txt"
rg -q 'lib/arm64-v8a/libteyra_mob01_host\.so' "$tmp/signed-package-contents.txt"
rg -q 'classes\.dex' "$tmp/signed-package-contents.txt"
shasum -a 256 "$compiler" "$clang" "$android_jar" "$d8" "$javac" "$so" \
  "$tmp/callback-dex/dex/classes.dex" "$tmp/sec01-mailbox.apk" > "$tmp/artifact-sha256.txt"

# Reuse the existing local Android tools/AVD. This script never stops the ADB
# server; cleanup is limited to this package and emulator process/device.
bounded_command "$tmp/adb-start.log" "$adb" start-server
ANDROID_SDK_ROOT="$sdk" ANDROID_AVD_HOME="$HOME/.android/avd" \
  "$emulator" -avd "$avd" -no-snapshot -no-window -no-audio -no-boot-anim \
  -gpu swiftshader_indirect -read-only > "$tmp/emulator.log" 2>&1 &
emulator_pid=$!
started_device=1

boot_ready=0
: > "$tmp/readiness.log"
for probe in $(seq 1 180); do
  devices_status=0; devices_output=$("$adb" devices -l 2>&1) || devices_status=$?
  state_status=0; state_output=$("$adb" -s "$device" get-state 2>&1) || state_status=$?
  boot_status=0; boot_output=$("$adb" -s "$device" shell getprop sys.boot_completed 2>&1) || boot_status=$?
  provisioned_status=0; provisioned_output=$("$adb" -s "$device" shell settings get global device_provisioned 2>&1) || provisioned_status=$?
  framework_status=0; framework_output=$("$adb" -s "$device" shell pm path android 2>&1) || framework_status=$?
  boot_value=$(printf '%s' "$boot_output" | tr -d '\r')
  provisioned_value=$(printf '%s' "$provisioned_output" | tr -d '\r')
  framework_value=$(printf '%s' "$framework_output" | tr -d '\r')
  printf 'probe=%s state=%s/%s boot=%s/%s provisioned=%s/%s framework=%s/%s devices=%s/%s\n' \
    "$probe" "$state_status" "$state_output" "$boot_status" "$boot_value" \
    "$provisioned_status" "$provisioned_value" "$framework_status" "$framework_value" \
    "$devices_status" "$devices_output" >> "$tmp/readiness.log"
  if [[ "$state_status" == "0" && "$state_output" == "device" && \
        "$boot_status" == "0" && "$boot_value" == "1" && \
        "$provisioned_status" == "0" && "$provisioned_value" == "1" && \
        "$framework_status" == "0" && "$framework_value" == package:* ]]; then
    boot_ready=1
    break
  fi
  sleep 2
done
if [[ "$boot_ready" != "1" ]]; then
  tail -30 "$tmp/readiness.log"
  echo 'API33 emulator readiness deadline expired'
  exit 1
fi

bounded_command "$tmp/old-package-uninstall.log" "$adb" -s "$device" uninstall "$package" || true
bounded_command "$tmp/logcat-clear.log" "$adb" -s "$device" logcat -c
bounded_command "$tmp/install.log" "$adb" -s "$device" install "$tmp/sec01-mailbox.apk"
bounded_command "$tmp/launch.log" "$adb" -s "$device" shell am start -W -n "$package/android.app.NativeActivity"
# Capture startup immediately: the callback lookup can fail during onCreate,
# long before the polling loop reaches its missing-callback branch.
"$adb" -s "$device" logcat -d -t 1000 > "$tmp/startup-logcat.txt" 2>&1 || true
rg -n -i 'TeyraMob01|Exception|NoSuchMethod|VerifyError|ClassNotFound|No implementation found|AndroidRuntime|biometric callback' \
  "$tmp/startup-logcat.txt" > "$tmp/startup-jni-diagnostic-log.txt" || true

for expected in \
  'jniScope active sdk=33' \
  'SEC01_MAILBOX_ATTACHED API21+' \
  'SEC01 callback native methods registered on generated callback class' \
  'SEC01_CALLBACK_JNI_OK nonterminal failure callback reached Teyra' \
  'SEC01 owner delivered nonterminal callback' \
  'strong biometric capability='; do
  matched=0
  for probe in $(seq 1 30); do
    "$adb" -s "$device" logcat -d -s TeyraMob01 > "$tmp/runtime.log" 2>&1
    if rg -Fq "$expected" "$tmp/runtime.log"; then matched=1; break; fi
    sleep 1
  done
  if [[ "$matched" != "1" ]]; then
    # ExceptionDescribe writes VM diagnostics outside the app's log tag. Keep
    # the complete device log whenever the callback gate fails so Java-side
    # lookup/verification errors are not lost to the focused app-tag polling.
    "$adb" -s "$device" logcat -d -t 1000 > "$tmp/full-logcat.txt" 2>&1 || true
    rg -n -i 'TeyraMob01|Exception|NoSuchMethod|VerifyError|ClassNotFound|No implementation found|AndroidRuntime|biometric callback' \
      "$tmp/full-logcat.txt" > "$tmp/final-jni-diagnostic-log.txt" || true
    cat "$tmp/startup-jni-diagnostic-log.txt" "$tmp/final-jni-diagnostic-log.txt" \
      > "$tmp/jni-diagnostic-log.txt"
    tail -100 "$tmp/runtime.log"
    tail -120 "$tmp/jni-diagnostic-log.txt" || true
    echo "missing expected callback host evidence: $expected"
    exit 1
  fi
done
"$adb" -s "$device" logcat -d > "$tmp/full-logcat.txt" 2>&1
cat "$tmp/artifact-sha256.txt" "$tmp/install.log" "$tmp/launch.log" "$tmp/runtime.log"
