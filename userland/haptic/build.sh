#!/bin/bash
# Builds LavVibra.app and appreg on a Mac with Xcode: ./build.sh [out]. The result, LavVibra.tar, unpacks on the phone's /.
set -e
cd "$(dirname "$0")"; OUT=${1:-out}; rm -rf "$OUT/root"; APP="$OUT/root/Applications/LavVibra.app"; BIN="$OUT/root/var/root"; mkdir -p "$APP" "$BIN"
CC="xcrun -sdk iphoneos clang -arch arm64 -target arm64-apple-ios16.0 -O2 -Wall -Wextra -fobjc-arc"
$CC app/main.m -o "$APP/LavVibra" -framework UIKit -framework Foundation -framework AudioToolbox -framework CoreHaptics
cp app/Info.plist "$APP/"
codesign -s - -f --entitlements app/app.entitlements "$APP"
$CC appreg.m -o "$BIN/appreg" -framework Foundation
codesign -s - -f --entitlements appreg.entitlements "$BIN/appreg"
COPYFILE_DISABLE=1 tar cf "$OUT/LavVibra.tar" --uid 0 --gid 0 -C "$OUT/root" Applications/LavVibra.app var/root/appreg
ls -l "$OUT/LavVibra.tar"
