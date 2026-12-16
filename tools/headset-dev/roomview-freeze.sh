#!/bin/sh
# roomview-freeze.sh: TEST ONLY (issue #9). The stream simulator as a Steam Link VR stream whose PC game freezes: the room
# view is on before it starts, then the button is pressed during a freeze and in the app. Run as root on the headset:
#
#   timeout 170 sh roomview-freeze.sh [DIR]     (DIR: where the binaries below are, default /home/steamos/q1sim)
#
# DIR holds vrlink and stream.265 (streamsim.sh), and three tools cross-built as streamsim.sh does (same flags):
# roomview-states.cpp, fakeremote.cpp and src/camtap/vrmailbox.cpp. Panels on (QUEST1_IGNORE_PROX, brightness 2).
# Right: "hidden" at each freeze but the one where the button turned it on, "VISIBLE" again once the app has ended.
D=${1:-/home/steamos/q1sim}
F=/tmp/fakeremote.in
U="runuser -u steamos -- env XDG_RUNTIME_DIR=/run/user/1000 HOME=/home/steamos LD_LIBRARY_PATH=/opt/steamvr/bin/linuxarm64"
btn() {
	timeout 15 $U "$D/vrmailbox" vrcompositor_systemlayer \
		"{\"type\":\"set_camera_roomview_enabled\",\"enabled\":$1}" 0.2 >/dev/null 2>&1
}
say() { echo "$(date +%H:%M:%S.%N | cut -c1-12) -- $*"; }
grid() { say "freeze"; echo grid >&3; sleep "$1"; }
back() { say "back"; echo show >&3; sleep 4; }

pgrep -x vrlink >/dev/null && { echo "a vrlink runs already"; exit 1; }
$U timeout 120 "$D/roomview-states" 110 &
sleep 2
say "grid: room view on"; btn true; sleep 5
say "app starts"
$U timeout 100 sh -c "cd $D && LD_PRELOAD=/usr/local/lib/libquest1_v4l2.so exec ./vrlink stream.265 95" >/dev/null 2>&1 &
sleep 12
pid=$(pgrep -x vrlink | head -n 1)
[ -n "$pid" ] || { echo "no simulator"; exit 1; }
rm -f $F; mkfifo $F
timeout 90 $U "$D/fakeremote" "$pid" < $F >/dev/null &
exec 3> $F
sleep 6
grid 4; back
grid 4; back
grid 3; say "button during the freeze: on"; btn true; sleep 3; back
say "button in the app: off"; btn false; sleep 4
grid 4; back
say "app ends"; echo quit >&3; exec 3>&-; sleep 1; kill "$pid"; sleep 6
say "grid: room view off"; btn false; sleep 3
for p in $(pgrep -x roomview-states); do kill "$p"; done
rm -f $F
