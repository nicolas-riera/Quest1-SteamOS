#!/bin/bash
# fexcheck.sh IMAGE.vm WORK [with|without]: what FEX's Linux side needs of the kernel (fexcheck.c, and Linux's own tests of openat2 and
# MAP_FIXED_NOREPLACE), in QEMU with the headset's kernel. Once on a CPU without the atomics and once on one that has them. Two minutes.
# "with" or "without": the kernel has to have it, or must not (Q1_FEX, tools/build-boot.sh); without a word both are right, but not a part of it.
# Needs qemu-system-aarch64, cpio, curl, and an arm64 compiler (the machine's own, or aarch64-linux-gnu-gcc).
set -euo pipefail
KERNEL=$1 W=$2/fexcheck WANT=${3:-any} HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-$([ "$(uname -m)" = aarch64 ] && echo gcc || echo aarch64-linux-gnu-gcc)}
rm -rf "$W" && mkdir -p "$W/root/st" "$W/linux/openat2" "$W/linux/vm"
$CC -static -O1 -Wall -Wno-unused-result -o "$W/root/init" "$HERE/fexcheck.c" -lpthread

# Linux 6.1's tools/testing/selftests, GPL-2.0: fetched, not kept here
while read -r sum f; do
	curl -fsSL --retry 6 --retry-delay 10 --retry-all-errors -o "$W/linux/$f" "https://raw.githubusercontent.com/torvalds/linux/v6.1/tools/testing/selftests/$f"
	echo "$sum  $W/linux/$f" | sha256sum -c --quiet
done <<'SUMS'
31066d67ee3cc36e23a74f4a9ef48c5f809526026d82a64628aa4d5259276abf kselftest.h
e992b11431d778bbb96535282f27701d7ec83d1746461f49d8400f6da3d24437 openat2/helpers.h
b5d92c6cbde39d280dc5b47fb0aff34d862cfb2cf458154b54a4af33ab115e02 openat2/helpers.c
5a3f5560e4c35ce17534bf9c01d4778366cdbec5189746de2c608c34a81715a6 openat2/openat2_test.c
45938550af7b28d5aaeb3f831f30447c1ec599cf4a723c1b918c69fea77c0097 openat2/resolve_test.c
903a8271b3dda0e47839eed3bb0241859f64ffba4ff269951a3518731290d40a openat2/rename_attack_test.c
8ebeef9bb5069138abf51e1476acc105006c4713e577b1192195d5a01d6564bb vm/map_fixed_noreplace.c
SUMS
# the emulated machine is slow: a tenth of the rounds
sed -i 's/^#define ROUNDS 400000$/#define ROUNDS 40000/' "$W/linux/openat2/rename_attack_test.c"
for t in openat2_test resolve_test rename_attack_test; do
	$CC -static -O2 -w -o "$W/root/st/$t" "$W/linux/openat2/$t.c" "$W/linux/openat2/helpers.c"
done
$CC -static -O2 -w -o "$W/root/st/map_fixed_noreplace" "$W/linux/vm/map_fixed_noreplace.c"
(cd "$W/root" && find . | cpio -o -H newc --quiet | gzip -1) >"$W/rd.gz"

for cpu in cortex-a57 cortex-a76; do
	timeout "${TIMEOUT:-600}" qemu-system-aarch64 -M virt -cpu $cpu -smp 4 -m 1024 -nic none -nographic -no-reboot -kernel "$KERNEL" -initrd "$W/rd.gz" \
		-append "console=ttyAMA0 panic=1 oops=panic" </dev/null >"$W/$cpu.log" 2>&1 || true
	case $WANT in with) good="ALL AS IN LINUX" ;; without) good="NONE HERE" ;; *) good="ALL AS IN LINUX\|NONE HERE" ;; esac
	grep -a -q "$good" "$W/$cpu.log" && ! grep -a "WARNING:\|BUG:" "$W/$cpu.log" ||
		{ grep -a "BAD line\|HERE\|not ok" "$W/$cpu.log" | head -60; grep -a -A24 "Unable to handle\|WARNING:\|BUG" "$W/$cpu.log" | head -60; tail -n 5 "$W/$cpu.log"
		  echo "FAILED what FEX needs of the kernel ($cpu)"; exit 1; }
done
echo "ok  what FEX needs of the kernel: $(grep -a -o "$good" "$W/cortex-a76.log" | head -1)"
