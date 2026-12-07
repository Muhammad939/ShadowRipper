#!/bin/sh
# update_catalog.sh <payload.elf> <version> [owner/repo] [asset-name]
#
# Adds or replaces one release in catalog/payload-manager.json, so Payload
# Manager users can pick any version. Other releases already in the file are
# kept, newest first. Each version has its own entry (id shadowripper-<version>).
#
# The SHA-256 is computed from the ELF you pass in, so it matches the file on
# GitHub as long as you upload that same file. The download URL is
# https://github.com/<owner/repo>/releases/download/<version>/<asset-name>.
#
# Examples:
#   sh tools/update_catalog.sh build/shadowripper.elf v1.0.2
#   sh tools/update_catalog.sh old.elf v1.0.0 Muhammad939/ShadowRipper shadowripper.elf
set -eu

elf="${1:?usage: update_catalog.sh <payload.elf> <version> [owner/repo] [asset-name]}"
ver="${2:?usage: update_catalog.sh <payload.elf> <version> [owner/repo] [asset-name]}"
repo="${3:-Muhammad939/ShadowRipper}"
asset="${4:-shadowripper-$ver.elf}"
out="$(dirname "$0")/../catalog/payload-manager.json"

case "$ver" in v*) ;; *) echo "version must start with v (e.g. v1.0.2)"; exit 1 ;; esac
[ -f "$elf" ] || { echo "not found: $elf"; exit 1; }

sum="$(shasum -a 256 "$elf" | cut -d' ' -f1)"
today="$(date +%Y-%m-%d)"

python3 - "$out" "$asset" "$ver" "$sum" "$today" "$repo" <<'PY'
import json, os, re, sys
out, asset, ver, sha, today, repo = sys.argv[1:7]

def vkey(v):
    return tuple(int(n) for n in re.findall(r"\d+", v))

payloads = []
if os.path.exists(out):
    with open(out) as f:
        payloads = json.load(f).get("payloads", [])

entry = {
    "id": f"shadowripper-{ver[1:]}",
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
}
payloads = [p for p in payloads if p.get("id") != entry["id"]] + [entry]
payloads.sort(key=lambda p: vkey(p["version"]), reverse=True)
# The newest release keeps the stable id "shadowripper" so Payload Manager
# treats an upgrade as the same payload and replaces the old file. Older
# releases get their own ids so they can still be picked.
for i, p in enumerate(payloads):
    p["id"] = "shadowripper" if i == 0 else f"shadowripper-{p['version'][1:]}"

with open(out, "w") as f:
    json.dump({"name": "ShadowRipper", "payloads": payloads}, f, indent=2)
    f.write("\n")
print(f"wrote {out}: {ver} (sha256 {sha}); {len(payloads)} version(s) in catalog")
PY
