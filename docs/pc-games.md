# PC games from Steam, on the headset itself

Small Windows games, VR ones too, run on the headset without a PC (2026-12-27, for
[#69](https://github.com/nicolas-riera/Quest1-SteamOS/issues/69)). This page is what is built and what was measured. What was found out before, and
what other kinds of games need, is in [games-scouting.md](games-scouting.md).

**Experimental.** Sopwith VR shows its menu at 26 to 31 pictures a second, by the view. Aperture Hand Lab, tried with earlier builds of these parts, does not get
through its first level.

## Using it

Install a Windows game and start it. Steam gets Valve's "Proton 11.0 (ARM64)" by itself with the first one, and the game runs with **Proton with DXVK-Sarek**.
Another tool, Valve's own Proton for one, is chosen in the game's Properties, Compatibility; Steam remembers it, and nothing here changes it again. Nothing of
Valve's is changed. What is preloaded into a game takes the place of Steam's overlay.

**By itself since 2026-12-29.** Until then the tool had to be chosen for each game. Worn, the owner's first Windows game (Geometry Dash) ran with Valve's Proton: our tool was not
in the list, as it was made at Steam's start and only from a Proton that was there. Now:

- `quest1-sarek-tool` makes it at Steam's start even without Proton: its entry, its manifest and `q1-proton`. Steam reads all of that only then;
- `q1-steamui-patch` (class `Compat`) looks every 5 s whether Proton is there, whole, and of another version than the tool was made from, and has the tool filled (0.3 s), put in place in one go;
- it tells Steam to use it (`SteamClient.Apps.SpecifyCompatTool`) for each installed game that Steam would run with a Proton of its own choice (priority below 250, a user's). Once for each game, noted in Steam's page
  (`quest1-compat`): somebody who takes it off again has Steam's choice for good. A game that runs without Proton is left alone;
- with Proton taken off the headset, these games get Steam's choice back, with which Steam fetches it.

On the headset: Geometry Dash, with the owner's choice taken off, had our tool within 3 s, started with it, and its process has `q1-proton`'s values. Not tried there: a headset on which Proton comes with the first game (that order is
in `test_the_tool_is_listed_before_steam_has_proton_and_filled_once_it_does` only).

**An OpenGL game was slow**: Geometry Dash is one, and its picture was drawn by the CPU (Mesa's llvmpipe takes 2.4 cores). DXVK has no part in it. Since 2026-12-30 Steam's games have OpenGL on the GPU ([freedreno-kgsl.md](freedreno-kgsl.md)): 23.8 to 59.4 pictures a second at its menu, for 0.7 cores instead of 3.4.

## The layers

```mermaid
flowchart TB
  game["Windows game, x86-64<br/>Direct3D 8 to 11, OpenVR"]
  subgraph container["Steam's container"]
    tool["<b>q1-proton</b><br/>starts Proton with the parts below"]
    game
    subgraph proton["Valve's Proton 11 for arm64, unchanged"]
      fex["FEX<br/>x86 code to arm64"]
      wine["Wine<br/>Windows' own functions, arm64"]
      vrc["vrclient<br/>OpenVR to SteamVR"]
    end
    dxvk["<b>DXVK-Sarek + quest1.patch</b><br/>Direct3D to Vulkan 1.1"]
    games["<b>libquest1_games.so</b><br/>fsync's futex_waitv; the size and rate a VR game is told"]
    redirect["libquest1_vkredirect.so<br/><b>finds our Vulkan from inside the container</b>"]
    shim["libvulkan.so.1, our shim<br/><b>BC and 16-bit textures to what the GPU has</b>"]
  end
  layer["quest1_compat layer<br/>SteamVR's Vulkan on this driver"]
  blob["Qualcomm's driver, through libhybris<br/>Vulkan 1.1, Adreno 540"]
  steamvr["SteamVR, then Monado on the panels"]
  kernel["Linux 4.4"]

  tool --> game
  game -- "its code" --> fex
  game -- "windows, files, threads" --> wine
  game -- "pictures" --> dxvk
  game -- "head, hands, eyes" --> vrc
  wine -- "waits and wake-ups" --> games --> kernel
  vrc --> games -- "size, rate" --> steamvr
  dxvk --> redirect --> shim --> layer --> blob --> kernel
  vrc -- "each eye's picture" --> steamvr
```

In bold: what is new here. Each part works for every game; none of them knows one by name.

What goes wrong without each part, and what it does about it:

```mermaid
flowchart LR
  subgraph start["Starting"]
    direction LR
    a1["No Vulkan in the container"] --> a2["look under /run/host"] --> a3["the game starts"]
    b1["Valve's Direct3D wants Vulkan 1.3"] --> b2["DXVK-Sarek in its place"] --> b3["Direct3D 8 to 11"]
  end
  subgraph picture["The picture"]
    direction LR
    c1["no BC textures on this GPU"] --> c2["rewritten as ETC2 on upload"] --> c3["textures show"]
    d1["a NaN test makes all pixels zero"] --> d2["left out for Qualcomm's"] --> d3["no black picture"]
    e1["draws get each other's data"] --> e2["no dynamic uniform buffers"] --> e3["models hold together"]
  end
  subgraph speed["The speed"]
    direction LR
    f1["each wait asks wineserver"] --> f2["futex_waitv answered in the game"] --> f3["12.6 % of the main thread to 0.8 %"]
    g1["7 physics steps a picture"] --> g2["the game is told a lower rate"] --> g3["10 to 14-16 pictures a second"]
    h1["pictures at 150 %"] --> h2["the driver's own size"] --> h3["a third fewer pixels"]
  end
```

| Part | Source | What it is for |
| --- | --- | --- |
| The compatibility tool | `quest1-sarek-tool` in `device/holo-steam-session.sh`, `src/steamgames/q1-proton` | A folder of links stands for Proton, with our Direct3D in the place of Valve's, which wants Vulkan 1.3. `q1-proton` starts it with the values a game needs, limits by the memory that is free |
| Direct3D | `src/steamgames/dxvk` | DXVK-Sarek 1.15.0 (zlib licence), built from its source with `quest1.patch` |
| Waiting, and what a VR game is told | `src/steamgames/quest1_games*` | Preloaded into the game |
| Textures | `src/vklayer-steamvr/quest1_vkshim_bc.c` | On with `QUEST1_VKSHIM_BC=1`, which only the tool sets |
| The container | `src/vklayer-steamvr/quest1_steamrt.h`, `device/holo-steam-session.sh` | It has a `/usr` of its own, ours at `/run/host` |

A game's launch options go before the tool's values: `QUEST1_VR_SIZE=900x1000 %command%` for smaller pictures, `QUEST1_VR_RATE=off`,
`QUEST1_VKSHIM_BC_MAX=1024` for larger textures, `PROTON_NO_FSYNC=1`.

## What each part had to solve

**No Vulkan in the container.** Steam moves the libraries of `LD_PRELOAD` to `/run/host/usr`, but not a path that one of them opens itself: the
redirect sent `libvulkan.so.1` to a file that is not there. It looks under `/run/host` now, for games with Valve's own Proton too. The driver's folders lie outside
`/usr` and are shown with `PRESSURE_VESSEL_FILESYSTEMS_RO`.

**No PC textures.** The GPU has none of the BC formats. The shim says that they are there, makes the images in the GPU's own, and rewrites the
blocks on the CPU as a copy from a buffer is recorded:

| The game's | On the GPU | |
| --- | --- | --- |
| BC1 | ETC2 RGB8A1 | the same size: 4x4 texels, 8 or 16 bytes |
| BC2, BC3, BC7 | ETC2 RGBA8 | |
| BC4, BC5 | EAC R11, RG11 | signed too |
| BC6H | E5B9G9R9, signed ones RGBA16F | unpacked: 4 or 8 times the memory |
| R16, RG16, RGBA16 UNORM | the half float of the same size | this GPU has them for vertices only; off by 1/4096 at most |

The price is a second lossy compression (32 to 47 dB against the BC picture). 2048x2048 takes 25 to 62 ms on the headset. A program that reads such a
texture back gets it in the GPU's format, or nothing for BC6H; `stderr` says so once. A texture larger than
`QUEST1_VKSHIM_BC_MAX` is made without its largest mips: Hand Lab's 310 textures take 88 MB at 512, 284 MB at 1024.

**A black picture.** Unity's last blit wrote zero for every pixel. DXVK adds a test ("NaN becomes 0") for drivers that do not promise how they treat
NaN, and Qualcomm's compiler gets that test wrong after an exact multiplication. Not added for Qualcomm's.

**Parts of models all over the place, flashing.** DXVK binds a descriptor set again with new dynamic offsets for each draw; with this driver the draws
get each other's data. Plain uniform buffers for Qualcomm's. Found by wearing it: pictures taken one at a time had not been looked at closely enough.

**Queries, 16-bit formats, depth.** The driver has no working host query reset, no `D32_SFLOAT_S8_UINT` and no 16-bit SNORM pictures: the rest of `quest1.patch`,
with smaller memory chunks for a GPU that shares the system's few gigabytes.

**A large RGBA8 picture that is drawn into and copied** is made as an sRGB one: SteamVR's client copies each eye into a picture of that kind, and between
UNORM and sRGB this driver takes 16 bytes a texel for the copy, 76 MB in Hand Lab. Views keep the game's own format. From 512x512 up:
an eye at 800x890 took 11 MB and 15 ms for each picture, and Budget Cuts' lobby went from 22.5 to 32 pictures a second without it (2026-12-28).

**Physics.** Unity's SteamVR plugin runs one physics step for each refresh of the display that it is told of: seven for each picture of a game at
10 pictures a second. Told 36 or 24 Hz, Sopwith VR went from 10 to 14-16, its time at the right speed. The rate follows the game's own speed
(`quest1_games_rate.h`), a third of the panels' at least.

**Waiting.** Proton 11 has "fsync", but it needs `futex_waitv` (Linux 5.16), so each wait went through wineserver: 12.6 % of the main thread's time, 0.8 %
with `quest1_games_waitv.h`. Wine makes the call through libc's `syscall()`, so nothing of Wine is changed.

**Steam Audio's simulation.** Unity games with Steam Audio run the sound simulation (phonon.dll) on one of Wine's thread-pool threads, named
`wine_threadpool`: in Budget Cuts' lobby it took 81 to 85 % of a core. With `QUEST1_SNDSIM=1` in a game's launch options, `q1-proton` starts
`q1-sndsim` (`src/steamgames/q1_sndsim.c`) beside it and gives it `QUEST1_SNDSIM_PID`, its own pid, in the game's environment (Steam's
container reparents the game under `steam`, so the game is not a child of Proton's process). Without it the game is left alone: the helper
stops a thread with ptrace, and an online game with an anti-cheat is no place to find out what that does. The helper waits for a
`wine_threadpool` thread over 45 % of a core for 2 s, samples it 8 times 60 ms apart, and when 4 or more samples are inside FEX's cached copy
of `phonon.dll` (the inode in the cache file's name: `80a-1e00cf-...`), it pauses that thread with ptrace for 380 ms of every 400. Before it
holds the thread, it looks at where the thread itself is (its own pc): only inside FEX's translated code, a cached copy or its JIT area
(`[anon:FEXMemJIT]`). Elsewhere - in Wine's heap, FEX's runtime or a library's mutex - it could hold a lock that the thread drawing, and the
one mixing the sound, wait for. There it is let go for 1 ms and looked at again, up to 20 times, then runs on to the next turn. Budget Cuts'
lobby: 22.1-23.1 to 25.9-26.5 pictures a second with the same pacing done by hand, and 22.4 to 24.2 with q1-sndsim beside the game through
the tool (2026-12-28, the second after a restart with memory tight); the thread from 80 % of a core to 3-4 %. The longest time between two
pictures with and without the helper has not been measured yet (the owner asked for it before it is on by default). `QUEST1_SNDSIM_ON` and
`QUEST1_SNDSIM_OFF` (ms) change how long it runs and rests. It writes what it found to `~/.cache/quest1/q1-sndsim.log` and ends with the game.

**Two more things a game does not need.** `q1-proton` tells Wine not to load Unity's crash reporter and the screen keyboard
(`WINEDLLOVERRIDES=unitycrashhandler64.exe,unitycrashhandler32.exe,tabtip.exe=d`), and keeps glibc from holding up to 64 MB free in each
of its heaps (`MALLOC_MMAP_THRESHOLD_` and `MALLOC_TRIM_THRESHOLD_`, 1 MB).

**The picture's size.** SteamVR's automatic resolution gives games 1496x1664 for each eye here, 1.5 times the pixels that the driver recommends, though the range is
pinned to 100 % ([frame-mode.md](frame-mode.md)). The tool tells a game 1224x1360.

## Measured

Sopwith VR (998660, Unity 2018.3, 64-bit) on v0.1.0 with these parts, started through the tool, its menu and the land around it, the panels on at the lowest brightness,
nobody wearing the headset:

| Picture for each eye | Pictures a second, windows of 5 s | |
| --- | --- | --- |
| 1224x1360, the tool's own | 24.8 (23.8 to 25.5) | 2 minutes |
| 800x890, `QUEST1_VR_SIZE` | 31.0 (15.8 to 39.8) | 15 minutes |
| 800x890, another part of the land in view | 26.1 (14.5 to 33.2) | 20 minutes; the means of its minutes 21 to 28 |

- So 26 to 31 at 800x890, by the view: the second run had trees and the sun in it. That is the likely reason, not a proven one: the GPU ran at its full clock
  throughout. In both, Steam's menu was opened over the game and other tests ran beside it, which is where the lowest windows are.
- No GPU page fault of the game's in either run, and `q1-memguard` ended none. The kernel's only faults were the known ones of `steamwebhelper` ([steam-gpu.md](steam-gpu.md)).
- SteamVR lets a game go at a whole fraction of 72 Hz most of the time: 24 or 36. At 900x1000 the main thread worked 28.1 ms for a picture; 36 needs less than 27.8.
- The gains given above for the physics and the waiting are from the days before the flashing was found: right against each other, but of a scene drawn wrong.
- 64 pictures of the panels over 8 minutes: the land differs in 0.05 % of its area at most, only the clouds move. With dynamic uniform buffers no two were the same.
- The buttons of two controllers made by `tools/headset-dev/wmrfake.cpp` reach the game: both pads pressed centre its view.
- The waiting alone, on the headset: 200,000 hand-overs between processes, three times, none lost, with its first version (in Rust). This one is the same in C: 100,000
  in `test_games_waitv.c`, in a container; on the headset it ran in the game.
- Other programs moved from CPU 4-7 to 0-4 give a steady 36 at 800x890, but the tracking then waits for a CPU five times as long (25 % of a core instead of 5 %): not done.

**Not checked:** worn with these parts, with real controllers; a match (its menu wants a hand that aims); sound; a 32-bit game (the libraries are built, none was
started); multisampling, which the tool switches off; a build in Holo's own root (`tools/build-native.sh` was not run whole: DXVK-Sarek was built by
`src/steamgames/dxvk/build.sh` in an arm64 Ubuntu, with mingw 13 for Holo's 15).

## Beat Saber: a destroyed instance in vkCreateDevice (2026-12-28)

Beat Saber 1.29.1 (Unity 2019.4, OpenVR) with this tool made its Direct3D 11 device, then vanished about 15 s in. `PROTON_LOG=1`:
`err:vulkan:vkCreateDevice Exception 0xc0000005 in Unix call`, a read at 0x1b in Android's `/system/lib64/libvulkan.so`,
`vkGetInstanceProcAddr`, the same twice. The shim looked `vkCreateDevice` up in the last instance made or asked about, destroyed or not.
It now takes the living instance of the physical device (`test_instances.c`, against a made-up driver: it fails with the old shim).
On the headset with the fix, Beat Saber reached gameplay. Some textures are still broken (the next section) and it shows 31 to 35 pictures a second.

## Beat Saber: garbled textures (2026-12-28)

Many textures were noise, song covers among them. A log of every copy into a BC picture: 745 of them, none rewritten, each from memory that the BC
part had never seen mapped. Wine maps with `vkMapMemory2KHR`, which the shim answers itself for the placed maps, and that went to the driver alone.
The BC part now sees that mapping too (`test_bc_map.c`, against a made-up driver: it fails without this). On the headset, on a build of this with
`main` merged: 841 copies, none left as it was, and the textures look right. Loading is a little slower, as they are now rewritten. The game still
shows 32 to 35 pictures a second.

## Terraria: OpenGL for XNA games (2026-12-30)

Terraria's Windows build (105600, 32-bit, XNA) runs on FNA, which Proton has in the place of Microsoft's XNA. FNA's list of drivers is SDL's GPU interface (Vulkan), then
Direct3D 11, then OpenGL (`FNA3D.c`), and it keeps the first one that says it works. With Vulkan the game stopped before its window was shown (below). With `FNA3D_FORCE_DRIVER=OpenGL`, on Freedreno ([steam-gpu.md](steam-gpu.md)), it is played: the owner, worn, found its picture right. So the tool asks for OpenGL,
and a game's launch options still win (`FNA3D_FORCE_DRIVER=D3D11 %command%`).

On the headset, its menu, nobody wearing it: the window is black for about 2 min 30 s while the game loads, then 22.7 pictures a second. The game's main thread runs 71 % of
the time on one of the fast CPUs, and the GPU is busy for a quarter of it at 257 MHz: it is not the GPU that limits it.

**What limits it, and what did not help (2026-12-30).** With the panels lit it is slower: 13.2 to 14.6 pictures a second, a median of 68 to 71 ms between two. The drawing thread runs for 66 % of
the time at 2304 MHz and waits for the GPU for 26 %; without the panels 48 % of the process' samples are in code that FEX made, 19 % in libc (nearly all one copy loop), 8 % in Mesa, 7 % in the kernel. Measured on the
menu, panels lit, brightness at its lowest, a start of the game for each line, two windows of 12 s in each:

| | pictures a second |
| --- | --- |
| as installed | 13.8, 13.2 |
| Mesa's swap, its copy and its wait for the X server on a thread of their own (branch `perf/fna-games`, 2522e603) | 11.5, 11.1 |
| `mesa_glthread=true` | 13.8, 13.4 |

The thread for the swap makes it worse and was not taken; why was not looked into. The big cores' floor at 2304 MHz instead of 1651, by turns in one start: 9.1 / 13.8 / 13.3 / 13.7 (the second and the fourth at 2304): too uneven to say
anything, and the governor is at 2304 by itself for most of it. Read in FEX and Proton: x87 is not it (Proton 11 sets `X87ReducedPrecision` for all games). `TSOEnabled` is left on: the Kryo 280 has no LRCPC, so each ordinary load and
store is an acquire and a release, which costs, but without it a game with threads can go wrong at any time.

**Why Vulkan stopped, for every 32-bit game.** Its main thread waited in our own layer's `vkBindBufferMemory` for a lock that no other thread was at (gdb on the game). Wine
wants a 32-bit game's memory below 4 GB, so the shim moves each mapping there with `mremap` and leaves nothing readable at the old address. The layer, which looks
into what `vkCmdCopyBuffer` copies (SteamVR's meshes with 32-bit indices, `u32_shaped`), had noted the old address. The first copy was a fault with the lock held; Wine catches it, and the
next call waited for ever. Read in the code, the fault itself was not seen. The shim now tells the layer that a mapping moves, and the layer reads only
what is inside of one (`tests/test_layer_indices.py`).

On the headset with it (layer and shim replaced by hand, 2026-12-30): the window is there after 74 s, where it never came. It was still black at 225 s, the memory that
was available went from 1260 to 120 MB, `q1-memguard` ended the game, and ssh had not answered for 50 s. OpenGL loads the same menu in 200 to 280 MB. So OpenGL stays what
XNA games are given; what Vulkan needs the memory for was not looked into.

## XNA games without FEX: Wine-Mono's arm64 build (2026-12-30)

An XNA game is IL, code for no processor. Only its native libraries are x86, and the flag in its exe that asks for a 32-bit process. So can the IL be compiled to arm64 directly, and
FEX left out? **Yes: an XNA 4 program of our own, flagged x86, runs whole in an arm64 process on the headset, on the Mono that its Proton has already, 2.4 times as fast as under FEX.** No
real game has run this way yet. **[M]** measured or run on the PC, in an emulated arm64, **[R]** read in a source, **[G]** guessed.

**What is there.**

- Wine-Mono 11.3.0 (August 2026) is the first with an arm64 build: a new port of Mono to arm64 Windows, with FNA3D, SDL3 and FAudio for arm64
  ([release](https://github.com/wine-mono/wine-mono/releases/tag/wine-mono-11.3.0)). Proton 11.0-3, the headset's, takes that archive for arm64
  ([Makefile.in](https://github.com/ValveSoftware/Proton/blob/proton-11.0-3/Makefile.in), `WINEMONO_aarch64_TARBALL`); 11.0-2 had x86 alone [R]. The archive has all three Monos side by side [M].
- Wine does not use it for games. An exe flagged x86 gets a 32-bit process, and one without the flag an x86-64 one (`server/mapping.c`, `ComPlusNativeReady`;
  [Wine's merge request 11557](https://gitlab.winehq.org/wine/wine/-/merge_requests/11557)) [R]. Both are Mono's x86 code under FEX.
- Others run such games on an arm64 Mono too: PortMaster's [Celeste](https://github.com/PortsMaster/PortMaster-New/blob/main/ports/celeste/Celeste.sh) (the Linux files, Mono 6.12, FNA built for arm64),
  and [TerrariaArmMac](https://github.com/Candygoblen123/TerrariaArmMac), Terraria's Mac files with an arm64 Mono and arm64 libraries: 60 a second most of the time, a playthrough and multiplayer done [R].
  Those are Linux and Mac builds with files replaced; here the Windows build stays as Steam installed it, and Wine keeps answering for Windows.
- Microsoft's .NET 8 and 9 want glibc 2.23 on arm64 ([supported-os.md](https://github.com/dotnet/core/blob/main/release-notes/9.0/supported-os.md)); no lowest kernel is written there [R]. Without `membarrier`'s
  private command (Linux 4.14; the option is off in our 4.4) it falls back on `mprotect` to make all CPUs see a write (`process.cpp`) [R], which on arm64 may not do so [G]. XNA's .NET 4 exes are not made for them either, so they were left.

**The prototype**, `src/steamgames/dotnet`: `q1clr.exe GAME.EXE`, a small arm64 program. It has Wine's `mscoree` start Mono as usual, gives it the game as the program to run, and tells Mono
which arm64 library to take for a name (`mono_dllmap_insert`, the way Wine-Mono finds its own SDL). Tried with GE-Proton11-20 for arm64 (the same Wine-Mono 11.3.0) in qemu-user, with a small game of our own
(`sample/`), compiled for x86 against Microsoft's names:

| | [M] |
| --- | --- |
| The same `Demo.exe` | `ILOnly, Required32Bit`, in a process of 64 bits, `ARM64`; started as Wine does it, 32 bits, `x86` |
| Drawing (OpenGL, software) | sprites, a texture from an .xnb, a render target, `BasicEffect`: the picture is right. 10 starts of 10 to the end on free CPUs; on crowded ones 2 ran into the time limit (one was looked at: the software renderer was still drawing) |
| Its x86 native library | not loaded: `DllNotFoundException`. With an arm64 one of the same name in q1clr's folder: calls, a callback, a structure with a pointer, right |
| `.config`, base folder, entry assembly, registry, backslashes, Windows Forms on the game's window | right |
| A pointer kept in an `int` | Mono's functions lie below 2 GB there, so the cast holds; `SetWindowLong` with a window procedure fails for 64 bits as on Windows, and q1clr answers it |

**Its speed**, `Demo.exe bench 60`, a made-up mix of what a 2D game computes. Both columns are the same exe on the same emulator (an armv8.2 CPU; instructions counted by a QEMU plugin), so only their ratio says something:

| | x86 Mono, FEX | arm64 Mono | |
| --- | --- | --- | --- |
| ms a round, two runs | 75.3, 77.7 | 31.1, 30.9 | 2.5 times |
| moving things / light / tiles / lists and text, ms | 0.68 / 62.1 / 6.3 / 7.0 | 0.28 / 26.5 / 2.0 / 2.2 | 2.4 / 2.3 / 3.1 / 3.2 times |
| arm64 instructions a round, main thread | 152 million | 69.5 million | 2.2 times |
| ... of them loads and stores with an order (`TSOEnabled`) | 17.5 million | 0.01 million | |
| instructions to start and make the code, FEX's disk cache off | 10.6 billion | 0.9 billion | 12 times |

**On the headset** (Proton 11.0-3, started by Steam, panels off, `bench 20`): 86.2 ms a round under FEX (0.79 / 74.4 / 5.25 / 5.33), 36.4 with q1clr (0.25 / 33.1 / 1.70 / 1.22), **2.37 times**. Its 30
pictures are right on Freedreno, and all that it tries beside the drawing. Its log begins 29 to 38 s after the start whichever way: Steam's container, Proton's script and Wine come first.

The sums differ in the seventh digit: Mono's x86 code computes with x87. A game that relies on that, or two players of whom one runs this way, may differ in detail [G].

**What a game needs**, `src/steamgames/dotnet/dotnet_scan.py FOLDER` lists it without running the game:

- *For every game:* IL alone. A library in C++/CLI ("mixed") is x86 code, and that game stays with FEX. No way around that.
- *For every game with Steam:* `steam_api.dll`. Valve has it for arm64 Linux and Android since SDK 1.63 ([news](https://www.gamingonlinux.com/2025/11/steamworks-sdk-adds-support-for-linux-arm-and-android-and-it-seems-we-know-the-first-android-game-on-steam)); one for arm64 Windows was not found. Ours is below.
- *For some:* their other native libraries, one by one (open ones can be built, a closed one cannot), and code that takes a pointer for 32 bits.
  Lighting for keyboards, a file dialog, a window for writing Chinese can be done without: `stand_ins.c` says "no" for them in each one's own way.
- A mixed library that only the developer's PC needs does not count: Terraria's folder has XNA's `Content.Pipeline`. The scanner names each method that uses such a one; Mono looks for the
  library when it compiles that method, not before [G].
- XACT, video and sound go through FNA's arm64 libraries: not tried. Only the .NET 4 runtime's name was tried, no game made with XNA 3.1.

**Our `steam_api.dll`** (`steam_api.c`) only ever asks the Steam that runs: `SteamAPI_Init` fails without it, and whether the game is owned is Steam's answer. Valve's DRM wrapper does not take .NET programs
([its FAQ](https://partner.steamgames.com/doc/features/drm)), so there is none to meet in an IL exe [R].

- Proton's `lsteamclient` would be the way, but its half for Windows' side is x86 alone (arm64ec), which an arm64 process cannot load (error 193) [M]; Proton's build leaves the arm64 one out on purpose [R]. Its other half,
  `lsteamclient.so`, is arm64 and does the real work: it calls Steam's own library and turns structures, paths and messages from one side's form to the other's. Our library calls that half as the first one does, with Wine's
  own way for it (`MemoryWineLoadUnixLibByName`, which FEX uses too). Both are used as they are.
- What to put into the structure of each call is read from Proton's sources as this is built (`steam_table.py`): 1007 functions in 102 versions of interfaces, SDK 1.37 on. Nothing of them is in this repository.
- The numbers of that half's functions change with each Proton. They are looked up by name in the file's own list of symbols, which Proton leaves in; without the list, the start fails and says so.
- Not there, said in the log (`Q1CLR_LOG`) and answered with 0: hosting a server through Steam, the server browser, messages of the newer `SteamNetworkingSockets`, pictures of controller buttons.
- Tried with a made-up Steam behind the real `lsteamclient.so` [M]: the functions of SDK 1.60's interfaces were called one by one, and 811 arrived where the headers
  put them, as did the 36 of `ISteamHTMLSurface`, counted one place off by the made-up Steam (its destructor takes two places on Linux); Steamworks.NET 2024.8.0, its own source, starts, reads the
  player's name, gets a callback and the answer to a call; and it fails as it should with no Steam, nobody signed in, no app number. With the real Steam: not yet.

**Terraria**, from public sources and its list of calls: a .NET 4 exe for x86; `steam_api` as Steamworks.NET has it for SDK 1.60; `nfd`, `ReLogic.Native.dll`, `GNS_wrapper` (play by address) and lighting libraries for keyboards.
[tModLoader's patches](https://github.com/tModLoader/tModLoader/tree/1.4.4/patches/TerrariaNetCore) show what 64 bits asked for: `SetWindowLong` (above) and a structure for `SHFileOperation` packed for 32 bits
(moving a deleted world to the bin) [R]; q1clr answers that one too, not tried.

**How fast it could be [G].** With the panels lit a picture takes 72 ms, 47 of them the drawing thread's work, and a little over half of that work was FEX's (measured without the panels). Made 2.2 to 3 times shorter,
those 27 ms become 9 to 12: **17 to 19 pictures a second for 13.8**. With no cost at all for the game's code it would be 22: the wait for the GPU (19 ms) and the copying in libc stay, and those are the next lever.
Loading (2 min 30 s) and memory could gain more: of the first 100 s, FEX's translating takes 33 s of the main thread (measured on the headset, branch `perf/pc-game-start`), and there would be none.
Terraria held 1.2 GB and 1 GB more in swap, FEX's code among them.

**What it would be**: not a second tool in Steam's list but a choice inside ours. `q1-proton` looks at the exe, and starts `q1clr.exe` with it when it is IL alone and every native library that it calls has an arm64
stand-in; any other game goes the present way.

**Not known yet:** Terraria itself, sound, an hour of play. `CSteamworks`, which games older than about 2017 call, has other names for Steam's functions: not there.

## Not for this GPU

- **Direct3D 12:** vkd3d-proton needs Vulkan 1.3 and descriptors that can be updated after binding, which do not work here ([vulkan13.md](vulkan13.md)). Most
  Unity and Unreal games have a Direct3D 11 mode: `-force-d3d11`, `-dx11`.
- **Geometry shaders and stream output:** the driver has none.
- **Large games:** memory. Hand Lab leaves about 200 MB available while it loads its first level, and stands still.
