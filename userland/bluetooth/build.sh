#!/bin/bash
# Builds the BlueTool stand-in on a Mac with Xcode: ./build.sh [out]
set -e
cd "$(dirname "$0")"; OUT=${1:-out}
mkdir -p "$OUT"
xcrun -sdk iphoneos clang -arch arm64 -target arm64-apple-ios16.0 -O2 -Wall -fblocks -o "$OUT/BlueTool" bluetool-stub.c
codesign -s - -f "$OUT/BlueTool"
