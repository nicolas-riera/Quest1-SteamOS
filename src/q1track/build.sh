#!/bin/sh
# Build q1trackd on the headset (Holo's gcc), as a bionic executable: no NDK, linked directly
# against the runtime APEX's bionic libc/libdl from the system_a mount (holo-android-blobs).
# Output: ./q1trackd (install as /usr/local/lib/q1track/q1trackd; holo-android-tracking runs it
# from /data/local/tmp inside its mount namespace).
set -e
cd "$(dirname "$0")"
B=/apex/com.android.runtime/lib64/bionic
gcc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter \
	-fPIE -pie -nostdlib -nostartfiles -fno-stack-protector -U_FORTIFY_SOURCE \
	-Wl,--dynamic-linker=/system/bin/linker64 -Wl,-z,now -Wl,--no-undefined -Wl,--allow-shlib-undefined \
	-o q1trackd q1trackd.c $B/libc.so $B/libdl.so $B/libm.so
ls -la q1trackd
# q1engines: libtrackingengines.so for trackingservice (q1engines.c), install as /usr/local/lib/q1track/q1engines.so
gcc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter \
	-fPIC -shared -nostdlib -fno-stack-protector -U_FORTIFY_SOURCE -fvisibility=hidden \
	-Wl,-soname,libtrackingengines.so -Wl,-z,global -Wl,-z,now -Wl,--no-undefined -Wl,--allow-shlib-undefined \
	-o q1engines.so q1engines.c $B/libc.so $B/libdl.so
ls -la q1engines.so
# q1hexagon: libhexagon.so for trackingservice (q1hexagon.c), install as /usr/local/lib/q1track/q1hexagon.so; it needs
# what Meta's needs (liblog, libadsprpc_system): boltlib looks FastRPC functions up through libhexagon.so's handle
S=/android/system/lib64
gcc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter \
	-fPIC -shared -nostdlib -fno-stack-protector -U_FORTIFY_SOURCE -fvisibility=hidden \
	-Wl,-soname,libhexagon.so -Wl,-z,now -Wl,--no-undefined -Wl,--allow-shlib-undefined -Wl,--no-as-needed \
	-o q1hexagon.so q1hexagon.c $S/liblog.so $S/libadsprpc_system.so $B/libc.so $B/libdl.so
ls -la q1hexagon.so
