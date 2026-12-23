#!/bin/sh
# Builds the PC app for the system it runs on: app/Quest1-SteamOS.exe on Windows (Git Bash, Visual Studio's C++ tools), or
# app/Quest1-SteamOS-x86_64.AppImage on Linux (x86_64: window and command line). Both need Rust, nasm, curl, Python 3; Linux also
# libfontconfig1-dev and pkg-config. Google's platform-tools (adb, fastboot) are fetched, checked and put inside; never committed.
# usage: app/build.sh [version]        app/build.sh tools: fetches platform-tools only
set -e
cd "$(dirname "$0")"
V=${1:-dev}
PT=37.0.4
case "$(uname -s)" in
Linux) OS=linux PTOS=linux PTSUM=ea47cb02c83c6194957d618fe62c3d68bccd7f38 FILES="adb fastboot NOTICE.txt" ;;
*) OS=windows PTOS=win PTSUM=1f41bf0a29e264e62226a9800c7e5b7c0f2b39e8 FILES="adb.exe fastboot.exe AdbWinApi.dll AdbWinUsbApi.dll NOTICE.txt" ;;
esac
D=platform-tools/$OS
if [ "$(cat $D.version 2>/dev/null)" != $PT ]; then
	curl -fsSL --retry 5 "https://dl.google.com/android/repository/platform-tools_r$PT-$PTOS.zip" -o pt.zip
	echo "$PTSUM  pt.zip" | sha1sum -c - >/dev/null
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
cargo build --release --locked
T=$(cargo metadata --format-version 1 --no-deps --locked | python3 -c 'import json, sys; print(json.load(sys.stdin)["target_directory"])')
if [ $OS = windows ]; then
	cp "$T/release/quest1-steamos.exe" Quest1-SteamOS.exe
	ls -la Quest1-SteamOS.exe
	exit
fi
# one file for any distribution; run by the name q1steamos (a link), or with a command, it is the command line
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
ls -la Quest1-SteamOS-x86_64.AppImage
