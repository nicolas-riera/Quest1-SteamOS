#!/bin/bash
# notify.sh IMAGE.vm WORK: control groups' files notified while their inodes are being freed, in QEMU with the headset's kernel (notify.c). A minute.
# Needs qemu-system-aarch64, cpio, and an arm64 compiler (the machine's own, or aarch64-linux-gnu-gcc).
set -euo pipefail
KERNEL=$1 W=$2/notify HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-$([ "$(uname -m)" = aarch64 ] && echo gcc || echo aarch64-linux-gnu-gcc)}
rm -rf "$W" && mkdir -p "$W/root"
$CC -static -O1 -Wall -Wno-unused-result -o "$W/root/init" "$HERE/notify.c" -lpthread
(cd "$W/root" && find . | cpio -o -H newc --quiet | gzip -1) >"$W/rd.gz"
timeout "${TIMEOUT:-300}" qemu-system-aarch64 -M virt -cpu cortex-a57 -smp 4 -m 1024 -nic none -nographic -no-reboot -kernel "$KERNEL" -initrd "$W/rd.gz" \
	-append "console=ttyAMA0 panic=1 oops=panic" </dev/null >"$W/log" 2>&1 || true
grep -a -q "NOTIFIED ALL ALONG, STILL HERE" "$W/log" && ! grep -a "WARNING:\|BUG:" "$W/log" ||
	{ grep -a -A24 "Unable to handle\|WARNING:\|BUG" "$W/log" | head -60; tail -n 5 "$W/log"; echo "FAILED control groups notified while their inodes are freed"; exit 1; }
echo "ok  control groups notified while their inodes are freed"
