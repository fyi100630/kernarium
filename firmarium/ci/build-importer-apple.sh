#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the Firmarium importer for the application (Andarium/Config/
# Firmarium.xcconfig): the library for one SDK, merged with zstd and liblzma
# from the verified ios-importer prefix (dependencies/build-ios-importer.sh)
# into .build/firmarium-importer/<platform name>/libfirmarium.a.
#
# usage: firmarium/ci/build-importer-apple.sh ios|ios-simulator
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd -P)
PLATFORM=${1:?usage: build-importer-apple.sh ios|ios-simulator}
case "$PLATFORM" in
ios)
	SDK=iphoneos
	PREFIX="$ROOT/.build/dependencies/ios-device-arm64/importer"
	;;
ios-simulator)
	SDK=iphonesimulator
	PREFIX="$ROOT/.build/dependencies/ios-simulator-arm64/importer"
	;;
*)
	echo "build-importer-apple.sh: the platform is ios or ios-simulator" >&2
	exit 2
	;;
esac
"$ROOT/dependencies/build-ios-importer.sh" --platform "$PLATFORM" --verify-only
BUILD="$ROOT/.build/firmarium-importer/build-$SDK"
OUT="$ROOT/.build/firmarium-importer/$SDK"
cmake -S "$ROOT/firmarium/importer" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
	-DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT="$SDK" -DCMAKE_OSX_ARCHITECTURES=arm64 \
	-DCMAKE_OSX_DEPLOYMENT_TARGET=26.0 -DFIRMARIUM_IOS_IMPORTER_PREFIX="$PREFIX"
cmake --build "$BUILD"
mkdir -p "$OUT"
rm -f "$OUT/libfirmarium.a"
libtool -static -o "$OUT/libfirmarium.a" "$BUILD/libfirmarium_importer.a" \
	"$PREFIX/lib/libzstd.a" "$PREFIX/lib/liblzma.a"
lipo -info "$OUT/libfirmarium.a"
