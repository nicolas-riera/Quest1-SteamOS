#!/bin/bash
# seen-try.sh: why hello_xr draws and is not seen (docs/lepton-prep.md, "Why a slow application is not seen"), under 4 minutes, in one file. As root,
# in hello-try.sh's conditions: SteamVR started, Steam stopped, the panels on at the lowest brightness, by whoever starts this.
# Three times the same program, with what vrcompositor makes of it (scenewatch) and whose work the GPU does (gputrace.sh, gpuexcl.py beside
# this script): SteamVR's own without Android, before anything else; the one in Android as it comes, then uncovered by hand; SteamVR's own again,
# uncovered by hand.
#   Q1_SNAP="sh /root/snap.sh"          a picture of the panels, given the name of the file to write (the room is in it: delete it afterwards)
MAX=1000 FLOOR=260 NEED=1000
. "$(dirname "$(readlink -f "$0")")/try-common.sh"
APK=$D/hello_xr-Vulkan-release-1.1.65.apk PKG=org.khronos.openxr.hello_xr.vulkan L=/tmp/quest1-compat-vrcompositor.log R=/tmp/steamvr/logs

say "may it run?"
VR=$(pgrep -x vrcompositor | head -n 1)
[ -n "$VR" ] || { say "NOT RUN: SteamVR does not run"; exit 1; }
for f in "$APK" "$D/libVkLayer_quest1_android.so" "$D/libquest1_vkhal.so" "$D/scenewatch" "$D/gputrace.sh" "$D/gpuexcl.py"; do
	u test -r "$f" || { say "NOT RUN: $f is missing"; exit 1; }
done
grep -E "MemAvail|SwapFree" /proc/meminfo
echo "doNotFadeToGrid: $(grep -s doNotFadeToGrid /home/steamos/.local/share/Steam/config/steamvr.vrsettings || echo "not set")"

SAID=()
watch() { # what it is, seconds, "show" or nothing
	say "$1"
	(sleep 4; sh "$D/gputrace.sh" 1 >/dev/null 2>&1) &
	local trace=$! out
	out=$(u timeout $(($2 + 8)) "$D/scenewatch" "$2" $3 2>&1)
	wait $trace
	echo "$out"
	SAID+=("$1: $(tail -n 1 <<<"$out")")
	echo "the GPU, a second of it:"; python3 "$D/gpuexcl.py" /tmp/gpu.trace; rm -f /tmp/gpu.trace
	grep -a "display:.*per frame" "$L" | tail -n 1 | cut -c1-200
}
rings() { say "the GPU's contexts"; timeout 5 head -c 6000 /sys/kernel/debug/kgsl/kgsl-3d0/ctx; }
snap() { [ -z "${Q1_SNAP:-}" ] || { say "a picture: $1"; timeout 20 $Q1_SNAP "/userdata/lepton-prep/seen-$1.png"; }; }

native 14 & N=$!
sleep 3
watch "without Android" 7
wait $N; rm -f /run/q1try-native

say "Android beside SteamVR"
up=1
if start_android 60 dev "${BLOB[@]}" && install_app "$APK" "$PKG"; then
	up=0
	for i in 1 2 3 4 5 6 7 8; do
		sleep 2
		! X /system/bin/logcat -d -s quest1_compat | grep -q "submissions in" || break
	done
	watch "Android, as it comes" 8
	rings
	snap android-covered
	watch "Android, uncovered" 12 show
	snap android-uncovered
	say "the layer in Android"; X /system/bin/logcat -d -s quest1_compat quest1_hal | cut -c1-330 | tail -n 60
fi
stop_android
sleep 3
if [ $SECONDS -lt 195 ]; then
	native 16 & N=$!
	sleep 3
	watch "without Android, uncovered" 9 show
	wait $N; rm -f /run/q1try-native
fi
sleep 1
say "vrcompositor's own count of each"
grep -a -h -A 9 "Cumulative stats for pid" $R/vrcompositor.txt | grep -a -E "stats for pid|Total\.\.|Startup|Timed|Time\.\.|Game Info" | tail -n 18 | cut -c1-200
grep -a -E "layers of an app|given up" "$L" | tail -n 12
[ "$(pgrep -x vrcompositor | head -n 1)" = "$VR" ] && same=0 || same=1
dmesg | grep -i -E "kgsl|gpu fault" | tail -n 5
say "RESULT: Android up $up (0 is good), SteamVR still the same $same (0 is good)"
printf '=== %s\n' "${SAID[@]}"
