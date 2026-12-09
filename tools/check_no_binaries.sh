#!/usr/bin/env bash
# check_no_binaries.sh - fail if any given path is a game/binary artifact.
#
# WHY: the project is source-available and must NEVER carry Beamdog's game
# files (LICENSE.md section 4). A committed APK would also leak into every clone
# forever. This hook is the first line of defence; the release workflow has a
# second, independent guard (tools/release.py check-assets).
#
# Usage: check_no_binaries.sh <path>...
set -euo pipefail

forbidden_regex='\.(apk|aab|apks|xapk|obb|idsig|jks|keystore|p12|pfx|so|a|dex|odex|vdex|art)$'
status=0

for path in "$@"; do
  if [[ "$path" =~ $forbidden_regex ]]; then
    echo "ERROR: '$path' is a forbidden binary/artifact type." >&2
    echo "       Game files, signing keys and build outputs must never be committed." >&2
    echo "       See LICENSE.md section 4 and CONTRIBUTING.md." >&2
    status=1
  fi
done

exit "$status"
