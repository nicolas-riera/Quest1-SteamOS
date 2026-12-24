#!/bin/bash
# hello-try.sh: step 8 of docs/lepton-prep.md, Khronos' hello_xr for Android against the SteamVR that runs, under 4 minutes, in one file. As
# root; SteamVR started, Steam stopped (memory), the panels on at the lowest brightness (AGENTS.md, section 6): whoever starts this
# does that, and undoes it. Android runs in guard.py's unit and is gone at the end, whatever happens.
#   hello-try.sh [FILE.apk PACKAGE]     another one with an android.app.NativeActivity
#   Q1_SNAP="command"                   run once while the application draws (tools/headset-dev/snap.sh OUT.png: a picture with the room in it)
MAX=1000 FLOOR=260 NEED=1000
. "$(dirname "$(readlink -f "$0")")/try-common.sh"
APK=${1:-$D/hello_xr-Vulkan-release-1.1.65.apk} PKG=${2:-org.khronos.openxr.hello_xr.vulkan} L=/tmp/quest1-compat-vrcompositor.log R=/tmp/steamvr/logs

say "may it run?"
VR=$(pgrep -x vrcompositor | head -n 1)
[ -n "$VR" ] || { say "NOT RUN: SteamVR does not run"; exit 1; }
for f in "$APK" "$D/libVkLayer_quest1_android.so" "$D/libquest1_vkhal.so"; do u test -r "$f" || { say "NOT RUN: $f is missing"; exit 1; }; done
pgrep -x steamwebhelper >/dev/null && echo "Steam runs: less memory, the guard may refuse"
echo "ignore the proximity sensor: $(tr '\0' '\n' <"/proc/$(systemctl show -p MainPID --value monado)/environ" 2>/dev/null | grep IGNORE_PROX), brightness: $(cat /tmp/quest1-brightness 2>/dev/null)"
grep -E "MemAvail|SwapFree" /proc/meminfo; ls -la /opt/steamvr/bin/androidarm64/
echo "SteamVR's client for Android asks for:"
grep -a -o -E "AHardwareBuffer_[a-zA-Z]+|VK_(KHR|EXT|ANDROID|NV)_[a-z0-9_]+|CSharedSemaphoreLinux" /opt/steamvr/bin/androidarm64/vrclient.so | sort | uniq -c
# 11 s of the application: its threads, then what the layer said of the last 5 s
RATES=()
look() {
	say "$1: where it waits"; timeout 25 python3 "$D/appwatch.py" "$PKG" 11
	RATES+=("$1: $(X /system/bin/logcat -d -s quest1_compat | grep "submissions in" | tail -n 1 | sed 's/.*quest1_compat: //')")
	echo "${RATES[-1]}"
}
fps() { grep -a "display:" "$L" | tail -n "$1" | cut -c1-200; }
say "vrcompositor before"; fps 3
touch /run/q1try-since; from=$(stat -c %s "$L")

say "Android beside SteamVR"
up=1 drew=0
if start_android 90 dev "${BLOB[@]}"; then
	up=0
	say "$PKG"
	install_app "$APK" "$PKG" && t=$((SECONDS + 30)) || t=0
	dead=0
	while [ $SECONDS -lt $t ]; do
		sleep 3
		# the layer says so every 5 s while the application submits
		drew=$(X /system/bin/logcat -d -s quest1_compat | grep -c "submissions in")
		[ "$drew" -lt 2 ] || break
		if X /system/bin/logcat -d -s hello_xr | grep -q '\[Error'; then say "the application stopped with an error"; break; fi
		X /system/bin/pidof "$PKG" >/dev/null || dead=$((dead + 1))
		[ $dead -lt 2 ] || { say "the application is gone"; break; }
	done
	if [ "$drew" -ge 1 ]; then
		# Where does a frame wait? As it is; then with the priority of a normal program (the unit's is low, and all of Android shares it);
		# then with the rest of Android's programs stopped
		look "as it is"
		H=$(python3 -c "import sys; sys.path.insert(0, '$D'); import appwatch; print(appwatch.find('$PKG') or '')")
		say "the functions its threads are in"; timeout 40 python3 "$D/appwatch.py" "$PKG" stacks
		renice -n 0 -p $(ls "/proc/$H/task") >/dev/null 2>&1; echo -5 >"/proc/$H/autogroup"
		look "nice 0"
		[ -z "${Q1_SNAP:-}" ] || { say "a picture: $Q1_SNAP"; timeout 25 bash -c "$Q1_SNAP"; }
		for p in com.android.systemui com.android.launcher3 com.android.settings com.android.providers.media.module surfaceflinger; do
			q=$(python3 -c "import sys; sys.path.insert(0, '$D'); import appwatch; print(appwatch.find('$p') or appwatch.find('/system/bin/$p') or '')")
			[ -z "$q" ] || kill -STOP "$q"
		done
		look "nice 0, without Android's own pictures"
	fi
	drew=$(X /system/bin/logcat -d -s quest1_compat | grep -c "submissions in")
	say "the application: $drew times 5 s of drawing"
	# of a crash, the thread that crashed only: "pid: ..., tid: ..." begins each
	X /system/bin/logcat -d -v threadtime |
		grep -a -E "hello_xr:|quest1_compat|quest1_hal|OpenXR-Loader: (Error|Warning)|F DEBUG  |libc  .*Fatal" |
		awk '/F DEBUG .* tid: /{n++} !/F DEBUG/ || n < 2' | tail -n 250
fi
say "vrcompositor meanwhile"; tail -c +"$((from + 1))" "$L" | tail -n 60 | cut -c1-220
android_said "beside SteamVR"
say "SteamVR's logs"
find $R /home/steamos/.local/share/Steam/logs -newer /run/q1try-since -type f -size -4M 2>/dev/null
for f in $(find $R -newer /run/q1try-since -type f \( -name "vrserver*" -o -name "vrcompositor*" -o -name "vrclient*" -o -name "*xr*" \)); do
	echo "--- $f"; tail -n "$(case $f in *xrclient*) echo 400 ;; *) echo 80 ;; esac)" "$f" | cut -c1-300
done
rm -f /run/q1try-since
stop_android
sleep 6
say "vrcompositor after"; fps 2
[ "$(pgrep -x vrcompositor | head -n 1)" = "$VR" ] && same=0 || same=1
dmesg | grep -i -E "kgsl|gpu fault|q1-core" | tail -n 15
if [ $SECONDS -lt 185 ] && [ -x /opt/steamvr/bin/linuxarm64/helloxr ]; then
	say "the same program without Android, to compare"
	# through our Vulkan (steamvr-q1 gives that to vrcompositor alone); it ends when its input does
	u "${V[@]}" XR_RUNTIME_JSON=/opt/steamvr/steamxr_linuxarm64.json \
		LD_LIBRARY_PATH=/usr/local/lib/quest1-vk:/opt/steamvr/bin/linuxarm64:/opt/hybris/lib \
		timeout 14 /opt/steamvr/bin/linuxarm64/helloxr -g Vulkan2 < <(sleep 15) >/run/q1try-native 2>&1 &
	N=$!
	sleep 5
	timeout 20 python3 "$D/appwatch.py" /opt/steamvr/bin/linuxarm64/helloxr 6
	wait $N
	tail -n 15 /run/q1try-native; rm -f /run/q1try-native
fi
say "RESULT: Android up $up (0 is good), drew for $drew times 5 s (4 and more is good), SteamVR still the same $same (0 is good)"
[ ${#RATES[@]} = 0 ] || printf '=== %s\n' "${RATES[@]}"
