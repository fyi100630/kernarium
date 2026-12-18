#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Round trip of the Path T pipeline on the base release itself, so CI
# exercises import and assembly without any third-party firmware: the base's
# own partitions as a firmware ZIP (firmware-zip.sh), imported with
# firmarium-import and assembled into a Path T release with
# firmarium/tools/path-t-release.py. The assembled system disk
# must equal the base's byte for byte.
#
# usage: firmarium/ci/roundtrip-path-t.sh BASE_RELEASE OUTPUT_RELEASE FIRMARIUM_IMPORT WORK
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd -P)
BASE=${1:?usage: roundtrip-path-t.sh BASE_RELEASE OUTPUT_RELEASE FIRMARIUM_IMPORT WORK}
OUT=${2:?}
IMPORT=${3:?}
WORK=${4:?}
mkdir -p "$WORK"
"$ROOT/firmarium/ci/firmware-zip.sh" "$BASE" "$WORK/firmware.zip"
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
