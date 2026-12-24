#!/bin/sh
# The layer for Android applications in Lepton (quest1_android.c, issue #94, docs/lepton-prep.md).
# ANDROID_NDK: the NDK's folder, r23 or later (Linux, macOS, or Windows from Git Bash).
# VULKAN_HEADERS: Khronos' include folder; the NDK's own headers have no vk_layer.h.
# ABI: aarch64 (default), or x86_64 for Android's emulator.
# Android's loader takes only files called libVkLayer*.so.
set -e
cd "$(dirname "$0")"
: "${ANDROID_NDK:?the folder of the Android NDK}" "${VULKAN_HEADERS:=/root/Vulkan-Headers/include}"
ABI=${ABI:-aarch64}
OUT=${1:-libVkLayer_quest1_android_$ABI.so}
BIN=$(echo "$ANDROID_NDK"/toolchains/llvm/prebuilt/*/bin)
"$BIN/clang" --target="$ABI-linux-android29" -std=gnu11 -O2 -g0 -fPIC -shared -fvisibility=hidden \
	-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function \
	-I"$VULKAN_HEADERS" -o "$OUT" quest1_android.c -llog -ldl \
	-Wl,-z,defs -Wl,-soname,libVkLayer_quest1_android.so -Wl,-z,max-page-size=16384 -Wl,--exclude-libs,ALL
"$BIN/llvm-nm" -D --defined-only "$OUT"
"$BIN/llvm-readelf" -d "$OUT" | grep NEEDED
