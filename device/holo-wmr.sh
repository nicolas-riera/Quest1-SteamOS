#!/bin/sh
# Windows Mixed Reality motion controllers over the headset's Bluetooth (docs/wmr-controllers.md).
# Run as root: sh holo-wmr.sh install   (uninstall removes it)
#  - q1-wmr.service: /usr/local/libexec/q1wmrd (src/q1wmr, built by tools/build-native.sh) reads the paired WMR
#    controllers (reference, Samsung Odyssey, HP G2) and publishes them in /dev/shm/quest1-wmr for driver_quest1; it
#    marks them Trusted in BlueZ once paired (Steam's Bluetooth page pairs without that). As root: hidraw nodes are
#    root's, and bluetoothctl trust.
#  - /var/lib/q1wmr: each controller's configuration, cached (reading it over Bluetooth takes ~4 s).
#  - android-sensors-hal.service.d/zz-wmrhal.conf: Meta's sensors HAL preloads q1wmrhal (src/q1track/q1wmrhal.c, built
#    by tools/build-native.sh into /data/local/tmp), which exposes the controllers' camera frames for the WMR LEDs while
#    a WMR controller is awake. Bound into /odm/lib64, a directory the HAL's linker namespace loads from.
set -e
case "$1" in
install) ;;
uninstall)
	systemctl disable --now q1-wmr.service 2>/dev/null || true
	rm -f /etc/systemd/system/q1-wmr.service /etc/systemd/system/android-sensors-hal.service.d/zz-wmrhal.conf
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

mkdir -p /etc/systemd/system/android-sensors-hal.service.d
# Without the library (an image built without it) the HAL starts as it is: "-" skips the bind, and the library is
# preloaded only when it is there. The bind's mount point stays behind, empty, once there was one, and bionic's linker does
# not only warn about an empty file: the HAL did not start, and nothing was tracked (2026-12-20, the library taken away).
cat > /etc/systemd/system/android-sensors-hal.service.d/zz-wmrhal.conf <<'UNIT'
[Service]
BindReadOnlyPaths=-/data/local/tmp/libq1wmrhal.so:/odm/lib64/libq1wmrhal.so
ExecStart=
# with libq1jedi (Quest 2 controllers, bound by holo-android-tracking.sh), whose preload this start replaces
ExecStart=/bin/sh -c 'P=; for L in /odm/lib64/libq1wmrhal.so /odm/lib64/libq1jedi.so; do [ -s $$L ] && P=$$P:$$L; done; if [ -n "$$P" ]; then set -- LD_PRELOAD=$${P#:}; fi; exec /usr/bin/env "$$@" /system/vendor/bin/hw/vendor.oculus.hardware.sensors@1.0-service' sh
SyslogIdentifier=sensors-hal
UNIT

systemctl daemon-reload
systemctl enable q1-wmr.service
