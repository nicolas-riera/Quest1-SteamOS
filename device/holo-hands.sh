#!/bin/sh
# Hand tracking extras (docs/hand-tracking.md): q1-handviz.service, Meta's hand meshes and the floating Menu/Oculus
# button drawn as SteamVR overlays on tracked hands (src/q1handviz, built by tools/build-native.sh as
# /usr/local/bin/q1-handviz). Meta's hand daemon (android-q1handsd) is in holo-android-tracking.sh. Hands stay off until
# the "Hand tracking" setting (SteamVR settings, Oculus Quest) or /etc/quest1-hands turns them on.
# Usage: holo-hands.sh install|uninstall
set -e
case "$1" in
install) ;;
uninstall)
	systemctl disable --now q1-handviz.service 2>/dev/null || true
	rm -f /etc/systemd/system/q1-handviz.service /etc/systemd/system/quest1-steamvr.service.wants/q1-handviz.service
	systemctl daemon-reload
	exit 0 ;;
*) echo "usage: $0 install|uninstall" >&2; exit 2 ;;
esac
cat > /etc/systemd/system/q1-handviz.service <<'UNIT'
[Unit]
Description=Tracked hands (Meta's hand mesh) and the floating system button as SteamVR overlays
# after quest1-vrsession's wait for Steam's startup: its VR_Init started vrcompositor, whose StartVRDashboard reached
# Steam before its startup was over, and Steam quit once at every boot (#156, 2026-12-21)
After=quest1-steamvr.service quest1-vrsession.service
BindsTo=quest1-steamvr.service

[Service]
User=steamos
Environment=XDG_RUNTIME_DIR=/run/user/1000 HOME=/home/steamos
# Vulkan on the Adreno through libhybris, as q1desktop (holo-desktop.sh): without it vkCreateInstance fails (-9)
Environment=LD_PRELOAD=/opt/hybris/lib/libbionictls.so
Environment=LD_LIBRARY_PATH=/usr/local/lib/quest1-vk-steam:/opt/hybris/lib QUEST1_STEAMVR_COMPAT=1
ExecStart=/usr/local/bin/q1-handviz
Restart=always
RestartSec=5
Nice=5
MemoryLow=8M
UNIT
systemctl daemon-reload
systemctl add-wants quest1-steamvr.service q1-handviz.service
