#!/bin/bash
# What is different on the Quest 1, as wrappers around the functions of Valve's Lepton (lepton-q1 puts this file in the
# place of liblepton.sh). Each one looks for the function it wraps and says so when a new Lepton no longer has it.
#
#   Q1_LEPTON_NET=none|pasta|host   none (default): no network. host: the headset's, which SteamVR's abstract sockets need
#   Q1_LEPTON_GPU=software|blob     software (default): Android draws in software, Vulkan included. blob: Meta's Vulkan driver
#                                   for the app, read-only; Android's own display stays in software, so that no graphics
#                                   memory of the app's goes through Android's allocator (a VR app shows nothing there)
#   Q1_LEPTON_LAYER=FILE|none       our Vulkan layer built for Android (src/vklayer-steamvr/build_android.sh: SteamVR's shared semaphores), for
#                                   the app; without it, with blob, libVkLayer_quest1_android.so beside these scripts when it is there
Q1_NET=${Q1_LEPTON_NET:-none}
Q1_GPU=${Q1_LEPTON_GPU:-software}

# The layer to use, into Q1_LAYER (empty: none). Android's loader takes only files called libVkLayer*.so; and once a layer is in the
# settings, an app without its file gets VK_ERROR_LAYER_NOT_PRESENT (-6) for every instance: better stop here
q1_find_layer() {
	Q1_LAYER=${Q1_LEPTON_LAYER:-}
	if [[ -z "$Q1_LAYER" && "$Q1_GPU" == blob && -e "${Q1_LEPTON_HERE:-/nowhere}/libVkLayer_quest1_android.so" ]]; then
		Q1_LAYER=$Q1_LEPTON_HERE/libVkLayer_quest1_android.so
	fi
	[[ "$Q1_LAYER" != none ]] || Q1_LAYER=
	[[ -n "$Q1_LAYER" ]] || return 0
	if [[ ! -r "$Q1_LAYER" || "$Q1_LAYER" != /* || "${Q1_LAYER##*/}" != libVkLayer*.so ]]; then
		echo "lepton-q1: Q1_LEPTON_LAYER wants the full path of a readable file called libVkLayer*.so, not $Q1_LAYER" >&2
		return 1
	fi
}

# The arguments of `podman run` for this headset, into Q1_ARGS (tests/test_lepton_prep.py)
q1_run_args() {
	# no cgroup of its own: the container stays in the unit that started it, under its memory limit (guard.py); and with
	# one, crun refuses every `podman exec` here: it asks cgroup.freeze (Linux 5.2) whether the container is paused, and
	# Lepton learns through exec that Android has started, and installs the app with it
	Q1_ARGS=(--cgroups=disabled)
	while (($#)); do
		case "$1 ${2:-}" in
		# crun refuses a nice limit above the session's own (armada-os found it, e555e5b3)
		"--ulimit nice="*) shift 2; continue ;;
		# the kernel's debug files: Android needs none, and reading some of them hangs this SoC (AGENTS.md, section 2);
		# the GPU as a DRM node: ours is KGSL (setup_podman_mounts)
		"--mount type=bind,source=/sys/kernel/debug,"* | "--mount type=bind,source=/sys/kernel/tracing,"* | \
			"--mount type=bind,source=/dev/dri/renderD128,destination=/dev/kgsl-3d0,"*) shift 2; continue ;;
		# Linux 4.4 wants to be told that a user namespace's terminals are its own
		"--mount type=devpts,"*) Q1_ARGS+=(--mount "$2,newinstance"); shift 2; continue ;;
		# no cgroup namespaces before Linux 4.6: the container starts without, but no `podman exec` can enter it
		"--cgroupns=private "*) Q1_ARGS+=(--cgroupns=host) ;;
		"--network="*)
			case "$Q1_NET" in
			# no port of the headset opened: adb in there asks nobody for a password
			pasta) Q1_ARGS+=("$(sed -E 's/,(-[tuTU]|--(tcp|udp)-ports),[^,]+//g' <<<"$1"),-t,none,-u,none") ;;
			*) Q1_ARGS+=("--network=$Q1_NET") ;;
			esac ;;
		*) Q1_ARGS+=("$1") ;;
		esac
		shift
	done
}

# Meta's driver opened by our small library (src/vklayer-steamvr/quest1_android_hal.c), which gives it the graphics memory module it
# expects: with Lepton's, everything that asked for Vulkan died, Android's own gpuservice too (2026-12-24). So, not without it.
q1_find_hal() {
	Q1_HAL=${Q1_LEPTON_HERE:-/nowhere}/libquest1_vkhal.so
	[[ "$Q1_GPU" == blob ]] || return 0
	[[ -r "$Q1_HAL" ]] || { echo "lepton-q1: Q1_LEPTON_GPU=blob needs $Q1_HAL (src/vklayer-steamvr/build_android.sh)" >&2; return 1; }
}

[[ -n "${Q1_LEPTON_TEST:-}" ]] && return 0
export LEPTON_FORCE_SOFTWARE=true
source "$(dirname -- "${BASH_SOURCE[0]}")/liblepton.valve.sh"

podman() {
	if [[ "${1:-}" != run ]]; then
		command podman "$@"
		return
	fi
	shift
	q1_run_args "$@"
	q1_drop_missing
	local ret=0
	command podman run "${Q1_ARGS[@]}" || ret=$?
	# When podman or crun refuses to start it, Valve's script asks for ever, ten times a second, whether it runs (seen in
	# the test machine: 14 processes and 100 MB, until the time limit)
	case "$(command podman container inspect -f '{{.State.Status}}' "lepton-${LEPTON_CONTEXT}" 2>/dev/null)" in
	running | exited | stopped) ;;
	*)
		echo "lepton-q1: podman did not start the container ($ret)" >&2
		kill -TERM $$ ;;
	esac
	return $ret
}

# A folder or socket that is not here (the Frame's sound server, a log folder) is left out: podman would refuse the whole
q1_drop_missing() {
	local out=() i from
	for ((i = 0; i < ${#Q1_ARGS[@]}; i++)); do
		if [[ "${Q1_ARGS[i]}" == --mount && "${Q1_ARGS[i + 1]}" == type=bind,source=* ]]; then
			from=${Q1_ARGS[i + 1]#type=bind,source=}
			if [[ ! -e "${from%%,*}" ]]; then
				echo "lepton-q1: not here, left out: ${from%%,*}" >&2
				i=$((i + 1))
				continue
			fi
		fi
		out+=("${Q1_ARGS[i]}")
	done
	Q1_ARGS=("${out[@]}")
}

q1_wrap() { # function: Valve's becomes valve_function
	if ! declare -F "$1" >/dev/null; then
		echo "lepton-q1: this Lepton has no $1: not adapted" >&2
		return 1
	fi
	eval "valve_$(declare -f "$1")"
}

if q1_wrap setup_podman_mounts; then
	setup_podman_mounts() {
		valve_setup_podman_mounts "$@"
		local n
		# No binderfs on Linux 4.4: three devices of the container's own (kernel/lepton.config), where its init looks
		for n in binder hwbinder vndbinder; do
			podman_mount_entry "/dev/anbox-$n" "/dev/binderfs/$n" rw
		done
		# Android 11 opens /dev/ashmem<boot id>; its memfd wants a seal of Linux 5.1
		podman_mount_entry /dev/ashmem /dev/ashmem rw
		podman_mount_entry /dev/ashmem "/dev/ashmem$(cat /proc/sys/kernel/random/boot_id)" rw
		# Android's init reads this: "charger", after a start by the USB cable, stops it; and the headset's serial number
		# is in there
		echo "androidboot.mode=normal" >"$(prefix)/cmdline"
		podman_mount_entry "$(prefix)/cmdline" /proc/cmdline ro
		if [[ "$Q1_GPU" == blob ]]; then
			podman_mount_entry /dev/kgsl-3d0 /dev/kgsl-3d0 rw
			podman_mount_entry /dev/ion /dev/ion rw
			q1_blob_mounts
		fi
	}
fi

# Our library at the name Lepton's property asks for (ro.hardware.vulkan=adreno), Meta's driver beside it under its own, where ours looks
# for it, bound read-only from the headset's /vendor; and the libraries it opens. The last one is its shader compiler, opened with the
# first shader only: a list made from what vrcompositor had open missed it (its shaders come from a cache), and hello_xr died in its
# first pipeline (2026-12-24). A library that the image has itself is never replaced.
Q1_BLOBS=(libgsl.so libadreno_utils.so libllvm-glnext.so libllvm-qgl.so)
q1_blob_mounts() {
	local v=/vendor/lib64 root=${LEPTON_DIR}/../images/rootfs f
	q1_find_hal || exit 1
	podman_mount_entry "$Q1_HAL" /vendor/lib64/hw/vulkan.adreno.so ro
	podman_mount_entry "$v/hw/vulkan.msm8998.so" /vendor/lib64/hw/vulkan.msm8998.so ro
	# the driver's own switches, as SteamVR has them here (device/qgl_config.txt: the extensions it hides otherwise)
	podman_mount_entry_optional /data/vendor/gpu/qgl_config.txt /data/vendor/gpu/qgl_config.txt ro
	for f in "${Q1_BLOBS[@]}"; do
		if [[ ! -e "$root/vendor/lib64/$f" && ! -e "$root/system/lib64/$f" ]]; then
			podman_mount_entry "$v/$f" "/vendor/lib64/$f" ro
		fi
	done
}

if q1_wrap setup_props; then
	setup_props() {
		valve_setup_props "$@"
		[[ "$Q1_GPU" != blob ]] || sed -i 's/^ro.hardware.vulkan=.*/ro.hardware.vulkan=adreno/' "$(props_file)"
		printf '%s\n' service.adb.tcp.port=-1 persist.adb.tcp.port=-1 >>"$(props_file)"
	}
fi

# The Frame's own layers (Fossilize, for its driver's shader cache) are not here, and Lepton stops without them
if q1_wrap enable_vulkan_layers; then
	enable_vulkan_layers() {
		q1_find_layer || exit 1
		if [[ -n "$Q1_LAYER" ]]; then
			# From here on Valve's code does it: the file bound into the app's own library folder, where Android looks, and
			# gpu_debug_app, gpu_debug_layers and enable_gpu_debug_layers written before the app starts.
			# Ours alone, or the last: it takes the loader's links out of what it hands on (quest1_compat_physdev.c)
			ENABLED_VULKAN_LAYER_PATHS+=("$Q1_LAYER")
			ENABLED_VULKAN_LAYER_IDS+=(VK_LAYER_QUEST1_steamvr_compat)
			echo "lepton-q1: Vulkan layer $Q1_LAYER"
		fi
	}
fi
