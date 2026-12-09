#!/usr/bin/env bash
# run_qemu_tests.sh - cross-build the AArch64 tests with the NDK and run them under qemu-user.
#
# WHY: the AArch64 hook backend and relocator can only be *executed* on an arm64 CPU. CI runs on
# x86_64, so we emulate the user-mode instructions (no kernel, no device) with `qemu-aarch64`.
#
# HOW IT WORKS
#   * Build: NDK toolchain, arm64-v8a, IL_QEMU_STATIC_TESTS=ON. The executables are STATIC: a
#     dynamic bionic binary needs /system/bin/linker64, which a Linux host does not have.
#   * ANDROID_PLATFORM must be >= 29: lower levels use *emulated* TLS, and bionic's static start-up
#     aborts unless the TLS segment is 64-byte aligned (see the comment in tests/check.h).
#   * Run: ctest with CMAKE_CROSSCOMPILING_EMULATOR=qemu-aarch64 (provided by the nix dev shell).
#
# What this does NOT prove: Android's SELinux policy and real instruction-cache behaviour. Those
# need a device (ROADMAP.md, ADR-0003).
#
# Usage (inside the dev shell):  nix develop -c tools/run_qemu_tests.sh
set -euo pipefail

: "${ANDROID_NDK_ROOT:?ANDROID_NDK_ROOT is not set - run this inside 'nix develop'}"
if ! command -v qemu-aarch64 >/dev/null; then
  echo "::error title=qemu-aarch64 not found::run inside 'nix develop' (flake.nix provides qemu-user)"
  exit 1
fi

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
out="$root/build/qemu-aarch64"

echo "::group::Configure (NDK, static, arm64-v8a)"
if ! cmake -S "$root" -B "$out" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_ROOT/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
  -DCMAKE_BUILD_TYPE=Debug -DIL_BUILD_TESTS=ON -DIL_QEMU_STATIC_TESTS=ON \
  -DCMAKE_CROSSCOMPILING_EMULATOR="$(command -v qemu-aarch64)" -Wno-dev; then
  echo "::error title=CMake configure failed (qemu tests)::see the CMake error above"
  exit 1
fi
echo "::endgroup::"

echo "::group::Build"
if ! cmake --build "$out"; then
  echo "::error title=NDK build of the qemu tests failed::compiler errors are in the log group above"
  exit 1
fi
echo "::endgroup::"

echo "::group::Run under qemu-aarch64"
if ! ctest --test-dir "$out" --output-on-failure; then
  echo "::error title=AArch64 tests failed under qemu-user::the failing CHECK lines (file:line) are printed above; reproduce with 'nix develop -c tools/run_qemu_tests.sh'"
  exit 1
fi
echo "::endgroup::"
