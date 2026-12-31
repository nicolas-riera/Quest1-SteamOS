#!/bin/sh
# Encore, the app for the Quest games one owns (docs/quest-games.md, issue #168): the app (src/encore), its entry in the
# list of programs behind the dashboard's "+" and in Steam's library, and the handler of the oculus:// link that Meta's
# sign-in ends on. Nothing of it runs until it is opened, but for an engine that is there: it becomes this version's as the headset starts.
# Called by install-image.sh when the binaries are there.
# Usage: holo-encore.sh install [FOLDER]     FOLDER: encore-app, encore-engine and encore-cli (default /usr/local/lib/encore,
#                                            where a release's binaries are)
#        holo-encore.sh uninstall            the users' games, saves and account stay in ~/.local/share/encore
set -e
L=/usr/local/lib/encore
A=/usr/share/applications
X=/usr/share/openxr/1/api_layers/implicit.d/quest1_head_ahead.json
case "$1" in
install) ;;
uninstall)
	rm -rf "$L"
	rm -f $X /usr/local/lib/libquest1_xr_ahead.so
	systemctl disable quest1-encore.service quest1-encore-engine.service 2>/dev/null || true
	rm -f /etc/systemd/system/quest1-encore.service /etc/systemd/system/quest1-encore-engine.service
	rm -f /usr/local/bin/encore $A/encore.desktop $A/encore-sign-in.desktop /usr/share/icons/hicolor/*/apps/encore.svg /usr/share/icons/hicolor/*/apps/encore.png
	gtk-update-icon-cache -q -f /usr/share/icons/hicolor 2>/dev/null || true
	update-desktop-database -q $A 2>/dev/null || true
	exit 0 ;;
*) echo "usage: $0 install [FOLDER]|uninstall" >&2; exit 2 ;;
esac
S=$(cd "$(dirname "$0")/../src/encore" && pwd)
F=${2:-$L}
for b in encore-app encore-engine encore-cli; do
	[ -f "$F/$b" ] || { echo "holo-encore: $F/$b is missing" >&2; exit 1; }
done
mkdir -p "$L"
if [ "$F" != "$L" ]; then
	for b in encore-app encore-engine encore-cli; do
		install -m 755 "$F/$b" "$L/$b.new"
		mv "$L/$b.new" "$L/$b"
	done
fi
install -m 755 "$S/encore-run" "$L/encore-run"
# where a game's picture is drawn for: an OpenXR layer (src/xr-ahead), which only encore-run turns on. No manifest without its library: the
# loader would complain at each start
if [ -f /usr/local/lib/libquest1_xr_ahead.so ]; then install -Dm644 "$S/../xr-ahead/quest1_head_ahead.json" $X; else rm -f $X; fi
install -m 644 "$S/encore-setup.py" "$S/android-api.txt" "$S/java-classes.txt" "$L/"
install -m 755 "$S/encore" /usr/local/bin/encore
H=/usr/share/icons/hicolor
install -Dm644 "$S/encore.svg" $H/scalable/apps/encore.svg
for n in 48 128 256; do # Steam's "+" menu wants a picture of pixels
	mkdir -p $H/${n}x$n/apps
	rsvg-convert -w $n -h $n "$S/encore.svg" -o $H/${n}x$n/apps/encore.png.new 2>/dev/null &&
		mv $H/${n}x$n/apps/encore.png.new $H/${n}x$n/apps/encore.png || rm -f $H/${n}x$n/apps/encore.png.new
done
# the theme's own list of its files: what is not in it does not exist for GTK, and Encore had no icon (2026-12-24)
gtk-update-icon-cache -q -f $H 2>/dev/null || true
# the licence of the two programs made from Venture, beside them
install -m 644 "$S/../questgames/LICENSE" "$L/LICENSE.engine"
install -m 644 "$S/../questgames/NOTICE.md" "$L/NOTICE.engine.md"
mkdir -p $A
cat > $A/encore.desktop <<'EOF'
[Desktop Entry]
Type=Application
Name=Encore
GenericName=Quest games
Keywords=Quest;Meta;Oculus;VR;
Exec=/usr/local/bin/encore
Icon=encore
Categories=Game;
StartupWMClass=Encore
EOF
cat > $A/encore-sign-in.desktop <<'EOF'
[Desktop Entry]
Type=Application
Name=Encore
Exec=/usr/local/bin/encore callback %u
Icon=encore
NoDisplay=true
MimeType=x-scheme-handler/oculus;
EOF
update-desktop-database -q $A 2>/dev/null || true
# Encore's own entry in Steam's library, once: with the first Steam after the installation. Taken out by hand, it stays out (the file it
# looks for is there from then on). The games' entries come and go with them, from the app.
cat > /etc/systemd/system/quest1-encore.service <<'EOF'
[Unit]
Description=Encore in Steam's library (once)
After=steam.service
ConditionPathExists=!/home/steamos/.local/share/encore/steam.json

[Service]
# exec, not oneshot: it waits up to 10 min for somebody to sign in to Steam, and the system was "starting" all that time (2026-12-27: the
# image check waited for it three times in each run)
Type=exec
User=steamos
Environment=HOME=/home/steamos XDG_RUNTIME_DIR=/run/user/1000
ExecStart=/usr/bin/python3 /usr/local/lib/encore/encore-setup.py steam wait
Nice=10

[Install]
WantedBy=steam.service
EOF
# An update brings another engine, and a game started from Steam's library takes the one that is put together in the user's folder: made anew here, in a
# second or two, long before Steam can start one, and nothing at all when it is this version's already or Encore was never opened (2026-12-29).
cat > /etc/systemd/system/quest1-encore-engine.service <<'EOF'
[Unit]
Description=Encore's engine, as this version of the system has it
ConditionPathExists=/home/steamos/.local/share/encore/engine/current/encore.stamp

[Service]
Type=exec
User=steamos
Environment=HOME=/home/steamos XDG_RUNTIME_DIR=/run/user/1000
ExecStart=/usr/bin/python3 /usr/local/lib/encore/encore-setup.py renew
Nice=10

[Install]
WantedBy=multi-user.target
EOF
systemctl daemon-reload 2>/dev/null || true
systemctl enable quest1-encore.service quest1-encore-engine.service
echo "holo-encore: installed"
