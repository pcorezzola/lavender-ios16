#!/bin/bash
# Builds LavenderAudio.driver (and the lavplay and lavrec test tools) on a Mac with Xcode: ./build.sh [out]
set -e
cd "$(dirname "$0")"; OUT=${1:-out}; B=$OUT/LavenderAudio.driver
mkdir -p "$B"
CC="xcrun -sdk iphoneos clang -arch arm64 -target arm64-apple-ios16.0 -O2 -Wall"
$CC -std=gnu11 -Wextra -Wno-four-char-constants -Wno-multichar -bundle -o "$B/LavenderAudio" LavenderAudio.c -framework CoreFoundation
cp Info.plist "$B/"; codesign -s - -f "$B"
$CC -fobjc-arc -o "$OUT/lavplay" lavplay.m -framework Foundation -framework AudioToolbox -framework AVFoundation
codesign -s - -f "$OUT/lavplay"
$CC -fobjc-arc -o "$OUT/lavrec" lavrec.m -framework Foundation -framework AVFoundation
codesign -s - -f "$OUT/lavrec"
COPYFILE_DISABLE=1 tar cf "$OUT/LavenderAudio.tar" -C "$OUT" LavenderAudio.driver
