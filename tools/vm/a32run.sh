#!/bin/bash
# a32run.sh IMAGE.vm WORK: 32-bit code inside a 64-bit process (kernel/a32_run.c), in QEMU with the headset's kernel (a32run.c). A minute.
# Needs qemu-system-aarch64, cpio, and an arm64 compiler (the machine's own, or aarch64-linux-gnu-gcc).
set -euo pipefail
KERNEL=$1 W=$2/a32run HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-$([ "$(uname -m)" = aarch64 ] && echo gcc || echo aarch64-linux-gnu-gcc)}
rm -rf "$W" && mkdir -p "$W/root"
$CC -static -O1 -Wall -o "$W/root/init" "$HERE/a32run.c" -lpthread
(cd "$W/root" && find . | cpio -o -H newc --quiet | gzip -1) >"$W/rd.gz"
timeout "${TIMEOUT:-300}" qemu-system-aarch64 -M virt -cpu cortex-a57 -smp 4 -m 1024 -nic none -nographic -no-reboot -kernel "$KERNEL" -initrd "$W/rd.gz" \
	-append "console=ttyAMA0 panic=1 oops=panic" </dev/null >"$W/log" 2>&1 || true
grep -a -q "A32 RUNS AS IT SHOULD" "$W/log" && ! grep -a "WARNING:\|BUG:" "$W/log" ||
	{ grep -a -A24 "BAD line\|Unable to handle\|WARNING:\|BUG" "$W/log" | head -60; tail -n 5 "$W/log"; echo "FAILED 32-bit code inside a 64-bit process"; exit 1; }
echo "ok  32-bit code inside a 64-bit process"
