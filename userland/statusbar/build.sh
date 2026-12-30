#!/bin/bash
# Builds lavstatusbar on a Mac with Xcode: ./build.sh [out]
set -e
cd "$(dirname "$0")"; OUT=${1:-out}; mkdir -p "$OUT"
xcrun -sdk iphoneos clang -arch arm64 -target arm64-apple-ios16.0 -O2 -Wall -Wextra -o "$OUT/lavstatusbar" lavstatusbar.c -framework CoreFoundation
codesign -s - -f "$OUT/lavstatusbar"
