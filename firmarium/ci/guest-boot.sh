#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Boot the accepted Android release with tools/boot_android.py (offscreen
# display, gadget engine) and wait, under a hard deadline, for the launcher to
# report sys.boot_completed. Then record the boot time, a screenshot, logcat,
# the kernel log and getprop into OUT, stop the guest, and fail unless the
# guest booted.
#
# usage: firmarium/ci/guest-boot.sh OUT BOOT_MINUTES [BOOT_ANDROID_ARGUMENT]...
#
# Extra arguments go to tools/boot_android.py (--release DIR, --instance DIR).
set -u
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd -P)
OUT=${1:?usage: guest-boot.sh OUT BOOT_MINUTES}
MINUTES=${2:?usage: guest-boot.sh OUT BOOT_MINUTES}
shift 2
SERIAL=127.0.0.1:5555
# macOS has no timeout(1); Homebrew coreutils provides gtimeout.
TIMEOUT=$(command -v timeout || command -v gtimeout) || { echo "no timeout(1)" >&2; exit 2; }
mkdir -p "$OUT"
LOG="$OUT/launcher.log"
start=$(date +%s)
python3 "$ROOT/tools/boot_android.py" --display offscreen --engine gadgets \
	--audio-output null --boot-timeout $((MINUTES * 60)) "$@" >"$LOG" 2>&1 &
launcher=$!
deadline=$((start + MINUTES * 60 + 120))
result=timeout
while [ "$(date +%s)" -lt "$deadline" ]; do
	if grep -q 'Android reached sys.boot_completed.' "$LOG" </dev/null; then
		result=booted
		break
	fi
	if grep -q 'Android did not reach sys.boot_completed.' "$LOG" </dev/null; then
		result='not-booted'
		break
	fi
	if ! kill -0 "$launcher" 2>/dev/null; then
		result='launcher-exited'
		break
	fi
	sleep 10
done
elapsed=$(($(date +%s) - start))
echo "result=$result seconds=$elapsed" | tee "$OUT/result.txt"
if adb -s "$SERIAL" get-state >/dev/null 2>&1; then
	"$TIMEOUT" 60 adb -s "$SERIAL" exec-out screencap -p >"$OUT/screen.png" 2>/dev/null || true
	"$TIMEOUT" 60 adb -s "$SERIAL" shell getprop >"$OUT/getprop.txt" 2>&1 || true
	"$TIMEOUT" 120 adb -s "$SERIAL" logcat -d -b all >"$OUT/logcat.txt" 2>&1 || true
	"$TIMEOUT" 60 adb -s "$SERIAL" shell dmesg >"$OUT/dmesg.txt" 2>&1 || true
fi
# Stop the guest: the launcher treats SIGINT as Ctrl-C.
kill -INT "$launcher" 2>/dev/null || true
i=0
while kill -0 "$launcher" 2>/dev/null && [ "$i" -lt 60 ]; do
	sleep 2
	i=$((i + 1))
done
kill -KILL "$launcher" 2>/dev/null || true
tail -n 80 "$LOG" </dev/null
[ "$result" = booted ]
