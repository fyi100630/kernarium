#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the authenticated zstd and xz (liblzma) decoders the Firmarium
# importer links, for arm64 iOS.
# The script is offline: it accepts only the already verified dependency
# sources maintained by dependencies/prepare.sh.
set -eu

ROOT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
SOURCE_ROOT=${UML_DEPENDENCY_SOURCE_ROOT:-"$ROOT_DIR/external/sources"}
PREFIX=${UML_IOS_IMPORTER_DEPENDENCY_PREFIX:-}
WORK_ROOT=${UML_IOS_IMPORTER_DEPENDENCY_BUILD_ROOT:-"$ROOT_DIR/.build/dependency-build/ios-importer"}
VERIFY_SCRIPT="$ROOT_DIR/dependencies/cmake/VerifyIosImporterPrefix.cmake"
JOBS=${UML_IOS_IMPORTER_DEPENDENCY_JOBS:-8}
DEPLOYMENT_TARGET=26.0
PLATFORM=ios-simulator
VERIFY_ONLY=0

fail() {
	printf '%s\n' "dependencies/build-ios-importer.sh: $*" >&2
	exit 1
}

usage() {
	printf '%s\n' \
		"Usage: dependencies/build-ios-importer.sh [options]" \
		"" \
		"Options:" \
		"  --platform NAME    ios-simulator (default) or ios" \
		"  --source-root PATH  Verified dependency source trees" \
		"  --prefix PATH       Output prefix" \
		"  --work-root PATH    Temporary build parent" \
		"  --jobs NUMBER       Parallel build jobs (default: 8)" \
		"  --verify-only       Verify an existing prefix" \
		"  -h, --help          Show this help"
}

while [ "$#" -gt 0 ]; do
	case "$1" in
	--platform)
		[ "$#" -ge 2 ] || fail "--platform requires ios or ios-simulator"
		PLATFORM=$2
		shift 2
		;;
	--source-root)
		[ "$#" -ge 2 ] || fail "--source-root requires a path"
		SOURCE_ROOT=$2
		shift 2
		;;
	--prefix)
		[ "$#" -ge 2 ] || fail "--prefix requires a path"
		PREFIX=$2
		shift 2
		;;
	--work-root)
		[ "$#" -ge 2 ] || fail "--work-root requires a path"
		WORK_ROOT=$2
		shift 2
		;;
	--jobs)
		[ "$#" -ge 2 ] || fail "--jobs requires a positive integer"
		JOBS=$2
		shift 2
		;;
	--verify-only)
		VERIFY_ONLY=1
		shift
		;;
	-h | --help)
		usage
		exit 0
		;;
	*) fail "unknown option: $1" ;;
	esac
done

case "$JOBS" in
'' | *[!0-9]*) fail "jobs must be a positive integer" ;;
esac
[ "$JOBS" -gt 0 ] || fail "jobs must be a positive integer"
[ "$(uname -s)" = Darwin ] || fail "the importer build requires macOS"
case "$(uname -m)" in
arm64 | aarch64) ;;
*) fail "the iOS importer build requires an arm64 host" ;;
esac
case "$PLATFORM" in
ios-simulator)
	SDK_NAME=iphonesimulator
	CMAKE_SYSROOT=iphonesimulator
	RECEIPT_NAME=ios-simulator-importer-arm64.tsv
	DEFAULT_PREFIX="$ROOT_DIR/.build/dependencies/ios-simulator-arm64/importer"
	;;
ios)
	SDK_NAME=iphoneos
	CMAKE_SYSROOT=iphoneos
	RECEIPT_NAME=ios-device-importer-arm64.tsv
	DEFAULT_PREFIX="$ROOT_DIR/.build/dependencies/ios-device-arm64/importer"
	;;
*) fail "platform must be ios or ios-simulator" ;;
esac
RECEIPT="$ROOT_DIR/dependencies/platforms/$RECEIPT_NAME"
if [ -z "$PREFIX" ]; then
	PREFIX=$DEFAULT_PREFIX
fi
[ -r "$RECEIPT" ] || fail "platform receipt is unavailable: $RECEIPT"

PREFIX_PARENT=$(dirname -- "$PREFIX")
# Verification writes nothing, not even the parent of an absent prefix, and a
# build creates that parent only once its inputs have verified.
if [ -e "$PREFIX" ] || [ -L "$PREFIX" ]; then
	PREFIX_PARENT=$(CDPATH= cd -- "$PREFIX_PARENT" && pwd -P)
	PREFIX="$PREFIX_PARENT/$(basename -- "$PREFIX")"
elif [ "$VERIFY_ONLY" -eq 1 ]; then
	fail "prefix to verify does not exist: $PREFIX"
fi

verify_prefix() {
	cmake -DPREFIX="$1" -DSOURCE_ROOT="$ROOT_DIR" \
		-DPLATFORM="$PLATFORM" -P "$VERIFY_SCRIPT"
}

if [ "$VERIFY_ONLY" -eq 1 ]; then
	verify_prefix "$PREFIX"
	printf '%s\n' "verified iOS importer dependency prefix: $PREFIX"
	exit 0
fi

if [ -e "$PREFIX" ] || [ -L "$PREFIX" ]; then
	verify_prefix "$PREFIX" ||
		fail "existing prefix is invalid and was left untouched: $PREFIX"
	printf '%s\n' "reusing verified iOS importer dependency prefix: $PREFIX"
	exit 0
fi

"$ROOT_DIR/dependencies/prepare.sh" --product ios-importer \
	--root "$SOURCE_ROOT" --verify

. "$ROOT_DIR/dependencies/build-common.sh"

find_tool CMAKE cmake
find_tool NINJA ninja
find_tool XCRUN xcrun
find_tool PYTHON python3

SDK_ROOT=$($XCRUN --sdk "$SDK_NAME" --show-sdk-path)
[ -d "$SDK_ROOT" ] || fail "xcrun returned an invalid $PLATFORM SDK"
mkdir -p -- "$WORK_ROOT" "$PREFIX_PARENT"
WORK_ROOT=$(CDPATH= cd -- "$WORK_ROOT" && pwd -P)
PREFIX_PARENT=$(CDPATH= cd -- "$PREFIX_PARENT" && pwd -P)
PREFIX="$PREFIX_PARENT/$(basename -- "$PREFIX")"
TEMP_ROOT=$(mktemp -d "$WORK_ROOT/source-build.XXXXXX")
STAGE=$(mktemp -d "$PREFIX_PARENT/.ios-importer-prefix.XXXXXX")
cleanup() {
	if [ -n "${TEMP_ROOT:-}" ] && [ -d "$TEMP_ROOT" ]; then
		rm -rf -- "$TEMP_ROOT"
	fi
	if [ -n "${STAGE:-}" ] && [ -d "$STAGE" ]; then
		rm -rf -- "$STAGE"
	fi
}
trap cleanup EXIT HUP INT TERM

BUILDS="$TEMP_ROOT/builds"
mkdir -p -- "$BUILDS" "$STAGE/share/uml-dependencies"

cmake_ios() {
	"$CMAKE" -G Ninja -DCMAKE_MAKE_PROGRAM="$NINJA" \
		-DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_INSTALL_PREFIX="$STAGE" \
		-DCMAKE_INSTALL_LIBDIR=lib \
		-DCMAKE_SYSTEM_NAME=iOS \
		-DCMAKE_OSX_SYSROOT="$CMAKE_SYSROOT" \
		-DCMAKE_OSX_ARCHITECTURES=arm64 \
		-DCMAKE_OSX_DEPLOYMENT_TARGET="$DEPLOYMENT_TARGET" \
		-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
		-DBUILD_SHARED_LIBS=OFF "$@"
}

printf '%s\n' "building zstd 1.5.7 for $PLATFORM"
cmake_ios -S "$SOURCE_ROOT/zstd/build/cmake" -B "$BUILDS/zstd" \
	-DZSTD_BUILD_STATIC=ON -DZSTD_BUILD_SHARED=OFF \
	-DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_TESTS=OFF -DZSTD_BUILD_CONTRIB=OFF \
	-DZSTD_LEGACY_SUPPORT=OFF -DZSTD_MULTITHREAD_SUPPORT=OFF
"$CMAKE" --build "$BUILDS/zstd" --parallel "$JOBS"
"$CMAKE" --install "$BUILDS/zstd"

printf '%s\n' "building xz 5.8.5 (liblzma) for $PLATFORM"
cmake_ios -S "$SOURCE_ROOT/xz" -B "$BUILDS/xz" \
	-DXZ_NLS=OFF -DXZ_DOC=OFF -DXZ_TOOL_XZ=OFF -DXZ_TOOL_XZDEC=OFF \
	-DXZ_TOOL_LZMADEC=OFF -DXZ_TOOL_LZMAINFO=OFF -DXZ_TOOL_SCRIPTS=OFF \
	-DXZ_TOOL_SYMLINKS=OFF -DXZ_TOOL_SYMLINKS_LZMA=OFF -DBUILD_TESTING=OFF
"$CMAKE" --build "$BUILDS/xz" --parallel "$JOBS"
"$CMAKE" --install "$BUILDS/xz"

cp "$ROOT_DIR/dependencies/manifest.tsv" \
	"$STAGE/share/uml-dependencies/manifest.tsv"
cp "$RECEIPT" \
	"$STAGE/share/uml-dependencies/$RECEIPT_NAME"
publish_verified "$STAGE" "$PREFIX" verify_prefix \
	"iOS importer dependency prefix"
