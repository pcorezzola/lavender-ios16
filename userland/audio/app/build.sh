#!/bin/bash
# Builds LavMic.app on a Mac with Xcode: ./build.sh [out]. LavMic.tar unpacks on the phone's /; then, as root on the phone:
# /var/root/appreg /Applications/LavMic.app (appreg comes from userland/haptic).
set -e
cd "$(dirname "$0")"; OUT=${1:-out}; rm -rf "$OUT/root"; APP="$OUT/root/Applications/LavMic.app"; mkdir -p "$APP"
xcrun -sdk iphoneos clang -arch arm64 -target arm64-apple-ios16.0 -O2 -Wall -Wextra -fobjc-arc main.m -o "$APP/LavMic" \
	-framework UIKit -framework Foundation -framework AVFoundation -framework AudioToolbox -framework CoreGraphics
cp Info.plist "$APP/"
codesign -s - -f --entitlements app.entitlements "$APP"
COPYFILE_DISABLE=1 tar cf "$OUT/LavMic.tar" --uid 0 --gid 0 -C "$OUT/root" Applications/LavMic.app
