# Quest 1 games one owns: Encore

Issue #168. The Quest 1 games of one's own Meta account, played on SteamOS, through a small app of ours. Not in the releases yet:
`device/holo-encore.sh` is not called by `install-image.sh`. Marks: **[M]** measured on the headset, **[T]** tested on the PC, **[R]** read in the
source or the binaries, **[G]** guessed.

**The rule**: no copy, no way around a check. A game of Meta's store that the account does not own does not start, whether it
came from the library or from a file ("An APK file").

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
| 2026-12-24 | our engine, `try.sh check`, `gles` (SteamVR stopped) | [M] Qualcomm's EGL 1.5 and OpenGL ES 3.2 (`V@0555.0`) load by libhybris, draw, and have all the extensions looked for: multiview, with samples too, foveation, framebuffer fetch, ASTC. Then ANGLE all the same: `vkGetSemaphoreFdKHR: VkResult -1`. The cause and the fix are below |
| 2026-12-24 | the same, second build | [M] the sync files work. Vulkan sees black where OpenGL drew, in RGBA8 and sRGB8, one layer or two; a texture of a gralloc buffer can be made, of two layers too. ANGLE again, and at the end `corrupted size vs. prev_size`: Android 10's `libvulkan.so`: an extension named twice makes it write past its own list (`quest1_names.h`; the engine too gives each name once now) |
| 2026-12-24 | the same, third build, `gles` | [M] **`gles: own driver`.** Shared as a compressed gralloc buffer in every format, one layer or two; memory of Vulkan's own is black or refused, whichever way. Sync files in both directions (Vulkan's there after 0.51 ms at worst), 2.71 ms for a frame drawn four times over and copied, against 3.72 with `glFinish` and a wait. Multiview, with 4 samples too, samples on one layer: right. Vulkan resolves both views, 5 times in 5. Foveation: every stripe there, everywhere |
| 2026-12-24 | third build, `run` | [M] `hello-vk` runs. `hello-gl` ends by itself: its depth texture was refused. **QuakeQuest: 1800 frames taken by SteamVR and nothing to see but black**; they were empty, as the next run showed. On ANGLE it dies at its start |
| 2026-12-24 | the same, fourth build, `dump quake` | [M] foveation works. Not one of Quake's layers reaches SteamVR, for the reason below ("A frame for SteamVR"). 15 to 19 frames a second all the same: not explained yet |
| 2026-12-24 | the same, fifth build, `dump quake` | [M] **Quake draws**: the dungeon, the menu and the status bar are in the game's texture and, through Vulkan, in the shared memory. SteamVR's image is black: the copy. 1.8 ms of GPU a picture. After about 18 s a crash in a library of the driver's. `hello-gl` is seen on the panels |
| 2026-12-24 | the same, sixth build, `gles`, `run quake` | [M] 40 s of Quake without a crash, still black. Of the 16 kinds of copy, `vkCmdBlitImage` is wrong in all that turn the picture over |
| 2026-12-24 | the own pass for the copy, `run quake`, `trace` | [M] **Quake on the panels**, in both eyes, no crash; 25 frames a second, then 43 with SteamVR's end of a frame on its own thread, then **71 with its picture composited by Monado** ("A frame's time") |

On the PC the same night [T]: our engine compiles and links for arm64 (`encore-engine` 30 MB, `encore-cli` 6 MB, `encore-app` 0.1 MB); under qemu both programs start,
find their other half as `encore-setup.py` puts it together, and refuse to play without an account; the app went through its pages in an X server with made-up
programs behind it, 14 MB resident of which 2 MB its own. **No game has run with it, nobody has signed in with it.**

`tools/headset-dev/questgames/try.sh` runs Venture's own release, unchanged, with three apps that their authors give away and that ask Meta
nothing: Khronos' `hello_xr` in Vulkan and in OpenGL ES (Apache-2.0), and QuakeQuest (GPL-2.0, with the shareware episode; VrApi, as the
first Quest games). First that, then our engine with the same apps (`OURS=FOLDER`), then a small game that the owner bought.

With our engine, as `steamos`, SteamVR running, from the unpacked `encore-try.tar.gz` (folder `encore/`), each step only if the one before went well:

```sh
export OURS=$PWD/bin
./try.sh gles               # the own OpenGL ES driver, step by step: a few seconds, no SteamVR, nothing shown
./try.sh run hello-vk 25    # OpenXR and Vulkan
./try.sh run hello-gl 25    # OpenXR and OpenGL ES: "Own driver: in use" in what it prints
./try.sh run quake 40       # VrApi and OpenGL ES
./try.sh dump quake 45      # the same, with some of its pictures as files, read at three places on their way ("Look" in the log)
ENCORE_GLES=angle ./try.sh run quake 40    # the same on ANGLE: "Frames submitted" and the seconds of CPU beside the run before
```

## Which games were tried (2026-12-26)

Started from Steam, the panels at 104 Hz and SteamVR at 72, panels lit, nobody wearing it, in the first scene that a game shows by itself, 1 to 2 minutes after its start [M]. Nobody has played them but Beat Saber. The memory guard and the engine are those of that day.

The second column: 2026-12-27, the same way, with what is described in "Which picture is finished is read off its texture" and PR #278.

| | Shown a second | 2026-12-27 | |
| --- | --- | --- | --- |
| Beat Saber | 71 to 72 (menu); 69 to 71 (a song) | 71 to 72 (menu) | played by the owner |
| Smash Drums (demo) | 66 to 71 | 69 to 72 | |
| Kizuna AI - Touch the Beat! | 58 to 70 | 70 to 72 | |
| Synth Riders (demo) | 58 to 72 | 67 to 69 | one start varies as much as this |
| Hand Physics Lab | | 64 to 68 (2026-12-28); 43 to 45 before | bound by its own main thread ("Hand Physics Lab's 45", below); its first picture after 29 s, 35 MB left at the least as it loads |
| Phantom: Covert Ops | 57 to 66 (its first page); 38 to 45 (its title) | 56 to 72 (its first page) | "Two pictures over the whole view", below |
| Space Slurpies | 26 to 30 | 32 to 34 (2026-12-28) | bound by the CPU, issue #213 |
| Pistol Whip | - | 71 to 72 (its menu) | black for 60 to 100 s after its logo; [performance.md](performance.md), "Pistol Whip beside Steam" |
| Gorilla Tag | - | 60 to 63 (2026-12-28); 48 to 62 before | alone in its first room; 24 to 31 before "Pistol Whip beside Steam" ([performance.md](performance.md)), 52 to 67 with Steam's menus ended; "Gorilla Tag stood still", below |
| Jurassic World | 83 to 88 | | it starts, and its films no longer come: its publisher's server is gone (2026-12-26, "What Venture lacks of Android", below) |
| SweeperVR | | 72 | |
| First Steps With Hand Tracking | | 71 to 72 | |
| Upenders | | 71 to 72 | |
| Elixir | | 70 to 71 | |
| V-Speedway | | 70 to 71 | black before "A layer that the engine draws reads the game's texture itself", below |
| Ancient Dungeon (beta) | | 70 to 71 | |
| Demeo | | 72 | |
| Flight 74 | | 71 | |
| Hibow | | 69 to 70 | |
| MultiBrush | | 60 to 71 | |
| Tiny Castles | | 65 | |
| Gravity Sketch | | 58 to 59 | |
| Le Secret de Retropolis | | 48 to 58, of the 63 that it makes | |
| GOLF+ | | 48 to 72, less as it loads | |
| SeeSignal (demo) | | 49 to 51 | |
| Epic Roller Coasters | | 38 to 66, less as it loads | 8 MB left at the least |
| Open Brush | | 42 to 47 | bound by its own main thread |
| VR Blast | | 29 to 30 | bound by the GPU, by its own making: below |
| FitXR | | 29 to 43 | bound by its main and render threads |
| Zoe (beta) | | 42 | its first picture after 80 s; bound by the GPU, by its own making: below |
| Z-Race (demo) | | 61 to 62 (2026-12-28) | its first picture after 53 s, 186 MB left at the least; it did not fit before; "An app that may not know who plays", below |
| Eleven Table Tennis | | - | "A plugin registered on the wrong thread", below; it loads now (2026-12-28), and does not fit in the memory beside Steam |
| VR Warmup | | 43 to 46 with SteamVR at 90 Hz (2026-12-28) | made with Godot; "The OpenGL object of a context", below. Started without the app Encore, so without its lock at 72 |
| DeoVR (video player) | | 62 to 70 (2026-12-28) | its first picture after 40 s; no film tried, its server answered with an error |
| VRChat | | - | its own protection (`libloader.so`) ends it as it is loaded, and is left alone |
| YouTube VR | | - | "What Venture lacks of Android", below |
| Virtuoso (no longer supported by its maker) | | its first page | ends after it, in its own library for cameras |
| Neverboard | | - | its servers are gone |
| Oculus First Contact | | 69 to 70 (2026-12-28) | 32-bit, as those below; [its own section](#32-bit-games) |
| SUPERHOT VR (demo) | | 65 (2026-12-28) | |
| POKER VR | | 37 to 45 (2026-12-28) | 32-bit; never a picture before "Three things that ended a Mono game", below |
| Gun Raiders | | 63 to 65 (2026-12-28) | its first pages only: it is played with others |
| Bigscreen (beta) | | 60 to 64 (2026-12-28) | its first picture after 47 s, 147 the first time |
| Pavlov Shack (beta) | | 60 to 63 (2026-12-28) | its first picture after 53 s, 142 the first time |
| PokerStars - Vegas Infinite | | - | 4 to 9 pictures a second, then the GPU hangs: issue #294 |
| Echo VR | | - | its OBB file is encrypted and its servers are gone |
| Beat Saber (demo) | | 58 to 66 (2026-12-28) | |
| Puppet Fever | | 58 (2026-12-28) | |
| Journey of the Gods (demo) | | 54 to 62 (2026-12-28) | |
| Sports Scramble (demo) | | 59 to 66 (its menu); 35 to 51 (a match) (2026-12-28) | some 200 MB left |
| Half + Half | | 62 to 70 (2026-12-28) | |
| X-Fitness (demo) | | 71 (2026-12-28) | 46 s without a picture before that when no controller is awake: its own code, "32-bit games" |
| Dance Central (demo) | | 63 (2026-12-28) | its first picture after a minute |
| Mission: ISS | | 48 to 58 (2026-12-28) | |
| The Under Presents | | 40, then 8 to 9 (2026-12-28) | bound by the GPU there; 200 MB left |
| Creed (demo) | | 27, its film, then 40 to 70 (2026-12-28) | closed during the film, it crashes |
| Neverthink | | - | 32-bit; its first page is an Android one of two dimensions, which the engine has not |
| Theater Elsewhere | | - | Meta does not send it to this account any more (404, 2026-12-28) |

**Two games that the GPU cannot draw faster (2026-12-27).** VR Blast stays at 29.7 pictures a second and Zoe at 42 with their threads at 20 % of a CPU. The GPU works on their pictures 82 and 84 % of the time, at its highest clock (710 MHz) and the memory at its own, and 15 % for the screens. What they ask of OpenGL in one frame, and what
each part takes [M, a build that notes the calls and waits for each]: VR Blast draws its scene into a texture of its own, 4 samples a pixel for both eyes, 25 ms with 65 draws, then runs a filter over the whole of it, 5 ms. Zoe draws a depth picture, three shadow maps and the shadows over the whole view before each eye: 4 of its 24 ms go
to one full-view pass for each. The Quest ran the same work on the same GPU. The copy into SteamVR's picture is 1.2 ms.

## Why Venture, and why not as it is

[lepton-prep.md](lepton-prep.md) (branch `feat/lepton-prep`) compared the ways: a Quest game wants Meta's VR library, Meta's platform library and Android's own;
Venture answers all three inside an ordinary Linux program. Its lines were counted for the choice between a cut-down derivative and our own:

| Part | Lines | Taken |
| --- | --- | --- |
| Translator of ARM code (`src/jit`) | 149,000 | since 2026-12-28 its half for 32-bit games on arm64, as a way out ("32-bit games", below): this CPU runs the code |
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

- `cut.txt` is the list. `files/` has what takes the place of a cut part: the CPU engines that are left
  (`cpu/native_only.cpp`), no mirror window (`xr/desktop_mirror.cpp`), no import of Venture's (`library/no_import.cpp`; APKs
  are installed by our own `encore/sideload.h`).
- **For this CPU**: `-mcpu=cortex-a73`, atomics as exclusive pairs. Venture's build of the game's malloc (mimalloc) uses ARMv8.1's atomics, because
  its CMake file turns them on for every arm64 [R]; here each one is a trap into `kernel/lse_emul.c`. Turned off: 186 such instructions in Venture's program, 46 in ours,
  the rest in OpenSSL and the compiler's library, which ask the CPU first [R].
- **For 4 GB**: memory counts as short under 400 MB, not 2 GB; a Java heap of 512 MB at most with one collector thread; no sampling of the game's threads.
  An eye of 1216x1344 at 72 Hz, what Horizon OS gave these games, whatever SteamVR's own are. All [G] until measured.
- The store is asked for the version for the Quest 1 (`MONTEREY`); Venture asks for the Quest 3's.

### What the engine wants, and what is here

| Wanted | Here |
| --- | --- |
| OpenGL ES | the headset's own driver ("The game's own driver", below); ANGLE if that one cannot |
| Vulkan 1.1; ANGLE also `image_format_list` and `provoking_vertex` [R] | the driver's 1.1, and `QUEST1_VKSHIM_EMULATE=1` for the two, as for Chromium |
| Timeline semaphores, for SteamVR's client | our layer (`QUEST1_STEAMVR_COMPAT=1`) |
| OpenXR 1.0 with `XR_KHR_vulkan_enable2` | SteamVR [M]; named by `encore-run`, as the system's file leads to Monado |
| glibc 2.35, 4 KB pages, seccomp by address, memfd | yes [M, R] |
| `MAP_FIXED_NOREPLACE` (Linux 4.17), pidfd (5.3) | 4.4 ignores the first; the ranges are looked up as free just before [R]. The second has a fallback [R] |
| 39-bit addresses | planned for in `address_space.cpp`: 128 GB below 512 GB [R] |

## The game's own driver

2026-12-24. The owner's point: these games were made for one GPU and one driver, and both are here; only the software around them differs. So the
engine gives them that driver, for OpenGL ES (nearly every early Quest game) as for Vulkan.

**OpenGL ES** (`gfx/native_gles.h`, patch 05): `libEGL_adreno.so` and `libGLESv2_adreno.so` of Meta's vendor partition, loaded by libhybris as the Vulkan
driver is; Android's `libEGL.so` in front of them is left out. The game's calls go to it as they are: its extensions, its own name in `GL_VERSION`, the
shaders untouched (for ANGLE, Venture rewrites those that only Qualcomm's compiler accepts), ASTC, its program binaries and shader cache.

| | ANGLE over Vulkan | the own driver |
| --- | --- | --- |
| compressed eye textures (UBWC) | the driver's | the driver's, if both sides agree (below) |
| `GL_OVR_multiview*`, multisampled render to texture | made of Vulkan's | the driver's [R] |
| `GL_QCOM_texture_foveated`, `tiled_rendering`, `shading_rate` | hidden: ANGLE has none | the driver's [R] |
| from an eye texture to SteamVR, two layers | a copy in OpenGL, then one in Vulkan | one in Vulkan (it also turns the rows) |

What had to be made is the way to SteamVR, which takes Vulkan images: one memory that both see (`gfx/native_gles_share.cpp`). This GPU compresses RGBA8 (UBWC), and each of its two drivers has rules of its own for when.
With memory of Vulkan's given to OpenGL (`GL_EXT_memory_object_fd`) they disagreed: black [M]; that it is the compression is likely [G], as it was for Steam's pages
([steam-gpu.md](steam-gpu.md), 2026-12-15). A gralloc buffer says itself how it is laid out, and Android's own swapchains are made of them. Seven ways are tried in this order, each in four formats and with one layer and two, and the first that is right is used,
for each format: a gralloc buffer, compressed (with and without other view formats); Vulkan's memory, compressed, dedicated to the image or not; a gralloc buffer, plain; Vulkan's memory, plain, or dedicated.
If only one-layer pictures can be shared, a layered one goes layer by layer. OpenGL's work comes before Vulkan's by a fence's descriptor (`EGL_ANDROID_native_fence_sync`, Vulkan's `SYNC_FD`); the other way see "The crash" below. All the entry
points used are exported by the two libraries [R]; the driver finds its context by `pthread_getspecific`, which libhybris maps, and not in a thread slot [R].

**The first run failed on that order, and why** (the fence it is about is no longer used). `vkGetSemaphoreFdKHR` was asked for a sync file from the start; this driver has no other. It makes the file as it takes the submission,
and answers -1 before that (read in `vulkan.msm8998.so`, 0x7c340) [R]. Our own Vulkan layer gives submissions to the driver on a thread of its own, so the engine asked a moment too early. That
explains the error; the next run confirms it or not. Fixed on both sides: the layer waits for its thread before it passes the question on (`quest1_compat_sync.c`), as Vulkan promises an
application, and the engine asks again for up to 100 ms, so that it also works with the layer as it is on the headset. Without a descriptor, the CPU waits for the fence; without one of OpenGL's, `glFinish`.

**It checks itself, and ANGLE stays behind it.** At the first start of an engine build, and at each `--gles-check`, it tries what games do, on pictures of an eye's size, and reads the result back through the
other driver (`gfx/native_gles_check.cpp`): the shared memory in each format, the order each way, what a frame costs each way, multiview, multiview with 4 samples, samples on one layer, foveation (stripes
a pixel wide: how many are left at the edge), and two views in a pass for Vulkan games. What works is kept in `own-gles.found`, and later starts check one picture only:

| If this fails | then |
| --- | --- |
| the sync file | `glFinish` |
| the pass into SteamVR's image, for one kind of copy | the blit, or OpenGL makes that picture first |
| multiview or samples into the shared memory | the game draws into OpenGL's own texture, which is copied into the shared one |
| foveation on the shared memory | the game's request is ignored |
| every way to share, or anything before it | ANGLE |

A crash cannot be caught, so each start is noted in `own-gles.tries` until 30 pictures were shown. A start after one that was not begins with the next way to share; after three, ANGLE. A start that somebody ended does not count (2026-12-26): `encore-cli` puts the note back as it was. And ANGLE is not for good: when a start with it shows no picture either, the next one asks the driver again.
Both were missing. A game that loads for a minute, closed three times meanwhile, left ANGLE behind for every game, and ANGLE itself no longer started on the headset ("ANGLE went past our Vulkan layer", below): no Quest game started any more, "Vulkan device creation failed: -3". `ENCORE_GLES=angle` or `native`
forces one, for comparing.

[T]: the same code, with Mesa's software OpenGL ES and Vulkan in the place of Qualcomm's (`src/questgames/test`, `tests/test_encore.py`): the memory is shared for real, every check but foveation, which Mesa has not,
passes, 40 frames of two layers arrive with their rows and colours right, no descriptor is left open. The sync files are played there, with a driver that has none until it was asked three times. **[G] until the headset says so**: that
Qualcomm's two drivers agree on a picture's layout, and that foveation works on such a texture.

**ANGLE went past our Vulkan layer (2026-12-30).** With ANGLE no game started: "Vulkan device creation failed: -3" (issue #263). **ANGLE opens `libvulkan.so`; the engine and SteamVR's client open `libvulkan.so.1`.** In `encore-run`'s `LD_LIBRARY_PATH`, the folder of our shim has only the second name, and the next folder, libhybris', has both.
So ANGLE got libhybris' library itself, without the shim and the layer. What the traces of 2026-12-26 had said follows from that:

- the layer saw one instance, SteamVR's client's own; ANGLE's was not made through it, so the mark of its `VkPhysicalDevice` was unknown there. The other handle "of the same instance" was that of the client's instance. No memory was spoilt;
- the driver has no timeline semaphores, the layer adds them: the client found `VK_KHR_timeline_semaphore` missing and refused the device. ANGLE gave up, the engine made a device of its own by the same way, and that is where the -3 came from.

**Now** the engine gives ANGLE the `vkGetInstanceProcAddr` that it uses itself (`patches/68-angles-vulkan.patch`: ANGLE of Venture's build asks for one). It also gets what the shim adds for Chromium's ANGLE that way (`QUEST1_VKSHIM_EMULATE=1`), which had no effect here.

**`encore-engine --gles-check` tries ANGLE too** when the headset's own driver is not used, up to a picture read back (`gfx/angle_check.cpp`). Its last line is `gles: own driver`, `gles: ANGLE`, or `gles: neither. ANGLE:` and why; it ends with 0, 1 or 2.

[T], on the PC: the arm64 engine, Venture's ANGLE, our shim and our layer in `qemu-aarch64` on Mesa's software Vulkan, with that driver made to say what the Adreno 540's does (Vulkan 1.1, none of the extensions that the shim and the layer add), and a small OpenXR runtime in the place of SteamVR's that asks for timeline semaphores. Without the patch: the same
-3, with one instance in the layer's log. With it: ANGLE starts on the shared device and draws. 

**On the headset** (2026-12-30, the engine with this, `ENCORE_GLES=angle` given by hand, unworn, panels on) [M]: `--gles-check` says `gles: ANGLE`. Z-Race's demo ran for a minute, 33 to 58 pictures a second handed to SteamVR without an error (what they showed was
not seen: the one picture of the panels that was taken was even gray). Beat Saber handed over 300, 48 a second, then ended in Qualcomm's `vulkan.msm8998.so` (a null address, on a thread of ANGLE's) as it put its quality settings in place. Oculus First Contact (32 bits) ended by itself after 11 s without
one. On the headset's own driver the same engine has Beat Saber at 71.8 and First Contact at 65 to 72, as before. So the way out starts games again, not all of them.

**Foveation works** [M]: 100 % of the stripes in the middle, 0 % at the edge, on the shared texture, two layers of 4 samples. In the run before it had seemed to do nothing: the check drew one triangle, which this driver
most likely draws straight into memory, without the tiles that foveation makes smaller [G]. It draws as a game does now (depth, both cleared, 40 draws).

**The driver's shader cache** is kept between runs as Android keeps it for an application (`EGL_ANDROID_blob_cache`, the game's `com.android.opengl.shaders_cache`): 3 entries were found again at the second start of `hello-gl` [M]. An entry may
now be 1 MiB instead of 64 KiB, since this driver keeps a whole program in one.

**Vulkan**: the calls went to the driver already. What it says of itself is now the driver's too: the five extensions that our layer adds for SteamVR and
ANGLE (timeline semaphores and others) are not shown to a game (patch 06). A game asking for `VK_EXT_fragment_density_map` finds the driver's own; the map that VrApi and
`XR_FB_foveation_vulkan` hand out is still missing: such a game draws everything at full density [R]. That is the next thing to do for Vulkan games.

The engine's own test of the driver ("Multiview resolve self-test") read red 0 for the first eye on one run, and on the next that only the first eye is resolved [M]. It clears a picture of 4 samples in a pass that
draws nothing. Its remedy, keeping every sample and resolving again, costs this kind of GPU much. `gles` now draws such a pass, five times, and that answer is the one used
(`gfx/multiview_resolve.cpp`, patch 05); it also clears alone, to see whether the first test is the one that is wrong.

**Next, if a frame is short**: the copy to SteamVR (1216x1344 twice, some tenths of a millisecond [G]) goes away if the game draws in SteamVR's own images: their memory given to OpenGL, when format and size allow it. Its rows would then be turned by the
layer's field of view, up and down exchanged, which SteamVR may refuse.

### A set that nobody bound (2026-12-30)

PokerStars - Vegas Infinite (Unity, Vulkan) stops at a GPU hang after its first pictures (issue #294). Right before the first of the kernel's two faults its log had "Venture cannot bind null descriptors at set N of pipeline layout ...: the device has no nullDescriptor", for two layouts, and for two more later [M].

**That line did not say that the game draws without a set** [R]. The engine looked as a pipeline was bound, at every set of its layout, and wrote the line if one had not been bound yet; a game may bind its sets after that, before it draws. It also counted sets that no shader of the pipeline reads. Another line, "Set N ... was never bound or pushed by the
game", came at the next pipeline or at the end of the recording, and is the one to look for in the old logs: the issue does not speak of it. So whether this game draws without a set is **not known**.

What Vulkan says [R]: each set that the shaders use ("statically") has to be bound, with a compatible layout, when a draw comes; one that they do not use need not be. Otherwise anything may happen. On Horizon OS nobody looked at it: the game's calls went to the same driver, and what that does without a set is not known.

**Now** (`hle/vulkan/bound_sets.cpp`, ours in the place of Venture's; `encore/shader_reads.h`, `encore/stand_ins.h`): a set that the pipeline's shaders read and that holds nothing as the pipeline is bound gets a stand-in, and the game's own set takes its place when it comes. Which sets, and what kind of picture each binding is taken for (flat, layered, cube, integers,
depth, samples), is read in the shaders. A stand-in holds pictures of one texel and buffers, all zero, so that a loop that counts up to a number in one ends. What a shader may write is apart from what is only read. Everything is made once a device, when it is first needed. The game's own sets are never replaced, not even by a pipeline whose layout is not
compatible with them: Vulkan lets a game go back to the pipeline before, and they are valid again. The log names that case too.

| In the game's log | What it means |
| --- | --- |
| `The game binds a pipeline before its sets: they take the place of stand-ins`, once | no fault: the case of the old line |
| `Graphics pipeline ... reads set 1 (0 uniform buffer, 1 image with sampler (2D, layers)), which the game had not bound up to ...: stand-ins are there` | the game used that pipeline without the set, unless it drew nothing with it (draws are not hooked) |
| the same, `nothing is there`, after a line `no stand-in for set ...: ` with the reason | the same, and nothing was done |
| `..., bound by the game for a pipeline layout that is not compatible, up to ...: left as it is` | the game's own set, for another layout |

[T], on Mesa's software driver with Vulkan's validation layer (`tests/test_encore_sets.py`): a shader that reads one of every kind of binding and that nobody gives a set reads zeros and ends, twice, though it writes where it may; the validation layer has nothing to say. Without the stand-ins the same program crashes. An input attachment in a pass, pushed
descriptors, one set taken for two kinds of picture, and a set missing below one that the game bound are there too. What the real driver does with the stand-ins is still to be seen.

What it costs a game that binds everything [T, a PC, calls to an empty driver]: 5 to 9 ns for each draw's two binds. Such a game gets no bind more if its sets come first; if the pipeline does, one more for each set index, once a command buffer. A shader of 6 KB is read in 6 to 8 µs as it is made.

**What else may hang the GPU there**, the likeliest first:

1. *A shader that does not end, or too much work in one go.* The first fault's status, `E600BDC1`, has the shader processors, the rasterizer and the pixel back end busy (`HLSQ`, `SP`, `RAS`, `RB`) [R, the bits' names in the kernel's `a5xx.xml.h`]. A loop that counts up to a number from a missing set would look like that, and so would a very long one: the kernel ends what
   takes over 2 s, and then writes `gpu timeout ctx` before the fault. The second, `D300B1C1`, has no shader processor busy: it may be another fault, or what the first one's skipped work left behind [G].
2. *Shaders that are not the game's any more* [R]: the engine drops every "lower precision is enough" and sets each variable that is not set to zero, both for a PC's GPUs, and asks the driver for checked buffer accesses. Horizon OS did none of it. The first makes long shaders longer on this GPU. `VENTURE_VULKAN_ZERO_INIT_LOCALS=0` and
   `VENTURE_VULKAN_ROBUST_ACCESS=0` turn two of them off for a comparison.
3. *A descriptor that the game never wrote, in a set that it did bind.* The engine fills these on a GPU with null descriptors, and not here [R]. On Horizon OS nothing filled them either, with the same driver, so this alone does not explain a difference.
4. *The density map* that the engine hands out, of full density, to a game with foveation [R]: nothing speaks for it or against it yet.

Ruled out: that our own side disturbs the game's sets [R]. The engine binds sets of its own in the game's command buffers only to decode textures that the GPU cannot, on the compute side, and puts the game's back; our Vulkan layer does so in SteamVR's programs alone. And a semaphore or fence that nobody signals: kgsl holds such work back before the GPU gets it, and says
"possible gpu syncpoint deadlock", with no `gpu fault` [R].

## A frame for SteamVR

2026-12-24, after the third run.

**Black, for two reasons.** The first was ours and hid every application, SteamVR's `helloxr` too: our layer left out vrcompositor's distortion pass when nothing was streamed (`quest1_scanout.c`, fixed). The second: QuakeQuest's
frames went to SteamVR without a layer, each one [M]. It asks for its field of view as a whole number (`vrapi_GetSystemPropertyInt`, property 7) and Venture knows that property as a float only: the answer was 0, and a projection of
0 degrees is refused. Meta's runtime has one function behind both getters and converts (`libvrapiimpl.so`, 0x18316c) [R]; so does ours now, for all properties and statuses (`encore/rules.h`). **The 72 fps of the runs before were those of
empty frames.** Also after Meta's: the refresh rate is told as 72, not 71.83, and "foveation available" (130) is answered yes to an OpenGL ES game when it is.

**The copy.** One `vkCmdBlitImage` turned Quake's picture over, made it smaller and made it sRGB (SteamVR takes no RGBA8 that is not), and what arrived was black. `gles` tried each kind of copy on the headset [M]: a blit whose offsets are the other way round, which is
how rows are turned over, draws nothing here, whatever else it does (a flipped blit of ANGLE's had left a panel grey, [steam-gpu.md](steam-gpu.md)); and one from an sRGB8 gralloc image takes its bytes for light, so the picture is encoded twice. The rest is right. So the
engine copies by a pass of its own (`gfx/native_gles_pass.cpp`), as our layer does with pictures: a triangle over all of SteamVR's image, the turning in its texture coordinates, the game's bytes read as RGBA8 and decoded in the shader if they are sRGB. Two layers go in one pass, two separate eyes in
one submission; SteamVR's images need no barrier, the game's one. An OpenGL ES game on OpenXR takes the same pass, straight from its own texture: the copy in OpenGL before it is gone. The three other ways (the blit; `glBlitFramebuffer` or a draw in OpenGL, then `vkCmdCopyImage`) are still tried after
it, in this order, and `gles` says which are right and what a frame costs by each. On the own driver a picture is no longer made smaller on its way: the headset's runtime showed it as the game made it.

Nothing waits until the GPU has done the frame any more (Venture does, for ANGLE): the copy is an ordinary submission to SteamVR's queue, as a Vulkan game's.

**The crash**: not explained yet. Two things of the engine's that touched the driver in odd ways are gone: the driver's debug messages and the GPU timer of `dump`, and the fence from Vulkan to OpenGL. The engine asked for its descriptor until it was
there, while our layer's thread was submitting the same semaphore: against Vulkan's rules [R]. No fence is needed: a game draws into its pictures in turn, and the copies of the frames before are done by then; a picture that is drawn over in every frame is waited for.
A crash now names the driver's library and function offset, what called it, and what the engine was at (`encore/crash.h`).

**Panels alone.** Venture found on the Steam Frame that SteamVR shows a frame without a picture for the eyes as black, whatever panels are in it, and makes eyes of the layers it draws itself. Since SteamVR 2.19 takes
`XR_KHR_composition_layer_cylinder`, a game's cylinder is handed over as it is. So the engine puts a black picture for the eyes behind any frame that has none (`xr/backdrop.h`, patch 07), for OpenXR games as well [G here].
`ENCORE_DRAW_CYLINDERS=1` draws the cylinder into the eyes, as before 2.19, to compare. (It was first taken for the reason of Quake's black: true of QuakeQuest 1.4.11's menu, but the test's version is 1.4.1, which has no cylinder.)

**Which place turns a picture black** is now a question for the log: with `try.sh dump`, a few pictures are read from the game's texture by OpenGL, from the shared memory by Vulkan, and from SteamVR's image before it goes back
(`gfx/native_gles_look.cpp`), with a verdict in words and a PPM of each; the driver's own complaints (`GL_KHR_debug`) are written too. `gles` checks the copy into such an image, turned over and scaled.

**A game's depth** (`XR_KHR_composition_layer_depth` in OpenGL ES) is a texture of the game's own now, left out of the frame: SteamVR's warp on the headset is a rotation, which needs none. Before, the engine refused the texture and the game ended,
with status 0. A game that was refused a texture and showed nothing now ends with status 3.

**"verifier process failed, exit 159"**, once: not a system call that was missing in a list. The kernel traps the system calls made from a game's addresses (0x5580000000 to 0x7f80000000), and what the engine starts inherits that. The Java tools' C library
lies at a random place below 0x7fb8000000 on this kernel, so in some starts inside [R, arm64 `mmap_base` of Linux 4.4]. They are started without the random part now (`encore/fixed_addresses.h`) [T].

## A frame's time

2026-12-24. Quake is on the panels, right way up and in its colours [M]. Its speed:

| | Frames a second |
| --- | ---: |
| the end of the frame on the game's thread | 24.5 to 26 [M] |
| on a thread of its own (patch 07; `ENCORE_END_HERE=1` is the old way) | 26 to 33 [M] |
| its picture composited by Monado (below), the dashboard open over it | **71** [M], 43 on the same boot without |

**What held it: the GPU had no time for it.** Its share "25 % busy" was `gpu_busy_percentage`, which stands still while the panels are on (the clock is held at its top, and only its governor counts; frame-features.md). The two traces of a frame (`trace`, below) say the opposite [M]:
vrwebhelper, on the lowest of the GPU's four rings, always had some 65 batches with the driver, and 69 of 81 were done 3 to 5 ms after hello-vk's own work was, which is what one takes. A ring runs when all above it are empty (or for 6 ms after 50 without, kgsl-starve.patch): the GPU was never idle.

One period of hello-vk's, in ms from the start of the trace (the times its submissions are given to the driver, and done):

| | |
| --- | --- |
| 640.0 | vrcompositor gives its frame to the driver. vrwebhelper's batch is on the GPU until 642.9 |
| 640.1 | the app gives an eye's drawing |
| 653.7 | vrcompositor's frame is done: 10.8 ms after the GPU was free, Monado's warp among them |
| 654.3 | the app's is done: **0.6 ms of work that waited 13.6** |
| 654.0 | vrcompositor gives its next frame, and the GPU is gone again until 665.5 |
| 657.7 | the app's `xrBeginFrame` submits a wait for that frame (SteamVR's: the app's textures are read until then); 665.9: it goes on |

The kernel's own account says the same (exclusive GPU time in each 13.88 ms, kgsl's tracepoints) [M]:

| | busy | vrcompositor | Monado | the app |
| --- | ---: | ---: | ---: | ---: |
| SteamVR alone (its home) | 72 % | 7.7 | 2.3 | |
| Quake, 40 frames a second | 97 % | 8.8 to 9.2 | 2.2 | 1.9 to 2.6 |
| hello_xr | 100 % | 8.8 | 3.3 | 1.1 |

So the chain is not one of semaphores: they wait for work that is late. vrcompositor's ring goes before the app's and took 11 to 12 ms of each 13.9 with Monado's; an app had 2 to 3 ms a period, and 5 ms of drawing and copies took two to four of them, as `hello_xr` waits for each eye in turn. The threads are not it
either: 0.05 to 0.6 ms from a signal to who waits for it, 1.6 at worst.

**Why vrcompositor's frame was that long.** For an app it still did what it did for a stream before 2026-12-04. Its passes with Quake in view, in ms (`/tmp/quest1-gputime`) [M]:

| an eye | |
| --- | ---: |
| its own image, 1500x1664: cleared, and the first of three meshes of 3456 indices | 0.8 to 0.95 |
| the two others, a quad, two curved panels | 0.2 |
| the third curved panel (144 indices, `distort_geom_reflect_ps`), and the end of the pass | 1.35 to 1.6 |
| the distortion pass, which lays that over the app's picture | 1.7 |

Twice that is 8.4 of the 8.7 (one distortion pass reads 4.3 to 4.6: Monado's warp comes in between). Then Monado read the result again. Now an app's
picture goes the stream's way (`src/vklayer-steamvr/quest1_appcopy.c`): copied, and put under the frame by Monado in the pass it runs anyway. The distortion pass goes (3.4 ms) and most of the clearing (1.2 to 1.5), the copy comes, and what vrcompositor draws over the app stays, the dashboard's three curved panels here: 5.5 ms a frame now, Monado 2.7, the engine 3.5, the GPU 85 % busy [M]. Every app of the headset's own has it, OpenXR or OpenVR, Quest game or not.

Which picture is the app's: vrclient fills a ring of three textures an eye, and vrcompositor's vertex shader takes the newest [R, `distort_vs_reproject_layered`]. Which one that is and its pose are written after vrcompositor recorded its frame, so the copy is recorded as the frame is submitted, in a command buffer after vrcompositor's: before the
submission that gives the textures back to the app. How, and when the old way is taken: [direct-scanout.md](direct-scanout.md), "an app's picture composited by Monado".

### The play area's walls (2026-12-24)

Near an edge of the play area SteamVR draws its walls over the game: 45 meshes an eye, lines of some pixels all over the view, into the eyes'
images that otherwise stay empty. So vrcompositor fills two pictures, and Monado's warp reads two instead of one. Beat Saber in a song, 72 Hz, GPU ms per
13.9 ms without what preempts it [M]:

| | vrcompositor | Monado | the game | frames a second |
| --- | ---: | ---: | ---: | ---: |
| walls hidden | 0.79 | 2.1 | 6 | 67-71 |
| walls shown, drawn by vrcompositor | 3.31 | 4.29 | 6.2 a frame | 36 |
| the same song, one boot, `vrcwalls` | 5.82 | 2.52 | 3.46 | 57 |
| walls shown, drawn with the game's picture | 1.1 to 1.45 | 2.18 to 2.26 | 5.7 to 6.7 | 57 to 67 |
| walls hidden, right after | 1.12 | 2.27 | 6.54 | 71.6 |

Seen in snapshots of the panels, both ways: the same lines at the same places [M].

Now they go with the game's picture (`src/vklayer-steamvr/quest1_walls.c`): vrcompositor's draws are noted as it records them and left out, and made again at
the submit over the copy of the game's picture. The eyes then hold nothing, and the frame is as one without walls.

- **How they look.** Two shaders of ours (`walls.vert`, `walls.frag`) do what SteamVR 2.19.3's do, lines and squares, read from their SPIR-V [R]. They blend into an
  sRGB view of the buffer, in linear light, as Monado blended vrcompositor's eye over the picture. On a PC's software driver the same meshes drawn with SteamVR's own
  shaders and composited as Monado does differ by 2 of 255 at the most, in any pixel [M, `test_walls_gpu.c` with SteamVR's folder]. The lines are as wide as they were, whatever the game's resolution.
- **Where.** From the eye the game drew its picture for, position included, not from the frame's: they lie in the game's world, and Monado turns both together. The walls' room and
  that of the distortion pass' poses need not be the same: the way from one to the other is taken from frames that agree on it (`quest1_walls.h`, `struct q1w_room`).
- **What they lie under.** Everything that vrcompositor draws itself: a controller or the dashboard is over the walls, even one behind them. They end where the game's picture ends.
- **When vrcompositor draws them itself**: SteamVR's shaders are others (known by their code), a pipeline is in another state, the uniforms are not where they were, the game's picture does not go
  to Monado by itself; and the first eight frames with walls. If a frame's copy does not come, it shows the last picture, which has its walls, and vrcompositor draws them for a second,
  then two, four, eight. The log of vrcompositor says each reason ("the play area's walls").

- **While the game loads** (2026-12-28). A game that loads gives SteamVR no new picture, and the last one was copied in every frame with the walls over it, from the eye it had been drawn for. Worn, Pistol
  Whip starting: "the walls freeze, fixed to my head's view, though they come and go rightly as my hand gets near". Now they are the picture's only while the place it was drawn from follows the head; after 0.1 s in one place
  they are vrcompositor's (`struct q1w_age`), as with a stream that waits. Pistol Whip's loading, the head moved 30 cm to each side by `fake-motion-monado.patch`, eight pictures each way [M]: SteamVR's own panel goes 100 pixels to and fro in both;
  the walls' posts stay within a few pixels before, and go some 60 with it now. Before, half of their lines were missing over SteamVR's waiting room too.

The walls are what keeps people from hitting real ones, and two replacements before drew nothing without anybody noticing ([streaming.md](streaming.md), "The play area's bounds
are SteamVR's again"). To be looked at in a snapshot and worn before the cost is. `tools/headset-dev/walls-trace.patch` has a switch to compare on one boot.

### The wait at a frame's start (2026-12-24)

Beat Saber in a song had 44.8 frames a second at 90 Hz, exactly half, with the CPU and the GPU half idle. In the trace [M]: `xrBeginFrame` came back 5.9 ms after a vsync, the game drew for 12.5 ms, and ended its frame 9.4 ms into
the next period; SteamVR let the next one begin only 5.9 ms into the one after. It stood still for 7.4 of every 22 ms.

So the engine asks SteamVR for the next frame (its wait and its begin) as soon as one has ended, on a thread of its own, and the game goes on at once with the time that frame will have, a period later (patch 23, `encore/next_frame.h`).
It meets the answer when it ends the frame, so no more than one is ever on its way. A song at each rate, the walls shown, two windows of 10 s, one run each [M]; late is a frame of over 1.5 periods, the 1 % low is 1000 / the 99th percentile:

| | frames a second | 1 % low | late in 10 s |
| --- | ---: | ---: | ---: |
| 72 Hz, in turn | 71.4, 71.5 | 54 | 5, 2 |
| 72 Hz, beside the wait | 71.8, 71.9 | 60 | 1, 0 |
| 90 Hz, in turn | 44.8, 44.9 | 36 to 38 | all |
| 90 Hz, beside the wait | 56.8, 57.6 | 43 | 44 % |
| 104 Hz, in turn | 51.8, 51.7 | 40 to 41 | all |
| 104 Hz, beside the wait | 57.9, 57.5 | 47 to 48 | 89 % |

**90 and 104 Hz are out of this CPU's reach in Beat Saber.** From a frame's begin to its end are 13.7 ms beside the wait (11.7 in turn), its main and render threads mostly one after the other: some 70 frames a second at the best. Of the main thread's
time 63 % is the game's own code, 13 % the engine's, 12 % the kernel's; of the render thread's 41 % is Qualcomm's OpenGL, 19 % the game's, 18 % the engine's; both at 0.3 instructions a cycle, waiting for memory whose clock is at its top [M].
72 Hz is what Horizon OS ran it at.

**When (2026-12-25).** Every game but a quick one goes on beside the wait (`Drawing`: it draws for more than 45 % of a period). For a night the rule was narrower: in turn when a frame takes longer than a period, when the GPU is behind, and when the game is not in front. That
was wrong. With the room view or the dashboard SteamVR takes the focus from the game, the GPU is nearly full, and in turn the game falls to every second vsync and stays there. Beat Saber within one song of 110 s, 72 Hz, the owner's settings, a recorded head, two
controllers, 13 s a scene, one run each [M]:

| Frames a second of the game | in turn | beside the wait |
| --- | ---: | ---: |
| alone; with the spectator | 71.6; 71.5 | 71.9 with the spectator |
| room view; with the spectator | 51.2; 50.0 | 65.2; 58.6 |
| dashboard, Steam's pages changed and scrolled; with the spectator | 56.8; 35.6 | 68.7; 66.5 |
| SteamVR's settings open, still; with the spectator | 68.2; 58.8 | 64.8; 53.0 |

(The dashboard in turn has a stall of 2.7 s in it, below. Another run beside the wait had 65.5, 53.6, 65.5 and 58.7 in the last four.) SteamVR's settings are the one scene that is not better for it, and it was not what it was called: see below. The spectator had 35.8 to 35.9 pictures a second everywhere, Monado no late commit.

**SteamVR's settings really scrolled: 39 to 46 frames a second** (2026-12-25) [M]. The bench had scrolled down only, a page of 105 pixels stood still after its first second. With the page going up and down all the time, vrcompositor at 69 to 72: the game had 43.7, 46.4 and 43.6
alone, 39.3, 42.3, 40.5 and 38.9 with the spectator. The still page gave 63 to 65 and 52 to 60 in the same hour. The GPU is 83 to 92 % busy in the second that was traced, in ms of each 13.9: the warp 3.2 to 4.7, the game 3.1 to 3.8, vrcompositor 2.9 to 4.3 (1.9 to 2.3 with the still page),
vrwebhelper, which draws the page, 0.35 to 0.4. Nearly every slow frame waits in xrEndFrame. This is now the worst scene known, and open.

vrwebhelper waiting for the GPU while three of its submissions are on their way (branch perf/hold-104, meant for its pages 370 pictures behind, 3.3 ms each) does nothing for it: 46.4 and 43.6 with it against 43.7 alone, 40.5 and 38.9 against 39.3 and 42.3 with the spectator, and it draws the same 53 to 65
batches a second either way. Whether it was behind at all in these runs was not looked at. Not kept.

**What still keeps the dashboard's scenes from 72 is the GPU**, 95 to 98 % busy with the dashboard in use, in ms of each 13.9: the game 5.5, Monado's warp 3.4, vrcompositor 1.6, Steam's page 1.5, the engine's copy 0.8 [M]. Nearly every slow frame of the game's waits at its end, for SteamVR; hardly one for memory.

**The size a song is drawn at.** Beat Saber's song has 1008x1120 an eye here: its menu draws 1.2 times what it is told, so it is told 1/1.2 of 1216x1344 ("The field of view"). Told the whole size, as Horizon OS did, the song has 1216x1344 and 65 to 69 frames a second alone, 52 with the room view
[M, `VENTURE_EYE_SCALE=off`]. Foveation is what the game asks for, level 3 of 4, and works.

**CPU 7.** The frame threads run realtime on CPUs 4 to 6 with SteamVR's, Monado's, the tracking's and the audio's, 86 % busy in a song at 90 Hz. The thread that waits for the frames has CPU 7 now (patch 21, `encore/frame_thread.h`): it stood ready without
a CPU for 9.0 % of the time, and does for 0.2 [M]. That alone changed nothing at 90 Hz: 44.9 frames a second, both ways [M].

**Gorilla Tag stood still (2026-12-27).** It passed Meta's check, had its settings from its maker's servers, and showed nothing more: its render thread waited in the frame's End for the host's next frame, and the thread that begins that one waited for the lock of the Vulkan queue, which the render thread held. A Vulkan game of
VrApi's holds it from the copy of its pictures on; it only came to this when it drew slowly for the first time, as a quick game does not go on beside the wait: Phantom never did. Now the lock is left before End, which takes it itself for the host's own (`patches/40-queue-before-end.patch`).

### Every second frame (2026-12-28)

"In heavy maps, with the debris, it drops" (worn, Beat Saber). The song "$100 Bills" in Expert+ on the bench, every note cut by simulated hands, panels at 90 Hz, SteamVR at 72: the game made 48 pictures a second, with 17 % of the GPU unused. Two causes, one behind the other [M].

**The copy that waited behind the next picture.** The engine copies a finished picture for SteamVR in Vulkan, 0.7 ms, which is another GPU context than the game's, and kgsl holds the copy back until the picture is drawn. The game's next picture waits for nothing: it was on the same of
kgsl's rings by then, and its 12 ms went first. Now the copy's context is on the ring above, vrcompositor's (`encore/copy_ring.h`; it is written into the ioctl that makes the context, as Vulkan gives a priority only to who has `CAP_SYS_NICE`). The copy follows its picture in less than 1 ms, and the wait at a
frame's end went from 8 to 3 ms. The rate did not change by that alone.

**SteamVR gave the game every second frame.** vrcompositor adds up the GPU's time, and when a frame comes near the period it lets a game begin one frame in two (its "interleaved reprojection", seen in its frame timings as 27.8 ms from one to the next for 0.6 s at a time). That is made for a
PC, where a game either keeps the rate or does not, and where the picture between is made up from motion. Here the GPU is always nearly full, by Monado's warp and SteamVR's own work, and nothing is made up: Monado turns the last picture with the head at the panels' rate whatever the game does. So 48 was half
of 72, with some free moments. SteamVR's own switches (`motionSmoothing` off, each value of `motionSmoothingOverride`) change nothing here [M]. What does is a variable that vrcompositor reads as it starts, `__STEAMVR_OVERRIDE_PPF` [R, 2.19.3]: 1 is every frame. `quest1-steamvr.service` sets it.

It goes before the limit that somebody chose for a game in SteamVR's settings too (`framesToThrottle` under the game's key, "A frame limit", below): with 1 there, Beat Saber's menu stayed at 71.2 instead of 36 [M]. So `quest1-frame-settings` gives it before each
start only when no game has such a limit. One that is set for the first time holds from SteamVR's next start on, and while there is one, SteamVR halves a heavy game's rate as it did before.

The same song, a head that sways as somebody's who stands, the walls shown, 30 to 35 s, one run each [M]:

| | made a second | worst 5 s | shown | GPU busy |
| --- | ---: | ---: | ---: | ---: |
| as it was | 47.9 | 46.5 | 47.8 | 83 % |
| every frame | 57.6, 57.9 | 53.8, 56.5 | 57.5, 57.8 | 99 % |

With a head that does not move at all, 100 s: 48.4 and 59.7. With SteamVR's menu open over the song it makes no difference: some 32 both ways, as Monado's warp (5.9 ms of each 13.9) and vrcompositor (3.9) leave the game 3.6.

**What is left to 72**: the GPU is full. In ms of each 13.9: the game 7.2 to 7.5 (9.1 a picture), the warp 4.3 (3.5 each, 90 a second), vrcompositor 1.4, the copy 0.6. The warp costs the same with Monado of 2026-12-26 and with the walls hidden.
(Later that day: this bench had the panels' pictures uncompressed, which a headset has not, so its warp was dearer than the real one, and the warp has become a quarter
cheaper since: docs/direct-scanout.md, "so does Monado".)

**What a harder song waits for (2026-12-28).** "Power of the Saber Blade" on Expert+ (Original Soundtrack Vol. 6), without that mistake: 66 to 68 pictures a second, 59 to 65 in the worst 5 s, with a quarter of the GPU's time free. The game's main thread is what holds it back: 83 % of a core
of its own, at 2.3 GHz all the time, and never kept waiting for it (0.5 %). Of what that thread does, 55 % is Unity's own library, 13 % the game's code, 11 % the engine (nearly all of it the way of each call from the game into it), 5 % SteamVR's client library, 4 % the C library [M, `perf`, 8 s].
Unity's job threads are ready to run and wait for a core half of the time; at the frame threads' priority, by turns of 15 s in one song, the game made no more pictures (68.5, 69.4 without) [M].

Two traps of this bench. A head that does not move is not somebody's: Monado then keeps a picture instead of drawing it again (18 of 90 a second), and vrcompositor draws the walls itself. And `vrdash` with a word it does not know opens the dashboard.

### The game's own frames, worn (2026-12-25)

The owner wore it and was far from 72, worst in the menu, with skipped pictures that made the view tremble. Our figure of that hour was 71.8: vrcompositor's rate, which shows a picture at each of its vblanks,
new or not. SteamVR's own count for the second run: 9847 presents, 5274 dropped, 5111 reprojected.

What the game made, by its engine's log, in windows of 300 frames, the headset worn, panels at 90 Hz with SteamVR at 72 [M]:

| | frames a second |
| --- | --- |
| the menu, once loaded | 53 to 71 |
| songs, nothing open | 68 to 70 in the first run, 70 to 72 in the second (one window of 60: the headset was off for a second) |
| the dashboard or the room view open, vrcompositor compositing as it should | 36, 38 and 47 |
| the start of a song with the dashboard open | 27 |

These are frames made. How many of them are shown was not known: the layer says it now, every 5 s ("an app's own pictures": new ones a second, frames that showed the one before again, pictures never shown, the longest).

**Three causes, read in the logs and the code, each with its change** (measured below: the first acts, the two others gained nothing that shows, and none of them was what loses most):

1. **Ten seconds after each change between menu and song.** The menu is 1216x1344 an eye, a song 1008x1120. Monado composites the game's picture out of buffers of its size, and the old ones went only after 10 s without use;
   vrcompositor composited meanwhile, which costs the GPU more. 8 such changes in the two runs, 73 s in all [M, the layer's log]. In the menu: 60 and 53 frames a second in such ten seconds, 67, 71 and 64 in the 13 s after them [M, one spell,
   the menu just loaded, so not all of it need be this]. Now the buffers go once three frames in a row had another size and no frame shows one of them, at most once a second (`q1_app_refit`).
2. **The game's memory in swap.** 14000 to 31000 pages a minute read back; the starts of two songs stood still for 1.3 and 1.8 s, 7663 and 2078 pages waited for [M]. Its cgroup had no `memory.low`. A group of its own with 900 MB was tried
   (`q1-memguard`), and is not in: it takes the memory from Steam's page ("Started from Steam", below).
3. **A wait at each frame's end** for the copy of the frame before [G that it costs frames; read in the code]. It protects a picture from being drawn over while it is copied. Each copy is now waited for just before its own picture's turn (`needed_at`).

**The dashboard open is another case** and none of the three explains it: 36 and 38 frames a second with the picture composited by Monado all the while. What the log has of it: Monado's warp took 3.6 to 4.7 ms of GPU instead of 2.1 to 2.4, 90 times a second, so 4.5 to 5.9 ms in each 13.9
instead of 2.6 to 3.0; vrcompositor cleared 74 to 88 % of its eyes instead of next to nothing, and drew Steam's page itself ("something through it") rather than leave it to Monado. With the game's 5.5, vrcompositor's 1.6, Steam's page 1.5 and the copy 0.8 of the bench above, that is 14 to 15 ms of work for 13.9 ms [G: the sum of two
different sessions]. At panels of 72 Hz the warp would take 1 ms less.

**Measured the same evening** [M], one run each on one boot, nobody wearing it, the recorded head, panels lit; "all" is the three changes. *Made* by the engine's count, *shown* are new pictures in vrcompositor's frames, in brackets the worst five seconds in a row:

| | made | shown, installed | made | shown, all |
| --- | ---: | ---: | ---: | ---: |
| 72 Hz: menu, first 10 s | 68.9 | 66.0 (65.6) | 67.8 | 65.5 (63.7) |
| song, first 10 s | 60.0 | 60.7 (52.8) | 62.2 | 60.8 (60.4) |
| song, nothing beside | 67.3 | 57.6 (50.7) | 66.6 | 58.5 (53.5) |
| song, dashboard used | 59.9 | 55.1 (44.1) | 61.1 | 54.0 (41.7) |
| song, spectator | 69.7 | 60.1 (58.6) | 70.0 | 56.5 (55.3) |
| 90 Hz: menu, first 10 s | 64.0 | 41.6 (39.9) | 68.9 | 55.9 (55.3) |
| song, first 10 s | 67.9 | 59.4 (57.9) | 65.9 | 60.0 (57.7) |
| song, nothing beside | 66.9 | 56.4 (47.4) | 65.0 | 55.1 (44.7) |
| song, dashboard used | 50.6 | 43.4 (29.1) | 53.9 | 45.3 (34.9) |
| song, spectator | 71.8 | 58.4 (56.0) | 71.8 | 58.1 (56.6) |

72 is held nowhere. vrcompositor had 71 to 72 in nearly all of it. The buffers go 0.2 to 0.9 s after a change of size, not after 10 s; that shows at 90 Hz in the menu, not at 72.

**What loses most: the picture comes just as vrcompositor takes one.** With nothing beside the song the GPU is 61 to 66 % busy, and 8 to 11 pictures a second are finished and never shown, the one before shown again instead. A trace of two seconds at 72 Hz: vrcompositor takes the newest picture 10.5 ms after
its vblank (10.3 to 10.6), and the game hands its own over 9.1 ms after it (8.0 to 10.2), as soon as SteamVR's wait lets it. Some come just before that moment and some just after: 129 of 150 frames had a new picture. At 90 Hz the same, spread wider (127 of 150). A model with these times gives 131 for what was, and 146 if each
were handed over 1 ms after that moment instead of just before it. What was done: "Handed over beside the pick", below. More than the game makes it cannot give, and that is 65 to 67 in this scene.

**The dashboard** is CPU and memory: all eight cores 96 to 100 % busy, 4500 to 6700 pages a second read from swap and 9000 to 10000 written, 340 to 400 MB available, the game with 260 MB in memory and 900 MB out. The GPU is 66 to 80 % busy; at 90 Hz Monado's warp takes 4.8 to 5.5 ms of each 13.9 there, 2.8 without. **The spectator** costs the GPU
0.3 ms of each 13.9 at 72 Hz and no picture that shows.

What these runs do not say: a dashboard that opens pauses this game, so the scenes after it are probably of a paused song; the return to the menu never came for that reason. The bench started the game outside of Steam's cgroup, so `q1-memguard` never kept its memory: that change is still not measured. The bench uses Steam harder than a hand does. A game started
3 to 5 s after SteamVR gets no session at all ("failed to get HMD EDID vendor ID") and stays black.

### The newest finished picture (2026-12-26)

**Worn on 2026-12-26 Beat Saber was "far from" 72**, and the headset's log said what the bench had not: 70 to 71 pictures a second made and 57 shown without the spectator, 48 to 56 made and 43 to 48 shown with it, vrcompositor at 72 all along. Two causes, both found in a song on the bench, at 104 Hz.

**1. The wait "beside the pick" (next section) cost the game its frames.** The game's log names it: 114 to 127 slow frames in each 5 s, all of them 27 ms long, "UnityGfxDeviceW in guest.xrEndFrame". A game that needs just over 13.9 ms misses the window by a little and waits for the next one, two periods for one picture, again and again. In one song, by turns of 11 s:

| pictures made a second | with the wait | without it |
| --- | ---: | ---: |
| alone | 51, 52 | 65, 68 |
| with the spectator | 49, 54 | 67, 66 |

It is out: `pick_hold.h`, `app_pick.h`, the page and patch 32 are gone.

**2. vrcompositor shows a picture that it settled on early, not the newest one.** Without the wait 60 to 80 pictures in 5 s were finished and never shown, as before the wait. So our copy of the game's picture, which is made as the frame is submitted, takes the newest that is finished (`src/vklayer-steamvr/quest1_app_done.h`, `quest1_compose.c`):

- The game's layer counts vrclient's submissions and says in the memory of vrcompositor's semaphore, which both have open anyway, how many are submitted and how many of them the GPU is done with. No file, no change of the engine: any game of the headset's own has it.
- vrcompositor's layer counts the pictures that come into its ring of three. Which picture is which submission is the distance between the two counts. **None of SteamVR's own numbers could be used**, and three were tried: the picture's number, the number of the frame it is made for, and the value of vrcompositor's semaphore keep their distance to the count in a game that makes one picture a frame (1033 pictures of 1033, at the game's title), and each of them goes astray in a song, where a missed frame uses up a number.
- A picture is announced up to 3 ms before it is submitted, and one submitted less than 6 ms ago may not be in the frame's ring yet. In between, 7 to 13 ms after a submission, 950 frames of 950 had just the distance [M], so these frames vote for it. As long as it is not known, vrcompositor's own choice stands.
  Three simpler ways to learn it (eight frames in a row, bounds, two frames that contradict it) each took a wrong one now and then while a song loaded, and did more harm than good after it.
- Nothing finished that is newer: the last copy once more, turned to the head by Monado, rather than a picture the GPU still works on. Six frames of that while the game goes on mean that what was learnt is wrong; it is then forgotten, and vrcompositor's choice stands for half a second, longer each time it happens again.

The pose, the view and the place come from the picture that is taken, for both eyes the same. That no texture is read which the game may be drawing into: the reasoning is in the header, and `test_app_done.c` runs 6000 games, GPUs and vrcompositors in any order.

Beat Saber, one song, 104 Hz with SteamVR at 72, the recorded head, panels lit, nobody wearing it, 11 s a turn, two reports of 5 s each [M]; the rows are of three starts of the game:

| shown a second (never shown, in 5 s) | alone | with the spectator |
| --- | --- | --- |
| as it was: vrcompositor's choice, the wait | 47.1 (11), 49.5 (22), 47.9 (16), 48.9 (11) | 51.5 (39), 44.7 (23), 48.5 (31), 45.5 (11) |
| vrcompositor's choice, no wait | 56.5 (64), 53.7 (48) | 56.9 (64), 57.7 (61) |
| **the newest finished one, no wait** | 61.2 (25), 65.2 (20), 51.1 (9), 62.0 (6) | 67.4 (4), 68.0 (7), 65.2 (11), 65.2 (8) |

What is shown is now what the game makes, less one or two a second. It still makes 60 to 71 in this song and not 72 throughout: the next thing to look at.

### A CPU for the thread that draws, and both of two pictures (2026-12-26)

**Where the game's time went.** The render thread ran 58 to 63 % of the time in the song and **stood ready without a CPU for 15 to 17 %**, 2 ms of each frame, though it is `SCHED_FIFO` (`/proc/PID/task/TID/schedstat`) [M]. The scheduler's trace says
why: 3000 times a second it is pushed off by realtime threads that go first and run for some microseconds, SteamVR's, Monado's, the sound's, the driver's. The kernel wakes each of them on the CPU where it ran last, though another of the three is idle. So that thread has CPU 6 alone, as the
one that waits for the frames has CPU 7: the engine gives it to the thread that ends the frames (`encore/frame_thread.h`), and `q1-cpuset` keeps every other realtime thread of userspace on 4 and 5 for as long as a game's thread is there. It waits 0.3 % now. The game makes 71.2 to 71.9 pictures a second in every turn, the
spectator on or off; before, 65 to 71.6. vrcompositor stays at 71.8 and Monado has no frame late. A fifth of the pushes were the bench's own (the recorded head is a realtime thread): it runs on the tracking's CPUs since.

**Then the pictures that were made and never shown**, 16 to 31 in 5 s. At the same rate, game and panels keep their distance: when the GPU ends the pictures at about the moment the frames look, one frame finds two of them and the next none. A frame that finds two finished ones, neither shown yet, now
shows the older one and the next frame the other (`q1_take`). That is one frame of age, as long as it serves: after a second without a late picture the newest is shown again. (Up to eight seconds of patience when it was needed again soon after made no difference.)

**What was learnt of the pictures is kept.** A hitch, as a song loads or ends, had vrcompositor's own choice back for up to 32 s, and at times for good: in a game that keeps each vsync the last submission has the same age at every frame, half a millisecond for minutes in the record of one song, and only frames 7 to
13 ms after one vote. Now it is forgotten only when a frame contradicts it, and believed again as soon as enough frames in a row would have
gone well by it: what they would have shown is followed meanwhile. (Judged by what was shown instead, vrcompositor's choice, often not finished yet, no proof ever came: 53 to 58 of 71 for the first half minute of one song in five.)

Beat Saber, one song, the panels at 104 Hz and SteamVR at 72, the recorded head, panels lit, nobody wearing it, turns of 11 s with two reports of 5 s each [M]; a row is one start of the game:

| | made a second | shown a second | never shown, in 5 s |
| --- | --- | --- | --- |
| before, alone | 70.8 to 71.5 | 65.8, 69.4, 68.0, 67.4, 67.0, 68.0 | 11 to 29 |
| the CPU, alone | 71.2 to 71.8 | 67.2, 66.8, 68.6, 67.8, 65.6, 66.4 | 16 to 31 |
| the CPU, both pictures, alone | 71.6 to 72.0 | 70.0, 70.2, 70.0, 70.6, 70.6, 70.0, 70.8, 70.2 | 4 to 9 |
| the same, with the spectator | 70.8 to 72.0 | 68.0, 69.6, 71.0, 70.4, 69.8, 68.8 | 4 to 12 |

**Tried and left out: the frame's end on another thread** (`VENTURE_XR_ASYNC_END`, 0.8 ms of the render thread's): 68 to 71 pictures a second with it and 65 to 72 without, by turns in one song. A first comparison, a start of the game each, had said 61 and 69: the first start after SteamVR's is the slow one.

### Two pictures over the whole view (2026-12-26)

**Phantom: Covert Ops had 3 pictures a second while it loaded, and never got out of that state.** The GPU was busy all the time, and not with the game: Monado's warp took 8 to 10 ms of each 13.9 instead of 2.3, vrcompositor 2.9, the game 0.4; vrcompositor had 25 frames a second [M, `gpuexcl.py`]. The game hands
over its scene at half its brightness, with a colour scale of 2, and its menus as a second picture as large as the view [M, its layers written down]. SteamVR's OpenXR has no colour scale, so the engine drew the scene by itself and handed it over as a translucent panel before each eye, and everything on the panels went through it, blended in linear light at each pixel, at
every frame of the panels. The two are drawn in one now, once for each of the game's frames, and SteamVR is given one picture for the eyes, as from any game; a picture whose scale makes it transparent, as a fade between two, is left out (`encore/one_picture.h`, patch 33). Venture keeps them apart for a headset's runtime that is not ours.

Started from Steam, the panels at 104 Hz, nobody wearing it [M]:

| | shown a second | vrcompositor | Monado's warp |
| --- | ---: | ---: | ---: |
| before | 2.8 to 3.0 | 21 to 31 | 8.3 to 10.2 ms |
| drawn in one | 49 to 62 | 71.8 | 2.6 to 2.7 ms |

### A picture shown again was brighter (2026-12-26)

**Worn, in Beat Saber, Phantom: Covert Ops and Hand Physics Lab: the whole picture flashes white, more when the game is late, most with the dashboard open** (issue #216). The game's picture is in linear light for vrcompositor, and our copy of it encodes it for Monado. A frame that
shows the last copy once more (above: a third of them on the bench, most of them in the worst moments of that session) went on saying "linear", so Monado encoded it a second time. Since 7448974, of the same morning.
What the buffer holds is said in one place now (`q1_app_encode`, `quest1_appcopy.h`, `test_appcopy.c`).

Measured in Beat Saber's menu, unworn, the panels' own pictures taken at such frames: mean level of the green channel (0 to 255).

| | an ordinary frame | a picture shown again |
| --- | --- | --- |
| before | 17.0; 19.8 with the dashboard | **62.3; 52.5** |
| now | 16.8; 19.6 to 20.0 | 16.8; 19.7 to 20.0 |

Two measurements before that one had said that nothing was wrong: pictures taken at random fell on ordinary frames, and with the game frozen the panels showed no difference. The one that counts takes its picture at the frame in question.

### A picture shown again trembled (2026-12-26)

**Worn, Phantom: Covert Ops: "the view trembles enormously"** (issue #224), and nobody expects that of a game that is only slow: its picture has a place in the world. A frame that shows the last picture once more took it with the re-projection of the frame before, in which that frame's head is counted
too. The picture then turned with the head for one frame, and was back in its place at the next. What is kept now is where the picture lies in the world, and each frame puts its own head to it (`quest1_keep_view.h`, `test_keep_view.c`); a stream's picture goes the same way.

Measured in Beat Saber with the recorded head, unworn, panels at 90 Hz: how far a picture shown again was from its place, at the middle of an eye, in pixels of the panel (the menu, then with a load on four CPUs).

| | on average | at most |
| --- | --- | --- |
| before | 7 to 13; 11 to 22 | 35; 84 |
| now | 0; 0 | 0; 0 |

(The first five seconds of the old code, as the game's window appears, are left out: 4510 on average. The new code is measured with its own arithmetic: that the place itself is right is what the unit test checks, with a head turned by 5 degrees.)

### Which picture is finished is read off its texture (2026-12-27)

**Phantom: Covert Ops still trembled, "often different in the two eyes"** (issue #224). The count of "The newest finished picture" above takes the distance between SteamVR's numbers and the submissions from what most frames say, and that distance is another one in a game at 35 to 45 pictures a second. It then knew nothing (315 frames of 348 in one trace), or believed one too much:
finished pictures were passed over, and at other moments one was taken that the GPU still worked on.

**What is known for sure is the texture.** Traced in the game with SteamVR 2.19.3:

- vrcompositor makes three textures and gives them to vrclient, in the game, as files. vrclient draws the game's picture into one of them in a render pass and a submission of its own, right before the submission that signals the picture; no barrier says so.
- The number of a picture reaches vrcompositor one or two frames **after** the submission, not up to 3 ms before it as it was written above: up to two of the three textures hold a picture already whose number is not known yet.

So (`quest1_app_order.h`, with `quest1_apporder.c` in the game and `quest1_apporder_read.c` in vrcompositor): the game's layer writes, for each texture, the count of the last submission that drew into it, in the page both processes have already. vrcompositor's layer asks the kernel once a texture which of its own is the same file (`kcmp`).
A new number at a place goes with the count its texture has then, if number less count did not go down: a frame that the game missed uses up a number, never a count. A texture that is drawn into again is no longer the picture of its number. Whatever does not fit is "not finished", never a guess.

**Most starts of Phantom froze with it (found and corrected 2026-12-27).** The game made its 71.8 pictures a second and 2.4 to 2.6 of them were shown, for as long as it ran, in seven of eight starts; the eighth was the one that had been looked at. A number whose count did not fit was looked at once more at the next frame, as one whose
picture was not submitted yet. Numbers never come before that, and by the next frame the texture had the picture of three later; with that wrong pair the next number was the one that did not fit, and so on for good. A frame then had a finished picture only where it may not take one (the texture that the game draws into next), and showed
its last one again until that was 400 ms old. Now a number is looked at once, as it comes, and of two pairs that contradict each other the later one is right. When nothing is finished for 18 looks the count of the submissions decides for 10 s, and longer each time. The looks of the trace are in `test_app_order.c`: 10 of 10 wrong before, none now.
Phantom, two starts of two: 70.6 to 71.4 a second [M].
The count of before stays for what has no such page: another SteamVR, the first pictures of a game.

`test_app_order.c` plays 10 000 looks of a game, a GPU and a vrcompositor each at 72, 90, 35 and 20 pictures a second, with numbers that come late and frames missed: none said to be finished too soon, none of the finished ones not known. On the trace of 300 frames of the real game, a finished picture was known at each.

Measured by turns of 10 s in one start of each game, both ways in one build, panels lit, nobody wearing it, 72 Hz [M]. A probe read each picture's texture as it was taken and its state on the GPU. In the last two columns the GPU was held at 414 MHz, so that Phantom made what it makes in its heavy scenes:

| | Beat Saber, the count | the textures | Phantom, the count | the textures | Phantom slowed, the count | the textures |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| taken before the GPU was done with them | 20 of 2859 | 0 of 2158 | 5 of 2146 | 0 of 3215 | 0 of 1472 | 0 of 2158 |
| shown a second | 70.8 | 71.7 | 69.5 | 71.2 | 40.9 | 40.6 |
| finished and never shown, in 5 s | 3.7 | 0.3 | 9.8 | 3.0 | 10.0 | 1.6 |
| the last one once more, as nothing finished was known, in 5 s | 3.7 | 0 | 1.8 | 0 | 103 | 0 |
| the longest that one picture stayed | 42 ms | 28 ms | 42 ms | 28 ms | 84 ms | 42 ms |

**What this does not say.** In the slowed game neither way took an unfinished picture. What is gone there is the unevenness, pictures that stayed for up to six frames; whether that was the trembling, only somebody who wears it can tell, and the issue stays open until then.
And the first probe was wrong: it said that three quarters of the pictures changed after they were shown. It took a number to come before its submission, and so read textures again that held a newer picture by then. Of the 499 that nobody had drawn into two frames later, none had changed.

**A game with several rings goes by the count** (the same day, before any release had it). All the games were run with it, and the Synth Riders demo showed 47.9 pictures a second in one start and 16 to 24 in others, of the 71.8 it made; 63 to 68 with the count, by turns in one start [M]. A trace of 1800 frames says why. SteamVR keeps one texture at each of the
three places in the games above. This one has nine, three at each place, and each frame looks at three others of them, so the number at a place belongs to a picture in another ring than the texture that the frame has there. Now a place whose texture changes three times within a few seconds means "not one ring" (`q1_rings_one`), and the count decides as before 2026-12-27. Its layer's log says which it is.
Which frame could show which picture in such a game is not worked out.

With it: Synth Riders 67 to 69, Smash Drums 71 to 72, Kizuna AI 70 to 71, Beat Saber 71 (its menu), each making 71.7 to 71.8 [M].

### Handed over beside the pick (2026-12-25, taken out on 2026-12-26: above)

SteamVR lets a frame begin, and the one before be handed over, at a moment of its own. In the traces [M] it stood 2 ms before the pick all along at 72 Hz, and wandered from 8 to 12.6 to 4 ms after it at 90 Hz. Each time the finished picture
and the pick meet, pictures are lost. Three ways, in a model on the traced times (two seconds at each rate: the game's drawing, the GPU's time after it, SteamVR's moment), new pictures in 150 picks and the age of a picture when it is picked, from the moment the game began to draw it:

| | 72 Hz | 90 Hz | at 72, 4 % of the frames late | age (spread), 72 Hz |
| --- | ---: | ---: | ---: | ---: |
| measured | 129 | 127 | | |
| the model of it as it was | 131 | 139 | 131 | 27.4 ms (14.7) |
| ready just before the next pick (handed over 7 to 9 ms after one) | 146 | 124 | 140 | 20.8 (0.5) |
| **in a window, 1.5 ms to half a period after a pick** | 150 | 150 | 145 | 26.3 (0.5) |

At 72 Hz the model finds what was measured; at 90 Hz it finds less loss than there was, so something else takes part there. The middle row is how Meta's own runtime saves age. This game draws for 11 to 14 of the 13.9 ms and has no such time to spare. The window costs no age, and takes away its spread: a picture that is 15 ms older or younger than the one before is what is seen
as trembling.

So (`encore/pick_hold.h`, `quest1_app_pick.h`, `patches/32-beside-the-pick.patch`): our layer in vrcompositor writes when it took a picture, the picks' period as measured, and how long a frame then takes to the panels. The engine holds a finished picture until the window, by at most a period. Without that page, or with one older than 0.1 s, nobody waits. It
also compares the display time that the game was told with the real one, and says it in its log each 300 frames. Putting it right by whole periods was tried and is out: over a real song the correction jumped by one or two periods, and back.

### Started from Steam (2026-12-25)

**A game started from Steam was not the game of the benches.** Steam's session sets `QUEST1_VKSHIM_WSI=1`, so that its windows can present to X11, and the game inherited it. Our shim (`quest1_vkshim.c`) then stands between SteamVR's library and our layer, and the layer, which gives SteamVR's wait for its ring of pictures one
picture less (`from_vrclient`, #175), no longer saw whose wait it was. The game's queue stood still 75 and 109 times in two seconds, 7 to 11 ms in the middle; without the variable, 0 times of 115 frames [M, traces]. `encore-run` takes it out of the game's environment.

Measured, started by Steam, over the same song, unworn, the recorded head, panels lit, turns of 10 s in one song, new pictures shown a second (worst five seconds in a row):

| | made | shown | finished and never shown, a second |
| --- | ---: | ---: | ---: |
| 72 Hz, the variable out, handed over at once (1 turn) | 71.4 | 66.9 (66.2) | 3.9 |
| **72 Hz, the variable out, beside the pick** (1 turn) | 70.2 | 70.2 (69.5) | 0.1 |
| 90 Hz, as Steam starts it, at once (3 turns) | 68.0 | 55.9 (53.5) | 12.1 |
| 90 Hz, as Steam starts it, beside the pick (3 turns) | 70.0 | 58.4 (56.5) | 11.3 |
| 90 Hz, the variable out, at once (1 turn) | 66.6 | 56.6 (54.3) | 12.2 |
| 90 Hz, the variable out, beside the pick (1 turn, the song's first) | 55.9 | 49.0 (46.5) | 6.2 |

The 20 s after the turns at 72 Hz had 70.8 to 71.6 a second. These runs had the correction of the display time in them, which moved the game's times by one or two periods every few seconds.

**The build without it, the same evening**: the layer and the engine of this branch with main in it, two turns of each kind in one song (three starts of the game), the menu as it had just loaded, the spectator with Remote Play's encoder running:

| new pictures shown a second (worst 5 s) | 72 Hz | 90 Hz | 90 Hz, second start |
| --- | ---: | ---: | ---: |
| song, handed over at once | 62.4 (60.6) | 58.9 (56.1) | |
| **song, beside the pick** | 69.3 (65.8) | 64.6 (62.8) | 67.2 (64.6) |
| song, beside the pick, the window from 3 ms on | | | 66.2 (63.6) |
| menu, beside the pick | 68.4 (65.8) | 63.0 (61.4) | 65.3 (62.8) |
| song and spectator, beside the pick | 69.9 (69.4) | 63.7 (62.6) | |

The game made 70 to 72 all the while. The display time it is told is 14 to 16 ms after the real one at 90 Hz and 18 to 29 at 72; why is not looked into.

**What is still lost at 90 Hz**, 3 to 7 a second, from traces that hold the uniforms of vrcompositor's pass too. A frame has a picture of its own, settled as vrcompositor begins to make it, and beside it the newest there is; the pass takes the newest only if its number is the frame's (what `q1_app_slot` calls an eye is that number). In 19 of the 22 pictures that no frame showed
in time, of 422 handed over beside the pick, the picture was there as the newest when the frame was submitted, and the frame showed its own, the one before. That happens more to a picture that comes before vrcompositor's last frame is done on the GPU (12 of 71) than after (10 of 351), and at 90 Hz one frame in ten is done only 4 to 4.7 ms after its pick instead of 1.4.
But a window from 3 ms on gained nothing. What was done instead: the section above.

**The dashboard, and 900 MB kept for the game** (90 Hz, Steam's pages used by the bench):

| | shown | the game's memory in swap | Steam's pages in memory |
| --- | ---: | ---: | ---: |
| as it is (2 runs) | 37.4 (24.7) and 38.2 (35.1) | 950 MB | 221 and 229 MB |
| 900 MB kept for the game | 34.8 (31.7) | 260 MB | 9 MB |

With the memory kept, Steam's page no longer answered the bench, whose 24 s took more than 140, and the menu took 55 s to load instead of 26 to 28. One run, and it is enough: the memory is not there to give. The way is less of it used, not another share.

**Steam's frame limit (#65)** did nothing to the game at 72 Hz: 71.6 pictures a second before, 71.5 with 36 asked for, 70.8 after. The message that the quick menu's slider sends (`SteamClient.System.Perf.UpdateSettings`) was taken without an error, Steam never told a state of its performance settings, and no limit appeared on the X screen.
The slider itself was not moved by hand.

### An exception's cost (2026-12-24)

Beat Saber was pressed into the menu in the middle of a song's start, and threw some 30 `NullReferenceException` in each frame from then on: 47 ms a frame, 20 frames a second. Each cost 1.5 ms [M, perf: 47 % of
the main thread's time in the engine, 15 % in malloc]. A C++ exception, which il2cpp's are, asks `dl_iterate_phdr` once a frame of its stack, and the engine made the whole list again each time: the names of all
libraries copied, sorted, a mapping made and dropped for the record. The list is now kept until a library comes or goes (patch 22, `Linker::images_epoch`), and the record stays with its thread. A game that
throws without end is not made right by it, and many throw now and then.

**To see it**: `try.sh trace quake` takes two seconds of the engine's calls (`encore/trace.h`), of every submission, wait and signal of the app, vrcompositor and the others (our layer built with `tools/headset-dev/app-trace.patch`, test only). `frames.py` says who is behind on the GPU, which semaphore the app waited for, who signalled it and after how long,
then two frames event by event. The GPU's own account is `gputrace.sh` and `gpuexcl.py` (tools/headset-dev): each program's time without what preempts it.

**Large broken blocks for one frame as a game lags** (worn, 2026-12-29, Pistol Whip). When nothing says which of a game's pictures is finished, vrcompositor's own choice stood (`q1_take`). That is right while the choice is the picture shown already. A new one is announced
before it is submitted, though: usually by up to 3 ms, and in the session's log by up to 0.4 s while the game loaded [M]. The GPU has not begun it then, and the copy was made from whatever its texture held, tile by tile. Now the last copy stays while the GPU has finished no picture of the
game's since the frame before, for 1.5 s at most (`Q1_TAKE_IDLE_NS`), and after a silence for three frames at most (`Q1_TAKE_HUSH`): `test_hush` in `test_app_done.c`. The log's line about a game's pictures counts the new ones shown that nothing proved finished: in 5 s of
Phantom: Covert Ops' loading, 85 frames had nothing known, and no picture was shown unproven [M, on the headset, panels lit].

### What the engine draws, in the right eye (2026-12-29)

Worn, Phantom: Covert Ops: the text of its loading and "view recentred" stood far too much to the side in the right eye, while the game itself was right. SteamVR has no layer for these (a colour scale, a cylinder), so the engine draws them as each eye sees them and shows them on a quad
before that eye (`drawn_layers.cpp`). Both quads took their picture from one chain of two layers, the right eye's by `imageArrayIndex` 1. **SteamVR shows a quad the first layer of its chain, whatever `imageArrayIndex` says**: a program of ours with a red first layer and a green second one
showed both eyes red, and each its colour with a chain an eye [M]. The middle of a view is elsewhere in each eye, hence the text to the side. Each eye has a chain of its own now, and a quad of a game's own that names another layer than the first is drawn by the engine too (patch 62,
`encore/quad_part.h`).

The two quads were also as large as the view, for a line of text: all that SteamVR and Monado draw then went through two translucent panels, at every frame of the panels ("Two pictures over the whole view" above has what that costs). They are as large as what is drawn on them now; SteamVR
shows the part of a picture that it is given, the right way up [M, the same program].

## The field of view

A game asks `vrapi_GetSystemProperty...` for it, 7 and 8, and Meta's runtime answers with twice the wider side of the left eye (`libvrapiimpl.so`, 0x183484 and 0x1836e8) [R]. The Quest 1's eye is 52 and 42 degrees to the sides, 47 up and 53 down ([quest1-lens.md](quest1-lens.md)): **104 by 106**.
The engine works out the same from SteamVR's angles, which are Meta's own here [M: the log's "Host eye FOV"]. Only the very first start of a game had nothing to work with, and was told Venture's nominal 90, for as long as it ran if it asks once: it is told 104 by 106 now (`encore::kSuggestedFov`).

**QuakeQuest's picture in three quarters of the lens' width is the game's own.** While it plays its demo, and in its menu, it draws on a screen of 2 by 1.5 m, 1.5 m away (`SCREEN_COORDS` and `modelScreen` in its v1.4.1 `QuakeQuest_SurfaceView.c`), over a colour of 1 % red: the dark red that reaches the edges of the lens in the snapshots [R].
A game that is played fills the view.

**The size of an eye is a multiple of what a game is told** (Venture's `eye_scale`): Beat Saber renders 1.206 times as much, so it is told 1008x1114 to render 1216x1344. It shows its start at 1.0 for 15 s. A start that ended in these wrote 1.003 down, the next one was told
1216x1344 and asked for 1472x1616, which vrcompositor could not allocate ("Failed to allocate new VRCompositor image"): "Unable to submit Oculus frame", and no picture any more [M, 2026-12-24]. Less than what is known is written down only when three starts
in a row stay under it, each for 90 s (patch 25, `encore/eye_size.h`) [T]: 90 s alone came about with a start left standing at its warning, and the next one drew 1472x1616 at 45 frames a second [M].

## What Horizon OS did for a game, and what is done here

| Horizon OS on this headset | Here |
| --- | --- |
| An eye of 1216x1344, 72 Hz | the same eye, set by `encore-cli` [R]; the rate is the headset's, 72, 90 or 104 Hz. Until 2026-12-24 `encore-cli` held games at 72 whatever the panels did (`VENTURE_FRAME_RATE`) |
| `vrapi_SetClockLevels`, `XR_EXT_performance_settings`: CPU 0-4 = big cores held at 979, 1344, 1651, 1958, 2304 MHz; GPU 0-5 = 257, 342, 414, 515, 670, 710 MHz (`powerhint.json`) [R] | nothing to raise: while the panels are on, Monado holds the big cores at 1651 MHz at least, and more under load, and the GPU's governor is `performance` ([performance.md](performance.md)). A game that asks for less does not get less: warmer, not slower |
| Marked main and render threads `SCHED_FIFO` 48 on CPUs 4-7 (`threadpolicy.conf`, ELEVATED) [R; G that a game's go there] | the threads that wait for and end the display's frames take `SCHED_FIFO` 1 after 72 frames (patch 21), below SteamVR's and the audio's, and the one that waits has CPU 7; the rest is at nice -10, which `steam.service` allows; CPUs 4-7 by `device/holo-cpuset.sh`, whose group keeps a tenth of the time for the others |
| The game in front: `schedtune` boost of top-app [R] | a cpu cgroup of its own, weight 4096, as Steam's interface has (`q1-cpuset`, new) |
| Fixed foveation, levels 0 to 4 | the same numbers, read in the last runtime for the Quest 1 (`libvrapiimpl.so`): sharp within 20x26, 17x19 or 13x14 degrees of the lens' middle, then falling to 1/8 or less. OpenGL games, on the own driver only |
| Dynamic foveation (the level follows the GPU's load) | the level asked for, always |
| `vrapi_SetExtraLatencyMode` (a frame more of time) | refused by the engine [R]; to be looked at with a game that needs it |

No helper with root was needed: the clocks are Monado's, the groups `q1-cpuset`'s.

## Memory

Android had swap here too, half of the memory: `SwapTotal` 1950172 kB of `MemTotal` 3900352 kB on this very headset [M, 2026-10, recon; that it is zram: G, the size is Android's
usual one for it]. So zram is no advantage over Android; ours is larger (3 GB) and zstd.
At its home, Android had 1948 MB available [M]. Here, with Steam and SteamVR idle and the dashboard hidden:

| | MB available |
| --- | --- |
| As it is | 887 [M, 2026-12-21] |
| Steam's and SteamVR's interfaces, unseen, pressed into zram (`q1_webtrim.h`) | 1077 to 1230 [M, 2026-12-21] |
| With a test program that keeps 800 MB in use, incompressible | 426 [M, 2026-12-21] |
| Steam's web interface ended while a game runs | about 860 more [M, 2026-12-22, for the ending; not tried with a game] |

So a game has about 1 GB before anything of it is compressed, half of Android's. What follows from the code, **not measured**:

- `encore-run` asks for 1500 MB before the engine starts, and memguard makes them of the interfaces, at once.
- The game's own cold memory then goes to zram (a page back: 20 us). Textures and eye pictures cannot: they are the GPU's, and are never swapped. A game with much of them is the one that will not fit.
- The engine without ANGLE saves its copies of what it uploads and its pipelines. The Java machine has 512 MB at most, 16 at the start.
- Under 80 MB when that is a danger (2026-12-26, below), or 200 with the storage thrashing, the game is ended before the headset freezes (`q1_memguard.c`).
- **A game that needs nearly all there is** has the kernel set for it while it runs (`quest1-gameswap`): [performance.md](performance.md), "Pistol Whip beside Steam".
- **If a game does not fit**, it is ended. Ending Steam's and SteamVR's web interfaces for it was tried on 2026-12-27 and taken out ([performance.md](performance.md), "Steam's menus ended for a game"): they stay beside every game.

**A game that takes memory faster than it is compressed (2026-12-26).** The Synth Riders demo and Pistol Whip, started from Steam, were ended 13 and 24 s after they came in front, before their first page: `q1-memguard` saw 49 and 65 MB available for 2 s. That was no danger: 5.7 GB
of swap free, a ratio of 5 in zram, 31 and 45 pages a second read back from storage [M]. The interfaces had nothing left to give (21 and 123 MB), and the game took 50 MB a second, faster than the kernel compresses. Two changes:

- **The game makes room itself.** Under 110 MB available, and until there are 170 (220 and 320 until 2026-12-27), `memory.high` of the cgroup of Steam's processes, where the game is, goes 64 MB a second under what they hold, never under 300 MB: the game's own cold pages are compressed, and what takes more there does that work first (`gamebrake_high`,
  `src/memguard/q1_webtrim.h`).
- **Little memory alone ends nothing for 12 s.** After 2 s as before with less than 512 MB of swap free or 400 pages a second read from storage (`low_ends`); a game that loads reads 100 to 200 of its own files.

Synth Riders, started four times from Steam with 609 to 1222 MB available, was ended in none, and showed 62 to 71 pictures a second in its menu 100 s later, with 291 to 327 MB available; the least on the way was 45 [M]. (With 600 MB kept for it and 150 pages a second, one start of two was ended.) **Pistol Whip does not fit**: ended 45 s after its start with 58 MB available (issue #211), when the game and Steam together held 577 MB: the rest is its textures,
which cannot be compressed. **2026-12-27:** it now comes to a first picture, 61 s after its start with 286 MB available, stands still there, and reads its own code back from storage 1000 to 3600 times a second. The headset froze and started again 60 s after it began, for a fault in the kernel that this brings out
(docs/kernel-security.md, "A freeze under memory pressure that was the kernel's own fault"). `q1-memguard` ends a game that goes on like that for 15 s. **The same evening it fits**: [performance.md](performance.md), "Pistol Whip beside Steam".

**Three pictures of an eye, not nine (2026-12-27).** A game of VrApi's (the interface of the first Quest games) draws into three textures in turn. Venture gave each its own chain of SteamVR's, and SteamVR makes three pictures for a chain: nine, of 1216x1344 for each eye, 118 MB where 39 do, and
again as much for each other way a layer was shown. A chain now belongs to the place of a slot in a submission (`encore/places.h`, `patches/39-pictures-once.patch`), which is the first one for nearly every game. Retropolis, Elixir and V-Speedway: one chain where there were three [M].

**A layer that the engine draws reads the game's texture itself (2026-12-27).** SteamVR shows no layer around the player (equirect), so the engine draws those into the picture. It read them from a chain of SteamVR's too, which took a copy each frame: V-Speedway's sky is 8192x4096, SteamVR refused its 402 MB every time, and
nothing of the game was ever shown. On the headset's own OpenGL driver Vulkan sees the game's textures already, so the sky is read where it is (`shared_image`): V-Speedway shows 70 to 71 pictures a second, its first after 37 s [M].
It then stood upside down, its "LOADING" with it: the game's matrix mirrors the sky, which a Quest shows upright, as it does a cylinder (`patches/42-sky-upright.patch`).

**The files of a game (2026-12-27).** What the largest blocks of a game's memory are was listed for the first time (Gorilla Tag, loaded: 2008 MB of plain memory, 1.2 GB of it in zram, beside 870 MB of textures). One of them, 132 MB, began with `ELF`: the game's own program, whole. A game that maps a file got a copy of all of it
in plain memory, which can only go to zram, and the linker made another one of each library as it loaded it. On Android both are the file: what is read of it can be dropped again and costs nothing. So it is now (`patches/44-files-in-place.patch`, `encore/file_pages.h`): a private mapping of a file is Linux's own private mapping of it, and of a library
the pieces of 64 kB that are still the file's after the relocation, compared byte by byte, become the file's pages. A page that is written to is the game's from then on. Code that a game maps itself stays a copy, as the engine looks at it as it is mapped.

| No longer copied [M] | mapped by the game | loaded by the linker |
| --- | --- | --- |
| Gorilla Tag | 213 MB | 124 MB |
| Pistol Whip | 87 MB | 79 MB |

**The start's garbage (2026-12-25).** 13 to 15 s into Beat Saber's first song the picture stood still for 1.1 to 1.2 s, in two starts of three; 2.6 s once with the dashboard open [M, the engine's `[stall]` lines: cause gc, 17,000 to 20,000 pages read back]. It was the Java machine's collector.
Its heap has 110 MB after the start, of which 37 live, and was collected when the young generation was full, about a minute later: by then it had gone to zram, and all of it came back page by page with the Java machine stopped. It is collected at the first frame now, where a game loads
anyway, in 0.7 to 0.9 s on a thread of its own, and the heap gives back what it does not use (patch 24). Three starts of three without a stall in the song [M]. The stall of 1.2 to 1.4 s while a song is loaded, 1 to 2 s before it begins, is the game's own and as long as before.

**Before the first picture (2026-12-30).** At the first frame the collection is seen after all: the game's threads stand still in it, and its first picture stays for as long. In the logs of the last 18 starts of ten games [M]: 0.33 to 1.34 s,
and 2.5 s in one of Gorilla Tag with little memory left (30,000 pages read back). kd00r measured the same in Kingspray (0.33 to 0.53 s, one picture held for 502 ms by SteamVR) and had it done before the first picture. It begins with the OpenXR session now, 0.2 to 14 s before the first picture in the same logs (Gorilla Tag 14 s,
Pistol Whip 6.7, Phantom 2.2, Beat Saber 0.4 to 0.6), beside the game's own loading. The first picture waits for it only if it still runs, 3 s at most (the log says "The first picture waited ... for the start's garbage").

**A game that stands still in its own collector (2026-12-25).** One start of Beat Saber among the 40 or so of that night never drew again, 35 s after it began [M]. In the engine's log seven of its threads wait in the signal handler of Unity's collector (`sigsuspend`), and the main thread waits
for a lock; one of the seven had been waiting for the collector's own lock, which the thread that stops the others holds [R, the game's code at these addresses]. Likely the main thread needs a lock that a stopped one holds: neither can go on, and nothing outside
can help [G: the log had no stack of the main thread]. It did not come back in 16 plain starts, 5 with the dashboard opened and closed all the while, 6 with the bench's questions, and 8 with an asset sweep each quarter of a second.

So the engine looks for just that (patch 26, `encore/still.h`): no frame for 6 s, threads in the collector's handler, the main one waiting in a call, and all where they were 6 s later. It ends the game then, and `encore-cli` starts it again, once, when it was not three minutes old. Seen on the
headset with a game made to stand still: ended 12 s after its last frame, started again, and not a third time [M]. The log now also says what is on the stack of a thread without frame records, the main one among them, for the next time.

## The controllers of a game (2026-12-27)

Worn, 2026-12-27: Pistol Whip, Gorilla Tag and Phantom: Covert Ops had no controllers at all. Nothing was drawn in the hands and nothing answered.

Phantom also "makes the screens all black": that is its first page, some green lines on a black ground that ask for a click of the thumbstick. The click did go through on the bench with simulated controllers, before the change below as after it, held in front of the head, with fingers on them or lying aside. So why it does
not when the headset is worn (issue #217) is not known yet.

**The cause was ours.** `driver_quest1` told SteamVR of every Touch controller that it will drift in yaw (`Prop_WillDriftInYaw_Bool`), a line from the first days, when a controller had its motion sensor alone. SteamVR's OpenXR then gives a game the orientation as tracked and the position as not valid [M]:

| What the game gets for each hand | Before | Now |
| --- | --- | --- |
| An OpenXR game, `XrSpaceLocationFlags` | 5 (Pistol Whip) | 15 (Beat Saber, Hand Physics Lab) |
| A VrApi game, the tracking status | 133 (Gorilla Tag) | 143 (Phantom) |

The position itself was in the answer all the same, so a game that does not look at the flags played as it should (Beat Saber), and one that does had no controllers. The property is said now only for a headset without Meta's tracking.

**Why it was not seen before.** All of the benches counted pictures. The game had said it in its own log at every start: "LEFT Tracking status: False" (Pistol Whip). So a game counts as running only when it is seen to have its controllers: `tools/headset-dev/questgames/inputs.py` reads what the engine gave the game.

## Hands (2026-12-26)

Worn, Hand Physics Lab (issue #218): "the hands are too small, the controllers too, the controllers are placed wrong, and the game does not clearly see that I went over to my hands".

- **The size.** SteamVR gives no hand mesh, so the engine makes the hand that a game draws, and upstream's is 12.5 cm from the wrist to the middle finger's tip, all bones 2.5 cm long. It has a grown-up's 18.7 cm now, with the bones' usual lengths (`encore/hand_shape.h`),
  also for the hand that holds a controller. The size told to the game (`XrHandTrackingScaleFB`) is measured on the knuckles, no longer on the palm's first joints, whose place differs from one runtime to the next.
- **The change to hands.** Our driver keeps one device for a hand, whatever it holds, so SteamVR says "Touch controller" all along, and the engine hides the tracked hands of somebody who holds controllers. For a game that tracks hands, a hand whose device has no render model is a free one now: its interaction profile is
  empty, the game hears the event of a Quest and gets the hands (`encore/free_hands.h`, patch 35). A game that does not track hands goes on with the pinch as its trigger.
- **The controllers' rotation: the game took the player for one with free hands** (2026-12-27, read from inside the running game with the developer interface of a bench engine). Its hands follow either the controllers or the
  tracked hands, each from its own frame, and those two frames are a quarter turn apart. Which one is up to `OVRInput`, whose controller in use is none until a finger touches something [M]:

  | Two simulated controllers, held still | `InputManager.InputType` | Fingers along the controller's own direction |
  | --- | --- | --- |
  | nothing touched, before | 10, hand tracking | 0.22 and 0.11 of 1: they point aside and up |
  | the trigger of one hand touched for a moment | 5, controllers | 0.93 and 0.97 |
  | nothing touched, now | 5, controllers | 0.94 and 0.97 |

  The game's log says it too: "SWITCH TO CONTROLLERS", which the log of the worn session does not have in 25 s of play. The engine now says of a hand that holds a controller that its trigger is touched, a quarter of a second every two
  seconds, until the first real contact (`encore/first_touch.h`, patch 45); a free hand is left alone. **Not known:** why no real contact came in those 25 s, when a touch of one trigger is enough. The engine writes the
  first one of each hand in the game's log ("first contact of the right hand"), so the next worn session tells. **It did: see "Worn again", below.**
  The place itself was right all along: the game has the controllers 39.4 degrees under SteamVR's own pose and 5 cm behind it, which is what Meta's runtime gives, within 3 mm.

On the headset the game starts with it and draws hands of a usual size.

### Worn again, 2026-12-27: three more faults

"It still takes the controllers for hands, and their rotation is still broken; the hands have the right size, but three of my fingers are too near the thumb; and when both hands are lost the game goes over to the controllers."

- **Controllers taken for hands.** What the game does was read from its own code: it goes over to the controllers when `OVRInput` has them in use **and neither hand is tracked**, and to the hands as soon as one is. The log of the worn
  session has "SWITCH TO HAND TRACKING" 30 ms after a finger's first contact. The game says that it requires hand tracking, from which the engine took it for one without controllers and gave it the hands that SteamVR draws around held
  ones. It suggests bindings for the Touch controllers too: such a game gets hands only while they are free now (`patches/46-hands-or-controllers.patch`). On a Quest it is no different.
- **Both hands lost.** The device of a hand out of sight got its controller's render model back, by which the engine knows a held controller. In the hands' mode it stays without one until a controller is taken (`controllers_update.cpp`), and
  a device that is not connected stays what it was.
- **The fingers.** An artificial pair of hands, of the shape of Meta's own bind skeleton, was given to the driver in `q1handsd`'s place, and what the game received was compared bone by bone: every finger is right to 0.2 degree. The
  **wrist** is not: SteamVR's points 17 degrees nearer the thumb and 12.5 out of the hand's plane. Meta's older skeleton has no bone in the palm for the index, middle and ring fingers, so OVRPlugin gives those three from the wrist, and they turn by what it is off;
  the thumb and the little finger have one, and were right. The wrist is made from the knuckles now, for VrApi's games too (`encore/wrist.h`, patch 47).

The same artificial hands through a whole change, with the game's own words [R, one run]:

| | Before | Now |
| --- | --- | --- |
| controllers held | hands, once a finger moves (worn) | "SWITCH TO CONTROLLERS", and it stays |
| hands seen | "SWITCH TO HAND TRACKING" | the same |
| both hands lost for 25 s | "SWITCH TO CONTROLLERS" within 0.4 s | nothing: it waits for the hands |
| controllers taken again | | "SWITCH TO CONTROLLERS" |
| the wrist, off by | 17.1 and 12.5 degrees | 0.0 |

Not worn yet.

## 32-bit games

**They run since 2026-12-28.** Meta has asked for 64-bit since 2019-12-19, and lets apps submitted before go on with 32-bit updates ([VRC.Quest.Packaging.6](https://developers.meta.com/vr/resources/vrc-quest-packaging-6/)). The Quest's
store passed 100 titles around then, and had 170 in the spring of 2020, 113 of them games ([UploadVR](https://uploadvr.com/oculus-quest-store-stats-2020/)). So: **at most about a hundred, the oldest ones**, less those that moved to 64-bit in an update; no public
list says which. In one owner's library, some 15 of 75.

This CPU runs 32-bit code, but a Linux process is 32-bit or 64-bit from its start, and the engine, the graphics driver and SteamVR's library are 64-bit. Three ways were weighed (2026-12-25): Venture's translator, a 32-bit engine with everything
under it, or 32-bit code inside the 64-bit engine by our own kernel. The engine has the first and the third; the second would have been a second copy of everything in memory.

| First Contact, from Steam's library, SteamVR at 72 Hz [M] | shown a second, once it is loaded | |
| --- | ---: | --- |
| Venture's translator (Dynarmic for arm64), as it is | 22 on average, 9 to 25 | started from a shell |
| its code on the CPU itself | 45 to 47 | a quarter of the main thread in the kernel, a fifth in the engine |
| and its own copies of what it asks most | **69 to 70**, 3 min without a change | |

### On the CPU itself

`kernel/a32_run.c`: a thread of a 64-bit process gives the registers of a 32-bit program to one private `prctl` and goes on in AArch32, in the same memory. It is back from that call at the first of: a system call, an access without an
answer, an instruction that the CPU does not know, a signal. Nothing of a 32-bit system call is done by the kernel: the engine answers it. The 64-bit registers wait in the kernel meanwhile, so a signal's handler, the JVM's among them, always
runs on the 64-bit side. The vector registers are the same in both states, so the caller loads and keeps them. A call and its way back: 0.42 us [M].

- **The engine's side** is `cpu/native_a32.cpp`, a CPU like the translator's for the rest of Venture, which had all else already: the first 4 GB of the process kept for the game (`platform/posix/low_memory.cpp`), the 32-bit forms of Android's, OpenGL's
  and VrApi's calls, 64-bit Java under a 32-bit game. Vulkan has none there, and no 32-bit game was seen to need it: this kind asks for OpenGL as it finds no Vulkan.
- **The translator is still there**, for a headset whose kernel has not been updated yet (`fastboot boot` of an older image) and for comparisons (`VENTURE_CPU_ENGINE=dynarmic`).
- **Checked** without a headset too: `tools/vm/a32run.sh` tries every way out, thumb, the thread pointers and the vector registers of 12 threads on 4 CPUs, in QEMU with the headset's kernel. The same program runs on the headset.

### What a game asks most

Each call of the game into the engine is such a system call, where a 64-bit game's is a branch. First Contact made 60 million in 80 s [M, `VENTURE_HLE_CENSUS`]: 21 % copies of memory, 30 % locks taken and given back, 13 % `floorf`, 11 %
`pthread_getspecific`, 4 % `gettid`. `hle/libc/guest_a32.S` has these and a few like them as 32-bit code of the game's own, by the engine's own rules: a lock that is free, or held by the same thread, is taken there; one that somebody waits for goes on to the
engine. `tests/test_encore_a32.py` runs them against plain ones in `qemu-arm`. Journey of the Gods asked for 9 million capital letters (`toupper`) as it loaded: they are there too. So are `qsort` and `bsearch` (`guest_a32_sort.c`): each comparison is the game's, a way from the engine to it and
back, and Creed showed nothing for minutes as it made the tables of its sounds. Venture does the same for 64-bit games (`hle/libc/guest_strings.cpp`), and for 32-bit ones up to 8 bytes: its translator was slower beyond.

**Calls that were left out.** Venture has the VrApi calls of version 1.21 for 32-bit games, and a game that asks for a later one is ended there: `vrapi_WaitFrame` and the other frame calls, the hands, the colours, the newer swapchains
(`patches/51-newer-vrapi-calls.patch`; nothing that they point to is of another size in 32 bits). The same for `localeconv` and a few more of the C library (`hle/libc/more_a32.cpp`). Half + Half and X-Fitness were ended by these.

**X-Fitness stands still for 46 s if no controller is awake as it starts** [M]: it makes a sound into vibrations by the controllers' own rate, which is 0 then, and its loop goes around a billion times. That is the game's own code; nothing of ours is in it.

**Loading.** Journey of the Gods stood still for 26 s, then 17 s, as it loaded [M]. 40 % of that was the kernel making `/proc/self/maps` into text: for each block that a 32-bit game unpacked, the engine read the whole map to know whether an address was the
game's (`memory_accessible`). It asks its own map now (`patches/50-a32-on-the-cpu.patch`): **one wait of 4 s** is left of the 43.

**Tried** (2026-12-28, from Steam's library, the panels lit, nobody wearing the headset, so the first pages and what runs by itself): the table under "Which games were tried".

**Said before the download.** What Venture's code reads of Meta's answers has nothing about the processor [R], so `encore-cli` reads the list of files at the end of the APK (`encore/apk_end.h`: the last 64 KB, and the list itself when it is longer) by the range
requests that Venture's code has for Meta's file servers, for `details`, so when the game's page opens, and again for `install`. A game with code for another processor alone is refused there, with its words. An end that does not come, or cannot be read,
holds nothing up. Until 2026-12-28 32-bit games were refused this way too. The question takes 2 to 5 s for most, 33 s once.

### Three things that ended a Mono game (2026-12-28)

POKER VR (32-bit, Unity 2019.4 with Mono) never showed a picture. Behind the first cause there was a second, and behind that a third; none is that game's own.

**One library, one handle.** `dlopen()` of a library that is open gives the same handle again on Android, and Unity tells its plugins apart by it. A 32-bit game cannot have the engine's pointer, so it gets a number, and got a new one each time. Unity's Oculus plugin is opened from
Java and from C#: Unity took it for two, each registered its display, the first was set up and the second started. That one waited for ever (`OculusDisplayProvider::GfxThread_Start`) for what Java had told the first [M, both objects read in the game's memory: the first told, the second waiting].
A library has one number now until it is closed as often as it was opened (`encore/open_libraries.h`, patch 54). This is for every 32-bit game with that plugin, so from Unity 2019 on.

**A library that has nothing to give.** The engine has AAudio for 64-bit games only. A 32-bit one got `libaaudio.so` from `dlopen()` and nothing from `dlsym()`: FMOD's own library, which looks for the first alone, called address 0. The library is not there for these games now, as on an Android
before 8, and FMOD goes on to OpenSL ES (`encore/absent_library.h`, patch 56).

**A thread at rest.** Mono's collector, as il2cpp's, stops each thread that ever ran managed code by a signal and waits until all have answered. The engine runs such a handler when the thread is in the game's code or waits in one of the engine's own functions. A thread that called the game once and
went back to its own loop does neither, and never answered: `encore/still.h` ended the game after 27 s. Venture had this for the threads of the sound's callbacks alone. On Android the kernel runs the handler wherever the thread is. Nobody uses the guest side of such a thread meanwhile
(registers, stack, thread pointer), so another host thread borrows it for the handler, one for each thread that is stopped at once, and the owner waits before it enters the game again (`core/at_rest.h`, patch 57; `tests/test_encore_at_rest.py`). It is the same code for 64-bit games. In POKER VR it was
one thread, asked each time the memory was cleared [M, the engine's log]; it has no name of its own, so whose it is is not known.

With all three: its first picture after 24 s, then 37 to 45 a second, both controllers [M, unworn].

### Written after it was freed (2026-12-28)

Oculus First Contact ended once in five starts on a block of memory whose first 8 bytes were the numbers 4 and 2 (issue #295): something had written to it after it was freed. Who did is not known. **On Android nobody would have noticed**: its malloc (jemalloc there) keeps its lists beside the
blocks, so what a game writes into a free one is read by nobody. The engine's malloc is mimalloc, which has the address of the next free block in the first 8 bytes of each. Venture knew the other half of it: a game that *reads* a block it has just freed finds it as it was, since the last 16 of a thread are kept back.

**Now** a free block holds that address twice, the second time inverted (`files/cmake/mimalloc.patch`, `patches/60-written-blocks.patch`). When the two do not fit, the one that still names a block of the same list is taken, the game goes on, and the engine's log has "The game wrote into memory that it had freed".
A block has at least 16 bytes for it, as on Android. It is there for 64-bit and 32-bit games.

| `test/late_write_test.cpp` on the headset [M] | a write into a freed block | a malloc and a free of 16, 64, 400 bytes |
| --- | --- | --- |
| mimalloc as it was | the crash of First Contact | 32, 36, 59 ns |
| its own check (`MI_ENCODE_FREELIST`) | a crash when another thread had freed it; one byte written goes unseen now and then | 60, 68, 95 ns |
| this | goes on, 20 runs of 30 cases, and nothing is lost in 200,000 more | 37, 41, 64 ns |

The games are as fast as before, the two engines in turn on one boot (old, new, new, old) [M, unworn]: Oculus First Contact 64 to 66, 64 to 66, 66 to 68, 65 to 67 pictures a second a minute after its start, SUPERHOT VR (demo) 69 to 70, 69, 68 to 69, 68 to 69, Beat Saber the same pictures in the same seconds, Hand Physics Lab 54 to 56, 54 to 56, 55 to 57, 51 to 53 (64 to 68 in the afternoon, with the old one: not explained).
All 11 starts of First Contact on the new one ran, and none had such a write: the crash of the report has not come back with either engine.
2026-12-30: 22 more starts of it, each over another game that was closing, with 139 MB available at the least: all ran. They lasted 30 s each, and the crash
of the report came some 40 s after the start; only the logs of the last two are kept, without such a write. Who writes is still not known.

### What a file costs (2026-12-28)

Pistol Whip took 110 s from "Play" to its menu, most of it black. Its loading thread spent 63 % of its first seconds in one function of the engine, `resolve_path` [M, `perf`]: every `open()`, `stat()` and `access()` of a game asked for the real path of the file twice, which looks at each folder
from the root of the disk, and compared the path with nine folders of the headset before that. Unity asks for thousands of files as it loads, most of them "inside" its OBB file, where nothing can be. Now (`encore/inside.h`, patch 55, `tests/test_encore_inside.py`):

- the real path is only asked for when there is a link below the game's own folder, which is all that can lead out of it;
- the headset's folders are only compared when the path begins as one of them does;
- a path that goes on below an OBB file is answered at once.

| Pistol Whip, "Play" to its menu | [M], unworn, beside Steam |
| --- | --- |
| before | 110, 111 s |
| the first two points | 99 s |
| all three | 79, 74, 78, 79 s |

**Tried and left out**: more read ahead from the storage than the 16 KiB that `quest1-gameswap` sets for such a game. With the engine as it was, 512 KiB gave 103 and 88 s. With all three points it makes no difference: 79 and 79 s with 16 KiB, 74 with 128, 78 with 512, and the
game runs the same afterwards (70 to 71 a second).

## Ownership

What Venture does, read for this [R]: the game's own check (`ovr_Entitlement_GetIsViewerEntitled`) becomes a question to Meta about that
account, without a cache, and "not entitled" goes back to the game (`ovrplatform/provider.cpp`). A download asks first
(`meta/store.cpp`, `owned_plan`). An attestation that only a real Quest can give is refused. I found nothing that defeats a check.

But it does not see itself as the one that decides, and three things were not taken as they are:

1. **Its Play is "never a launch gate"**: a game that makes no check itself starts without being owned, for instance from an imported APK.
   `encore-cli play` asks Meta at each start, for every game of the store, and starts nothing without a yes. No answer, no start: **offline play of the
   store's games does not exist**. There is no import from another headset; an APK file goes by the rule below.
2. **A paid add-on of unknown state was "entitled"** (when Meta's full list of files is missing). Here it is not. Without that list the game itself is
   installed, its APK and expansion, and no other file is fetched, not when the game asks for one either. Meta fails to give the list of games with
   hundreds of add-ons, Beat Saber's songs for one (seen 2026-12-24; until then such a game was not installed at all): songs bought for it do not come yet.
3. **Mods could replace the bought APK.** Taken out.

A free trial counts its time as on a headset, and ends. `tests/test_encore.py` holds these points.

**Meta's services**: these are Meta's private web services, used with the user's own token by a program that is not
Meta's, and the engine tells games and Meta's store that the headset is a Quest 1. Meta's terms may forbid it, and Meta can
break it at any time. The owner decided on 2026-12-24 to publish the source all the same, for this project and this headset alone: `encore-cli` asks
nothing of Meta, and `encore-engine` starts nothing, on another kernel than ours, `monterey-proteus`, which starts on a Quest 1 alone
(`encore/kernel.h`; the owner's idea).

**An app that may not know who plays (2026-12-27).** The Z-Race demo closed itself 2 s after its first picture: it had asked who is signed in, and the engine answered with an error. Meta gives an app the player's number only if its maker asked for it (its "Data Use Checkup"); for the others `/me` says yes, with the number 0 and no name, and
developers [see the same on the headset](https://communityforums.atmeta.com/discussions/dev-tools/metaxr-users-getloggedinuser-always-returning-oculus-id--0-and-empty-name/1178080). Venture took 0 for a broken answer, for this question and for the app's own token. It is passed on now
(`patches/41-no-user-id.patch`). Thirteen of the 26 games started that day have it so, Hand Physics Lab, Open Brush, Elixir and VR Blast among them [M]. Whether the account owns the game is another question, asked at each start as before.

## An APK file

2026-12-24 (the owner's request: ALVR, WiVRn, ports of games made for the Quest 1, "not piracy"). `encore-cli add PATH [OBB...]`
takes an APK, a folder or a ZIP that holds one with its expansion files; the app lists those of the headset's home folder
(Downloads, what was copied from a PC: [pc-access.md](pc-access.md)) and of USB storage, newest first, and installs the one
pressed. The page names the folder to use (`~/Downloads`) and says that USB storage is looked into, on the empty list and above
a full one (2026-12-26: it did not say where the files must be). **No Meta account is needed**, to install, start or
remove, unless Meta's store sells the app. Code:
`src/questgames/files/src/encore/sideload.h` (the installation), `sideload_rules.h` (the decisions), `signature.h`.

- **Read from the APK itself**: package, label, icon, version, minSdk, ABI, `com.oculus.supportedDevices`, what makes it a VR app
  (`vr_only`, the head-tracking feature, a VR category, VrApi's or OpenXR's library).
- **Refused**, each with its words: no ARM code (another processor), minSdk over 29 or a list of devices without the Quest 1,
  not a VR app, no valid signature, a ZIP with a path that climbs out, several APKs.
- **Whose it is.** The package name is looked up in [OculusDB](https://oculusdb.rui2015.me) (a community's public database of Meta's
  store; only the package name is sent, with no account). **Meta itself has no lookup by package name that we know of** [R: Venture uses
  OculusDB for this too; G that Meta has none]. Sold there (any price that is not clearly nothing, a discounted one too): accepted only if
  the signed-in account owns it, by its library or by Meta's answer for that app; a trial is not owning. Free or unknown: accepted. No
  answer: an APK with Meta's platform library (`libovrplatformloader.so`) or a package of Meta's own is refused ("cannot be reached"), any
  other is accepted and looked up again at its next start. An app that is sold is asked about again at every start.
  Looked at on 2026-12-24: Beat Saber is there as paid, WiVRn as free, ALVR's and QuakeQuest's packages not at all [T]. The database is
  a third party's: if it is wrong or gone, so is this check. No list of names is kept here.
- **Installed** as `games/<package>/<version code>/`, with a plan of Venture's import kind, so the engine, the list, Steam's entry and the
  uninstall are those of every game. Expansion files (`main.N.<package>.obb`, `patch...`) are taken from the folder, the ZIP, or beside
  the APK (`<package>/`, `Android/obb/<package>/`), and go beside it. An update needs the same certificate, as on Android (APK Signature
  Scheme v3 or v2, else the JAR signature, verified); it keeps the expansion files it brings none for. A package installed from the
  library is not replaced by a file. A lower version is not refused.
- **Meta's platform calls** are answered by Meta, as for any game: the app declares its own number of an app. Nothing is answered in its place.
- Not done: data that a port wants in the Android storage (`/sdcard/<folder>`) beside its APK, as some ports of SideQuest do; a port that
  asks for it must be tried. Nothing of this was run on the headset yet: the installation is tested on the PC with made-up APKs [T].

## Video decoding (MediaCodec): what streaming clients need

Looked at on 2026-12-24 for ALVR and WiVRn [R], not written.

- The engine has `AMediaCodec` (`hle/libmediandk/media.cpp`), `AImageReader` (`hle/libmediandk/image_reader.cpp`) and Java's `MediaCodec`
  (`java/natives/media_bridge.cpp`), all on `media/media.cpp`, which decodes with the FFmpeg of Venture's release through D3D11, Vulkan
  video, NVDEC or VA-API, else in software. None of these hardware ways exists here, and that FFmpeg is built without V4L2
  (`--disable-everything`, no `v4l2_m2m` decoder). So **a game's video is decoded by the CPU today**: enough for a short film in a menu,
  not for a stream (1280x720 is about 100 fps flat out, [streaming.md](streaming.md)).
- The venus decoder is reached through `libquest1_v4l2.so` (`src/v4l2shim/quest1_vdec.c`), which makes FFmpeg 8's `h264_v4l2m2m` and
  `hevc_v4l2m2m` work, measured with the system's `ffmpeg`.
- Missing, in order:
  1. an FFmpeg with these two decoders: ours built for the engine, or the system's if its ABI is the same (libavcodec 62) (`src/questgames/build.sh`,
     `encore-setup.py`);
  2. a patch of `media/media.cpp` (`Decoder::open`, `hardware_decoder`) that takes them for `video/avc` and `video/hevc`, and `encore-run`
     preloading the shim: some tens of lines, a few days with the tries on the headset. That gives hardware decode with a copy per frame;
  3. **the frames without a copy**: the NV12 ION buffers imported by the game's GPU API as the `AHardwareBuffer` that `AImageReader` gives
     out (today: RGBA pictures made by `media/media.cpp` and `media/shaders/yuv_nv12.comp`), so `quest1_vdec.c` has to hand out its buffers'
     descriptors and `image_reader.cpp` to import them. The large part;
  4. low latency: no frame held back (the shim does it for vrlink, `quest1_vdec.c`, "DEC_DISPLAY_DELAY"; FFmpeg's way does not ask for it).
- Size: 1 to 2 weeks to a stream that is worth wearing [G], most of it 3 and the measuring. Whether the current ALVR and WiVRn clients
  still install on a Quest 1 (their minSdk, their list of devices) is to be tried with their APKs.

## The app

- **Without an account** the app opens on its library, with "Sign in to Meta" and "Install an APK".
- **Only games that have a version for the Quest 1 are shown** (2026-12-24). The library's answer does not say which, and what has none could only fail as it was
  opened. Each game's page is asked once, as a Quest 1, six at a time, behind a bar; the answers are kept for a month, or until the game has a new
  version (`not_for_this_headset`, `patches/11-for-this-headset.patch`). A game that Meta did not answer for stays.
- **Filters** (2026-12-26, #219): All, Installed, Not installed, as buttons above the games, which stay there while the games scroll. One long list was not
  practical to look through. A download that stopped half way counts as not installed. The choice is kept in `~/.local/share/encore/filter`.
- **Whatever a page waits for, something turns there** (2026-12-26, #219): before, nothing said that the library, a game's page or a game was on its way.
  A large spinner and its word where the answer will be (on a card over the games when the library is asked again), from the drawing that follows the press
  until the thing is there or has failed; a progress bar with a total takes over (`Model::loading`). It turns 20 times a second and only its own place is
  drawn again; with none on the page nothing wakes the program. A game's page opened while another question ran now asks its own when that one ends:
  its size never came.
- **Downloads** (2026-12-26, #219): a button on every page but the start's and the engine's, with the percentage of what is under way, opens what was
  downloaded or installed since the window opened: that one first, with its bar and "Cancel", then those that ended, installed, stopped or failed with the
  reason. A press on a game of the library opens its page. The list is not kept: it goes with the window, as a download does.
- **Several downloads** (2026-12-28, #287): "Install" on another game while one is under way puts it behind those asked for before, and it says "Waiting", in the library, on its page and in the list, each with its own
  "Cancel". The next one starts when the one before ends, also when that failed or was cancelled; the button of the downloads says how many are left. One at a time, as `encore-cli` does them. What waits goes with the window too.
- **The library is scrolled by pulling it**, or with the stick (`pull.h`). The stick arrives as a mouse wheel's notches: `q1apps` asks SteamVR for
  discrete scroll events and presses X's buttons 4 and 5 (`q1overlay.h`). Each notch was drawn at once, 90 pixels further, and the page stood until the
  next: it jumped (#219). The page now goes to where the notches point over time, as a damped spring (`Glide`), at most 60 drawings a second, at whole
  pixels, and no drawing once it is there.
- `encore` (sh) → `encore-app` (the window) → for each question a process of `encore-cli` or `encore-setup.py`, which answers
  one JSON object a line. `model.h` holds every decision and has no window: `test_model.cpp`. `gallery.cpp` draws the pages
  with made-up contents.
- **The account**: `encore-cli` alone has the token. It is in a file of mode 0600 (sealed, or in a keyring when there is one), never on a command line, never
  printed; the game gets answers through a pipe, not the token.
- **The engine follows the system by itself** (2026-12-29). An update brings another one, in `/usr/local/lib/encore`, and a game takes the one that is put together in the user's folder. Only Encore's window looked whether the two are the same. After the update of that night the headset
  still had the engine of before [M], and who starts the games from Steam's library would have kept it for good, with all that had been fixed since. `quest1-encore-engine.service` looks at each start of the headset (`encore-setup.py renew`): nothing to do, or put together anew in a second or two, with nothing downloaded; the
  games are made ready again 150 s later, once Steam is open. An engine that needs another release of Venture's still waits for Encore's window, which asks before it downloads.
- **Signing in** happens on Meta's page in a browser; that page ends on an `oculus://` address, which has to come back. Two ways, both listening:
  the desktop's handler of such links (`encore-sign-in.desktop`: Chromium, Firefox), and Steam's own browser, always there, which has nothing to open
  them with: its debug port, on this headset alone, tells where the page wants to go. Only the page's navigation is asked for, never what is typed or sent, and only for
  Meta's pages. Not tried yet [G].
- **Memory**: a game asks for 1500 MB in `/run/user/1000/encore-wants-mb`; `q1-memguard` then compresses the web interfaces while the dashboard has stayed shown since that game started, instead of under 300 MB. Shown again after the dashboard was hidden, the player asked for the menus, and that compression stops. Without a game the interfaces keep 300 MB and 200 MB (`src/memguard/q1_webtrim.h`; docs/performance.md, 2026-12-25 and 2026-12-27). The engine counts as an app: when memory runs out it goes first.
- **Steam's library follows by itself**, with nothing to press: Encore is in it from the first start of Steam (`quest1-encore.service`, once) and behind the
  dashboard's "+"; each installed game has its entry, with its name and pictures, and loses it when it is uninstalled. Added and removed with Steam's own
  functions (`SteamClient.Apps`, those that its own page and Decky's plugins call) through its debug port, as our tab in the quick menu; if a new Steam lacks
  them, by SteamOS's older way (a `.desktop` file and a `steam://` link), which cannot remove. An entry taken out by hand stays out. Tested against a made-up
  Steam [T], not on the headset: the names and arguments of Steam's functions are from memory [G].
- **What an uninstalled game takes with it** (2026-12-25), besides its files, cache and pictures: its empty folders and its last two logs (`encore/leftovers.h`), and the 72 Hz that `driver_quest1`
  wrote for it in SteamVR's settings ("72, whatever the panels run at"). When its entry leaves SteamVR's manifest, `encore-setup.py` has SteamVR forget it (`vrdash forget KEY`), or changes the file itself
  while SteamVR is down. Its saves stay, the time its trial was played, and what else was set for it in SteamVR [T]. On the headset, SteamVR running [M]: a game installed, run and
  uninstalled leaves none of these, and the other game's rate stays.

  That game was the second to run at all here, a small 64-bit one made with Unity (204 MB, 960 to 1180 MB of its memory swapped out), at Horizon OS's 1216x1344 an eye, in its first scene: 57 to 65 frames a second alone in three runs, 54 to 71 with the spectator in four, and in one run 43 and 40 with the
  room view, 43 and 34 with the dashboard, whose pages hardly changed in that run. Its picture was looked at once, in a snapshot; it was not played.
- A game started from Steam has no window of ours: `encore play ID`, with the same question to Meta. If it does not run, the window opens on its page with the
  reason.
- Words in the 29 languages: `src/q1lang/lang`, `encore.*`.

**The window checked on a PC** (2026-12-25, [T]): the real program in Xvfb with stand-ins for the engine's programs and 300 made-up games, ASan and UBSan.
Resident: 27 MB at the start, 31 MB once scrolled to the end, 46 MB at most after 960 game pages (each large picture is 1.4 MB, 24 are kept), and flat from
pass to pass; 6 descriptors, no child left; no wake-up in 10 s when nothing changes, nor while a game runs. While a game runs only the pictures of its page
are kept now. Fixed with it: a closed window that stayed until the pointer moved over it; "Loading" for ever under the error of a library that did not come; nothing said when `encore-cli status` failed; a game's size
never asked again after one failure; pictures that did not come never asked again before a restart; the stick or a pull on a game's page sending the library
back to its top; "Get" pressed twice starting two programs; a cut download of the engine thrown away, a full disk named "no network", or leaving a cut
picture to Steam; a game from Steam that died without a word closing without saying anything.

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

## Recentering

2026-12-24, worn, Beat Saber: the right Oculus button held recentred, but did not put the centre where the player was. Meta's contract: a recenter puts LOCAL and
the floor-level space where the head is, in x, z and yaw, keeps the floor's height, and never moves STAGE.

**The cause** [M, the worn session's log]: at Beat Saber's start the head was 1.70 m above SteamVR's LOCAL, which lies on the floor, so the engine gave the
game STAGE at a place of its own for LOCAL and the floor level (`xr/reference_spaces.cpp`: `STAGE at [-0.06,1.07,-0.95]`), measured once, the headset not even on yet.
SteamVR's recenter moves its zero to the head, and the game's spaces stayed 0.95 m, and a turn, from it.

**Now** (`patches/13-recenter.patch`, the arithmetic in `encore/recenter.h`, `tests/test_encore.py`): SteamVR's LOCAL change event is kept from the game until the
time it names, the head is measured in STAGE, and every LOCAL and floor-level space of the game is made again under it, the game's handle unchanged; then the game gets
the events. Under the head in STAGE is right whether SteamVR moved STAGE too or not. STAGE is left to SteamVR, which moves it at its own recenter ("Seated and
Standing"): the engine has nothing fixed to hold it by. The event says nothing of where the old space was (`poseValid` false): SteamVR has its new zero by then.
A VrApi game's floor-level tracking space was STAGE itself; it is LOCAL_FLOOR now, made again at a recenter with LOCAL, and `RECENTER_COUNT` rises.

The log proves it: `xr: Recenter: the head is at x= z= yaw= in STAGE`, then `xr-space: recentered floor-level space: head x=+0.00 ... z=+0.00 yaw=+0.0`;
the probe's lines (`after-recenter`, `periodic`) say x, z and yaw too. Not run on the headset yet.

## The saves of the games

2026-12-24. The PC app keeps the saves of the installed games before an installation erases Horizon OS, and Encore's games get them; the same the
other way. Tested against made-up headsets and folders [T]; **nothing of it has run on a headset**.

### Where a game's save is on Horizon OS, and who can read it

A Quest 1 with Meta's last system (v50, Android 10), as seen by `adb shell` without root (`recon/`: `id.txt`, `mount.txt`, `getprop.txt`, `listings.txt`, `services.txt`):

| Place | What is there | With adb, no root |
| --- | --- | --- |
| `/sdcard/Android/data/PKG/files` | Unity's `persistentDataPath`, most games' files | **yes, read and write**: `shell` is in `sdcard_rw`, and `/sdcard` is sdcardfs with `gid=1015,mask=6` [R]. sdcardfs gives what is written there to the game by the folder's name, not by who wrote it [G] |
| `/sdcard/PKG` | a few older apps | yes, the same |
| `/sdcard/UE4Game/PROJECT/...` and other folders named by the game | some Unreal games, ports | readable, but nothing says which game's they are: **not taken** |
| `/sdcard/Android/obb/PKG` | the game's expansion files | readable; no save, not taken |
| `/data/data/PKG` | `shared_prefs` (Unity's PlayerPrefs), `databases`, `files` | **no** |
| the same, `run-as PKG` | | only for an app built as debuggable: none of the store's. Not used |
| the same, `adb backup` | | Android's backup service, `bu` and its question's app are still in v50 [R], but Meta writes that `adb backup` [is not supported](https://developers.meta.com/horizon/documentation/unity/ps-cloud-backup/); each run would need a yes in the headset, and a game can refuse it (`allowBackup`). Not tried, not used |

**Nor from outside of Android.** The app's micro Linux sees the same partition before the wipe, but `userdata` is encrypted file by file
(`fileencryption=ice` in `fstab.monterey`, `ro.crypto.type=file`), `/sdcard` included (it is `/data/media/0`). The keys are bound to the headset's keymaster and are only there
once Android has started. A full backup ([app.md](app.md)) holds these files as they are, for that headset and that system alone; no save can be taken out of it.

So what is kept is **the part of the saves that adb can read**. A game that keeps its progress in PlayerPrefs, or a part of it, loses that part, and nothing outside of
the game tells which games these are. What Meta's cloud keeps stays on Meta's side. The app says "Keep the game saves that can be read", and wherever it names a file made on Horizon OS:
"Some games also keep progress where Horizon OS lets no PC read it. That part is not in a file made there."

### What is taken

- **Games**: the installed packages that did not come with the system (`pm list packages -3`), without Meta's own (`com.oculus.`, `com.meta.`, `com.facebook.`) and Android's.
- **Files**: what the game wrote for itself. Left out: caches (`cache`, `UnityCache`), what Unity takes out of the APK (`il2cpp`), mods and libraries, files of a game's own kinds
  (`apk`, `obb`, `pak`, `assets`, `bundle`...), and any file over 64 MB, which is something downloaded. Nothing that runs, whatever its name: neither ELF, nor DEX, nor scripts.
- **A game with more than 5000 files or 1 GB left after that** is left out whole: it keeps something else there. The app says how many games and how much before it
  starts, and writes what was left out to its log.
- The rules are written twice, `app/src/engine/saves.rs` and `device/quest1-saves.py`, and checked on one list, `tests/saves_cases.json`.

### The file

`Oculus Quest SERIAL 2026-12-24 game saves.q1saves`, in the folder of the backups: a line of JSON (when, which headset, which system, how many files of which game, the hash of the rest), then
a tar compressed with zstd. It is read again whole once made, and before each use. It is not bound to a headset and can be used as often as one likes. Its members are
`PKG/data/...`, `PKG/shared/...` and, from Encore only, `PKG/private/...`; a file with anything else in it (a link, `..`, a program, Meta's packages) is refused whole.

From Horizon OS each file is compared with the SHA-256 the headset gives of it. The game is closed first (`am force-stop`).

### In Encore

| Android | The engine's folder (`runtime/hle/libc/vfs.cpp`), under `~/.local/share/encore/data/data/users/ACCOUNT/PKG` |
| --- | --- |
| `/sdcard/Android/data/PKG` | `external-data` |
| `/sdcard/PKG` | `external/PKG` |
| `/data/data/PKG` | the folder itself: `files`, `shared_prefs`, `databases`, `no_backup` |

After an installation nobody is signed in yet, so the account is not known. `quest1-saves put` (over the cable, as Steam's user) leaves the saves in `~/.local/share/encore/saves/PKG`, and `encore-cli play` moves them to their
place at the game's next start, once Meta said that the account owns the game and while it does not run (`encore/saves.h`). What the game had there is moved to
`~/.local/share/encore/saves-kept/PKG-DATE` first; the two last ones of each game stay.

`quest1-saves get` gives the same places back, the private one too: from Encore a save is whole. Of a game that two accounts played, the one played last; saves that no game
has taken yet count as its own.

### Back on Horizon OS

The page of the way back offers to keep Encore's saves first, while SteamOS still runs. Once the games are installed again and USB debugging is allowed, "Game saves", "Restore" on the headset's page puts them there:

- only to the games that are installed; the others are counted, and the same file can be used again later;
- what these games have by then goes to a file of its own first (folder `Replaced saves`), and a file that could not be copied is left alone;
- each file is pushed, then compared by its hash. Files of the old state that the new one does not have are removed, so that two states are not mixed;
- **the private part cannot be written** without root. Those games are counted as "only in part": a game that keeps everything in PlayerPrefs starts anew there.

## The menu button

2026-12-24. Meta's contract: the left Menu button is the game's, the right Oculus button alone the system's. Our driver gave SteamVR both as `/input/system`. A game's
`menu/click` SteamVR binds to `/user/hand/left/input/menu`, which the Touch profile did not have [M: `Invalid input type button::click for path
(/user/hand/left/input/menu)` in `vrserver.txt`]. The left controller has that input now, and while a Quest game runs its presses (a tracked left hand's
pinch too) go there instead of `/input/system` (`src/steamvr-quest1/quest_game.h`, `test_quest_game.cpp`). Otherwise the left button opens SteamVR's dashboard as before.
A game runs while the process whose PID `encore-run` leaves in `$XDG_RUNTIME_DIR/encore-game` is `encore-cli`: a crash or a killed launcher leaves nothing
stuck. The driver looks three times a second. A press goes where it began. Not run on the headset yet.

## The thumbstick's click (2026-12-26)

Phantom: Covert Ops (VrApi) asks for a click of the thumbstick to reset the view, and nothing happened (#217). VrApi has two bits for it: `ovrButton_Joystick`, and
the hand's own `ovrButton_LThumb` or `ovrButton_RThumb`. The engine set the first alone. The Quest sets both: of the open source games that ran there
through VrApi, RTCWQuest reads the first and ioq3quest the second. **Now** both are set, in the state and in the capabilities (`patches/37-stick-click.patch`,
`encore/vrapi_buttons.h`). Tried on the headset with nobody wearing it and simulated clicks [R]: Phantom's "reset camera" page goes on with a click
with or without this change, so what stopped it when it was worn is something else.

**Found on 2026-12-28: the controller was gone at the very moment of the click.** Our driver moves the hand that SteamVR draws around a controller with the fingers on it, and only when a finger moves. For
a moment after each such move SteamVR's OpenXR says that this hand is tracked, and as a free one (the driver has one device for a hand, whatever it holds, so its skeleton is declared fully tracked). A VrApi game
has one device for each hand, and the engine put the "tracked hand" in the controller's place: a thumb laid on the stick took away the controller whose stick it clicks. **Now** a hand whose device has a render model holds a
controller, and no hand is given for it (`patches/48-held-is-no-hand.patch`, `encore/free_hands.h`).
For every other game the driver has a device of its own for the free hand since 2026-12-30 (#288, [hand-tracking.md](hand-tracking.md), "2026-12-30").

Why no bench had shown it: a simulated press did not move the drawn hand. It does now (`controllers_update.cpp`). Phantom's page, a thumb laid on both sticks and three clicks, one run each: [R]

| | The page after the three clicks |
| --- | --- |
| simulated press as it was, engine as it was | goes on |
| simulated press that moves the hand, engine as it was | still there, as worn |
| the same press, engine with the patch | goes on |

## WMR controllers

A game is told it has Touch controllers; on SteamVR's side the engine binds what each controller has (`common/controls.h` of Venture's, `kProfiles`). The G2 has the
Touch's buttons, its own profile (`hp/mixed_reality_controller`). The reference and Samsung controllers (`microsoft/motion_controller`): trigger, grip (a click, so 0 or 1),
stick and its click, the menu button (SteamVR reads it as `application_menu`, which our driver has), and A/X and B/Y by the trackpad's lower and upper half, as
Steam Link VR gets them ([wmr-controllers.md](wmr-controllers.md)). Not quite the same: the halves here are SteamVR's `dpad_down` and `dpad_up` (a click outside the
pad's middle and nearer the top or bottom than a side; no touch), Steam Link's are every point of the half, touched or clicked. A session without one says `Unable to find input profile for
holographic_controller` [M]; with one connected, whether SteamVR takes the game's bindings or remaps the Touch's (its file puts X and Y on the same halves
[R]) is to be seen. Not tried with a game.

## A game in SteamVR

2026-12-24, from the logs of the first worn session. Built and tested on the PC [T], **not yet measured on the headset**.

**Its name and pictures.** A game showed as "Venture" with Encore's picture. The name: the engine's first XrInstance is made for the
own OpenGL ES driver, long before the APK's Java can name the game, with the default name (`patches/16-name.patch` sets the name
from the account's library first). The picture: Steam's `SteamAppId` of the entry the start came from, Encore's from its window,
went into the engine, and SteamVR took `steam.app.<that>` for its key. Now `encore-cli` gives the game the number of its own entry
(`steam.json`), and `encore-setup.py` keeps a manifest of the installed games (`~/.local/share/encore/encore.vrmanifest`: key,
name, picture, `encore play ID`; an uninstalled game leaves it; read by SteamVR only since "Up next", below). Before the engine connects, `vrdash identify` tells SteamVR which of
them its process is (`encore/helper.h`). SteamVR had also waited 2.1 s for someone to say so ("Timed out waiting for a good app
key", `xrclient_encore-engine.txt`). The other places that said "Venture" to a user say "Encore": SteamVR's action sets, the sound
stream, the messages a game may show. Licence notices are as they were.

**The dashboard closes at the game's first frame** (`patches/17-dashboard.patch`, `vrdash close`): left open, the game ran at 7 to
12 fps. Once a start: the player may open it over the game. `vrdash hide` does not close it since SteamVR 2.19, so the system button
is pressed through our driver (`/tmp/quest1-ctrl-press`), only when the dashboard is open.

### Hand Physics Lab's 45 pictures a second (2026-12-27)

Started from Steam, in its first scene, nobody wearing the headset [M]. The GPU is 64 to 67 % busy. The game's main thread runs 67 to 69 % of the time on CPU 7, which it has alone at 2304 MHz throughout: 15 ms for each picture, where 72 a second leave 13.9. By `perf`, 73 % of that is the game's own
code, 10 % the engine, 11 % the kernel (6 % to wake the three threads that compute its physics, as the game asks), 5 % SteamVR's client and libc. With nothing of ours in it, it would be just under 13.9.

**Tried and left out: other CPUs for the physics threads.** They run 11 % of the time each and stand ready without a CPU for 24 %, which looked like the cause. By turns in one start, on CPUs 4 to 7, 4 and 5, 4, 5 and 7, 4 to 6, 0 to 5: 43 to 46 pictures a second in all, and the same 24 %.

**With the panels at 60 Hz** it makes 51 to 55 (two turns, after the first seconds), against 44 to 45 at 72 before and between them: fewer to make, and more made. It is the one of these games for which 60 Hz is the better choice in SteamVR's settings.

### A game started right after another (2026-12-27)

**Beat Saber, closed and started again within some seconds, ran at 40 to 48 pictures a second instead of 71** [M]: SteamVR's dashboard was open over it, with Steam's bar alone, and stayed so for the whole game.
vrcompositor took 4.4 ms of the GPU for each 13.9 instead of 1.1, Monado 3.0 instead of 2.1. It was found because the same games at the same rates had other figures from one bench to the next: those of a second game were wrong.

What happens [M, SteamVR's log and a probe that asks for the dashboard's state every 20 ms]:

1. The first game ends its session 0.6 s before its process ends. SteamVR takes it for one that ran for 0.6 s, and waits 10 s before it opens the dashboard.
2. The second game is announced meanwhile, which closes the dashboard. Then those 10 s are over: it opens over the game that is loading. To announce the game once more does not close it.
3. `vrdash close` pressed the button at the game's first picture, and nobody heard it: no controller was awake, SteamVR had learnt of the simulated one in that very moment, and the press of 0.2 s was over
   before the controller's bindings were there. So this is the player whose hands are followed, or who holds a gamepad.

**Now** the controller comes first, then 1.5 s, then one press, and a second one only after 9 s (`src/steamvr-quest1/dash_close.h`). A press was answered after 2 to 7 s there, as the game loads; pressed again after 1.5 s, a first
try of this, the button opened what it had just closed. With one press the dashboard closed 4.4 s after it and stayed closed. Phantom: Covert Ops started
4 s after Beat Saber's end: 70 to 72 pictures a second at 72, 90 and 104 Hz, with the spectator and without, where it had 49 to 67; vrcompositor and Monado take 1.6 and 2.5 ms, as in a first game, where they took 2.5 and 3.4.

**A frame limit (#65).** Steam's quick menu has gamescope's (`fps_limit`), and nothing for VR in its pages. SteamVR's own is "framesToThrottle", in its dashboard's page and, for each application, in vrcompositor (read under the application's key, with
`additionalFramesToPredict`) [R]. Tried on 2026-12-25 with Beat Saber in a song at 72 Hz, `framesToThrottle` 1 under the game's key: 36.0 fps, every frame shown twice
(28.2 ms each), 71.8 again without it.

### 72, whatever the panels run at

2026-12-25, the owner's idea. These games were made for 72 Hz on this very CPU, and Beat Saber needs 13.7 ms a frame ("A frame's time"): at 90 and 104 Hz it had 57 to 58 frames
a second, fewer than at 72, since each frame that misses one of the panels' vsyncs waits for the next. So while a Quest game runs, SteamVR is at 72 and the panels, with Monado, stay at
the rate chosen (`src/vklayer-steamvr/quest1_rate_lock.h` has the parts):

- `encore-run` leaves the game's application key in `$XDG_RUNTIME_DIR/encore-game-key`, and `driver_quest1` writes `preferredRefreshRate` 72 under it, SteamVR's own setting for
  one application. vrcompositor then presents for 72 and tells the game 13.9 ms a frame. A rate that somebody chose for that game is left alone.
- The driver says which rate the panels are to keep, and the layer asks Monado for that one instead of vrcompositor's.
- vrcompositor's vblanks come from a clock of 72 Hz that is a share of the panels' measured period (9 of 13 at 104 Hz), so the two do not drift, and `GetTimeSinceLastVsync` answers from
  the same clock.

At 60 Hz the game has 60. The head's turns are smooth at the panels' rate, by Monado; what moves in the game is not quite even, since 72 does not go into 80, 90 or 104.

On the headset, the same day [M]: Beat Saber in a song, 12 to 13 s a scene, one run each, with the wait of "The wait at a frame's start":

| Panels | alone | with the spectator | dashboard open and scrolled, with the spectator | Monado |
| --- | ---: | ---: | ---: | --- |
| 90 Hz | 71.8 | 71.2 | 58.2 | 86 to 90 warps a second |
| 104 Hz | 71.7 | 71.4 | 63.7 | 99 to 104; 81 to 95 with the dashboard |

The same for three games on 2026-12-27, started from Steam, in the first scene that each shows by itself, 16 s each, in one start of the game (issue #206) [M]. The spectator is Monado's picture through the encoder, as Remote Play has it:

| Panels | Beat Saber, alone; with the spectator | Smash Drums | Phantom: Covert Ops |
| --- | --- | --- | --- |
| 72 Hz | 70.6 to 71.0; 71.0 to 71.6 | 71.6 to 71.8; 71.4 to 71.8 | 71.2 to 71.8; 71.0 to 71.2 |
| 80 Hz | 71.8; 71.6 to 71.8 | 71.0 to 71.8; 71.4 to 71.8 | not measured again |
| 90 Hz | 71.4 to 71.8; 70.6 to 71.8 | 71.8; 71.6 to 71.8 | 70.6 to 71.8; 69.8 to 71.4 |
| 104 Hz | 71.0 to 71.6; 71.4 to 71.8 | 71.2 to 71.8; 71.0 to 71.8 | 70.0 to 71.4; 70.2 to 70.6 |

Phantom was the second game of its session. In the first run of this table it had 49 to 67 there, and none of that was the rate's or the spectator's: SteamVR's menu was open over it ("A game started right after another", below). It
is the heaviest of the three: the GPU is 81 to 85 % busy with it, the game itself 7.2 ms of each 13.9, Monado 2.5, vrcompositor 1.6, the spectator 0.2 to 0.3.

vrcompositor had 71.3 to 71.8 frames a second in all of them, in the runs of 2026-12-25. For some seconds around the dashboard's opening Monado warped 72 times a second only, not explained. Pages did not change in the dashboard scenes, unlike in "The wait at a frame's start".

**The game's end.** SteamVR takes some 15 s to go back to its own rate. The driver's word for the panels ended with the game, so they went from 90 to 72 Hz and back; at 104 Hz that would be a power cycle each way. It speaks for them 40 s longer now (`q1_lock_holds`), and at 104 Hz they stay. The same after `encore-cli` and
`encore-run` were killed hard: the engine ends by itself, vrcompositor is back at the panels' rate within 20 s. A driver that is gone is heard for 2 s only.

**Does it tremble more?** How far from the time a frame's pose was made for the frame is shown, from the driver's own reports (it makes one when its prediction moved by 3 ms or more), in the menu: at 104 Hz with the lock 0.1 ms on average, spread 12.2; at 72 Hz without it 0.1 and 11.5. No worse. But in both the driver's
prediction goes up and down between 26 and 83 ms and does not settle, in a game that keeps its rate. The turns of the head are made right by Monado; what the head's movement shifts is not [G]. What does it, and what was done: [direct-scanout.md](direct-scanout.md), "the pose prediction glides".

### A frame shown at the moment it was made for (2026-12-29)

Worn: "the view often trembles, above all while it loads" (Space Slurpies, Phantom: Covert Ops; Beat Saber's menu a little), issue #224. With 72 frames a second in panels at 90 Hz, `driver_quest1` predicts each frame's pose for a vsync of the panels. Which vsync a frame then came in time for was
up to the load, so one frame in ten was shown 11 ms before the moment it was made for, and as many 11 ms after. Monado's warp turns such a frame right, but it knows no distances: what is near, the hands and the controllers jumped by what the head and the hands do in 11 ms, there and back.

A late frame can only be shown at once. An early one can wait: Monado turns the one before it once more, and shows it at its own vsync (`quest1_frame_hold.h`). The driver is told of each frame's way as if it were 3 ms longer, up to 8 while a load makes the way uneven, so the frames come early rather than late.
Only frames whose time lies on the vsyncs: at 72 Hz in 72, and in a stream, nothing changes.

Space Slurpies from its start, panels at 90 Hz with a recorded motion of the head, frames half a period and more off their moment, one run each [M]:

| Seconds after "Play" | before, early + late | now |
| --- | ---: | ---: |
| 10 to 20 | 148 | 43 |
| 20 to 30 | 209 | 41 |
| 30 to 40 | 67 | 0 |
| 40 to 50 | 175 | 0 |
| 50 to 70 | 35 | 0 |

Loaded, one frame in four waits, and the driver predicts 40 ms ahead. In a model of both sides (`test_frame_hold.c`) it costs 3 ms from the pose to the panels without load, 8 with a burst of it every second. Tried on the way there: with the driver told when a frame is shown instead of when it came,
none was off either, but 684 of 720 frames queued behind another, a period later than they needed to be. A game's frames that take longer than theirs are still shown twice, which nothing here changes.

### The head a picture is drawn for (2026-12-30)

`driver_quest1` gives SteamVR the head's pose for the frame that vrcompositor makes next, and no velocity: vrcompositor has to draw with the very pose that Monado is told. A game's picture is seen later than that frame, and the game says for when it wants the head
(`xrLocateViews`), but SteamVR had only that one pose to give. So games drew for where the head had been. Monado's warp makes up for the turn, not for the movement, and a picture turned by several frames ends before the view does, on the side one turns to: a black edge there.

The driver now writes the head's velocity beside each pose (`quest1_head_ahead.h`, `/dev/shm/quest1-head-ahead`), and an OpenXR layer in the game's process (`src/xr-ahead`) takes the head on from SteamVR's pose to the time that the game asked for. Only `encore-run` turns it on
(`QUEST1_HEAD_AHEAD`; `QUEST1_HEAD_AHEAD_OFF=1` leaves it out). The controllers need nothing: they have their velocity in SteamVR.

Beat Saber's menu, 72 pictures a second, a head turned by 10 degrees to each side every 2 s, 15 s each; without, with and without again, on the same start of the headset [M]:

| | without | with |
| --- | ---: | ---: |
| The head a game gets, against the one at the time it asked for | 23 and 27 ms late | right (0.1 ms) |
| The head of the picture shown, against the one it is shown with | 38 and 42 ms late | 21 ms late |

In runs before these, with more late pictures, the second line was 43 and 49 ms without and 33 to 42 ms with it.

**What is left** is not the pose: a game's picture is seen later than SteamVR told the game. **Aiming further than the game asks was tried in a model and left out** (made-up turns of up to 400 degrees a second, the head moving about the neck): aimed 50 ms short, a picture's place is off by 6.2 mm (rms),
33 ms short by 5.0, 16 ms short by 4.5, and not short at all by 4.7, as the guess itself goes wrong that far ahead, while the picture shakes more with each step (0.45, 0.51, 0.60, 0.69 mm).
A shorter way from the game to the panels would help more than a longer guess.

The loader takes `enable_environment` and `disable_environment` of an OpenXR manifest as strings only, not as Vulkan's objects, and leaves a layer without the second one out with no word in the game's log (`tests/test_xr_ahead.py`). Not judged yet by someone who wears the headset.

### "Up next" (2026-12-25)

As a game of Steam's starts, SteamVR shows its picture and "Up next" until its first frame. A game of Encore's had none (worn session of that day). How SteamVR
2.19.3 decides on it:

- Its dashboard's page (`systemui.js`) draws it while `GetSceneApplicationState()` is Starting, with `/app/image?app_key=` of the application that starts, closes the dashboard at that moment, and fades the picture out in 0.55 s once
  the state is Running. With the dashboard fully open it draws nothing. A game that runs without giving frames for 2 s shows "Waiting" there, one that ends "Quitting" [R].
- The state is Starting when a scene application connects, which for a game here is 1.5 s before its first frame, or from the moment a launcher announces it with the public
  `IVRApplications::PerformApplicationPrelaunchCheck(key)`. That call also asks the application that is there to end (`OldApplicationQuitting` until it has), and holds for 60 s ("Setting to LaunchingApp_ExternalLaunch because of prelaunch check") [R].
- The picture and the name come from a manifest. **Ours had never been read**: "App steam.app.N must specify binary_path for launch_type binary. Skipping", at each start [M, `vrserver.txt`]. SteamVR for arm64 wants `binary_path_linux_arm`, as in its own
  `runtime.vrmanifest`; we had `binary_path_linux` alone.

So Encore announced nothing, had no picture to show, and had the dashboard open over the 1.5 s that were left. Now `encore-setup.py` writes both paths (an older manifest is renewed before the next start), and `encore-cli play` has `vrdash launch KEY MANIFEST` make that call as soon as it holds
the game's lock, before it asks Meta. SteamVR drops the announcement as soon as the application's process connects ("ClearAppTransition: Reason: ProcessConnected" [M]), 8 s before this game's first frame, and "Up next" went 5 s later; `vrdash hold` makes it again until there is a picture, for 30 s and five times at the most.
`encore-run` calls `vrdash end KEY` as each start ends, whatever became of it: the announcement is taken back (`CancelApplicationLaunch`), and the dashboard opens if no other application is there. A start that did not come to a picture opens Encore's window with the
reason, and the dashboard on it, since SteamVR closed it.

`vrdash` itself took 2.1 s for each of these questions when Steam had started the game ("Timed out waiting for a good app key" [M]): SteamVR's client takes a program with Steam's variables for one of Steam's. It drops them first now.

On the headset, unworn with the panels lit, 72 Hz [M]: started from Steam, the picture and "Up next" were in each of eight snapshots from 2.4 to 12.2 s, one every 1.4 s, and gone in the next one, at 13.6 s; the first frame was there by 12.9. A start that Meta's servers did not answer, and an engine killed 6 s after its start (`SIGABRT`), each opened Encore's window
in front, "Up next" gone, with the right reason (no network; the game stopped by itself). From Steam's launch of the game, the first frame took 17.0 and 17.2 s before (26 s once, after a restart) and 13.1 to 14.1 s now, three starts each.

Not seen: "Up next" after a start from Encore's window (the same call), a second game (one was installed). When the dashboard was opened again within seconds of the start before, SteamVR's page did not close it at the announcement, and draws no "Up next" under an open dashboard.

### The sound that crackled (2026-12-29)

Worn, Gorilla Tag: "the game's sound crackles". On the bench, from the output's own monitor (`pw-record`, the speakers muted, the recording deleted) [M]: holes of 10 to 40 ms, nine a minute, and some 13 breaks a second at which up to 160 frames of the game's sound
were heard a second time, exactly those of 1024 frames before. Two faults:

- **The thread that hands the sound over was an ordinary one.** SDL makes it (`SDLAudioP31`), and since the game's main and render threads are realtime ("A frame's time") they went before it. By turns in one run: PipeWire counted
  57 missed periods in 9 s as it was, none in the next 9 s as an audio thread (`SCHED_FIFO` 2, like the game's own mixer); 4 and 0, then 0 and 0, once the game had loaded. It is one now, and so is the one that takes the microphone.
- **The game's buffers came back in jerks.** Horizon OS takes a few milliseconds of sound at a time. Here PipeWire takes 20 ms at once (one period for the output and the echo canceller, [audio.md](audio.md)), so FMOD's buffers of 1024 frames (21.3 ms) were given back every
  20 ms, 1.3 ms earlier each time, then once after 40. FMOD fills one in the time that it lasts: at the end of each such run the engine read a buffer whose last part was still the old one. `encore/even_pace.h` tells the game evenly what was taken, over the 20 ms until the next
  turn, and keeps 5 ms more ready. In the model (`even_pace_test.cpp`) a buffer comes back every 21 to 22 ms.

| Gorilla Tag's first place, 33 to 55 s [M] | before | after |
| --- | --- | --- |
| frames heard twice | 7.8 %, 5.7 % | 0.06 % (as in any sound) |
| holes | 5 in 33 s, 4 in 55 s | none in 34 s |

It is FMOD's way through OpenSL ES, which many Unity games have, not Gorilla Tag's own. A game that uses AAudio has only the first part. Not checked worn yet, nor the microphone.

## The end of a game

2026-12-25, worn: the game was closed from Steam, took 6 s, and then Encore's window came and said that SteamVR does not answer. What the logs say [M]:

| | |
| --- | --- |
| 13:39:05.0 | "Exit game" is pressed in Steam |
| 05.31 | SteamVR sends the game its quit: the session goes to STOPPING |
| 05.36 to 10.0 | OVRPlugin sees STOPPING 92 times and does nothing: it leaves its session once Android has paused it |
| 10.32 | "Kill process encore-engine because it didn't quit in time" |
| 11.19 | the process and its memory are gone |
| 11.31 | exit code 137: "the runtime stopped unexpectedly". The word for it was looked for in the whole log, where the game had written "OpenXR runtime name: Oculus": **SteamVR does not answer**, as after every failure of this game |

and to Steam the game still ran, as Encore's window is the same program. The first game of that session, left by itself, showed the other half: 2.2 s from the end of its session to the end of its process, and then SteamVR's dashboard only 10 s later ("Delaying NoMoreSceneAppTransition because ... ran for only 2.157840 seconds": SteamVR counts from the end of the session).

Now (patch 31, `encore/quit.h`, `encore/ending.h`):

- **SteamVR's STOPPING is the quit**, as Horizon OS's menu is: the game is paused, stopped, and ended when neither a file nor a thread of it was busy for 0.25 s (Venture: 1 s, twice). It used to wait for EXITING, which follows the game's own `xrEndSession`.
- **After 1.8 s it is ended as it stands**, unless it is writing a file; after 4 s in any case. `encore-cli` kills an engine that is still there 6 s after it was asked.
- **A game that asks for no events** (it loads, the headset lies on the table) is asked for: the engine looks itself when the game has not for 0.3 s, and keeps what it finds for the game.
- **What is said of it**: nothing when somebody closed it, SIGKILL included, unless `q1-memguard` did (it leaves `/run/q1-memguard-ended`): then that memory ran out. Of the log only the engine's own errors are read, and never that SteamVR does not answer while `vrserver` runs.
- **A second start right after** waits up to 5 s for the first to be gone, then for SteamVR to let it go.

The same game, unworn with the panels lit, 72 Hz, seconds from the request [M]. "Dashboard": it is open and SteamVR has no scene application any more.

| Closed | runs | process gone, before | now | dashboard, before | now |
| --- | ---: | ---: | ---: | ---: | ---: |
| by SteamVR's quit, the dashboard open over the game | 3 and 3 | 4.9 to 5.7 | 2.3 to 2.4 | 4.2 to 5.6 | 2.3 |
| from Encore (`SIGTERM` to `encore-run`, what its button does) | 3 and 3 | 3.0 to 3.4 | 1.3 to 2.5 | 13.1, 13.3 (two runs) | 1.0 to 2.2 |
| from Steam | 4 and 5 | 2.2 to 2.3 | 2.1 to 2.4 | 12.5, 12.5 (two runs) | 1.7 (one run) |

**A game closed from Steam is gone no sooner than before**; only the dashboard is back sooner. (Its five runs were made with the build before the last one.) What Encore said in the worn session was not made to happen on the bench: the wrong word is covered by a unit test alone (`tests/test_encore_ending.py`). Not
measured: a second start right after a closing, the headset taken off at that moment, and what `q1-memguard` leaves for Encore.

## The start of a game

Beat Saber, 17.4 s from the engine's start to its first frame (14.3 s on the run before). Above 100 ms, in seconds from the engine's
start [M, the engine's log]:

| From | Took | What | Since |
| ---: | ---: | --- | --- |
| 0.05 | 0.95 | CRC of the APK's 14 libraries, by miniz's table | by the CPU's CRC instruction (`encore/crc32.h`): under 0.1 s [G] |
| 1.10 | 2.27 | xrCreateInstance, 2.1 of them the wait for an application key | identified before it: the 2.1 s gone [G] |
| 3.45 | 1.10 | every check of the own OpenGL ES driver | kept for an engine and a driver, then one picture, about 20 ms; the log says which and why |
| 4.64 | 1.50 | nothing logged: the launcher's answer, behind the playtime word to Meta on the same pipe [R] | the word goes after the answer |
| 6.15 | 1.10 | HotSpot | the next line runs meanwhile |
| 7.35 | 0.92 | the APK's Java found converted, by a JVM of its own | during HotSpot's start and OpenXR's: up to 0.9 s [G] |
| 8.28 | 3.50 | the game's Java and activity, to `libmain.so` | the game's own |
| 11.75 | 3.45 | Unity | the game's own |
| 15.2 | 2.2 | session, first frame | |

Before the engine, `encore-cli` asked Meta twice in turn (the game's credentials, whether it is owned): both at once now, and
nothing starts without the yes, as before.

### What a game's Java costs at its start (2026-12-28)

A game's own work begins once its `libmain.so` is loaded. From the engine's start to that it took 8 to 10 s for Beat Saber [M, the engine's log], for a large part in work that had the same result each time:

- **The APK's Java, found converted.** The converter is a Java program of its own, so a second JVM was started for each game. It read the APK, the jar that it had made and the engine's own for their hashes, and said that nothing was to be done. What it said is kept now with the size, times and place of each file
  concerned, and it is only asked again when one of them is another (`encore/known_answer.h`, patch 58).
- **The certificates that a game's own code trusts.** Venture's Java half read Java's 118 certificates three times and wrote 237 files, by code that has just started and is not compiled yet: 2 to 3.5 s. `encore-setup.py` gives that method another name and puts a native one in its place; the engine's
  part of it (`encore/trust_roots.h`, patch 59) has the other do the work when Java's certificates or the engine have changed, or a file is gone.
- **Java's own classes.** The JRE in Venture's release has no archive of classes (CDS), so the 2300 classes of a start were read, unpacked and verified each time. `encore-setup.py ready` makes one, 19 MB in 4 s, once the engine is put together, where Java looks for it by itself. Java takes it for the very
  files that it was made from only, and starts as before without it. `java-classes.txt` says what is in it.

Unworn, from Steam's library, each number one start [M]:

| | From the engine's start to `libmain.so`, Beat Saber | "Play" to the first picture, Beat Saber | The same, Phantom |
| --- | --- | --- | --- |
| before | 7.8 to 10.2 s (7 starts) | 22.2 to 26.7 s (8) | 35.3 to 45.4 s (4) |
| the first two points | 5.8, 6.9 s | 18.9, 21.5 s | 35.0 s |
| all three | 4.6, 6.0 s | 18.5, 20.7 s | 33.0, 33.0 s |

The archive alone gave nothing: Java was there sooner and waited for the converter. After an update of the engine it takes 2 minutes, in the background, until the installed games are ready for it (15 of them here); a game that is started before that converts its Java as it starts, as it did.

**Left**: before the engine starts, `encore-cli` asks Meta for the game's credentials and whether it is owned, 1.5 to 2.5 s. Nothing starts without that yes.

**Tried and not kept (2026-12-28)**: the engine started at once and held back at its first question to `encore-cli` until Meta's yes, before it loads anything of the game. It was there 1.3 s sooner on average and the game was not: from `encore-cli` to Beat Saber's
first frame 10.6, 11.0, 13.7 and 14.3 s without it, 13.2, 13.6, 13.9 and 15.2 with it, in turn on one boot [M]. So the engine still starts after the yes.

### What a game asks of the C library (2026-12-29)

Worn: Phantom: Covert Ops took 3 min 15 s to load its first mission. The engine's own stacks of that loading have the game making its list of what to save: for each object it writes out the names of all those before it. That is the game's, and slow on a Quest too. But as it starts, its main thread spent 37 % of its
time in **our engine**, 28 % in the kernel and 20 % in its own code [M, `perf`]: 37.5 million calls in 30 s (`VENTURE_HLE_CENSUS`), of which

| | Phantom: Covert Ops, 34 s | Hand Physics Lab, 41 s | Beat Saber, 26 s |
| --- | ---: | ---: | ---: |
| all calls | 37.5 M | 17.7 M | 7.8 M |
| `toupper`, `iswalnum` and the like | 26 M | - | - |
| locks taken and given back | 8.1 M | 9.9 M | 3.0 M |
| `sinf`, `cosf`, `sincosf` | - | 1.4 M | 1.1 M |

A call of a 64-bit game into the engine is a branch, but the way there keeps and brings back some forty registers, both sides' floating point state and thread pointers, and says for the crash reports where it is: 0.1 to 0.3 us for a function of three instructions. `toupper` left the CPU's loop altogether, and `sinf` had the whole floating
point environment saved around it. So these are the game's own code now, as 32-bit games have had since 2026-12-28 ("What a game asks most"): `hle/libc/guest_a64.S` and `guest_a64_math.c`, by the engine's own rules. A lock that is free, or held by the same thread, is taken there; one that somebody waits for, a letter that is not ASCII, the 33rd character of
a search go on to the engine with the arguments as they came. `tests/test_encore_a64.py` runs them against plain ones in `qemu-aarch64`.

Phantom: Covert Ops from "Play", by turns (before, now, now, before), panels lit [M]. To its first words, in runs of their own: 43 s before, 28 and 27 now.

| | before | now |
| --- | --- | --- |
| 300th picture | 48.4, 55.5 s | 47.0, 39.7 s |
| 900th picture | 58.4, 65.3 s | 57.2, 49.7 s |
| CPU of the game's main thread by then | 17.0, 17.9 s | 8.8 or less, 8.4 s |
| CPU of the whole game | 51, 56 s | 42, 40 s |

Beat Saber (37.0 and 37.2 s, 39.5 and 37.1 before) and Hand Physics Lab start no sooner by it. The loading of Phantom's first mission, which is made of these calls, was not measured again: nobody was there to play up to it.

### A plugin registered on the wrong thread (2026-12-28)

Eleven Table Tennis (Unity 2020.3.2f1) ended before its first picture, on a null pointer in `libunity.so`, on its thread `Loading.Preload` (issue #284). What Unity does there [R]: a game's code calls a native library for the first time, OVRPlugin here, from a static constructor of the first scene; Unity asks the library for `UnityPluginLoad`, and as
the calling thread is not the one that has the graphics device, takes the device over for the call. It finds the device by a value of the thread's own, which only the main and the render thread have: 0 here. How the game came past that on Horizon OS is still not known.

OVRPlugin's `UnityPluginLoad` keeps a pointer, which it uses only as it is unloaded, and gives Unity a function that does nothing [R]. A library may do without one, and Unity then touches no device. So on a thread that loads scenes Unity is told that OVRPlugin has none (`encore/unity_plugin.h`, `patches/49-unity-plugin-load.patch`); on any other thread,
and for any other library, it gets what it asks for.

With it the game goes on, starts its session, signs in and loads its scenes [M]. **It does not fit yet**: 2 GB of its own, 45 % of it in zram after a minute, 5,000 to 12,000 pages a second read back, 0 to 11 pictures a second, black, and `encore-cli` ended it after two minutes ("stopped responding", with 220 MB available), started from a shell.

### A game started with SteamVR (2026-12-26)

A game started 3 to 5 s after SteamVR stayed black for good (#190). SteamVR does not know its output device yet ("failed to get HMD EDID vendor ID"), so it refuses
`xrGetVulkanGraphicsDevice2KHR`; the engine took the only GPU there is and went on, and `xrCreateSession` was then refused because that query had never succeeded.
**Now** the engine asks again every 250 ms, for 35 s at most (34 s after SteamVR's start the same game worked), and only then goes on as before
(`patches/38-host-gpu.patch`, `encore/host_gpu.h`). It does not ask again once SteamVR has gone. The log says `named its Vulkan GPU after N ms`. A runtime that always refuses the
query makes a game start 35 s later. On the headset [R] (Kizuna AI - Touch the Beat!), started as `vrserver` appears: SteamVR names its GPU after 6.5 to 6.8 s and the
game is in front 26 to 28 s after its start, three times out of three; the engine before this had no picture after 80 s.

### A game is prepared as it is installed (2026-12-27)

YouTube VR and Virtuoso had no picture 100 s after their first start [M], and in the reports of others people closed YouTube VR after 120 and 270 s. Nothing was wrong: the first start converts the game's Java code (DEX) for the Java machine and has it
verified, once for each version of a game. YouTube VR has 16 MB of it, Virtuoso 9, most games of Unity's under 2. Horizon OS did the same work as it installed a game (`dex2oat`).

**Now** `encore-cli install` and `add` start `encore-cli prepare ID` once they have said that the game is there, and nothing waits for it (`encore/prepare.h`). It runs the engine in the mode that Venture has for this work alone (`--prepare`): no window, no SteamVR, at the priority of what may wait. What it writes is what the first start looks for.

- **One at a time** (`locks/prepare.lock`): two at once left 124 MB available. Venture's converter may take 2 GB, and took 1.8 for YouTube VR. `encore-setup.py` gives it 640 MB (`CONVERTER_HEAP`): 553 in use, 66 s instead of 63, and never less than 768 MB available [M].
- **It gives way to another game**: it ends within 2 s when one starts, its converter too, which is the engine's grandchild and first went on alone with its 550 MB; it begins again after that game.
- **All the games at once, after an update of the engine, wait until nobody wears the headset** (2026-12-30). With the converter at work the view fell from 90 pictures a second to 69 to 84 for minutes, 315 to 566 of them late in 22 s, and none late once it had
  ended [M]: its priority keeps it off the CPU's time, not off the memory's. It stops when the headset is put on and begins again after. A game that was just installed is prepared at once, as somebody waits for it. All of them give way to a stream and to a Windows game too.
- **A game uninstalled meanwhile** leaves nothing of it.
- A start of the game itself before the end waits for what is left, as before.

| Prepared in, one after the other, just installed [M] | s |
| --- | --- |
| YouTube VR | 104 |
| VR Workout | 62 |
| Virtuoso | 52 |
| VR Blast | 23 |
| Retropolis, Gravity Sketch, Zoe, V-Speedway, MultiBrush, Tiny Castles, Elixir | 5 to 12 |

**The game's libraries were read whole at each start**, for the sum that the APK has of each: 0.4 to 3.2 s for Beat Saber's 14, by what else the storage does [M, 13 starts]. They are only when something about the files changed since that sum was last right (patch 64, `encore/known_answer.h` as above): 0.02 s [M]. What of them the game needs is
read as it needs it.

**Comparing two engines by their starts.** After each change of engine the next start looks at the graphics driver again (`own-gles.found`), 2 to 6 s; and the first start of a game after another game's is some seconds slower than the second one in a row. A first comparison, always the old engine first, had Hand Physics Lab 10 s sooner with the new one: by turns
(old, new, new, old) there is nothing of it.

### What a game unpacks (2026-12-28)

Most games unpack their files themselves, by Android's zlib, and the engine answered with zlib 1.3.1. During Pistol Whip's start its loading thread is busy 87 % of the time, and **a third of that was zlib's `inflate_fast`** [M, perf]. The
engine has zlib-ng too, for what it reads from the APK itself: the inflate calls of the games go there now, 64-bit and 32-bit ones (`hle/libz/fast_inflate.h`). The two libraries' streams are the same in memory but for the place of the check value, which is copied
over. `src/questgames/test/fast_inflate_test.cpp` holds the two against each other: formats, pieces of any size, dictionaries, a copy in the middle, streams cut short or with a wrong byte, 1380 cases. Packing stays with zlib.

| On the headset, one fast CPU, 128 KB at a time [M] | zlib | zlib-ng |
| --- | ---: | ---: |
| Pistol Whip's `libil2cpp.so`, 48 MB from 15 | 128, 131 MB/s | 230, 232 MB/s |
| the first 48 MB of its data, from 44 | 99, 97 MB/s | 127, 129 MB/s |

How much sooner a game is there was not measured: Pistol Whip's start varies by more than that with the memory that is left (102 to 113 s before, 146 s after, half an hour later on the same boot with Steam grown; once it was ended by the
memory guard).

### Functions that no game had asked for yet (2026-12-30)

An engine that lacks a function of Android's lets the game start and ends it at the first call. Until now that was found one game at a time. Two tools find it before:

- `tools/headset-dev/questgames/missing.py ENGINE APK...` reads what a game's libraries ask of Android and says what the engine has not. A second or two for each game, nothing is started. Over 20 packages that their authors give away (Team Beef's games of 2019 to 2024, Firefox Reality, Wolvic, WiVRn, ALVR, CitraVR; one of
  them made with Unity) [T]: `warnx` in all of Team Beef's engines but Doom 3's, `__getcwd_chk`, `__sendto_chk`, `in6addr_any`. Of VrApi, OpenXR and Meta's platform library none of them asks for anything that is not there.
- `tools/vm/gamecalls.sh` has a library made as a game's (`src/questgames/test/guest_libc_test.c`), for 64 or 32 bits, make such calls **in the engine itself**, in QEMU with the headset's kernel. Ten seconds.

The same comparison with the lists that Android 10 publishes of its libraries' functions gave the rest. **Now there** (`patches/69-more-of-bionic.patch`), each called for real in QEMU, before (the first one ends the game) and after (all right) [T]:

| | Who calls it |
| --- | --- |
| `__fpclassify` and its kin, `isnormal`, `isfinite`, `__signbit`... | libraries built against older headers: `fpclassify()` was these names there. `__isinff`, of the same file, had ended a game of Venture's users |
| `__sendto_chk`, `__getcwd_chk`, `__ppoll_chk` | libraries built with `-D_FORTIFY_SOURCE` for Android 6 to 8 and later: `sendto()` is a game played with others |
| `warn`, `warnx`, `vwarn`, `vwarnx` | ports of older games |
| `in6addr_any`, `in6addr_loopback` | network code for IPv6 |
| **for 32-bit games**: `bzero`, `bcopy`, `bcmp`, `index`, `rindex`, `dirname`, `__fgets_chk`, `__poll_chk`, `__recvfrom_chk`, `getrandom`, `valloc`... | Venture has them for 64-bit games and left them out here; the first five are what old C code calls |

**Left out, the likeliest first** [R]. None was seen to stop a game that people play:

- OpenGL ES 1 (180 of its 278 functions): a game of before 2012 brought to the Quest; Unity and Unreal do not use it;
- `getifaddrs` for 32-bit games: a library that looks it up by name is told that it is not there and goes another way, one linked to it ends;
- the calls of MediaCodec that a streaming client makes ("Video decoding", above): `AMediaCodec_setAsyncNotifyCallback`, `getName`, `setParameters`;
- `ASharedMemory_*`, `AFontMatcher_*`, `tsearch` and `lsearch`, the serial port's `cf*` and `tc*`, extended attributes, `err` and `errx`;
- AAudio and Vulkan for 32-bit games ("32-bit games", above), copy protected films (`AMediaDrm_*`), Android's binder.

**Permissions** were read through as well: what the game declares is granted, the telephone's own (contacts, calls, `READ_PHONE_STATE`) denied, and the answer comes on the main thread as on Android, to an activity as to Unity's fragment. Nothing to change was found there.

### What Venture lacks of Android (2026-12-26)

Jurassic World ended as it started, on `NoSuchMethodError: android.view.Window.setSustainedPerformanceMode(boolean)` (#212). Android has it since 7.0; Venture's Java
half (`venture-framework.jar`), which we use as it is released, does not, and there it has nothing to do: `PowerManager` says that the mode is not supported. **Now**
`encore-setup.py` adds it, empty, to its copy of that file when it puts the engine together (`EMPTY_METHODS`: a line for each method of this kind). The
downloaded file stays as it came, nothing is downloaded again, and a Venture that has the method is left alone. [T]: Java's verifier takes the class and a
game's call goes through.

**2026-12-27: all the others at once.** VR Warmup, made with Godot, ended the same way on `View.setSaveFromParentEnabled`, and with that one there on the class `AnimationSet`. One game at a time would not do. `tools/encore_api.py` compares Venture's Java half with Android 10's public API, from the
list that Android's own project publishes, and writes `src/encore/android-api.txt`; `encore-setup.py` makes classes of it (`with_members`, `new_class`): methods that do nothing and answer 0, false or null: 4,722 in 306 classes that are there, and 1,273 classes that are not. It is to be run again with each version of Venture. What it leaves alone:

- a method that the class has from another one above it: an empty one would hide it. The setup looks again, for a later Venture;
- one that names a type which is nowhere: Java's `getMethods` of the whole class would then fail;
- `android.opengl`, `android.system` and `android.database`: no answer is worse there than an end with a name in the log, as for a picture that is not drawn;
- the parts of a telephone that no game calls (printing, NFC, calls, icu...).

Java's verifier takes all 2,546 classes with their 21,930 methods, on the PC [T], and the engine is put together in 1.8 s on the headset [M]. What a game had ready from its first start is made for the Java half of before, so the setup has all the installed games made ready again, one after the other ("A game is prepared
as it is installed").

YouTube VR still does not run: it draws into Android's `GLSurfaceView`, and 2,520 of its calls lead nowhere. It is a telephone's app inside.

On the headset the same evening (unworn, panels lit): the engine is put together again in 0.7 s with nothing downloaded, and the game runs on, 83 to 88 of its
pictures shown a second for over a minute, with no missing method. It has nothing to show, though: its films and sounds come from its publisher's server
(`cdn.felixandpaul.com`), whose certificate is somebody else's now, from a PC as well. So it stays unusable, for a reason that is not ours.

**The OpenGL object of a context (2026-12-28).** With all that, VR Warmup still ended as it started. Godot has a copy of Android's `GLSurfaceView` in its Java half, which asks the context for its `GL` object (`EGLContext.getGL`) and takes no null for it; Venture answers null [R]. Nobody calls that object: such an engine draws in C.
`encore-setup.py` (`with_gl`) makes a class for it with the methods of OpenGL ES 1, which do nothing, and has `getGL` give one. The game now starts, has its session and its menu [M, unworn, a picture of the panels], 43 to 46 pictures a second made with SteamVR at 90 Hz. This is for every game made with Godot 3; it is the only one here. An engine put
together before this gets it with the next change of our engine or of `android-api.txt` (`identity`).

## Venture 0.3.3 (2026-12-26)

The engine is made from Venture 0.3.3 (2026-12-25) instead of 0.3.2.1. All our patches applied as they were, and nothing in `cut.txt` had gone. What our build needed: zlib-ng, which now unpacks what a game reads from its APK, and three variants of the texture
shaders. What it brings to games here [R]: pages that a game gives back are discarded by one call and stay readable meanwhile; each call of the game into the engine has one function call less; string lengths, directory listings and SQLite reads are faster; Vulkan textures are uploaded with fewer copies.

On the headset, by turns [M]. Beat Saber, one song, twice each: 70.9 to 72.0 pictures a second made on 0.3.3 and 71.0 to 72.0 on 0.3.2.1, 222 to 230 % of a CPU on both: no gain there. The menu of the Synth Riders demo, started from Steam, 100 s after the start, shown a second: 69.2 and 70.0, 69.6 and 70.2, 59.2 and
56.3 on 0.3.3; 61.8 and 61.1, 57.2 and 61.7 on 0.3.2.1, whose third start gave no figure. Better on average, but one start varies by as much. The headset downloads Venture's archive again (64 MB) as Encore is opened after the update; a game started from Steam before that opens it.

## Building

**On GitHub, for every headset** (2026-12-25; until then Encore was only where it had been copied by hand): `tools/build-encore.sh` makes `encore-engine` and `encore-cli` on
an arm64 Ubuntu 22.04 (job "Encore's engine" of `prebuilt.yml`, kept until `src/questgames` changes), and `tools/build-native.sh` puts them, with `encore-app`, into the archive of
our binaries (`ENCORE=FOLDER`). `device/install-image.sh` then runs `holo-encore.sh`, in an installation and in an update; `tools/ci/image_tests.py` looks for them in the result.
Ubuntu 22.04 for its glibc, 2.35, older than Holo's. An archive made without `ENCORE=` has no Encore, and the installation goes on without it.

By hand: `src/questgames/build.sh SOURCES WORK OUT`, on arm64, or on a PC with `TOOLCHAIN=cross.cmake` in an Ubuntu 22.04 root with clang 22 and the arm64 libraries (done so on
2026-12-24, WSL).

## Later

- **Android games from Steam in the same app**: Venture has an answer to Steam's API for them (`hle/steam`, cut here), with the Steam client's own
  answer about the licence. It might do what Lepton does without an Android system beside SteamVR. To be read before Lepton is taken further.
