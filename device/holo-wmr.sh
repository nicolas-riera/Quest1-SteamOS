#!/bin/sh
# Windows Mixed Reality motion controllers over the headset's Bluetooth (docs/wmr-controllers.md).
# Run as root: sh holo-wmr.sh install   (uninstall removes it)
#  - q1-wmr.service: /usr/local/libexec/q1wmrd (src/q1wmr, built by tools/build-native.sh) reads the paired WMR
#    controllers (reference, Samsung Odyssey, HP G2) and publishes them in /dev/shm/quest1-wmr for driver_quest1; it
#    marks them Trusted in BlueZ once paired (Steam's Bluetooth page pairs without that). As root: hidraw nodes are
#    root's, and bluetoothctl trust.
#  - /var/lib/q1wmr: each controller's configuration, cached (reading it over Bluetooth takes ~4 s).
set -e
case "$1" in
install) ;;
uninstall)
	systemctl disable --now q1-wmr.service 2>/dev/null || true
	rm -f /etc/systemd/system/q1-wmr.service
	systemctl daemon-reload
	exit 0 ;;
*) echo "usage: $0 install|uninstall" >&2; exit 2 ;;
esac

cat > /etc/systemd/system/q1-wmr.service <<'UNIT'
[Unit]
Description=Windows Mixed Reality motion controllers over Bluetooth (q1wmrd, /dev/shm/quest1-wmr)
After=bluetooth.service

[Service]
ExecStart=/usr/local/libexec/q1wmrd
StateDirectory=q1wmr
StateDirectoryMode=0700
Restart=always
RestartSec=5
Nice=-5
MemoryHigh=16M

[Install]
WantedBy=multi-user.target
UNIT

systemctl daemon-reload
systemctl enable q1-wmr.service
