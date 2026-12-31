# Working on Quest1-SteamOS: a guide for AI coding agents (and humans)

This file is the handoff for anyone, human or AI agent (Claude Code, Codex, Gemini, DeepSeek, Cursor...), who works
on this repository. `CLAUDE.md` and `GEMINI.md` only point here. Read it whole before your first change: most of it
was learnt the hard way, on a real headset that froze, crashed or looked fine while being wrong.

## 1. What the project is

Valve's SteamOS (Holo, arm64) runs natively on an Oculus Quest 1, the way the Steam Frame runs it: Linux 4.4 (Meta's
kernel plus backports) with systemd as PID 1, no Android underneath. SteamVR runs on the headset. Meta's tracking
service, GPU driver and SyncBoss libraries are used from the headset's own Android partitions, mounted read-only,
through libhybris.

- [README.md](README.md): what works, for visitors. [docs/development.md](docs/development.md): the boot chain, the
  repository layout, the docs index.
- [docs/](docs/): one page per area, written as a dated engineering log (what was tried, measured, kept). Read the
  page of the area you touch **before** touching it: most "obvious" fixes were already tried and the page says why
  they failed.
- [GitHub issues](https://github.com/nicolas-riera/Quest1-SteamOS/issues): the open work, one issue per item. Done
  work is described in the area's page and its issue is closed by the commit. Until 2026-12-15 this was
  `docs/todo.md`; older pages still cite it, and its last version is in the git history (commit dda4302).

The display path, in one line: SteamVR's vrcompositor → our Vulkan layer (`src/vklayer-steamvr`) → our SteamVR
driver (`src/steamvr-quest1`) → OpenXR → Monado with our patch (`src/monado`) → the display controller (MDSS),
with a rotational re-projection at the panels' rate (72 Hz, or 60; 80, 90 and 104 Hz on Samsung's panels). Tracking: Meta's tracking service → `q1trackd` (`src/q1track`) → shared
memory → Monado. Streaming: venus V4L2 decoder → `src/v4l2shim` (preloaded into Steam's clients and vrlink).

## 2. Safety rules (the headset is real hardware, and there is only one)

These are hard rules. Do not break them to "try something quickly".

- **Boot only with `fastboot boot`** (the image goes to RAM). Never `fastboot flash`, `fastboot erase`,
  `fastboot oem ...` or anything that writes a partition. Rebooting the headset brings Meta's system back.
- Reboot to the bootloader only when the headset is on USB right now (otherwise nobody can reach it).
- Meta's partitions are mounted **read-only**. Never write the `persist` partition or any calibration data.
- Things that hang, crash or damage the headset (all learnt on the device):
  - never stop or restart the modem within a boot: the reload hangs the SoC (watchdog, reboot into Android);
  - never call SyncBoss pairing / unpairing / firmware update functions, nor Meta's `fw_init`;
  - never enable `timeline` in `qgl_config`, never read the debugfs `adsprpc` nodes, never write venus's
    `trigger_ssr`;
  - never enlarge `/sys/kernel/debug/tracing/buffer_size_kb` (it is per CPU: kernel memory runs out, GPU hang);
  - never attach gdb to vrcompositor (detaching kills it);
  - never empty `MESA_EXTENSION_OVERRIDE` in Steam's unit (the headset froze twice);
  - never `pkill -f` / `pgrep -f` with a pattern that also appears in your own ssh command line (it kills the ssh
    session); kill by PID.
- **OLED panels burn in.** When you keep the panels on without anyone wearing the headset (benches), set the
  brightness to the minimum (`/tmp/quest1-brightness`, written as user `steamos`), keep the window short, and
  undo everything afterwards.
- **Memory is the most common cause of freezes.** The headset has 4 GB. Steam, SteamVR and their web helpers fill
  most of it; zram (zstd) and a swap file help, but starting Steam and SteamVR at the same time, or loading
  anything big while they start, can lock the system (ping answers, ssh does not). Restart only what your change
  needs. When you chase a freeze, log `/proc/meminfo` every few seconds to a file on `/userdata` (it survives the
  reboot; `/tmp` and the journal do not) and read it first after the reboot.
- **One change to the headset at a time.** If two things change in the same minutes and the headset freezes, the
  cause can't be found. With several workers (people or agents) on one headset, restarts go through the shared lock
  (section 5).
- **Every bench has a hard time limit** (`timeout N` on the ssh command and inside the script), and a script that
  starts a logger in the background waits for its own children by PID, never with a bare `wait` (that waits for the
  logger too, forever). On 2026-12-03 such a bench hung for 5 hours with the stream and the panels on: the battery went
  from 45 % to 15 % before a guard stopped everything. A watcher that stops the stack at low battery is worth
  starting before a long unattended session.
- Recovery after a freeze: hold the power button, the headset reboots into Meta's system; then
  `adb reboot bootloader` and `fastboot boot` the SteamOS boot image again. To repair the system image when
  SteamOS can't boot: boot Android with Magisk (`fastboot boot`), `losetup` + `mount -t ext4` the image
  `/data/steamos/holo.img` and fix it from there.

## 3. Legal and repository rules

- **No Meta or Valve software in the repository or in releases**: no firmware, libraries, binaries, headers taken
  from their images, or extracted assets. The installer downloads them on the user's machine.
  Two exceptions, approved by the user, for controller pictures that the Frame's SteamVR lacks and that the binding
  and Test Controller pages need:
  - SteamVR's two Touch controller pictures (`src/steamvr-quest1/quest1/resources/icons/oculus_touch_*.svg`,
    2026-12-15);
  - the Windows Mixed Reality driver's two controller pictures (`motion_controller.svg` for the reference and Samsung
    controllers, `hp_motion_controller.svg` for the HP Reverb G2, 2026-12-20). The first has `width`/`height` added so
    that the page can place its points, and both were converted to LF line endings.

  A third, approved by the user on 2026-12-21: the boot animation `src/q1splash/quest1-boot_450x450.webm`, our own
  movie made by `tools/bootanim/make_bootanim.py` from Meta's boot logo and the Steam Frame's startup movie (its end
  and its sound are the Frame's). Its source pictures stay out of the repository.

  A fourth, approved by the user on 2026-12-23: Meta's product picture of the headset, in the PC app (`app/assets/quest.webp`) and in
  the pictures of its mockup (`docs/app-mockup/`), and so in the website's screenshots of the app (`site/assets/app/`), nowhere else on the site.
- **Never patch Valve's or Meta's binaries.** Reading and disassembling them to understand behaviour is fine;
  the fix goes into our own code (the Vulkan layer, the driver, `LD_PRELOAD` shims, settings files).
- **Never commit personal data**: device serial numbers, Steam IDs, account or user names, e-mail addresses, Wi-Fi
  names or passwords, host names of the developer's PC, Bluetooth or controller addresses, camera images,
  passthrough snapshots, tracking maps or anchor files, audio recordings, recorded head motion. Do not paste them
  into issues, PRs or logs either. Code taken from another project keeps its licence notices as written, authors'
  e-mail addresses included; its folder holds a `NOTICE.md` (source, licence, local changes), which `pr_checks.py`
  reads as that exception. In particular, vrlink's command line and Steam's remote connection logs contain a
  connection ID: never print or copy them.
- `private/` is git-ignored and is not for you: leave it alone.
- **Everything committed is in English**: code, comments, docs, commit messages. Quotes from users are translated.
- Line endings are LF (`.gitattributes`), except `.bat`/`.cmd` (CRLF). Scripts with CRLF break on the headset.
  Python on Windows writes CRLF unless you open files with `newline='\n'`.
- Code reused from [quest2-steamos](https://github.com/URFAVF3MBOY/quest2-steamos) is allowed by its author; say
  so in the code where it is used.

## 4. Environment

The project is developed from a Windows PC with Git Bash and WSL (Debian), and a Quest 1 on USB:

- **The headset**: `ssh root@192.168.77.1` over USB networking (NCM; the PC is 192.168.77.2). Steam runs as user
  `steamos`. A serial console is also on the USB gadget (ACM), and a busybox telnet on port 23 in the initramfs
  (`tools/qsh.py`).
- **Boot**: `release/boot-quest1.sh` / `.bat` (Android → bootloader → `fastboot boot`). The kernel and boot image
  are built from public sources: `tools/build-boot.sh` (see docs/development.md, "Building").
- **Cross-builds** in WSL with `aarch64-linux-gnu-gcc/g++`; SDK headers in WSL `/root/openvr-sdk`,
  `/root/OpenXR-SDK`, `/root/Vulkan-Headers` (public: OpenVR v2.15.6, OpenXR SDK, Vulkan-Headers).
- **Git Bash pitfalls**: set `MSYS_NO_PATHCONV=1` for `adb`/`fastboot` and for anything that passes `/abs/paths` to
  the headset, or MSYS rewrites them. `wsl -- bash -c '...$VAR...'` gets expanded by the outer shell: pipe a script
  to `bash -s` instead. Write scripts with real files rather than heredocs that contain `\n` in C strings.
- **Holo has no `ping` or `hostname`**; `pacman` packages are installable when the headset has a network.
- Many SteamVR/Steam pieces are only on the headset (`/opt/steamvr` is Valve's): read them there, never copy them
  into the repo.

## 5. Building and installing

| Part | Source | Build | Installed as |
| --- | --- | --- | --- |
| Boot image (kernel + initramfs) | `kernel/`, `initrd/` | `tools/build-boot.sh` (x86_64 Linux / WSL) | RAM only (`fastboot boot`) |
| Vulkan layer | `src/vklayer-steamvr` (`quest1_compat.c` is one translation unit that `#include`s its `quest1_<area>_<part>.c` files) | `build.sh` (WSL cross) or `gcc -std=gnu11 -O2 -fPIC -shared ...` on the headset | `/usr/local/lib/libVkLayer_quest1_steamvr_compat.so` |
| SteamVR driver | `src/steamvr-quest1` | `build.sh` (WSL cross) | `install.sh` → `/opt/quest1-steamvr/quest1` |
| V4L2 / vrlink shim | `src/v4l2shim` | on the headset: `gcc -std=gnu11 -O2 -Wall -Wno-unused-parameter -fPIC -shared -fvisibility=hidden` over `quest1_v4l2.c quest1_vdec.c quest1_streamclient.c quest1_vrlink.c -lpthread -lm` | `/usr/local/lib/libquest1_v4l2.so` |
| Monado | `src/monado/quest1-monado.patch` on Monado `cfa6078` | on the headset | `/opt/monado` |
| Tracking bridge | `src/q1track` (bionic-linked) | `src/q1track/build.sh` | `/usr/local/lib/q1track/q1trackd` |
| Everything native at once | all of the above | `tools/build-native.sh` (in a Holo aarch64 root) | a release's `native-arm64.tar.zst`, for installs and updates |
| System setup | `device/*.sh` | — | run on the headset; each script installs its units and files |

Rules for installing on the headset:

- Keep a copy of the installed binary before replacing it, and install atomically (copy to `X.new`, then `mv`): a
  library being loaded while it is half written crashes its process.
- The `device/` scripts are the source of truth. A change made by hand on the headset must end up in a `device/`
  script or a `src/` tree, or it is missing on every installed headset.
- **Restarts go through the shared lock**: `sh /root/q1restart.sh <who> "<what>" <command...>` (copy
  `device/q1restart.sh` there: an installation does not), logged in `/run/q1-restarts.log`. It waits while `/run/q1-user-testing` exists (someone
  is wearing the headset) or while another worker holds a quiet window (`/run/q1-quiet`).
- What to restart:
  - layer or driver change → SteamVR only: `quest1-frame restart` (from `device/holo-frame-mode.sh`;
    start|stop|restart|status);
  - Monado restarted → SteamVR must be restarted after it (vrcompositor's direct connection breaks);
  - after `quest1-frame restart`, Steam Link VR needs `systemctl restart steam` before a stream starts
    (otherwise `VRApplicationError_UnknownApplication`);
  - avoid restarting Steam and SteamVR together when you can (memory, section 2).
- Flag files that the layer or the driver read in `/tmp` must be created **as `steamos`**
  (`runuser -u steamos -- touch ...`): `/tmp` has `protected_regular`, so root-owned files there can't be written
  by Steam's processes, and a root-owned snapshot trigger once made the driver write 5.6 MB every frame.

### Trying what you changed, with the app

The quickest way from a change to a headset that has it as a user would, and the one that finds what a hand-copied file hides.
The headset runs SteamOS, on the USB cable:

```sh
python3 tools/pack-local.py     # out/local: the working copy (what is not committed too), and the binaries
app/build.sh                    # once: the app, in app/ (or `cargo run` in app/)
```

- `pack-local.py` takes the binaries that `out/` holds (`boot-native-holo.img`, `native-arm64.tar.zst`, `installer.img`: next section)
  and the others from the published test version. **A change of `device/` or of `installer/update.py` needs no build at all**; one of
  `src/` needs `native-arm64.tar.zst`, one of `kernel/` or `initrd/` the boot image, one of the micro Linux the installer's image.
- The app (the one built in the repository, or any with `Q1_LOCAL` naming the folder) then shows **"Dev (local)" and the commit**:
  - on the headset's page, with "Update": the headset makes that version beside the one in use and starts it at the next restart. It
    goes back by itself if that one does not run well, or by "Go back" on the page Help. The user's files, games and account stay;
  - on the page before an installation, chosen already, beside Stable and Test: this one wipes the headset (or its SteamOS).
- Without a window, on Linux: `q1steamos update --channel dev`.
- Nothing of it shows without such a folder, and a headset updated this way keeps its own channel (`quest1-update channel`).

It writes the boot partition when the boot image changed: the rule at the end of the next section holds. For a quick look at one
library, copying it to the headset is still faster (above); what you keep has to work through this path too.

**A fresh installation is not an update.** Its first start is slow, has no map of the room, no calibration files, no playspace and Steam's
welcome, and each of these has shown faults that nothing else did (2026-12-23: a controller dead, no hands, the floor too low, the
picture drawn wrong). [installer/README.md](installer/README.md) says how to replay a first start without wiping the headset again.

### The PC app

`app/` (Rust, Slint; [app/README.md](app/README.md) has its files, its build and the command line, [docs/app.md](docs/app.md) what it
does and why, page by page). What a change there needs:

- **Look at it**: `cargo run --example gallery -- FOLDER 1280x800 en dark [page...]` makes pictures of the pages with made-up contents, no
  headset, no window on the screen. In 480x600 too, and in a long language (German) and Thai or Japanese.
- **Words**: every string is a key of `app/lang/en.json`, in all 35 files (`cargo test` compares them). No sentence that
  explains a title, no warning that talks down to the user. The logs are in English whatever the language.
- **A feature of the headset** that comes, changes or goes: its tip (`tip-1`... in `app/lang`, shown during an installation) and the
  website (`site/`, all languages; `site/assets/app` holds the gallery's pictures), on the branch `docs/next-release` (section 7).
- The engine (`app/src/engine`) knows no window: `gui.rs` and `cli.rs` both drive it. Its counterpart on the headset is
  `installer/agent.py` during an installation and `quest1-pc` / `quest1-update` over ssh afterwards ([docs/pc-access.md](docs/pc-access.md)).

### Building and installing the complete system yourself

Since 2026-12-22 the headset installs and updates **itself, in place**: no system image is built or flashed any more, and
the PC needs 300 MB. [installer/README.md](installer/README.md) has the design and the measurements,
[docs/updates.md](docs/updates.md) how the versions sit side by side, how one is updated and how it goes back. The PC
app (`app/`, Rust, Windows, Linux and macOS; built by `app/build.sh`, the macOS build never tried on a Mac) runs the same steps
for users. The installer is in testing, not public yet. Everything comes from public downloads, each checked against a hash pinned in
`installer/sources.json`; no Meta or Valve file is in the repository.

1. **Boot image and installer image** (x86_64 Debian/Ubuntu or WSL 2, packages listed at the top of
   `tools/build-boot.sh`):
   ```sh
   tools/build-boot.sh kernel    work kernel-out
   tools/build-boot.sh image     work kernel-out out/boot-native-holo.img   # the SteamOS kernel + initramfs
   tools/build-boot.sh installer work kernel-out out/installer.img         # the micro Linux that installs the system
   ```
2. **Our arm64 binaries** (libhybris, Monado + patch, the SteamVR driver, the Vulkan layer and shims, q1trackd,
   ovrstub...): `tools/build-native.sh <repo> out/native-arm64.tar.zst`, as root inside a Holo aarch64 root with
   network. Run it on a headset that already runs SteamOS (fastest), or in WSL 2 in a chroot of Holo's
   `system.rootfs.zst` through qemu-user binfmt (slow). On a headset, stop Steam and SteamVR first (memory), keep `W=` on
   `/userdata` (the root has ~3 GB free), and know that it touches the live system: it swaps its own libhybris into
   `/opt/hybris` for the build (put back at the end) and installs pacman build dependencies.

   What you do not build comes from the published test version (`tools/pack-local.py`).
3. **Try it without a headset**, into a file, as root on Linux (an x86 PC needs qemu-user binfmt for aarch64, `unshare`,
   GNU tar, zstd, e2fsprogs):
   ```sh
   truncate -s 56092471296 userdata.raw && LOOP=$(losetup -f --show userdata.raw)
   python3 installer/update.py fresh --device $LOOP --accept-wipe --tree . --prebuilt out --commit $(git rev-parse HEAD)
   ```
   Without `--tree` and `--prebuilt` it takes the published sources and binaries. `update.py install` then makes an update
   of it, and `tools/vm/vm.py` starts the result in QEMU with the headset's kernel (docs/updates.md, "Tests").
4. **Install on a headset**: with the app (above), or by hand what it does (`app/src/engine/work.rs`):
   ```sh
   fastboot boot out/installer.img
   python3 installer/remote.py install --accept-wipe    # wipes the headset; ends with boot.img
   fastboot reboot bootloader                           # (power + volume down)
   fastboot flash boot_a boot.img && fastboot flash boot_b boot.img
   fastboot erase system_a && fastboot erase system_b
   fastboot set_active a && fastboot reboot             # the slot in use: fastboot getvar current-slot (docs/meta-update.md)
   ```
   This **wipes Android and all its data**. The boot chain, firmware, `modem`, `persist`, `private` and `vision` are never
   touched. Going back to stock means the OTA's `boot.img` and `system.img` to both slots and `userdata` wiped.
   **For an agent this is the one exception to section 2: it writes partitions, so only with the user's explicit go, given
   for that install.** `quest1-update install` on an installed headset writes a boot partition too when the boot image
   changed: the same rule holds.

Status (2026-12-23): **the whole path has run on the development headset, with the app**: backup, installation, start by the
headset's own bootloader, update, way back, repair, and the backup put back (installer/README.md, "the whole life of a headset, with
the app"). It is one headset, on one Windows 11 PC: the 128 GB model, Linux and macOS are still to be tried. The owner has since installed it with the app
on Windows 11 three times (8 to 9 min), gone through the first setup (the phone sign-in over Bluetooth included), and Steam Link VR
worked. **The development headset now runs that installation**, started by its own bootloader; the older development layout
(`/data/steamos/holo.img` inside Android's `userdata`, started by `fastboot boot`) is what older pages describe.
**2026-12-24, the first full installation with the app on somebody else's headset (#172)**: Windows 10 22H2, a 64 GB Quest 1 with
Samsung's panels, version 913f2a4. The USB network, the backup (6.5 min), the installation (7 min to the first start), controllers never
paired to that headset before, hands, the room view, the LED and Steam Link VR all worked. Not tried there: the backup put back, an
update, the way back.
The first installer's sequence ran on someone else's Quest 1 (2026-11-21): it booted, but the VR side did not
start, because of things the development image had only by hand (installer/README.md, "History"). So a change that works on the development headset can still fail on a fresh install: anything it needs at the
root (`/system`, `/vendor`, files in `/etc`) must be made by a `device/` script, which `device/install-image.sh` runs.

### Test versions and releases are made on GitHub

**A push to `main` never reaches a headset; a release does.** docs/updates.md, "From a push to a headset", has the whole path.

- `.github/workflows/prebuilt.yml` replaces the **test version** (the prerelease `test`) on each push to `main` that touches
  `src/`, `kernel/`, `initrd/`, `device/`, `installer/`, `app/` or the build scripts (its `paths` list), and by hand from the Actions
  tab. It builds what changed (`tools/ci/prebuilt_plan.py`): the boot and installer images (`tools/build-boot.sh`,
  ubuntu-24.04), the arm64 archive (`tools/build-native.sh` in a chroot of Holo's root, on the native arm64 runner), the PC app for
  Windows, Linux and macOS (`app/build.sh`).
- `full-image.yml` tests it and writes its verdict on the commit.
- `release.yml` makes a **release** of the tested files, with checks before and after. **Releasing is a code owner's decision:
  an agent never starts it, publishes a draft, or edits a release unless the user asks for that very release.**
- All of it goes through `tools/ci/releases.py` (`tests/test_releases.py`).

When a change adds a binary or a build step, put it in `build-native.sh` / `build-boot.sh` (the workflow runs them as
they are); change the workflow only when the build environment changes (a new package the scripts need before they
install anything, a new path whose change must trigger a build). The same builds run as checks on pull requests that touch those paths (no
publish job then), next to `.github/workflows/pr-checks.yml`: `tools/ci/pr_checks.py` (section 3's rules on what a
change adds: personal data, binaries, CRLF, shell and Python syntax) and the unit tests that need no headset. All are
informative: they don't block a merge, the maintainer's review does (section 7, "`main` is the maintainer's"). Run `python3 tools/ci/pr_checks.py origin/main` before
committing; a new host-runnable unit test goes into `tests/` (or next to its code as `test_*.py`; a native one is a line in
`tests/test_native.py`), which pr-checks.yml's `unit-tests` job runs with `python3 -m pytest`.
`tools/ci/local-ci.sh WORKFLOW [JOB...]` runs a workflow on the PC in a throwaway Ubuntu 24.04 (WSL), deleted after the run
(tools/ci/README.md). It runs Linux jobs only: the arm64 jobs and what writes to GitHub are checked there alone. The
first fully green prebuilt run (both builds and the publish) was on 2026-12-15 (cb9409c).

`.github/workflows/full-image.yml` (issue #119) installs the test version on GitHub's arm64 runner as a user's headset does
(`installer/update.py fresh`, into a file), checks it with `tools/ci/image_tests.py` (the boot images, the file system, what
the install must leave, unit links and programs, `ldd`, `pacman -Dk`, and a boot of the userspace in `systemd-nspawn`: there
is no Quest 1 emulator), updates it to a made-up next version, in a virtual machine too (`tools/vm/scenarios.sh`), and updates
the last release to it; then it deletes everything, nothing of Valve's or Meta's is uploaded or cached. It runs after each green
`prebuilt` build of main, weekly, by hand, and on pushes to main that touch only the check's own files. The container's
expected failures (hardware units) are the allowlist `EXPECTED_FAILED`. It has run in this form on GitHub since
2026-12-22, green. Details: tools/ci/README.md.

## 6. Verifying a change

A build that compiles proves nothing here. **Check every change on the headset** before you call it done, with a
measurement, and say what you checked and what you didn't.

- **Parity first and last**: `python3 tools/headset-dev/parity.py` (read only; `--native` with the version's archive) lists
  what the headset has that the repository would not give it, and the reverse. Before calling something done, nothing is
  left that you put there by hand: it is in `device/` or `src/`, or it is gone (docs/updates.md, "Parity").

- **Logs**: the layer writes one file per process, e.g. `/tmp/quest1-compat-vrcompositor.log` (its `display:`
  lines give vrcompositor's fps); `journalctl -u monado`, `-u steam`; SteamVR's own logs in `/tmp/steamvr/logs`
  (since 2026-12-22); `/run/q1-restarts.log`. Crashes: `dmesg | grep q1-core` and the compressed dumps in
  `/var/lib/q1-cores` (the last 4; read them with gdb on the headset, they hold private memory: never copy them out).
  `quest1-log on|off|status` (device/q1-log.py) is the one switch for our logs, on by default: check it says on
  before you read logs, and leave it as you found it. Every log file we write has a cap (the layer's: 1 MB and one
  older copy); a new one gets a cap too, and a development log you leave on `/userdata` is deleted at the end of its
  work (docs/rootfs-build.md, "Logs").
- **Without anyone wearing it**, the proximity sensor turns the panels off and Monado stops presenting, so frame
  rates and GPU numbers are meaningless. Turn the panels on with a volatile drop-in,
  `/run/systemd/system/monado.service.d/zz-measure.conf` with `Environment=QUEST1_IGNORE_PROX=1`, restart Monado then
  SteamVR (through the lock), brightness to the minimum, and remove it all afterwards.
- **Frame timing**: the layer's `display:` lines; Monado's `late commit` count and its warped/kept rate (must be 72):
  a picture can be placed right in snapshots and still be shown a vsync late.
- **GPU time per process**: `tools/headset-dev/gputrace.sh` + `vrgpu.sh` (kgsl tracepoints). CPU per thread:
  `thr.py`. Bench of the dashboard: `bench.sh`.
- **Snapshots** of what the panels show: `tools/headset-dev/snap.sh`, `snapcrop.py`. They show the room through the
  passthrough cameras: crop to the region you need on the headset, delete them after, never commit them.
- **Placement tests (stream, HUD, overlays)**: measure in the same snapshot against a reference, never with timing
  alone. `q1marker.cpp` (world- or head-locked overlay on the headset), `pcmarker.py` (its twin drawn by the PC into
  the stream), `fake-motion*.patch` / `replay-head-monado.patch` (a known head motion with the headset still),
  `mjit.py`, `marker-jitter.py`, `stepsnap.py` (pose steps sent to the PC; a picture placed right stays at 0 px),
  `shift.c`. All described in [tools/headset-dev/README.md](tools/headset-dev/README.md). Pitfalls: a region that
  lands on an overlay (the dashboard, a PC overlay) gives 0 px and fakes a fix; animated skies move by themselves;
  compare regions close to each other under pitch and roll.
- **Unit tests** (`tests/`, `python3 -m pytest`, [tests/README.md](tests/README.md)): every new feature or fix adds one
  that fails without it. They run off the headset (GitHub Actions too) and check logic only: the measurement on the
  headset is still what makes a change done. A new component (a folder in `src/`, a new tool) gets an entry in
  `tests/components.py`, which says how it compiles and what tests it.
- **Test-only patches** live in `tools/headset-dev/*.patch`. Apply them to a build tree for the test; never commit
  them applied, and leave no test knobs (flag files, env switches, debug dumps) in committed code.
- What only a person wearing the headset can judge (comfort, trembling, image quality, sound) is checked by them
  last: give them one clear thing to look at, and ask before playing any sound on the headset's speakers.

## 7. How changes are written

- **Find the cause, then fix it once for every case.** A fix for the HUD, the spectator and the stream should be
  one mechanism with one test, not three patches. Do not tune a symptom you can't explain.
- **Measure before and after**, with the same test, ideally A/B on the same boot. Keep image quality: a frame-rate
  gain that costs sharpness or breaks the dashboard is not a gain.
- **Comments say why**, with what was measured and when ("2026-11-16: ..."), so the next person doesn't redo it.
  Remove code made useless by a new version (e.g. SteamVR 2.17-only paths once 2.19 is the target).
- **Docs move with the code**: update the area's page in `docs/` (dated section: what, why, measured how), and keep
  the issues current: something left open is a new issue, a fix closes its issue (`Fixes #N` in the commit body).
- **A new feature adds its line to [docs/release-notes.md](docs/release-notes.md)**, in the words of somebody who uses the headset; a fix of something that they could
  meet adds one under "Fixes" there. The next release's text shows the lines that came since the last one, and nobody writes it by hand.
- **The README and the website describe the latest release** (2026-12-30): what a new feature changes in `README.md` and `site/` (all languages) goes to
  the maintainer's branch `docs/next-release`, which is merged when the release is made. In a pull request, say in the description what they should say.
- **Issues** (`gh issue create`, templates in `.github/ISSUE_TEMPLATE/`): title `type: what` (`fix`, `feat`, `perf`,
  `test`, `chore`, `refactor`), then a body with `**Area:** ... · **Type:** ... · **Priority:** P1-P4` and the sections
  of its template (bug, feature or task), always with a "Done when" and the doc page with the measurements. Issues
  are public: the rules of section 3 apply. Keep each issue's status current as the work moves (Backlog, In progress, In review, Done).
  Assign the issue to whoever works on it as the work starts (an agent: to the person it works for), so that nobody takes it up twice.
- **Commits**: small and frequent. Subject line `area: what changed`, then a body that explains the cause, the fix
  and what was checked on the headset (see `git log`). Don't commit build outputs (`.gitignore` lists them).
- **`main` is the maintainer's** (2026-12-20, as other contributors join): only the maintainer (`nicolas-riera`)
  commits, merges and pushes to `main`. Everyone else works on a branch named as the template says (`feat/…`, `fix/…`,
  `perf/…`, `test/…`, `chore/…`), pushes it and opens a pull request against `main`. A repository ruleset enforces it:
  `main` takes changes only through a pull request with an approving review from the code owner (`.github/CODEOWNERS`,
  the maintainer's account), the review dismissed by a new push; only the admin role bypasses it. An AI agent works the
  same way, on a branch, and touches `main` or merges only when the maintainer asks it to.
- **A contributor's pull request is opened as a draft when the work starts** (2026-12-28), with the branch's first commit
  (`gh pr create --draft`), so that the maintainer can follow it and nobody does the same work twice. It becomes "Ready for
  review" (`gh pr ready`) once it is finished and its Required boxes are filled in, and is reviewed from then on.
- **Pull requests and issues follow the templates**, also when opened with `gh` or the API, which skip them: a pull
  request's description has the sections of `.github/pull_request_template.md` (What changed, Why, Required, When it
  applies, Verification), and an issue those of its template in `.github/ISSUE_TEMPLATE/`. Tick a Required box only
  once it is done, and say how on the same line; leave it unticked, with what is left, when it is pending.
- The repository is public: everything you commit is published. Re-read section 3 before each commit.

## 8. Where things stand

- SteamVR on the headset is **2.19.3** (the Steam Frame's SteamOS 0.5.9). 2.17.10 still works and is the older
  reference; new work targets 2.19.
- Streaming (Steam Link VR, `vrlink`): read [docs/streaming.md](docs/streaming.md) item by item. The stream's
  trembling has a long history there (picture/pose pairing in vrcompositor's host memory, Monado late commits, PC
  prediction); its tests are in section 6. The picture is composited by Monado's warp (over the frame's overlays,
  or alone when vrcompositor draws none), not by vrcompositor's distortion pass (`src/vklayer-steamvr/quest1_compose.c`,
  docs/streaming.md "The picture composited by Monado"): a change to the stream's copy, the insets or the colour must
  hold in both paths, and the stream simulator (`tools/headset-dev/streamsim.cpp`) is how both are measured without a
  PC (its stream holds no key colour: the PC's keyed picture, with the room view on, needs a real stream).
- Open work is in the [GitHub issues](https://github.com/nicolas-riera/Quest1-SteamOS/issues); large areas: memory use,
  performance (GPU bound), passthrough depth, suspend, x86 games (FEX/Proton), the PC installer
  ([installer/README.md](installer/README.md)).
- The Steam client and SteamVR are Valve's moving targets: after an update, check the hooks the layer and the shims
  rely on (interface versions, vtable slots, memory layouts) before anything else.
