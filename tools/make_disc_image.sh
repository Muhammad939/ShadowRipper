#!/bin/sh
# make_disc_image.sh <dump-folder> <output.iso>
#
# The PS5 cannot burn discs (its drive is read-only for writing purposes and
# there is no system API for it), so disc archiving happens on a computer:
# copy the dump off the USB drive, then build a UDF image and burn it with
# your usual tool (Finder/Disk Utility, ImgBurn, K3b, growisofs, ...).
#
# UDF is used because ISO9660 cannot hold files over 4 GiB, and game dumps
# often contain larger files. A single-layer BD-R holds 25 GB, BD-R DL 50 GB,
# BDXL 100/128 GB; large games need BDXL or must be split across discs.
#
# The .sha256 manifest next to the dump is copied into the image too, so the
# disc can be verified later with:  cd <mounted-disc>/<ID> && shasum -a 256 -c ../<ID>.sha256
set -eu

if [ $# -ne 2 ]; then
  echo "usage: $0 <dump-folder> <output.iso>" >&2
  exit 1
fi
src="${1%/}"
out="$2"
id="$(basename "$src")"
manifest="$(dirname "$src")/$id.sha256"

[ -d "$src" ] || { echo "not a folder: $src" >&2; exit 1; }

stage="$(mktemp -d)"
trap 'rm -rf "$stage"' EXIT
# Hard-link instead of copying when possible to save space/time.
mkdir -p "$stage/$id"
cp -R -l "$src/." "$stage/$id/" 2>/dev/null || cp -R "$src/." "$stage/$id/"
[ -f "$manifest" ] && cp "$manifest" "$stage/"

size_kb=$(du -sk "$stage" | cut -f1)
echo "Image payload: $((size_kb / 1024)) MiB"
if [ "$size_kb" -gt 24400000 ]; then
  echo "warning: larger than a single-layer BD-R (25 GB); use BD-R DL/BDXL or split" >&2
fi

case "$(uname -s)" in
  Darwin)
    hdiutil makehybrid -udf -udf-volume-name "$id" -o "$out" "$stage"
    ;;
  *)
    if command -v xorriso >/dev/null 2>&1; then
      # xorriso writes ISO9660+Joliet; -iso-level 3 allows files > 4 GiB.
      xorriso -as mkisofs -iso-level 3 -J -joliet-long -V "$id" -o "$out" "$stage"
    elif command -v mkudffs >/dev/null 2>&1; then
      echo "Use mkudffs + a loop mount to build a UDF image; see README." >&2
      exit 1
    else
      echo "install xorriso (apt install xorriso / brew install xorriso)" >&2
      exit 1
    fi
    ;;
esac
echo "Wrote $out"
