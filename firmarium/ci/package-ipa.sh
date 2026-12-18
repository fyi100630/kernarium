#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Turn an unsigned Andarium.app from an Xcode archive into a sideload IPA the
# way upstream's release IPA is made: an ad-hoc signature (no team, no
# provisioning profile) on every nested Mach-O, and on the application with
# sideload.entitlements, so a sideloading tool can read which capabilities to
# request when it re-signs. Bundle identifier, display name and versions are
# rewritten in Info.plist before signing.
#
# usage: package-ipa.sh APP OUTPUT.ipa BUNDLE_ID DISPLAY_NAME VERSION BUILD
set -eu
[ "$#" -eq 6 ] || { echo "usage: package-ipa.sh APP OUTPUT.ipa BUNDLE_ID DISPLAY_NAME VERSION BUILD" >&2; exit 2; }
APP_IN=$1 OUT=$2 BUNDLE_ID=$3 NAME=$4 VERSION=$5 BUILD=$6
HERE=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
WORK=$(mktemp -d "${RUNNER_TEMP:-/tmp}/firmarium-ipa.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/Payload"
ditto "$APP_IN" "$WORK/Payload/$(basename "$APP_IN")"
APP="$WORK/Payload/$(basename "$APP_IN")"
PLIST="$APP/Info.plist"
/usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier $BUNDLE_ID" "$PLIST"
/usr/libexec/PlistBuddy -c "Delete :CFBundleDisplayName" "$PLIST" 2>/dev/null || true
/usr/libexec/PlistBuddy -c "Add :CFBundleDisplayName string $NAME" "$PLIST"
/usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $VERSION" "$PLIST"
/usr/libexec/PlistBuddy -c "Set :CFBundleVersion $BUILD" "$PLIST"
# Localized InfoPlist.strings may name the app too; drop their display name so
# the rewritten one shows in every language.
find "$APP" -name InfoPlist.strings -print | while read -r strings; do
	plutil -convert xml1 "$strings"
	/usr/libexec/PlistBuddy -c "Delete :CFBundleDisplayName" "$strings" 2>/dev/null || true
	/usr/libexec/PlistBuddy -c "Delete :CFBundleName" "$strings" 2>/dev/null || true
done
rm -rf "$APP/_CodeSignature" "$APP/embedded.mobileprovision"
# Inner code first: frameworks, dylibs and any nested bundles, deepest first.
find "$APP" -depth \( -name '*.framework' -o -name '*.dylib' -o -name '*.appex' \) -print |
	while read -r inner; do
		codesign --force --sign - --timestamp=none "$inner"
	done
codesign --force --sign - --timestamp=none --generate-entitlement-der \
	--entitlements "$HERE/sideload.entitlements" "$APP"
codesign --verify --deep --strict --verbose=2 "$APP"
ENTS=$(codesign -d --entitlements - --xml "$APP" 2>/dev/null)
for key in com.apple.developer.kernel.increased-memory-limit \
	com.apple.developer.kernel.extended-virtual-addressing get-task-allow; do
	printf '%s' "$ENTS" | grep -q "$key" || { echo "missing entitlement $key" >&2; exit 1; }
done
codesign -d --entitlements - "$APP"
mkdir -p "$(dirname "$OUT")"
(cd "$WORK" && zip -qry "$WORK/out.ipa" Payload)
mv "$WORK/out.ipa" "$OUT"
ls -l "$OUT"
