# Development

How the system is put together, where each part lives in this repository, and where the engineering notes are. The
rules for working on the headset (safety, building, installing, verifying) are in [AGENTS.md](../AGENTS.md), for
people and AI agents alike; [CONTRIBUTING.md](../CONTRIBUTING.md) says how to send a change.

## How it works

```
fastboot boot ─► Quest kernel 4.4 + initramfs (initrd/init)
                   └─► mounts userdata, picks the version of the system to boot (rootsel.sh, docs/updates.md),
                       or in the development layout loop-mounts /data/steamos/holo.img; switch_root
SteamOS Holo (systemd) ─► the headset's own Android partitions, read-only:
                          firmware, GPU and SyncBoss libraries (run through libhybris)
  Meta's tracking service (cameras, IMU, controllers) ─► q1trackd ─► Monado
  Monado (OpenXR) ─► display controller (both panels), re-projection, proximity
  Steam client (arm64, Steam Frame mode) ─► its VR UI as SteamVR overlays
  SteamVR: vrcompositor ─► Vulkan layer ─► driver_quest1 ─► OpenXR ─► Monado
```

Meta's firmware and libraries are never copied into this repository or into a release. On
the headset they are used from its own partitions, mounted read-only.

## Repository layout

| Path | Contents |
| --- | --- |
| `kernel/` | Our kernel, `4.4.302-monterey-proteus` (the Quest 1's code name, and the shape-changing moon of Neptune): Meta's published source brought to Linux 4.4.302 (`stable-4.4.302.sha256`, `stable-4.4.302-resolution.patch`, [kernel-security.md](kernel-security.md)), the patches on top (`quest1-kernel.patch` with the backports, plus Bluetooth, the fan curve and its full speed at a hot power off, SteamVR's GPU upload rings allocated on first use, their idle memory given back (`kgsl-lazy.patch`), the loop device's worker kept out of I/O in reclaim (the freezes of the development layout under memory pressure), the ION and GPU driver pool caps, the display's pipe ownership, shorter boot speed tests, and smaller fixes), the config additions and the LSE atomics emulation |
| `initrd/` | The initramfs: `init` (it also starts the boot logo), `rootsel.sh` (which version of the system boots), a display test, a reboot helper |
| `device/` | Install scripts run on the headset: Android blobs, HALs, Wi-Fi, Monado, Steam session, SteamVR edits, passthrough, audio, power, identity, memory tuning |
| `installer/` | Installs and updates, on the headset itself: sources, components, versions side by side; the micro Linux's agent and the PC's side |
| `app/` | The PC app (Rust, Slint): installs SteamOS and looks after the headset, on Windows, Linux and macOS ([app/README.md](../app/README.md)) |
| `src/monado/` | The Monado patch: the Quest 1 driver and the display controller target |
| `src/freedreno-mesa/` | Mesa 25.2.7 patch: Freedreno Gallium (`FD540`) OpenGL/GLES over `/dev/kgsl-3d0` for the desktop and OpenGL apps ([freedreno-kgsl.md](freedreno-kgsl.md)) |
| `src/steamvr-quest1/` | The SteamVR driver: display, lens model, IPD, controllers, camera, dashboard tool |
| `src/q1track/` | q1trackd: Meta's head and controller tracking into shared memory for Monado |
| `src/ovrstub/` | Stand-ins for the Android system services Meta's tracking service talks to |
| `src/camtap/` | Camera frames from Meta's tracking service for the room view (passthrough): the provider, depth, the camera test |
| `src/q1grid/` | A full-screen calibration grid for the lens distortion |
| `src/vklayer-steamvr/` | Vulkan layer and shim that make SteamVR run on the Adreno 540 driver (`quest1_compat.c` is one translation unit: it includes its parts, `quest1_<name>_<part>.c`; `quest1_android.c` takes some of them for Android applications in Lepton, [lepton-prep.md](lepton-prep.md)) |
| `src/vk13/` | A Vulkan layer that gives a program parts of Vulkan 1.2 and 1.3 (docs/vulkan13.md); off, and not in the releases |
| `src/v4l2shim/` | The video decoder (venus) for Steam's clients and Steam Link VR (vrlink's frames, poses, controls) |
| `src/vaapi/`, `src/chromium-hwvideo/` | VA-API on the video decoder, with the GBM and DRI3 that Chromium needs for it on X11; YouTube kept on H.264 |
| `src/xscreen/`, `src/qcam/`, `src/sbimu/`, `src/sbinput/` | Steam screen in VR, camera capture, IMU and controller tests |
| `src/q1splash/` | The boot logo (q1logo), the boot animation player (q1splash), drawn straight on the panels, and the boot animation itself (`quest1-boot_450x450.webm`, made by `tools/bootanim/`) |
| `src/q1desktop/` | q1apps: the apps Steam starts from its "+" menu, each window in a SteamVR overlay of its own, as on the Steam Frame; q1desktop: the desktop mode; both take the laser, SteamVR's keyboard, and real mice and keyboards (`phys_input.h`) |
| `src/q1qam/` | The "Oculus Quest" tab of Steam's quick menu (injected into Steam's UI) |
| `src/q1handviz/` | Meta's tracked hands drawn in SteamVR with Meta's hand mesh |
| `src/q1lang/` | Our words on the headset in every language of Steam, one JSON each |
| `src/q1pairing/` | The backend of Steam's "Add controllers" page |
| `src/q1perfhud/` | Steam's performance overlay (the Frame's mangoapp) as a head-locked SteamVR overlay |
| `src/rpspectator/`, `src/q1screencast/` | Steam's "share your view" stream fed with the headset's view; the ScreenCast portal for Steam's X screen |
| `src/ksysgpu/` | The Adreno 540 in KDE's System Monitor |
| `src/hangwatch/` | What blocks the headset (hung and spinning threads), into the kernel log |
| `src/memguard/`, `src/memtrim/` | Memory: ends the biggest app (Steam's UI renderer as the last resort) before the system freezes; Steam's UI gives freed heap back |
| `src/q1pmclient/` | Stand-in for Android's peripheral manager for Meta's `cnss-daemon`: the Wi-Fi comes 5 s sooner at boot |
| `src/q1wmr/` | q1wmrd: Windows Mixed Reality motion controllers over Bluetooth (inputs, IMU, haptics, battery) for the SteamVR driver |
| `src/btsdpmtu/` | bluetoothd reads service records with a large MTU: WMR controllers work right after pairing |
| `src/q1denoise/` | The fan's noise filtered out of the microphone (a LADSPA plugin for PipeWire) |
| `src/q1led/`, `src/q1black/` | The power LED and its effects; a black frame on the panels while Monado is stopped |
| `src/frameid/`, `src/gamescopeid/`, `src/bionictls/`, `src/texhold/`, `src/steamhold/` | Shims: what vrcompositor deletes too early (texhold), Steam's library unloaded under vrserver (steamhold), the Steam client's Steam Frame checks, its gamescope check (quick menu tabs), Android's bionic TLS for libhybris |
| `src/steamgames/` | For PC games on the headset, in Steam's tool "Proton with DXVK-Sarek": the launcher that sets what a game gets, DXVK-Sarek's patch, and what is preloaded into a game (docs/pc-games.md) |
| `src/smblinks/` | A folder with symbolic links deleted from the PC: only the links go (preloaded into Samba, docs/pc-access.md) |
| `src/mdptest/`, `src/vdectest/`, `src/lsetest/` | Tests of the display path, the video decoder and the kernel's LSE emulation |
| `src/qbridge/` | An older experiment (Monado frames handed to Meta's runtime under Android), unused natively |
| `tools/` | Build scripts (kernel, boot image, system image), helpers on the PC side; `tools/headset-dev/` debugging helpers; `tools/q1view/` the passthrough's room in 3D on the PC, with a free camera; `tools/vm/` the installed system started in QEMU |
| `release/` | Boot scripts for development (`fastboot boot` only) |
| `docs/` | Research notes, see below |
| `recon/` | The stock headset's configuration (kernel config, properties, partitions) |

## Documentation

Each page is a dated engineering log of its area: what was tried, what was measured, what was kept.

| Page | Contents |
| --- | --- |
| [Steam Frame stack](steamframe-stack.md) | How the Steam Frame's software is put together, and what the Quest needs from it |
| [SteamVR port](steamvr-port.md) | Running Valve's arm64 SteamVR on the Quest 1 |
| [Steam on the GPU](steam-gpu.md) | The Steam client UI on the Adreno |
| [Freedreno on KGSL](freedreno-kgsl.md) | OpenGL / GLES on the Adreno 540 via Mesa Freedreno over `/dev/kgsl-3d0` (replacing `llvmpipe` for desktop and GL apps) |
| [Adreno Vulkan extensions](adreno-vk-extensions.md) | The Adreno 540 driver's hidden extensions and timeline semaphores |
| [Vulkan 1.2 and 1.3](vulkan13.md) | What this GPU can be given of them for applications, who needs it, and the layer that does it |
| [Headset IMU](syncboss-imu.md) | Reading the IMU through SyncBoss, without Android |
| [Controllers](controllers-native.md) | The Touch controllers through SyncBoss |
| [Controller pairing](controller-pairing.md) | Steam's "Add controllers" page for the Touch controllers |
| [WMR controllers](wmr-controllers.md) | Windows Mixed Reality motion controllers over Bluetooth, tracked by the headset's cameras |
| [PSVR2 Sense controllers](controllers-psvr2.md) | Their reports, their LEDs measured with the headset's cameras, what works in SteamVR |
| [Steam Frame controllers](controllers-steam-frame.md) | A study: buttons and motion over Bluetooth LE look likely, the position does not yet |
| [Touch Pro controllers](controllers-touch-pro.md) | A study: why a retail one can't be paired |
| [Vive controllers](controllers-vive.md) | A study: a radio of HTC's own, so not possible |
| [Hand tracking](hand-tracking.md) | Meta's hand tracking in SteamVR: data path, the switch, the hands' look |
| [Lens](quest1-lens.md) | Lens distortion, field of view and geometry |
| [Display path](direct-scanout.md) | From SteamVR's frames to the panels, the re-projection, and the rates from 60 to 104 Hz |
| [Steam Frame mode](frame-mode.md) | Booting into Steam's VR shell like the Steam Frame, the boot logo and animation |
| [Steam Frame features](frame-features.md) | The Steam Frame's Performance tab in Steam's quick menu, and how each item reaches the Quest |
| [Languages](headset-languages.md) | What we show on the headset, in the headset's language |
| [Audio](audio.md) | Speakers, microphone and volume buttons without Android |
| [Power LED](power-led.md) | The power LED and its effects (q1-led): battery colours by default, RGB-tool effects for later |
| [6DoF](tracking-6dof.md) | Running Meta's tracking service natively |
| [Tracking IPC](tracking-ipc.md) | Talking to Meta's tracking service |
| [Passthrough](passthrough.md) | The Steam Frame's room view from the Quest's tracking cameras |
| [Playspace](boundary.md) | Floor, playspace and boundary, and Meta's map persistence |
| [Streaming](streaming.md) | The hardware video decoder, Steam Link (2D and VR), the spectator stream, and how the stream's trembling was found and fixed |
| [Desktop mode](desktop.md) | The Steam Frame's desktop as a SteamVR overlay, and the Remote Play spectator |
| [Bluetooth](bluetooth.md) | The WCN3990's Bluetooth with BlueZ |
| [Installer](../installer/README.md) | Installing from a PC: the headset downloads and installs in place |
| [The headset from its PC](pc-access.md) | Its files as a disk in the PC's explorer and a terminal in it, over the USB cable: what the PC app calls |
| [Updates](updates.md) | Versions of the system side by side: how an update is made, started, kept or undone |
| [Dual boot](dual-boot.md) | A study: SteamOS and Horizon OS on one headset, a selector at the start |
| [Meta's update](meta-update.md) | Bringing an old headset to Meta's last system before SteamOS: how, what was read in Meta's packages, and what it means for a backup |
| [PC app](app.md) | The program for Windows, Linux and macOS (macOS not tried on a Mac yet) that installs SteamOS and looks after the headset: its design, page by page |
| [Games on the headset](games-scouting.md) | What x86 games (FEX, Proton) and Android games (Lepton) need from the kernel, the GPU driver and the memory; 2026-12-26 notes on Wine, the translation layers and FEX, a test kernel for ID register reads and `MAP_FIXED_NOREPLACE`, and the 2026-12-27 headset measurements |
| [PC games from Steam](pc-games.md) | Windows games on the headset itself: the layers from Direct3D to the Adreno, how to switch it on, what was measured |
| [Quest games one owns](quest-games.md) | Encore, not in the releases yet: the app, its engine made from Venture, how ownership is asked, what was tried |
| [PC games one owns at Meta](meta-pc-games.md) | The PC (Rift) versions from Meta's store in Steam's library: the window, what stands in the place of Meta's PC software, what was tried |
| [Preparing Lepton](lepton-prep.md) | Open Brush through Lepton: the test kernel, the guarded steps on the headset; WayVR, WiVRn, and the Quest 1 games one owns |
| [Valve's kernel 7.2](kernel-7.2-study.md) | A desk study, not started: what moving from Meta's 4.4 would take, give and cost, and what to backport instead |
| [Steam quick menu](steam-quick-menu.md) | How our own tab could be added to Steam's quick menu (CEF remote debugging, Decky Loader's method) |
| [Performance](performance.md) | Where the frame time goes, what was measured and tried |
| [Kernel fixes](kernel-security.md) | Published fixes of Linux 4.4's stable trees, CIP and Qualcomm, brought into Meta's 4.4.205 |
| [Issues](https://github.com/nicolas-riera/Quest1-SteamOS/issues) | What is left to do, one GitHub issue per item (done work moves to the pages above; until 2026-12-15 this was `docs/todo.md`). To open one, pick a template; [CONTRIBUTING.md](../CONTRIBUTING.md) says how to work on one |
| [SteamOS image](rootfs-build.md) | What the system image holds, and the plan to build and install it reproducibly |
| [Sleep](sleep.md) | Sleep with the kernel suspended to RAM, woken by the power button |
| [Phase 0](phase0-recon.md) | First survey of the headset |

## Building

The boot image is built from public sources only: Meta's
[Quest kernel](https://github.com/facebookincubator/oculus-linux-kernel), Android's GCC 4.9
toolchain, Debian's BusyBox and this repository. On an x86_64 Debian or Ubuntu machine, or
in WSL:

```sh
tools/build-boot.sh kernel work kernel-out
tools/build-boot.sh image  work kernel-out boot-native-holo.img
```

`HOSTCFLAGS` is passed to the kernel build only when it is set. Fedora 45 needs
`HOSTCFLAGS="-Wall -Wmissing-prototypes -Wstrict-prototypes -O2 -fomit-frame-pointer -std=gnu89 -fcommon -DOPENSSL_ENGINE_STUBS"`,
because its OpenSSL no longer has the ENGINE symbols `extract-cert` calls. A release build leaves the variable unset.

The parts that run on the headset (Monado, the SteamVR driver, the Vulkan layer) are built
on the headset or cross-built in WSL. Their `build.sh` scripts and the `device/` scripts
show how.

The PC app is built for the system it runs on (Windows, in Git Bash, Linux or macOS); what it needs and how to run it
while working on it are in [app/README.md](../app/README.md#build):

```sh
app/build.sh
```

Installing the whole system, from public downloads only, also into a file without a headset, is described in
[installer/README.md](../installer/README.md) ("By hand").
