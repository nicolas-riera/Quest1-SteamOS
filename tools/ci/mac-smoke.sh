#!/bin/sh
# The macOS bundle started for real, on GitHub's machine (pr-checks.yml): from its disk image, as a person does. It must still be
# there after half a minute; a picture of the screen, its log and its processes are kept for a person to look at.
# usage: tools/ci/mac-smoke.sh IMAGE.dmg OUT-FOLDER
set -e
dmg=$1
mkdir -p "$2"
out=$(cd "$2" && pwd)
w=$(mktemp -d)
# "Resource temporarily unavailable" now and then on GitHub's machines, with nothing wrong in the image (2026-12-28)
n=0
until hdiutil attach -nobrowse -readonly -mountpoint "$w/disk" "$dmg" >/dev/null; do
	n=$((n + 1))
	[ "$n" -lt 5 ] || exit 1
	sleep 5
done
ditto "$w/disk/Quest1-SteamOS.app" "$w/Quest1-SteamOS.app"
hdiutil detach "$w/disk" >/dev/null
app="$w/Quest1-SteamOS.app"
bin="$app/Contents/MacOS/quest1-steamos"
cache="$HOME/Library/Caches/Quest1-SteamOS"

plutil -lint "$app/Contents/Info.plist"
codesign --verify --deep --strict "$app"
lipo "$bin" -verify_arch arm64 x86_64

window() { pgrep -f "Contents/MacOS/quest1-steamos --window"; }
end() {
	cp "$cache/logs/app.log" "$out/" 2>/dev/null || true
	ps -axo pid,command | grep '[q]uest1-steamos' > "$out/processes.txt" || true
	screencapture -x "$out/screen-at-end.png" || true
	pkill -f "Contents/MacOS/quest1-steamos" || true
}
trap end EXIT

open "$app"
sleep 20
screencapture -x "$out/screen.png"
pid=$(window) || { echo "::error::no window process 20 s after the app was opened"; exit 1; }
if ps -o command= -p "$pid" | grep -q -- --plain; then echo "::warning::the window is drawn without the graphics card"; fi
# Google's tools, unpacked by the app as it looked for a headset: they run on this system
"$cache/platform-tools/adb" version
"$cache/platform-tools/fastboot" --version
sleep 10
[ "$(window)" = "$pid" ] || { echo "::error::the window's process did not stay"; exit 1; }
if grep -E "crash:|no window" "$cache/logs/app.log"; then echo "::error::the app's log has a crash"; exit 1; fi
