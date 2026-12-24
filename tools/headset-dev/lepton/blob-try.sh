#!/bin/bash
# blob-try.sh: steps 5 to 7 of docs/lepton-prep.md in one go, under 4 minutes, everything it learns in one file. As root, Steam and SteamVR
# stopped, with out/lepton's files beside this script. Android runs in guard.py's unit and is gone at the end, whatever happens.
#   1. what is there    2. test_share twice on SteamOS    3. Android with Meta's driver for the application: test_share.apk in it, then
#   vkjson    4. if Android did not start: once with the driver left out, to tell the two apart; if all went well and time is left:
#   the application started as Steam would start it
if [ -z "${Q1_TRY:-}" ]; then
	mkdir -p /userdata/lepton-prep
	export Q1_TRY=/userdata/lepton-prep/blob-try-$(date +%m%d-%H%M%S).txt
	timeout -k 8 232 bash "$0" "$@" 2>&1 | head -c 6000000 >"$Q1_TRY"
	grep -a '^=== ' "$Q1_TRY"
	echo "all of it: $Q1_TRY"
	exit
fi
D=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
UNIT=q1exp-blobtry C=lepton-dev PEER= GUARD=
say() { echo; echo "=== [$SECONDS s] $*"; }
u() { runuser -u steamos -- env HOME=/home/steamos XDG_RUNTIME_DIR=/run/user/1000 "$@"; }
P=/product/bin:/apex/com.android.runtime/bin:/apex/com.android.art/bin:/system_ext/bin:/system/bin:/system/xbin:/vendor/bin
X() { u timeout 12 podman exec -e PATH=$P "$C" "$@" </dev/null; }
logs() { ls -td /userdata/lepton-prep/blobtry-*/ 2>/dev/null | head -1; }
V=(env QUEST1_STEAMVR_COMPAT=1 LD_LIBRARY_PATH=/usr/local/lib/quest1-vk:/opt/hybris/lib LD_PRELOAD=/opt/hybris/lib/libbionictls.so)
peer() { u timeout "$1" "${V[@]}" "$D/test_share" gpu @q1share compositor 300 >"/run/q1try-peer" 2>&1 & PEER=$!; }
peer_said() { wait "$PEER"; local r=$?; PEER=; say "$1: the compositor's side ended with $r"; cat /run/q1try-peer; return $r; }

stop_android() {
	systemctl stop "$UNIT.service" 2>/dev/null
	[ -z "$GUARD" ] || wait "$GUARD"
	GUARD=
	u timeout 10 podman rm -fi "$C" >/dev/null 2>&1
}
trap 'stop_android; [ -z "$PEER" ] || kill "$PEER"; rm -f /run/q1try-peer /run/q1try-guard' EXIT
trap 'say "time over"; exit 1' TERM

start_android() { # seconds to wait, the context or the .apk, what else for guard.py
	local limit=$((SECONDS + $1)) what=$2 before
	before=$(logs)
	shift 2
	"$D/guard.py" blobtry --minutes 3 --max-mb 900 --floor-mb 400 --need-mb 900 "$@" -- "$D/lepton-q1" start "$what" >/run/q1try-guard 2>&1 &
	GUARD=$!
	while [ $SECONDS -lt $limit ]; do
		sleep 1
		if [ "$(logs)" != "$before" ] && grep -aq "Boot complete" "$(logs)out.log" 2>/dev/null; then say "Android is up"; return 0; fi
		kill -0 "$GUARD" 2>/dev/null || break
	done
	say "Android is NOT up"
	return 1
}

android_said() {
	say "$1: lepton's own output"; tail -c 6000 "$(logs)out.log"; cat /run/q1try-guard
	tail -n 4 "$(logs)guard.log"
	say "$1: properties, settings, folders"
	X /system/bin/sh -c 'getprop | grep -E "vulkan|egl|gralloc|debuggable|sdk\]|boot|init.svc" ; settings list global | grep gpu_debug
		ls -la /vendor/enabled_vulkan_layers /vendor/lib64/hw/vulkan* /data/vendor/gpu /dev/kgsl-3d0 /dev/ion; ls -la /data/app/*/*/lib/arm64
		ls /vendor/lib64; ps -A -o PID,STAT,WCHAN,NAME'
	say "$1: logcat, the lines that matter"
	X /system/bin/logcat -d -v threadtime >/run/q1try-log 2>&1
	grep -a -E "q1share|quest1_compat|[Vv]ulkan|[Aa]dreno|kgsl|gsl|linker|dlopen|SIG[A-Z]+|Fatal|DEBUG  |hwcomposer|tombstone|not found|cannot locate" /run/q1try-log |
		grep -a -v -E "Class not found|getTransport" | tail -n 400
	say "$1: logcat, all of it"; cat /run/q1try-log; rm -f /run/q1try-log
}

say "may it run?"
for p in vrcompositor vrserver steam steamwebhelper; do pgrep -x "$p" >/dev/null && { say "NOT RUN: $p runs"; exit 1; }; done
for f in test_share test_share.apk libVkLayer_quest1_android.so; do u test -r "$D/$f" || { say "NOT RUN: $D/$f is missing"; exit 1; }; done
chmod +x "$D/test_share"

say "what is there"
uname -r; ls -ld /vendor /vendor/lib64/hw/vulkan.msm8998.so; sha256sum "$D"/test_share* "$D"/libVk* /vendor/lib64/hw/vulkan.msm8998.so
cat /home/steamos/.local/share/lepton-q1/blobs.txt; cat /data/vendor/gpu/qgl_config.txt | grep -v '^;'; grep -E "MemAvail|SwapFree" /proc/meminfo
ls -la /run/user/1000/ | grep wayland
python3 -c 'import socket; socket.socket(socket.AF_UNIX).connect("/run/user/1000/wayland-lepton"); print("a compositor answers")' 2>&1 | tail -n 1

say "test_share twice on SteamOS"
peer 25; sleep 0.5
u timeout 20 "${V[@]}" "$D/test_share" gpu @q1share app 300; say "the application's side ended with $?"
peer_said "SteamOS alone"; alone=$?

BLOB=(--env Q1_LEPTON_GPU=blob --env Q1_LEPTON_NET=host)
say "Android with Meta's driver for the application"
up=1
if start_android 75 dev "${BLOB[@]}"; then
	up=0
	peer 75
	say "test_share.apk in it"
	N=$(stat -c %s "$D/test_share.apk")
	u timeout 45 podman exec -i -e PATH=$P "$C" /system/bin/pm install -g -S "$N" <"$D/test_share.apk"
	# what Lepton does by itself for a game, not in a "dev" container
	X /system/bin/sh -c 'settings put global gpu_debug_app org.quest1steamos.share; settings put global enable_gpu_debug_layers 1
		settings put global gpu_debug_layers VK_LAYER_QUEST1_steamvr_compat
		cmd activity start -S -n org.quest1steamos.share/android.app.NativeActivity; sleep 2
		for p in $(pidof org.quest1steamos.share); do grep -E "Seccomp|Threads" /proc/$p/status; grep -o "/.*\.so" /proc/$p/maps | grep -E "vendor|VkLayer|app" | sort -u; done'
	for _ in $(seq 25); do kill -0 "$PEER" 2>/dev/null || break; X /system/bin/pidof org.quest1steamos.share >/dev/null || { sleep 1; break; }; sleep 1; done
	kill "$PEER" 2>/dev/null
	peer_said "SteamOS and Android"; both=$?
	say "vkjson: the driver as Android's own service sees it"
	X /system/bin/cmd gpu vkjson | grep -a -E '"(deviceName|driverVersion|apiVersion|extensionName)"' | sort -u | tr -s ' \n' ' '
fi
android_said "Meta's driver"
stop_android

if [ $up = 1 ] && [ $SECONDS -lt 170 ]; then
	say "the same with everything in software: is it the driver?"
	start_android 50 dev --env Q1_LEPTON_NET=host; soft=$?
	android_said "software"
	say "RESULT: Android does not start with Meta's driver; in software: $([ $soft = 0 ] && echo it does || echo neither)"
	exit 1
fi
if [ "${both:-1}" = 0 ] && [ $SECONDS -lt 145 ]; then
	say "test_share.apk as Steam would start it"
	C=lepton-test_share.apk
	peer 80
	start_android 70 "$D/test_share.apk" "${BLOB[@]}"
	for _ in $(seq 20); do kill -0 "$PEER" 2>/dev/null || break; sleep 1; done
	kill "$PEER" 2>/dev/null
	peer_said "as Steam would"; steam=$?
	android_said "as Steam would"
	stop_android
fi
say "RESULT (0 is good): SteamOS alone $alone, Android up $up, SteamOS and Android ${both:-not run}, as Steam would ${steam:-not run}"
dmesg | grep -i -E "kgsl|adreno|gpu fault" | tail -n 15
