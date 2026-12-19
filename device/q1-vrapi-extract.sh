#!/bin/sh
# Static hand data from the headset's own VrDriver.apk. Only unpack to
# tmpfs. The oneshot owns this RuntimeDirectory, including on failure.
set -e
APK=/system/priv-app/VrDriver/VrDriver.apk
OUT=/run/q1track/vrapi
if [ "$1" = clean ]; then
	rm -rf "$OUT"
	exit 0
fi
[ -f "$APK" ] || { echo "q1-vrapi-extract: no $APK" >&2; exit 1; }

# 2026-12-19: the Quest 1 runtime needs three APK libraries directly.
# The keyboard plugin also needs libloaderimpl. Both converted files
# matched the full extraction byte for byte (docs/hand-tracking.md).
[ -d "$OUT" ] || mkdir -p "$OUT"
if ! bsdtar -xf "$APK" -C "$OUT" --strip-components 2 --no-same-owner \
	lib/arm64-v8a/libvrapiimpl.so \
	lib/arm64-v8a/libtrex_keyboard_tracking_asset_server_plugin.so \
	lib/arm64-v8a/libtrex_haptics_server_plugin.so \
	lib/arm64-v8a/liblib_trex_loader_shared.so \
	lib/arm64-v8a/libloaderimpl.so \
	res/raw/hand_left.ovrhandmesh_v0; then
	rm -rf "$OUT"
	exit 1
fi
