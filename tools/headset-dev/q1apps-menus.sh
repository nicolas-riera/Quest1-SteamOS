#!/bin/sh
# q1apps-menus.sh: Chromium's menus in its q1apps overlay (issue #89), without a person. Run as root on the headset
# from this directory, SteamVR running (the panels may be off: vrcompositor still draws at 2 fps). Starts Chromium on
# Steam's display :1, opens its app menu (Alt+F), then a submenu (4 x Down, Right), closes both, and snapshots the
# dashboard panel at each step into /tmp/q1apps-menus/s*.png (snapcrop.py). The snapshots can hold the room
# (passthrough): look at them, then delete them, never commit them. Expected: the menu in s1-s3, the menu and its
# submenu in s4-s5, neither in s6.
H=$(cd "$(dirname "$0")" && pwd)
O=/tmp/q1apps-menus
mkdir -p $O
gcc -O2 -o $O/xkey "$H/xkey.c" -lX11 -lXtst || exit 1
snap() {
	rm -f /tmp/quest1-snap.ppm
	runuser -u steamos -- touch /tmp/quest1-snap
	for i in $(seq 1 20); do [ -f /tmp/quest1-snap.ppm ] && break; sleep 0.25; done
	sleep 0.5
	[ -f /tmp/quest1-snap.ppm ] && python3 "$H/snapcrop.py" $O/$1.png && echo "snap $1" || echo "no snap $1"
	rm -f /tmp/quest1-snap.ppm
}
k() { runuser -u steamos -- env DISPLAY=:1 $O/xkey "$@"; }
T0=$(date "+%Y-%m-%d %H:%M:%S")
runuser -u steamos -- env DISPLAY=:1 XDG_RUNTIME_DIR=/run/user/1000 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus \
	FLATPAK_BWRAP=/usr/local/libexec/quest1-bwrap timeout 90 flatpak run org.chromium.Chromium about:blank >$O/chromium.log 2>&1 &
CP=$!
for i in $(seq 1 30); do sleep 2; journalctl -u quest1-apps --since "$T0" --no-pager -o cat | grep -q "shown as" && break; done
sleep 8
snap s0-browser
k Alt_L f; sleep 0.7; snap s1-menu; sleep 1; snap s2-menu; sleep 1; snap s3-menu
for i in 1 2 3 4; do k Down; sleep 0.3; done
k Right; sleep 0.7; snap s4-submenu; sleep 1; snap s5-submenu
k Escape; sleep 0.5; k Escape; sleep 1; snap s6-closed
kill $CP 2>/dev/null
