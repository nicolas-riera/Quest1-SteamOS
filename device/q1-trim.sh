#!/bin/sh
# q1-trim: tells the storage which blocks are free, every 3 days while nobody wears the headset (holo-perf.sh, q1-trim.timer).
# Android does it when a headset charges; SteamOS never did until 2026-12-23. Without it the flash keeps copying the blocks of deleted
# games and old versions around, and writing gets slower over the months. One GB at a time: the whole of the 64 GB model takes 3.7 s, a
# GB 0.4 s at most, and what is left waits when the headset is put on.
STATE=${STATE:-/var/lib/quest1-trim} UNWORN=${UNWORN:-/tmp/quest1-unworn}
[ -e "$UNWORN" ] || exit 0
AT=0
if [ -s "$STATE.at" ]; then
	AT=$(cat "$STATE.at")
elif [ -n "$(find "$STATE" -mmin -4320 2>/dev/null)" ]; then
	exit 0
fi
DIR=${DIR:-/}
mountpoint -q /userdata && DIR=/userdata  # the development layout: the system is a file there
GB=$(($(stat -fc '%b * %S' "$DIR") / 1073741824))
while [ "$AT" -le "$GB" ]; do
	[ -e "$UNWORN" ] || { echo "$AT" > "$STATE.at"; exit 0; }
	fstrim -o "${AT}GiB" -l 1GiB "$DIR" || { rm -f "$STATE.at"; exit 1; }
	AT=$((AT + 1))
	sleep "${PAUSE:-0.2}"
done
rm -f "$STATE.at"
echo "the storage of $DIR was told its free blocks" | tee "$STATE"
