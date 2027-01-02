#!/bin/bash
# Build the native boot image (kernel + initramfs) from public sources only:
#   - Meta's GPL Quest kernel (facebookincubator/oculus-linux-kernel), brought from Linux 4.4.205 to 4.4.302 by kernel.org's
#     incremental patches (kernel/stable-4.4.302.sha256) + kernel/stable-4.4.302-resolution.patch, then kernel/quest1-kernel.patch
#     + kernel/loop-no-discard-on-ext4.patch + kernel/loop-worker-noio.patch + kernel/cgroup-events-frozen.patch
#     + kernel/bt-wcn3990.patch + kernel/bt-rx-reserve.patch + kernel/kgsl-lazy.patch + kernel/lse_emul.c + kernel/lse-fast-undef.patch
#     + kernel/devpts-ptmx-owner.patch + kernel/cpuinfo-blank-line.patch + kernel/fan-curve.patch + kernel/fan-standby.patch + kernel/fan-full.patch
#     + kernel/fan-panels.patch + kernel/ion-pool-cap.patch + kernel/kgsl-pools.patch + kernel/rt-reserve.patch + kernel/reclaim-latency.patch
#     + kernel/ext4-evict-nowait.patch + kernel/mdss-pipe-owner.patch + kernel/codec-resume-sync.patch
#     + kernel/kgsl-map-retry.patch + kernel/kgsl-starve.patch + kernel/vidc-output-buffers.patch + kernel/zstd-page-params.patch
#     + kernel/swappiness-cgroup2.patch + kernel/camera-csiphy-release.patch
#     + kernel/ncm-os-desc.patch
#     + kernel/ncm-mac-case.patch + kernel/pidfd-exit-race.patch + kernel/bt-encrypt-collision.patch
#     + kernel/panel-90hz.patch + kernel/panel-104hz.patch + kernel/panel-60hz.patch + kernel/wifi-wpa3-version.patch
#     + kernel/wifi-wpa3-reconnect.patch + kernel/boot-bench-short.patch
#     + kernel/sec-*.patch (security, docs/kernel-security.md) + kernel/ether-unplug.patch + kernel/kernfs-notify-atomic.patch
#     + kernel/rpm-no-memory.patch + kernel/ext4-readdir-order.patch + kernel/kgsl-addr-sleep.patch
#     + kernel/cma-for-everyone.patch, config = recon/kernel.config + kernel/steamos.config;
#   - Android's gcc 4.9 prebuilt toolchains (the ones Meta's tree builds with);
#   - Debian's static busybox, initrd/ from this repo.
# Nothing comes from a device dump: no Meta blob ends up in the image. Same result as
# tools/mknative.sh holo, without the stock boot image (the header values are written here) and
# with the kernel's built-in trusted keys left empty (that build used Meta's verity cert).
# Runs on any x86_64 Debian/Ubuntu with
#   bc bison flex libssl-dev device-tree-compiler cpio gcc-aarch64-linux-gnu libc6-dev-arm64-cross curl git python3 unzip xz-utils
# usage: build-boot.sh kernel <workdir> <kernel-out dir>      (Image.gz-dtb + gen_init_cpio)
#        build-boot.sh image <workdir> <kernel-out dir> <output.img>
#        (CHARGER_TEST_OUT=<file> in the environment also writes the test image with androidboot.mode=charger forced)
#        (Q1_LEPTON=1 with "kernel" or "vm": a TEST kernel with what Android containers need, docs/lepton-prep.md)
#        (Q1_FEX=1 with "kernel" or "vm": with what FEX's Linux side needs, ID register reads, MAP_FIXED_NOREPLACE and openat2, docs/games-scouting.md;
#        Q1_FEX= without it. What a release has: the line "FEX=" below)
#        build-boot.sh installer <workdir> <kernel-out dir> <output.img>   (the installer's micro Linux:
#            Alpine aarch64 + installer/agent.py, see installer/README.md; needs no arm64 machine)
#        build-boot.sh vm <workdir> <kernel-out dir>          (Image.vm: the same kernel for QEMU's virt machine, tools/vm)
set -eo pipefail
P=$(cd "$(dirname "$0")/.." && pwd)
STEP=$1; W=$(mkdir -p "$2" && cd "$2" && pwd); KO=$(mkdir -p "$3" && cd "$3" && pwd)

# downloads retry: on 2026-12-20 googlesource answered 503 once to the toolchain archive and failed a CI build.
# Each one goes to a file first, so a retry never appends to a half-read stream
fetch() { curl -fsSL --retry 6 --retry-delay 20 --retry-all-errors -o "$2" "$1"; }

KREPO=https://github.com/facebookincubator/oculus-linux-kernel.git
KCOMMIT=6929f734ce0e602018790ff3a52dc7bad646af60 # oculus-quest-kernel-master
STABLE=https://cdn.kernel.org/pub/linux/kernel/v4.x/incr
TC=https://android.googlesource.com/platform/prebuilts/gcc/linux-x86
TCREF=refs/heads/android10-release
MAGISK=https://github.com/topjohnwu/Magisk/releases/download/v28.1/Magisk-v28.1.apk
MAGISK_SHA256=8bfd3346b3da5814f82eff6f1b1b5fedd0ad585f39a25709b23eb54aac45691d
ALPINE=https://dl-cdn.alpinelinux.org/alpine/v3.24
ALPINE_ROOTFS=alpine-minirootfs-3.24.3-aarch64.tar.gz
ALPINE_SHA256=4d3f80afaebd447c5591a63a73bde380a149fe8b2d85488cafabb2ff97551f50
# the micro Linux's tools: update.py needs python3, GNU tar (xattrs), zstd (also its libzstd, for installer/btrfsread.py:
# the Frame image's btrfs), e2fsprogs, blkid; udhcpd/telnetd from busybox-extras
ALPINE_PKGS="python3 tar zstd e2fsprogs blkid busybox-extras"
DEBIAN=https://deb.debian.org/debian
# Meta's command line, plus rng_core.default_quality=700 (as tools/mknative.sh) and kpti=0. kpti=0: Meta's 4.4
# turns page table isolation on for every CPU when KASLR is built in ("KASLR robustness"), though the Kryo 280's
# cores (Cortex-A73/A53 based) are not affected by Meltdown, as the Steam Deck's CPU is not (it runs without it).
# Without it a syscall takes 185 instead of 245 ns and an LSE trap ~50 ns less (docs/performance.md, 2026-11-30).
CMDLINE="androidboot.configfs=true androidboot.hardware=monterey ehci-hcd.park=3 lpm_levels.sleep_disabled=1 msm_rtb.filter=0x237 sched_enable_hmp=1 sched_enable_power_aware=1 service_locator.enable=1 softdog.soft_panic=1 swiotlb=2048 user_debug=31 bootver=1596585601 cursysver=1596585601 minsysver=1 buildvariant=user veritykeyid=id:cc158dc3bf03e76f1e4f8e38b2841cb9f2d421e4 rng_core.default_quality=700 kpti=0"

kernel() {
	cd "$W"
	if [ ! -d kernel/.git ]; then
		git init -q kernel
		git -C kernel fetch -q --depth 1 "$KREPO" $KCOMMIT
		git -C kernel checkout -q FETCH_HEAD
	fi
	git -C kernel reset -q --hard $KCOMMIT && git -C kernel clean -qfdx
	# Linux 4.4.302: the stable releases after Meta's 4.4.205, as kernel.org's incremental patches checked against
	# kernel/stable-4.4.302.sha256. Their hunks that do not fit Meta's tree are dropped, and
	# kernel/stable-4.4.302-resolution.patch brings those files to the merge of both (issue #179, docs/kernel-security.md)
	mkdir -p stable
	while read -r sum f; do
		echo "$sum  stable/$f" | sha256sum -c --status 2>/dev/null || fetch "$STABLE/$f" "stable/$f"
		echo "$sum  stable/$f" | sha256sum -c --status || { echo "stable/$f: not the published file"; exit 1; }
		xz -dc "stable/$f" > stable/inc.patch
		git -C kernel apply --reject --whitespace=nowarn "$W/stable/inc.patch" >/dev/null 2>&1 || true
		find kernel -name '*.rej' -delete
	done < <(tr -d '\r' < "$P/kernel/stable-4.4.302.sha256")
	git -C kernel apply "$P/kernel/stable-4.4.302-resolution.patch"
	git -C kernel apply "$P/kernel/quest1-kernel.patch"
	# holo.img sits on ext4, where Meta disabled punch hole: no failing discards on loop0
	git -C kernel apply "$P/kernel/loop-no-discard-on-ext4.patch"
	# the loop worker reclaims without I/O: under memory pressure it waited on holo.img's own journal (freezes)
	git -C kernel apply "$P/kernel/loop-worker-noio.patch"
	# systemd needs a "frozen" key in cgroup.events to notice that a cgroup became empty
	git -C kernel apply "$P/kernel/cgroup-events-frozen.patch"
	# Bluetooth: the WCN3990 on hci_uart's QCA protocol (firmware download, 3 Mbit/s, the address in the NVM)
	git -C kernel apply "$P/kernel/bt-wcn3990.patch"
	# Bluetooth: a reserve of receive buffers, so a moment without free memory costs no frame and no link (issue #150)
	git -C kernel apply "$P/kernel/bt-rx-reserve.patch"
	# KGSL: allocations backed on first CPU touch, for vrclient's 256 MB upload rings (IOCTL_KGSL_LAZY_NEXT)
	git -C kernel apply "$P/kernel/kgsl-lazy.patch"
	cp "$P/kernel/lse_emul.c" kernel/arch/arm64/kernel/lse_emul.c
	# the LSE emulation's traps skip undef_lock and the hook list (lse_emul_fast)
	git -C kernel apply "$P/kernel/lse-fast-undef.patch"
	# devpts mounts in user namespaces that map no root (bubblewrap inside a flatpak sandbox: Chromium)
	git -C kernel apply "$P/kernel/devpts-ptmx-owner.patch"
	# /proc/cpuinfo ends with an empty line (KDE's ksystemstats spun forever without it)
	git -C kernel apply "$P/kernel/cpuinfo-blank-line.patch"
	# the fan follows the temperature (Meta's driver: slow up to 85 C, then full)
	git -C kernel apply "$P/kernel/fan-curve.patch"
	# the fan stays off while the headset sleeps and the SoC is cool (/sys/class/hwmon/hwmon*/standby)
	git -C kernel apply "$P/kernel/fan-standby.patch"
	# a hot headset that powers off holds the fan at full speed (/sys/class/hwmon/hwmon*/full)
	git -C kernel apply "$P/kernel/fan-full.patch"
	# the panels' power no longer stops the fan for a second (the poll above decides its speed, panels on or off)
	git -C kernel apply "$P/kernel/fan-panels.patch"
	# ION: the system heap keeps at most 16 MiB of freed pages per pool (it kept every freed page, 200-600 MB after
	# stream sessions and SteamVR restarts, until the shrinker ran under pressure and the system swapped meanwhile)
	git -C kernel apply "$P/kernel/ion-pool-cap.patch"
	# KGSL: the GPU driver's page pools set 16 MB aside at boot instead of 64, and keep at most 32 MB of freed pages
	git -C kernel apply "$P/kernel/kgsl-pools.patch"
	# realtime threads (the displays', SteamVR's, the tracking's) may use more of the memory kept free before they
	# have to reclaim some themselves
	git -C kernel apply "$P/kernel/rt-reserve.patch"
	# a thread that has to free memory stops once it has enough instead of walking every cgroup, and one that others of
	# its process wait for (mmap_sem) takes from the reserve: SteamVR's render thread and the tracking's stood still for it
	git -C kernel apply "$P/kernel/reclaim-latency.patch"
	# ext4: no wait for the journal when memory is freed from an inode without pages (Linux 4.13, 3abb1a0fc287)
	git -C kernel apply "$P/kernel/ext4-evict-nowait.patch"
	# MDSS: a commit that skips validation (layers as validated before) takes its pipes over from the client that
	# validated them, so that client's close no longer leaves a frame with no layers (black)
	git -C kernel apply "$P/kernel/mdss-pipe-owner.patch"
	# the audio codec's register cache is written back after a suspend to RAM reset the chip (speakers quiet after)
	git -C kernel apply "$P/kernel/codec-resume-sync.patch"
	# raid6 and xor speed tests at boot (for btrfs): shorter, 3 s less before the boot logo
	git -C kernel apply "$P/kernel/boot-bench-short.patch"
	git -C kernel apply "$P/kernel/smb2-defer-legacy.patch"
	# the GPU's page tables come from the atomic reserve: when a burst of allocations has emptied it, reclaim and map
	# again instead of refusing the memory (vrcompositor died of it, 2026-12-22)
	git -C kernel apply "$P/kernel/kgsl-map-retry.patch"
	# the GPU rings below vrcompositor's get 6 ms after 50 without: a program that ended without its turn reset the GPU (docs/performance.md, 2026-12-24)
	git -C kernel apply "$P/kernel/kgsl-starve.patch"
	# the video decoder's driver freed a buffer that was still in its list when a later one could not be had: a stream that started
	# while memory was short took the whole headset down, minutes later or at once
	git -C kernel apply "$P/kernel/vidc-output-buffers.patch"
	# zram compresses pages of 4 KB: zstd's tables for that size (32 KB instead of 768), less than half the time a page
	git -C kernel apply "$P/kernel/zstd-page-params.patch"
	# vm.swappiness counts for every cgroup (they had kept 60, from before systemd sets it), and may go up to 200
	git -C kernel apply "$P/kernel/swappiness-cgroup2.patch"
	# the third camera PHY, shared by two cameras, is powered down when the camera process goes with its cameras on (it
	# stayed on until the next reboot, and kept the SoC out of its lowest mode in every sleep)
	git -C kernel apply "$P/kernel/camera-csiphy-release.patch"
	# the USB network says "WINNCM" in its Microsoft descriptors: what Windows 10's own driver looks for (issue #165)
	git -C kernel apply "$P/kernel/ncm-os-desc.patch"
	# ... and the PC's address there in capitals: that driver reads zeros otherwise, and gets no answer by DHCP
	git -C kernel apply "$P/kernel/ncm-mac-case.patch"
	# the end of a program is never missed by who waits on its pidfd (systemd): one start in two took 90 s more
	git -C kernel apply "$P/kernel/pidfd-exit-race.patch"
	# a Bluetooth device that asks for encryption at the same moment as we do is not dropped (issue #60)
	git -C kernel apply "$P/kernel/bt-encrypt-collision.patch"
	# Samsung's panels can be asked for 90 Hz, with the display engine's clock voted for it; they start at 72 (issue #57)
	git -C kernel apply "$P/kernel/panel-90hz.patch"
	# ... and for 104, on a faster DSI clock that they take as they are powered up (issue #139)
	git -C kernel apply "$P/kernel/panel-104hz.patch"
	# AUO's panels can be asked for 60 Hz, as Samsung's in Meta's own device tree
	git -C kernel apply "$P/kernel/panel-60hz.patch"
	# WPA3 Wi-Fi: wpa_supplicant asks for it as "WPA version 3", which Meta's cfg80211 refused (issue #178)
	git -C kernel apply "$P/kernel/wifi-wpa3-version.patch"
	# ... and an access point that forgot the saved key gets the password exchange again
	git -C kernel apply "$P/kernel/wifi-wpa3-reconnect.patch"
	# security fixes that Meta's 4.4 lacks and that something can reach here: from the air, the network, or any program (issue #179,
	# docs/kernel-security.md). One file per area; the header says what, from where, and which CVE
	# then CIP's fixes after 4.4.302, one file per area, as published (each may touch files of the ones before it)
	for s in bluetooth-frames wifi-scan wifi-driver net-input futex-requeue cpu-timers netfilter packet tc unix mm ptrace kgsl bpf-unprivileged \
		cip-mm cip-fs cip-ext4 cip-btrfs cip-kernel cip-security cip-net cip-netfilter cip-xfrm cip-bluetooth cip-wifi cip-usb cip-input \
		cip-sound cip-drivers cip-arch cip-other; do
		git -C kernel apply "$P/kernel/sec-$s.patch"
	done
	# the cable pulled while the USB network sends: one of those fixes, on Meta's driver, took the whole headset down (issue #269)
	git -C kernel apply "$P/kernel/ether-unplug.patch"
	# a control group's notification slept with interrupts off when memory was short: the headset froze, then started again
	git -C kernel apply "$P/kernel/kernfs-notify-atomic.patch"
	# a message to the power controller that found no memory counted as sent: its sender, and the storage behind it, waited for ever (issue #280)
	git -C kernel apply "$P/kernel/rpm-no-memory.patch"
	# a folder of thousands of files is read five times faster: the order of each of its blocks is kept until that block changes (issue #302)
	git -C kernel apply "$P/kernel/ext4-readdir-order.patch"
	# the GPU: the note of a buffer's address came from the atomic reserve too, and a small buffer was refused (issue #292)
	git -C kernel apply "$P/kernel/kgsl-addr-sleep.patch"
	# 224 MB that only new anonymous pages could use, 156 of them kept for protected video (issue #211)
	git -C kernel apply "$P/kernel/cma-for-everyone.patch"
	# 32-bit ARM code inside a 64-bit process, for the Quest's oldest games (docs/quest-games.md, "32-bit games")
	cp "$P/kernel/a32_run.c" kernel/arch/arm64/kernel/a32_run.c
	cp "$P/kernel/a32_run.h" kernel/arch/arm64/include/asm/a32_run.h
	git -C kernel apply "$P/kernel/a32-run.patch"
	# TEST kernel for Android containers (issue #94): FUSE in user namespaces, and kernel/lepton.config
	LEPTON=/dev/null
	if [ -n "${Q1_LEPTON:-}" ]; then
		git -C kernel apply "$P/kernel/fuse-userns.patch"
		LEPTON=$P/kernel/lepton.config
	fi
	# Linux games for PCs (issue #69): programs may read the CPU's ID registers, MAP_FIXED_NOREPLACE, openat2 (docs/games-scouting.md,
	# "2026-12-30"). "${Q1_FEX-1}" puts them in every kernel, a release's too; "${Q1_FEX-}" only in one built with Q1_FEX=1.
	FEX=${Q1_FEX-1}
	if [ -n "$FEX" ]; then
		cp "$P/kernel/cpuid_emul.c" kernel/arch/arm64/kernel/cpuid_emul.c
		git -C kernel apply "$P/kernel/cpuid-emul.patch"
		git -C kernel apply "$P/kernel/mmap-fixed-noreplace.patch"
		git -C kernel apply "$P/kernel/openat2.patch"
	fi
	# Kconfig sources Meta's unpublished internal/ drivers: empty stand-ins (ignored by git)
	mkdir -p kernel/drivers/staging/oculus/internal
	touch kernel/drivers/staging/oculus/internal/Kconfig kernel/drivers/staging/oculus/internal/Makefile

	for t in aarch64/aarch64-linux-android-4.9 arm/arm-linux-androideabi-4.9; do
		d=tc/$(basename $t); g=$d/bin/$(basename ${t%-4.9})-gcc
		[ -x $g-4.9.x ] || { mkdir -p $d && fetch "$TC/$t/+archive/$TCREF.tar.gz" tc.tgz && tar -xzmf tc.tgz -C $d && rm tc.tgz; }
		# <triple>-gcc is a python2 deprecation wrapper there: call the compiler directly
		ln -sfn $(basename $g)-4.9.x $g
	done
	export ARCH=arm64 CROSS_COMPILE=$W/tc/aarch64-linux-android-4.9/bin/aarch64-linux-android-
	export CROSS_COMPILE_ARM32=$W/tc/arm-linux-androideabi-4.9/bin/arm-linux-androideabi-
	# HOSTCFLAGS is empty unless the caller sets it, so a release build stays as it was.
	# Fedora 45's OpenSSL dropped the ENGINE symbols extract-cert still calls. Trusted keys are
	# empty here, so that path is unused. The kernel Makefile assigns HOSTCFLAGS itself: pass it
	# on the make command line.
	#   HOSTCFLAGS="-Wall -Wmissing-prototypes -Wstrict-prototypes -O2 -fomit-frame-pointer -std=gnu89 -fcommon -DOPENSSL_ENGINE_STUBS"
	# the kernel's version string ("Linux version ... (user@host)", /proc/version, uname) would otherwise carry the
	# build machine's user and host name into the published image (2026-11-29: a local build showed the PC's name)
	export KBUILD_BUILD_USER=quest1 KBUILD_BUILD_HOST=quest1-steamos
	# set, even to nothing: no "+" after the name (kernel/steamos.config, CONFIG_LOCALVERSION) for a tree with patches
	export LOCALVERSION=

	if [ "$1" = vm ]; then
		# the made-up USB port has no DMA: arm64 maps nothing for it, and its device was never seen (tools/vm/unplug.c needs it)
		sed -i 's/^\ths_hcd->has_tt = 1;$/&\n\ths_hcd->self.uses_dma = 0;/' kernel/drivers/usb/gadget/udc/dummy_hcd.c
		rm -rf out-vm && mkdir out-vm
		make -C kernel O=$W/out-vm ${HOSTCFLAGS:+HOSTCFLAGS="$HOSTCFLAGS"} defconfig >/dev/null
		cat "$P/kernel/steamos.config" "$P/kernel/vm.config" "$LEPTON" | tr -d '\r' >> out-vm/.config
		make -C kernel O=$W/out-vm ${HOSTCFLAGS:+HOSTCFLAGS="$HOSTCFLAGS"} olddefconfig >/dev/null
		make -C kernel O=$W/out-vm ${HOSTCFLAGS:+HOSTCFLAGS="$HOSTCFLAGS -w"} -j"$(nproc)" Image > kernel-vm.log 2>&1 ||
			{ grep -E 'error|Error' kernel-vm.log | head -20; exit 1; }
		cp out-vm/arch/arm64/boot/Image "$KO/Image.vm"
		return
	fi
	rm -rf out && mkdir out
	{ tr -d '\r' < "$P/recon/kernel.config"; tr -d '\r' < "$P/kernel/steamos.config"
	  tr -d '\r' < "$LEPTON"
	  echo 'CONFIG_SYSTEM_TRUSTED_KEYS=""'; } > out/.config
	# DTC: the tree's scripts/dtc/dtc needs the host headers; a distro dtc is enough. Override with DTC=
	if [ -z "${DTC:-}" ]; then
		if [ -x /usr/bin/dtc ]; then DTC=/usr/bin/dtc
		elif command -v dtc >/dev/null; then DTC=$(command -v dtc)
		else echo "dtc not found (install device-tree-compiler or set DTC=)" >&2; exit 1
		fi
	fi
	make -C kernel O=$W/out DTC="$DTC" ${HOSTCFLAGS:+HOSTCFLAGS="$HOSTCFLAGS"} olddefconfig >/dev/null
	# about 15 min on a 4-core CI runner: a progress line every 30 s, the log tail on failure
	make -C kernel O=$W/out DTC="$DTC" ${HOSTCFLAGS:+HOSTCFLAGS="$HOSTCFLAGS"} -j"$(nproc)" Image.gz-dtb > kernel.log 2>&1 & pid=$!
	while kill -0 $pid 2>/dev/null; do
		sleep 30; echo "kernel: $(grep -c '^  CC' kernel.log) files compiled"
	done
	wait $pid || { grep -E 'error|Error' kernel.log | head -20; tail -20 kernel.log; exit 1; }
	cp out/arch/arm64/boot/Image.gz-dtb out/usr/gen_init_cpio out/.config "$KO/"
}

image() {
	OUT=$1; I=$W/initramfs; rm -rf "$I"; mkdir -p "$I"; cd "$I"
	busybox_static
	aarch64-linux-gnu-gcc -static -O2 -Wall -o fbtest "$P/initrd/fbtest.c"
	aarch64-linux-gnu-gcc -static -O2 -Wall -o rb "$P/initrd/rb.c"
	aarch64-linux-gnu-gcc -static -O2 -Wall -o loopdio "$P/initrd/loopdio.c"
	aarch64-linux-gnu-gcc -static -O2 -Wall -o q1charger "$P/initrd/q1charger.c" -lm
	aarch64-linux-gnu-gcc -static -O2 -Wall -o q1bootmenu "$P/initrd/q1bootmenu.c"
	echo holo > holo-mode
	tr -d '\r' < "$P/initrd/init" > init
	tr -d '\r' < "$P/initrd/rootsel.sh" > rootsel.sh
	cat > spec <<-EOF
	dir /dev 755 0 0
	nod /dev/console 600 0 0 c 5 1
	nod /dev/kmsg 644 0 0 c 1 11
	dir /bin 755 0 0
	dir /etc 755 0 0
	dir /proc 755 0 0
	dir /sys 755 0 0
	dir /run 755 0 0
	dir /tmp 1777 0 0
	dir /data 755 0 0
	dir /newroot 755 0 0
	file /bin/busybox $I/bb/usr/bin/busybox 755 0 0
	slink /bin/sh busybox 777 0 0
	file /bin/fbtest $I/fbtest 755 0 0
	file /bin/rb $I/rb 755 0 0
	file /bin/loopdio $I/loopdio 755 0 0
	file /bin/q1charger $I/q1charger 755 0 0
	file /bin/q1bootmenu $I/q1bootmenu 755 0 0
	file /etc/holo-mode $I/holo-mode 644 0 0
	file /rootsel.sh $I/rootsel.sh 644 0 0
	file /init $I/init 755 0 0
	EOF
	"$KO/gen_init_cpio" spec | gzip -9n > ramdisk.gz
	mkboot ramdisk.gz "$OUT"
	# TEST image: the same, with the mode the bootloader appends when the headset is off and plugged in forced on
	# the command line (fastboot boot it with the headset on a PC: no real power-off needed). Normal CMDLINE untouched.
	[ -z "$CHARGER_TEST_OUT" ] || CMDLINE="$CMDLINE androidboot.mode=charger" mkboot ramdisk.gz "$(realpath -m "$CHARGER_TEST_OUT")"
	echo "built $OUT ($(stat -c %s "$OUT") bytes), busybox: $(basename "$DEB")"
}

installer() {
	OUT=$1; I=$W/installer; rm -rf "$I"; mkdir -p "$I/root"; cd "$I"
	fetch "$ALPINE/releases/aarch64/$ALPINE_ROOTFS" rootfs.tgz
	echo "$ALPINE_SHA256  rootfs.tgz" | sha256sum -c --quiet
	tar -xzf rootfs.tgz -C root
	# apk.static (x86_64) installs the aarch64 packages without running them; signatures checked with the
	# rootfs's own keys. Package scripts are skipped: Alpine's are busybox links and cache triggers
	fetch "$ALPINE/main/x86_64/APKINDEX.tar.gz" apkindex.tgz
	APKS=$(tar -xzOf apkindex.tgz APKINDEX | awk -F: '/^P:apk-tools-static$/{p=1} p&&/^V:/&&!v{v=$2} END{print v}')
	fetch "$ALPINE/main/x86_64/apk-tools-static-$APKS.apk" apk.apk
	tar -xzf apk.apk sbin/apk.static 2>/dev/null
	echo "$ALPINE/main" > root/etc/apk/repositories; echo "$ALPINE/community" >> root/etc/apk/repositories
	./sbin/apk.static --root root --arch aarch64 --keys-dir etc/apk/keys --no-scripts --update-cache \
		add $ALPINE_PKGS >/dev/null
	# smaller: no compiled caches, tests, docs, Tk, IDLE, pip
	rm -rf root/usr/share/man root/usr/share/doc root/var/cache/apk/*
	find root/usr/lib/python3* \( -name __pycache__ -o -name test -o -name tests -o -name idlelib -o -name tkinter \
		-o -name ensurepip -o -name turtledemo \) -prune -exec rm -rf {} +
	aarch64-linux-gnu-gcc -static -O2 -Wall -o root/bin/rb "$P/initrd/rb.c"
	aarch64-linux-gnu-gcc -static -O2 -Wall -s -o root/bin/fbblank "$P/initrd/fbblank.c"
	mkdir -p root/installer root/etc/quest1
	[ -z "${BASE:-}" ] || echo "base=$BASE" > root/etc/quest1/update.conf  # another place for the system's files (app/README.md)
	(cd "$P/installer" && cp agent.py blocks.py bootimg.py btrfsread.py ext4read.py frame_ota.py gpt.py parts.py payload.py q1net.py \
		sysroot.py treecopy.py update.py sources.json "$I/root/installer/")
	# the init and its debug path (USB gadget, telnetd, serial shell) run on a static busybox, as in the native
	# initramfs: nothing there depends on Alpine's musl; the console nodes the kernel opens before /dev is mounted
	busybox_static; install -m755 bb/usr/bin/busybox root/bin/busybox-static
	rm -f root/dev/console root/dev/kmsg
	mknod -m 600 root/dev/console c 5 1; mknod -m 644 root/dev/kmsg c 1 11
	tr -d '\r' < "$P/installer/micro-init" > root/init; chmod 755 root/init
	(cd root && find . | cpio -o -H newc -R 0:0 --quiet) | gzip -9n > ramdisk.gz
	mkboot ramdisk.gz "$OUT"
	echo "built $OUT ($(stat -c %s "$OUT") bytes), Alpine $ALPINE_ROOTFS + $ALPINE_PKGS"
}

busybox_static() { # Debian stable's static busybox (arm64) into ./bb/usr/bin/busybox, its package in $DEB
	fetch "$DEBIAN/dists/stable/main/binary-arm64/Packages.xz" Packages.xz && xz -df Packages.xz
	DEB=$(awk '/^Package: busybox-static$/{p=1} p&&/^Filename:/{print $2; exit}' Packages)
	fetch "$DEBIAN/$DEB" busybox.deb
	echo "$(awk '/^Package: busybox-static$/{p=1} p&&/^SHA256:/{print $2; exit}' Packages)  busybox.deb" | sha256sum -c --quiet
	mkdir bb && dpkg-deb -x busybox.deb bb
}

mkboot() { # ramdisk.gz output.img: the kernel and a ramdisk into a signed boot image
	local RD=$1 OUT=$2
	# boot image v0 with the stock header values (base 0, 4 KiB pages, Android 10 / 2024-07)
	python3 - "$KO/Image.gz-dtb" "$RD" new.img "$CMDLINE" <<-'PY'
	import gzip, hashlib, struct, sys, zlib
	src, rd, out, cmdline = sys.argv[1:5]
	d = zlib.decompressobj(31); kernel = d.decompress(open(src, 'rb').read()); dtb = d.unused_data
	# abl always passes skip_initramfs on this legacy-SAR device: neutralise it
	kernel = kernel.replace(b'skip_initramfs\0', b'want_initramfs\0')
	kernel = gzip.compress(kernel, 9, mtime=0) + dtb
	ramdisk = open(rd, 'rb').read()
	sha = hashlib.sha1()
	for blob in (kernel, ramdisk, b''):
	    sha.update(blob); sha.update(struct.pack('<I', len(blob)))
	osv = ((10 << 14) | (0 << 7) | 0) << 11 | ((2024 - 2000) << 4 | 7)
	hdr = struct.pack('<8s10I16s512s32s1024s', b'ANDROID!', len(kernel), 0x8000, len(ramdisk),
	                  0x1000000, 0, 0xf00000, 0x100, 4096, 0, osv, b'',
	                  cmdline.encode()[:511], sha.digest(), b'')
	pad = lambda b: b + b'\0' * (-len(b) % 4096)
	open(out, 'wb').write(pad(hdr) + pad(kernel) + pad(ramdisk))
	PY
	# AVB 1.0 signature with the AOSP test key, like magiskboot repack did for the tested images
	# (the unlocked bootloader does not require it)
	[ -x "$W/magiskboot" ] || {
		fetch "$MAGISK" "$W/magisk.apk"
		echo "$MAGISK_SHA256  $W/magisk.apk" | sha256sum -c --quiet
		unzip -p "$W/magisk.apk" lib/x86_64/libmagiskboot.so > "$W/magiskboot"; chmod 755 "$W/magiskboot"
	}
	"$W/magiskboot" sign new.img >/dev/null 2>&1
	"$W/magiskboot" verify new.img >/dev/null 2>&1
	mkdir -p "$(dirname "$OUT")"; cp new.img "$OUT"
}

case "$STEP" in
kernel) kernel ;;
vm) kernel vm ;;
image) image "$(realpath -m "$4")" ;;
installer) installer "$(realpath -m "$4")" ;;
*) echo "usage: $0 kernel|image|installer|vm <workdir> <kernel-out dir> [output.img]" >&2; exit 2 ;;
esac
