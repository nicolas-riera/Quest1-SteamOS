#!/bin/bash
# unplug.sh IMAGE.vm WORK: the USB network's cable pulled 30 times while it sends, in QEMU with the headset's kernel (unplug.c). Half a minute.
# Needs qemu-system-aarch64, cpio, and an arm64 compiler (the machine's own, or aarch64-linux-gnu-gcc).
set -euo pipefail
KERNEL=$1 W=$2/unplug HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-$([ "$(uname -m)" = aarch64 ] && echo gcc || echo aarch64-linux-gnu-gcc)}
rm -rf "$W" && mkdir -p "$W/root"
$CC -static -O1 -Wall -Wno-unused-result -o "$W/root/init" "$HERE/unplug.c"
(cd "$W/root" && find . | cpio -o -H newc --quiet | gzip -1) >"$W/rd.gz"
timeout "${TIMEOUT:-300}" qemu-system-aarch64 -M virt -cpu cortex-a57 -smp 4 -m 1024 -nic none -nographic -no-reboot -kernel "$KERNEL" -initrd "$W/rd.gz" \
	-append "console=ttyAMA0 panic=1 oops=panic" </dev/null >"$W/log" 2>&1 || true
grep -a -q "UNPLUGGED 30 TIMES, STILL HERE" "$W/log" && ! grep -a "WARNING:\|BUG:" "$W/log" ||
	{ grep -a -A12 "Unable to handle\|WARNING:\|BUG" "$W/log" | head -60; tail -n 5 "$W/log"; echo "FAILED the cable pulled while the USB network sends"; exit 1; }
echo "ok  the cable pulled 30 times while the USB network sends"
