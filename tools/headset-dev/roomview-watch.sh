#!/bin/sh
# roomview-watch.sh: one timed, read-only log of every source of room view state, for issue #9 (the room view
# flapping on and off at each head turn after it was toggled during a stream freeze).
#
#   timeout 135 sh roomview-watch.sh 120 OUT     (as root on the headset; OUT on /userdata; the outer timeout is the
#                                                 collection time plus 15 s)
#
# Each line starts with the time of day and a tag:
#   vrlink   vrlink's own log, only its "Room view ..." lines ("Room view %s, telling host")
#   shim     the v4l2/vrlink shim's journal lines: "submit flags" (bit 19 = room view under the stream) and the
#            picture gaps ("no new picture", "empty submits")
#   driver   driver_quest1's lines in vrserver.txt about the room view, the camera and the chaperone
#            ("chaperone shown/hidden", from chaperone_frame.cpp)
#   paths    /vrlink/steamvr/* path changes (vrlinkpaths.c: remote_scene_app_showing, chromakey_passthrough_client_pid)
#   pid      the chroma key pid word and the room view byte of vrclient's shared state (chromapid.py, every 0.5 s)
#
# vrlink's log and Steam's remote connection logs hold a connection ID (AGENTS.md section 3): only the filtered lines
# above are written, never vrlink's command line. The output stays on the headset; copy out only counted lines.
# Build vrlinkpaths first (gcc line in vrlinkpaths.c) next to this script.
set -u
SECS=${1:?seconds}
OUT=${2:?output file}
HERE=$(cd "$(dirname "$0")" && pwd)
LOGS=/home/steamos/.local/share/Steam/logs
: > "$OUT" || exit 1

stamp() { # prefix each line with the time of day and a tag; line-buffered
	tag=$1
	while IFS= read -r l; do printf '%s %s %s\n' "$(date +%H:%M:%S.%N | cut -c1-12)" "$tag" "$l"; done >> "$OUT"
}

PIDS=""
timeout "$SECS" tail -n 0 -F "$LOGS/vrlink.txt" 2>/dev/null | grep --line-buffered -a "Room view" | stamp vrlink &
PIDS="$PIDS $!"
timeout "$SECS" journalctl -f -n 0 -o cat 2>/dev/null |
	grep --line-buffered -a -E "quest1_v4l2: vrlink: (submit flags|.*no new picture|.*empty submits)" | stamp shim &
PIDS="$PIDS $!"
timeout "$SECS" tail -n 0 -F "$LOGS/vrserver.txt" 2>/dev/null |
	grep --line-buffered -a -i -E "quest1.*(chaperone (shown|hidden)|room ?view|camera)" | stamp driver &
PIDS="$PIDS $!"
if [ -x "$HERE/vrlinkpaths" ]; then
	timeout "$SECS" runuser -u steamos -- "$HERE/vrlinkpaths" "$SECS" 2>&1 | stamp paths &
	PIDS="$PIDS $!"
else
	echo "$(date +%H:%M:%S) paths vrlinkpaths not built: no path log" >> "$OUT"
fi
timeout "$SECS" python3 -u "$HERE/chromapid.py" 2>&1 | stamp pid &
PIDS="$PIDS $!"

# wait for our own children only (a bare wait would also wait for anything else this shell started)
for p in $PIDS; do wait "$p"; done
echo "$(date +%H:%M:%S) done: $(grep -c ' vrlink .*telling host' "$OUT") 'telling host' lines" >> "$OUT"
