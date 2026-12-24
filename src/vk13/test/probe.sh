#!/bin/bash
# On the headset, as root: what the vulkan13 layer does on Qualcomm's driver, and which extensions that the driver hides for
# this GPU work. docs/vulkan13.md, "On the headset", says what to do with the answer.
#
#   probe.sh [DIR]     DIR: what src/vk13/build.sh made, and q1vk13 (default: this script's folder)
#
# Nothing is installed or changed: each step is a program of a second or two, ended after 40 s, with its own view of
# /data/vendor/gpu/qgl_config.txt (a private mount). One hidden extension at a time, so that a GPU fault has a name: the log is
# written before each step. SteamVR and Steam must be stopped: a fault may reset the GPU for everyone.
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
step() { # title, qgl keys (one per line, may be empty), vk13test's arguments
	local title=$1 keys=$2; shift 2
	say "== $title"
	{ cat $QGL; echo; echo "$keys"; } > "$T/qgl.txt"
	chmod 644 "$T/qgl.txt"
	timeout -k 5 40 unshare -m --propagation private sh -c '
		mount --bind "$1" "$2" && shift 2 && exec runuser -u steamos -- "$@"' sh "$T/qgl.txt" $QGL \
		"${RUN[@]}" "$D/vk13test" "$@" 2>&1 | grep -v '^\.\.\.\|^skip' | tee -a "$LOG"
	local r=${PIPESTATUS[0]}
	[ "$r" -lt 100 ] || say "   ended with $r (124: it hung, 139: it crashed)"
	dmesg | tail -n 200 | grep -i 'kgsl.*\(fault\|hang\|snapshot\)' | tail -n 3 | tee -a "$LOG"
	sync "$LOG"
}

RUN=("$D/q1vk13" ext)
step "the layer on the driver as it is" "" # (with the keys this headset has already)
RUN=("$D/q1vk13" 1.3)
step "the same, as Vulkan 1.3" ""
RUN=("$D/q1vk13" ext)
step "does the driver keep its descriptors in memory (not allowed by Vulkan 1.1, to know)" "" unsafe_update_after_bind
# the hidden extensions, one by one: hash of the name, docs/adreno-vk-extensions.md section 3
step "VK_EXT_extended_dynamic_state" "0x2f4e28ec=1" probe_dynamic_state
step "VK_EXT_shader_demote_to_helper_invocation" "0xab54791a=1" probe_demote
step "VK_EXT_scalar_block_layout" "0x3e27af97=1" probe_scalar_layout
step "VK_KHR_shader_float16_int8" "0x0aac4878=1" probe_float16_int8
step "VK_EXT_descriptor_indexing, update after bind" "0xc9bad40c=1" probe_update_after_bind
step "VK_EXT_descriptor_indexing, non-uniform" "0xc9bad40c=1" probe_nonuniform
step "VK_KHR_buffer_device_address" "0x2b612c64=1" probe_buffer_address
step "VK_EXT_host_query_reset, the driver's own" "0x5c029c11=1" query_reset
step "VK_KHR_imageless_framebuffer, the driver's own" "0x4ee5f927=1" imageless
say "done: $LOG"
