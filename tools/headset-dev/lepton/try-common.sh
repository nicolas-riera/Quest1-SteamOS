# try-common.sh: what blob-try.sh and hello-try.sh share (sourced): one file for all that is said, a time limit over everything, Android in
# guard.py's unit and gone at the end.
if [ -z "${Q1_TRY:-}" ]; then
	mkdir -p /userdata/lepton-prep
	export Q1_TRY=/userdata/lepton-prep/$(basename "$0" .sh)-$(date +%m%d-%H%M%S).txt
	timeout -k 8 232 bash "$0" "$@" 2>&1 | head -c 6000000 >"$Q1_TRY"
	grep -a '^=== ' "$Q1_TRY"
	echo "all of it: $Q1_TRY"
	exit
fi
D=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
# podman, as steamos, does nothing at all from a folder that steamos cannot enter, /root above all (2026-12-24: "cannot chdir to /root", an
# application never installed and taken for one that died)
cd / || exit 1
UNIT=q1exp-q1try C=lepton-dev PEER= GUARD= MAX=${MAX:-900} FLOOR=${FLOOR:-400} NEED=${NEED:-900}
BLOB=(--env Q1_LEPTON_GPU=blob --env Q1_LEPTON_NET=host)
say() { echo; echo "=== [$SECONDS s] $*"; }
u() { runuser -u steamos -- env HOME=/home/steamos XDG_RUNTIME_DIR=/run/user/1000 "$@"; }
P=/product/bin:/apex/com.android.runtime/bin:/apex/com.android.art/bin:/system_ext/bin:/system/bin:/system/xbin:/vendor/bin
X() { u timeout 12 podman exec -e PATH=$P "$C" "$@" </dev/null; }
logs() { ls -td /userdata/lepton-prep/q1try-*/ 2>/dev/null | head -1; }
V=(env QUEST1_STEAMVR_COMPAT=1 LD_LIBRARY_PATH=/usr/local/lib/quest1-vk:/opt/hybris/lib LD_PRELOAD=/opt/hybris/lib/libbionictls.so)
peer() { u timeout "$1" "${V[@]}" "$D/test_share" gpu @q1share compositor 300 >"/run/q1try-peer" 2>&1 & PEER=$!; }
peer_said() { wait "$PEER"; local r=$?; PEER=; say "$1: the compositor's side ended with $r"; cat /run/q1try-peer; return $r; }

# SteamVR's own hello_xr, without Android, for so many seconds (it ends when its input does), through our Vulkan (steamvr-q1 gives that to
# vrcompositor alone)
NATIVE=/opt/steamvr/bin/linuxarm64/helloxr
native() {
	u "${V[@]}" XR_RUNTIME_JSON=/opt/steamvr/steamxr_linuxarm64.json \
		LD_LIBRARY_PATH=/usr/local/lib/quest1-vk:/opt/steamvr/bin/linuxarm64:/opt/hybris/lib \
		timeout "$1" $NATIVE -g Vulkan2 < <(sleep $(($1 + 1))) >/run/q1try-native 2>&1
}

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
	"$D/guard.py" q1try --minutes 3.5 --max-mb "$MAX" --floor-mb "$FLOOR" --need-mb "$NEED" "$@" -- "$D/lepton-q1" start "$what" >/run/q1try-guard 2>&1 &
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
	grep -a -E "q1share|hello_xr|quest1_compat|quest1_hal|[Oo]pen[Xx][Rr]|vrclient|[Vv]ulkan|[Aa]dreno|kgsl|gsl|linker|dlopen|SIG[A-Z]+|Fatal|DEBUG  |hwcomposer|tombstone|not found|cannot locate" /run/q1try-log |
		grep -a -v -E "Class not found|getTransport" | tail -n 400
	say "$1: logcat, all of it"; cat /run/q1try-log; rm -f /run/q1try-log
}

# an .apk into the "dev" container, and what Lepton does by itself for a game: our layer in Android's settings; then its start
install_app() { # the .apk, its package
	local said
	said=$(u timeout 60 podman exec -i -e PATH=$P "$C" /system/bin/pm install -g -S "$(stat -c %s "$1")" <"$1" 2>&1)
	echo "$said"
	grep -q '^Success' <<<"$said" || { say "NOT INSTALLED: $1"; return 1; }
	X /system/bin/sh -c "settings put global gpu_debug_app $2; settings put global enable_gpu_debug_layers 1
		settings put global gpu_debug_layers VK_LAYER_QUEST1_steamvr_compat
		cmd activity start -S -n $2/android.app.NativeActivity"
	return 0
}
