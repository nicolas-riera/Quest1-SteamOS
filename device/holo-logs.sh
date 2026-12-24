#!/bin/sh
# Our logs: the switch quest1-log (device/q1-log.py) and its setting /etc/quest1/log.conf (issue #116,
# docs/rootfs-build.md "Logs"). A setting already there is kept, and its drop-ins written again: the image build
# writes it first (off, or on for closed testing); with none, on.
# Usage (on the headset or in the image's chroot, root): holo-logs.sh install
set -e
[ "$1" = install ] || { echo "usage: holo-logs.sh install" >&2; exit 2; }
install -Dm755 "$(dirname "$0")/q1-log.py" /usr/local/sbin/quest1-log
/usr/local/sbin/quest1-log apply
# SteamVR's "Oculus Quest" page: the driver writes the choice to /tmp/quest1-logs, quest1-log applies it as root
U=/etc/systemd/system
cat > $U/q1-log.path <<'EOF'
[Unit]
Description=Quest 1 logs: the Logs setting (SteamVR's "Oculus Quest" page)

[Path]
PathChanged=/tmp/quest1-logs

[Install]
WantedBy=multi-user.target
EOF
cat > $U/q1-log.service <<'EOF'
[Unit]
Description=Quest 1 logs: on or off as the settings page asks (quest1-log)
# asked more than 5 times in 10 s, systemd would refuse it, and with it end the .path unit that starts it: nothing
# would be heard again until a restart (2026-12-24)
StartLimitIntervalSec=0

[Service]
Type=oneshot
ExecStart=/usr/local/sbin/quest1-log follow
EOF
systemctl enable q1-log.path
echo "holo-logs: quest1-log installed ($(/usr/local/sbin/quest1-log status | head -1))"
