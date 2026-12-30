#!/bin/sh
# Linux games made for PCs (docs/linux-x86.md): what Steam's FEX-Emu wants of the Steam Frame's system and this one does not have, fetched
# once a game needs it (installer/linux_x86.py, the command quest1-linux-x86). Off until `quest1-linux-x86 on`.
#  - quest1-linux-x86.path sees FEX-Emu appear in Steam's folder: Steam gets it by itself with the first such game;
#  - quest1-linux-x86.service then fetches the files. Without a network, or without room, it is tried again every 2 minutes.
# Usage (root, on the headset or in the version being made): holo-linux-x86.sh install
set -e
[ "$1" = install ] || { echo "usage: $0 install" >&2; exit 2; }
U=/etc/systemd/system

cat > /usr/local/sbin/quest1-linux-x86 <<'EOF'
#!/bin/sh
# Quest 1 (holo-linux-x86.sh): the part of the system that Linux games made for PCs need, docs/linux-x86.md
# (off: a download in progress ends first, it holds the lock)
[ "$1" != off ] || systemctl stop quest1-linux-x86.path quest1-linux-x86.service
/usr/bin/python3 /usr/lib/quest1/repo/installer/linux_x86.py "$@" || exit $?
[ "$1" != on ] || systemctl restart quest1-linux-x86.path
EOF
chmod 755 /usr/local/sbin/quest1-linux-x86

cat > $U/quest1-linux-x86.path <<'EOF'
[Unit]
Description=Steam's FEX-Emu, which it gets with the first Linux game made for PCs
ConditionPathExists=/var/lib/quest1/linux-x86/on

[Path]
PathExists=/home/steamos/.local/share/Steam/steamapps/common/FEX-Emu/fex-compat-tool

[Install]
WantedBy=multi-user.target
EOF
# RemainAfterExit: PathExists starts a service that ended again, at once and for as long as the file is there
cat > $U/quest1-linux-x86.service <<'EOF'
[Unit]
Description=What Linux games made for PCs need, from Valve's image of the Steam Frame
ConditionPathExists=/var/lib/quest1/linux-x86/on
StartLimitIntervalSec=0

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/bin/python3 /usr/lib/quest1/repo/installer/linux_x86.py fetch
# 3: the kernel lacks something, which no second try changes
SuccessExitStatus=3
Restart=on-failure
RestartSec=120
RuntimeDirectory=quest1-linux-x86
RuntimeDirectoryPreserve=yes
Nice=19
IOSchedulingClass=idle
CPUSchedulingPolicy=idle
OOMScoreAdjust=800
EOF
systemctl daemon-reload
systemctl enable quest1-linux-x86.path
echo "holo-linux-x86: installed"
