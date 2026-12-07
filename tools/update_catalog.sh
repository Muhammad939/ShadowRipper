#!/bin/sh
# update_catalog.sh <payload.elf> <version> [owner/repo]
#
# Rewrites catalog/payload-manager.json for a new release so Payload Manager
# users see the update. It computes the SHA-256 of the ELF you are releasing,
# so the checksum always matches the file on GitHub.
#
# Example (after building and creating the release asset):
#   sh tools/update_catalog.sh build/shadowripper.elf v1.0.2
#
# The download URL is built from the tag and the asset name, so upload the
# ELF to the release as shadowripper-<version>.elf before committing.
set -eu

elf="${1:?usage: update_catalog.sh <payload.elf> <version> [owner/repo]}"
ver="${2:?usage: update_catalog.sh <payload.elf> <version> [owner/repo]}"
repo="${3:-Muhammad939/ShadowRipper}"
out="$(dirname "$0")/../catalog/payload-manager.json"

case "$ver" in v*) ;; *) echo "version must start with v (e.g. v1.0.2)"; exit 1 ;; esac
[ -f "$elf" ] || { echo "not found: $elf"; exit 1; }

asset="shadowripper-$ver.elf"
sum="$(shasum -a 256 "$elf" | cut -d' ' -f1)"
today="$(date +%Y-%m-%d)"

python3 - "$out" "$asset" "$ver" "$sum" "$today" "$repo" <<'PY'
import json, sys
out, asset, ver, sha, today, repo = sys.argv[1:7]
catalog = {
    "name": "ShadowRipper",
    "payloads": [{
        "id": "shadowripper",
        "name": "ShadowRipper",
        "filename": asset,
        "url": f"https://github.com/{repo}/releases/download/{ver}/{asset}",
        "version": ver,
        "last_update": today,
        "description": "Dumps owned discs, installed games and PKGs to exFAT USB in ShadowMountPlus layout, with SHA-256 verification.",
        "category": "Utilities & Tools",
        "checksum": sha,
        "author": repo.split("/")[0],
        "source": f"https://github.com/{repo}",
    }],
}
with open(out, "w") as f:
    json.dump(catalog, f, indent=2)
    f.write("\n")
print(f"wrote {out}: {ver}, sha256 {sha}")
PY
