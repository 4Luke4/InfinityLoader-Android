#!/usr/bin/env bash
# verify_android_lib.sh - structural sanity checks on a built libInfinityLoader.so.
#
# Compiling successfully does not prove the library is *loadable* by Android. This
# script checks the properties that, when wrong, make the dynamic linker reject the
# library or make the game ignore it, and prints a precise reason for each failure
# (instead of a bare non-zero exit code).
#
# Usage: verify_android_lib.sh <abi> <path/to/libInfinityLoader.so>
#   abi: arm64-v8a | armeabi-v7a | x86 | x86_64
set -euo pipefail

if [[ $# -ne 2 ]]; then
  echo "usage: $0 <abi> <library.so>" >&2
  exit 2
fi
abi=$1
lib=$2

fail() {
  echo "::error title=verify_android_lib ($abi)::$*"
  echo "FAIL [$abi]: $*" >&2
  exit 1
}

[[ -f "$lib" ]] || fail "library not found: $lib"

# 1. Architecture must match the ABI folder it will be shipped in.
case "$abi" in
  arm64-v8a) want_machine='AArch64' ;;
  armeabi-v7a) want_machine='ARM' ;;
  x86) want_machine='Intel 80386' ;;
  x86_64) want_machine='Advanced Micro Devices X86-64' ;;
  *) fail "unknown ABI '$abi'" ;;
esac
machine=$(readelf -h "$lib" | sed -n 's/^ *Machine: *//p')
[[ "$machine" == "$want_machine" ]] ||
  fail "ELF machine is '$machine' but ABI $abi requires '$want_machine'"

# 2. The C ABI the clients link against must be exported.
exports=$(readelf --dyn-syms -W "$lib")
for sym in il_register_module il_loader_start; do
  grep -Eq "[[:space:]]${sym}$" <<<"$exports" || fail "required export '$sym' is missing"
done

# 3. Every PT_LOAD segment must be aligned to at least 16 KiB (0x4000), which is
#    mandatory for devices that use 16 KiB memory pages (Android 15+).
while read -r align; do
  if ((align < 0x4000)); then
    fail "a LOAD segment has alignment $align (< 0x4000): not 16 KiB page-size compatible"
  fi
done < <(readelf -lW "$lib" | awk '$1 == "LOAD" { print $NF }')

# 4. Only NDK system libraries may be needed: anything else would not exist in the
#    game process and the load would fail at runtime.
allowed='^(liblog|libm|libdl|libc)\.so$'
while read -r needed; do
  [[ "$needed" =~ $allowed ]] || fail "unexpected DT_NEEDED entry '$needed'"
done < <(readelf -d "$lib" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')

# 5. No text relocations (rejected by Android >= 6 for targetSdk >= 23).
if readelf -d "$lib" | grep -q 'TEXTREL'; then
  fail "library contains text relocations (DT_TEXTREL)"
fi

echo "OK [$abi]: $lib ($machine, exports present, 16 KiB aligned, deps clean)"
