# Kernel fixes from the stable trees

The headset runs Meta's Linux 4.4.205 (2019) with our patches. Linux 4.4's stable releases went on to 4.4.302 (2022), and the
[CIP project](https://gitlab.com/cip-project/cip-kernel/linux-cip) still maintains a 4.4 tree (`linux-4.4.y-st`, then the
`-cipN` releases). Qualcomm publishes fixes for its GPU and Wi-Fi drivers on CodeLinaro. None of that reached Meta's tree.
Issue #179 brings the published fixes in, as their maintainers wrote them, for what this device runs: since 2026-12-25 the
whole of Linux 4.4.302 (below), then CIP's and Qualcomm's later fixes as `kernel/sec-*.patch`.

## Linux 4.4.302 (2026-12-25)

`tools/build-boot.sh` downloads kernel.org's 97 incremental patches from 4.4.205 to 4.4.302, checks each against
`kernel/stable-4.4.302.sha256` (kernel.org's own sums), applies them to Meta's tree with `git apply --reject` and drops the hunks
that do not fit; `kernel/stable-4.4.302-resolution.patch` (110 KB, 104 files) then brings those files to the three-way merge of
Meta's tree and 4.4.302. Applied the same way, on the same inputs, they give the merged tree file for file (checked:
the incrementals on 4.4.205 give 4.4.302 exactly).

A three-way merge (base 4.4.205) has 70 files in conflict, 123 hunks, out of the 3865 files that 4.4.206 to 4.4.302 change.
Where Meta (or Android or Qualcomm before it) had changed the same code, our behaviour was kept:

- zram, zsmalloc: Meta's newer zram and zsmalloc kept; stable's compaction count fix (5cc4e064df) written into Meta's zsmalloc
  (pages freed counted per call, `atomic_long_t` as stable has it); zram's stats read it with `atomic_long_read()`.
- futex, rtmutex: 4.4.302's, which `kernel/futex-pi-livelock.patch` had already taken (2026-12-22); that patch is gone, and the
  merge adds the futex exit-state series of 4.4.255 that it had left out. Meta's `__get_user()` in `get_futex_value_locked()` kept.
- binder: Meta's (Android's, newer than stable's); stable's fixes as Android common's `android-4.4-p` (at 4.4.302) has them on the
  same binder: credentials for the SELinux checks, no transaction to oneself, the context manager and handle 0.
- USB gadget: Meta's VBUS draw by speed kept (charging) and its own copy of the string length fix; stable's unlocking around
  gadget (de)activation and the self-powered flag on suspend taken; `f_fs` takes stable's `stream_open()` and irq-safe lock with
  Meta's logging.
- ext4: stable's direct I/O read past the end check added in front of Meta's ICE encryption test; Meta's `ext4_trim_fs()` with its
  flags (the minimum length is now clamped inside, as stable does); Meta's xattr release (its `ext4_handle_dirty_xattr_block()`
  sets the checksum) kept. f2fs is not built: Meta's files.
- net core: Meta's DMA zone allocation kept in front of stable's small-skb `kmalloc()`; IPv6 `route.c` is Meta's (Android's
  per-interface route tables) with stable's three fixes there that fit it; stable's VRF rework of router advertisements
  (09d96c8d1b) left out (no VRF here). af_unix is 4.4.302's (its MSG_PEEK fix and the `scm.c` split) in place of Meta's other fix
  of the same fault (`unix_gc_barrier()`). genetlink: stable's removal of `genl_bind()`.
- Bluetooth: Meta's `%pK` with stable's checks (`hci_unregister_dev()`, `l2cap_sock_teardown_cb()`).
- overlayfs: Meta's `ovl_permission()` (Android's override_creds) kept; stable's only change there is the revert of it.
- hrtimer: Meta's PINNED state bits kept, written with stable's `WRITE_ONCE()`.
- smaller ones: HID usage pages (Meta's own rework kept), UFS (stable's LUN for the device reset, no second release on Meta's error
  path), SCSI disk and memblock (Meta's older files, two of stable's sd fixes applied), meminfo (Meta's MemAvailable, which counts
  reclaimable kernel memory), rawmidi (Meta's own fix of the resize race), blktrace (stable's RCU protection with Meta's task
  argument), psci (stable's faster polling, Meta's debug level), compress offload (stable's flags, Meta's state handling).
- not built for this device (MMC, SDHCI, ath10k, DRM msm, f_uac1/2, f2fs, netpoll, SCTP, other architectures): Meta's files.
- The same fix backported twice (by Meta and by stable, in different places) shows only once: checked by looking for lines the
  merge holds more often than either side (`wake_up_pollfree()`, a configfs lock init, a UFS release).

Compiler: 4.4.302 refuses GCC older than 5.1 on arm64 (6eedcd6389, GCC bug 63293: stack accesses below the stack pointer). The
build uses Android's GCC 4.9, as Meta's does, and the check is left out of the resolution: that GCC carries the fix. Its sources
(android.googlesource.com/toolchain/gcc, `gcc-4.9`, DATESTAMP 20150123, the date in the prebuilt's `--version`) have the GCC
4.9 branch's backport in their ChangeLog ("2014-11-04 Jiong Wang, Wilco Dijkstra, PR target/63293: add barriers before stack
adjustment") and its `need_barrier_p` stack ties in `aarch64_expand_epilogue()` (checked 2026-12-25). Clang or a newer GCC
would be a project of its own.

### Platform drivers that QEMU does not have (2026-12-25)

The first image with CIP's fixes crashed on the headset 1.57 s after its start: `dwc3_remove()`, run for a deferred probe, read a
register of the USB controller with its clocks off (synchronous external abort). Compile and QEMU checks cannot see that, so every
change of the merge and of CIP to code this phone chip probes was read again for its probe, defer and remove paths:

- dwc3 (`core.c`): 1da25d34b2 writes the port mode in `dwc3_core_exit_mode()`, which `dwc3_remove()` calls; Qualcomm's dwc3-msm
  powers and clocks the core and drives VBUS itself. Taken out of the resolution: the cause of the crash.
- driver core (`dd.c`): `really_probe()` returning -EBUSY when a device has resources before its probe (4.4.2xx) would leave such a
  device without a driver where Meta's tree only warns; which of the vendor drivers would meet it is not known: Meta's warning kept.
- driver core (`core.c`): CIP's `device_lock()` in `uevent_show()` left out (above).
- cpufreq: 4.4.223 holds `policy->rwsem` again across a governor's exit (a039c41fb7); Meta's tree drops it there for Qualcomm's
  interactive governor and its schedutil, whose tunables do not have the separate sysfs callbacks that needs: Meta's kept.
- read and kept as they are: UFS (`ufshcd_hold()` in atomic context returns -EAGAIN, which Meta's `queuecommand` already turns
  into a retry; the LUN of the device reset; a probe error now returned), regulators (alias list locked, `of_node_put()`; no
  nesting with the list lock), SPMI (`remove` may be absent), SPI and I2C registration (device added after the IDR entry), pinctrl
  (map names copied, a deferred `pinctrl_free()` outside the maps lock), GPIO, clocks (notifier unregister), power supply (wakeup
  set after `device_add()`), extcon, thermal, of (`interrupts` parsing, reserved memory overlap check), the media controller
  (`media_devnode` allocated on its own; the cameras use only `media_device_register()`), V4L2 and videobuf2, ION (`kmap` count
  limit), the IOMMU core, the arch timer's event stream divider, cpuidle and devfreq registration, runtime and system sleep PM.
- not changed by the merge or by CIP at all: UFS PHY, MDSS/DSI, kgsl (but our two Qualcomm fixes) and its IOMMU, icnss, the smb2
  charger and usb-pd, PON, spi/i2c-msm, the cameras (msm_cam), venus, ADSP/glink/pil, the SyncBoss driver, fan and haptics.

### Measured on the headset (2026-12-25)

All of this page's fixes together (4.4.302 and those published after it), started from RAM, against the 4.4.205 the headset had:

| | 4.4.205 | 4.4.302 with all fixes |
| --- | --- | --- |
| `accept.py`, a stream at 104 Hz: menu, dashboard, room view, SteamVR's settings (at rest: the bench of that day did not really scroll them), the spectator | 14 of 14 scenes held, 101.7 to 103.7 frames a second | 14 of 14, 102.7 to 103.8 |
| one hour of such a stream (`soak.py`) | not run that long | 102.2 on average, no kernel complaint, memory level, 38 degrees |
| exchanges with the SyncBoss missed, 1000 a second (its driver's `stats`), 100 s after the start; then | 51; 2 in 20 s | 72 (at 108 s); 304 after 70 minutes |
| head poses of Meta's tracking | 500 of 500 in 10 s | the same |
| sleep, the cable switched off by software, woken by the clock (docs/sleep.md) | 10 of 10 (2026-12-23) | 3 of 3, the SoC in its lowest mode in each |

Installed on that headset the same day as an ordinary update (`quest1-update install --channel test`, the version of 1a63275): 40 s, the boot image
written to both slots and read back equal, SteamOS back 20 s after the restart by the headset's own bootloader, the version kept by itself.

Also there: Wi-Fi (WPA2, 866 Mbit/s link), the USB network and charging, SteamVR and Steam, `bwrap` with a user namespace, no unit failed. **Not tried yet**: a
controller over Bluetooth (they need a person to turn them on; two are paired) and WPA3 with this kernel.

### What 4.4.206 to 4.4.302 changes in paths measured here

Nothing in arm64 entry, Spectre or KPTI code (only a Cortex-A55 erratum, not this CPU).

- `random32` (09f5820cfd, 40713057d1): `prandom_u32()` becomes SipHash based, and the timer tick feeds it: a little more per
  call (network ports, some hashing) and per tick.
- small skbs (c29efd706d, 4f0fca0e17): receive buffers under 1 KB come from `kmalloc()` instead of page fragments (Wi-Fi and USB
  network receive).
- ION (5b053e4916): buffers are cleared through `vmap()` instead of `vm_map_ram()`: each clear takes the global vmap lock and a TLB
  flush (allocation and freeing of uncached buffers: video decoder, camera).
- futex exit (4.4.255 series): a per-task mutex at exit and exec.
- epoll (648bffab76, 199140bc63): `EPOLL_CTL_ADD` of epoll descriptors takes the slow path more often.
- page allocator: faster `max_order` iteration (1c65f6834e), a fix in per-CPU list freeing (0c9ce43da9).
- scheduler: race fixes only (no change to load balancing or the RT class); the futex/rtmutex PI changes were measured
  already (2026-12-22).
- USB NCM: an atomic in-flight counter (b2e19c795f); zram: none beyond the zsmalloc count.

## How it is done

- One file per area, `kernel/sec-<area>.patch`, applied by `tools/build-boot.sh` after our other patches. Two files never touch
  the same source file, so any one can be left out alone.
- Each file starts with a table: the mainline commit, the commit in CIP's `linux-4.4.y-st` (or the vendor's tree), the CVE, the
  author and title. The code is CIP's backport where there is one, mainline's otherwise. Every place where the code differs from
  the published commit beyond context lines is written in the header, with the reason.
- Checked for each file: it applies, its result was compared with the published commits applied to the same tree
  (only context differs, or the difference is the one in the header), the kernel builds, and it boots in QEMU
  (`tools/build-boot.sh vm`, `tools/vm/vm.py`). `tests/test_kernel_security.py` checks that the build applies every file and that
  each names its commits.
- Nothing that costs system call, context switch or GPU time was taken. Spectre and KPTI choices stay as they are
  (`kpti=0`, docs/performance.md, 2026-11-30).

## What is in after 4.4.302 (2026-12-25)

The commits of these files that 4.4.302 already had are out of them (each header says which).

| File | What | From |
| --- | --- | --- |
| `sec-bluetooth-frames.patch` | HCI events, L2CAP, RFCOMM and SMP: lengths and channel numbers checked, zero and duplicate keys refused | 25 commits after 4.4.302, CIP 4.4-st and mainline (incl. `skb_pull_data` as CIP backported it) |
| `sec-wifi-scan.patch` | cfg80211: hidden-network scan entries | CIP 978518c90 |
| `sec-wifi-driver.patch` | qcacld-3.0: channel switch wrapper element | Qualcomm 588900017df2 (one cast added, see its header) |
| `sec-net-input.patch` | IPv4/IPv6 options, headers, MLD/IGMP queries, fragments | CIP 4.4-st (8), mainline e2b706c69190 |
| `sec-futex-requeue.patch` | rtmutex `remove_waiter()` | mainline 3bfdc63936dd, 40a25d59e85b, as CIP's 4.19 has them |
| `sec-cpu-timers.patch` | POSIX CPU timers of an exiting task | CIP 1088981f3 |
| `sec-netfilter.patch` | ebtables compat sizes and table names | CIP 256118ee4, ca4e334bb |
| `sec-packet.patch` | af_packet recvmsg, ring setup, fanout | CIP 4.4-st (4) |
| `sec-tc.patch` | cls_fw, cls_u32, `tc_ctl_tfilter()` | CIP 4.4-st (4) |
| `sec-unix.patch` | af_unix sendpage, garbage collector | CIP 3ac35d01c, 586aecad5 |
| `sec-mm.patch` | anon_vma reuse counting, TLB flush for PFNMAP mappings | CIP 4.4-st (3) |
| `sec-ptrace.patch` | `PTRACE_SEIZE` option check, `get_dumpable()` without mm | CIP 929d46ff6, a5d6d8490 |
| `sec-kgsl.patch` | GPU driver: address range wrap, dma-buf import | Qualcomm 6ad3d939080a, c78bb9ebe279 (msm-4.4) |
| `sec-bpf-unprivileged.patch` | `CONFIG_BPF_UNPRIV_DEFAULT_OFF` | CIP 6d46b2a0c |

Then CIP's fixes after 4.4.302 that cip-kernel-sec names, in code this kernel builds, applied as CIP publishes them (no fuzz, no
change but Bluetooth's `%pK` context), one file per area, in this order (they may touch the same files, unlike the ones above):

| File | What (2026-12-25) |
| --- | --- |
| `sec-cip-mm.patch` | 8 commits |
| `sec-cip-fs.patch` | 52 (VFS, FUSE, FAT, squashfs, ecryptfs, pstore, procfs, sysfs) |
| `sec-cip-ext4.patch` | 47 (ext4, jbd2) |
| `sec-cip-btrfs.patch` | 15 |
| `sec-cip-kernel.patch` | 41 (perf, tracing, timers, signals, IPC, block, lib) |
| `sec-cip-security.patch` | 11 (SELinux, keys, crypto) |
| `sec-cip-net.patch` | 106 (IPv4, IPv6, TCP, sockets, netlink, sched, af_packet, af_unix) |
| `sec-cip-netfilter.patch` | 34 |
| `sec-cip-xfrm.patch` | 16 |
| `sec-cip-bluetooth.patch` | 47 (L2CAP and socket lifetimes, RFCOMM, HIDP, BNEP, hci_sock, MGMT) |
| `sec-cip-wifi.patch` | 11 (cfg80211, nl80211, wext) |
| `sec-cip-usb.patch` | 22 (core, hub, xHCI, gadget: NCM, u_ether, u_serial, configfs, composite, RNDIS) |
| `sec-cip-input.patch` | 18 (HID, evdev, uinput, input core) |
| `sec-cip-sound.patch` | 27 (ALSA core, USB audio, ASoC) |
| `sec-cip-drivers.patch` | 84 (driver core, tty, SCSI generic, device mapper, ACPI, PCI, I2C, regulators, PPP, bonding...) |
| `sec-cip-arch.patch` | 1 (arm64 cacheinfo) |
| `sec-cip-other.patch` | 25 (fixes whose first file is a header) |

Two of these are CIP helper commits that later fixes need (CVE "-" in the headers). Every file the patches change was compiled
with the device's configuration before the full build (2026-12-25: no error, no warning).

Left out, to be decided on the headset (behaviour on a measured path, or real devices to try):

- 27898fff22 "sched/rt: Have RT_PUSH_IPI be default off for non PREEMPT_RT": changes how real-time threads are moved between
  CPUs (SteamVR's, the tracking's, the display's).
- 39bdf0444b "mm, oom: do not trigger out_of_memory from the #PF": changes what happens when memory runs out, the headset's most
  common freeze.
- 3aab177a1b "drivers: core: synchronize really_probe() and dev_uevent()": its `device_lock()` in `uevent_show()` deadlocked
  in mainline, which replaced it (15fffc6a5624); CIP's 4.4 has only the first.
- Bluetooth pairing and signalling: e4f665d8a1 (BR/EDR signalling packets over 48 bytes refused), 9505183adb and a610ec150f (SMP
  responder MITM handling), 4d41ec44b9 and 3b5767ddcc (encryption key size checks on incoming connections): each may refuse a
  real device; to try with the WMR controllers and a gamepad first.

Kept, with a small cost on a measured path: `array_index_nospec()` in `close()`, `dup2()` and `prlimit()` (a few instructions
each); swiotlb's bounce on `DMA_FROM_DEVICE` mappings (7234b51522: one copy more, only for buffers a device cannot address); a
keyed hash for IPv6 socket lookup (0dff7a9719); HID report buffers zeroed when allocated (bab4b117f7).

85 commits do not apply as published (their context differs: Meta's code, or a CIP commit they build on that does not apply here,
such as `dev_net_rcu()`); they wait for an adapted backport. Among them for this device: the NCM gadget's datagram handling
(abc80c3cad, 804a04c651, 9b1cb25cad), RNDIS length checks, f_fs races, dwc3's event count check, and part of Bluetooth's L2CAP
and SCO lifetime fixes.

`kernel/steamos.config` also turns off protocol code that nothing here uses: Bluetooth High Speed (A2MP), Android's PPP VPN
sockets (`PPPOLAC`, `PPPOPNS`), kernel L2TP and PF_KEY; and `bpf()` is for root only at boot (`CONFIG_BPF_UNPRIV_DEFAULT_OFF`;
seccomp and socket filters use classic BPF and are not concerned). User namespaces, seccomp, checkpoint/restore and binfmt_misc
stay on: Steam's sandbox, bubblewrap, Flatpak, FEX and Lepton need them.

## What is left

- CIP's fixes that do not apply as published (above), and CIP's fixes without a CVE.
- From 4.4.302, left out where Meta's code differs (above): rawmidi's resize fixes (718eede1ee, 41d7b56544), the SCSI disk's
  optimal I/O size (02497727e5), memblock's bottom-up start (1b89be5687, unused on arm64), the IPv6 VRF rework (09d96c8d1b), and
  everything in files not built here.
- af_unix: CVE-2026-64109 (`unix_stream_data_wait`): its author says the fix does not suit kernels before 6.5.
- kgsl: "Make sure that pool pages don't have any extra references" (95fc4fff573f): not found on Qualcomm's msm-4.4 branches.

## 2026-12-27 What the cable showed: a fix of Linux' on a driver of Meta's (#270)

The owner pulled the cable during a Steam Link VR stream over it: the picture froze, nothing answered, the headset started again. pstore had it:
`Unable to handle kernel NULL pointer dereference at virtual address 00000114`, `tx_complete+0x88`, from `gether_disconnect` ← `ncm_disable` ← `composite_disconnect`.

`sec-cip-usb.patch` (CVE-2026-31728, 2026-12-25) clears `dev->port_usb` at the beginning of `gether_disconnect()` instead of its end. The endpoints are disabled
after that, and each packet still queued ends in `tx_complete()`. In Linux that function does not read `port_usb`. In Meta's tree it does (`multi_pkt_xfer`: several packets
in one transfer), and so does `eth_start_xmit()` in twelve places, without the lock. The patch applied without a reject, compiled, and the network worked: only the cable pulled
while something is being sent shows it.

**Fix**: `kernel/ether-unplug.patch`. Both functions keep the link they began with. The order of the CVE's fix stays.

**Checked** in a virtual machine with the headset's kernel and `dummy_hcd` as the cable (`tools/vm/unplug.sh`, now the first of `scenarios.sh`): without the patch the same crash, at the
same address, the first time; with it 30 times in a row, sending all along, no warning.

**What to remember**: a published fix is written for Linux' file. Where Meta changed that file, read who else uses what the fix moves.

## 2026-12-27 A freeze under memory pressure that was the kernel's own fault

The bench had started Pistol Whip, which needs more memory than there is (#211). 60 s later the headset stood still and its watchdog started it again. pstore had, in this order:

- `q1-memguard`, every 10 s for 50 s: 329 to 251 MB available, 426, then 1138, 1058, 2079, 2013 and 3608 pages a second read back from storage;
- `BUG: scheduling while atomic: SteamWorkerThre`, `__wait_on_freeing_inode` < `find_inode_fast` < `ilookup` < `__notify_kernfs_node` < `kernfs_notify` < `cgroup_file_notify` < `shrink_zone` < `try_to_free_pages`;
- 7.6 s later `Watchdog bark!`, "last pet" 11 s before, and `SMP: failed to stop secondary CPUs`: one no longer took an interrupt.

**Cause.** Linux' `kernfs_notify()` may be called from any context: it wakes who polls the file and leaves the inode's part to a work item. Meta's tree does that part at once "if not in an interrupt". `cgroup_file_notify()` calls it with a spinlock held and interrupts off, and `ilookup()` waits when it finds the inode while it is being freed.
That is no rare case but the one of a headset short of memory: inodes are what is freed then, and `memory.events` of a control group is notified each time the group is held back by its `memory.high`, which is how `q1-memguard` makes a game take less. The CPU sleeps with the lock held; the next one that wants it spins for good with its interrupts off.

**Fix**: `kernel/kernfs-notify-atomic.patch`. At once only where it may sleep, else by the work item, as in Linux.

**Checked** in a virtual machine with the headset's kernel (`tools/vm/notify.sh`, in `scenarios.sh` now): processes that enter and leave 64 control groups, their files' inodes made and dropped meanwhile. Without the patch the same `BUG`, by the same way, within 10 s, and the machine is gone; with it 19,970 notifications in 40 s, no warning.
**Not on the headset yet**: it takes a new boot image.

How many of the freezes under memory pressure before it were this one is not known. Those of 2026-12-12 had another cause (loop0's worker, docs/performance.md).

**The guard was too patient too.** It had seen it all and had no rule for it: its brake kept 250 to 330 MB "available", above every limit, while the programs' own code was read back from storage again and again. Under 400 MB with 1000 such pages a second for 15 s it ends the biggest app now
(`mire_since`, `src/memguard/q1_webtrim.h`; `test_webtrim.c` has the figures above: 25 s after the first of them instead of never). A Steam start gives 500 to 700 with 1.5 GB available, YouTube over a stream 450.
On the headset, the same game again with that guard and the old kernel: ended 80 s after its start ("259 MB available, 1515 storage faults/s: ended encore-engine"), 1414 MB available at once, and nothing stood still [M, one run].

## 2026-12-27 The storage asleep for good: a message that was never sent

Worn, Pistol Whip loading beside Steam: its sound stuttered, and the headset stood still until it was switched off by hand (issue #280). `console-ramoops`, 62 s of it: some 150 threads of every
program wait for a page of a file or of the swap, or for a free place in the queue of the disk; one page a second read back; 176 MB available; not a word from the storage's driver, whose
commands have a limit of 30 s. So the requests had never reached the chip. The log leaves kernel threads out, so it did not say who kept them.

**Where to look.** A trace of the storage's driver: it stops the chip's clocks after 10 ms without work and starts them at the next request, about four times a second, and changes their speed about once a second. All requests
are held back meanwhile. In that time the kernel sends some 21 messages to the power controller (RPM), each with several allocations: five that may wait (`GFP_NOIO`) and two or three that may not (`GFP_ATOMIC`).
Such an allocation has failed on this headset before (2026-12-24, a video decoder's thread).

**Cause**, two of a kind:

- `msm_rpm_glink_send_buffer()` takes any error of `glink_tx()` but "busy" and "no space" for a success, `-ENOMEM` too. The message is never sent, and `msm_rpm_wait_for_ack()` waits for its answer without a limit.
- An answer comes in an interrupt and needs a buffer; without one it is thrown away.

**Shown** on the headset, with a kernel in which such an error can be made on purpose (`fastboot boot`). One, and the storage was dead 5 s later. The stacks of the kernel's threads:

- the GPU's bus vote: `kgsl_pwrctrl_buslevel_update` > `msm_bus_scale_client_update_request` > `msm_rpm_wait_for_ack`, with the lock of all bus votes held;
- the storage's wake: `ufshcd_ungate_work` > `ufshcd_setup_clocks` > `ufs_qcom_set_bus_vote`, waiting for that lock; and all the rest behind it.

So the message need not even be one of the storage's. That the freeze seen worn was this one is concluded from its log, which looks the same, and not seen: its own stacks are not in it.

**Fix**: `kernel/rpm-no-memory.patch`. A sender that may sleep tries again until the message is sent; one that may not says so to its caller. 16 buffers are kept for answers. An answer is waited for 0.1 s at most: 471 of them took
0.07 ms (median) to 0.29 (the longest).

| Failures made on purpose | Before | With the patch |
| --- | --- | --- |
| 1 message not sent | storage dead until a restart | nothing seen |
| 200 in a row | | nothing seen |
| 1, then 16 answers lost | | nothing seen |
| 60 answers lost | | slow until they are over (with a limit of 1 s then), and it goes on |

`q1-hangwatch` logs the kernel's own threads too now, once three user threads stand still, and 24 stacks at most in one go: 150 a minute had pushed the beginning out of the 128 KB that survive a restart.

**And if it dies another way** (2026-12-28), `q1-hangwatch` restarts the headset: requests that wait and not one done for 60 s, twice what the storage's driver gives a request.
Nothing can be done then but hold the power button. It is locked in memory and asks the kernel at once (sysrq `b`), as a clean restart would wait for the storage. On the headset,
with three big reads at a time (32 requests waiting), the longest look without one done was 0 s. Never seen at work: the storage of this headset has not died since the patch.
