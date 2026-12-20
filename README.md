# SteamOS on the Oculus Quest

[![Device: Oculus Quest](https://img.shields.io/badge/device-Oculus%20Quest-1c1e20)](#what-works)
[![SteamOS Holo arm64](https://img.shields.io/badge/SteamOS-Holo%20arm64-1a5fff?logo=steam&logoColor=white)](docs/rootfs-build.md)
[![SteamOS 0.5.9](https://img.shields.io/badge/SteamOS-0.5.9-1a9fff?logo=steam&logoColor=white)](installer/sources.json)
[![SteamVR 2.19.3](https://img.shields.io/badge/SteamVR-2.19.3-1a9fff?logo=steam&logoColor=white)](docs/steamvr-port.md)
[![License: MIT](https://img.shields.io/badge/license-MIT-green)](LICENSE)
[![Last commit](https://img.shields.io/github/last-commit/nicolas-riera/Quest1-SteamOS)](https://github.com/nicolas-riera/Quest1-SteamOS/commits/main)
[![Commits](https://img.shields.io/github/commit-activity/t/nicolas-riera/Quest1-SteamOS?label=commits)](https://github.com/nicolas-riera/Quest1-SteamOS/commits/main)
[![Watchers](https://img.shields.io/github/watchers/nicolas-riera/Quest1-SteamOS?style=flat)](https://github.com/nicolas-riera/Quest1-SteamOS/watchers)
[![Forks](https://img.shields.io/github/forks/nicolas-riera/Quest1-SteamOS?style=flat)](https://github.com/nicolas-riera/Quest1-SteamOS/forks)
[![Stars](https://img.shields.io/github/stars/nicolas-riera/Quest1-SteamOS?style=flat)](https://github.com/nicolas-riera/Quest1-SteamOS/stargazers)

> **Disclaimer: this whole project was entirely vibecoded.** Every line of code, every
> script and this README were written by an AI, directed and tested on real
> hardware by a human who did not write the code. It works on the headset it was tested on;
> expect rough edges elsewhere, and use it at your own risk.

![banner](docs/readme_banner_RxVReality.jpeg)  
*(Source : [RxVReality](https://www.reddit.com/user/RxVReality/))*

![q1auroradashboard](docs/q1auroradashboard.png)

**Native SteamOS on the Oculus Quest 1**, the way the Steam Frame runs it: Valve's SteamOS
(Holo, arm64) boots directly on the headset as the main system, with no Android underneath.
SteamVR runs on the headset itself. Head tracking, the panels, the controllers and the
Wi-Fi are driven natively.

The system starts with `fastboot boot`. The boot image is loaded in RAM, so Meta's system
stays installed and untouched. Rebooting the headset brings it back.

> **Status: experimental, for developers.** There is no way to install it yet. A PC installer
> is being designed ([installer/](installer/)): it downloads SteamOS and Steam from Valve's
> servers and Meta's own Quest 1 update, builds the system image on your PC and flashes the
> headset. Until then this repository is a development log, not a product.


<img src="/docs/q1boot.webp" width="215" loading="lazy" alt="Quest 1 booting SteamOS">

## What works

### Hardware

| Part | State |
| --- | --- |
| Display | Both panels at 72 Hz with lens correction and re-projection ([direct-scanout](docs/direct-scanout.md)); SteamVR's brightness setting, both eyes matched |
| Lenses | The physical IPD slider |
| Head tracking | 6DoF, with Meta's tracking service ([tracking-6dof](docs/tracking-6dof.md)) |
| Touch controllers | 6DoF, buttons, sticks, vibration |
| Cameras | Head and controller tracking, hand tracking, the room view (passthrough); mains frequency 50/60 Hz |
| Speakers and microphone | Speakers, microphone with echo cancellation and the fan's noise filtered out, volume buttons ([audio](docs/audio.md)) |
| Proximity sensor | Panels off when the headset is taken off |
| Battery and power | Sleep, shutdown, restart, battery level, power LED with Meta's battery colours |
| Cooling | CPU scaling and fan curve |
| Video decoder | Hardware H.264 and HEVC (FFmpeg, VLC, Chromium, Steam Link) |
| Wi-Fi | Yes |
| Bluetooth | Works; not tested in depth yet ([bluetooth](docs/bluetooth.md)) |
| USB-C | Charging, network and serial console to a PC, USB drives |

### Software

| Part | State |
| --- | --- |
| Boot | SteamOS with systemd, no Android underneath; the Steam Frame's logo and boot animation ([frame-mode](docs/frame-mode.md)) |
| Steam Frame mode | Steam sees the headset as a Steam Frame; its VR UI is the main panel ([frame-mode](docs/frame-mode.md)) |
| Hand tracking | Hands, pinch to click, laser, with the Quest 2's hand tracking: Meta's v72 engine and models from the Quest 2's public v72 OTA, plus a community port's models converted for the Quest 1 ([hand-tracking](docs/hand-tracking.md)) |
| Passthrough | The Steam Frame's room view, also during a stream ([passthrough](docs/passthrough.md)) |
| Playspace | Floor height, boundary, SteamVR's room setup ([boundary](docs/boundary.md)) |
| Quick menu | Performance tab and an Oculus Quest tab ([steam-quick-menu](docs/steam-quick-menu.md)) |
| Memory | Steam, SteamVR and a stream in 4 GB: idle GPU upload memory given back to the system, zram, kswapd working ahead, a budget for the apps, Chromium's media buffers capped and its Memory Saver on, a guard that ends the biggest app (or reloads Steam's UI) when memory runs out ([performance](docs/performance.md)) |
| Steam Link | PC games streamed in 2D and in VR, decoded in hardware ([streaming](docs/streaming.md)) |
| Web browser | Chromium with hardware H.264 (YouTube up to 1080p60) |
| Desktop mode | KDE Plasma in VR, apps in their own windows ([desktop](docs/desktop.md)) |
| Spectator | Steam's "share your view" |
| Access | SSH over USB or Wi-Fi, serial console over USB |

### Bonus

| Part | State |
| --- | --- |
| Power LED colours | Any colour and effects (breathing, blink, spectrum...), set from the quick menu's Oculus Quest tab ([power-led](docs/power-led.md)) |
| Windows Mixed Reality controllers | Experimental: paired over Bluetooth, buttons, sticks, orientation and render models in SteamVR; position from the headset's cameras still being worked on ([wmr-controllers](docs/wmr-controllers.md), #76) |

## How it works

```
fastboot boot ─► Quest kernel 4.4 + initramfs (initrd/init)
                   └─► mounts userdata, loop-mounts /data/steamos/holo.img, switch_root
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
| `kernel/` | The kernel patches on top of Meta's published source (`quest1-kernel.patch` with the backports, plus Bluetooth, the fan curve, SteamVR's GPU upload rings allocated on first use, their idle memory given back (`kgsl-lazy.patch`), the loop device's worker kept out of I/O in reclaim (the freezes of the development layout under memory pressure), the ION pool cap, the display's pipe ownership, shorter boot speed tests, and smaller fixes), the config additions and the LSE atomics emulation |
| `initrd/` | The initramfs: `init` (it also starts the boot logo), a display test, a reboot helper |
| `device/` | Install scripts run on the headset: Android blobs, HALs, Wi-Fi, Monado, Steam session, SteamVR edits, passthrough, audio, power, identity, memory tuning |
| `installer/` | The PC installer: sources, download step, build and flash plan |
| `src/monado/` | The Monado patch: the Quest 1 driver and the display controller target |
| `src/steamvr-quest1/` | The SteamVR driver: display, lens model, IPD, controllers, camera, dashboard tool |
| `src/q1track/` | q1trackd: Meta's head and controller tracking into shared memory for Monado |
| `src/ovrstub/` | Stand-ins for the Android system services Meta's tracking service talks to |
| `src/camtap/` | Camera frames from Meta's tracking service for the room view (passthrough): the provider, depth, the camera test |
| `src/q1grid/` | A full-screen calibration grid for the lens distortion |
| `src/vklayer-steamvr/` | Vulkan layer and shim that make SteamVR run on the Adreno 540 driver (`quest1_compat.c` is one translation unit: it includes its parts, `quest1_<name>_<part>.c`) |
| `src/v4l2shim/` | The video decoder (venus) for Steam's clients and Steam Link VR (vrlink's frames, poses, controls) |
| `src/vaapi/`, `src/chromium-hwvideo/` | VA-API on the video decoder, with the GBM and DRI3 that Chromium needs for it on X11; YouTube kept on H.264 |
| `src/xscreen/`, `src/qcam/`, `src/sbimu/`, `src/sbinput/` | Steam screen in VR, camera capture, IMU and controller tests |
| `src/q1splash/` | The boot logo (q1logo) and the boot animation player (q1splash), drawn straight on the panels |
| `src/q1desktop/` | q1apps: the apps Steam starts from its "+" menu, each window in a SteamVR overlay of its own, as on the Steam Frame |
| `src/q1qam/` | The "Oculus Quest" tab of Steam's quick menu (injected into Steam's UI) |
| `src/q1handviz/` | Meta's tracked hands drawn in SteamVR with Meta's hand mesh |
| `src/q1pairing/` | The backend of Steam's "Add controllers" page |
| `src/q1perfhud/` | Steam's performance overlay as a head-locked SteamVR overlay |
| `src/rpspectator/`, `src/q1screencast/` | Steam's "share your view" stream fed with the headset's view; the ScreenCast portal for Steam's X screen |
| `src/ksysgpu/` | The Adreno 540 in KDE's System Monitor |
| `src/memguard/`, `src/memtrim/` | Memory: ends the biggest app (Steam's UI renderer as the last resort) before the system freezes; Steam's UI gives freed heap back |
| `src/q1wmr/` | q1wmrd: Windows Mixed Reality motion controllers over Bluetooth (inputs, IMU, haptics, battery) for the SteamVR driver |
| `src/btsdpmtu/` | bluetoothd reads service records with a large MTU: WMR controllers work right after pairing |
| `src/q1denoise/` | The fan's noise filtered out of the microphone (a LADSPA plugin for PipeWire) |
| `src/q1led/`, `src/q1black/` | The power LED and its effects; a black frame on the panels while Monado is stopped |
| `src/frameid/`, `src/gamescopeid/`, `src/bionictls/` | Shims: the Steam client's Steam Frame checks, its gamescope check (quick menu tabs), Android's bionic TLS for libhybris |
| `src/mdptest/`, `src/vdectest/`, `src/lsetest/` | Tests of the display path, the video decoder and the kernel's LSE emulation |
| `src/qbridge/` | An older experiment (Monado frames handed to Meta's runtime under Android), unused natively |
| `tools/` | Build scripts (kernel, boot image, system image), helpers on the PC side; `tools/headset-dev/` debugging helpers |
| `release/` | Boot scripts for development (`fastboot boot` only) |
| `docs/` | Research notes, see below |
| `recon/` | The stock headset's configuration (kernel config, properties, partitions) |

## Documentation

| Page | Contents |
| --- | --- |
| [Steam Frame stack](docs/steamframe-stack.md) | How the Steam Frame's software is put together, and what the Quest needs from it |
| [SteamVR port](docs/steamvr-port.md) | Running Valve's arm64 SteamVR on the Quest 1 |
| [Steam on the GPU](docs/steam-gpu.md) | The Steam client UI on the Adreno |
| [Adreno Vulkan extensions](docs/adreno-vk-extensions.md) | The Adreno 540 driver's hidden extensions and timeline semaphores |
| [Headset IMU](docs/syncboss-imu.md) | Reading the IMU through SyncBoss, without Android |
| [Controllers](docs/controllers-native.md) | The Touch controllers through SyncBoss |
| [Controller pairing](docs/controller-pairing.md) | Steam's "Add controllers" page for the Touch controllers |
| [WMR controllers](docs/wmr-controllers.md) | Windows Mixed Reality motion controllers over Bluetooth (in progress) |
| [Hand tracking](docs/hand-tracking.md) | Meta's hand tracking in SteamVR: data path, the switch, the hands' look |
| [Lens](docs/quest1-lens.md) | Lens distortion, field of view and geometry |
| [Display path](docs/direct-scanout.md) | From SteamVR's frames to the panels, and the 72 Hz re-projection |
| [Steam Frame mode](docs/frame-mode.md) | Booting into Steam's VR shell like the Steam Frame, the boot logo and animation |
| [Steam Frame features](docs/frame-features.md) | The Steam Frame's Performance tab in Steam's quick menu, and how each item reaches the Quest |
| [Audio](docs/audio.md) | Speakers, microphone and volume buttons without Android |
| [Power LED](docs/power-led.md) | The power LED and its effects (q1-led): battery colours by default, RGB-tool effects for later |
| [6DoF](docs/tracking-6dof.md) | Running Meta's tracking service natively |
| [Tracking IPC](docs/tracking-ipc.md) | Talking to Meta's tracking service |
| [Passthrough](docs/passthrough.md) | The Steam Frame's room view from the Quest's tracking cameras |
| [Playspace](docs/boundary.md) | Floor, playspace and boundary, and Meta's map persistence |
| [Streaming](docs/streaming.md) | The hardware video decoder, Steam Link (2D and VR), the spectator stream, and how the stream's trembling was found and fixed |
| [Desktop mode](docs/desktop.md) | The Steam Frame's desktop as a SteamVR overlay, and the Remote Play spectator |
| [Bluetooth](docs/bluetooth.md) | The WCN3990's Bluetooth with BlueZ |
| [Installer](installer/README.md) | Download, build and flash from a PC |
| [Steam quick menu](docs/steam-quick-menu.md) | How our own tab could be added to Steam's quick menu (CEF remote debugging, Decky Loader's method) |
| [Performance](docs/performance.md) | Where the frame time goes, what was measured and tried |
| [Issues](https://github.com/nicolas-riera/Quest1-SteamOS/issues) | What is left to do, one GitHub issue per item (done work moves to the pages above; until 2026-12-15 this was `docs/todo.md`). To open one, pick a template; [CONTRIBUTING.md](CONTRIBUTING.md) says how to work on one |
| [SteamOS image](docs/rootfs-build.md) | What the system image holds, and the plan to build and install it reproducibly |
| [Phase 0](docs/phase0-recon.md) | First survey of the headset |

## Building

The boot image is built from public sources only: Meta's
[Quest kernel](https://github.com/facebookincubator/oculus-linux-kernel), Android's GCC 4.9
toolchain, Debian's BusyBox and this repository. On an x86_64 Debian or Ubuntu machine, or
in WSL:

```sh
tools/build-boot.sh kernel work kernel-out
tools/build-boot.sh image  work kernel-out boot-native-holo.img
```

The parts that run on the headset (Monado, the SteamVR driver, the Vulkan layer) are built
on the headset or cross-built in WSL. Their `build.sh` scripts and the `device/` scripts
show how.

## Related project

#### Quest 2:
- [URFAVF3MBOY/quest2-steamos](https://github.com/URFAVF3MBOY/quest2-steamos). Its author allowed this project to reuse its code; where it does, the code says so.

-----

#### Boarder projects:
- [overpressure](https://github.com/overpressure/): Linux and a SteamOS-compatible userspace for standalone VR headsets, on Valve's Steam Frame kernel.
- [continuumxr/frameshift](https://github.com/continuumxr/frameshift) runs Valve's SteamOS for the Steam Frame, unmodified, on Meta Quest headsets that are already unlocked.
- [Producdevity/reframed-vr](https://github.com/Producdevity/reframed-vr) is an independent operating system project to bring a SteamOS experience to standalone VR headsets.

------

#### kexec:
- [YusufOzmen01/quest-kexec](https://github.com/YusufOzmen01/quest-kexec) allows you to load a custom kernel without unlocking the bootloader of the headset. Not useful for this project (Quest 1 has its bootloader unlocked), but it is for some of the others projects.

Quest 2:
- [machachu56/quest-kexec-q2](https://github.com/machachu56/quest-kexec-q2) is a fork of YusufOzmen01/quest-kexec adapted for Quest 2.
- [coolquestkexec/quest2-kexec-port](https://github.com/coolquestkexec/quest2-kexec-port).
- [MandiHQ/Q2Kexec](https://github.com/MandiHQ/Q2Kexec).

Quest 3S:
- [coolquestkexec/quest3s-kexec-port/](https://github.com/coolquestkexec/quest3s-kexec-port/) is a port of YusufOzmen01/quest-kexec adapted for Quest 3S.

-----

#### ARM-based SteamOS ports:
- [armada-os/armada](https://github.com/armada-os/armada) brings Steam, FEX, Proton, and a full Linux desktop to supported ARM64 gaming handhelds.
- [MaSieS4Fun/SteamOS-ARM-SM8550](https://github.com/MaSieS4Fun/SteamOS-ARM-SM8550) is adapted for Qualcomm SM8550 / Adreno 740 handhelds.
- [hashtagbasit/Zaviya](https://github.com/hashtagbasit/Zaviya), formerly known as Unofficial SteamOS ARM Port.

-----

#### App-based:
- [amichyrpi/stearlight](https://github.com/amichyrpi/stearlight) is a full Steam Frame OS port with Proton, FEX, streaming, and standalone capability all in one app.
- [Droid-Deck/DroidDeck](https://github.com/Droid-Deck/DroidDeck) brings the SteamOS experience to Android: Steam Gaming Mode, full Linux desktop, integration with GOG, Epic Games, Xbox, and other storefronts, Steam VR, and more.

*Feel free to make an issue/pull request if you want your project added/edited/removed.*

## Safety

- Everything boots with `fastboot boot`. Nothing in this project flashes, erases or
  unlocks a partition yet. The planned installer's full mode will: it replaces Android, and
  never touches the boot chain, the firmware or the headset's own calibration
  ([installer/](installer/README.md)).
- The headset's own Android partitions are only mounted read-only.
- The Linux system lives in a file on the data partition. A factory reset deletes it, and
  the headset is back to stock.
- Back up your headset's partitions before experimenting anyway.

## Legal

This project is not affiliated with, endorsed by or sponsored by Meta, Valve or Microsoft.
Oculus, Quest and Horizon are trademarks of Meta Platforms. Steam, SteamVR, SteamOS and Steam
Frame are trademarks of Valve Corporation. Windows and Windows Mixed Reality are trademarks of
the Microsoft group of companies.

Windows Mixed Reality motion controllers are supported by this project's own code, so that
hardware people own keeps working. It contains no Microsoft code, driver, firmware or file, and
needs none: the controllers' protocol comes from the open source Monado project, and each
controller's LED layout is read from the controller itself. Microsoft's driver was only studied
to learn how the controllers behave ([wmr-controllers](docs/wmr-controllers.md)).

No firmware, library or software from Meta, Valve or Microsoft is included in this repository or in
its releases: the installer downloads them on your own machine,
from Valve's servers and from Meta's last Quest 1 update image.

## Contributors

<a href="https://github.com/nicolas-riera/Quest1-SteamOS/graphs/contributors">
  <img src="https://contrib.rocks/image?repo=nicolas-riera/Quest1-SteamOS" alt="Contributors" />
</a>

## Star History

<a href="https://www.star-history.com/?repos=nicolas-riera%2FQuest1-SteamOS&type=date&legend=bottom-right">
 <picture>
   <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/chart?repos=nicolas-riera/Quest1-SteamOS&type=date&theme=dark&legend=bottom-right" />
   <source media="(prefers-color-scheme: light)" srcset="https://api.star-history.com/chart?repos=nicolas-riera/Quest1-SteamOS&type=date&legend=bottom-right" />
   <img alt="Star History Chart" src="https://api.star-history.com/chart?repos=nicolas-riera/Quest1-SteamOS&type=date&legend=bottom-right" />
 </picture>
</a>

## License

MIT ([LICENSE](LICENSE)), except the kernel changes (`kernel/`), GPL-2.0-only like Linux, and
the Monado changes (`src/monado/`, `src/qbridge/monado/`), BSL-1.0 like Monado.
