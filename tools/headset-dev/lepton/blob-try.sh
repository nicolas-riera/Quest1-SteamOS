#!/bin/bash
# blob-try.sh: steps 5 to 7 of docs/lepton-prep.md in one go, under 4 minutes, everything it learns in one file. As root, Steam and SteamVR
# stopped, with out/lepton's files beside this script. Android runs in guard.py's unit and is gone at the end, whatever happens.
#   1. what is there    2. test_share twice on SteamOS    3. Android with Meta's driver for the application: test_share.apk in it, then
#   vkjson    4. if Android did not start: once with the driver left out, to tell the two apart; if all went well and time is left:
#   the application started as Steam would start it
. "$(dirname "$(readlink -f "$0")")/try-common.sh"

say "may it run?"
for p in vrcompositor vrserver steam steamwebhelper; do pgrep -x "$p" >/dev/null && { say "NOT RUN: $p runs"; exit 1; }; done
for f in test_share test_share.apk libVkLayer_quest1_android.so libquest1_vkhal.so; do u test -r "$D/$f" || { say "NOT RUN: $D/$f is missing"; exit 1; }; done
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

say "Android with Meta's driver for the application"
up=1
if start_android 75 dev "${BLOB[@]}"; then
	up=0
	peer 75
	say "test_share.apk in it"
	install_app "$D/test_share.apk" org.quest1steamos.share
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
