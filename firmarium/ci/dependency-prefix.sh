#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Reuse or build one dependency prefix. A prefix restored from an older cache
# entry is kept when its builder verifies it against the current manifest
# rows of its product (the builders reuse a verified prefix and touch nothing);
# otherwise it is removed, the product's sources are prepared (with retries,
# PREPARE_ARCHIVES naming extra archive manifests) and the prefix is built.
#
# usage: firmarium/ci/dependency-prefix.sh PREFIX PRODUCT BUILD_COMMAND [ARGUMENT]...
set -u
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd -P)
PREFIX=${1:?usage: dependency-prefix.sh PREFIX PRODUCT BUILD_COMMAND [ARGUMENT]...}
PRODUCT=${2:?}
shift 2
if [ -e "$PREFIX" ]; then
	if "$@"; then
		echo "dependency-prefix.sh: reused the verified $PRODUCT prefix"
		exit 0
	fi
	echo "dependency-prefix.sh: the restored $PRODUCT prefix does not verify; rebuilding" >&2
	rm -rf -- "$PREFIX"
fi
for archives in ${PREPARE_ARCHIVES:-}; do
	"$ROOT/firmarium/ci/retry.sh" "$ROOT/dependencies/prepare.sh" --archive-manifest "$archives" || exit 1
done
"$ROOT/firmarium/ci/retry.sh" "$ROOT/dependencies/prepare.sh" --product "$PRODUCT" || exit 1
"$@"
