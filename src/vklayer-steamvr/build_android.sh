#!/bin/sh
# What an Android application in Lepton needs to use Meta's Vulkan driver with SteamVR (issue #94, docs/lepton-prep.md), into a folder:
#   libVkLayer_quest1_android.so   the layer (quest1_android.c). Android's loader takes only files called libVkLayer*.so
#   libquest1_vkhal.so             the driver's door (quest1_android_hal.c), installed there as vulkan.adreno.so
#   build_android.sh [FOLDER]
# ANDROID_NDK: the NDK's folder, r23 or later (Linux, macOS, or Windows from Git Bash).
# VULKAN_HEADERS: Khronos' include folder; the NDK's own headers have no vk_layer.h.
# ABI: aarch64 (default), or x86_64 for Android's emulator.
set -e
cd "$(dirname "$0")"
: "${ANDROID_NDK:?the folder of the Android NDK}" "${VULKAN_HEADERS:=/root/Vulkan-Headers/include}"
ABI=${ABI:-aarch64}
OUT=${1:-.}
mkdir -p "$OUT"
BIN=$(echo "$ANDROID_NDK"/toolchains/llvm/prebuilt/*/bin)
cc() { "$BIN/clang" --target="$ABI-linux-android29" -std=gnu11 -O2 -g0 -fPIC -shared -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter \
	-Wno-missing-field-initializers -Wno-unused-function -Wl,-z,defs -Wl,-z,max-page-size=16384 -Wl,--exclude-libs,ALL "$@"; }
cc -I"$VULKAN_HEADERS" -o "$OUT/libVkLayer_quest1_android.so" quest1_android.c -llog -ldl -Wl,-soname,libVkLayer_quest1_android.so
# needed by name, first of all: an empty library that is called as the driver stands in for it here
echo 'const int none;' > "$OUT/none.c"
cc -o "$OUT/none.so" "$OUT/none.c" -Wl,-soname,vulkan.msm8998.so
cc -o "$OUT/libquest1_vkhal.so" quest1_android_hal.c "$OUT/none.so" -llog -ldl -Wl,-soname,vulkan.adreno.so
rm "$OUT/none.c" "$OUT/none.so"
for f in libVkLayer_quest1_android.so libquest1_vkhal.so; do
	echo "$f"; "$BIN/llvm-nm" -D --defined-only "$OUT/$f"; "$BIN/llvm-readelf" -d "$OUT/$f" | grep NEEDED
done
