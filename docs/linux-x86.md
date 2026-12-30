# Linux games made for PCs

2026-12-30, for [#69](https://github.com/nicolas-riera/Quest1-SteamOS/issues/69). A game that exists for Windows runs with our Proton
([pc-games.md](pc-games.md)). This page is about those that only exist for Linux, on x86. **Off, and nothing of it has run on the headset yet.**

Each fact says where it is from: **[M]** measured here on 2026-12-30, on a PC; **[H]** seen on the headset earlier ([games-scouting.md](games-scouting.md));
**[R]** read, in Valve's or FEX's sources; **[I]** inferred.

## What is missing

Steam runs such a game inside a Steam Linux Runtime, with its tool FEX-Emu, and downloads both by itself with the first one [H]. FEX-Emu then wants an x86 C
library and the entry points of the graphics in `/usr/share/guestos/fex-mesa`. On the Steam Frame that folder is part of the system: 7597 files, 996 MB [M]. Ours
does not have it, and the game ends at once. With the folder there and a test kernel, VVVVVV ran, started from Steam [H].

So one folder is missing, not a tool. What follows gets a small version of it, once a game needs it.

## The design

Chosen: **Steam's own FEX-Emu stays what runs the game, and the folder it looks for is fetched as Steam gets FEX-Emu.**

1. Somebody installs a Linux game. Steam downloads the runtime and FEX-Emu with it, as on the Frame.
2. `quest1-linux-x86.path` sees `steamapps/common/FEX-Emu`, and `quest1-linux-x86.service` fetches 618 files, 90 MB, out of Valve's public image of the Frame
   (`installer/linux_x86.py`). Steam shows a notice as this begins and as it ends (or stops, or lacks room).
3. `/usr/share/guestos/fex-mesa` leads to them. The game starts from then on; nothing had to be chosen.

A game started before step 3 is done ends at once, as today; the notice says why. The download is in pieces that are each checked against Valve's index, and
each file against the sha256 of `installer/linux-x86.json`. It goes on where it was after a cut, and is asked again every 2 minutes without a network. It lies in
`/var/lib/quest1/linux-x86`, shared by the versions of the system, so an update of ours downloads only the files that changed. `quest1-linux-x86 off` takes it all away.
None of Valve's files is in this repository or its releases: the list has names, sizes and hashes.

### The other ways

| | For | Against |
| --- | --- | --- |
| **A compatibility tool of ours**, in `compatibilitytools.d`, that fetches the folder at a game's first start | Its place in Steam's list; it could show its own progress | It must be chosen for each game, by hand or by our patch. A tool names one other to be wrapped in, `require_tool_appid` [R]: the runtime **or** FEX. Whether Steam adds FEX to a tool that is not its own is not known; it adds it in its own code (`adding FEX dependency to`, in steamclient) [H]. It would copy what Steam's chain does already, and miss what Valve changes in it |
| **The folder FEX-Emu looks for** (chosen) | Nothing to choose, nothing of Valve's changed. VVVVVV ran this way [H]. `STEAM_COMPAT_GRAPHICS_PROVIDER` and its file format are documented by Valve [R] | The first start can come before the end of the download |
| **An app or depot of ours in Steam** | Steam's own downloads page, updates, removal | Not possible for a third party. The list of Steam's tools is the app information of app 891390 "SteamPlay 2.0 Manifests", which comes from Valve [R: steam-runtime-tools, `docs/steam-compat-tool-interface.md`]; a depot needs an app of a Steamworks partner. In `compatibilitytools.d` Steam lists a folder; it downloads nothing for it [R] |

What a tool of ours **can** have from Steam on demand is one tool of Valve's: with `require_tool_appid` Steam gets the runtime. "Proton with DXVK-Sarek" does it
(4185400) [H]. Proton gets its runtime the same way.

### Steam's own switches for the graphics

The small folder has no graphics driver for x86, so OpenGL and Vulkan must go to the headset's own drivers: FEX calls that thunks. Steam has the switches
in a game's properties, for the Frame: `ThunksDB_GL` and `ThunksDB_Vulkan`, **off** unless set, and `Multiblock`, on [R: the client's scripts]. They are set
with `SteamClient.Apps.SpecifyCompatExperiment(appid, "ThunksDB_GL:1,ThunksDB_Vulkan:1")`. `q1-steamui-patch` (class `LinuxGames`) does so once for each such
game, and leaves one alone where somebody has set something. Steam's current client for arm64 has all these names [M: `tools/ci/steamui_check.py`].

This replaces a part of what pull request 289 puts into Valve's `fex-compat-tool`: that wrapper sets `ThunksDB_Vulkan:1` when Steam gives nothing, and Terraria's
`FEX_MULTIBLOCK=0` is the third switch. What is left for the wrapper is `LD_AUDIT`, for Meta's Vulkan driver. To look at for it: `PRESSURE_VESSEL_EMULATOR` names an
`emulator.json` that goes before Steam's `STEAM_COMPAT_EMULATOR`, and that file has an `environment` [R]. One of ours could name Valve's FEX and set
`LD_AUDIT`, with no file of Valve's replaced. Whether Steam's FEX-Emu is started that way is to be seen on the headset (step 6 below).

### A game that has a Windows build too

It should run with our Proton: that works today, with neither FEX's Linux side nor another kernel. Steam prefers the Linux build (Terraria was started that way [H]).

- By hand: the game's Properties, Compatibility, "Proton with DXVK-Sarek". Steam then downloads the Windows build.
- By itself: class `Compat` of `q1-steamui-patch` leaves alone a game that runs without Proton. It would also take one whose tool is a `steamlinuxruntime`
  (not `-arm64`) and whose details have `windows` in `vecPlatforms` [R: the client's scripts], with the same `SpecifyCompatTool`. Not done: Steam downloads such a game
  a second time if the Linux build is there already, which is the maintainer's to decide.

## What is taken

`tools/linux-x86/mklist.py` makes the list: it starts from the libraries that Steam's container looks for by name in a "graphics provider" [R: pressure-vessel,
`runtime.c`], follows what each asks for, and adds a few programs. Run it again when `installer/sources.json` moves to another image of the Frame; a test says so.

| | On the storage | To download |
| --- | --- | --- |
| The Frame's whole folder | 996 MB | ~348 MB |
| **The list** | **90 MB**, 618 files | **56 MB**, with Valve's index and the pieces' other contents |

[M], the whole folder by a listing of the image the same day. The 56 MB took 29 s on a PC; the program's memory went to 114 MB.

**Left out**

- Mesa for x86 and LLVM (~450 MB): Turnip has no Adreno 5xx, and Freedreno in x86 would run translated. With them goes drawing on the CPU: a game whose thunks are
  off has no graphics at all.
- Go, D and Fortran, the sanitizers, ICU, Mesa's debugging tools, Python, time zones, terminals: nothing in the list asks for them.
- OpenSSL, libxkbcommon, libXext...: the container has its own, and took none of them from the folder [M].

**What cannot be left out**

- The C library, its loader and `ldconfig`, `ldd`, `localedef`, `iconv`'s modules, for 64 and 32 bits: Valve's containers have an older one (sniper: 2.31) and take the
  newer of the two whole. Many older Linux games are 32-bit.
- `libGL`, `libGLX`, `libEGL`, `libGLESv2`, `libOpenGL`, `libvulkan`, `libdrm` and libX11 under them: FEX puts its thunk in the place of a file that the game has found.
  The names must be there, whoever answers.
- **`libstdc++`, 43 MB of the 90, and `dri/libdril_dri.so`, a stub that nobody uses.** FEX's thunks for OpenGL and Vulkan want `GLIBCXX_3.4.29`; sniper has 3.4.28. On the
  Frame the newer one gets into the container as something Mesa's drivers ask for. Without them it does not, and the thunks do not load [M, with FEX 2612.1 of its Ubuntu
  archive; Valve's own build is to be looked at]. The stub is the smallest file of the folder that counts as a driver and asks for `libstdc++`.

**Tried** [M], on an x86 PC, where all of this runs without FEX: every library of the list finds what it asks for; Valve's sniper container (3.0.20261110),
started by its own `_v2-entry-point` with this folder as its graphics provider, starts without a warning, takes some 30 libraries for each of the two architectures from it, and `libGL`, `libEGL`, `libvulkan`
and SDL2 load inside. The three thunk libraries (OpenGL in 64 and 32 bits, Vulkan) find all they need, and do not without the stub.

**Not covered:** Vulkan in a 32-bit game (FEX has no thunk for it [R]); a game that draws through EGL (FEX builds a thunk, but its table of files has none for it [R]); the
soldier and Steam Linux Runtime 4 containers, not tried.

## The kernel

FEX's Linux side needs three patches that only the test kernel has (`Q1_FEX=1`). On a release `quest1-linux-x86 on` says what the kernel lacks and stays off, and nothing
is downloaded: the kernel is asked, not its version. Whether each could be in every release:

| Patch | What it changes for other programs | Judgement |
| --- | --- | --- |
| `mmap-fixed-noreplace.patch`, 11 lines | Only calls with a flag that 4.4 ignores today. A program that passes it already expects this answer | **Yes.** It is what Linux 4.17 does. In QEMU it answered right in each case [H] |
| `cpuid-emul.patch` and `cpuid_emul.c`, ~150 lines | **Every program**: with `HWCAP_CPUID` announced, glibc reads the CPU's registers before `main`, one trap each. Others choose code by them: OpenSSL, FFmpeg, Wine | **Likely, after a run of the whole system.** Two differences from Linux 4.11 [R]: the values are those of the CPU that the program is on, where Linux gives what all CPUs have in common (the Kryo 280 has two kinds); and fields that Linux hides are shown. Both can be closed by a mask. To measure: Steam's start, and that Steam, SteamVR, Encore and the tracking run as before |
| `openat2.patch`, ~110 lines | A program that asks for `RESOLVE_IN_ROOT` gets a yes, where it got "no such call" and took its own careful way | **Not as it is.** The real call refuses to follow `/proc`'s magic links (`EXDEV`); 4.4's `nd_jump_link` follows them, out of the root [R]. The programs that ask are mostly those that keep a container in [I]: they would trust an answer that is weaker than their own way. FEX itself expects `EXDEV` there, and has code for it [R]. With that refused in the patch, and a test, it could go in |

They add a few KB. None touches the graphics or the tracking. The default is unchanged.

## What is there

| | |
| --- | --- |
| `installer/linux_x86.py`, `linux-x86.json` | the command `quest1-linux-x86 on / off / fetch / verify / status`, and the list |
| `device/holo-linux-x86.sh` | the command and its two units, off until `quest1-linux-x86 on` |
| `device/q1-steamui-patch.py`, class `LinuxGames` | the notices, and the thunks. Does nothing without the status file that the service writes |
| `tools/linux-x86/mklist.py` | makes the list |
| `tests/test_linux_x86.py` | a cut, a wrong piece, a wrong file, no room, no network, a second start, a new list, a damaged file, removal, a kernel that cannot |

The program fetched the real files from Valve's server into a folder on a PC, found a damaged one and fetched it again [M].

## On the headset, in this order

1. On today's kernel: `quest1-linux-x86 on` prints what is missing and ends with 3; `quest1-linux-x86 status` says off.
2. `Q1_FEX=1 tools/build-boot.sh kernel work ko-fex`, `tools/build-boot.sh image work ko-fex out/boot-fex.img`, then `fastboot boot out/boot-fex.img`. In RAM only.
3. The development headset has the whole folder: `mv /userdata/fex/ArchLinux /userdata/fex/ArchLinux.whole` and `rm /usr/share/guestos/fex-mesa`, or it is used instead.
4. This branch as a local version (`tools/pack-local.py`, the app), then `quest1-linux-x86 on`. If FEX-Emu is there already the download starts: `journalctl -fu quest1-linux-x86`. Note its
   time and `MemAvailable`. Is FEX-Emu there on a headset that never had a Linux game? Then the trigger is too early.
5. VVVVVV (70300), without pull request 289. Its Properties, Compatibility: both thunks are on (without them it has no OpenGL now). Does it start and draw? Were the notices seen, in VR?
6. In `steamapps/common/FEX-Emu`: `ls *.json` (an `emulator.json`?), and `readelf -V` on `GuestThunks/libGL-guest.so`: which `GLIBCXX`?
7. While it runs, its `/proc/PID/maps` has `libGL-host.so` and Freedreno's driver. OpenGL needs no Meta driver, so none of 289's
   `LD_AUDIT` [I]. Pictures a second, and a look at the picture. Vulkan games come after that, with 289.
8. `quest1-linux-x86 off`: `/var/lib/quest1/linux-x86` has only `lock`. Then step 3 undone.

It can be on for everybody once 5 and 7 are good and the three patches are in the release's kernel.
