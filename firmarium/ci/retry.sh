#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Run a network-bound command (dependencies/prepare.sh) up to three times,
# waiting 30 then 90 seconds between attempts, for upstream hosts that fail
# transiently.
#
# usage: firmarium/ci/retry.sh COMMAND [ARGUMENT]...
set -u
attempt=1
for pause in 30 90 0; do
	"$@" && exit 0
	status=$?
	[ "$pause" -eq 0 ] && break
	echo "retry.sh: attempt $attempt failed with status $status; retrying in ${pause}s" >&2
	sleep "$pause"
	attempt=$((attempt + 1))
done
exit "$status"
