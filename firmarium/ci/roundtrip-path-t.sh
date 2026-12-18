#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Round trip of the Path T pipeline on the base release itself, so CI
# exercises import and assembly without any third-party firmware: carve the
# base system disk's system, system_ext, product and vendor partitions, pack
# them as a firmware ZIP, import it with firmarium-import, and assemble a Path
# T release with firmarium/tools/path-t-release.py. The assembled system disk
# must equal the base's byte for byte.
#
# usage: firmarium/ci/roundtrip-path-t.sh BASE_RELEASE OUTPUT_RELEASE FIRMARIUM_IMPORT WORK
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd -P)
BASE=${1:?usage: roundtrip-path-t.sh BASE_RELEASE OUTPUT_RELEASE FIRMARIUM_IMPORT WORK}
OUT=${2:?}
IMPORT=${3:?}
WORK=${4:?}
mkdir -p "$WORK/images"
python3 - "$BASE/guest/partition-layout.json" "$BASE/guest/system.img" "$WORK/images" <<'PY'
import json, sys
layout, disk, out = sys.argv[1:4]
parts = {p["name"]: p for p in json.load(open(layout))["system_disk"]["partitions"]}
with open(disk, "rb") as src:
    for name in ("system", "system_ext", "product", "vendor"):
        p = parts[name]
        src.seek(p["start_bytes"])
        left = p["image_bytes"]
        with open(f"{out}/{name}.img", "xb") as dst:
            while left:
                chunk = src.read(min(left, 1 << 20))
                dst.write(chunk)
                left -= len(chunk)
PY
(cd "$WORK/images" && zip -q -0 "$WORK/firmware.zip" system.img system_ext.img product.img vendor.img)
rm -rf "$WORK/images"
"$IMPORT" --quiet "$WORK/firmware.zip" "$WORK/bundle"
rm -f "$WORK/firmware.zip"
python3 -B "$ROOT/firmarium/tools/path-t-release.py" --bundle "$WORK/bundle" --base "$BASE" --output "$OUT"
rm -rf "$WORK/bundle"
python3 - "$BASE/guest/partition-layout.json" "$OUT/guest/partition-layout.json" <<'PY'
import json, sys
a, b = (json.load(open(p))["system_disk"]["sha256"] for p in sys.argv[1:3])
print(f"base system disk {a}\nround trip       {b}")
sys.exit(0 if a == b else 1)
PY
