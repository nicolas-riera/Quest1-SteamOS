#!/bin/bash
# readdir.sh IMAGE.vm WORK: folders of many files read while files come and go in them, in QEMU with the headset's kernel (readdir.c). A minute.
# Needs qemu-system-aarch64, cpio, e2fsprogs, and an arm64 compiler (the machine's own, or aarch64-linux-gnu-gcc).
# FULL=12800: only how long that many files take, each made after a reading of the folder (kernel/ext4-readdir-order.patch: minutes without it).
set -euo pipefail
KERNEL=$1 W=$2/readdir HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-$([ "$(uname -m)" = aarch64 ] && echo gcc || echo aarch64-linux-gnu-gcc)}
PATH=$PATH:/usr/sbin:/sbin
rm -rf "$W" && mkdir -p "$W/root"
$CC -static -O1 -Wall -Wno-unused-result -o "$W/root/init" "$HERE/readdir.c" -lpthread
(cd "$W/root" && find . | cpio -o -H newc --quiet | gzip -1) >"$W/rd.gz"
# the options of installer/update.py, and a fixed seed for the names' order
disk() { # NAME BLOCK HASH FEATURES (HASH: letters above 127 with a sign, 1, as a PC's mkfs.ext4 says, or without, 2, as the headset's)
	truncate -s 400M "$W/$1"
	mkfs.ext4 -q -F -b "$2" -N 40000 -E hash_seed=5b0ce9a4-6d1f-4a53-9c1e-3f6f1f2b7a10 -O "^orphan_file,^metadata_csum_seed,^metadata_csum$4" "$W/$1"
	debugfs -w -R "set_super_value flags $3" "$W/$1" 2>/dev/null
}
disk a 4096 2 ""; disk b 1024 1 ""; disk c 4096 2 ",^dir_index"
drives=()
for d in a b c; do drives+=(-drive "file=$W/$d,format=raw,if=none,id=$d,cache=unsafe" -device "scsi-hd,drive=$d"); done
timeout "${TIMEOUT:-900}" qemu-system-aarch64 -M virt -cpu cortex-a57 -smp "${CPUS:-4}" -m 1024 -nic none -nographic -no-reboot -kernel "$KERNEL" -initrd "$W/rd.gz" \
	-device virtio-scsi-pci "${drives[@]}" ${QEMU_MORE:-} \
	-append "console=ttyAMA0 panic=1 oops=panic ${FULL:+q1full=$FULL} ${MORE:-}" </dev/null >"$W/log" 2>&1 || true
grep -a "^FULL\|^READING\|^GIVEN\|^BESIDE" "$W/log" | tr -d '\r' || true
fail() { grep -a -A24 "Unable to handle\|WARNING:\|BUG\|WRONG\|EXT4-fs error" "$W/log" | head -60 || true; tail -n 5 "$W/log"; echo "FAILED folders read while files come and go: $1"; exit 1; }
grep -a -q "EVERY NAME ONCE" "$W/log" && ! grep -a -q "WARNING:\|BUG:\|EXT4-fs error" "$W/log" || fail "the kernel or a reading"
for d in a b; do e2fsck -fn "$W/$d" >"$W/fsck.$d" 2>&1 || { cat "$W/fsck.$d"; fail "the file system"; }; done
[ -n "${FULL:-}" ] || {
	# Linux' own order and positions, as Meta's kernel gave them before our patch
	grep -a -q "^GIVEN .*: 0d752ef49d6ef631" "$W/log" || fail "not Linux' order"
	# a reading in the order of an index costs no more than LIMIT times one without
	awk -v l="${LIMIT:-2}" '/^READING/ { r = $(NF - 1) } END { exit !(r && r < l) }' "$W/log" || fail "too slow"
}
echo "ok  folders read while files come and go"
