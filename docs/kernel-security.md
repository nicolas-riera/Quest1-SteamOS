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

### What 4.4.206 to 4.4.302 changes in paths measured here

To know before measuring on the headset. Nothing in arm64 entry, Spectre or KPTI code (only a Cortex-A55 erratum, not this CPU).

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

`kernel/steamos.config` also turns off protocol code that nothing here uses: Bluetooth High Speed (A2MP), Android's PPP VPN
sockets (`PPPOLAC`, `PPPOPNS`), kernel L2TP and PF_KEY; and `bpf()` is for root only at boot (`CONFIG_BPF_UNPRIV_DEFAULT_OFF`;
seccomp and socket filters use classic BPF and are not concerned). User namespaces, seccomp, checkpoint/restore and binfmt_misc
stay on: Steam's sandbox, bubblewrap, Flatpak, FEX and Lepton need them.

## What is left

- CIP's later 4.4 releases, by area (mm/fs/net, Wi-Fi and Bluetooth, USB gadget, binder, kgsl), in batches.
- From 4.4.302, left out where Meta's code differs (above): rawmidi's resize fixes (718eede1ee, 41d7b56544), the SCSI disk's
  optimal I/O size (02497727e5), memblock's bottom-up start (1b89be5687, unused on arm64), the IPv6 VRF rework (09d96c8d1b), and
  everything in files not built here.
- Bluetooth: the L2CAP channel and socket lifetime series (needs a larger part of CIP's series), the 48-byte limit on signalling
  packets and the pairing changes (they may refuse real devices; to be tried with the controllers).
- af_unix: CVE-2026-64109 (`unix_stream_data_wait`): its author says the fix does not suit kernels before 6.5.
- kgsl: "Make sure that pool pages don't have any extra references" (95fc4fff573f): not found on Qualcomm's msm-4.4 branches.
