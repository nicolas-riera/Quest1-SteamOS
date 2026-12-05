# SteamOS on the Oculus Quest

[![Device: Oculus Quest](https://img.shields.io/badge/device-Oculus%20Quest-1c1e20)](#what-works)
[![SteamOS Holo arm64](https://img.shields.io/badge/SteamOS-Holo%20arm64-1a9fff?logo=steam&logoColor=white)](docs/rootfs-build.md)
[![SteamVR 2.19.3](https://img.shields.io/badge/SteamVR-2.19.3-1a9fff?logo=steam&logoColor=white)](docs/steamvr-port.md)
[![License: MIT](https://img.shields.io/badge/license-MIT-green)](LICENSE)
[![Last commit](https://img.shields.io/github/last-commit/nicolas-riera/Quest1-SteamOS)](https://github.com/nicolas-riera/Quest1-SteamOS/commits/main)
[![Stars](https://img.shields.io/github/stars/nicolas-riera/Quest1-SteamOS?style=flat)](https://github.com/nicolas-riera/Quest1-SteamOS/stargazers)
[![Written by Claude](https://img.shields.io/badge/written%20by-Claude-d97757?logo=anthropic&logoColor=white)](#steamos-on-the-oculus-quest)

> **Disclaimer: this whole project was entirely vibecoded.** Every line of code, every
> script and this README were written by an AI (Claude), directed and tested on real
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

SteamOS, SteamVR, Steam and Meta's tracking software belong to Valve and Meta. None of them
are in this repository or in its releases: the installer downloads them on your own machine,
from Valve's servers and from Meta's last Quest 1 update image.

<img src="/docs/q1boot.webp" width="215" loading="lazy" alt="Quest 1 booting SteamOS">

## What works

| Part | State |
| --- | --- |
| Boot | Linux 4.4 (Meta's kernel with backports for systemd 258), then SteamOS Holo with systemd as PID 1. The Steam Frame's logo replaces Meta's about 3.5 s into the boot, then the Steam Frame's boot animation plays with its sound. No Android |
| Steam Frame mode | Steam and SteamVR start in the Steam Frame's mode: Steam recognises the headset as a Steam Frame and its VR UI is the main panel |
| Display | Both panels at 72 Hz with Meta's lens distortion model and chromatic correction, a zero-copy path to the display controller, and a 72 Hz rotational re-projection in [Monado](https://monado.freedesktop.org/). SteamVR's head-locked HUD (volume, IPD) is drawn apart from the re-projection, so it stays steady. The panels light at once, with a fresh picture, when the headset is put on |
| Brightness | SteamVR's own brightness setting (dashboard and Steam's quick menu), applied in the display controller with the panels' factory calibration so both eyes match |
| SteamVR settings | An "Oculus Quest" page in SteamVR's settings, with a button that clears the spatial anchor map |
| Quick menu | Steam's quick menu with the Steam Frame's Performance tab, and an "Oculus Quest" tab of our own (hand tracking, the power LED's colour and effects) |
| Head tracking | 6DoF with Meta's own tracking service, run natively from the headset's partitions |
| Controllers | Touch controllers with Meta's tracking (6DoF, with Meta's prediction), buttons, triggers, grips, sticks and vibration |
| Hand tracking | Meta's hand tracking in SteamVR: Meta's hand model, the pinch as a click and a laser from the hand, a switch between hands and controllers in Steam's quick menu. Not passed to PC games over Steam Link VR. See [docs/hand-tracking.md](docs/hand-tracking.md) |
| IPD | The physical IPD slider is read live and sets SteamVR's eye separation |
| Audio | Speakers and microphone through PipeWire, with the volume buttons; the microphone with echo cancellation and noise suppression (running only while something records) |
| Sensors | The proximity sensor turns the panels off when the headset is removed |
| Heat | The CPUs scale their clock with the load, and the fan's speed follows the temperature (it never stops while the system runs) |
| Playspace | The Steam Frame's room setup: floor height and drawing the boundary |
| Passthrough | The Steam Frame's room view with the tracking cameras: 3D view, tint colour, double click on the Steam or Oculus button to toggle it. During a Steam Link VR stream the room shows under the PC's picture where the PC keys it out |
| Power | Power button to Steam (sleep, power menu), shutdown and restart from Steam, battery levels, power LED, Meta's charging sound when the charger is plugged in (can be turned off in SteamVR's Oculus Quest settings) |
| Identity | The system reports itself as SteamOS on an Oculus Quest (os-release, host name) |
| GPU | The Adreno 540 Vulkan driver runs natively through libhybris |
| Access | USB network (`ssh root@192.168.77.1`), a serial console over USB, native Wi-Fi |
| Bluetooth | The WCN3990's Bluetooth with BlueZ, like the Steam Frame: the controller comes up with the headset's own address and finds devices (pairing to test). See [docs/bluetooth.md](docs/bluetooth.md) |
| Desktop mode | The Steam Frame's desktop (nested KDE Plasma with Dolphin, Konsole, Discover...) from Steam's "+" menu, shown as a SteamVR overlay with the laser, scroll and keyboard; apps in windows of their own in VR, USB drives (exFAT, NTFS, ext4, FAT), KDE's System Monitor with the GPU's load. See [docs/desktop.md](docs/desktop.md) |
| Video decode | The headset's hardware video decoder (venus) for H.264 and HEVC, through V4L2: FFmpeg and VLC with `q1-hwdec <program>` |
| Steam Link (2D) | A PC game streamed to the headset in Steam's 2D stream, decoded in hardware, with the decoded frames going to the GPU without a copy (about 17% of a CPU core at 1080p60). See [docs/streaming.md](docs/streaming.md) |
| Steam Link VR | The PC's VR games streamed to the headset, decoded in hardware, with a new picture every frame at 72 Hz, a sharp centre, a picture that stays steady as the head moves, and every controller button. The picture is composited straight into the display's re-projection, and the room view can be turned on during a stream. See [docs/streaming.md](docs/streaming.md) |
| Spectator | Steam's "share your view" stream of the headset, encoded in hardware at about 35 fps |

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
| `kernel/` | The kernel patches on top of Meta's published source (`quest1-kernel.patch` with the backports, plus Bluetooth, the fan curve, SteamVR's GPU upload rings allocated on first use, the ION pool cap, the display's pipe ownership, shorter boot speed tests, and smaller fixes), the config additions and the LSE atomics emulation |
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
| `src/xscreen/`, `src/qcam/`, `src/sbimu/`, `src/sbinput/` | Steam screen in VR, camera capture, IMU and controller tests |
| `src/q1splash/` | The boot logo (q1logo) and the boot animation player (q1splash), drawn straight on the panels |
| `src/q1desktop/` | q1apps: the apps Steam starts from its "+" menu, each in a SteamVR overlay of its own, as on the Steam Frame |
| `src/q1qam/` | The "Oculus Quest" tab of Steam's quick menu (injected into Steam's UI) |
| `src/q1handviz/` | Meta's tracked hands drawn in SteamVR with Meta's hand mesh |
| `src/q1pairing/` | The backend of Steam's "Add controllers" page |
| `src/q1perfhud/` | Steam's performance overlay as a head-locked SteamVR overlay |
| `src/rpspectator/`, `src/q1screencast/` | Steam's "share your view" stream fed with the headset's view; the ScreenCast portal for Steam's X screen |
| `src/ksysgpu/` | The Adreno 540 in KDE's System Monitor |
| `src/memguard/`, `src/memtrim/` | Memory: ends the biggest app before the system freezes; Steam's UI gives freed heap back |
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
| [To do](docs/todo.md) | What is left to do (done work moves to the pages above) |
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

## Contributing

Read [AGENTS.md](AGENTS.md) first, whether you work by hand or with an AI agent: the headset's safety rules, what
may and may not go into the repository, how to build, install and restart things on the headset, and how changes
are verified there.

## Related project

[quest2-steamos](https://github.com/URFAVF3MBOY/quest2-steamos) runs SteamOS on the Quest 2. Its
author allowed this project to reuse its code; where it does, the code says so.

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

This project is not affiliated with, endorsed by or sponsored by Meta or Valve. Oculus,
Quest and Horizon are trademarks of Meta Platforms. Steam, SteamVR, SteamOS and Steam Frame
are trademarks of Valve Corporation.

No firmware, library or software from Meta or Valve is included in this repository or in
its releases.

## Contributors

<a href="https://github.com/nicolas-riera/Quest1-SteamOS/graphs/contributors">
  <img src="https://contrib.rocks/image?repo=nicolas-riera/Quest1-SteamOS" alt="Contributors" />
</a>

## License

MIT ([LICENSE](LICENSE)), except the kernel changes (`kernel/`), GPL-2.0-only like Linux, and
the Monado changes (`src/monado/`, `src/qbridge/monado/`), BSL-1.0 like Monado.
