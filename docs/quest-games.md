# Quest 1 games one owns: Encore

Issue #168. The Quest 1 games of one's own Meta account, played on SteamOS, through a small app of ours. Not in the releases yet:
`device/holo-encore.sh` is not called by `install-image.sh`. Marks: **[M]** measured on the headset, **[T]** tested on the PC, **[R]** read in the
source or the binaries, **[G]** guessed.

**The rule**: no copy, no way around a check. A game that the account does not own does not start.

## In short

- **Encore** (`src/encore`, MIT, C++) is a window drawn with cairo and pango: sign in on Meta's own page, the library, install, play,
  uninstall, and the reason when a game does not start. Steam's library follows by itself. Nothing of it runs once it is closed.
- **Its engine** (`src/questgames`, GPL-3.0-or-later) is made from [Venture](https://github.com/Villagers654/Venture): the game's arm64 code runs on the
  headset's CPU itself, with no Android under it. Two programs, `encore-engine` (a game) and `encore-cli` (the account, the store, the
  downloads). The app speaks to them as separate programs.
- **Its other half**, 67 MB, comes from Venture's own release on the first use: the Java classes, a JRE, ANGLE, FFmpeg.

## What was tried on the headset

| Date | What | Result |
| --- | --- | --- |
| 2026-12-24 | Venture 0.3.2.1 as it is, `try.sh check` | [M] arm64 code on the CPU itself, system calls trapped by seccomp, 32-bit code possible, SteamVR's OpenXR 2.19.3 accepts version 1.0 with `XR_KHR_vulkan_enable2` |
| 2026-12-24 | `try.sh run hello-vk` | [M] refused: our plan.json had a source that the engine does not know. Fixed, to be run again |

On the PC the same night [T]: our engine compiles and links for arm64 (`encore-engine` 30 MB, `encore-cli` 6 MB, `encore-app` 0.1 MB); under qemu both programs start,
find their other half as `encore-setup.py` puts it together, and refuse to play without an account; the app went through its pages in an X server with made-up
programs behind it, 14 MB resident of which 2 MB its own. **No game has run with it, nobody has signed in with it.**

`tools/headset-dev/questgames/try.sh` runs Venture's own release, unchanged, with three apps that their authors give away and that ask Meta
nothing: Khronos' `hello_xr` in Vulkan and in OpenGL ES (Apache-2.0), and QuakeQuest (GPL-2.0, with the shareware episode; VrApi, as the
first Quest games). First that, then our engine with the same apps (`OURS=FOLDER`), then a small game that the owner bought.

## Why Venture, and why not as it is

[lepton-prep.md](lepton-prep.md) (branch `feat/lepton-prep`) compared the ways: a Quest game wants Meta's VR library, Meta's platform library and Android's own;
Venture answers all three inside an ordinary Linux program. Its lines were counted for the choice between a cut-down derivative and our own:

| Part | Lines | Taken |
| --- | --- | --- |
| Translator of ARM code (`src/jit`) | 149,000 | no: this CPU runs the code |
| Steam's API for Android games (`hle/steam`) | 51,000 | no, see "Later" |
| Launcher, Android app and game, OpenXR layer | 38,000 | no: Encore, and `encore-cli` (400 lines) on the store code below |
| Android's Java classes | 56,000 | yes, compiled, from Venture's release |
| libc, NDK, VrApi, OpenXR, Vulkan, GLES, sound, Java bridge, linker | ~165,000 | yes |
| Meta's store, the account, the downloads (`src/common`) | 25,000 | most |

Writing the 165,000 lines again would take months and find the same games' oddities one by one. So: **a derivative, cut down**. It is kept as the
pinned commit, a list of what is deleted, patches and our own files, as Monado is here (`src/monado`): what we changed can be read in
a few pages, and a newer Venture is a new commit number and the patches that no longer apply. The first version of the owner's request was
Venture as a separate program; this replaces it.

### What was cut, and what differs

- `cut.txt` is the list. `files/` has what takes the place of a cut part: the CPU engine that is left
  (`cpu/native_only.cpp`), no mirror window (`xr/desktop_mirror.cpp`), no import of APKs (`library/no_import.cpp`).
- **32-bit games do not run**: they needed the translator. Meta asked for 64-bit in 2020; which old titles stay out is unknown.
- **For this CPU**: `-mcpu=cortex-a73`, atomics as exclusive pairs. Venture's build of the game's malloc (mimalloc) uses ARMv8.1's atomics, because
  its CMake file turns them on for every arm64 [R]; here each one is a trap into `kernel/lse_emul.c`. Turned off: 186 such instructions in Venture's program, 46 in ours,
  the rest in OpenSSL and the compiler's library, which ask the CPU first [R].
- **For 4 GB**: memory counts as short under 400 MB, not 2 GB; a Java heap of 512 MB at most with one collector thread; no sampling of the game's threads.
  An eye of 1216x1344 at 72 Hz, what Horizon OS gave these games, whatever SteamVR's own are. All [G] until measured.
- The store is asked for the version for the Quest 1 (`MONTEREY`); Venture asks for the Quest 3's.

### What the engine wants, and what is here

| Wanted | Here |
| --- | --- |
| Vulkan 1.1; ANGLE also `image_format_list` and `provoking_vertex` [R] | the driver's 1.1, and `QUEST1_VKSHIM_EMULATE=1` for the two, as for Chromium |
| Timeline semaphores, for SteamVR's client | our layer (`QUEST1_STEAMVR_COMPAT=1`) |
| OpenXR 1.0 with `XR_KHR_vulkan_enable2` | SteamVR [M]; named by `encore-run`, as the system's file leads to Monado |
| glibc 2.35, 4 KB pages, seccomp by address, memfd | yes [M, R] |
| `MAP_FIXED_NOREPLACE` (Linux 4.17), pidfd (5.3) | 4.4 ignores the first; the ranges are looked up as free just before [R]. The second has a fallback [R] |
| 39-bit addresses | planned for in `address_space.cpp`: 128 GB below 512 GB [R] |

## Ownership

What Venture does, read for this [R]: the game's own check (`ovr_Entitlement_GetIsViewerEntitled`) becomes a question to Meta about that
account, without a cache, and "not entitled" goes back to the game (`ovrplatform/provider.cpp`). A download asks first
(`meta/store.cpp`, `owned_plan`). An attestation that only a real Quest can give is refused. I found nothing that defeats a check.

But it does not see itself as the one that decides, and three things were not taken as they are:

1. **Its Play is "never a launch gate"**: a game that makes no check itself starts without being owned, for instance from an imported APK.
   `encore-cli play` asks Meta at each start, for every game, and starts nothing without a yes. No answer, no start: **offline play does not exist**.
   There is no import of APKs, from a file or from another headset.
2. **A paid add-on of unknown state was "entitled"** (when Meta's full list of files is missing). Here it is not, and without that list a game is not
   installed.
3. **Mods could replace the bought APK.** Taken out.

A free trial counts its time as on a headset, and ends. `tests/test_encore.py` holds these points.

**What is left to the owner before any release**: these are Meta's private web services, used with the user's own token by a program that is not
Meta's, and the engine tells games and Meta's store that the headset is a Quest (it is one). Meta's terms may forbid it, and Meta can
break it at any time.

## The app

- `encore` (sh) → `encore-app` (the window) → for each question a process of `encore-cli` or `encore-setup.py`, which answers
  one JSON object a line. `model.h` holds every decision and has no window: `test_model.cpp`. `gallery.cpp` draws the pages
  with made-up contents.
- **The account**: `encore-cli` alone has the token. It is in a file of mode 0600 (sealed, or in a keyring when there is one), never on a command line, never
  printed; the game gets answers through a pipe, not the token.
- **Signing in** happens on Meta's page in a browser; that page ends on an `oculus://` address, which has to come back. Two ways, both listening:
  the desktop's handler of such links (`encore-sign-in.desktop`: Chromium, Firefox), and Steam's own browser, always there, which has nothing to open
  them with: its debug port, on this headset alone, tells where the page wants to go. Only the page's navigation is asked for, never what is typed or sent, and only for
  Meta's pages. Not tried yet [G].
- **Memory**: a game asks for 1200 MB in `/run/user/1000/encore-wants-mb`; `q1-memguard` then compresses the web interfaces that nobody sees, at once and
  up to that much, instead of under 300 MB (`src/memguard/q1_webtrim.h`). The engine counts as an app: when memory runs out it goes first.
- **Steam's library follows by itself**, with nothing to press: Encore is in it from the first start of Steam (`quest1-encore.service`, once) and behind the
  dashboard's "+"; each installed game has its entry, with its name and pictures, and loses it when it is uninstalled. Added and removed with Steam's own
  functions (`SteamClient.Apps`, those that its own page and Decky's plugins call) through its debug port, as our tab in the quick menu; if a new Steam lacks
  them, by SteamOS's older way (a `.desktop` file and a `steam://` link), which cannot remove. An entry taken out by hand stays out. Tested against a made-up
  Steam [T], not on the headset: the names and arguments of Steam's functions are from memory [G].
- A game started from Steam has no window of ours: `encore play ID`, with the same question to Meta. If it does not run, the window opens on its page with the
  reason.
- Words in the 29 languages: `src/q1lang/lang`, `encore.*`.

### The games' pictures

2026-12-24. They are Meta's own, on Meta's public delivery servers (WebP, addresses signed for some days). What a store page showed that day:

| Kind | Size | Where it goes |
| --- | --- | --- |
| landscape | 720x405, 2560x1440 on the game's page | the tiles; Steam's header (920x430) |
| hero | 2048x614 | Steam's hero (1920x620) |
| portrait | 360x515 | Steam's capsule (600x900) |
| square | 720x720 | the next best for the capsule and the icon |
| icon | | Steam's icon |
| logo | transparent | Steam's logo, as it is |

- **Each place takes the best kind there is**, then the next one, and at last the name on a colour (`src/encore/art.h`, with its test). A picture of
  another shape is cropped by a fifth at most; beyond that it is shown whole on a dark copy of itself. Never stretched.
- **`encore-cli art` fetches them**: the addresses come with the library's answer (`pictures.json`); if that has no landscape or hero, from the game's public store
  page. Both are asked without the token or anything of the account: Meta's servers see a store page being opened. Only https on `*.oculuscdn.com` and
  `*.fbcdn.net`, 8 MB and 15 s at most, and only WebP, PNG or JPEG by their first bytes (`encore/rules.h`). A page without one is not asked again for 7 days.
- **Nothing waits for them**: an entry is in Steam at once with its name drawn, and gets its pictures when they are here; it is given them again only when they change.
- **They stay on the headset**, in `~/.local/share/encore`, mode 0600, and go with the game, or at the sign-out. None is in the repository: tests and pictures of the app use made-up ones.
- **Light**: only the tiles on the page are decoded, one at a time, at 400x225, and at most 24 stay in memory. libwebp and libturbojpeg directly: Holo's gdk-pixbuf
  starts a sandboxed process for each picture.
- Checked: the arm64 `encore-cli` under qemu, without an account, got the landscape and the hero of one public store page from Meta, and `encore-app --art` made Steam's four
  pictures of them; the window with made-up pictures, broken and oversized files among them (20 MB resident on a PC) [T]. Not checked: the fields of a signed-in library's answer
  for the portrait and the logo (`cover_portrait_image` seen on the store's page only, the logos' names from memory), and Steam's functions for them on the headset [G].

## Building

`src/questgames/build.sh SOURCES WORK OUT`: on arm64, or on a PC with `TOOLCHAIN=cross.cmake` in an Ubuntu 22.04 root with clang 22 and the arm64 libraries
(done so on 2026-12-24, WSL). It is not in `build-native.sh` yet. `encore-app`: `g++ -std=c++17 -O2 main.cpp view.cpp picture.cpp` with pangocairo, libwebp,
libturbojpeg, cairo-xlib and x11 (`libwebp` is in `device/packages.txt`; the others are on the headset).

## Later

- **Android games from Steam in the same app**: Venture has an answer to Steam's API for them (`hle/steam`, cut here), with the Steam client's own
  answer about the licence. It might do what Lepton does without an Android system beside SteamVR. To be read before Lepton is taken further.
- **OpenGL ES on Meta's own driver** instead of ANGLE over Vulkan: the first Quest games were written for exactly that driver, and libhybris loads it. Less memory, less
  CPU [G]. The images would have to be shared with SteamVR's Vulkan (`GL_EXT_memory_object_fd` or an Android buffer).
