#!/bin/bash
# lepton-check.sh: what this headset has and lacks for Lepton (issue #94, docs/lepton-prep.md). Read only, a few seconds, no
# container started; as root. With "blobs": also writes the list of Meta's libraries that its Vulkan driver loads
# (~steamos/.local/share/lepton-q1/blobs.txt, for Q1_LEPTON_GPU=blob).
H=/home/steamos; L=${LEPTON_Q1_SOURCE:-$H/.local/share/Steam/steamapps/common/Lepton}
u() { runuser -u steamos -- env HOME=$H XDG_RUNTIME_DIR=/run/user/1000 "$@"; }
ok() { printf '  ok       %s\n' "$*"; }
no() { printf '  MISSING  %s\n' "$*"; }
is() { local what=$1; shift; if "$@" >/dev/null 2>&1; then ok "$what"; else no "$what"; fi; }

if [ "${1:-}" = blobs ]; then
	O=$H/.local/share/lepton-q1/blobs.txt; u mkdir -p "${O%/*}"
	# what a program that draws holds of /vendor (/system/vendor on an installed SteamOS) right now: vrcompositor when it runs, else a vulkaninfo of ours
	P=$(pgrep -x vrcompositor | head -1)
	[ -n "$P" ] || { echo "start SteamVR first: the list is read in vrcompositor's maps"; exit 1; }
	awk '$6 ~ "^(/system)?/vendor/lib64/" && $6 !~ "/hw/" {sub("^(/system)?/vendor/lib64/", "", $6); print $6}' "/proc/$P/maps" | sort -u > "$O"
	echo "$(wc -l < "$O") libraries in $O"; exit
fi

echo "kernel $(uname -r)"
for n in binder hwbinder vndbinder; do is "/dev/anbox-$n (kernel/lepton.config)" test -c /dev/anbox-$n; is "  open to steamos" u test -w /dev/anbox-$n; done
is "/dev/ashmem open to steamos" u test -w /dev/ashmem
is "/dev/fuse open to steamos" u test -w /dev/fuse
is "/dev/net/tun open to steamos" u test -w /dev/net/tun
is "/dev/kgsl-3d0 and /dev/ion open to steamos" u test -w /dev/kgsl-3d0 -a -w /dev/ion
if grep -qw sdcardfs /proc/filesystems; then no "a kernel without sdcardfs: Android's storage service ends"; else ok "no sdcardfs"; fi
# in a user namespace: FUSE refuses at its option check (EINVAL) when it may be mounted there, and at once (EPERM) if not
r=$(u unshare -Urm python3 -c '
import ctypes, os
c = ctypes.CDLL(None, use_errno=True)
c.mount(b"x", b"/tmp", b"fuse", 0, b"fd=999,rootmode=40000,user_id=0,group_id=0")
print(os.strerror(ctypes.get_errno()))' 2>&1 | tail -1)
if [ "$r" = "Invalid argument" ]; then ok "FUSE in a user namespace (kernel/fuse-userns.patch)"; else no "FUSE in a user namespace ($r)"; fi
is "a tunnel in a user namespace (no paranoid network)" u unshare -Urn python3 -c '
import fcntl, os, struct
f = os.open("/dev/net/tun", os.O_RDWR)
fcntl.ioctl(f, 0x400454ca, struct.pack("16sH22x", b"t0", 0x1001))'
is "cgroup2 with memory" grep -qw memory /sys/fs/cgroup/cgroup.controllers
echo "programs"
for p in podman crun conmon pasta catatonit fuse-overlayfs weston jq setfacl setfattr setpgid stdbuf tput; do is "$p" command -v "$p"; done
is "fuse-overlayfs 1.x (2.x needs openat2)" sh -c 'fuse-overlayfs --version | grep -q "version 1\."'
is "sub-ids of steamos" grep -q '^steamos:' /etc/subuid
is "newuidmap gives them (its file capability is there)" u unshare -U --map-root-user --map-auto true
is "/usr/share/guestos/android (an empty folder will do)" test -d /usr/share/guestos/android
echo "Lepton"
is "installed by Steam in $L" test -x "$L/lepton"
[ -x "$L/lepton" ] && echo "  $(cat "$L/version.txt" 2>/dev/null), image $(cat "$L/images/version.txt" 2>/dev/null), $(sed -n 's/^ro.build.version.sdk=//p' "$L/images/rootfs/system/build.prop" 2>/dev/null) = its Android API, $(du -sh "$L" | cut -f1)"
is "Open Brush's Android build" sh -c "ls '$H/.local/share/Steam/steamapps/common/Open Brush/'*.apk"
is "SteamVR's client for Android" test -e /opt/steamvr/bin/androidarm64/vrclient.so
is "our Vulkan layer for Android, beside this script (src/vklayer-steamvr/build_android.sh)" u test -r "$(dirname "$(readlink -f "$0")")/libVkLayer_quest1_android.so"
echo "memory: $(awk '/^MemAvail/{print int($2/1024)}' /proc/meminfo) MB available, $(awk '/^SwapFree/{print int($2/1024)}' /proc/meminfo) MB of swap free"
