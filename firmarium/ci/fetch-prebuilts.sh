#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Download the upstream release assets listed in upstream-prebuilts.tsv, check
# their SHA-256, and install them where the Apple build expects them: the
# kernel bundle under .build/kernel/artifacts, the Android release and its AOT
# artifact through android/lineage-24/tools/install-release.py.
#
# usage: firmarium/ci/fetch-prebuilts.sh DOWNLOAD_DIR
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd -P)
DL=${1:?usage: fetch-prebuilts.sh DOWNLOAD_DIR}
TAG=$(cat "$ROOT/firmarium/ci/upstream-release-tag.txt")
BASE="https://github.com/imxieyi/Kernarium/releases/download/$TAG"
mkdir -p "$DL"
grep -v '^#' "$ROOT/firmarium/ci/upstream-prebuilts.tsv" | while IFS="$(printf '\t')" read -r kind file sha; do
	[ -n "$kind" ] || continue
	if [ ! -f "$DL/$file" ]; then
		curl --fail --location --silent --show-error --retry 4 --max-time 1800 \
			-o "$DL/$file.part" "$BASE/$file"
		mv "$DL/$file.part" "$DL/$file"
	fi
	got=$(shasum -a 256 "$DL/$file" 2>/dev/null || sha256sum "$DL/$file")
	got=${got%% *}
	[ "$got" = "$sha" ] || { echo "sha256 mismatch for $file: $got" >&2; exit 1; }
	echo "verified $kind $file"
done
KERNEL=$(awk -F'\t' '$1=="kernel"{print $2}' "$ROOT/firmarium/ci/upstream-prebuilts.tsv")
RELEASE=$(awk -F'\t' '$1=="release"{print $2}' "$ROOT/firmarium/ci/upstream-prebuilts.tsv")
AOT=$(awk -F'\t' '$1=="aot"{print $2}' "$ROOT/firmarium/ci/upstream-prebuilts.tsv")
mkdir -p "$ROOT/.build/kernel/artifacts"
tar -xzf "$DL/$KERNEL" -C "$ROOT/.build/kernel/artifacts"
mkdir -p "$DL/extract"
tar -xzf "$DL/$RELEASE" -C "$DL/extract"
tar -xzf "$DL/$AOT" -C "$DL/extract"
rm -f "$DL/$RELEASE"
python3 "$ROOT/android/lineage-24/tools/install-release.py" \
	--source "$DL/extract/${RELEASE%.tar.gz}" \
	--aot-artifact "$DL/extract/${AOT%.tar.gz}"
rm -rf "$DL/extract"
