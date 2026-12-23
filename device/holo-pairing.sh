#!/bin/sh
# Steam's Settings > Controllers > "Add controllers" for the Touch controllers (docs/controller-pairing.md).
# Run as root: sh holo-pairing.sh install   (uninstall removes it)
#  - q1-pairing.service: src/q1pairing (/usr/local/bin/q1-pairing, built by tools/build-native.sh) answers vrserver's
#    "frame_controller_pairing" mailbox. As steamos (as root vrclient fails with VRInitError_Init_Internal), after SteamVR.
#    It pairs for real (QUEST1_PAIR_DRYRUN=1 in its environment makes it only log).
#  - /usr/local/libexec/q1-pair-hal: the real pairing step, the sensors HAL over hwbinder (src/q1pairing/q1pairhal.c,
#    built by tools/build-native.sh into the same archive).
#  - /run/q1pairing (RuntimeDirectory): the Identify requests q1-pairing leaves for driver_quest1.
set -e
case "$1" in
install) ;;
uninstall)
	systemctl disable --now q1-pairing.service 2>/dev/null || true
	rm -f /etc/systemd/system/q1-pairing.service /etc/systemd/system/quest1-steamvr.service.wants/q1-pairing.service \
		/usr/local/libexec/q1-pair-hal
	rm -rf /home/steamos/.local/state/q1pairing # the controllers' serial numbers it remembers
	systemctl daemon-reload
	exit 0 ;;
*) echo "usage: $0 install|uninstall" >&2; exit 2 ;;
esac

cat > /etc/systemd/system/q1-pairing.service <<'EOF'
[Unit]
Description=Steam's Add controllers page for the Touch controllers (vrserver mailbox frame_controller_pairing)
After=quest1-steamvr.service
BindsTo=quest1-steamvr.service

[Service]
User=steamos
Environment=XDG_RUNTIME_DIR=/run/user/1000 HOME=/home/steamos
RuntimeDirectory=q1pairing
ExecStart=/usr/local/bin/q1-pairing
Restart=always
RestartSec=5
Nice=5
MemoryLow=8M
EOF

systemctl daemon-reload
systemctl add-wants quest1-steamvr.service q1-pairing.service
