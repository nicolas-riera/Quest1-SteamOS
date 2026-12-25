# Valve's kernel 7.2 on the Quest 1: is it feasible, is it worth it?

2026-12-24. A desk study: **nothing here ran on the headset**, nothing was ported. Each fact carries its kind:

- **[R] read**: in a source tree, a configuration or a public project's own notes (listed at the end);
- **[T] tried**: compiled on the PC for this study ("The compile check");
- **[E] estimate**: a judgement, to be checked before anybody relies on it.

## In short

**Feasible, not now.** Every block has a known way through, and since the autumn of 2026 other people's MSM8998 phones run Linux 7.3
with most of the SoC working. But it is a second port, not an update: **40 to 70 weeks of one person's work [E]**, most of it to get
back what works today, and it makes nothing drawn faster, because the GPU's Vulkan driver would stay the same blob.

| | |
| --- | --- |
| What stops everything if it is missing | the GPU driver's kernel side (KGSL) for Meta's Vulkan library; the four tracking cameras fed to Meta's service; the two panels through mainline's display driver |
| What it really gives | an end to backporting system calls and fixes; Android and x86 games without a list of kernel patches; better tools against memory shortage |
| What it does not give | frame rate, Vulkan 1.3, Turnip, Direct3D 12 |
| What to do instead | a short list of backports to our 4.4 ("The middle road") |
| What would change the answer | see "When to look again" |

## Which kernel this is

- **Valve's**: the Steam Frame's `linux-valve` 7.2.0, close to mainline, developed on gitlab.steamos.cloud and packaged as
  `linux-72-deckard` [R, overpressure/phoenix `docs/internals/kernel.md`]. Public mirrors: `evlaV/deckard-linux`, branch
  `sm8650-7.2`, and `overpressure/linux`, branch `valve/7.2`, which is the one read here (206339c3, 2026-12-14). The Frame image
  analysed in [steamframe-stack.md](steamframe-stack.md) (0.3.0) still had 6.18.
- It is Linux 7.2 (2026-08-16) and 1335 commits [R, `git log`]. Nearly all are for the Frame's Snapdragon 8 Gen 3: cameras, display,
  panel, Wi-Fi 7, charger. **For an MSM8998 only a handful matter**: KGSL's calls answered by the open driver (`msm_kgsl.c`, below), FEX's
  unaligned atomics and 32-bit input calls, ntsync and `sched_ext` switched on, a few scheduler changes.
- **overpressure's layers** ([github.com/overpressure/linux](https://github.com/overpressure/linux)): `common/7.2` (78 commits over Valve's,
  merges included), `sm8250/7.2` (48 more), `phoenix/7.2` for the PICO 4 (59 more). `hollywood/7.2` for the Quest 2 holds
  no device tree yet, and its README says "In development: nothing to install yet".
- So "Valve's kernel" would mean for us: overpressure's `common/7.2`, plus an MSM8998 layer that does not exist there, plus ours.
  Mainline 7.3 with the phones' patches is as good a base; Valve's name on it brings little by itself.

**The proof that it can be done** is the PICO 4 [R, `phoenix/docs`]: Valve's 7.2, SteamVR at 90 Hz in direct mode, the maker's own head
tracker (`libSlam` on the DSP), cameras, controllers, audio, Steam Link. Three things made it easier than here: a Snapdragon XR2, whose
Adreno 650 has the open Vulkan driver (Turnip), 8 GB of memory, and a tracker that is one library, not Meta's set of Android services.

## The SoC: mainline alone, and what the phones add

Read in Valve's tree (`msm8998.dtsi` and the drivers) and in three projects of late 2026: the LG V30 (`ShapeShifter499/lg-v30-port`, on
7.3-rc6, 4 GB like the Quest; its table is dated line by line), the OnePlus 5T (`SanjayRavindran/msm8998-oneplus-5t-kernel`, 6.18) and the
Xiaomi Mi 6 (`tangshui9527/sagit-mainline`, 7.3.5). The older `msm8998-mainline` group stopped at 6.1 (2023); its issues are a good list
of traps. **No mainline work for the Quest 1 (monterey) was found.**

| Block | In Valve's 7.2 | What the phones have on top | Left for the Quest |
| --- | --- | --- | --- |
| **CPU clocks** | **none**: no OPP table, no driver (MSM8998 is on `cpufreq-dt`'s block list). Without one a Mi 6's big cores stay at ~307 MHz | OSM + CPRh: 300-1900 and 300-2457 MHz on the V30 and the 5T, an energy model for EAS on the V30; posted to the lists since 2021, not in this tree | take the series (GPL), our chip's speed bin |
| **Bus clocks** (interconnect) | no MSM8998 driver | a driver of 742 lines (5T). V30: a step down of the DDR clock **hangs the SoC**, so the vote is left fixed | risk for battery and heat |
| Power domains, regulators, TSENS, SMMU, pinctrl | yes | corrections | board values |
| **UFS** | yes | V30: ~82 MB/s, "stock is about 4x faster" | matters here: code pages are read back from storage under memory pressure |
| USB gadget (NCM, ACM) | yes | works | our Windows descriptor patches to be tried again |
| **GPU** (open driver, `a5xx_gpu.c`) | A540, zap shader, four rings with preemption between submissions; one address space for all programs | 257-710 MHz once the GPU's regulator is handled (414 before), OpenGL ES 3.1 | see "GPU" |
| **Display** (DPU 3.0, two DSI, two DSC encoders) | in the catalogue; two DSI links as one panel is a supported mode | V30: one DSC panel, in *command* mode; the 5T's is in command mode too | see "Display" |
| **Video codec** | `qcom,msm8998-venus`, node included | decoding works after fixes (1080p H.264 at 194 fps on the V30); the V30's encoder makes the firmware crash, the 5T reports it working | 10-bit HEVC, 1024x4096 at 72-104 Hz and low latency: nobody tried |
| **Wi-Fi** (`ath10k_snoc`, off in Valve's configuration) | yes | works, with patches: the firmware crashed under a long download (an A-MSDU patch on the Mi 6), at disconnection (fixed on the V30), and does not come back after a modem restart | see "Wi-Fi" |
| Bluetooth (WCN3990) | yes, `hci_qca` | works | our 1178-line patch goes away |
| **ADSP, FastRPC** | loader and driver yes, no FastRPC node for this SoC | V30 and 5T run the ADSP for sound | nodes (in Meta's device tree), a bridge ("Tracking") |
| **Sound** | the DSP's I2S ports yes; our codec, C-Media's CM7104, no | other codecs | port `cm710x.c` (2259 lines) and its SPI firmware loader |
| Cameras (CAMSS) | no MSM8998, but its close relative SDM660, same VFE 4.8 | V30 and 5T: three cameras each, raw pictures | four at once ("Cameras") |
| Charging, fuel gauge (PMI8998) | `qcom_smbx`, partly | works on the V30 and the Mi 6 | the Quest's second charger (SMB138x), Meta's temperature limits |
| **Suspend** | the parts are there | the old mainline group: "USB and Wi-Fi/modem break after suspend", open since 2022. The V30's table does not mention sleep | ours reaches the SoC's lowest mode, 29 mA ([sleep.md](sleep.md)): **expect to lose this first** |

Missing on any ARMv8.0 CPU, whatever the kernel: the atomics Valve's programs use (`lse_emul.c` must be ported, 393 lines; ~100,000 traps a
second), and the hardware access flag (see "Memory").

## What Meta's software asks of the kernel, one by one

| Interface today | Who uses it | On 7.2 | Work [E] | Risk | Stops everything? |
| --- | --- | --- | --- | --- | --- |
| **KGSL** `/dev/kgsl-3d0` | Meta's Vulkan library: SteamVR, Monado, Steam's pages, Chromium | Qualcomm's own newer KGSL as a module; or Valve's KGSL front on the open driver | 4-8 weeks | high | **yes** |
| **ION** `/dev/ion` | gralloc, the camera library, FastRPC's library, Monado | not in 7.2. A `libion.so` of ours on `/dev/dma_heap`: overpressure's bridge does the same | 1-2 weeks | low | yes, but known |
| **Cameras** (`camera_v2`, 81,600 lines, `/dev/video*` and private calls) | Meta's `libqcameraoculushal`, loaded by the sensors HAL | CAMSS, and a library of ours with the same functions (`qcamera_open`, `_start_sensor`, `_dequeue`...: `src/qcam` uses 13 of them) | 4-8 weeks | **high** | **yes** (no 6DoF) |
| **SyncBoss** `/dev/syncboss*` | `libsyncboss`: IMU, controllers' radio, camera sync, proximity | port Meta's GPL driver: 4500 lines, its firmware helpers and `miscfifo` | 1-3 weeks | medium | **yes** |
| **FastRPC** `/dev/adsprpc-smd` | hand tracking and the tracker's image kernels, on the ADSP | upstream `/dev/fastrpc-adsp` and a preloaded bridge, as on the PICO 4 (there on the CDSP) | 2-3 weeks | medium | yes, for the engine as it runs today |
| **Display** `/dev/fb0` (`MSMFB_ATOMIC_COMMIT`, 72/90/104 Hz, PCC) | Monado, our Vulkan layer, the boot logo, the black frame | DRM/KMS: a panel driver, and a KMS way out in Monado, the layer and three small programs | 5-8 weeks | **high** | **yes** |
| **venus** (`msm_vidc`, private controls) | our decoder and encoder shims (Steam, vrlink, Chromium) | the standard V4L2 decoder; most of `quest1_vdec.c` rewritten or dropped | 3-5 weeks | medium | no, but no streaming |
| **binder** (three devices), HIDL | all of Meta's services, `ovrstub` | mainline's binder and binderfs, same protocol | days | low | known to work |
| **ashmem** | Android's libraries | not in 7.2: port the small driver, or answer with memfd | days | low | no |
| Wi-Fi (`qcacld` with `cnss-daemon`) | NetworkManager, vrlink's radio | `ath10k` | 2-4 weeks | **high** for streams | no |
| Sound card, codec, jacks | PipeWire | see above | 2-3 weeks | medium | no |
| Fan (`vs1-board.c`), LED, charger, buttons, `sysfs` names, cpusets | our `device/` scripts | ports and new names in the scripts | 2-4 weeks | low each, many | no |
| Sleep | `quest1-standby` | start again from nothing | 3-6 weeks | high | no |

Then everything measured since October measured again: latency, late commits, 30-minute streams, memory, heat: **6 to 10 weeks [E]**. With
two or three weeks for the base (clocks, regulators, device tree) the sum is 40 to 70 weeks, one thing after the other. The desk part shrinks with
help; the headset part does not, there is one headset.

### GPU: Meta's library stays, so KGSL has to come along

- **No Turnip.** Mesa's own page: "There are no plans to port to a5xx or earlier GPUs" [R, `docs/drivers/freedreno.rst`, main]. No merge
  request for it was found, while freedreno's *OpenGL* for the 5xx is worked on every week (over twenty merged in October-December
  2026). SteamVR needs Vulkan. Writing that driver is more work than all the rest of this page [E].
- **No numbers blob against freedreno on an Adreno 540 were found.** The nearest: the V30 reports 119, then 166 points in
  `glmark2-es2-drm` with freedreno, and nothing to compare them with. "Turnip instead of the blob" is therefore no gain to weigh here.
- **Way A, Qualcomm's KGSL as a module.** The current driver, which Qualcomm ships for the Snapdragon 8 Elite Gen 5, still holds the
  Adreno 540: `adreno_a5xx.c` (2458 lines), its preemption, and the entry `adreno_gpu_core_a540v2` [R, LineageOS' mirror
  `android_kernel_qcom_sm8850-modules`, `lineage-24.0`]. It has code for Linux 6.13. Of the calls in Meta's 4.4 driver only five are gone: three
  debugging ones and Meta's two for priorities. Our lazy buffers (`kernel/kgsl-lazy.patch`) have to be added again.
  **[T] Compiled against Valve's 7.2: 55 files of 80 build, `adreno_a5xx.c` and its preemption among them.** What is left is below. The real work is not in those errors: it
  is `kgsl_iommu.c`, which wants Qualcomm's private page table functions from the SMMU driver, and clocks, regulators and bus votes that this
  SoC gets through other frameworks now. Unknown: the 5T's notes say this SoC's firmware refuses the GPU's own page table switch under the
  mainline SMMU driver; KGSL relies on that switch.
- **Way B, Valve's KGSL front** (`drivers/gpu/drm/msm/msm_kgsl.c`, 1143 lines, from 2023): the open driver answers KGSL's calls, so that
  Qualcomm's library runs on it. Exactly our case, but written for the Adreno 750 (its identity is a constant in the code), with many calls
  marked "TODO", cached buffers not handled, and its `mmap` switched off since 2026-07-28 ("until fixed"). The open driver
  also gives the 5xx one address space for all programs: a program using the GPU could reach another's buffers. Good for a first
  triangle, not for a release [E].
- What must survive: vrcompositor's work passing before Steam's. The Quest 2 port tried the open driver instead of KGSL
  ([its DRM-MSM-PORT.md](https://github.com/URFAVF3MBOY/quest2-steamos/blob/main/docs/DRM-MSM-PORT.md)) and could only switch between
  submissions; the finer level KGSL uses hung the GPU.

### Tracking: SyncBoss, the DSP, the cameras

- **SyncBoss** is the good surprise: an SPI driver with two GPIO interrupts and a FIFO, all published. [T] Against 7.2 it fails on names that changed (GPIO,
  SPI, `mmap_lock`), not on ideas. To watch: it calls the SPI controller's transfer function directly (`spi_fastpath.c`), a transaction a
  millisecond, and mainline drives this SPI block with another driver.
- **FastRPC**: overpressure's bridge (`fastrpc_bridge.h`) already turns the vendor's calls into the upstream ones, ION included, for a
  stock Android tracker. Its kernel fixes (`mmap` of a client's buffer, calls interrupted by a signal, state at release) are in `common/7.2`.
- **Cameras: the hardest one.** Four sensors on three CSI PHYs, two of them sharing the third, triggered by SyncBoss, headset and
  controller exposures alternating, 60 pictures a second from each. Meta's kernel driver is not portable (a framework of its own), so the seam is one level up, `libqcameraoculushal`. overpressure needed its own CAMSS changes to do the same (two cameras
  on one PHY, the hardware's start of frame as the time of a picture, 16-bit samples) and dates its pictures within 1 ms of the IMU.
  Meta's engine is less forgiving than a camera application: a constant error of time or a lost pairing is a head that swims.

### Display: two DSC panels in video mode, at 72, 90 and 104 Hz

- Both panel makers' panels are fed DSC-compressed pictures over two DSI links, in video mode (`dsi-panel-sdc-lightman-video.dtsi`: slices of
  1440x16, 8 bits a pixel, one encoder a panel). The driver has each piece for this SoC: two encoders, two links used as one, DSC in video
  mode. **Nobody has run them together on an MSM8998**; on the XR2 the PICO 4 does (with its panels' error counters not at zero after a wake).
- Only one of the panels could be tried: the development headset's are Samsung's. AUO's would ship unseen, as today, but on new code.
- **The rate**: 72 to 90 is one write today, taken at a vsync, without black. In mainline a change of rate is a change of mode, a short black.
  104 needs that already.
- **Placement and timing**: Monado commits two layers (and more with the overlays) 3.5 ms before the vsync. KMS can do it (planes, fences,
  non-blocking commits), but every number in [direct-scanout.md](direct-scanout.md) is MDSS's, and would be found again.

### Wi-Fi: what a stream would risk

Steam Link VR at 160 Mbit/s took weeks to be free of pauses with Qualcomm's own driver ([streaming.md](streaming.md)). `ath10k` on this chip has open
reports of firmware crashes under load. The firmware runs on the modem's processor, and on this headset **a modem restart hangs the SoC**
(AGENTS.md, section 2): a crash that a phone survives may end in a reboot here [E]. The other way, porting `qcacld` (584,000 lines), is not serious.

## The gains, weighed

| Gain | Real? | Why |
| --- | --- | --- |
| **Maintenance**: an end to backports | **Yes, the best one** | about two thirds of the 32 patches and `backport_syscalls.py` go away [E, counted by title]: pidfd, statx, cgroup, futex, ext4, zstd, devpts, Bluetooth, ION and USB fixes that later Linux has or does not need. One of our worst faults was such a backport (one start in two 90 s late, 2026-12-23). What stays: LSE, KGSL's changes, fan, panels, codec |
| **Games**: Lepton, FEX, Proton | **Yes** | binderfs, overlays and FUSE for users, `openat2`, `MAP_FIXED_NOREPLACE`, ID registers, `futex_waitv`, ntsync are all there. But [games-scouting.md](games-scouting.md) shows that each has a small patch on 4.4, and that **the GPU and the memory are what limits games**, which 7.2 does not change |
| **Memory shortage**: PSI, all of cgroup v2, newer reclaim and zram | **Yes, in part, unmeasured** | PSI would tell `q1-memguard` what it now guesses; memory limits and protection a group are far better. Folios, larger pages: we measured no gain from bigger pages (2026-12-22, [performance.md](performance.md)) |
| ... MGLRU | Less than its fame | Google reported 40 % less CPU in kswapd and 85 % fewer low-memory kills (2022). But its cheap scan of page tables needs the CPU to set the access flag (`arch_has_hw_pte_young()`, ARMv8.1): the Kryo 280 does not. **And Valve's configuration has it off** (`# CONFIG_LRU_GEN is not set`) |
| Scheduler: EAS, uclamp, `sched_ext` | Unclear | EAS works on the V30 with an energy model made from the vendor's tables; uclamp could replace our CPU floor. Today's placement (Qualcomm's HMP, our cpusets, real-time threads) took weeks and works |
| Security | **Yes, moderately** | we stand at 4.4.205 (2019), whose upstream support ended in 2022 at 4.4.302. The headset runs a browser. But the old userspace parts of Meta's stay as they are, and part of it can be had on 4.4 |
| io_uring | No | nothing in our stack is limited by system calls for storage |
| Sharing work with other ports | **Yes** | overpressure (FastRPC, cameras, panels as patterns), the MSM8998 phones |
| Turnip, Vulkan 1.3, gamescope, Direct3D 12 | **No** | not on a 5xx |
| Frame rate | **No** | the headset is limited by the GPU, with the same library and the same clocks |

## The losses

- **Everything proven starts again**: tracking, 72/90/104 Hz, stream pauses, sleep, sound latency, the installer's micro Linux, and the
  test on other people's headsets. One kernel is hard enough to test with one headset; for months there would be two.
- **Vendor behaviour nobody can replace by reading**: the bus and voltage votes, the Wi-Fi driver, the charger's limits, sleep.
- Memory may get worse before it gets better: Valve's configuration is a large one (2545 options built in), with 1000 ticks a second where ours has 100. Not measured.
- It pins us to Qualcomm's KGSL outside its own world, a driver nobody else runs on this chip with this kernel.

## The compile check

Half an hour, on the PC (GCC 14 cross compiler, two cores). Valve's 7.2 (overpressure's `hollywood/7.2`, b6d07f84) with `gabe_defconfig`, less BTF and
module signing; headers prepared, no kernel built.

- **KGSL** (`graphics-kernel`, f2ecb6a, for the SM8850) as a module, Qualcomm's missing headers replaced by empty ones: 55 of 80 files build, **186
  errors** in the others. By kind: functions of Qualcomm's own additions (hardware fences, the DCVS voter, `socinfo`, page tables `qcom_alloc_io_pgtable_ops`,
  secure memory), most of them for later GPUs and removable; and Linux's changes since 6.12 (`dma_fence` callbacks, `nth_page`, `mm_get_unmapped_area`,
  thermal and `sysfs` types). It says that the code is close, not that it runs: nothing was linked.
- **SyncBoss** (Meta's 4.4 source as it is): stops at `linux/of_gpio.h` (gone), `spi_master` (renamed), `mmap_sem`, `strtobool`, `MAX_USER_RT_PRIO`.

## The middle road: what is worth taking to our 4.4

In this order. Each is small, can be tried alone and taken back; the first four are tried already, on the PC ([games-scouting.md](games-scouting.md)).

1. **`binder.devices=` on the command line, `ANDROID_PARANOID_NETWORK` and `SDCARD_FS` off**: configuration, for Lepton.
2. **FUSE in user namespaces** (from 4.18): 35 lines, Lepton's overlays.
3. **`MAP_FIXED_NOREPLACE`** (4.17, 11 lines) and **ID register reads** (4.11, 50 lines): FEX, and any recent program.
4. **`openat2`**, only the part FEX uses (43 lines): last of these, as glibc and systemd may take it for the whole call.
5. **`CONFIG_MEMBARRIER`**: in 4.4 already, off in Meta's configuration.
6. **PSI** (4.20): a real signal of memory pressure for `q1-memguard` and systemd. Android's kernels carried it back to older releases (from memory, not checked); for 4.4 a week or so [E].
7. **Security**: Linux 4.4.206 to 4.4.302, and the CIP project's 4.4 branch, which is kept until January 2027. The merge into a vendor tree is long
   (97 releases), so by subsystem, what the network and the browser's sandbox reach first: network, Bluetooth, USB, futex, `mm`. One to three weeks [E].
8. **`futex_waitv`** (5.16): for Proton, when x86 games are worked on, and only if its server shows in a profile.

Not worth taking back: MGLRU (large, and weak on this CPU), EAS and `sched_ext`, io_uring, folios, all of cgroup v2.

## When to look again

Any one of these changes the answer to "start":

- the release is out and stable, and the open work is no longer in our own stack;
- overpressure's Quest 2 (`hollywood`) runs Meta's tracking on 7.2: SyncBoss, the cameras' library and the DSP bridge would then exist for a sister headset;
- somebody brings Vulkan to the Adreno 5xx in Mesa: KGSL falls away, and a real gain (Vulkan 1.3) appears;
- Steam, SteamVR or Holo's systemd needs a system call that cannot be brought to 4.4. **This one would force it**, and no sign of it was seen.

**How to start then, cheaply**, each step from RAM (`fastboot boot`), stopping at the first that fails:

| Step | Proves | Time [E] |
| --- | --- | --- |
| 1. The phones' MSM8998 patches and a Quest device tree: a shell over USB, UFS read-only, CPU clocks | the base | 1-2 weeks |
| 2. KGSL as a module, a Vulkan triangle read back through libhybris, then two programs with different priorities | the GPU: **the first real gate** | 4-8 weeks |
| 3. A still picture on both panels at 72 Hz, minimum brightness | the display | 2-4 weeks |
| 4. SyncBoss' IMU, then the four cameras' pictures with their times, before Meta's service is involved | the tracking: **the second gate** | 4-8 weeks |

Only after the four is the rest (sound, Wi-Fi, streaming, sleep) worth starting. About three to five months in, and until then the 4.4 stays what is released.

## Sources

Trees read, at the commits named above: `overpressure/linux` (`valve`, `common`, `sm8250`, `hollywood`, `phoenix`, all `/7.2`); Meta's
`oculus-linux-kernel` at 6929f734 with our patches; `LineageOS/android_kernel_qcom_sm8850-modules` (KGSL). Notes and tables read on 2026-12-24:

- [overpressure/phoenix](https://github.com/overpressure/phoenix) (`docs/internals/kernel.md`, `graphics.md`, `xr/cameras.md`, `xr/head-tracking.md`),
  [overpressure/hollywood](https://github.com/overpressure/hollywood);
- [quest2-steamos](https://github.com/URFAVF3MBOY/quest2-steamos), `docs/DRM-MSM-PORT.md` (on Meta's 4.19, not on 7.2);
- [LG V30's hardware table](https://github.com/ShapeShifter499/lg-v30-port/blob/HEAD/docs/joan-hardware-support-matrix.md),
  [OnePlus 5T](https://github.com/SanjayRavindran/msm8998-oneplus-5t-kernel) (`docs/01_stock_4_4_vs_mainline_6_18_findings.md`),
  [Mi 6](https://github.com/tangshui9527/sagit-mainline) and [its big cores' clock](https://github.com/walker83/sagit-gold-osm): each project's own claims, on its own phone;
- [msm8998-mainline's issues](https://gitlab.com/msm8998-mainline/linux/-/issues) (6, 26, 28, 34, 38, 44), the CPU clock
  series on the linux-arm-msm list ("Add support for Core Power Reduction v3, v4 and Hardened", v14 of February 2023; its titles only);
- Mesa: [freedreno's page](https://docs.mesa3d.org/drivers/freedreno.html), `freedreno_devices.py`, the merge requests with "a5xx" in their title;
- MGLRU: the patch series' cover letter of 2022 (its numbers through a search engine's summary, not checked), `mm/vmscan.c`; CIP:
  [its kernel maintenance page](https://wiki.linuxfoundation.org/civilinfrastructureplatform/cipkernelmaintenance);
- ours: [games-scouting.md](games-scouting.md), [direct-scanout.md](direct-scanout.md), [performance.md](performance.md), [sleep.md](sleep.md),
  [tracking-6dof.md](tracking-6dof.md), [streaming.md](streaming.md), [adreno-vk-extensions.md](adreno-vk-extensions.md).

Not looked at: Valve's own GitLab (only its mirrors), the V30's and the 5T's kernel trees beyond a few files, the size of a 7.2 kernel in memory.
