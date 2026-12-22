#!/bin/sh
# Build Quest1-SteamOS.exe (Windows, amd64) from Linux, WSL or Windows (Git Bash): Go 1.27+, curl, unzip.
# Google's platform-tools for Windows (adb, fastboot) are downloaded here and embedded in the exe; they are
# never committed. usage: app/build.sh [version]       (output: app/Quest1-SteamOS.exe)
set -e
cd "$(dirname "$0")"
V=${1:-dev}
if [ ! -f platform-tools/fastboot.exe ]; then
	curl -fsSL https://dl.google.com/android/repository/platform-tools-latest-windows.zip -o pt.zip
	rm -rf platform-tools && mkdir platform-tools
	set -- platform-tools/adb.exe platform-tools/fastboot.exe platform-tools/AdbWinApi.dll platform-tools/AdbWinUsbApi.dll \
		platform-tools/NOTICE.txt
	if command -v unzip >/dev/null; then
		unzip -q -j pt.zip "$@" -d platform-tools
	else # the Git Bash of GitHub's Windows machines has none (2026-12-22); Windows' own tar reads zip files
		"$SYSTEMROOT/System32/tar.exe" -xf pt.zip --strip-components 1 -C platform-tools "$@"
	fi
	rm pt.zip
fi
GOOS=windows GOARCH=amd64 CGO_ENABLED=0 go build -trimpath -buildvcs=false -ldflags "-H windowsgui -s -w -X main.Version=$V" \
	-o Quest1-SteamOS.exe .
ls -la Quest1-SteamOS.exe
