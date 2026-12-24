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
fps() { grep -a "display:" "$L" | tail -n "$1" | cut -c1-200; }
say "vrcompositor before"; fps 3
touch /run/q1try-since; from=$(stat -c %s "$L")

say "Android beside SteamVR"
up=1 drew=0
if start_android 90 dev "${BLOB[@]}"; then
	up=0
	say "$PKG"
	install_app "$APK" "$PKG"
	t=$((SECONDS + 45)) dead=0
	while [ $SECONDS -lt $t ]; do
		sleep 3
		# the layer says so every 5 s while the application submits
		drew=$(X /system/bin/logcat -d -s quest1_compat | grep -c "timeline waits in 5 s")
		if [ "$drew" -ge 1 ] && [ -n "${Q1_SNAP:-}" ]; then say "a picture: $Q1_SNAP"; timeout 25 bash -c "$Q1_SNAP"; Q1_SNAP=; fi
		[ "$drew" -lt 4 ] || break
		if X /system/bin/logcat -d -s hello_xr | grep -q '\[Error'; then say "the application stopped with an error"; break; fi
		X /system/bin/pidof "$PKG" >/dev/null || dead=$((dead + 1))
		[ $dead -lt 2 ] || { say "the application is gone"; break; }
	done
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
say "RESULT: Android up $up (0 is good), drew for $drew times 5 s (4 is good), SteamVR still the same $same (0 is good)"
