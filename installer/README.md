# Installer (design, work in progress)

A Windows app installs SteamOS on a Quest 1 from start to finish, and later updates it. Nothing from Meta or
Valve is ever in this repository or in a release: the app downloads everything on the user's machine, from its
owner's server, into `%TEMP%\quest1-steamos`, and deletes that folder when it is done.

## What the user does

1. Downloads `Quest1-SteamOS.exe` (about 20 MB, adb and fastboot included) from the GitHub releases and runs it.
2. **Welcome page:** what the app does, what is needed (a Quest 1 on Android with developer mode and USB
   debugging, an **unlocked bootloader** (how to unlock it), a USB cable, ~30 GB free on the PC: the scratch disk
   (~20 GB at most) and the image; when the system drive lacks it, the user picks another drive (a drive list,
   no folder: `X:\TEMP-STEAMOS-QUEST1`, else `%TEMP%\quest1-steamos`), deleted at the end (checked before
   anything starts), a charged headset), and a "Start" button.
3. **Checks** (the user plugs the headset in):
   - `adb`: a Quest 1 (`ro.product.device` = `monterey`) on Meta's last build `49845030443200410` (the
     bundled tracking stack comes from that build's OTA and must match the headset's firmware partitions,
     which are not flashed); battery level.
   - `adb reboot bootloader`, then `fastboot getvar unlocked` / `oem device-info`: bootloader unlocked,
     current slot, partition table as expected (sizes of `userdata`, `boot_a`/`boot_b`...).
   - `fastboot reboot` back to Android (the bootloader times out if left waiting).
   - Anything wrong: the page says what and how to fix it, and stops there.
4. **Warning page:** the headset will be wiped, Android and all its data are gone (how to go back to stock
   is explained). The user has to accept.
5. **Install, A to Z, no further action:** download, build on the headset, flash, first boot.
6. Done: the headset boots SteamOS; `%TEMP%\quest1-steamos` is deleted.

The app bundles `adb.exe`/`fastboot.exe` (Google's platform-tools, as scrcpy does) and uses them, not the
user's own. It needs no WSL and no other tool on the PC.

## How it works (no WSL)

Windows cannot write an ext4 file system with Linux permissions, owners, symlinks and file capabilities,
and the Holo rootfs is a `tar.zst`. So **the headset builds the image, the PC flashes it**: the app
`fastboot boot`s a micro Linux (our kernel + an installer initramfs, in RAM only, nothing flashed), which
brings up the USB network the project already uses (`192.168.77.1`, NCM/RNDIS; Windows has the drivers).
The micro Linux downloads everything itself (`prepare.py`, through tunnels the app opens to it: the PC
only makes outgoing connections, so no firewall prompt) and builds the system image with real tools (GNU tar
with xattrs, zstd, e2fsprogs; the Frame image's btrfs is read by [`btrfsread.py`](btrfsread.py)). It works on a disk that is a file on the PC: a sparse file the app
serves as a network block device (NBD) through one of the same tunnels, formatted and mounted by the headset
with `discard` (what the build deletes is given back on the PC). **The headset's storage is never written
before the final flash**, whatever its size (64 or 128 GB) and content, which also keeps later updates and a
dual boot possible. The sparse image is streamed back to the PC, the app reboots the headset to its bootloader
and flashes everything with fastboot. All partition writes are plain fastboot
flashes from the PC, and the PC keeps the finished image: re-flashing or repairing needs no rebuild.
(Recovery "sideload" cannot be used: it only takes OTA packages signed by Meta.)

1. **Download**, on the headset (or on a PC for development: [`prepare.py`](prepare.py), tested 2026-11-04, sources pinned in
   [`sources.json`](sources.json), every file checked against a hash):

   | What | From | Status |
   | --- | --- | --- |
   | Our files | this repository's source tree (a zip of the branch, not a release): scripts, configs; our arm64 binaries, the boot and installer images from its `prebuilt` branch, built and pushed by [`.github/workflows/prebuilt.yml`](../.github/workflows/prebuilt.yml) ([`tools/build-native.sh`](../tools/build-native.sh), [`tools/build-boot.sh`](../tools/build-boot.sh)) | scripts work; binaries: CI, first run pending |
   | Holo packages | Holo's pacman repositories (public, the rootfs's snapshot): [`device/packages.txt`](../device/packages.txt) + dependencies, resolved like pacman does, each file checked against the repository database | works: 367 packages, 434 MB (temporary list, it will change) |
   | SteamOS Holo core aarch64 | `holo-packages.steamos.cloud` (public), `system.rootfs.zst` (tar.zst), 385 MB | works |
   | Steam client arm64 | Valve's client CDN, channel `steam_client_linuxarm64` (public): 35 zips, ~1 GB, staged as they are (the build unpacks them) | works |
   | SteamVR arm64, GTK 2 | **the Steam Frame's recovery image** (alternative source, SteamVR 2.17.10), public: `steamframe-oobe-repair-20260922.5153644-0.3.0.img.bz2` on Valve's image server (linked from store.steampowered.com/steamos/download/?ver=steamframe), 4.07 GB. It ships `/opt/steamvr` (where the development headset's SteamVR comes from) and the GTK 2 libraries `steamui.so` needs (gone from Holo and Arch ARM). SteamVR has no other public arm64 download (app 250820's public depots are x86) | works: a GPT disk (512-byte sectors: esp, efi-A, rootfs-A, var-A, home); the build cuts `rootfs-A` (btrfs) out of the bz2 stream and copies from it. **Default source, `"frame_source": "ota"` in `sources.json` (the default now; `prepare.py --frame-source recovery` or `"frame_source": "recovery"` selects the 0.3.0 recovery image, SteamVR 2.17.10)**: Valve's public Steam Frame *update server* (`steamdeck-images.steamos.cloud/vr/<buildid>/`), newer than the recovery image (build 20261113.6134720 = version 0.5.9, SteamVR 2.19.3) and smaller to download (~3.65 GiB instead of ~7 GB). It has no full image, only a RAUC bundle (`.raucb`, a squashfs with the casync index `rootfs.img.caibx` and `manifest.raucm`) and a casync chunk store (`chunks.castr/<4 hex>/<id>.cacnk`, zstd, id = SHA-512/256 of the uncompressed chunk). `prepare.py` (standard library only, it cannot decompress zstd) downloads the bundle (pinned sha256) and every chunk of the build's `.chunks_details.json` (16 threads, retried, resumable, kept in `dl/frame-ota/`) into `stage/frame/`; the build ([`frame_ota.py`](frame_ota.py): squashfs and casync index read in Python, zstd through libzstd) rebuilds the 10 GiB rootfs as a sparse file, checking every chunk's hash, then the whole image against `manifest.raucm` and the `rootfs_sha256` pinned in `sources.json`, and reads it with `btrfsread.py` like the cut `rootfs-A` |
   | Meta's tracking stack, GPU driver, firmware | Meta's last Quest 1 OTA (`q1_49845030443200410.zip`, files.cocaine.trade): `system`, `modem` (+ `boot` to restore stock) from its `payload.bin` | works: all three are **bit-identical** to a dump of a headset on that build |
   | Hand tracking v72 | Meta's Quest 2 OTA of v72 (`q2_51272100125100150.zip`, same server, 1.07 GB, `sources.json` `hands_v72`): `system_ext` and `system` out of its `payload.bin` for a while, then only the tracking engine (`/lib64/libtrackingengines.so`, 39 MB, its sha256 pinned) and the hand models (`/system/etc/handtracking`, 33 files, 33 MB) out of them with [`ext4read.py`](ext4read.py) (ext4 in Python: `prepare.py` runs on Windows too) into `stage/hands/` with a `manifest.json` of their hashes | works (2026-12-05, on the PC: 34 files, identical to the same files read by `debugfs`); the engine is bit-identical to the one the community's Quest 1 port of v72 runs |

   Meta: native Holo runs no Android framework, no Java, no app and no 32-bit process, so the build leaves
   them out of the `system` tree ([`meta-exclude.txt`](meta-exclude.txt)): 577 MB kept of 1.9 GB (the
   native 64-bit userspace, configs, firmware, the DSPs' code). To refine with a record of the files really
   opened on the headset.
   Before anything is downloaded, `prepare.py` checks the free space of the work folder's drive: what is
   still to download + what is staged beyond the downloads + the image that comes back (12 GB), +15 %.
2. **Check and boot the installer:** `adb reboot bootloader`, `fastboot boot installer.img`: the micro Linux
   ([`micro-init`](micro-init), built by `tools/build-boot.sh installer`: our kernel + Alpine aarch64 with
   python3, GNU tar, zstd, e2fsprogs; 36 MB, in RAM only) brings up the USB network and runs
   [`agent.py`](agent.py) on `http://192.168.77.1:8077`. Its scratch space (`POST /scratch`) is the PC's
   disk (NBD export `scratch`, kept between attempts so a retry resumes); nothing is written to the headset.
3. **Build on the headset:** the app uploads the staged files (resumable: files already there with the same
   sha256 are skipped), starts the build and shows its progress (on the headset, whose panels stay off, the power
   LED blinks white and purple while the image builds, then stays green when it worked or red when it failed),
   then downloads the sparse image (the LED's unit test, `installer/test_agent_led.py`, runs on any OS with fake
   sysfs files, in `python3 -m pytest`)
   ([`remote_build.py`](remote_build.py) is the reference client). [`build_image.py`](build_image.py)
   creates an ext4 file system the size of `userdata` (no `metadata_csum`, mountable by kernel 4.4) in an
   image file and fills it. `--logs on|off` (the agent's `/build` body `"logs"`, `remote_build.py --logs`) sets our
   logs in the installed system: off by default and in the app's normal install (`app/install.go` `installLogs`), on
   for a closed-testing install, whose testers send their logs (issue #116; the user changes it later with
   `quest1-log` or SteamVR's "Oculus Quest" page):

   | Step | What |
   | --- | --- |
   | `format`, `holo` | the file system, Holo core unpacked with its xattrs (file capabilities) |
   | `setup` | `device/native-setup.sh` in an arm64 chroot, full layout (`QUEST1_LAYOUT=full`: the root is `userdata`, swap file made at first boot) |
   | `pkgs` | the Holo packages, pacman offline from the staged files |
   | `frame` | `/opt/steamvr` and GTK 2 from the Frame's rootfs (`rootfs-A` cut out of the recovery image's bz2 stream, or rebuilt from the update server's chunks, whichever is in `stage/frame`), then `device/holo-steamvr.sh install` from outside (`ROOT=`: no python3 in Holo core) |
   | `steam` | Valve's client zips unpacked into `~steamos/.local/share/Steam` |
   | `meta` | Meta's trimmed `system` tree and the `modem` image in `/usr/lib/quest1/meta` (`device/holo-android-blobs.sh` mounts them) |
   | `hands` | the v72 engine and hand models in `/usr/lib/quest1/hands-v72` (`lib64/`, `etc/handtracking/`), each checked against the manifest; skipped when nothing was staged. Nothing uses them yet: the port is open work (docs/hand-tracking.md) |
   | `native` | our binaries (`native-arm64.tar.zst`), then [`device/install-image.sh`](../device/install-image.sh) in the chroot: the `steamos` user, the units set up by hand on the development headset, every `device/holo-*.sh install`, the SteamVR driver's registration |
   | `ours`, `finish`, `sparse` | this repository in `/usr/lib/quest1/repo` and the version file, `e2fsck`, the Android sparse image (only the used blocks) |

   Tested 2026-11-04 in WSL 2 (the arm64 chroot through qemu-user) on the files `prepare.py` staged.
4. **Flash** from the PC (`adb`/`fastboot` reboot to the bootloader): `fastboot flash userdata` with the
   sparse image (fastboot splits it to the bootloader's download size), our boot image to `boot_a` and
   `boot_b`, `system_a`/`system_b` erased, slot `a` active. Cost of the round trip: ~8-10 GB back over
   USB and as much free space on the PC, about 10 more minutes. **Never touched:** the boot chain and firmware
   (`xbl`, `abl`, `tz`, `rpm`, `hyp`, `pmic`, `keymaster`, `cmnlib*`, `devcfg`, `ovrtz`, `modem`,
   `bluetooth`...) and the per-device data (`persist`, `private` = the calibration the tracking reads,
   `vision` = Meta's tracking maps, `misc`, `frp`, `devinfo`): none of them is in the OTA or can be rebuilt.
   `initrd/init` mounts `userdata` as the root when it holds a system (`/usr/lib/systemd/systemd`), else
   the development layout (`/data/steamos/holo.img` in Android's `userdata`).
5. **Reboot** into SteamOS; the app deletes `%TEMP%\quest1-steamos`.

**Back to stock** (a button in the app): the OTA's `boot.img` and `system.img` to both slots, `userdata`
wiped; the headset boots Meta's OS and can update itself.

## Progress (for the app)

`prepare.py` and `build_image.py` print a human log plus machine lines the app parses:

- `@space {"need": bytes, "free": bytes}`: the free-space check (prepare.py stops when it fails)
- `@step {"step": name, "status": "start"|"done"}`: one per step (download: `repo prebuilt holo pkgs steam
  frame meta hands`; on the headset: `upload`, then the build's `format holo setup pkgs frame steam meta hands
  native ours finish sparse`, then `download`)
- `@progress {"step": name, "done": n, "total": n}`: bytes of the step (downloaded, read, written), at most
  twice a second, so each step gets its own bar.

## Updates

The user must not reinstall for each improvement. The system is split so that each part updates on its own:

- **Ours** (scripts, configs, binaries, Monado, the SteamVR driver, the Vulkan layer...): versioned as a
  whole (`image-version` + a manifest of components with hashes, in the repository). The app (or the
  headset itself, later) compares it with `/usr/lib/quest1/version` on the headset over the USB network
  while SteamOS runs, pushes the changed components and runs their install scripts. A new kernel/initramfs
  is written to `boot_a`/`boot_b` the same way.
- **Steam** updates itself, as on a Steam Deck. **SteamVR** comes with a newer Frame image: the app offers it.
- **Holo base:** a new Holo release means a rebuild of the root file system; `/home` (the Steam library,
  settings) is kept on its own subvolume or partition so that a rebuild does not lose it. To decide.

## Releases (when the app ships)

- `Quest1-SteamOS.exe` is the release asset; releases are normal releases (not prereleases), starting at
  **0.0.1**.
- The boot and installer images and our binaries are on the `prebuilt` branch (one commit, replaced by each
  build, so the history does not grow with binaries), which the app downloads. Since 2026-12-15 the workflow
  `.github/workflows/prebuilt.yml` builds and pushes them (on each push to `main` touching their sources, or by hand
  from the Actions tab). Its first green run, 2026-12-15 (cb9409c), compared with the manual build of 2026-12-09:
  the same kernel config, command line and initramfs file list, the arm64 archive with the same files plus the six
  added since; not booted yet. By hand, still possible: `tools/build-boot.sh` (kernel, image, installer),
  `tools/build-native.sh` in a Holo aarch64 root (WSL: a chroot of `system.rootfs.zst` through qemu-user, ~1 h on 16
  cores), then `tools/publish-prebuilt.sh <dir with the three files>` makes the branch's single commit with its
  `manifest.json`, and `git push --force <remote> prebuilt` publishes it. First made 2026-11-29 (native 5.8 MB,
  boot 22 MB, installer 36 MB; the fresh boot image checked on the development headset, no host or user name
  left in any of the three).

## To check on the headset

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

The logs switch (2026-12-18, issue #116, checked only on the development headset): `--logs off` (the app's install)
should leave `/etc/quest1/log.conf` with `log=off`, the 15 `zz-quest1-log.conf` drop-ins in place and
`q1-log.path` enabled, so the first boot already keeps those services out of the journal; `--logs on` (closed
testing) none of the drop-ins. The Go side (`installLogs` in `app/install.go`) was read, not compiled.

## The app

[`app/`](../app/README.md): Go, one exe (~20 MB with adb/fastboot), Edge WebView2 for the window. Its install
sequence is the one [`remote_build.py`](remote_build.py) runs (the Python reference, used for the tests in
WSL), plus the checks and the flash.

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
