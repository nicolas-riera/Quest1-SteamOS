#!/bin/sh
# Builds the PC app for the system it runs on: app/Quest1-SteamOS.exe on Windows (Git Bash, Visual Studio's C++ tools),
# app/Quest1-SteamOS-x86_64.AppImage (the window) and app/q1steamos (the command line alone) on Linux (x86_64), or
# app/Quest1-SteamOS.dmg on macOS (one bundle for Apple silicon and Intel). All need Rust, nasm, curl, Python 3; Linux also libfontconfig1-dev and pkg-config, macOS Xcode's command
# line tools and Rust's two Apple targets. Google's platform-tools (adb, fastboot) are fetched, checked and put inside; never
# committed.
# usage: app/build.sh [version | test-COMMIT]        app/build.sh tools: fetches platform-tools only
set -e
cd "$(dirname "$0")"
V=${1:-dev}
PT=37.0.4
case "$(uname -s)" in
Linux) OS=linux PTOS=linux SUM=sha1sum PTSUM=ea47cb02c83c6194957d618fe62c3d68bccd7f38 FILES="adb fastboot NOTICE.txt" ;;
Darwin) OS=macos PTOS=darwin SUM="shasum -a 256" PTSUM=afc79bd65189cd57bbd55ee86cecbf5ceac7df986eb44c089fe20b2797112045 FILES="adb fastboot NOTICE.txt" ;;
*) OS=windows PTOS=win SUM=sha1sum PTSUM=1f41bf0a29e264e62226a9800c7e5b7c0f2b39e8 FILES="adb.exe fastboot.exe AdbWinApi.dll AdbWinUsbApi.dll NOTICE.txt" ;;
esac
D=platform-tools/$OS
if [ "$(cat $D.version 2>/dev/null)" != $PT ]; then
	curl -fsSL --retry 5 "https://dl.google.com/android/repository/platform-tools_r$PT-$PTOS.zip" -o pt.zip
	echo "$PTSUM  pt.zip" | $SUM -c - >/dev/null
	rm -rf $D && mkdir -p $D
	python3 -I -c 'import sys, zipfile
z = zipfile.ZipFile("pt.zip")
for n in sys.argv[2:]:
    open(sys.argv[1] + "/" + n, "wb").write(z.read("platform-tools/" + n))' $D $FILES || exit 1
	rm pt.zip && echo $PT > $D.version
fi
[ "$V" != tools ] || exit 0
python3 licences.py > licences.txt
[ "$V" = dev ] || export Q1_VERSION="$V"
if [ $OS = macos ]; then
	export MACOSX_DEPLOYMENT_TARGET=11.0
	ARCHES="aarch64-apple-darwin x86_64-apple-darwin"
	for a in $ARCHES; do cargo build --release --locked --target $a; done
else
	cargo build --release --locked
fi
T=$(cargo metadata --format-version 1 --no-deps --locked | python3 -c 'import json, sys; print(json.load(sys.stdin)["target_directory"])')
if [ $OS = windows ]; then
	cp "$T/release/quest1-steamos.exe" Quest1-SteamOS.exe
	ls -la Quest1-SteamOS.exe
	exit
fi
if [ $OS = macos ]; then
	W=$(mktemp -d)
	trap 'rm -rf "$W"' EXIT
	C="$W/disk/Quest1-SteamOS.app/Contents"
	mkdir -p "$C/MacOS" "$C/Resources" "$W/icon.iconset"
	lipo -create -output "$C/MacOS/quest1-steamos" "$T/aarch64-apple-darwin/release/quest1-steamos" "$T/x86_64-apple-darwin/release/quest1-steamos"
	# (assets/icon.png is 256 pixels wide: no larger size is made up)
	for s in 16 32 128 256; do sips -z $s $s assets/icon.png --out "$W/icon.iconset/icon_${s}x$s.png" >/dev/null; done
	for s in 16 32 128; do sips -z $((s * 2)) $((s * 2)) assets/icon.png --out "$W/icon.iconset/icon_${s}x$s@2x.png" >/dev/null; done
	iconutil -c icns "$W/icon.iconset" -o "$C/Resources/icon.icns"
	case $V in dev | test-*) N=0.0.0 ;; *) N=$V ;; esac
	# LSUIElement: the process macOS starts only watches the one with the window (main.rs), and would bounce in the Dock for ever;
	# the window's own process shows there all the same
	cat > "$C/Info.plist" <<E
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>quest1-steamos</string>
<key>CFBundleIdentifier</key><string>io.github.nicolas-riera.quest1-steamos</string>
<key>CFBundleName</key><string>Quest1-SteamOS</string>
<key>CFBundleIconFile</key><string>icon</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>$N</string>
<key>CFBundleVersion</key><string>$N</string>
<key>LSMinimumSystemVersion</key><string>$MACOSX_DEPLOYMENT_TARGET</string>
<key>LSUIElement</key><true/>
<key>NSHighResolutionCapable</key><true/>
<key>NSLocalNetworkUsageDescription</key><string>Your headset is reached over its USB cable, as a small network of its own.</string>
</dict></plist>
E
	# an ad-hoc signature: no paid certificate, so macOS asks the user before it opens the app the first time (README)
	codesign --force --sign - "$W/disk/Quest1-SteamOS.app"
	ln -s /Applications "$W/disk/Applications"
	hdiutil create -volname Quest1-SteamOS -srcfolder "$W/disk" -ov -format UDZO Quest1-SteamOS.dmg >/dev/null
	ls -la Quest1-SteamOS.dmg
	exit
fi
# the window: one file for any distribution (given a command, it is the command line too)
TOOL=1.9.1 TOOLSUM=ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0
RT=20251108 RTSUM=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
curl -fsSL --retry 5 -o "$W/tool" "https://github.com/AppImage/appimagetool/releases/download/$TOOL/appimagetool-x86_64.AppImage"
curl -fsSL --retry 5 -o "$W/runtime" "https://github.com/AppImage/type2-runtime/releases/download/$RT/runtime-x86_64"
printf '%s  %s\n' $TOOLSUM "$W/tool" $RTSUM "$W/runtime" | sha256sum -c - >/dev/null
chmod +x "$W/tool"
mkdir -p "$W/app"
install -m755 "$T/release/quest1-steamos" "$W/app/AppRun"
cp assets/icon.png "$W/app/quest1-steamos.png"
cat > "$W/app/quest1-steamos.desktop" <<'E'
[Desktop Entry]
Type=Application
Name=Quest1-SteamOS
Comment=Installs SteamOS on an Oculus Quest
Comment[fr]=Installe SteamOS sur un Oculus Quest
Exec=quest1-steamos
Icon=quest1-steamos
Categories=Utility;
E
ARCH=x86_64 "$W/tool" --appimage-extract-and-run --no-appstream --runtime-file "$W/runtime" "$W/app" Quest1-SteamOS-x86_64.AppImage >/dev/null
# the command line alone: no library of a screen, so that it runs over ssh and on a server too
cargo build --release --locked --no-default-features
install -m755 "$T/release/quest1-steamos" q1steamos
ls -la Quest1-SteamOS-x86_64.AppImage q1steamos
