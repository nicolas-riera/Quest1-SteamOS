#!/bin/sh
# The headset seen from its owner's PC, over the USB cable (docs/pc-access.md): its files as a disk, a terminal. No process of
# this runs while no PC uses it: systemd holds the sockets.
#  - quest1-pc (quest1-pc.py), the command the PC app runs over ssh;
#  - quest1-share.socket: SMB, only from `quest1-pc share open` on; one smbd per connection, none without one;
#  - quest1-pair.socket: a PC on the USB cable gives its ssh key and learns the headset's (port 8078, usb0 only);
#  - quest1-usb-shell.socket: the initramfs's rescue shell (telnet, no password), kept on the USB cable only;
# Usage (root, on the headset or in the version being made): holo-pc-access.sh install
# BindToDevice everywhere: Linux takes a connection to 192.168.77.1 from any interface, so the address alone does not keep the
# Wi-Fi out.
set -e
[ "$1" = install ] || { echo "usage: $0 install" >&2; exit 2; }
D=$(cd "$(dirname "$0")" && pwd)
U=/etc/systemd/system
pacman -Q samba >/dev/null 2>&1 || pacman -S --needed --noconfirm samba
install -Dm755 "$D/quest1-pc.py" /usr/local/sbin/quest1-pc
install -Dm755 "$D/quest1-saves.py" /usr/local/sbin/quest1-saves  # the saves of Encore's games, there and back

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
WantedBy=sys-subsystem-net-devices-usb0.device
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
# The initramfs leaves a telnet daemon on 192.168.77.1:23, root without a password, for the day ssh does not start. It cannot
# be told its interface, so systemd takes its place once it is up (a system that does not get that far keeps it)
cat > /usr/local/sbin/quest1-usb-shell <<'E'
#!/bin/sh
# Quest 1 (holo-pc-access.sh): ends the initramfs's telnet daemon, not the sessions it has open
for p in /proc/[0-9]*; do
	[ "$(readlink $p/exe)" = /run/holo-init/busybox ] || continue
	case "$(tr '\0' ' ' < $p/cmdline)" in *telnetd*) kill "${p#/proc/}" ;; esac
done
exit 0
E
chmod 755 /usr/local/sbin/quest1-usb-shell
cat > $U/quest1-usb-shell.socket <<'E'
[Unit]
Description=Rescue shell on the USB cable (telnet)
ConditionPathExists=/sys/class/net/usb0
ConditionPathExists=/run/holo-init/busybox

[Socket]
ExecStartPre=/usr/local/sbin/quest1-usb-shell
ListenStream=192.168.77.1:23
BindToDevice=usb0
FreeBind=yes

[Install]
WantedBy=sys-subsystem-net-devices-usb0.device
E
cat > $U/quest1-usb-shell.service <<'E'
[Unit]
Description=Rescue shell on the USB cable (telnet)

[Service]
ExecStart=/usr/local/sbin/quest1-pc serve shell
StandardInput=socket
StandardOutput=journal
StandardError=journal
E

# The cable's sockets are started by usb0's device unit, whenever it comes, and nothing waits for them. Wanted by sockets.target,
# BindToDevice= made that target wait for the device, and the whole start with it: 90 s when it did not come (docs/performance.md,
# 2026-12-23). With a limit of 10 s instead, they were given up at the first start of a new installation, where udev came to usb0
# after 24 s: no pairing, and the PC app said that the headset does not answer until the next start.
rm -f $U/sockets.target.wants/quest1-pair.socket $U/sockets.target.wants/quest1-usb-shell.socket
rm -rf $U/sys-subsystem-net-devices-usb0.device.d

systemctl daemon-reload
systemctl enable quest1-pair.socket quest1-usb-shell.socket
echo "holo-pc-access: installed"
