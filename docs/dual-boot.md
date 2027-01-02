# SteamOS and Horizon OS on one headset (issue #72)

A study first, then built and tried (the dated sections below, the last one most of all). Tags: **[R]** read in this repository, a
source file or Meta's package; **[M]** measured or written by others, with the link; **[G]** guessed. Figures are of the 64 GB model,
the only one looked at.

## 2026-12-25: what stands, what stands in the way

**Verdict: doable with one big "if".** Both systems can share the storage without repartitioning and without erasing anything, which the
first development layout already did [R]. A selector that works both ways needs our boot image to start Horizon OS itself, under our
kernel, and nobody has tried that.

### 1. The storage

| Partition (per slot where two) | Size | Dual boot |
| --- | ---: | --- |
| `boot_a`, `boot_b` | 64 MiB | ours or Meta's |
| `system_a`, `system_b` | 2.5 GiB | Meta's: erased by today's installation, kept here |
| `userdata` | 56,092,471,296 B (52.2 GiB) | Horizon OS's data, and SteamOS in it |
| `vision` / `private` / `persist` | 512 / 64 / 32 MiB | untouched |

[R] `recon/getvar_all.txt`, `recon/partitions.txt`. `userdata`, `system`, `vision`, `private` and `persist` are on one disk (`sda`); the
boot chain is on others (`sdb`, `sdc` for `xbl`, `sde` for `abl`, `boot`...) [R] `recon/byname.txt`.

**a. SteamOS as a file in Android's `userdata`** (recommended). `/data/steamos/holo.img`, a new top-level folder, which Android does
not encrypt; `initrd/init` already loop-mounts it when `userdata` holds no version of ours [R] `initrd/init`,
[rootfs-build.md](rootfs-build.md). The development headset ran like this for weeks, Android starting from its own partitions [R].
No partition changes. The freezes of the loop device under memory pressure were fixed in our kernel
([performance.md](performance.md), 2026-12-12) [R].

- Size: an installation is 8.7 GB, and the first start adds 4 GB of swap ([installer/README.md](../installer/README.md)) [R]: about
  13 GB before any game. A 24 GiB file leaves Horizon OS about 28 GiB; let the user choose, from 16 GiB up. Allocate it whole, so
  that Horizon OS cannot fill the room under it [G].
- 128 GB model: `userdata` not measured, about 110 GiB [G].
- A factory reset of Horizon OS removes SteamOS with everything else.

**b. A partition of its own, carved out of `userdata`.** A factory reset would leave SteamOS alone, but:

- the table of `sda` also holds the entries of `persist` and of `private` (the calibration). Writing it does not write them, but a bad
  table loses where they are, and the bootloader has no command we know that puts it back [G]. The project never repartitions
  ([updates.md](updates.md), "Why this design") [R];
- Horizon OS's data is encrypted per file by the storage controller (`fileencryption=ice`, [quest-games.md](quest-games.md)) [R], whose
  data unit number in msm8998 kernels is the block's sector on the disk
  ([ufs-qcom-ice.c](https://raw.githubusercontent.com/LineageOS/android_kernel_oneplus_msm8998/lineage-17.1/drivers/scsi/ufs/ufs-qcom-ice.c),
  `ufs_qcom_ice_cfg_start`, `bi_sector`: another msm8998 phone's tree) [M]. A file system shrunk in place moves blocks, which would
  then most likely not decrypt [G]. So carving means erasing Horizon OS's data once, and an older backup of `userdata` no longer fits.

**c. One slot each** (`boot_a`/`system_a` one system, `_b` the other) is not a storage answer: `userdata` is one, and Horizon OS
takes it whole. It goes with a. or b. only as a way to select (below).

### 2. What Horizon OS does on its own

- **Updates** write the slot that is not in use: its boot chain, `boot` and `system`, then make it active
  ([meta-update.md](meta-update.md)) [R]. A SteamOS boot image in that slot would be lost. For a Quest 1 on v50 this is mostly over:
  security patches ran "until 2024" ([Wikipedia](https://en.wikipedia.org/wiki/Oculus_Quest), from PCMag's report of January 2023)
  [M], and every v50 build has the same firmware [R] meta-update.md. A headset below v50 is updated by the app before anything else.
- **`userdata`**: Android checks and repairs it at its start; a folder it did not make stayed through the development layout [R]. A
  factory reset, from its settings or the bootloader's menu, formats it [G]. Android's "rescue party" asks for such a reset after
  crash loops of its system [G].
- **Verified boot**: the bootloader is unlocked (`orange`) and stays so [R] `recon/cmdline.txt`. Nothing here relocks it or signs anything.
- **The slot**: Android marks the slot it runs from as "successful" [R] `installer/gpt.py`.
- **`persist`, `private`, modem settings**: Android writes some of them at every start, as on any headset. We never do.

### 3. The selector

**The bootloader's count.** Each start of a slot never marked "successful" uses one of 7; at 0 the other slot is taken; both at 0 and
not even `fastboot boot` works until `fastboot set_active` ([updates.md](updates.md)) [R]. SteamOS marks its slot
(`quest1-update confirm`), Horizon OS marks its own.

**Changing the active slot from a running system is not one byte.** Qualcomm's boot control swaps the partition type ids between the
`_a` and `_b` entries of every A/B partition, on several disks and in both copies of their tables, and switches the UFS boot LUN for
`xbl`
([boot_control.cpp](https://raw.githubusercontent.com/LineageOS/android_hardware_qcom_bootctrl/lineage-17.1/boot_control.cpp),
`setActiveBootSlot`) [M]. That is the bootloader's configuration: we do not do it from SteamOS. `fastboot set_active` does it from
the PC. Whether our present marks (`gpt.py`: priority and count in `boot_x`'s entry) are enough to make the bootloader change slot by
itself is not known [G].

**A. From a PC** (works today, no selector). SteamOS in the file, Meta's boot partitions, `fastboot boot` of our image for SteamOS.
Writes no partition. Cost: a PC and a cable at each start of SteamOS. A power cut brings Horizon OS.

**B. One slot each, the selector in SteamOS's.** SteamOS to Horizon OS: change slot, restart. Back: only with a PC
(`fastboot set_active`), because with Horizon OS's slot active our image is never run, and nothing without root in Horizon OS can
change the slot [G]. Whether the bootloader's menu can is to be looked at on a headset. A selector in one direction only.

**C. Our image in the active slot starts Horizon OS itself** (the one that answers the issue).

```
bootloader -> our kernel + initramfs (the slot in use, never changed)
    volume key held, or the menu asked for? -> choose on the panels (volume: move, power: take)
    SteamOS:    as today (userdata -> /data/steamos/holo.img -> rootsel.sh -> systemd)
    Horizon OS: mount system_<slot> read-only, let go of /dev /proc /sys, switch_root, exec /init
```

- No partition, table or slot is written to switch. Back from Horizon OS: restart. Nothing to install in Meta's system.
- A power cut at any point: the next start is the selector again. A choice made for one start ("Restart into Horizon OS" in SteamOS)
  is a file on `userdata` that the initramfs removes before acting on it.
- Cost: nothing when nobody touches a key (the last choice is started); Horizon OS's own start time otherwise, SteamOS 38 to 88 s as
  today [R].
- Both slots can hold our image, so the bootloader's way back from a broken one stays as it is.

The "if": **Meta's Android under our kernel.** For it: our kernel is Meta's published source brought forward, with Meta's
configuration (SELinux, dm-verity are in it) [R] `recon/kernel.config`, and Meta's tracking, GPU and SyncBoss libraries already run
on it [R]. Our image's header says Android 10.0.0, patch 2024-07, exactly as the boot image of Meta's last package, whose other
command line words are the same [R] (read 2026-12-25 out of the pinned OTA with `installer/payload.py`): the keymaster, which ties
`userdata`'s keys to those, should see no difference [G].

Against it, each to be settled [G] unless tagged:

- Android's `init` under an initramfs that hands over, on a device made to boot with `skip_initramfs` (which `build-boot.sh`
  neutralises [R]);
- `system` mounted by us is mounted without dm-verity, which Meta's start sets up from its command line. The table is on that command
  line, so it can be set up again; do that and do not drop it;
- recovery: Meta's recovery is the ramdisk of its own boot image (10.6 MB in the last one [R]). With ours there, "factory reset" in
  Horizon OS would restart into our initramfs, and would do so again as long as the order stays in `misc`. The initramfs has to notice
  (how abl says it is to be measured) and either start Meta's ramdisk from a copy of its boot image, or say so and clear the order;
- our command line turns `kpti` off [R] `build-boot.sh`: Horizon OS would run without it. Turning it back on costs SteamOS a
  little. A choice for the owner of the project;
- the charger's screen would be ours for both.

kexec is not a way: this kernel has none, and arm64 got it after 4.4 [G]. It would also hand a running display and secure world to a
second kernel.

### 4. Shared and not shared

| | |
| --- | --- |
| Controllers' pairing | shared: kept by the headset's SyncBoss, not by either system [G] |
| Controllers' and SyncBoss firmware | shared: only Horizon OS writes it. v50 on both sides, as today |
| Calibration (`private`, mounted on `/persist`) | read by both; SteamOS mounts it read-only [R] `holo-android-modem.sh` |
| Controllers' calibration cache | each its own (`/data/vendor/...`) [R] |
| Room map, playspace | not shared: Horizon OS's is in `vision` (encrypted), SteamOS's in its own `/data/vision` [R] `holo-android-tracking.sh` |
| Wi-Fi networks, accounts, Bluetooth pairings | not shared: in each system's own data |
| Modem's settings (`modemst1/2`) | shared, written by both as at every start [R] |
| Clock | each sets it from the network [G] |

### 5. For users

- **Add SteamOS beside Horizon OS:** the app's checks, a backup (offered as today), v50 if older, then: the micro Linux makes the file
  in `userdata` and installs into it, without formatting; the app flashes our image to `boot_<slot>` (the other one only if it is
  known to be whole, updates.md) and erases nothing. `system` stays.
- **Remove SteamOS:** flash Meta's boot image back to the slots that hold ours, delete `/data/steamos`. Horizon OS's data is as before.
- **Remove Horizon OS:** that is today's installation (erases all). Its data cannot be given to SteamOS.
- **From today's installation:** `userdata` is SteamOS's, and Horizon OS must format its own: erasing cannot be avoided. Back up
  SteamOS, "back to Horizon OS as new", its first setup, add SteamOS, put the files back. Putting a SteamOS backup back into a file is
  new work: its blocks fit a sparse file of the old size, shrunk afterwards (SteamOS's file system is not encrypted) [G]; or carry
  `/home` over as files.
- **Backups:** a Horizon OS backup made before puts back a headset without SteamOS (it writes all of `userdata` and the boot
  partitions) [R] `app.md`. A backup of a headset with both, of the Horizon OS kind, holds both, the file being part of `userdata` [G];
  it is as large as both, and encrypted only for Horizon OS's part. A SteamOS backup needs the file system inside the file.
- **What the app must learn first:** a headset with both. Today's installer formats a `userdata` without our label [R]
  `update.py` `format_device`: on a dual-boot headset that is Horizon OS's data. It must refuse until it knows the layout.

Changes this took, and were made (see the dated sections after 2026-12-28):

- `initrd/init`: the selector before the USB gadget is set up (Android sets up its own), a `horizon` branch;
- `installer/agent.py`, `update.py`: an install into a file on an existing `userdata`, never a format; `/info` says "both";
- `installer/blocks.py`, `app/`: the states and flows above; boot images written per slot;
- `device/`: AGENTS.md's planned "Restart into Horizon OS" entry is not made; instead `installer/agent.py`'s
  `POST /reboot {"target":"horizon"}` writes the one-shot `boot-next` on a dual headset, and the app does
  not yet expose a button for it. An update already leaves a partition alone that does not hold our image [R]
  `bootimg.py`.

### 6. Ways, ranked

| Way | Chance | Risk to data / a headset that does not start | Work | Back to stock |
| --- | --- | --- | --- | --- |
| A. file + PC | done once already | low: a factory reset removes SteamOS | small (app) | restart: nothing was written but a folder |
| C. file + our selector | unknown until step 2 below | data: medium until proven (Android under another kernel); start: as today | medium | flash Meta's `boot.img` to our slots |
| B. file + slot switch | likely | start: higher (slot and boot LUN changes) | medium | `fastboot set_active` |
| b. storage with a new partition, any selector | likely | highest: the table of `sda`, erases Horizon OS | large | the table put back by us; no fastboot command for it known |

In every way the bootloader is not written by us and stays unlocked: volume down + power reaches it, then `fastboot set_active <slot>`,
`fastboot flash boot_<slot>` with the OTA's `boot.img` (or ours), and if `system` was touched, `system_<slot>` from the OTA. The app's
"back to Horizon OS as new" does all of it and formats `userdata`.

### 7. Test plan

Each step needs the user's explicit go; none writes a partition by our hand.

0. **Done** (no headset): the boot headers compared (above).
1. **Looks on a headset running Horizon OS** (reads only): `adb shell getprop ro.build.fingerprint`, `ro.boot.slot_suffix`,
   `df /data`; the bootloader menu's entries, read on the panels (is there one for the slot?). Settles the sizes and way B's "back".
2. **First experiment: Android under our kernel, started from RAM.** On a Horizon OS v50 headset whose data is backed up or does not
   matter (the development headset runs SteamOS: putting Horizon OS back erases it). `fastboot boot dual-test.img`: our kernel with an
   initramfs that finds `system_a` (the slot of the command line), mounts it `ro,noload`, unmounts `/proc`, `/sys`, `/dev`, and
   `switch_root`s to `/init`; on any failure it waits 30 s and restarts. No USB gadget of ours, no selector, no dm-verity yet.
   - Writes by us: none; the image lives in memory. By Android itself, as at any start: `userdata`, maybe `misc`, the slot's
     "successful" bit, the modem's settings, `persist`; the keymaster's own store if it upgrades a key.
   - Good: `adb shell uname -r` says `4.4.302-monterey-proteus`, the files are there, tracking and controllers work; then a restart
     brings Meta's kernel up with the same data.
   - Bad: a hang (hold power) or a restart. The log is in `/sys/fs/pstore` at the next start of one of our images.
   - Risk: Android deciding its data is unreadable or asking to be reset. Do not accept a reset; restart into Meta's own.
3. The same with dm-verity set up, sleep and wake, a game, Wi-Fi.
4. The selector's keys and picture, from RAM (`q1charger` already draws on the panels and reads the power key [R]).
5. Recovery: what the command line says when `adb reboot recovery` is asked, with Meta's boot partitions still in place, so that
   Meta's recovery handles it if our guess is wrong.
6. Only then the installer and the app, first into a file.

Steps 2 to 4 can be undone by a restart: nothing of ours is on the headset.

## 2026-12-28: prototype groundwork (RAM-only at the time; built on from there below)

A minimal working draft for issue #72 was in `feat/dual-boot-selector` (PR #296). At this date it had not
been installed or booted on a headset, and the boot partitions and Meta's boot image had not been written;
the sections after this one are where that changed.

- **Storage:** SteamOS is installed in `/data/steamos/holo.img`, with `/data/steamos/layout.json`
  (`format: 1`, `image: "holo.img"`, `size`). `installer/update.py fresh --beside [--size GiB]` creates the
  allocated ext4 image inside an existing mounted userdata and never formats the outer file system. The existing
  `initrd/init` loop-mount path (`q1_select`/`q1_mount` on the image) is used unchanged.
- **Guards:** ordinary whole-device formatting refuses a `userdata` that is not SteamOS-labelled and holds this
  dual layout (`guarded_format`/`may_format`, which asks `dual_layout` itself: a valid marker whose image cannot
  be looked at refuses too). The agent reports `layout: "file"` and `system: "both"` (or
  `both-partial`) from `/info`, refuses ordinary `mode`-less installs on it, refuses backup/restore/stock, and accepts
  `POST /install {"mode":"beside","size":...}`. `remote.py install --beside` passes that mode. Backup/restore of a
  dual-boot headset is deliberately refused until it is layout-aware.
- **Selector:** `initrd/init` runs `dual_oneshot`/`dual_ask` before any root is mounted. A one-shot
  `/data/steamos/boot-next` is removed before use; `/data/steamos/boot-last` remembers the last choice. Volume
  up/down moves between SteamOS and Horizon OS, power confirms, and a timeout uses the saved choice. The new
  static `initrd/q1bootmenu.c` draws dim indicators (one blue bar for SteamOS, two red bars for Horizon OS) on the
  panels, reads `gpio-keys` and `qpnp_pon` without `EVIOCGRAB`, and exits 0/1/2 for SteamOS/Horizon/timeout.
- **Horizon handoff:** `boot_horizon` reads `androidboot.slot_suffix` from `/proc/cmdline` (never changes the slot),
  mounts `system_<slot>` with `ro,noload`, checks `/init`, unmounts our initramfs mounts, and does
  `exec switch_root /newroot /init`. No dm-verity table, no `misc` write, no partition write. The USB gadget is
  unbound before the handoff.
- **Read-only checks made:** on the development headset, `userdata` is labelled `steamos` (whole-device layout), no
  `/data/steamos` exists, and the active slot is `b`. In Meta's last pinned OTA, the `system` image has an `/init`
  symlink to `/system/bin/init`, `/dev`, `/proc`, `/sys`, `/system/etc/selinux`, and `system/build.prop`.
- **Not yet done:** a real RAM-only `fastboot boot` handoff test; dm-verity setup; keymaster/SELinux validation;
  recovery handling once our image replaces Meta's boot image (the prototype keeps Meta's boot partitions untouched);
  slot-`b` paths in `device/holo-android-*.sh`; swap location/sizing for a file-backed install; installer/app
  flags in the Rust app; dual-boot backups.


## 2026-12-31: working cutover and rollback notes

The dual-boot cutover was completed on the development headset (slot `b` active):

- Android-initialized `userdata` (`/dev/sda10`) holds `/data/steamos/holo.img` and `layout.json`.
  The image was grown online to 46 GiB (`49392123904` bytes, `layout.json` updated) after the first
  28 GiB image filled up and Steam reported `errno 28`.
- `boot_b` held the selector image (`dual-gadget.img`, sha256 `4d613df0…42ccd`); an updated
  selector image (`dual-selector-final.img`, sha256 `c780cab9…34a0`) with the USB-gadget cleanup before
  the Horizon handoff and the `q1bootmenu` logging/key fixes is built and verified, ready to flash.
  `boot_a` holds the stock image from the in-SteamOS update. Both stock images are backed up on an SD card
  of the development PC.
- The selector boots SteamOS from the image (`boot-last=steamos`, `boot-next` consumed) and hands
  over to Horizon OS by mounting `system_<slot>` read-only and `switch_root`; it writes no partition
  table, slot or `misc`.
- An in-SteamOS update to `4-6485651` replaced the boot slots with stock SteamOS images (no selector).
  The selector image was reflashed to `boot_b` and booted through. Release or update boot images
  without the selector must not replace the selector on a file-backed layout: `installer/update.py`
  checks `bootimg.has_selector()` and keeps the existing selector image/slot in that case.
- **Rollback:** flash the saved `boot_a.img` and `boot_b.img` back to `boot_a`/`boot_b` from the SD
  card, and if needed restore the old SteamOS userdata tarball kept with them; or use the app/CLI
  `--replace` path to convert the dual-boot headset to a whole-device SteamOS install.
  The shipped app keeps its own copies before a dual flash: `app/src/engine/work.rs` fetches both boot
  slots into the PC's cache as `stock-boot-<serial>-a.img` and `stock-boot-<serial>-b.img` (keyed by
  headset and refreshed on each install), so a user who did not make SD-card copies still has the
  images that were in the slots before the selector replaced them; flash the matching serial's files
  back with `fastboot flash boot_a ...` / `boot_b ...`. Note that a slot already holding our selector
  yields our image, not Meta's — the SD-card copies above are the known stock ones on the dev PC.
  The development notes keep the current image hashes, the staged selector image and the
  step-by-step restore from `steamos-userdata-20261228.tar.zst` on the SD card.
