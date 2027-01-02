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
  game["Windows game, x86-64<br/>Direct3D 8 to 11, OpenVR and OpenXR"]
  subgraph container["Steam's container"]
    tool["<b>q1-proton</b><br/>starts Proton with the parts below"]
    game
    subgraph proton["Valve's Proton 11 for arm64, unchanged"]
      fex["FEX<br/>x86 code to arm64"]
      wine["Wine<br/>Windows' own functions, arm64"]
      vrc["vrclient<br/>OpenVR to SteamVR"]
      oxr["wineopenxr<br/>Windows OpenXR to the Linux loader"]
    end
    dxvk["<b>DXVK-Sarek + quest1.patch</b><br/>Direct3D to Vulkan 1.1"]
    games["<b>libquest1_games.so</b><br/>fsync's futex_waitv; the size and rate a VR game is told"]
    redirect["libquest1_vkredirect.so<br/><b>finds our Vulkan from inside the container</b>"]
    shim["libvulkan.so.1, our shim<br/><b>BC and 16-bit textures to what the GPU has</b>"]
  end
  layer["quest1_compat layer<br/>SteamVR's Vulkan on this driver"]
  blob["Qualcomm's driver, through libhybris<br/>Vulkan 1.1, Adreno 540"]
  steamvr["SteamVR (OpenXR and OpenVR), then Monado on the panels"]
  kernel["Linux 4.4"]

  tool --> game
  game -- "its code" --> fex
  game -- "windows, files, threads" --> wine
  game -- "pictures" --> dxvk
  game -- "head, hands, eyes" --> vrc
  game -- "OpenXR" --> oxr -- "XR_RUNTIME_JSON" --> steamvr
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
| Waiting, the game's code, and what a VR game is told | `src/steamgames/quest1_games*` | Preloaded into the game |
| Textures | `src/vklayer-steamvr/quest1_vkshim_bc.c` | On with `QUEST1_VKSHIM_BC=1`, which only the tool sets |
| The container | `src/vklayer-steamvr/quest1_steamrt.h`, `device/holo-steam-session.sh` | It has a `/usr` of its own, ours at `/run/host` |

A game's launch options go before the tool's values: `QUEST1_VR_SIZE=900x1000 %command%` for smaller pictures, `QUEST1_VR_RATE=off`,
`QUEST1_VKSHIM_BC_MAX=1024` for larger textures, `PROTON_NO_FSYNC=1`, `FEX_DISKCACHE=0` for no kept translations.

## The tree of fixes (2026-12-30)

**Work in progress (2026-12-30): the list, the detection and the pacing are there, and nothing is switched on yet.** Making Budget Cuts run found many fixes. Some help
any game, some only games of one engine, some only that one game. `src/steamgames/fixes/fixes.tree` lists them by what they are for, and `q1-proton` gives a game
what is proven for it.

```mermaid
flowchart TD
  any["any PC game"] --> vr["VR games"]
  any --> unity["Unity"]
  any --> unreal["Unreal"]
  unity --> il2cpp["IL2CPP: the game's code as machine code"]
  unity --> mono["Mono: translated as it runs"]
  unity --> version["one version of the engine"]
  unreal --> uversion["Unreal 4, Unreal 5"]
  il2cpp --> game["one game"]
  version --> game
```

A game goes through every part that is true of it, from top to bottom. A later part wins over an earlier one, and the game's launch options win over all.

| Mark in the list | What it means |
| --- | --- |
| `+` | proven for all that the part stands for: given to the game |
| `?` | not proven yet: only with `QUEST1_FIXES=all` in the launch options |
| `-` | tried and dropped, kept so that nobody tries it again |

A fix moves up the tree when a second kind of game has shown it, with its picture looked at. A frame rate alone does not count: Aperture Hand Lab ran at 25 pictures a second and
was black. `QUEST1_FIXES=off` leaves everything out.

**The folders are a plan, and may change** as more games are tried and in review. "here" is in the repository, "planned" is not:

```
src/steamgames/
  q1-proton                 starts every PC game, asks the tree             here
  quest1_games_pace.h       even pacing for any VR game                     here
  dxvk/                     Direct3D: what helps below the engine           here, more to come
  fixes/
    fixes.tree              which fix is for which game                     here
    q1_fixes.py             finds out the engine and its version            here
    any/                    small Windows calls, the desktop's window       planned
    vr/                     what needs SteamVR but no engine                planned
    unity/                  screen effects, bones out of sight              planned
      mono/  il2cpp/        the two ways into a Unity game                  planned
      2018.4.23/            by place in this one version's code             planned
    unreal/                 nothing found yet                               planned
    games/
      budget-cuts/          what only this game has                         planned
tests/test_pc_game_fixes.py                                                 here
```

What is planned exists as one library for Unity games on a test build. It has to be taken apart first.

**What a game is made with** is read from its files, in 0.1 s on the headset; nothing in the game is run or changed. Unity: `UnityPlayer.dll`, the version in `globalgamemanagers` or
`data.unity3d`, `GameAssembly.dll` for IL2CPP. Unreal: a program in `Binaries/Win64`, the version in the name of its branch (`++UE4+Release-4.27`). Seen to be right on the headset for
Budget Cuts, Budget Cuts 2 (both Unity 2018.4.23f1, IL2CPP) and Aperture Hand Lab (2018.2.10f1, Mono). Unreal games were only made up for the tests. By hand:
`python3 q1_fixes.py FOLDER [APPID]`.

**Even pacing for any VR game**, `QUEST1_VR_PACE=2`: a game that is too slow for each refresh shows its pictures for one, two or three of them, as it comes. With this each one is begun
in the next pair of refreshes. It waits where every VR game asks for the head's place (`WaitGetPoses`), by SteamVR's own count of refreshes.

Which moment of the pair is best depends on the game. A first version always began them with the refresh; this one tries eight moments and keeps the first at which no more than one picture in
ten is uneven, or the best of them, by SteamVR's `GetFrameTiming` (IVRCompositor_020 to _022). Budget Cuts' lobby, panels at 60 Hz, nobody wearing the headset (2026-12-30), of about
150 pictures each time:

| | Pictures a second | Uneven |
| --- | --- | --- |
| Without | 37 to 41 | 133 to 145 |
| Always with the refresh | 26.3 to 29.9 | 3 to 63 |
| The moment searched for (it took 8.4 ms after the refresh) | 29.5 to 29.9 | 0 to 11 |

One start each of the last kind and without, two of the other. Not tried: another game, another engine, somebody wearing the headset.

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
with `quest1_games_waitv.h`. Wine makes the call through libc's `syscall()`, so nothing of Wine is changed. Until 2026-12-30 it
woke threads that waited for something else: 79,000 wake-ups a second in Budget Cuts' first level, 17 % of its main thread's time. They are now told apart by
address, and idle threads stay asleep (20.9 to 23.5 pictures a second there, with other changes for the test the same).

**Steam Audio's simulation.** Unity games with Steam Audio run the sound simulation (phonon.dll) on one of Wine's thread-pool threads, named
`wine_threadpool`: in Budget Cuts' lobby it took 81 to 85 % of a core. With `QUEST1_SNDSIM=1` in a game's launch options, `q1-proton` starts
`q1-sndsim` (`src/steamgames/q1_sndsim.c`) beside it and gives it `QUEST1_SNDSIM_PID`, its own pid, in the game's environment (Steam's
container reparents the game under `steam`, so the game is not a child of Proton's process). Without it the game is left alone: the helper
stops a thread with ptrace, and an online game with an anti-cheat is no place to find out what that does. The helper waits for a
`wine_threadpool` thread over 45 % of a core for 2 s, samples it 8 times 60 ms apart, and when 4 or more samples are inside our aligned copy
of `phonon.dll` ("The game's code" below; the inode is in the copy's name: `80a-1e00cf-...`), it pauses that thread with ptrace for 380 ms of every 400. Before it
holds the thread, it looks at where the thread itself is (its own pc): only inside FEX's translated code, a cached copy or its JIT area
(`[anon:FEXMemJIT]`). Elsewhere - in Wine's heap, FEX's runtime or a library's mutex - it could hold a lock that the thread drawing, and the
one mixing the sound, wait for. There it is let go for 1 ms and looked at again, up to 20 times, then runs on to the next turn. Budget Cuts'
lobby: 22.1-23.1 to 25.9-26.5 pictures a second with the same pacing done by hand, and 22.4 to 24.2 with q1-sndsim beside the game through
the tool (2026-12-28, the second after a restart with memory tight); the thread from 80 % of a core to 3-4 %. The longest time between two
pictures with and without the helper has not been measured yet (the owner asked for it before it is on by default). `QUEST1_SNDSIM_ON` and
`QUEST1_SNDSIM_OFF` (ms) change how long it runs and rests. It writes what it found to `~/.cache/quest1/q1-sndsim.log` and ends with the game.

**The game's code.** Wine maps a piece of a .dll from its file only if the piece starts at a multiple of 4 KB there. Microsoft's linker uses 512
bytes, so Wine reads the code into the process's own memory, which can only be compressed or swapped. `quest1_games_pe.h` answers such a
read (256 KB or more) with a mapping of an aligned copy, made once in `~/.cache/quest1/pe`: the kernel can drop those pages and read them again. At most
1 GB of copies, none with less than 1 GB free on the disk, and the plain read if anything fails. `QUEST1_PE_MAP=0` switches it off. `q1-sndsim` needs it:
it knows the module by the copy's name.

**The wait for controllers.** Wine's controller driver waits in SDL, which without a window looks for events and sleeps 1 ms, over and over: 1117
wake-ups a second, 5.6 % of a core beside Sopwith VR (2026-12-27). `quest1_games_sdl.h` makes such a sleep of SDL's own 4 ms. A VR game's
controllers come through SteamVR, not this way.

**The flat window.** A VR game also draws its window on the desktop, a copy and a swap chain (28 MB) for each picture, and here nobody sees it.
`quest1.patch` leaves that out from 120 frames after the game's first picture to SteamVR, and draws it again when those stop
(`d3d11.hideWindowInVr = False` in `DXVK_CONFIG` for as before). It also gives back what loading left: empty memory chunks, command and
descriptor pools, once no memory was asked for in 240 frames. Both together, Budget Cuts' lobby at 800x890, nobody wearing the headset: 25.4 to 27.7-28.4
pictures a second, each in a start of its own (2026-12-29); how much each of the two gives was not measured.

**The disk service.** Wine asks udisks2 for its whole list about four times a second for as long as a game runs, 13 to 35 % of a core of ours
(Budget Cuts, 2026-12-29). `q1-proton` gives the game no system bus, so it does not ask; it is not told of drives that are plugged in either.
`QUEST1_SYSTEM_BUS=1` in the launch options gives it back.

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

## Beat Saber: no OpenXR runtime (2026-12-31)

A Windows OpenXR game's calls go `openxr_loader.dll` → `wineopenxr` → the native Khronos loader inside Steam's container. That
container has no `active_runtime.json`, and `PROTON_VR_RUNTIME` only names Proton's OpenVR path, so `xrCreateInstance`
failed with `XR_ERROR_RUNTIME_UNAVAILABLE` and Beat Saber sat running without VR. `q1-proton` now points `XR_RUNTIME_JSON`
at SteamVR's `steamxr_linuxarm64.json` (through `in_container()`, `/run/host/opt/steamvr/...` inside pressure-vessel),
still overridable from a game's launch options. Measured on the headset 2026-12-31: Beat Saber's `Player.log` reached `XR_SESSION_STATE_VISIBLE` with no `XR_ERROR_RUNTIME_UNAVAILABLE`.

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

## Starting: Wine ran twice for each start (2026-12-30)

Between Steam's command and the first line of a PC game's own program there are 29 to 38 s. A list of every process of a start (panels off, a small program of ours in Terraria's place):

| from, to (s) | |
| --- | --- |
| 1.5 to 18.3 | `iscriptevaluator.exe legacycompat\evaluatorscript_105600.vdf`: Steam's container (6 s), then Wine from its start to its end (11 s) |
| 18.3 to 20.4 | Steam |
| 20.4 to 24.8 | the container again, for the game |
| 24.8 to 31 | Proton's script, Wine, its desktop; then the program |

The first is the game's install script (`installscript.vdf`): a few registry values, and Microsoft's .NET and XNA if a registry key says that they are not there. On Windows Steam does it at the installation; with Proton it does it
before every start, and there is nothing left to do from the second one on. `q1-proton` notes each time that it went to its end, in the game's `compatdata` folder, and after two with the same script and the same Proton it ends at once
(`script_done`). A changed script, another version of Proton or a new prefix begin anew. The container's start stays: Steam starts our tool inside it. A game without an install script had none of this.

## Starting: a 32-bit game's translated code is thrown away at each start, and keeping it did not help (2026-12-30)

FEX has a cache on disk since 2609: each block of x86 code that it translated, with the hash of the code it came from (128 bits, checked again before the block is used). It works in Wine for
32-bit (`libwow64fex.dll`) and 64-bit programs (`libarm64ecfex.dll`), and for Linux programs, and Proton 11.0-3 (FEX 2610, 14c92681) switches it on by itself (`FEX_DISKCACHE=1` in its `proton`
script). It is kept in Steam's folder for the game: `steamapps/shadercache/<app>/fex-emu/DiskCache/<machine>/RWCacheDB_<program>.foz`, 1 GiB at most for each kind of program.

**The fault.** As FEX starts it removes each `<machine>` folder that is not its own, taken for an older FEX's (`PruneStaleEntries`, `FEXCore/Source/Interface/Core/DiskCache.cpp`). The folder's name is a hash of what the CPU
can do, and up to FEX 2611 that includes AVX, which a 64-bit program is given and a 32-bit one is not (`Source/Windows/Common/CPUFeatures.cpp`). So each kind removes the other's. Proton starts every game with its `steam.exe`, which
for arm64 is a 64-bit program under FEX: **a 32-bit game's cache was removed at each start, just before the game**, and written again. 64-bit games keep theirs, unless a 32-bit program runs with them.
FEX repaired it in 2612 (36aec0d54, "DiskCache: Moves SVE/AVX from HostFeatureHash to ProcessHash"); Proton Experimental has that, the released Proton 11.0-3 not.

**What was tried** (branch `perf/pc-game-start`, not taken). `q1-proton` set `FEX_DISKCACHEPRUNESTALEENTRIES=0`, so nothing was removed as a program started, and did the cleaning itself, once for each version of Proton.

**On the headset: nothing gained, and a cache that grows.** Terraria, panels off, the first 100 s of its main thread (`tools/headset-dev/fexstats.py`), one start as installed and then two with the cache kept:

| | as installed | kept, first | kept, second |
| --- | --- | --- | --- |
| seconds that the thread translated | 33.1 | 35.4 | 34.6 |
| of them, looking into the cache | 3.0 | 12.8 | 12.9 |
| blocks translated / taken from the cache | 79,366 / 51,514 | 46,255 / 80,806 | 44,489 / 81,459 |
| the cache's largest file before the start | 353 MB | 479 MB | 828 MB |

A block that is found costs about as much as it saves in a cache of that size, on this storage, and some 45,000 blocks are translated anew each time whatever is kept: .NET writes them again and again. FEX's removal also
keeps the cache small, which was 1.1 GB for this one game after the third start. When its menu came was not seen (the bench's picture of the screen stayed black); only the translating was measured. A game of native 32-bit code, without .NET, was not tried.

**Measured on a PC only**, in an emulated arm64 (qemu-user) with GE-Proton11-8, which has the very same FEX (14c92681). The counts hold for the headset, the times say nothing about it:

| | first start | second | third |
| --- | --- | --- | --- |
| a 32-bit program through Proton's script, FEX's default: blocks translated / taken from the cache | 869 / 1 | 869 / 1 | 869 / 1 |
| the same, `FEX_DISKCACHEPRUNESTALEENTRIES=0` | 869 / 1 | 0 / 870 | 0 / 870 |
| a 32-bit .NET program on Wine's Mono, as Terraria is one, started without `steam.exe`, option at 0 | 9533 / 4385 | 2492 / 10984 | 3 / 13887 |
| ... seconds of the emulator's that the program ran, translating among them | 16.0, 11.6 | 10.9, 4.3 | 7.5, 1.5 |

In the last case the code that Mono makes as it runs is found again too. Its cache took 48 MB. In the first two rows the program stood still before its own code (no Steam there; not looked into): what is counted is Wine's part of a start.

"Half of the main thread is in FEX's code" is the game's own code running, translated, as well as the translating: `tools/headset-dev/fexstats.py` tells them apart (start it, then the game). The emulator's storage was the PC's, and its cache was 48 MB: the table above did not show what looking into a large one costs.

**Settings that were looked at and left** (read in FEX 2610, not measured):

| | Proton 11.0-3 | why it stays |
| --- | --- | --- |
| `Multiblock`, `MaxInst` | on, 500 | smaller blocks are translated sooner and run slower for as long as the game does; with the cache there is less to gain. FEX's shortcut for Unity's Mono needs both as they are |
| `TSOEnabled` | on, half barriers; off for vectors and memcpy | above: a game with threads can go wrong without it |
| `SMCChecks` | `mtrack` | `none` runs old code when a game changes its own, `full` checks each block at each run |
| `X87ReducedPrecision` | on | already the fast way |
| `DisableL2Cache`, `DynamicL1Cache` | on | they save memory, and memory is what is short here |
| `DiskCacheMemorySize` | 0 | a second copy of the cache in memory |

FEX's shortcut for Mono's changes to its own code (`MonoHacks`) knows `mono-2.0-bdwgc.dll` and `mono.dll`, Unity's, not Wine's `libmono-2.0-x86.dll`, in FEX's present source too: in the .NET program above, 2,900 writes into code were each a
fault (0.5 s of 7.5). No setting changes that.

Around FEX, Proton's script does this at each start: it takes away and makes again the links of its fonts, copies Steam's few libraries, and reads the prefix's version; the rest is skipped while Proton and the prefix are the same. Read, not
timed, and nothing there looks worth a change.

## Not for this GPU

- **Direct3D 12:** vkd3d-proton needs Vulkan 1.3 and descriptors that can be updated after binding, which do not work here ([vulkan13.md](vulkan13.md)). Most
  Unity and Unreal games have a Direct3D 11 mode: `-force-d3d11`, `-dx11`.
- **Geometry shaders and stream output:** the driver has none.
- **Large games:** memory. Hand Lab leaves about 200 MB available while it loads its first level, and stands still.

## Mods and anti-cheat (2027-01-01)

Steam's compatibility list has two entries that are the same but for one thing:

- **Proton with DXVK-Sarek (anti-cheat friendly)**, what a game gets unless another is chosen: `fixes.tree`'s settings, no mod.
- **Proton with DXVK-Sarek (with mods)**: also the `mod:` lines, by `QUEST1_MODS=1`. The mod is code inside the game.

"Friendly" means that the mod and `q1-sndsim` are left out. The Vulkan layer, `libquest1_games` and DXVK-Sarek are still there, and no
game with an anti-cheat has been tried. In the image nothing loads the mod yet. What does later must load it only when `QUEST1_MOD_ON`
is set.

## A game that stays paused (2027-01-01)

A Unity game with Valve's plugin stops its clock when SteamVR's dashboard opens. One that misses the dashboard closing stays black and
paused. `QUEST1_VR_FOCUS=1` in the game's launch options has `libquest1_games` tell it (`quest1_games_focus.h`). Off unless asked for.
Aperture Hand Lab was black and paused in most starts, and in none of 20 with it (test build, 2026-12).
