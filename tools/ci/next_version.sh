#!/bin/sh
# next_version.sh PACKED OUT: a made-up version that comes after the packed one (releases.py pack), for the tests of an update:
# this commit's tree with one more line in a device/ script, and a boot image that differs. OUT is a folder to serve over HTTP.
# Prints its commit (a commit of a throw-away clone, never of this repository).
set -e
PACKED=$(cd "$1" && pwd); mkdir -p "$2"; OUT=$(cd "$2" && pwd)
REPO=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
git -c safe.directory='*' clone -q --shared "$REPO" "$T/repo"
echo 'echo updated > /etc/quest1/ci-update' >> "$T/repo/device/holo-update.sh"
git -C "$T/repo" -c user.name=ci -c user.email=ci@example.com commit -qam "a next version, for the tests"
mkdir "$T/files"
cp "$PACKED/native-arm64.tar.zst" "$PACKED/installer.img" "$T/files/"
python3 - "$PACKED/boot-native-holo.img" "$T/files/boot-native-holo.img" <<'PY'
import sys
b = bytearray(open(sys.argv[1], "rb").read())
assert b[:8] == b"ANDROID!"
end = b.index(b"\0", 64)  # the header's command line: 512 bytes from 64
b[end:end + 7] = b" q1ci=1"
open(sys.argv[2], "wb").write(b)
PY
python3 "$REPO/tools/ci/releases.py" pack "$T/files" "$OUT" --root "$T/repo" >&2
git -C "$T/repo" rev-parse HEAD
