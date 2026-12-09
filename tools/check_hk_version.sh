#!/usr/bin/env bash
# check_hk_version.sh - fail early, with a readable message, when hk.pkl and the hk
# binary come from different hk releases.
#
# hk.pkl imports its Pkl schema from a pinned hk release package, while the `hk`
# binary comes from nixpkgs (flake.lock). A flake update that moves hk would otherwise
# surface as an obscure Pkl evaluation error in every lint run.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)

pinned=$(sed -n 's#.*hk/releases/download/v\([0-9][0-9.]*\)/hk@.*#\1#p' "$root/hk.pkl" | sort -u)
if [[ -z "$pinned" || $(wc -l <<<"$pinned") -ne 1 ]]; then
  echo "::error file=hk.pkl,title=hk schema pin::expected exactly one pinned hk release in hk.pkl, found: '${pinned}'"
  exit 1
fi

installed=$(hk --version | awk '{print $2}')
if [[ "$installed" != "$pinned" ]]; then
  echo "::error file=hk.pkl,title=hk version mismatch::hk.pkl pins hk $pinned but the dev shell provides hk $installed. Update the two package URLs in hk.pkl to v$installed (and re-run 'hk check --all')."
  exit 1
fi
echo "ok: hk $installed matches the schema pinned in hk.pkl"
