#!/bin/bash
# Builds LavenderCam.app on macOS with Xcode: ./build.sh [out]
set -euo pipefail
cd "$(dirname "$0")"
OUT="${1:-out}"
APP="$OUT/LavenderCam.app"
rm -rf "$APP"
mkdir -p "$APP"
SDK="$(xcrun --sdk iphoneos --show-sdk-path)"

xcrun --sdk iphoneos clang -arch arm64 -isysroot "$SDK" -miphoneos-version-min=16.0 \
    -O2 -Wall -Wextra -fobjc-arc \
    -I../../../drivers/camera -I.. \
    -framework UIKit -framework Foundation -framework CoreGraphics \
    main.m -o "$APP/LavenderCam"
cp Info.plist "$APP/Info.plist"
codesign -f -s - "$APP"
ls -lh "$APP/LavenderCam" "$APP/Info.plist"
