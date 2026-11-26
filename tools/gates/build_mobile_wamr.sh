#!/bin/bash
# Build the documented upstream artifact. Inputs are a clean pinned checkout
# and a fresh output directory. No generated or downloaded native app code.
set -euo pipefail
src="${1:?WAMR checkout}"; out="${2:?new output directory}"; platform="${3:?macos, ios, ios-simulator or android}"
rev=8c18e3f68b16c4bcaf05996b2636f6ed2b4cf629
[[ "$(git -C "$src" rev-parse HEAD)" == "$rev" ]]
[[ -z "$(git -C "$src" status --porcelain --untracked-files=normal)" ]]
mkdir "$out"
case "$platform" in
  macos) os=(-DWAMR_BUILD_PLATFORM=darwin) ;;
  ios|ios-simulator)
    sdk=iphoneos; [[ "$platform" == ios-simulator ]] && sdk=iphonesimulator
    os=(-DWAMR_BUILD_PLATFORM=darwin -DCMAKE_SYSTEM_NAME=iOS "-DCMAKE_OSX_SYSROOT=$(xcrun --sdk "$sdk" --show-sdk-path)" -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 -DWAMR_BUILD_TARGET=AARCH64) ;;
  android)
    os=(-DWAMR_BUILD_PLATFORM=android
        "-DCMAKE_TOOLCHAIN_FILE=${ANDROID_NDK_ROOT:?select the Android NDK}/build/cmake/android.toolchain.cmake"
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-21 -DWAMR_BUILD_TARGET=AARCH64
        "-DCMAKE_C_STANDARD_LIBRARIES=-latomic -lm -llog") ;;
  *) exit 2 ;;
esac
cmake -S "$src" -B "$out/build" -DBUILD_SHARED_LIBS=ON -DCMAKE_BUILD_TYPE=Release \
    -DWAMR_BUILD_INTERP=1 -DWAMR_BUILD_FAST_INTERP=0 -DWAMR_BUILD_INSTRUCTION_METERING=1 \
    -DWAMR_BUILD_AOT=0 -DWAMR_BUILD_JIT=0 -DWAMR_BUILD_FAST_JIT=0 -DWAMR_BUILD_LIBC_WASI=0 \
    -DWAMR_BUILD_LIBC_BUILTIN=0 -DWAMR_BUILD_LIB_PTHREAD=0 -DWAMR_BUILD_THREAD_MGR=0 \
    -DWAMR_BUILD_MULTI_MODULE=0 -DWAMR_BUILD_SHARED_MEMORY=0 -DWAMR_BUILD_SIMD=0 \
    -DWAMR_BUILD_REF_TYPES=0 -DWAMR_BUILD_MINI_LOADER=0 -DWAMR_DISABLE_HW_BOUND_CHECK=1 "${os[@]}"
cmake --build "$out/build" --config Release --parallel 1 --target vmlib
case "$platform" in
  macos) cp "$out/build/libiwasm.dylib" "$out/libiwasm.dylib" ;;
  android) cp "$out/build/libiwasm.so" "$out/libiwasm.so" ;;
  ios|ios-simulator)
    framework="$out/iwasm.framework";mkdir "$framework";cp "$out/build/libiwasm.dylib" "$framework/iwasm"
    install_name_tool -id '@rpath/iwasm.framework/iwasm' "$framework/iwasm"
    plutil -create xml1 "$framework/Info.plist"
    for row in CFBundleExecutable:iwasm CFBundleIdentifier:dev.teyra.wamr CFBundlePackageType:FMWK CFBundleVersion:1 CFBundleShortVersionString:2.4.4 MinimumOSVersion:15.0; do
      plutil -insert "${row%%:*}" -string "${row#*:}" "$framework/Info.plist"
    done
    if [[ "$platform" == ios-simulator ]]; then codesign --force --sign - "$framework"; fi ;;
esac
