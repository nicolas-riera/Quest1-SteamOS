#!/bin/sh
# The window "Meta PC games" (docs/meta-pc-games.md): the PC versions of the games that one owns in Meta's store, in Steam's library. Its entry in the list
# of programs behind the dashboard's "+"; the window puts itself into Steam's library when it is first opened. Nothing of it runs until then.
# It is made of Encore's window and store program (holo-encore.sh, which comes first) and of ours for a game: src/metapc.
# Called by install-image.sh when the binaries are there.
# Usage: holo-metapc.sh install [FOLDER]     FOLDER: metapc-run, metapc-start.exe and the four LibOVR*Impl*.dll (default
#                                            /usr/local/lib/metapc, where a release's binaries are)
#        holo-metapc.sh uninstall            the users' games, saves and account stay in ~/.local/share/meta-pc
set -e
L=/usr/local/lib/metapc
A=/usr/share/applications
H=/usr/share/icons/hicolor
OURS="metapc-run metapc-start.exe LibOVRRTImpl64_1.dll LibOVRRTImpl32_1.dll LibOVRPlatformImpl64_1.dll LibOVRPlatformImpl32_1.dll"
case "$1" in
install) ;;
uninstall)
	rm -rf "$L"
	rm -f /usr/local/bin/metapc $A/metapc.desktop $H/*/apps/metapc.svg $H/*/apps/metapc.png
	gtk-update-icon-cache -q -f $H 2>/dev/null || true
	update-desktop-database -q $A 2>/dev/null || true
	exit 0 ;;
*) echo "usage: $0 install [FOLDER]|uninstall" >&2; exit 2 ;;
esac
S=$(cd "$(dirname "$0")/../src/metapc" && pwd)
F=${2:-$L}
for b in $OURS; do
	[ -f "$F/$b" ] || { echo "holo-metapc: $F/$b is missing" >&2; exit 1; }
done
mkdir -p "$L"
if [ "$F" != "$L" ]; then
	for b in $OURS; do
		install -m 755 "$F/$b" "$L/$b.new"
		mv "$L/$b.new" "$L/$b"
	done
fi
install -m 755 "$S/metapc" /usr/local/bin/metapc
# the window looks for its two programs by the names that they have in Encore's folder (src/encore/main.cpp)
install -m 755 "$S/metapc-store" "$L/metapc-store"
ln -sf metapc-store "$L/encore-run"
install -m 644 "$S/metapc-setup.py" "$L/encore-setup.py"
install -Dm644 "$S/metapc.svg" $H/scalable/apps/metapc.svg
for n in 48 128 256; do # Steam's "+" menu wants a picture of pixels
	mkdir -p $H/${n}x$n/apps
	rsvg-convert -w $n -h $n "$S/metapc.svg" -o $H/${n}x$n/apps/metapc.png.new 2>/dev/null &&
		mv $H/${n}x$n/apps/metapc.png.new $H/${n}x$n/apps/metapc.png || rm -f $H/${n}x$n/apps/metapc.png.new
done
gtk-update-icon-cache -q -f $H 2>/dev/null || true
mkdir -p $A
cat > $A/metapc.desktop <<'EOF'
[Desktop Entry]
Type=Application
Name=Meta PC games
GenericName=Rift games
Keywords=Rift;Meta;Oculus;PC;VR;
Exec=/usr/local/bin/metapc
Icon=metapc
Categories=Game;
StartupWMClass=MetaPC
EOF
update-desktop-database -q $A 2>/dev/null || true
echo "holo-metapc: installed"
