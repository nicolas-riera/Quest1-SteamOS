# Preparing Open Brush through Lepton, and apps that do not come from Steam

2026-12-24, for [#94](https://github.com/nicolas-riera/Quest1-SteamOS/issues/94) and
[#69](https://github.com/nicolas-riera/Quest1-SteamOS/issues/69). It continues [games-scouting.md](games-scouting.md), which has the
requirements one by one; this page has what was made since, the steps on the headset, and two subjects that page left out: WayVR and
WiVRn, and the Quest 1 games one owns. **Nothing here has run on the headset yet.** Marks as there: **[P]** proven on the PC (QEMU, the
headset's kernel, ARMv8.0), **[R]** read in a source, **[G]** guessed.

## What was made

| What | For |
| --- | --- |
| `kernel/fuse-userns.patch`, `kernel/lepton.config`, `Q1_LEPTON=1 tools/build-boot.sh kernel ...` | the test kernel. **A release has none of it** (`tests/test_lepton_prep.py` checks) |
| `tools/headset-dev/lepton/guard.py` | runs one experiment under a memory limit, a time limit and a watchdog, with its log on `/userdata` |
| `tools/headset-dev/lepton/setup.sh install\|remove` | podman and what it needs, and all of it gone again |
| `tools/headset-dev/lepton/lepton-check.sh` | what the headset has and lacks: read only, seconds |
| `tools/headset-dev/lepton/lepton-q1`, `liblepton-q1.sh` | Valve's Lepton with this headset's differences, Valve's files untouched |
| `tools/headset-dev/lepton/userns-caps.c` | proves that the kernel patch gives nobody the real root |

## The kernel

Three changes, for the test image only:

- **FUSE in user namespaces** (Linux 4.18's 8cb08329b080 and 73f03c2b4b52 on 4.4). The scouting's version had a hole: a user could serve
  a file with every file capability from a FUSE of their own, hand it out of the namespace through a file descriptor, and run it
  outside as the real root. Linux closed that in 4.8 (380cf5ba6b0a, "treat foreign mounts as nosuid"); its mount namespace half is
  now in the patch (`mnt_may_suid`). `userns-caps` does exactly that attack [P]: without that half a normal user gets every capability of the
  system, with it none.
- `CONFIG_ANDROID_PARANOID_NETWORK` and `CONFIG_SDCARD_FS` off, three more binder devices. The names go in the configuration, not on the
  command line: a boot image's command line has 512 bytes.
- Left to watch on the headset: Meta's tracking service with the two options off; and the sleep, as a process that waits for a
  FUSE server cannot be frozen, so a container must be stopped before the headset sleeps [G].

## What froze on 2026-12-15

#94 and the scouting put it down to an Android system beside SteamVR. **It was very likely not that**: our image never had podman
(`device/packages.txt`; missing on the same headset on 2026-12-21), and without it no container starts [R]. Nothing in Lepton 3.0.5's
scripts is heavy then (tag `v3.0.5`: a hash of the 300 MB APK, xattrs written again on the image) [R]. What is left: Steam installing Lepton and the game at that moment, or a
headset short of memory already [G]. No log was kept. So the first launches need a log and a limit, not a theory.

Found on the way [P]: **when podman refuses to start the container, Lepton never ends.** Its script asks ten times a second whether the
container is there; each time is a podman of 40 MB. 14 processes and 100 MB, for as long as one waits. `liblepton-q1.sh` ends the launch
then. A headset with podman but without the rest (a half installation) would have that in the background of every Android title.

## Lepton here: what `lepton-q1` changes

Read at v3.3.16 (2026-12-23); the headset had v3.3.11. Each line is a wrapper around one function, which says so when a new Lepton
no longer has it.

| Valve's | Here | Why |
| --- | --- | --- |
| a binderfs in each container | `/dev/anbox-*` bound at `/dev/binderfs/` | no binderfs on 4.4. One Android title at a time |
| `/dev/ashmem` or memfd | `/dev/ashmem` and `/dev/ashmem<boot id>` | Android 11's names; its memfd needs Linux 5.1 |
| `/proc/cmdline` as it is | `androidboot.mode=normal` | a start by the USB cable says `charger`, and the serial number is in there |
| `devpts` | with `newinstance` | 4.4 refuses it in a user namespace otherwise [P] |
| `--ulimit nice=20:20` | left out | above the session's limit |
| `/sys/kernel/debug`, `/sys/kernel/tracing` | left out | AGENTS.md, section 2 |
| `/dev/dri/renderD128` as `/dev/kgsl-3d0` | the real one, with `/dev/ion` | |
| pasta, all ports forwarded | no network; `Q1_LEPTON_NET=pasta`: out only; `host`: SteamVR's sockets | adb in the container asks for no password |
| Fossilize and the Frame's layers | none; `Q1_LEPTON_LAYER`: ours | Frame-only files |
| a cgroup and a cgroup namespace of its own | neither | with either, crun refuses every `podman exec` on 4.4 (it reads `cgroup.freeze`, Linux 5.2, and enters `ns/cgroup`, 4.6) [P]: Lepton never learns that Android has started and can't install the app. Without, the container also stays inside `guard.py`'s memory limit |
| a sound server's socket, and other binds that may be missing | left out when missing | podman refuses the whole otherwise [P] |

**How far that goes [P]**: Valve's own scripts (v3.3.16) with these wrappers, a small stand-in for the Android image (Steam gives Lepton to
an account only, so the real one can only be tried on the headset), as a normal user in `guard.py`'s unit, on the test kernel: rootfs and
`/data` as FUSE overlays, a binder transaction between two processes, ashmem, a compositor, `podman exec`, "Boot complete!", a
clean end, with no network and with pasta. Podman and its helpers take ~140 MB meanwhile, 20 processes: that comes on top of Android's ~400 MB.

**The GPU, and a way around the largest unknown.** The scouting's open question was graphics memory: Lepton's `qti-display`
allocates from a DRM driver we do not have. Android's own display can stay in software (`egl=swiftshader`, `gralloc=default`: Valve's
`LEPTON_FORCE_SOFTWARE`) while `ro.hardware.vulkan=adreno` alone gives the app Meta's driver: a VR app draws into images that SteamVR's
client makes, not into Android's windows. `Q1_LEPTON_GPU=blob` does that. It holds if Unity makes no Vulkan swapchain for its Android
window, or takes its failure well [G]: step 6 tells.

**Open Brush** [R, its project settings, 2026-12]: Unity 6000.6, OpenXR, **Vulkan only**, arm64 only, Android 10 and up. Vulkan only is good
news: no OpenGL ES needed. It asks for Quest 2 and newer; nothing enforces that outside Meta's store. The Quest 2 port runs it at 72 fps [R].

**SteamVR's client on Android** shares timeline semaphores as file descriptors, which Meta's driver never does
([adreno-vk-extensions.md](adreno-vk-extensions.md)). Our layer emulates them on Linux with a counter in a memfd; it has to be built with the
Android NDK too (about 25 uses of glibc to replace). **Until then Open Brush reaches its VR session and fails there** [G]: that build is
the real work left, and `hello_xr` is its test.

## Steps on the headset

Copy `tools/headset-dev/lepton` to `D=/usr/local/lib/lepton-q1` first (`chmod -R a+rX $D; chmod +x $D/guard.py $D/lepton-q1 $D/bin/steamvr`; not in `/root`, which
steamos can't read), with `userns-caps` built (its first lines). Everything as root; each experiment ends by itself, and its log is in
`/userdata/lepton-prep/` (`guard.log` is written at once: read it first after a freeze). `G=$D/guard.py`, `L=$D/lepton-q1`; "as steamos" is
`runuser -u steamos -- env HOME=/home/steamos XDG_RUNTIME_DIR=/run/user/1000`.
SteamVR and Steam are stopped and started through the lock (AGENTS.md, section 5). Times are guesses until the first run.

| # | Command | Expected | Risk | Time |
| --- | --- | --- | --- | --- |
| 1 | `bash $D/lepton-check.sh`, on today's system | a list; missing: `anbox-*`, FUSE and tunnel in a namespace, podman | none: read only | 10 s |
| 2 | `fastboot boot boot-lepton.img` (the headset on USB) | SteamVR, tracking, controllers, Wi-Fi and Bluetooth as before; step 1 again: the kernel lines are all `ok` | Meta's tracking may want one of the two options turned off. A restart undoes it | 5 min |
| 3 | `bash $D/setup.sh install`, then `userns-caps` as steamos | step 1 all `ok`; "refused, as it should be" | packages from Holo's own repository (~45 MB); `setup.sh remove` undoes it | 4 min |
| 4 | Steam and SteamVR stopped: `$G android --minutes 6 --max-mb 900 --floor-mb 400 -- $L start dev` | `out.log`: "Boot complete!"; `guard.log`: what an idle Android takes. Again with `--env Q1_LEPTON_NET=pasta` | memory, bounded three ways | 2 × 6 min |
| 5 | SteamVR started: `bash $D/lepton-check.sh blobs`; stopped again: step 4 with `--env Q1_LEPTON_GPU=blob`, and from a second shell, as steamos, `$L exec dev /system/bin/cmd gpu vkjson` | the JSON names "Adreno (TM) 540" | first use of the GPU from there: a GPU hang, so SteamVR stays stopped; a missing library is more likely, `$L logcat dev` names it | 10 min |
| 6 | SteamVR started, Steam stopped: `$G brush --minutes 5 --max-mb 1000 --floor-mb 260 --need-mb 1100 --env Q1_LEPTON_NET=host --env Q1_LEPTON_GPU=blob -- $L start "Open Brush"` | the app is installed, starts, finds SteamVR, and stops at the shared semaphores [G] | the memory beside SteamVR, for the first time; the GPU shared with vrcompositor | 5 min |
| 7 | our Vulkan layer built with the NDK, `--env Q1_LEPTON_LAYER=...` in step 6, `hello_xr` first | a cube, then Open Brush | as 6 | after the build |

Stop at the first step that does not give what is expected; 1 to 5 need no one in the headset. With the Quest 2 port's numbers (Open Brush at
72 fps on an Adreno 650), 72 on this GPU is not promised.

## What a working Lepton would change in the system

- `kernel/fuse-userns.patch` and `kernel/lepton.config` for every image, after a review of the patch and step 2 on more than one start.
- `setup.sh`'s packages and files in `device/packages.txt` and a `device/` script; `lepton-q1` as a compatibility tool of Steam's.
- **`q1-memguard` must know the game**: Android's programs run from `/system/bin`, as Meta's own services do, so by their path they are not
  apps, and a short memory would end Steam's interface instead. Their cgroup tells them apart.
- Containers stopped before the headset sleeps; Android's services at a low priority, the game at a normal one (the Quest 2 port's experience).

## Apps that do not come from Steam

### First, for both: which OpenXR runtime a program finds

On the Steam Frame `~/.config/openxr/1/active_runtime.json` leads to SteamVR ([steamframe-stack.md](steamframe-stack.md)). **Here only the
system's file exists, and it leads to Monado** (`device/holo-monado.sh`): an OpenXR program that the user starts reaches Monado directly, beside
SteamVR, which has the panels. It needs the user's link as on the Frame, to `/opt/steamvr/steamxr_linuxarm64.json`; our own programs name
Monado themselves (`steamvr-q1`, `XR_RUNTIME_JSON`). Then the Vulkan stack: a program not started by Steam gets no libhybris and no layer.
SteamVR's own `helloxr` is the test of both, native, no download:

`XR_RUNTIME_JSON=/opt/steamvr/steamxr_linuxarm64.json steamvr-q1 helloxr -g Vulkan2`, as steamos, SteamVR running, 1 min: cubes in the headset.

### WayVR (once wlx-overlay-s)

[wayvr-org/wayvr](https://github.com/wayvr-org/wayvr) v26.12.0 (2026-12-03) has an arm64 AppImage for the Steam Frame, `frame-desktop.AppImage`, installed
with Gear Lever from Discover; it takes the place of the Frame's desktop there (its README calls it experimental) [R]. It is an OpenVR or OpenXR overlay and a
Wayland compositor of its own (`--session`): no compositor of ours needed.

**It cannot start on the driver alone [R]**: `wgui/src/gfx/raw.rs` (v26.12.0, lines 443-463, and `main`) takes no GPU under Vulkan 1.3, with dynamic
rendering and descriptor indexing (sampled images updated after bind). The Adreno 540's driver is at 1.1, and descriptor indexing is switched off in it for
this GPU ([adreno-vk-extensions.md](adreno-vk-extensions.md)). **Since 2026-12-24 the verdict depends on the Vulkan 1.3 layer for applications** (branch
`feat/vk13`, over the 1.1 driver): what WayVR then really uses of 1.3 is little, `vkCmdBeginRendering` with one colour attachment and
no resolve, and the update-after-bind flags on sets of its own pools; its barriers and submissions are Vulkan 1.0's. To be tried once that layer
runs. Until then, `q1apps` shows windows in VR here.

### WiVRn

[WiVRn](https://github.com/WiVRn/WiVRn) streams from a **Linux** PC. Its client for the Frame is a native arm64 program built by its workflow (`build-steam-frame`,
an artifact `wivrn-frame-client.zip`, 13 MB, which GitHub gives to signed-in users only; no release has it yet, v26.11 included) [R]. On the PC: the server, from Flathub.

| It needs [R] | Here |
| --- | --- |
| an OpenXR runtime | SteamVR, with the link above |
| Vulkan 1.1, push descriptors, multiview, YCbCr conversion, clip distance | the driver has them |
| dma-buf import with DRM modifiers | our layer has it, for programs with `QUEST1_VK_DMABUF=1` |
| **a decoder whose driver is called `iris_driver`** (`v4l2_decoder.cpp`, `is_iris_decoder`), H.264 or H.265, MMAP buffers, NV12 | venus, through `src/v4l2shim`, written for FFmpeg's and vrlink's way of using it. It must give that name to this program |
| `VIDIOC_EXPBUF` on the decoded frames | **not in the shim**: its frames are ION buffers already, so it is a `dup` of a file descriptor |
| PipeWire, mDNS (its own code) | there |

So: a launcher with our environment, two additions to the shim, and the frames' way into Vulkan to be tried (a linear NV12 image with plane offsets, close to
what Chromium does here). Medium. Without a Linux PC, one can test that it starts, finds the runtime and shows its lobby and its server
list. The decoding needs a server; WiVRn's has a software encoder (x264), so WSL 2 might do for a still picture [G], not for a judgement on latency. Steam Link VR stays the
way for a Windows PC.

## x86 games (#69)

Nothing new against [games-scouting.md](games-scouting.md): Windows programs already run on the kernel as it is [P]. ARMv8.0 costs time, not function: the atomics and LDAPR
that Proton and FEX use are emulated (`kernel/lse_emul.c`, ~140 ns each); 39 bits of addresses were enough for the tests. **The cheapest first test** is still its step 2, a
Windows console program with Armada's Proton, by hand, now with the guard: `$G proton --minutes 5 --max-mb 900 -- <proton's wine> test.exe`,
SteamVR stopped, no GPU, nothing installed. Read `/sys/module/lse_emul/parameters/count` before and after.

## Quest 1 games one owns

The owner's idea (2026-12-23), after Steam's Android games: sign in to Meta, get the Quest games one bought, play them here. **No copy, no way around a
check**: a game that is not owned must not start. Desk research only; no game was downloaded, and nothing of these projects was run.

**What such a game needs** [R]: `libvrapi.so`, whose real half is a service of Meta's system (until 2022; OpenXR with Meta's loader after), often through
`libOVRPlugin.so` (Unity, Unreal); `libovrplatformloader.so`, which talks to Horizon's services for the ownership check. That check is the
game's own code: [Meta](https://developers.meta.com/horizon/documentation/unity/ps-entitlement-check/) does nothing by itself when it fails, the game must stop. It
is optional in Meta's text, so not every title has one.

**Meta's own services from the headset's partitions?** Unlikely to work [G]: they are Android system services and apps (signatures, permissions, binder, an account manager),
made for a whole Horizon OS, not a library like the tracking. It would mean Horizon's framework in a container, next to SteamVR.

**[Venture](https://github.com/Villagers654/Venture)** (GPL-3.0-or-later, v0.3.2.1 of 2026-12-23) is the project the owner had seen, and it fits better than Lepton [R, its source at `5da065b`]:

- **No Android and no container**: an ordinary Linux program that loads the APK and answers Android's libraries itself (libc, NDK, a Java machine for the Java half).
  There is an arm64 Linux build, for the Steam Frame, where the game's arm64 code runs directly on the CPU. That wants 4 KB pages and a seccomp filter
  by instruction address, both here. It handles 39-bit addresses by name. 32-bit games are translated.
- VrApi (`src/runtime/hle/vrapi`, ~7000 lines) and OpenXR go to the host's OpenXR: SteamVR here. OpenGL ES goes through ANGLE on Vulkan. It has an identity "Oculus Quest, monterey, Adreno 540".
- **Ownership**: the user signs in to Meta; the game's check becomes a live question to Meta about that account ("no cache and no inference from downloaded files"), and "not entitled" goes back to the
  game. An attestation, which only a real Quest can give, is refused. I found nothing in it that goes around a check. **Two reserves**: it calls Meta's private interfaces with the user's token, which
  Meta's terms may forbid and Meta can break; and multiplayer services are partly answered by itself.
- Licence: a program of its own beside ours, installed by the user or shipped with its source, is fine; its code can't go into our MIT parts, nor into the kernel (GPL-2.0 only).
- Unknown: whether its Vulkan side is content with a 1.1 driver. The code asks for 1.1 and branches at 1.3.

Others: [ovrplugin-openxr-shim](https://github.com/daniel-lynch/ovrplugin-openxr-shim) (MIT, replaces `libOVRPlugin.so`; no check touched), [openxr-dispatcher-open](https://github.com/Molier/openxr-dispatcher-open) (MIT), FramePort and OVRPort (GPL-3.0). They
**change the APK and sign it again**, and FramePort's list has stand-ins for Meta's platform library: that part is out for us.

**Memory**: Horizon OS leaves 2186 MB available just after a start (someone's OVR Metrics overlay on a Quest 1, 2026-12-23; 1216x1344 per eye, 72 fps); here 1200-1300 MB with Steam and SteamVR, and an ~800 MB game
was found to fit. So the small titles only, and Steam's interface closed would help more than anything in the game. Meta's limit for Quest 1 was not found: today's pages start at Quest 2 (4.4 GB).

**The honest first test**: an open source title that asks no ownership and that its authors give away: Khronos' `hello_xr` for Android, then a VrApi one (a sample of the old Mobile SDK, or a free port such as those of
Doom or Quake, with the shareware data). Then a small game the owner bought, with the check answered by Meta.
