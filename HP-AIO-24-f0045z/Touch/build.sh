#!/bin/bash
# Build MelfasTouch.app, a menu bar driver for the HP AIO touchscreen.
# Output: Touch/build/MelfasTouch.app
set -euo pipefail
cd "$(dirname "$0")"

APP=build/MelfasTouch.app
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS"

clang -fobjc-arc -O2 -Wall -arch x86_64 -mmacosx-version-min=13.0 \
  -framework Cocoa -framework IOKit -framework ApplicationServices -framework ServiceManagement \
  -I. \
  -o "$APP/Contents/MacOS/MelfasTouch" \
  main.m TouchEngine.c

cp Info.plist "$APP/Contents/Info.plist"
codesign -s - --force --deep "$APP"
echo "built $APP"
