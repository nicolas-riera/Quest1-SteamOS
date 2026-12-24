#!/bin/bash
# On the headset, as root: what the vulkan13 layer does on Qualcomm's driver (docs/vulkan13.md, "On the headset").
#
#   probe.sh [DIR]     DIR: what src/vk13/build.sh made (default: this script's folder)
#
# Nothing is installed or changed: each step is a program of a second or two, started as steamos by q1vk13, ended after 40 s.
# The log is written before each step, so that a GPU fault has a name; only faults newer than the step are shown. SteamVR and
# Steam must be stopped: a fault may reset the GPU for everyone.
set -u
D=${1:-$(cd "$(dirname "$0")" && pwd)}
LOG=${LOG:-/userdata/vk13-probe.log}
QGL=/data/vendor/gpu/qgl_config.txt
[ "$(id -u)" = 0 ] || { echo "as root"; exit 2; }
[ -e $QGL ] || { echo "no $QGL: this system's driver settings are not installed (device/install-image.sh)"; exit 2; }
for f in vk13test libVkLayer_quest1_vulkan13.so libVkLayer_khronos_synchronization2.so q1vk13; do
	[ -e "$D/$f" ] || { echo "no $D/$f"; exit 2; }
done
if pgrep -x vrcompositor > /dev/null || pgrep -x steam > /dev/null; then
	echo "stop SteamVR and Steam first (AGENTS.md, section 5)"; exit 2
fi
T=$(mktemp -d /run/vk13-probe.XXXX)
trap 'rm -rf "$T"' EXIT
chmod 755 "$T"
: > "$LOG"

say() { echo "$*" | tee -a "$LOG"; sync "$LOG"; }
step() { # title, one more qgl key for this step (may be empty), mode, vk13test's arguments
	local title=$1 key=$2 mode=$3 since r; shift 3
	say "== $title"
	since=$(cut -d' ' -f1 /proc/uptime)
	{ cat $QGL; echo; echo "$key"; } > "$T/qgl.txt"
	chmod 644 "$T/qgl.txt"
	timeout -k 5 40 unshare -m --propagation private sh -c '
		mount --bind "$1" "$2" && shift 2 && exec runuser -u steamos -- "$@"' sh "$T/qgl.txt" $QGL \
		"$D/q1vk13" "$mode" "$D/vk13test" "$@" 2>&1 | grep -v '^\.\.\.\|ui_compat_layer' | tee -a "$LOG"
	r=${PIPESTATUS[0]}
	[ "$r" -lt 100 ] || say "   ended with $r (124: it hung, 139: it crashed)"
	dmesg | awk -v since="$since" 'tolower($0) ~ /kgsl.*(fault|hang|snapshot)/ {
		t = $0; sub(/^\[ */, "", t); sub(/\].*/, "", t); if (t + 0 >= since + 0) print }' | tail -n 5 | tee -a "$LOG"
	sync "$LOG"
}

step "the layer, and the hidden extensions that q1vk13 shows" "" ext
step "the same, as Vulkan 1.3" "" 1.3
step "VK_EXT_shader_demote_to_helper_invocation" "0xab54791a=1" ext probe_demote
step "when the driver takes a set's contents (not allowed by Vulkan 1.1, to know)" "" ext unsafe_set_moments
say "done: $LOG"
