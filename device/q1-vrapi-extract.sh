#!/bin/sh
# Unpacks the runtime libraries of the headset's own Meta system app (VrDriver.apk, in the system partition the
# device already has) and its hand mesh resource to /run/q1track/vrapi, a tmpfs, so q1handsd can ask
# libvrapiimpl.so for Meta's hand skeleton and convert the hand mesh (docs/hand-tracking.md). Nothing is copied to
# the repository or to persistent storage. "q1-vrapi-extract clean" removes them again (~14 MB of RAM) once q1handsd
# has written /run/q1track/handskel.bin and handmesh.bin.
APK=/system/priv-app/VrDriver/VrDriver.apk
OUT=/run/q1track/vrapi
if [ "$1" = clean ]; then
	rm -rf "$OUT"
	exit 0
fi
[ -f "$APK" ] || { echo "q1-vrapi-extract: no $APK" >&2; exit 1; }
[ -f "$OUT/libvrapiimpl.so" ] && [ -f "$OUT/hand_left.ovrhandmesh_v0" ] && exit 0
mkdir -p "$OUT"
python3 - "$APK" "$OUT" <<'PY'
import os, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
for i in z.infolist():
    if (i.filename.startswith("lib/arm64-v8a/") and i.filename.endswith(".so")) or \
            i.filename == "res/raw/hand_left.ovrhandmesh_v0":
        open(os.path.join(sys.argv[2], os.path.basename(i.filename)), "wb").write(z.read(i))
PY
chmod 755 "$OUT"; chmod 644 "$OUT"/*
