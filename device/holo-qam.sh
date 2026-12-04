#!/bin/sh
# Our "Oculus Quest" tab in Steam's quick menu as shown in VR (src/q1qam, docs/steam-quick-menu.md): q1-qam.service runs
# q1qamd, which injects inject.js into Steam's UI through Steam's own CEF debug port (127.0.0.1:8080) and serves the
# panel's local HTTP endpoint (127.0.0.1:8765, token). The tab's icon is made here, on the headset, from the user's own
# SteamVR files by mkicon.py (the Oculus logo of a controller texture: Meta/Valve artwork, never in the repository); a
# plain drawn logo stands in until the textures exist (the unit retries at each start).
# Runs as steamos: the request file /tmp/quest1-hands-request must belong to steamos (/tmp has protected_regular).
# Run as root: sh holo-qam.sh install | uninstall
set -e
D=$(cd "$(dirname "$0")" && pwd)
S=$D/../src/q1qam
L=/usr/local/lib/q1qam
case "$1" in
install) ;;
uninstall)
	systemctl disable --now q1-qam.service 2>/dev/null || true
	rm -rf /etc/systemd/system/q1-qam.service $L /usr/local/share/q1qam
	systemctl daemon-reload 2>/dev/null || true
	exit 0 ;;
*) echo "usage: $0 install|uninstall" >&2; exit 2 ;;
esac

install -d -m 755 $L /usr/local/share/q1qam
install -m 755 $S/q1qamd $L/q1qamd
install -m 644 $S/inject.js $L/inject.js
install -m 755 $S/mkicon.py $L/mkicon.py
install -m 644 $D/../src/steamvr-quest1/mkrendermodel.py $L/mkrendermodel.py

# Steam's own switch for its debug port (read at Steam's start; q1-steamui-patch.service makes it too)
install -d /home/steamos/.local/share/Steam
[ -e /home/steamos/.local/share/Steam/.cef-enable-remote-debugging ] ||
	touch /home/steamos/.local/share/Steam/.cef-enable-remote-debugging
chown steamos:steamos /home/steamos/.local/share/Steam /home/steamos/.local/share/Steam/.cef-enable-remote-debugging 2>/dev/null || true

# the icon: made now when SteamVR is there, and by the unit's ExecStartPre otherwise
python3 $L/mkicon.py /opt/steamvr /usr/local/share/q1qam/icon.png $L/mkrendermodel.py || true
chmod 644 /usr/local/share/q1qam/icon.png 2>/dev/null || true

cat > /etc/systemd/system/q1-qam.service <<'EOF'
[Unit]
Description=Our "Oculus Quest" tab in Steam's quick menu (CDP injector and local service, q1qamd)
After=steam.service

[Service]
User=steamos
RuntimeDirectory=q1qam
# the icon again while it is only the drawn fallback (SteamVR's textures not there at install)
ExecStartPre=+/bin/sh -c '[ -s /usr/local/share/q1qam/icon.png ] && [ ! -e /usr/local/share/q1qam/icon.png.drawn ] || /usr/bin/python3 /usr/local/lib/q1qam/mkicon.py /opt/steamvr /usr/local/share/q1qam/icon.png /usr/local/lib/q1qam/mkrendermodel.py; chmod 644 /usr/local/share/q1qam/icon.png 2>/dev/null; true'
ExecStart=/usr/bin/python3 -u /usr/local/lib/q1qam/q1qamd
Restart=on-failure
RestartSec=5
Nice=19
MemoryHigh=48M

[Install]
WantedBy=multi-user.target
EOF
systemctl daemon-reload
systemctl enable q1-qam.service
systemctl restart q1-qam.service 2>/dev/null || true
