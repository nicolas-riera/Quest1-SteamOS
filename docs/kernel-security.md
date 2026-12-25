# Kernel fixes from the stable trees

The headset runs Meta's Linux 4.4.205 (2019) with our patches. Linux 4.4's stable releases went on to 4.4.302 (2022), and the
[CIP project](https://gitlab.com/cip-project/cip-kernel/linux-cip) still maintains a 4.4 tree (`linux-4.4.y-st`, then the
`-cipN` releases). Qualcomm publishes fixes for its GPU and Wi-Fi drivers on CodeLinaro. None of that reached Meta's tree.
Issue #179 brings the published fixes in, as their maintainers wrote them, for what this device runs.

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

## What is in (2026-12-25)

| File | What | From |
| --- | --- | --- |
| `sec-bluetooth-frames.patch` | HCI events, L2CAP, RFCOMM and SMP: lengths and channel numbers checked, zero and duplicate keys refused | 33 commits, CIP 4.4-st and mainline (incl. `skb_pull_data` as CIP backported it) |
| `sec-wifi-scan.patch` | cfg80211: hidden-network scan entries | CIP 5c7888013, 978518c90 |
| `sec-wifi-driver.patch` | qcacld-3.0: channel switch wrapper element | Qualcomm 588900017df2 (one cast added, see its header) |
| `sec-net-input.patch` | IPv4/IPv6 options, headers, MLD/IGMP queries, fragments | CIP 4.4-st (8), mainline e2b706c69190 |
| `sec-futex-requeue.patch` | rtmutex `remove_waiter()` | mainline 3bfdc63936dd, 40a25d59e85b, as CIP's 4.19 has them |
| `sec-cpu-timers.patch` | POSIX CPU timers of an exiting task | CIP 1088981f3 |
| `sec-netfilter.patch` | x_tables barriers, 32-bit rule checks, ebtables | CIP 4.4-st (4) |
| `sec-packet.patch` | af_packet recvmsg, ring setup, fanout | CIP 4.4-st (5) |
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

- The rest of Linux 4.4.206 to 4.4.302 and of CIP's later 4.4 releases, by area (mm/fs/net, Wi-Fi and Bluetooth, USB gadget,
  binder, kgsl), in batches.
- Bluetooth: the L2CAP channel and socket lifetime series (needs a larger part of CIP's series), the 48-byte limit on signalling
  packets and the pairing changes (they may refuse real devices; to be tried with the controllers).
- af_unix: CVE-2026-64109 (`unix_stream_data_wait`): its author says the fix does not suit kernels before 6.5.
- kgsl: "Make sure that pool pages don't have any extra references" (95fc4fff573f): not found on Qualcomm's msm-4.4 branches.
