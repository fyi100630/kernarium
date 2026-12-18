#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# A firmware ZIP made of the base release's own partitions, so CI imports a
# firmware without any third-party one: system, system_ext, product and vendor
# carved from the release's system disk, stored uncompressed.
#
# usage: firmarium/ci/firmware-zip.sh BASE_RELEASE OUTPUT.zip
set -eu
BASE=${1:?usage: firmware-zip.sh BASE_RELEASE OUTPUT.zip}
OUT=${2:?usage: firmware-zip.sh BASE_RELEASE OUTPUT.zip}
WORK=$(mktemp -d "${RUNNER_TEMP:-/tmp}/firmware-zip.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
python3 - "$BASE/guest/partition-layout.json" "$BASE/guest/system.img" "$WORK" <<'PY'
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
OUT_DIR=$(CDPATH='' cd -- "$(dirname -- "$OUT")" && pwd -P)
(cd "$WORK" && zip -q -0 "$OUT_DIR/$(basename -- "$OUT")" system.img system_ext.img product.img vendor.img)
