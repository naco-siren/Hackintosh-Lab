#!/bin/bash
# Build MelfasTrackpad.kext: read the Melfas panel, publish the pointer and the Magic Trackpad 2.
# Output: Touch/Kext/build/MelfasTrackpad.kext
set -euo pipefail
cd "$(dirname "$0")"

RES="${RESOURCES:-$HOME/Projects/Hacktinosh/Resources}"
KSDK="$RES/MacKernelSDK"
if [ ! -f "$KSDK/Library/x86_64/libkmod.a" ]; then
  echo "MacKernelSDK missing at $KSDK" >&2
  echo "git clone --depth 1 https://github.com/acidanthera/MacKernelSDK \"$KSDK\"" >&2
  exit 1
fi

SDKROOT="$(xcrun --sdk macosx --show-sdk-path)"
KHDR="$SDKROOT/System/Library/Frameworks/Kernel.framework/Headers"
OUT=build
KEXT="$OUT/MelfasTrackpad.kext"
rm -rf "$OUT"
mkdir -p "$KEXT/Contents/MacOS" "$OUT/obj"

TARGET=(-target x86_64-apple-macos13.0 -isysroot "$SDKROOT")
COMMON=("${TARGET[@]}" -Os -DKERNEL -DKERNEL_PRIVATE -DDRIVER_PRIVATE -DAPPLE -DNeXT
        -DMODULE_NAME=local.hacktinosh.MelfasTrackpad -DMODULE_VERSION=1.0.0
        -mkernel -nostdinc -nostdlib -fno-builtin -fno-common
        -fno-asynchronous-unwind-tables -fno-stack-protector
        -I"$KHDR" -I"$KSDK/Headers" -I. -Wall -Wno-unknown-warning-option)

xcrun clang "${COMMON[@]}" -std=c11 -c kmod_info.c -o "$OUT/obj/kmod_info.o"
xcrun clang++ "${COMMON[@]}" -std=c++17 -fapple-kext -fno-rtti -fno-exceptions \
  -c MelfasTrackpad.cpp -o "$OUT/obj/MelfasTrackpad.o"

xcrun clang++ "${TARGET[@]}" -Xlinker -kext -nostdlib -static \
  -L"$KSDK/Library/x86_64" -lkmod \
  -L"$SDKROOT/usr/lib" -lkmodc++ \
  "$OUT/obj/kmod_info.o" "$OUT/obj/MelfasTrackpad.o" \
  -o "$KEXT/Contents/MacOS/MelfasTrackpad"

cp Info.plist "$KEXT/Contents/Info.plist"
codesign -s - --force "$KEXT"
echo "built $KEXT"
