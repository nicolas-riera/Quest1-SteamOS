#!/bin/bash
# gamecalls.sh ENGINE IMAGE.vm LIBRARIES WORK [32]: what a game's own code gets from Encore's engine for calls of Android's C library
# (src/questgames/test/guest_libc_test.c), without a headset: the engine (encore-engine, arm64) in QEMU with the headset's kernel. Ten seconds.
# 32: the test as a 32-bit game's library (the engine translates it: older kernels, and QEMU's CPU either way).
# LIBRARIES: a folder with SteamOS's arm64 ld-linux-aarch64.so.1, libc.so.6 and libm.so.6. Needs qemu-system-aarch64, cpio, aarch64-linux-gnu-gcc
# (or an arm64 machine's gcc); clang and lld for 32.
set -euo pipefail
ENGINE=$1 KERNEL=$2 LIBRARIES=$3 W=$4/gamecalls HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-$([ "$(uname -m)" = aarch64 ] && echo gcc || echo aarch64-linux-gnu-gcc)}
rm -rf "$W" && mkdir -p "$W/root/lib" "$W/root/game" "$W/android"
$CC -static -O1 -Wall -o "$W/root/init" "$HERE/gamecalls.c"
$CC -shared -fPIC -O1 -Wall -DPRELOAD -o "$W/root/lib/preload.so" "$HERE/gamecalls.c" -ldl
cp "$ENGINE" "$W/root/engine"
cp -L "$LIBRARIES"/{ld-linux-aarch64.so.1,libc.so.6,libm.so.6} "$W/root/lib/"
# the game's side: Android's two libraries by name alone, the engine has them
GAME=("$CC") END=(-lgcc)
[ "${5:-64}" = 32 ] && GAME=("${CLANG:-clang}" --target=armv7a-linux-androideabi24 -fuse-ld=lld -mthumb) END=()
GAME+=(-shared -nostdlib -fPIC)
for l in c m; do "${GAME[@]}" -Wl,-soname,lib$l.so -o "$W/android/lib$l.so" -x c /dev/null; done
"${GAME[@]}" -O1 -w -fno-builtin -fno-stack-protector -Wl,-soname,libguest.so -Wl,--no-as-needed -Wl,-z,max-page-size=4096 \
	-o "$W/root/game/libguest.so" "$HERE/../../src/questgames/test/guest_libc_test.c" -L"$W/android" -lc -lm "${END[@]}"
(cd "$W/root" && find . | cpio -o -H newc --quiet | gzip -1) >"$W/rd.gz"
timeout "${TIMEOUT:-120}" qemu-system-aarch64 -M virt -cpu cortex-a72 -smp 2 -m 2048 -nic none -nographic -no-reboot -kernel "$KERNEL" -initrd "$W/rd.gz" \
	-append "console=ttyAMA0 panic=1 quiet" </dev/null >"$W/log" 2>&1 || true
grep -a -q "GAME CALLS: 0 wrong" "$W/log" && grep -a -q "ENGINE ended with 0, signal 0" "$W/log" ||
	{ grep -a " E \[\|WRONG\|GAME CALLS\|ENGINE\|error" "$W/log" | cut -c1-240 | head -30; echo "FAILED a game's calls of the C library, ${5:-64} bits"; exit 1; }
echo "ok  a game's calls of the C library, ${5:-64} bits"
