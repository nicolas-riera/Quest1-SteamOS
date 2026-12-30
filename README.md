# SteamOS on the Oculus Quest

[![Discord: Monterey Club](https://img.shields.io/badge/Discord-Monterey%20Club-5865f2?logo=discord&logoColor=white)](https://discord.gg/YsuQsVcck8)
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
> script and this README were written by an AI, directed by a human who did not write the
> code, but has been tested on real hardware, on several headsets, by several people.

![banner](docs/readme_banner_RxVReality.jpeg)  
*(Source : [RxVReality](https://www.reddit.com/user/RxVReality/))*

![SteamOS on the Oculus Quest: Steam, the desktop, games on the headset and from a PC](docs/steamos-on-quest.webp)

**Native SteamOS on the Oculus Quest 1**, the way the Steam Frame runs it: Valve's SteamOS
(Holo, arm64) boots directly on the headset as the main system, with no Android underneath.
SteamVR runs on the headset itself. Head tracking, the panels, the controllers and the
Wi-Fi are driven natively.

## New in 0.2.0

- **Your Quest games run faster**: Beat Saber's hardest songs have about 58 pictures a second instead of 48, and the view stays steady at 80, 90 and 104 Hz
- **Many more Quest games run**, from the very first 32-bit ones to Pistol Whip and POKER VR, in your own language when they have it
- **PC games on the headset itself, without a PC** (experimental): install a small Windows game from your Steam library and press Play
- **OpenGL games on the graphics chip**: Geometry Dash went from 24 to 59 pictures a second
- **About 400 MB more memory for your games**, out of the headset's 4 GB
- **The Steam Frame's own performance overlay**, in VR and on flat games
- **Scroll with your bare hands** in the menus: pinch your thumb and middle finger, then move up or down. And each controller shows its side and battery on its handle

And [everything that was fixed](https://github.com/nicolas-riera/Quest1-SteamOS/releases/latest).

## What works

### Hardware

| Part | State |
| --- | --- |
| Display | Both panels with lens correction and re-projection, brightness from SteamVR, "Reduce black smearing" in its settings ([direct-scanout](docs/direct-scanout.md)) |
| Refresh rate | 60 Hz (experimental on AUO screens) and 72 Hz; on headsets with Samsung screens, 80 Hz and 90 Hz (experimental) and 104 Hz (very experimental) too, from SteamVR's settings or the quick menu ([direct-scanout](docs/direct-scanout.md)) |
| Lenses | The physical IPD slider |
| Head tracking | 6DoF, with Meta's tracking service ([tracking-6dof](docs/tracking-6dof.md)) |
| Touch controllers | 6DoF, buttons, sticks, vibration; each one with its charge and serial number, and Forget, in the VR settings |
| Cameras | Head and controller tracking, hand tracking, the room view (passthrough); mains frequency 50/60 Hz |
| Speakers and microphone | Speakers, two headphone jacks, microphone with echo cancellation, volume buttons ([audio](docs/audio.md)) |
| Proximity sensor | Panels off when the headset is taken off |
| Battery and power | Real sleep with the power button or when the headset is left off, wake by putting it on; battery level and time to full; the charge shown on the screens while it charges switched off ([sleep](docs/sleep.md)) |
| Cooling | CPU scaling and fan curve; the fan at full while a hot headset powers off |
| Video decoder | Hardware H.264, HEVC and VP9 (FFmpeg, VLC, Chromium, Steam Link) |
| Wi-Fi | Yes |
| Bluetooth | Sound to headphones and speakers, mice, keyboards and gamepads, the sign-in from Steam's phone app ([bluetooth](docs/bluetooth.md)) |
| USB-C | Charging, network and serial console to a PC, USB drives |

### Software

| Part | State |
| --- | --- |
| Boot | SteamOS with systemd, no Android underneath; the Steam Frame's logo and boot animation ([frame-mode](docs/frame-mode.md)) |
| Steam Frame mode | Steam sees the headset as a Steam Frame; its VR UI is the main panel ([frame-mode](docs/frame-mode.md)) |
| Hand tracking | Hands, pinch to click, thumb and middle finger to scroll, laser, taking over by themselves when the controllers are put down, with Meta's v72 hand tracking from the Quest 2's public update ([hand-tracking](docs/hand-tracking.md)) |
| Passthrough | The Steam Frame's room view, also during a stream, and a dark view where the controllers' lights shine ([passthrough](docs/passthrough.md)) |
| Playspace | Floor height found by itself, boundary, SteamVR's room setup ([boundary](docs/boundary.md)) |
| Quick menu | Performance tab, with the Steam Frame's own overlay, and an Oculus Quest tab (hands or controllers, the power LED) ([steam-quick-menu](docs/steam-quick-menu.md)) |
| Memory | Steam, SteamVR and a stream in 4 GB, with a guard that ends the biggest app before the system freezes ([performance](docs/performance.md)) |
| Steam Link | PC games streamed in 2D and in VR, decoded in hardware ([streaming](docs/streaming.md)) |
| PC games on the headset itself | Experimental: small Windows games installed from Steam, few tried ([pc-games](docs/pc-games.md)) |
| OpenGL | On the graphics chip, in Steam and in Desktop mode ([freedreno-kgsl](docs/freedreno-kgsl.md)) |
| Web browser | Chromium with hardware H.264 (YouTube up to 1080p60) |
| Desktop mode | KDE Plasma in VR, apps in their own windows, fastfetch in its terminal ([desktop](docs/desktop.md)) |
| Spectator | Steam's "share your view" |
| Access | SSH over USB or Wi-Fi, serial console over USB; from the PC app, the headset's files as a disk and its terminal |
| Updates | From Steam's settings, on the headset itself; a version that does not start goes back to the one before ([updates](docs/updates.md)) |
| Languages | The headset's own settings and menus in Steam's language, 29 of them, and the Quest games that have it ([headset-languages](docs/headset-languages.md)) |

### Bonus

| Part | State |
| --- | --- |
| Power LED colours | Any colour and effects, from the quick menu's Oculus Quest tab; its own animations while the headset starts, restarts and shuts down ([power-led](docs/power-led.md)) |
| Quest 2 controllers | 6DoF, buttons and thumb rest, with their own model in SteamVR, also over Steam Link; next to the Quest 1's, the last one a button was pressed on is the one in use. ([controllers-native](docs/controllers-native.md)) |
| Windows Mixed Reality controllers | Reference, Samsung Odyssey and HP Reverb G2 controllers over Bluetooth, two at once or next to a Touch controller: 6DoF tracked by the headset's cameras, also over Steam Link ([wmr-controllers](docs/wmr-controllers.md)) |
| PlayStation VR2 Sense controllers | Over Bluetooth, tracked by the headset's cameras in 6DoF, with their own models ([controllers-psvr2](docs/controllers-psvr2.md)) |

## The PC app

One program for Windows, Linux and macOS that installs SteamOS on the headset and looks after it: a backup of the headset before it is
erased, the saves of its Quest games kept for Encore, its files as a disk of the PC, its terminal, updates, repairs, and the way back to Horizon OS. How it looks and works: [docs/app.md](docs/app.md).

## Encore: the Quest games you own

> **Experimental.** Many games run, some do not start or run slowly: [docs/quest-games.md](docs/quest-games.md) says what was tried.

Encore is a small app on the headset for the Quest 1 games of your own Meta account: sign in on Meta's own page, then install,
play and uninstall them, in SteamVR. It also installs APK files that you bring. A game's code, 64-bit or 32-bit, runs on the headset's own processor, with its own graphics driver and no
Android underneath, and each installed game gets its entry in your Steam library.

- The games of Meta's store need a Meta account and must be yours. Encore goes round no protection: it asks Meta at each
  start, and a game your account does not own does not start. So those games are not played offline.
- An APK of your own (a streaming client, a port of a game made for the Quest 1...) is taken from the headset's Downloads,
  from what you copied from your PC or from a USB stick: alone, or in a ZIP or a folder with its data files. It needs no Meta
  account, unless Meta's store sells the app: then the account that owns it.
- The library shows all the games, the installed ones or the others, and a page follows the downloads, several one after the other.
- It asks once whether it may send how a game ran (frames per second, how it ended), without a name, an account or a device
  number; until you agree nothing is sent. A game's page then shows how it runs for others ([docs/game-reports.md](docs/game-reports.md)).
- Whether the store sells an APK's app is looked up in [OculusDB](https://oculusdb.rui2015.me), a community's public database,
  which is sent the package's name only.
- It uses Meta's private web services with your own sign-in, from a program that is not Meta's: Meta's terms may forbid it,
  and Meta can break it at any time.
- Its game engine is made from [Venture](https://github.com/Villagers654/Venture), by Villagers654 and its contributors, and is
  under GPL-3.0-or-later like it; the app itself is MIT.

## For developers

How the system is put together, the repository layout, the engineering notes of each area and how to build:
[docs/development.md](docs/development.md). To build the PC app: [app/README.md](app/README.md#build).
The rules for working on the headset are in [AGENTS.md](AGENTS.md);
[CONTRIBUTING.md](CONTRIBUTING.md) says how to send a change, and the open work is in the
[issues](https://github.com/nicolas-riera/Quest1-SteamOS/issues).

## Related projects

#### Quest 2:
- [URFAVF3MBOY/quest2-steamos](https://github.com/URFAVF3MBOY/quest2-steamos). Its author allowed this project to reuse its code; where it does, the code says so.

-----

#### Broader projects:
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

- The installer replaces Android: it erases the headset's data and its two system partitions, and writes its boot image. It never
  touches the boot chain, the firmware or the headset's own calibration ([installer/](installer/README.md)).
- Before that, the app offers a backup, which it can put back later. Without one, it brings back Horizon OS as new.
- An installed system updates itself, and goes back to the version before when a new one does not start
  ([docs/updates.md](docs/updates.md)).
- For development, `fastboot boot` starts everything from memory and writes nothing.

## Legal

> [!WARNING]
> **Use it at your own risk.** SteamOS is by nature an open, unlocked system, and installing it replaces the headset's own.
> This project comes as it is, without warranty of any kind. Its author and its contributors are not responsible for your
> headset, as far as the law allows it: not for damage, lost data, a lost warranty or a headset that no longer starts
> (a "brick").

This project is not affiliated with, endorsed by or sponsored by Meta, Valve or Microsoft.
Oculus, Quest and Horizon are trademarks of Meta Platforms. Steam, SteamVR, SteamOS and Steam
Frame are trademarks of Valve Corporation. Windows and Windows Mixed Reality are trademarks of
the Microsoft group of companies. PlayStation is a trademark of Sony Interactive Entertainment.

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

MIT ([LICENSE](LICENSE)), except the kernel changes (`kernel/`), GPL-2.0-only like Linux,
the Monado changes (`src/monado/`, `src/qbridge/monado/`), BSL-1.0 like Monado, and Encore's game
engine, GPL-3.0-or-later like Venture, which it is made from.
