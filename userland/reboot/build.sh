#!/bin/sh
# Build lavreboot for the phone (macOS with Xcode). Usage: build.sh OUTDIR
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?usage: build.sh OUTDIR}
mkdir -p "$out"
xcrun -sdk iphoneos clang -arch arm64 -miphoneos-version-min=14.0 -Os -Wall \
	-Wno-deprecated-declarations -o "$out/lavreboot" "$here/lavreboot.c"
codesign -f -s - "$out/lavreboot"
