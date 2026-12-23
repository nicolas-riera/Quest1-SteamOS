#!/bin/sh
# The headset seen from its owner's PC, over the USB cable (docs/pc-access.md): its files as a disk, a terminal. No process of
# this runs while no PC uses it: systemd holds the sockets.
#  - quest1-pc (quest1-pc.py), the command the PC app runs over ssh;
#  - quest1-share.socket: SMB, only from `quest1-pc share open` on; one smbd per connection, none without one;
#  - quest1-pair.socket: a PC on the USB cable gives its ssh key and learns the headset's (port 8078, usb0 only);
# Usage (root, on the headset or in the version being made): holo-pc-access.sh install
# BindToDevice everywhere: Linux takes a connection to 192.168.77.1 from any interface, so the address alone does not keep the
# Wi-Fi out.
set -e
[ "$1" = install ] || { echo "usage: $0 install" >&2; exit 2; }
D=$(cd "$(dirname "$0")" && pwd)
U=/etc/systemd/system
pacman -Q samba >/dev/null 2>&1 || pacman -S --needed --noconfirm samba
install -Dm755 "$D/quest1-pc.py" /usr/local/sbin/quest1-pc

# --- the disk ------------------------------------------------------------------------------------------------------
cat > $U/quest1-share.socket <<'E'
[Unit]
Description=The headset's files for its owner's PC (SMB, quest1-pc share open)

[Socket]
ListenStream=192.168.77.1:445
BindToDevice=usb0
FreeBind=yes

# not enabled: opened by the PC app, over ssh, until the headset restarts
E
cat > $U/quest1-share.service <<'E'
[Unit]
Description=The headset's files for its owner's PC

[Service]
ExecStart=/usr/local/sbin/quest1-pc serve share
StandardInput=socket
StandardOutput=journal
StandardError=journal
# behind everything the wearer sees
Nice=10
IOSchedulingClass=idle
OOMScoreAdjust=700
E

# --- the cable -------------------------------------------------------------------------------------------------------
# Whoever holds the cable is the owner: the serial console and the rescue shell already are root there.
cat > $U/quest1-pair.socket <<'E'
[Unit]
Description=A PC on the USB cable gives its ssh key (quest1-pc pair)
ConditionPathExists=/sys/class/net/usb0

[Socket]
ListenStream=192.168.77.1:8078
BindToDevice=usb0
FreeBind=yes

[Install]
WantedBy=sockets.target
E
cat > $U/quest1-pair.service <<'E'
[Unit]
Description=A PC on the USB cable gives its ssh key

[Service]
ExecStart=/usr/local/sbin/quest1-pc serve pair
StandardInput=socket
StandardOutput=journal
StandardError=journal
E

systemctl daemon-reload
systemctl enable quest1-pair.socket
echo "holo-pc-access: installed"
