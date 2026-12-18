#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# A Guest Bundle whose system is ext4, made from the base release's own EROFS
# system, for CI to boot an ext4 Path T system without third-party firmware:
# carve the system partition, extract it with every owner, mode and extended
# attribute (SELinux labels, file capabilities), pack it with mke2fs -d, and
# import that image. Linux only (mke2fs copies extended attributes there), and
# it needs sudo for the owners and security.* attributes.
#
# usage: firmarium/ci/ext4-system-bundle.sh BASE_RELEASE BUNDLE FIRMARIUM_FS FIRMARIUM_IMPORT WORK
set -eu
BASE=${1:?usage: ext4-system-bundle.sh BASE_RELEASE BUNDLE FIRMARIUM_FS FIRMARIUM_IMPORT WORK}
BUNDLE=${2:?}
FS=${3:?}
IMPORT=${4:?}
WORK=${5:?}
mkdir -p "$WORK"
python3 - "$BASE/guest/partition-layout.json" "$BASE/guest/system.img" "$WORK/system.erofs" <<'PY'
import json, sys
layout, disk, out = sys.argv[1:4]
part = next(p for p in json.load(open(layout))["system_disk"]["partitions"] if p["name"] == "system")
with open(disk, "rb") as src, open(out, "xb") as dst:
    src.seek(part["start_bytes"])
    left = part["image_bytes"]
    while left:
        chunk = src.read(min(left, 1 << 20))
        dst.write(chunk)
        left -= len(chunk)
PY
sudo "$FS" extract "$WORK/system.erofs" "$WORK/tree"
rm -f "$WORK/system.erofs"
# Room for the tree plus a quarter, in whole MiB.
SIZE=$(( $(sudo du -sm "$WORK/tree" | cut -f1) * 5 / 4 + 64 ))
sudo mke2fs -q -t ext4 -b 4096 -L system -d "$WORK/tree" "$WORK/system.img" "${SIZE}M"
sudo rm -rf "$WORK/tree"
sudo chown "$(id -u):$(id -g)" "$WORK/system.img"
"$FS" verify "$WORK/system.img"
"$IMPORT" --quiet "$WORK/system.img" "$BUNDLE"
rm -f "$WORK/system.img"
python3 - "$BUNDLE/bundle.json" <<'PY'
import json, sys
m = json.load(open(sys.argv[1]))
parts = {p["name"]: p["filesystem"] for p in m["partitions"]}
print("bundle:", parts, m["android"]["release"], m["path"]["suggested"])
sys.exit(0 if parts.get("system") == "ext4" and m["path"]["suggested"] == "T" else 1)
PY
