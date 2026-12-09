#!/usr/bin/env bash
# build_android.sh - build libInfinityLoader.so for one or more ABIs.
#
# Run inside the nix dev shell (it provides ANDROID_NDK_ROOT):
#   nix develop -c tools/build_android.sh                 # all four ABIs
#   nix develop -c tools/build_android.sh arm64-v8a       # just one
#
# Output: build/android/<abi>/libInfinityLoader.so (verified by verify_android_lib.sh)
set -euo pipefail

: "${ANDROID_NDK_ROOT:?ANDROID_NDK_ROOT is not set - run this inside 'nix develop'}"

# Minimum Android API level. 21 (Android 5.0) equals the minSdkVersion declared in
# the AndroidManifest.xml of all five supported game APKs (verified, see ADR-0001),
# so the loader must not require anything newer than the game does.
api_level=21
abis=("$@")
[[ ${#abis[@]} -gt 0 ]] || abis=(arm64-v8a armeabi-v7a x86 x86_64)

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)

for abi in "${abis[@]}"; do
  echo "::group::Build $abi"
  out="$root/build/android/$abi"
  if ! cmake -S "$root" -B "$out" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_ROOT/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="$abi" -DANDROID_PLATFORM="android-$api_level" \
    -DCMAKE_BUILD_TYPE=Release -Wno-dev; then
    echo "::error title=CMake configure failed ($abi)::see the log group above for the compiler/CMake error"
    exit 1
  fi
  if ! cmake --build "$out"; then
    echo "::error title=NDK build failed ($abi)::compiler errors are in the log group above"
    exit 1
  fi
  echo "::endgroup::"
  "$root/tools/verify_android_lib.sh" "$abi" "$out/libInfinityLoader.so"
done
