# Installer

Installs SteamOS on an Oculus Quest from a Windows or Linux PC (a Mac too, never tried on one), and brings updates to a headset that cannot take them
by itself. Nothing from Meta or Valve is ever in this repository or in a release: the headset
downloads their parts from their owners' servers, every one checked against a hash pinned in
[`sources.json`](sources.json). How the installed system is laid out, updated and brought back:
[docs/updates.md](../docs/updates.md).

## What the user does

Everything goes through [the PC app](../docs/app.md), one file from the GitHub releases for Windows, Linux or macOS
(macOS never tried on a real Mac). The installer is in testing: it is not public yet.

1. **Install:** the checks (an Oculus Quest, 30 % of battery, an unlocked bootloader, 300 MB on the PC, the
   internet), a backup if the user wants one, Meta's last system if the headset has an older one than v50 (by Meta's own updater: it brings
   the controllers' and the sensors' firmware, which SteamOS never writes; [docs/meta-update.md](../docs/meta-update.md)), then the
   warning: the headset will be erased. Then nothing more to do until the headset starts SteamOS. An installation that was cut goes on
   from where it was.
2. **Later:** the headset updates itself, from Steam's settings; the app can do it too, repair SteamOS, go back to the version
   before, keep SteamOS in a file and put it back, or bring Horizon OS back (the backup, or as new).

## Design (2026-12-22)

### What was wrong

The first installer built the system on a **disk on the PC**: a 64 GB sparse file, served to the headset over USB as a
network block device, then took the finished image back to the PC and flashed it. Reported by the project's owner: 60 GB
used on the PC, up to 140 GB. Measured with that very code in WSL (its scratch disk a sparse file mounted with `discard`,
as the headset did):

| | |
| --- | --- |
| the scratch disk at its largest (packages being installed, the other downloads waiting) | 17.2 GB |
| the scratch disk at the end, plus the image that comes back | 11.7 + 10.0 GB |
| downloaded | 8.4 GB |

That is with everything working. The ways from there to 60 and 140 GB, found but not traced to a given PC:

- a sparse file is only sparse where the file system can do it: anywhere else (FAT, exFAT) the 64 GB are taken at once
  (measured on Windows with the app's own code: a 2 GB file, just opened, took 2 GB);
- the scratch disk was kept after a failed attempt, to go on from it; a second attempt on another drive made a second one:
  64 + 64 + the 10 GB image is 138 GB;
- little was given back: what the build deleted *inside* the image it was making could not be (Meta's ext4 refuses to punch
  holes, `fs/ext4/inode.c` b/28760453), and NTFS gives nothing back for a piece smaller than 64 KB (measured: half of
  128 MB trimmed by 16 KB pieces freed nothing);
- built by hand in WSL (the other documented way), everything lands in WSL's virtual disk, which never shrinks.

An update would have needed the same again, and `/home` with it.

### What it is now

**The headset installs itself, in place.** `fastboot boot` loads a micro Linux (our kernel and Alpine, 35 MB, in RAM only),
which formats `userdata` and installs straight into it. The PC gives power, a way to the internet, and flashes the boot
image at the end.

- **One component at a time, nothing kept:** download, check, put in place, delete. Of the big images only the parts that
  are needed are ever downloaded, and they never touch the storage as an image: the Steam Frame's 10 GiB root (btrfs) and
  Meta's two OTAs (ext4 inside an A/B payload) are read **piece by piece from their servers**
  ([`q1net.py`](q1net.py) `Pieces`), each piece checked against its hash before a byte of it is used.
- **What is trusted:** the pins in `sources.json`. The Frame's bundle is pinned, its index holds each chunk's hash; the
  sha256 of the OTAs' metadata is pinned, it holds each operation's hash (computed once from the whole OTAs, themselves
  checked against their pinned hash); Holo's package databases are pinned, they hold each package's hash. A whole file is
  downloaded under another name and gets its own once its hash is right. Only Steam's client is not pinned: it is Valve's
  current one, checked against Valve's manifest over HTTPS, and it updates itself anyway.
- **Interruptions:** each component is recorded when it is done and on the disk; the next run goes on after it, and inside
  one after the last file or download (HTTP ranges), also when the release was replaced since (2026-12-24, issue #171:
  [docs/updates.md](../docs/updates.md), "A release that is replaced meanwhile"). `userdata` is formatted again only when it holds no install in progress.
- **Boot partitions last:** they are flashed by the PC once the system is complete. Until then a failed install leaves a
  headset whose bootloader works: run the app again.
- **Never touched:** the boot chain and firmware (`xbl`, `abl`, `tz`, `rpm`, `hyp`, `pmic`, `keymaster`, `cmnlib*`,
  `devcfg`, `ovrtz`, `modem`, `bluetooth`...) and the per-device data (`persist`, `private` = the calibration the tracking
  reads, `vision` = Meta's tracking maps, `misc`, `frp`, `devinfo`): none of them is in the OTA or can be rebuilt.
  Written: `userdata`, `boot_a`, `boot_b`; `system_a`/`system_b` erased; the slot in use stays the active one (until
  2026-12-24 it was always `a`: after an update by Meta's updater, that one may hold an older boot chain).

### Measured (2026-12-22, WSL 2, a file the size of the 64 GB model's userdata)

The app's own code on Windows (its tunnels), against the agent in the micro Linux's root (Alpine arm64 through qemu-user):

| | Before | Now |
| --- | --- | --- |
| PC: storage while installing | 22 GB at best, 60-140 GB reported | 56 MB (installer and boot images), and the app itself (a 20 MB exe, adb and fastboot, the window's data) |
| PC: storage for an update | the same again | the same 56 MB, or nothing (over Wi-Fi) |
| Downloaded by an install | 8.4 GB | 2.9 GB: Holo 385 MB, packages 1065, SteamVR 592, Steam 565, Meta 229, hands 67, ours 35 |
| Headset: storage at the end of an install | 9.0 GB | 8.7 GB, 2.1 GB of it Steam in `/home` |
| Headset: most storage in use during the install | - | 8.75 GB |
| Memory of the installer's process | - | 210 MB at most, with qemu-user's own |

**How long it takes, on a Quest 1** (2026-12-22): the whole install run by the headset itself, into a file on its own storage, from
a running SteamOS with SteamVR and Steam stopped, over Wi-Fi: **6 min 20 s**, of which 2.9 GB of downloads. `image_tests.py static`
passes on it (but for the size of that test file).

| Component | Time | Downloaded |
| --- | ---: | ---: |
| Holo | 22 s | 385 MB |
| packages (569) | 157 s | 1065 MB |
| SteamVR and the rest of the Frame's | 84 s | 592 MB |
| Steam | 49 s | 565 MB |
| Meta's system | 21 s | 229 MB |
| hand tracking | 8 s | 67 MB |
| ours | 33 s | (35 MB, here from a folder) |

An update of our scripts and boot image, the same way: **34 s**. On a slower internet connection the downloads decide: 2.9 GB are
8 minutes at 50 Mbit/s, 40 at 10. To come with the app: the start of the micro Linux and the flash of the boot images, about a
minute. Not measured: the downloads through the app's tunnels over USB.

An update that only changes our scripts and boot image, under emulation: 35 MB downloaded, 170 MB more on the headset, 2 min 15 s.

## The parts

| File | What |
| --- | --- |
| [`update.py`](update.py) | `fresh` (format and install), `install` (update), `check`, `status`, `rollback`...: also the headset's `quest1-update` |
| [`parts.py`](parts.py) | the components: what each one is made of and how it is put in place |
| [`sysroot.py`](sysroot.py) | versions side by side: hard links, overlays, the isolated chroot, what is carried over |
| [`bootimg.py`](bootimg.py) | the boot partitions, for updates |
| [`q1net.py`](q1net.py), [`treecopy.py`](treecopy.py) | checked, resumable downloads; files out of an image in the order they lie in it |
| [`frame_ota.py`](frame_ota.py), [`btrfsread.py`](btrfsread.py) | the Steam Frame's update (RAUC bundle, casync chunks) and its btrfs, read in Python |
| [`payload.py`](payload.py), [`ext4read.py`](ext4read.py) | Meta's OTAs (A/B payload) and their ext4, read in Python |
| [`micro-init`](micro-init), [`agent.py`](agent.py) | the micro Linux's init, and the small web server the app drives |
| [`remote.py`](remote.py) | the PC's side without the app (Linux, WSL, tests) |
| [`sources.json`](sources.json), [`meta-exclude.txt`](meta-exclude.txt), [`slim.txt`](slim.txt) | what is downloaded, with its hashes; what is left out of Meta's system and of Holo's packages |

| Component | From | How |
| --- | --- | --- |
| `holo` | `system.rootfs.zst`, SteamOS Holo core aarch64, Valve's public package server | unpacked (first install only) |
| `pkgs` | Holo's pacman repositories, same server: [`device/packages.txt`](../device/packages.txt) and dependencies | pacman says what it needs, offline install in a chroot |
| `frame` | the Steam Frame's public update server: `/opt/steamvr` (SteamVR has no other public arm64 download: app 250820's public depots are x86), the GTK 2 libraries `steamui.so` needs (gone from Holo and Arch ARM), the desktop's look (`steamdeck-kde-presets`) | copied out of the 10 GiB root, without the Frame's own HMD driver |
| `steam` | Valve's client CDN, channel `steam_client_linuxarm64` | the zips, unpacked as the client does (first install only) |
| `meta` | Meta's last Quest 1 OTA, `system` without what native Holo never uses, and `modem`. Bit-identical to a headset on that build | copied out of the OTA; mounted by `device/holo-android-blobs.sh` |
| `hands` | Meta's Quest 2 OTA of v72: the tracking engine and the hand models; the models converted for the Quest 1 | copied out of the OTA |
| `ours` | the last release ([docs/updates.md](../docs/updates.md)): our arm64 binaries ([`tools/build-native.sh`](../tools/build-native.sh)) and source tree | unpacked, then `device/native-setup.sh`, `holo-steamvr.sh`, [`install-image.sh`](../device/install-image.sh) in a chroot |

The scripts run in a chroot with its own processes, mounts, network and `/dev`, `/proc/sys` and `/sys` read-only
(`sysroot.py` `ENTER`): during an update they run on a headset in use, and several of them reload udev, sysctl or a service.

## On the wire

The headset is `192.168.77.1` on the USB network, the agent listens on port 8077 (its commands are in
[`agent.py`](agent.py)). It has no way out of its own, and the PC must not have to accept connections (firewall prompts):
the PC keeps a few connections open **to** the agent, and each one carries one of the headset's downloads. On the headset
the panels stay off; the power LED blinks white and purple while it works, then stays green or red.

Lines for the app and Steam in the job's output: `@plan {"steps": {component: bytes}}`,
`@step {"step", "status": "start"|"done"}` (`copy`: our own files at an install, before the plan, or the version in use at an update; the components; `finish`), `@progress {"step", "done", "total"}`,
`@result {"id", "commit", "slot", "boot"}`, `@error {"message"}`.

Since 2026-12-22 a request that names a web page as its origin is refused (403): any page open in the PC's browser could have
posted `/install` with the wipe accepted. Since 2026-12-24 that holds for every request: a plain `<img>` names no origin, and could take
a tunnel or start a "copy" that holds the work up. What gives a browser away is the languages it always says (`Accept-Language`), and a
`Host` that is a name instead of an address (a page whose own name was made to lead to the headset). `curl` works as before. A tunnel that does not answer within 45 s is dropped: after the cable was pulled and
put back, the downloads waited for ever on the ones from before.

Each tunnel is two connections on the PC, and macOS lets an app have 256 files and connections open. On a Mac an installation stopped at
SteamVR's download with "502 Unreachable", then "503 No tunnel from the PC" until its end (2026-12-27, 0.1.1). Played again on Linux with that
limit: each tunnel took four files, and one whose headset side had ended kept them as long as the server did not close its own, so 254 were
open after 50 downloads, no tunnel came any more and nothing said why. Now a tunnel takes two, both are closed as the headset closes (12 files
after 200 downloads), the app asks the system for 8192 as it starts, and what keeps a tunnel from coming is in its log (`app/src/engine/agent.rs`).

A server's addresses are asked side by side, IPv6 and IPv4 in turn, 0.3 s apart, and the first that answers is taken (2026-12-30, #301). They were asked one by one,
15 s each, and the headset gives a download up after 20 s without a byte: on a network whose IPv6 leads nowhere, `holo.tar.zst`, whose server has two IPv6 addresses
before its IPv4 ones, timed out at every try, while GitHub, which has none, answered. With IPv6 turned off in their Windows, the reporter's installation went on.

## Beside Horizon OS

The dual-boot path (issue #72) keeps Horizon OS's userdata intact and puts SteamOS in
`/data/steamos/holo.img`:

```sh
python3 installer/remote.py install --beside --size 24            # keep Horizon OS; flash the selector to boot slots
python3 installer/remote.py install --accept-wipe --replace        # deliberately switch to SteamOS only
```

`installer/update.py fresh --beside --top MOUNTED_USERDATA --size 24` does the same without the PC. A dual-boot
headset is refused by the ordinary `--accept-wipe` path, by `POST /stock` and by backup/restore; changing it
deliberately to SteamOS only uses `--accept-wipe --replace` (which formats userdata and loses Horizon OS data).
The boot selector is in `initrd/init` (`q1bootmenu`); this path has been booted on the development headset
(see `docs/dual-boot.md`, 2026-12-31). The PC app offers both install types and a switch from dual-boot to
SteamOS only (`install-type` on the confirmation page, `change-type` in Help).

## By hand (Linux, WSL)

```sh
fastboot boot installer.img                       # the release's, or tools/build-boot.sh installer
python3 installer/remote.py status
python3 installer/remote.py install --accept-wipe # wipes the headset; ends with boot.img
fastboot reboot bootloader                        # (power + volume down)
fastboot flash boot_a boot.img && fastboot flash boot_b boot.img
fastboot erase system_a && fastboot erase system_b && fastboot set_active a && fastboot reboot   # the slot in use: fastboot getvar current-slot
```

Without a headset, into a file, as root (an x86 PC needs qemu-user binfmt for aarch64; `unshare`, GNU tar, zstd,
e2fsprogs), which is also what the full image check does on GitHub ([tools/ci](../tools/ci/README.md)):

```sh
truncate -s 56092471296 userdata.raw && LOOP=$(losetup -f --show userdata.raw)
python3 installer/update.py fresh --device $LOOP --accept-wipe [--tree . --prebuilt DIR --commit $(git rev-parse HEAD)]
python3 installer/update.py install --device $LOOP --tree NEXT --prebuilt DIR --commit ... --parts DIR   # an update
```

`--tree` and `--prebuilt` take our sources and binaries from folders (`tools/build-native.sh`, `tools/build-boot.sh`)
instead of the published ones.

**Back to stock:** the OTA's `boot.img` and `system.img` to both slots, `userdata` wiped; the headset boots Meta's OS and can
update itself. The headset does it itself from the micro Linux (`POST /stock`, `blocks.py stock`): Meta's `fstab.monterey` has
`formattable` for `/data`, so Android formats a `userdata` that starts with zeros.

**A backup** (2026-12-23, issue #162): `blocks.py` gives the PC what an installation changes (`boot_a/b`, `system_a/b`, `userdata`'s
blocks in use, the active slot) in pieces of 4 MB, and takes them back, each read again from the storage after it was written. The
PC keeps them in one file (`app/src/engine/backup.rs`), each piece with its hash. Checked with files in place of the partitions, by
the tests and with the app's own engine against the real agent: the same images, a clean `e2fsck`, the same files; and on a headset,
whose Android opened its encrypted data again after two wipes ("the whole life of a headset", below). A restore that was cut in the
middle was started again from its beginning.

**A backup of SteamOS** (2026-12-24, issue #173) goes the same way ([docs/app.md](../docs/app.md#backups-of-steamos-2026-12-24-issue-173)):
the app asks `/info` what is there, then takes `boot_a`, `boot_b` and `userdata`. `blocks.py` reads the file system that `update.py` makes
(`MKFS`: 64bit and flex_bg, no checksums, no meta_bg); of the swap file only the first block travels. A look at the headset (`update.py`,
`looked_at`) mounts it read-only since then: for writing, it changed the superblock at each start of the installer, and a copy that was cut
could not go on. `tests/test_installer_blocks.py` copies such a storage, an unclean one too, puts it back on another and compares.

## Releases

Everything of ours that an install downloads is in a GitHub release, made by the release button out of a tested version: how, and
what is in it: [docs/updates.md](../docs/updates.md), "From a push to a headset". The PC app for Windows, Linux and
macOS is attached to it. By hand, without GitHub: `tools/build-boot.sh` (kernel, image, installer) and `tools/build-native.sh` in a Holo
aarch64 root, then `tools/ci/releases.py pack DIR OUT`, and `--base` to install from OUT.

## History: the first installs (2026-11)

These notes are about the first installer (`prepare.py`, `build_image.py`, replaced on 2026-12-22); what they found in the
`device/` scripts still holds.

Written from the scripts and docs only, the development headset being unplugged (2026-11-04): the
`holo-android-blobs` and `fakelogd` units, the `steamos` user's groups (`device/install-image.sh`), the
SteamVR driver registration (`openvrpaths.vrpath`), the libhybris commit and Monado's CMake options
(`tools/build-native.sh`), the vrcompositor Vulkan shim (built as Steam's), the bionic stubs `q1trackd` and
`libq1camtap.so` link against, the Meta exclusions, the micro Linux on the 4.4 kernel (Alpine's musl).

2026-11-21, the first full install by someone else (WSL build, then the flash): every step went through and
SteamOS booted, but `holo-android-blobs` stopped at `mount: /system: mount point does not exist`, so Monado and
SteamVR never started. The development image was made by hand from Android (`device/enter.sh`), and a few things
it got that way were never in a script. Found by reading the scripts, fixed, not yet run on a fresh install:
- the `/system` mount point and the `/vendor -> /system/vendor` link (libhybris and Android's linker look in
  `/vendor/lib64` first): made by `device/holo-android-blobs.sh` at boot;
- `/etc/quest1-tracking` = `meta` (Meta's 6DoF tracking and the controllers; Monado falls back to its 3DoF IMU
  without it): written by `device/install-image.sh`;
- `libxcomposite` in `tools/native-deps.txt` (`q1apps` links it): `build-native.sh` stopped there.

The `prebuilt` branch was not published yet, which is why that build went through `build-native.sh` itself.

Second run the same day, with those fixes: the Android parts, Monado, SteamVR, Steam, Bluetooth and the battery
service all started. Left, fixed since (not run again yet):
- `q1trackd` stopped at `cannot locate symbol "sqrtf"`: `build-native.sh` linked the bionic tools against stubs
  of `libc.so`/`libdl.so` only, so the math functions were looked for in bionic's libc. It now makes a `libm.so`
  stub too (cross-checked in WSL: `q1trackd` needs `libm.so`, the libc stub has no math function left);
- `q1handsd` needs Meta's `VrDriver.apk` (21.5 MB, its runtime library gives the hand skeleton), which the
  `./system/priv-app` exclusion took out: `build_image.py` puts it back, as it does the charging sound;
- Steam, with no network yet, stopped at "Steam needs to be online to update" and restarted every ~7 s. The
  Frame starts its client with `-skipinitialbootstrap` (its preinstalled client has no install record either:
  `package/` holds only `beta`); `steam.service` now does too, so the first-boot setup (Wi-Fi, login) runs
  offline. The flag also kept Steam from installing the client updates it downloads: since 2026-12-17 `steam-q1` leaves
  it out when one is ready (`device/q1-steam-update.sh`, docs/frame-mode.md);
- `quest1-vrsession` failed once with "HMD not found" (OpenVR 108: `vrcmd --waitforquit` started 8 s after SteamVR,
  before the driver had a headset, most likely because of the tracking above) and, with `Restart=no`, never came
  back. It now restarts on failure every 10 s (`vrcmd` exits non-zero when its init fails, 253 checked).

Third run (user's note): Steam started offline, but on its login screen, without the Frame's first-boot setup
(language, Wi-Fi, time zone). Steam shows that setup only on a "factory image", one with
`/etc/steamos-oobe-image` (libtier0's `Plat_IsSteamOS3FactoryImage`), as the Frame ships; elsewhere a client with
no account counts the setup as done. `install-image.sh` now creates the file on a fresh image, and
`q1-oobe-done` (`holo-steam-session.sh`) removes it once Steam has written `"CompletedOOBEStage1" "1"` to its
registry (at the setup's end, before the reboot Steam then asks for; on the Frame the day-one update removes it).
Checked on the development headset (2026-11-29): with the file, Steam opened the Frame setup (controllers,
language, time zone, network, update), wrote the key at its end and asked for the reboot (held back for the test);
`q1-oobe-done` then removed the file, and the next start showed the setup's second part (the controllers page
again, one click), then the login and the library (`"CompletedOOBE" "1"` written then).
The language list showed boxes for Chinese, Japanese and Korean: `noto-fonts-cjk` is now in `device/packages.txt`
(the Frame has it too).

The logs switch (2026-12-18, issue #116, checked only on the development headset): every install is with logs on
since 2026-12-23 (`log=on` in `/etc/quest1/log.conf`, no `zz-quest1-log.conf` drop-in, `q1-log.path` enabled);
`--logs off` should leave `log=off` and the drop-ins in place, so that the first boot already keeps the services out of
the journal. The app asks for them on (`app/src/engine/work.rs`).

### 2026-12-22: a headset starts what the installer makes

The first start of a system made by this installer on a Quest 1, without flashing or wiping anything: the published test version
(d64f0df) installed into a file on the development headset's storage, then started from there.

- **The install**, by the headset, over Wi-Fi, Steam and SteamVR stopped: 7 min 20 s, no step by hand.
- **First start:** 1 min 28 s (the swap file's 4 GB written on the way), no unit failed. Meta's parts come from the system's own
  copy (`/usr/lib/quest1/meta`), not from the headset's Android partitions. Monado, SteamVR, Steam up; 71 fps; 5000 of 5000 head
  samples with a position; the passthrough, and in it the Frame's setup assistant, on its controllers page, with the right
  controller connected and shown.
- **Wi-Fi** (a connection file put there by hand, not through the assistant): connected; `quest1-update check` answered. Steam
  updated itself and started again.
- **Second start:** 38 s, no unit failed; sound output, microphone and battery there.
- **Found:** the clock began on the day systemd was built, in July, and every secure connection failed for ~30 s after the Wi-Fi
  came. `install-image.sh` now leaves `/usr/lib/clock-epoch`, from which systemd starts it (checked: the second start). Steam's
  client crashed once in Valve's `libaudio.so` during the first start and came back by itself (issue #24).

**Not covered:** the flash of the boot partitions and the start by the headset's own bootloader (`fastboot boot` was used), the
micro Linux and the app, the setup assistant beyond its first page, Steam's login, a stream, an update of that system.

To do it again: `truncate -s 24G /data/steamos/fresh.img` on the headset (`/userdata/steamos` from SteamOS), `update.py fresh --device
$(losetup -f --show ...)`, then `fastboot boot` of an image made by `tools/build-boot.sh image` from a copy of the tree whose
`initrd/init` says `fresh.img` instead of `holo.img`. 9 GB of storage; the system in use is not touched. An ssh key goes into its
`/root/.ssh` before the start.

### 2026-12-23: the whole life of a headset, with the app

The app on a Windows 11 PC, the development headset (64 GB) on a USB 2 port, its bootloader unlocked, nothing done by hand but the
clicks. The first time that a system of this installer starts from the headset's own bootloader.

| | Time | |
| --- | ---: | --- |
| Backup | 18 min, checked in 2 | 41 GB read at 40-45 MB/s (the cable's limit), a file of 17.3 GB |
| Installation (test version 20e3696) | 20 min 24 s | 2.9 GB downloaded through the PC; SteamVR's step took 638 s of it (below) |
| First start | 88 s | no failed unit, 71.3 fps, 4995 of 4995 head samples with a position, the Frame's setup assistant in VR |
| Update, made in the running system | 45 s | boot image written to the slot in use, new kernel started, kept after its 2 minutes on trial |
| Back to the version before | 43 s | |
| Repair | 3 min 6 s | |
| The backup put back | 24 min | 38 GB written at 30 MB/s, the same cable's limit in that direction, after 43 s to check the file. Android started, opened its encrypted storage (`sys.user.0.ce_available` is true, `/sdcard` as it was) and still accepted the PC's adb key |
| Back to Horizon OS as new | 75 s of writing | both images' hashes are Meta's; its start was not looked at (no adb on a new Horizon OS: it takes a person) |

- **The repair** was given a system with a program deleted (konsole), one emptied (`bluetoothctl`) and a file of SteamVR's gone, and
  a file in `/home`. The first run left konsole missing: `pacman -Qkk` writes its warnings to stderr and its summaries, buffered, to
  stdout, and in one pipe a warning can stand in the middle of a line (`harfbuzz: 68 total filewarning: konsole: ...`), where it was
  not looked for. The second run found it, and nothing else; the user's file was kept.
- **SteamVR's step** took 638 s, against 84 s on 2026-12-22. It reads 36000 small pieces, and Valve's server takes up to 0.8 s for one
  that nobody asked for lately (`X-Cache: TCP_MISS`); the same pieces asked for again came at 18 to 26 MB/s through the same cable
  and the same proxy. 64 connections and 256 pieces asked for ahead, in place of 16 and 64, bring a piece every 4.7 ms instead of
  33.7 (128 connections: 45 ms). The second installation did the step in **46 s** (some of the pieces were still at hand there).
- **The second installation**, with that, 16 connections for Holo's packages in place of 6 (the server gives about 1 MB/s to each) and
  Steam's packages downloaded while the one before is unpacked: **8 min 24 s**, 2 of them lost to two connections that went silent
  (one in the first installation); a silent connection is given up after 20 s now, not 120. Why they go silent is not known: 3200
  downloads through the same code to WSL had none. No failed unit, 500 of 500 samples with a position, hands and Android's tracking up.
- **Found by the first start:** `q1handsd` and `q1trackd` of the prebuilt archive did not start (no hands, no tracking of Android's
  own): gcc 15 calls `__aarch64_ldadd4_rel` for atomics, which Meta's bionic does not have. `-mno-outline-atomics`, and
  `tools/build-native.sh` now stops when a bionic program needs a symbol of that kind.

**2026-12-23, by the owner, a second time**, a version built on the PC: 7 min 42 s from the click to the last page. Its first start had no left
controller, no hand and no answer to the app, a second start had them all: three faults that only a first start shows, corrected the same
day (docs/controllers-native.md, "Announced once its calibration is there", docs/hand-tracking.md, docs/pc-access.md). **Check a first start, not
only an installation.** To replay one without installing: stop the tracking, remove `/data/oculus`, `/data/vendor`, `/data/misc/tracking`,
`/data/quest1` and `/etc/systemd/system/android-trackingservice.service.d/hands-v72.conf`, restart.

**2026-12-23, by the owner, a third time**, with those corrected: 9 min 4 s, the app and the headset paired within 31 s of its first
start. Both controllers and the hands were there. Two more faults of a first start: the floor half a metre too low for someone on a
chair (docs/boundary.md), and in Steam's welcome a picture drawn wrong in every way at 32 fps (docs/performance.md, "A first start with
everything drawn wrong"). Corrected the same evening, then put on that headset as an update over the USB cable from the app's own
code: 39 s, no boot image written, kept after its two minutes on trial, started once as a first start and once as usual.

**2026-12-23, a fourth time**, by the app's own code with nobody at the PC, which gave the headset the version built there itself: 7 min 27 s.
First start: both controllers, the hands, Steam started once, no failed unit, nothing crashed. `systemd-hwdb-update` took 14 s of it,
for a database the packages already hold: Holo's own copy in `/etc` is removed at the installation now (a first start replayed: the
tracking ready at 12 s instead of 32). Eight starts of SteamVR and Steam in the welcome after it, panels on: 70 to 72 fps each time, Steam
started once, nothing crashed.

**2026-12-26, a first start replayed** on version 9db4788, for a tester whose panels went black after the logo (#214): room, map, calibration, play area
and SteamVR's settings put aside, panels on. Tracking with a position at 14 s, first picture at 27.7 s, 72 fps, no failed unit, nothing crashed: what a
new headset lacks is not what made theirs black. (`q1trackd` has to be stopped too before a room is put back by hand: running, it takes the anchors'
file for another map's and deletes it.)

**2026-12-23, by the owner:** SteamOS installed with the app on Windows 11 in 8 min 22 s, then the whole first setup gone through,
the phone sign-in over Bluetooth included, and Steam Link VR worked.

**2026-12-27, errno 95 at every Resume** (a user's interrupted install): `ours`, the first component written through an overlay,
failed at `mkdir etc/quest1`. Meta's Android starts on a half made install when the headset restarts (its boot image is only
replaced at the end), and labels userdata (`security.selinux`). Our kernel has SELinux without a policy: it refuses to write a label with
errno 95, so its overlay cannot copy a labelled `etc` up. Seen on the development headset with a small ext4 image: the same mkdir
through an overlay passes over a folder without a label and fails with errno 95 over a labelled one. That Android had started on the user's
headset is concluded from it, not seen. The virtual machine's kernel does not show it: it writes labels.
The installer image's `update.py` now formats a half made install that carries a label, and begins again: the downloads are lost, nothing
else was there. The image is the chosen version's own, so an installation of 0.1.1 does not have this. "Factory Reset" in the bootloader's menu
(power and volume down) and a new install get through there.

**2026-12-29, the same with a whole install:** a second report of errno 95 (0.1.1) matches the above: its log shows the headset in Android
before an interrupted install was gone on with. Reading the code showed one case left. When the install ended on the headset and its boot
image was never written (the cable or the flashing failed), Android starts and labels it too, and the app, which saw "steamos", wrote the
boot image alone: that system would start, and every update would stop at the same place. `update.py`'s `look` now says "partial" for a
labelled file system whose version no system of ours has started (`quest1/started`), so it is installed again. One that has run stays
"steamos": nothing offers to erase what the user did. Checked with a test on a loop device; not seen on a headset.

## The app

[`app/`](../app/README.md): Rust, a window on Windows, Linux and macOS (the macOS build, made in CI, was never tried on a Mac), a command line on Linux ([docs/app.md](../docs/app.md)). Its
sequence is the one of [`remote.py`](remote.py), plus the checks, the backup and the flash. It replaced a first app in Go on
2026-12-23.

## Notes moved from the to-do list (2026-12-05)

The entries of docs/todo.md for this area as they stood on 2026-12-05, kept here for their history; what was
left moved to the GitHub issues on 2026-12-15.

- The installer app (app/, installer/); later a Linux version that builds the image on the PC.
  - 2026-11-21, first full install by someone else, following AGENTS.md section 5: every build step and the flash
    went through, SteamOS booted, but `holo-android-blobs` failed (no `/system` mount point), so Monado and SteamVR
    never started. Fixed with the other things only the development headset had (`/vendor`, Meta's tracking by
    default, `libxcomposite` in the build deps). A second run got Monado, SteamVR and Steam up; then q1trackd
    (libm), q1handsd (VrDriver.apk) and Steam offline (`-skipinitialbootstrap`) were fixed: installer/README.md,
    "To check on the headset". To see on a fresh install: tracking, controllers, the Frame setup connecting the
    Wi-Fi with no network at first (the factory-image file, 2026-11-29), Steam's login, quest1-vrsession's "HMD not found". (`-skipinitialbootstrap` on the development headset,
    2026-11-29: Steam starts as before and its background loop still checks Valve's CDN for client updates.)
  - The `prebuilt` branch the installer downloads our binaries from (installer/sources.json): built and committed
    locally on 2026-11-29 (tools/publish-prebuilt.sh), to be pushed by the user (`git push --force <remote>
    prebuilt`; now the job of the workflow); the installer's default path failed until it was pushed (the
    workflow publishes it since 2026-12-15). Then: a whole install from the defaults.
- While the headset's install system (the small Linux that builds the image on the headset) is building, the
  power LED blinks white <-> purple.
