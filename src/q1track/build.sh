#!/bin/sh
# Build q1trackd on the headset (Holo's gcc), as a bionic executable: no NDK, linked directly
# against the runtime APEX's bionic libc/libdl from the system_a mount (holo-android-blobs).
# Output: ./q1trackd (install as /usr/local/lib/q1track/q1trackd; holo-android-tracking runs it
# from /data/local/tmp inside its mount namespace).
set -e
cd "$(dirname "$0")"
B=/apex/com.android.runtime/lib64/bionic
gcc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter \
	-fPIE -pie -mno-outline-atomics -nostdlib -nostartfiles -fno-stack-protector -U_FORTIFY_SOURCE \
	-Wl,--dynamic-linker=/system/bin/linker64 -Wl,-z,now -Wl,--no-undefined -Wl,--allow-shlib-undefined \
	-o q1trackd q1trackd.c $B/libc.so $B/libdl.so $B/libm.so
ls -la q1trackd
# q1engines: libtrackingengines.so for trackingservice (q1engines.c), install as /usr/local/lib/q1track/q1engines.so
gcc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter \
	-fPIC -shared -mno-outline-atomics -nostdlib -fno-stack-protector -U_FORTIFY_SOURCE -fvisibility=hidden \
	-Wl,-soname,libtrackingengines.so -Wl,-z,global -Wl,-z,now -Wl,--no-undefined -Wl,--allow-shlib-undefined \
	-o q1engines.so q1engines.c $B/libc.so $B/libdl.so $B/libm.so
ls -la q1engines.so
# q1hexagon: the v72 engine's libhexagon.so (q1hexagon.c), install as /usr/local/lib/q1track/q1hexagon.so (bound as
# libhexagon.so in the directory q1engines gives the v72 engine). It depends on Meta's libhexagon.so (the functions that
# are the same in both versions are found there through this library's handle) and on what Meta's depends on.
S=/android/system/lib64
gcc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter \
	-fPIC -shared -mno-outline-atomics -nostdlib -fno-stack-protector -U_FORTIFY_SOURCE -fvisibility=hidden \
	-Wl,-soname,libq1hexagon72.so -Wl,-z,now -Wl,--no-undefined -Wl,--allow-shlib-undefined -Wl,--no-as-needed \
	-o q1hexagon.so q1hexagon.c $S/libhexagon.so $S/liblog.so $S/libadsprpc_system.so $B/libc.so $B/libdl.so
ls -la q1hexagon.so
# q1wmrhal: the CONTROLLER frames' exposure for the WMR controllers (q1wmrhal.c), install as /data/local/tmp/libq1wmrhal.so
# (device/holo-wmr.sh preloads it into the sensors HAL)
gcc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter \
	-shared -fPIC -mno-outline-atomics -nostdlib -fno-stack-protector -U_FORTIFY_SOURCE -fvisibility=hidden \
	-Wl,-z,now -Wl,--no-undefined -Wl,--allow-shlib-undefined \
	-o libq1wmrhal.so q1wmrhal.c $B/libc.so $B/libdl.so $B/libm.so -lgcc
ls -la libq1wmrhal.so
# q1jedi: Quest 2 controllers (q1jedi.c), install as /data/local/tmp/libq1jedi.so (device/holo-android-tracking.sh
# preloads it into the sensors HAL and trackingservice)
gcc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter \
	-shared -fPIC -mno-outline-atomics -nostdlib -fno-stack-protector -U_FORTIFY_SOURCE -fvisibility=hidden \
	-Wl,-z,now -Wl,--no-undefined -Wl,--allow-shlib-undefined \
	-o libq1jedi.so q1jedi.c $B/libc.so $B/libdl.so
ls -la libq1jedi.so
