#!/bin/bash
# repair_check.sh USERDATA.raw BASE-URL PARTS: the PC app's repair (update.py install --again --whole) on an installed system, as root.
# Files of the version in use are deleted and emptied first, as on the headset on 2026-12-23; the version that the repair makes has
# them as they were, and what the user had stays. The version is on trial afterwards, as after an update.
set -euo pipefail
RAW=$1 BASE=$2 PARTS=$3
REPO=$(cd "$(dirname "$0")/../.." && pwd)
M=$(mktemp -d) LOG=$(mktemp) LOOP=$(losetup -f --show "$RAW")
trap 'umount "$M" 2>/dev/null || true; losetup -d "$LOOP"; rm -rf "$M" "$LOG"' EXIT
FILES="usr/bin/konsole usr/bin/bluetoothctl opt/steamvr/bin/linuxarm64/vrcmd"

mount "$LOOP" "$M"
R=$M/quest1/roots/$(cut -d' ' -f1 "$M/quest1/boot/default")
BEFORE=$(cd "$R" && sha256sum $FILES)
rm "$R/usr/bin/konsole" "$R/opt/steamvr/bin/linuxarm64/vrcmd"
: > "$R/usr/bin/bluetoothctl"
echo mine > "$M/home/steamos/repair-check"
umount "$M"

python3 "$REPO/installer/update.py" install --again --whole --device "$LOOP" --base "$BASE" --parts "$PARTS" | tee "$LOG" | { grep -v '^@' || true; }
for p in konsole bluez-utils; do
	grep -q "damaged: $p " "$LOG" || { echo "FAILED: $p was not found damaged"; exit 1; }
done
[ "$(grep -c "damaged: " "$LOG")" = 2 ] || { echo "FAILED: something else was taken for damaged"; exit 1; }

mount "$LOOP" "$M"
N=$M/quest1/roots/$(cut -d' ' -f1 "$M/quest1/boot/try")
[ "$N" != "$R" ] && AFTER=$(cd "$N" && sha256sum $FILES) && [ "$AFTER" = "$BEFORE" ] || { echo "FAILED: the files are not back"; exit 1; }
[ "$(cat "$M/home/steamos/repair-check")" = mine ] || { echo "FAILED: the user's file is gone"; exit 1; }
rm "$M/home/steamos/repair-check"
echo "ok  a repair: deleted and emptied files are back in $(basename "$N"), nothing else was taken for damaged, the user's file is there"
