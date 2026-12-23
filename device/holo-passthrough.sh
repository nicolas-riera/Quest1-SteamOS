#!/bin/sh
# Passthrough pieces on the headset (docs/passthrough.md). Run as root: sh holo-passthrough.sh install
#  - persistent camtap drop-in (LD_PRELOAD libq1camtap into android-trackingservice: camera ring /dev/shm/quest1-cameras)
#  - q1-camoverlay.service: head-locked camera view overlay, started with SteamVR (binary /usr/local/bin/q1-camoverlay,
#    built by src/camtap/build_overlay.sh; libq1camtap.so from src/camtap/build.sh in /data/local/tmp)
#  - /usr/local/bin/q1-passthrough on|off|toggle
#  - SteamVR's own camera view (the dashboard's Room View and eye button, the room setup's passthrough): driver_quest1 in
#    "props" mode (/etc/quest1-camera) and q1-ptprovider.service, the frame provider (binary /usr/local/bin/q1-ptprovider,
#    built by src/camtap/build_probe.sh)
set -e
[ "$1" = install ] || { echo "usage: $0 install" >&2; exit 2; }
mkdir -p /etc/systemd/system/android-trackingservice.service.d
# The preload is given to trackingservice alone, not as the unit's Environment=: that one also reached the unit's
# ExecStartPost (q1-cpuset, Python), which then failed to start at every start of trackingservice (a bionic library
# in a glibc process, 2026-12-08), leaving trackingservice's move to the tracking CPUs to q1-cpuset-quick.timer.
cat > /etc/systemd/system/android-trackingservice.service.d/camtap.conf <<EOT
[Service]
ExecStart=
# with libq1jedi (Quest 2 controllers, src/q1track/q1jedi.c)
ExecStart=/bin/sh -c 'P=; for L in /data/local/tmp/libq1camtap.so /data/local/tmp/libq1jedi.so; do [ -s \$\$L ] && P=\$\$P:\$\$L; done; if [ -n "\$\$P" ]; then set -- LD_PRELOAD=\$\${P#:}; fi; exec /usr/bin/env "\$\$@" /system/bin/trackingservice' sh
SyslogIdentifier=trackingservice
EOT
cat > /etc/systemd/system/q1-camoverlay.service <<EOT
[Unit]
Description=Passthrough: head-locked camera view overlay (shown while /tmp/quest1-passthrough exists)
After=quest1-steamvr.service quest1-vrsession.service
BindsTo=quest1-steamvr.service

[Service]
User=steamos
Environment=XDG_RUNTIME_DIR=/run/user/1000 HOME=/home/steamos
ExecStart=/usr/local/bin/q1-camoverlay
Restart=always
RestartSec=5
Nice=5
EOT
cat > /usr/local/bin/q1-passthrough <<'EOT'
#!/bin/sh
# q1-passthrough [on|off|toggle]: show/hide the head-locked camera view
f=/tmp/quest1-passthrough
systemctl is-active -q q1-camoverlay || systemctl start q1-camoverlay
case "$1" in
on) runuser -u steamos -- touch $f ;;
off) rm -f $f ;;
*) if [ -e $f ]; then rm -f $f; else runuser -u steamos -- touch $f; fi ;;
esac
[ -e $f ] && echo on || echo off
EOT
chmod 755 /usr/local/bin/q1-passthrough
echo props > /etc/quest1-camera
cat > /etc/systemd/system/q1-ptprovider.service <<EOT
[Unit]
Description=Passthrough: camera frames for SteamVR's room view (vrcompositor)
After=quest1-steamvr.service quest1-vrsession.service
BindsTo=quest1-steamvr.service

[Service]
User=steamos
Environment=XDG_RUNTIME_DIR=/run/user/1000 HOME=/home/steamos
# Vulkan on the Adreno through libhybris, as q1desktop (holo-desktop.sh): it draws the eyes' pictures (roomview_gpu.h)
Environment=LD_PRELOAD=/opt/hybris/lib/libbionictls.so
Environment=LD_LIBRARY_PATH=/usr/local/lib/quest1-vk-steam:/opt/hybris/lib QUEST1_STEAMVR_COMPAT=1
ExecStart=/usr/local/bin/q1-ptprovider
Restart=always
RestartSec=5
EOT
systemctl daemon-reload
systemctl add-wants quest1-steamvr.service q1-camoverlay.service
systemctl add-wants quest1-steamvr.service q1-ptprovider.service
