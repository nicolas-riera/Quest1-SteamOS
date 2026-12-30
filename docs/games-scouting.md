# Games on the headset itself: scouting x86 (FEX, Proton) and Android (Lepton)

2026-12-23, for whoever picks up [#69](https://github.com/nicolas-riera/Quest1-SteamOS/issues/69) (x86 games) and
[#94](https://github.com/nicolas-riera/Quest1-SteamOS/issues/94) (Android games), both planned for after the first release.
**Nothing here ran on the headset.** What came after, with the steps on the headset: [lepton-prep.md](lepton-prep.md) (2026-12-24;
it corrects two things here: the FUSE change as tried was a way to root, and Lepton needs more than a container that starts). Each fact is marked:

- **[P] proven**: run on the PC, in QEMU, on the headset's kernel source with our patches ("How it was tried", at the end);
- **[R] read**: in a source, a configuration, a recorded file of the headset or a public project's notes;
- **[G] guessed**: to be checked first.

## In short

| | Feasible? | What stands in the way |
| --- | --- | --- |
| Windows games (Proton) | **Yes for the CPU side: x86-64 and i386 Windows programs already run on the headset's kernel as it is [P].** | The GPU: Direct3D needs the DXVK-Sarek fork instead of Valve's DXVK, the Adreno 540 has no BC textures and no geometry shaders, and Proton's container must be given our Vulkan stack. |
| x86 Linux games (FEX's Linux side) | Yes with three small kernel additions [P], but after Windows games: more work, fewer games. | Also an x86 graphics driver: Mesa's Turnip has no 5xx support, so FEX's Vulkan "thunks" to our own library. |
| Android games (Lepton) | **The container side, yes: Android 11 starts on the headset's kernel [P], and so do rootless podman, its network and binder with one small kernel patch and two options off [P].** The Quest 2 port runs Open Brush at 72 fps on Linux 4.19 [R]. | The GPU inside the container (Lepton expects Turnip; here Meta's Android 10 driver under Android 11), then SteamVR's Android client on it, then memory. |

Memory decides which titles, more than anything above: with the dashboard hidden, 1.08-1.23 GB are available
([performance.md](performance.md), 2026-12-21).

## 2026-12-26: FEX, Wine, the translation layers, and what they can gain

Desk notes for [#69](https://github.com/nicolas-riera/Quest1-SteamOS/issues/69). The headset was not on USB: nothing
of Proton, FEX or a PC game was timed in this pass. Marks as above. The only Proton game recorded on the device is
The WereCleaner (Proton 11.0 ARM64): it launched, drew nothing, and quit ([performance.md](performance.md),
2026-12-25) [R]. Why is not known. "Balatro at 4 fps" is a report, not a measurement from this tree.

### The stack

A Windows Steam game on this port is Proton ARM64, as on the Steam Frame: Wine is native ARM64, and FEX translates
only the game's x86 code (`libarm64ecfex.dll`, `libwow64fex.dll`) [R]. Linux x86 games need FEX's Linux side and
the three kernel additions of the table below.

On Proton, FEX's OpenGL and Vulkan thunks matter little: Wine's graphics DLLs are already ARM64 [R]. Thunks matter
for Linux x86 games, and only if the host library is on the GPU.

Wine is already the right shape. What still costs:

| Item | State | What to do |
| --- | --- | --- |
| CPU features | No `HWCAP_CPUID`. FEX assumes no AES, CRC32, SHA. The Kryo has CRC and crypto [R] | ID register reads: written, off by default (2026-12-30, below) |
| Atomics | Valve/Armada Proton is `armv8.2-a`. LSE traps ~140 ns each [R] | rebuild Proton and FEX for `armv8-a` |
| Sync | No ntsync, no `futex_waitv`. Scout: server-side synchronization [P] | `futex_waitv` later, only if a profile shows the server |
| Ruby | `_isatty` lacks x86 code in ARM64EC Wine [R] | the Quest 2 port's fix, in a Proton we build |
| WineD3D | Direct3D through OpenGL | host GL is llvmpipe. No way out |

**2026-12-27:** the Direct3D 8 to 11 row below is built and measured: [pc-games.md](pc-games.md).

### Translation layers

| Game API | Layer that can work here | Status |
| --- | --- | --- |
| Direct3D 8-11 | DXVK-Sarek, Vulkan 1.1 | The path. Valve's DXVK wants 1.3, geometry shaders, BC, `multiViewport` [R] |
| Direct3D 12 | VKD3D-Proton | Impossible on this GPU [R] |
| Vulkan | Wine's `winevulkan` to our `libvulkan.so.1` | Best case, once the container sees the GPU. Most 3D titles still need BC [R] |
| OpenGL | Wine to host GL | Host GL is llvmpipe. Zink did not start [R] |

The Vulkan 1.3 layer does not unlock DXVK 2.x: that still wants geometry shaders, BC, `multiViewport` and buffer
device address ([vulkan13.md](vulkan13.md)) [R]. Sarek's limits are BC and geometry shaders.

BC: `textureCompressionBC` is false; ETC2 and ASTC are true [R]. Sarek reports BC as unsupported and does not
decode. Decode to ETC2 in our Vulkan library. RGBA8 decode is 4-8 times the memory and does not fit in 4 GB [R].

OpenGL on `:1` is llvmpipe. Chromium already draws through ANGLE on Vulkan. A Wine OpenGL path through ANGLE, or a
real host GL, is the generic GL fix [G]. Until then Love2D, many 2D titles, and WineD3D stay on the CPU.

Steam's container must still see `/opt/hybris`, `/system`, `/vendor`, `/apex` and our `libvulkan.so.1`. Chromium's
Flatpak already solved the same three problems (`src/bionictls/bionicprops.c`) [R].

### Balatro, as a report

Balatro is Love2D: LuaJIT and OpenGL [R]. Two costs stack [G]:

1. Host OpenGL is llvmpipe. VLC's OpenGL output was 250 % of a core for 1080p60 ([streaming.md](streaming.md)).
2. LuaJIT writes x86 machine code at runtime. FEX then translates that generated code (`mtrack`). A related
   emulator reported Balatro at 2 fps until it ran a native LuaJIT, then 30 fps [R, that project's notes].

DXVK does not help: Balatro is not Direct3D. FEX presets, `SMCChecks=full`, or more affinity will not make a
Love2D game on llvmpipe smooth. Confirm on the headset: Proton or Linux FEX, `GL_RENDERER`, the Love2D process's
CPU, and whether SteamVR is up.

### FEX in general

Yes, FEX still has CPU headroom here. Many games will then hit the GPU, OpenGL, or 4 GB of RAM [G].

Worth doing: Proton and FEX built for `armv8-a`; ID register reads; a current FEX with Vector and Memcpy TSO off
(FEX 2406 defaults) [R]; Vulkan thunks once our library is in the container; CPU placement; a JIT cache that fits
in RAM.

Leave TSO fully off only as a per-game experiment: FEX says that is incorrect emulation [R]. `SMCChecks=full` is
slower.

### Expected gains

No Proton title has been timed while playing on this headset. Most of the work above is about drawing at all.

| Change | If the game already draws | If it does not |
| --- | --- | --- |
| GPU in the container, DXVK-Sarek, window present | Little, if it already reached the Adreno | 0 to playable, for D3D 8-11 the GPU can draw [G] |
| GPU OpenGL | Large, if the game is on llvmpipe | GL games leave the CPU path [G] |
| BC to ETC2 | Textures fit | Most 3D catalogues look right and fit in 4 GB [G] |
| `armv8-a` Proton/FEX | A fraction of a core to more, unmeasured for a game | Nothing, if the GPU path is missing |
| ID registers | Small, except crypto-heavy code [G] | Same |
| Wine sync | Only if a profile shows the wineserver | Same |
| Vulkan 1.3 layer | None for Sarek | None for DXVK 2 or D3D12 [R] |

Anchors already measured here: LSE `ldaddal` ~140 ns, idle SteamVR ~100,000 traps a second (~0.08 of a core)
([performance.md](performance.md)); Chromium on llvmpipe vs the Adreno, 25 vs 60 fps ([steam-gpu.md](steam-gpu.md));
QuakeQuest at 71 fps once Monado composited it ([quest-games.md](quest-games.md)). An `armv8-a` rebuild's fps gain
is unknown until `lse_emul` is counted around a real game. If a title traps at SteamVR's idle rate, the save is on
the order of a tenth of a core [G].

Guesses, until a title is profiled, and only if the game fits in memory: a light 2D D3D9 game with uncompressed
textures can be playable after Sarek and the container bind; OpenGL 2D stays poor until host GL is on the GPU;
3D D3D with BC waits on ETC2; D3D12 and geometry shaders stay out. A well-built stack will not make this Adreno
540 and 4 GB behave like a Steam Frame.

Order still standing: the plan of "#69" below. First number worth collecting: a D3D9 triangle, then one small 2D
title: fps, `lse_emul` count, FEX thread CPU, GPU busy, `/proc/meminfo`.

## 2026-12-26: ID register reads and MAP_FIXED_NOREPLACE, as a test kernel

The two kernel changes the table below calls small and safe are now patches, kept off the release the way Lepton's
are: `Q1_FEX=1 tools/build-boot.sh kernel ...` ([#69](https://github.com/nicolas-riera/Quest1-SteamOS/issues/69)).
They apply on Meta's tree after 4.4.302 and our patches. The headset was not on USB: nothing of this has run on the
Kryo. `openat2` stays out: the scout marked it risky. (Both files were rewritten since: "2026-12-30" below.)

- **ID registers** (`kernel/cpuid_emul.c`, `kernel/cpuid-emul.patch`): an EL0 `MRS` of MIDR, MPIDR, REVIDR or an
  `ID_*` register returns the CPU's value and skips the instruction. `HWCAP_CPUID` is set, so Wine will try the
  reads. `ID_AA64ISAR0.Atomic` is cleared: LSE is emulated (`kernel/lse_emul.c`) and must not look real.
- **`MAP_FIXED_NOREPLACE`** (`kernel/mmap-fixed-noreplace.patch`): `mmap` at the given address, or `-EEXIST` if
  that range is already mapped. The overlap check is `find_vma_intersection`.

`tests/test_fex_kernel.py` checks that a release build applies neither, that the patches still say those things, and
that each hunk's line counts match its header.

**In QEMU the same evening** (`Q1_FEX=1 tools/build-boot.sh vm`, a Cortex-A72 and an A76; `tools/vm/fexcheck.c`):

- As first written, no program started: init ended on SIGILL. Below Armv8.4 the CPU reports an EL0 read of these registers as an undefined
  instruction, and the patch waited for it among the trapped system registers (`do_sysinstr`). With `HWCAP_CPUID` announced, glibc makes such a read
  in every program, before `main`. It is an undef hook now, as in Linux 4.11.
- The registers read as they should, a reserved one as 0; `SCTLR_EL1` and a write are still SIGILL. `Atomic` is 0 on a CPU that has it, and
  `/proc/cpuinfo` has `cpuid`.
- `MAP_FIXED_NOREPLACE` on a taken range, on its end and across its beginning: `EEXIST`, and what was there stays. On a free one: that address.
  Past the 39 bits: `ENOMEM`, which is what FEX looks for.

Not known: the Kryo itself, FEX and Proton.

## 2026-12-27: FEX on the headset

The three kernel gaps were measured on the live headset (Linux 4.4.302, FEX 2612.1, Steam Frame RootFS at
`/userdata/fex/ArchLinux`). Without a RootFS, FEX exits 248. With the RootFS and no workarounds it dies of SIGILL:
`GetHostVABits()` probes with `MAP_FIXED_NOREPLACE`, 4.4 ignores the flag and maps elsewhere, FEX believes a 57-bit
VA, the 48-bit steal fails, and `ForcedAssert` is `hlt #1`. An `LD_PRELOAD` that honours NOREPLACE and emulates the
ID-register MRS lets FEX start; guest `/bin/uname` then fails to load `libc.so.6` because `openat2(RESOLVE_IN_ROOT)`
is ENOSYS and FEX 2612 only falls back on EXDEV. With a third preload that emulates that subset, guest
`uname -m` prints `x86_64` and `bash -c` runs. The test kernel therefore also carries `kernel/openat2.patch`.
Other `openat2` resolve bits return EINVAL, so a probe does not take the subset for the full call. Unknown flag bits, a mode outside `07777`, and a nonzero mode without `O_CREAT` or `O_TMPFILE` return EINVAL as well, which is what the real call does and `openat` does not.

The first RAM boot of that kernel still left guest `uname` at exit 127 (`libc.so.6`). Isolated `openat2`
with an `O_RDONLY` directory fd succeeded; the same call with FEX's `O_PATH|O_DIRECTORY` RootFS fd
returned EBADF. 4.4 `fdget()` rejects `FMODE_PATH`; `path_init` uses `fdget_raw`. `openat2.patch`
takes the dirfd with `fdget_raw`.

After that kernel was RAM-booted (`#2`, 2026-12-27 01:34), Steam launched VVVVVV (AppId 70300) through
FEX-Emu and Steam Linux Runtime sniper. The guest is the x86-64 `VVVVVV` binary; FEX stayed up
(PID alive at 1 min 50 s, ~140 % CPU, RSS ~620 MB) with guest `ld-linux-x86-64.so.2`, `libc.so.6` and
`libSDL2` mapped from the container. Alignment faults still print in dmesg. MemAvailable was ~600 MB
with Steam and SteamVR already running. The user later reported that VVVVVV runs.

The ID-register patch kept from upstream is the undef-hook form in `kernel/cpuid_emul.c`. The earlier
local `idreg_emul.c` waited in `do_sysinstr` and is not the one this tree builds.

STRAFE (AppId 442780) on that boot died in `dxgi.dll` until Proton's container was given `/system`,
`/vendor` and `/apex`, and `quest1_vkredirect` learned to open the Vulkan shim at `/run/host/usr/local/...`.
Valve's DXVK still wants Vulkan 1.3. ARM64X DXVK-Sarek loaded from a compatibility tool of its own, "Proton with DXVK-Sarek": the tool links Proton and replaces only the DXVK DLLs, so Steam can still replace Proton. A bind mount inside Proton's folder left that replacement failing with `EBUSY`. The first linker walked Proton recursively, and the shell function reused its loop variables: the walk left `__pycache__` and linked Proton's top level into it until the path was too long. The tool now makes only `files/lib/wine/dxvk` a real directory, copies the `proton` script, and symlinks the rest. Nothing in the repository installs Sarek; without those DLLs the tool is not made. A Windows game uses it only when Steam is set to run that game with the tool. Steam starts whatever the tool does (2026-12-27): it ran in an `ExecStartPre` without `-`, so a failed copy (disk full, a read error) would have kept Steam from starting. Its status is now ignored, `timeout` ends it after 30 s (systemd's start limit fails a unit even with `-`), and a failed run removes `compatibilitytool.vdf`, prints one line in the journal and is tried again at the next start. Checked by unit tests only, not on the headset.
Sarek was then taught to remap missing 16-bit colour formats and to decode BC textures on upload.
The Vulkan shim offers `VK_KHR_map_memory2` and `VK_EXT_map_memory_placed` only to a process with
`WINEPREFIX`, which Proton sets. SteamVR, Steam's ANGLE and Encore keep the driver's list, and their
`vkAllocateMemory` is not walked. A placed unmap moves the pages back with `MREMAP_FIXED` alone:
`munmap` first left a hole another thread could map. Steam's start links the FEX RootFS only when
`/userdata/fex/ArchLinux` exists; without that folder the old `&&` ended the unit and Steam did not start.
After that, STRAFE created a D3D11 device and a 1280x720 window. RSS climbed toward 787 MB and
MemAvailable fell to about 250 MB, so the process was stopped. The BC decode lives in that local
Sarek build, not in this repository.

## 2026-12-28: FEX guest Vulkan on the Adreno

An x86 Linux guest reaches the Adreno only through FEX's Vulkan thunk and the host shim. The guest's own
`libvulkan` stays on llvmpipe. The manual launch that worked used the RootFS at `/userdata/fex/ArchLinux`,
`FEX_PORTABLE=1`, the Steam FEX thunk directories, and a per-run config with the Vulkan thunk on.
`fex-compat-tool` turns that thunk on when `STEAM_COMPAT_FEX_CONFIG` contains `ThunksDB_Vulkan:1`, and it
deletes `LD_PRELOAD` before starting FEX. Steam sets that variable itself when a game starts. On
2026-12-28 the compatibility log recorded `STEAM_COMPAT_FEX_CONFIG =` with an empty value, which
replaced the session export. The FEX wrapper sets `ThunksDB_Vulkan:1` when the value is empty.

With the shim and `QUEST1_VKSHIM_LAYER=none`, guest `vulkaninfo` loaded the Adreno driver and then aborted in
bionic `__stack_chk_fail`. FEX was running host code on a copy of the thread pointer, and the driver's
`calloc` updated the bionic stack guard on that copy. `src/fextls` restores the glibc thread pointer around
`malloc`, `calloc`, `realloc`, `free` and `posix_memalign` in a FEX process, including the copies in the
Android libraries libhybris maps. The copy of the thread pointer is left in place across those allocator
calls, so a bionic frame still sees the stack guard it saved. `libquest1_fextls.so` is the `LD_AUDIT`
library, because the helper keeps `LD_AUDIT` and deletes `LD_PRELOAD`. Steam's session does not export
`LD_AUDIT`: that would map the auditor into Steam, the web helpers and Encore. `steam-q1` keeps Valve's
`fex-compat-tool` beside a wrapper, and the wrapper sets `LD_AUDIT` only when that helper starts. Each
thread keeps its own TLS copy and side stack, so a game with more than 16 Vulkan threads is not ended by
the 17th (how they are given back: 2026-12-30, below). On 2026-12-28 the same guest
`vulkaninfo`, with that library and a side copy of the shim, exited 0 and reported Adreno (TM) 540,
Vulkan 1.1.128. The live shim was left in place. Later on 2026-12-28 the session script, the FEX
wrapper and that library were installed, and Steam was restarted. Steam itself had no `LD_AUDIT`.
The menus were unchanged, an Encore game started, and VVVVVV started from Steam. A Steam launch of
Terraria then drew, and that launch took about 2 minutes. The game was still slow. The live shim
stayed the installed copy. That launch had an empty `STEAM_COMPAT_FEX_CONFIG`, and the guest mapped
llvmpipe. After the wrapper set `ThunksDB_Vulkan:1` on an empty value, a Steam launch mapped
`libvulkan-host.so`. The same launch still mapped guest `libGL` and the llvmpipe shader cache, and
it did not map the Adreno driver. A later Steam launch asked Terraria for the Vulkan driver with
`FNA3D_FORCE_DRIVER=SDLGPU` and `SDL_GPU_DRIVER=vulkan`. FEX loaded the Vulkan host thunk and the
TLS library, then opened `/run/host/usr/lib/libvulkan.so.1.4.328`. The game exited with
`SDL_HINT_GPU_DRIVER vulkan unsupported`. Inside the Soldier container `/usr/local` is hidden, and
pressure-vessel's aarch64 `libvulkan.so.1` override points at that system loader. A container
`dlopen` with the shim directory on `LD_LIBRARY_PATH` still opened the override. The audit library
redirects a FEX `libvulkan.so.1` search to the Quest shim. The same search sends
`libwayland-server.so.0` and `libwayland-egl.so.1` to the host libraries, because Soldier's
override directories carry the container copies. Reading `/proc/self/maps` on every Vulkan
entry kept the Terraria thread in that read. The mapping is now read once and reused while the
thread pointer stays inside it. A present thread also does one allocation before it waits, so a
thread started from a Vulkan call does not exit before FEX's allocator has set it up.
After that, a Steam launch of Terraria mapped the Quest shim, the Vulkan thunk and
`vulkan.msm8998`, and opened a window. Captures of that window were opaque black. The watches
stopped when available memory fell, before the window had stayed up for a minute. The picture
is not finished.

The Adreno driver also lists `VK_EXT_debug_utils` and then fails `vkCreateInstance` when a client enables it.
The SteamVR layer already dropped that name. The shim now drops it too, and leaves it out of the instance
extension list, so a client that does not load the layer can still create an instance.

`FEX_MULTIBLOCK=0` stays a per-game setting. Terraria spun in FEX while multiblock was on and mapped its
window only after it was off. Steam's helper already copies `STEAM_FEX_MULTIBLOCK` into that game's config.
The default stays on.

### 2026-12-30: ended threads, functions looked up while a game runs, an updated FEX tool

A review of the above found three faults, off the headset: the library's arm64 code under `qemu-aarch64` with glibc 2.42, on a
stand-in for libhybris (`tests/test_fextls_audit.py`), and the session script's own lines in a temporary folder. Not checked on the
headset yet.

- **The destructor never ran.** An audit library has a libc of its own. Its `pthread_key_create` gives numbers that the program's
  libc gives too, and both keep the values in the same place of the thread: the library's key was the program's first key, whose value
  became our record and whose destructor got it. 400 ended threads kept 121 MB (a 256 KB stack each). There is no key any more. A thread
  finds its record in a TLS variable of the library, without a system call, and a thread that needs a record first takes back what ended
  threads left (`tgkill` says which): it also covers the threads that FEX ends with a bare `exit`. The present thread's first
  allocation may have hidden the same fault; it stays until FEX on the headset says that it can go.
- **A function that one thread looked up could end another thread** that was calling one: the block of stubs lost its execute right for
  each new function. All the stubs are now written before the first is given out, and read their function from a data page.
- **After an update of FEX by Steam, the next start of Steam went back to the script of the first day**, saved once and for all.
  Valve's script is now saved again whenever the one in place is not our wrapper, beside and then moved.

### 2026-12-30: every thread has the fix, and what the driver keeps for it

The same review left three faults open. They are fixed, off the headset, and this time against the real thing: Holo's root in a
folder on a PC, our libhybris, the shim of this tree and Meta's libraries out of the public OTA, under `qemu-aarch64`, with a program
named `FEX` whose allocator changes its thread-local variables. There is no GPU there, so `vkCreateInstance` answers "initialization
failed"; everything before it runs.

| | Without the library | The library before | Now |
| --- | --- | --- | --- |
| Main thread: the driver loaded, its extensions, an instance asked for | `stack corruption detected`, as on the headset on 2026-12-27 | runs | runs |
| The same from a thread with the default stack (8 MB) | - | **`stack corruption detected`** | runs, 3 threads of 3 |

- **What is copied has a known size**: `struct pthread` and the static TLS, 1824 and 2080 bytes with that program, for any stack. It was
  the whole mapping around the thread pointer, at each Vulkan call, and nothing above 1 MB: the shim's present thread went without. A
  neighbour of that mapping that went away ended the next call; no bounds are kept any more, and `/proc/self/maps` is not read for it.
- **What the driver keeps for a thread stays.** `libgsl`, `libllvm-glnext`, `libcutils` and `libc++` (the driver's own thread-local
  variables) all use `pthread_setspecific`, by their import tables. Its values lie in the copy, which each call wrote over. The bytes that a
  call changed now go back to the thread's own block; `errno` with them.
- **A key's destructor and the threads that the driver starts** (`libgsl` and the driver import `pthread_create`) are Android code that
  glibc calls: they go through a stub like the driver's functions. `memalign`, which `libgsl` uses, runs on glibc's pointer like `malloc`.
- **Bionic's own area** (`bionic_tls`) is there for each thread. libbionictls gives it from its `pthread_create`, which FEX's threads never use.
- Two threads that bind an allocator at the same instant each get theirs.
- A thread that has to go without the copy says so once: `quest1_fextls: no TLS copy for this thread`.

**On the headset, the same day** (kd00r's own version of this fix, 30cd9a10 of pull request 289, on the FEX kernel of 2026-12-27 14:47). They
measured:

- `pthread_self()` is 1824 bytes below the thread pointer, and a worker's mapping ends 3680 bytes after it: the layout above, on the real thing.
- The audit tests passed, with a thread on the default stack and a word kept from one call to the next. The library before failed both.
- 400 ended threads kept 256 KB, and 8256 KB when they were not taken back: the test's limit of 30000 KB let that pass. It is 2000 KB now.
- Terraria, started from Steam, mapped the shim, the Vulkan thunk and `vulkan.msm8998`, and opened a window of 1280x720 that was black: 57600
  pixels looked at, none above 8. Available memory went from about 1280 MB to 139 MB, and the game was stopped.
- Steam, SteamVR and Monado stayed active. Kingspray then started, logged Adreno 540 and submitted frames.

**Two versions, one kept.** Theirs made the copy once, from 8 KB below the pthread to the end of the mapping, and never touched it again. The
tests of both, on both libraries, in the emulator:

| | Copied once and kept | What a call changed goes back |
| --- | --- | --- |
| Meta's real driver, from the main thread and three with an 8 MB stack | runs | runs |
| A thread with the default stack; a value of the driver's at its next call; the stack guard while `malloc` runs; an open that fails, first from inside `dlopen` | right | right |
| A stack with other memory mapped right above it (seen with glibc 2.42: 1 MB more in the same mapping) | no copy above 64 KB | right: glibc's own size, nothing to look up |
| A thread that the driver starts; `memalign` | the guard changes | right |
| The driver's values at the thread's end | their destructor never runs | it runs, on the copy |
| `errno` after a call; a variable of the program changed between two calls, or by a callback | that of the first call | right |

Only the kept version (the second) is in the library. It has not run on the headset yet.

**Terraria's black picture is probably the memory.** In the emulator the missing fix ends the program; it gives no black picture. With the
fix the picture was as black, while the memory ran out. The Windows version of the game, in Vulkan on Proton, does the same without any of this:
black, from 1260 to 120 MB, and then our memory guard ended it (2026-12-30).

**Valve's `fex-compat-tool`.** Our rule is that no file of Valve's is patched. The wrapper leaves the script's bytes alone but takes its
place in Steam's folder, which is against the rule in what it does. What is there now: it is only put where the x86 libraries are
(`/usr/share/guestos/fex-mesa`), which no released version puts there, and Valve's script goes back to its place when they are not. Steam's session
exports nothing of it any more. A way without it, read in Valve's sources but not proven (steam-runtime-tools 3d11181):

- `STEAM_COMPAT_EMULATOR` names an `emulator.json`, whose `environment` is set for the emulator alone: the right place for `LD_AUDIT`. A file
  of ours could name Valve's FEX. `PRESSURE_VESSEL_EMULATOR` goes before Steam's variable, **but it can't be set for the session**: the
  container then runs every game's command with the emulator, without a look at what it is ("Steam wouldn't have told us to use an emulator if
  not needed", `wrap-context.c`), Proton's arm64 games too. So it has to be set for one game, and the headset has to show first that
  Steam starts FEX that way and not by `fex-compat-tool`.
- `ThunksDB_Vulkan:1` can come from Steam's own setting of the game (`SpecifyCompatExperiment`), and the wrapper already leaves a value of Steam's alone.
- Without any audit library: the shim itself could switch the thread pointer around its calls. It is the only caller of libhybris there. The
  container's search for `libvulkan.so.1` would then still need another way to the shim.

## 2026-12-30: the three kernel changes, as Linux has them

For Linux games made for PCs ([#69](https://github.com/nicolas-riera/Quest1-SteamOS/issues/69)) without a boot image of their own. The versions above were
enough for FEX, not for every program of every headset: `openat2` said yes to a promise that it did not keep, and the ID registers showed what Linux
hides. **In every kernel now**: one line of `tools/build-boot.sh` decides, `FEX=${Q1_FEX-1}`; `Q1_FEX=1` and `Q1_FEX=` choose for one build. Marks as above.

### What each does now, and where Linux is still different

| | Now | Still different from Linux |
| --- | --- | --- |
| `openat2` (`kernel/openat2.patch`, 5.6) | The whole call: the five `RESOLVE_` bits, in the path lookup itself as in Linux. In a root: `..` and absolute links stay, `/proc`'s magic links end with `EXDEV`, a rename or a mount meanwhile with `EAGAIN` when the path has `..`, and a last look before the file is handed out. What is not known is refused: `EINVAL`, `E2BIG` | `RESOLVE_CACHED` (5.12) is refused with `EINVAL`, as by 5.6 to 5.11. The kernel's own flag `FMODE_NONOTIFY` is refused, 5.6 drops it in silence. A `..` that lands under a mount counts for `RESOLVE_NO_XDEV`, as since 5.7. 32-bit ARM programs still get `ENOSYS` |
| ID registers (`kernel/cpuid_emul.c`, 4.11) | One answer for all CPUs: what they have in common (`cpufeature.c` kept it already, `HWCAP` comes from it), and only what a `HWCAP` bit of this kernel announces. The rest reads as Linux's value for a hidden field, the 32-bit side's registers stay SIGILL. `HWCAP_CPUID` is set by the same function that makes the reads work | Half precision, SHA512, RDM and what came later are hidden: 4.4 has no `HWCAP` bit for them. The Kryo 280 (Armv8.0) has none of them [R]. `MIDR_EL1` is that of the CPU that the program is on, **in Linux too**. No `/sys/devices/system/cpu/cpu*/regs/identification/midr_el1` (4.8): FEX and Wine look there for the kind of each CPU, and do without [R] |
| `MAP_FIXED_NOREPLACE` (`kernel/mmap-fixed-noreplace.patch`, 4.17) | Unchanged. It had 4.19's fix already: 4.17 took a mapping away that began later in the range | Nothing found |

The one before was not only weak on paper: with a folder that moves in and out of the root, `RESOLVE_IN_ROOT` opened the file **outside** 83 times in 20,000 [P], and
`/proc/self/root/...` each time [P]. Its `EINVAL` for the other bits was a fault of its own: a program that knows only `ENOSYS` as "not there" fails instead of taking its other way.

### Tried in QEMU

`tools/vm/fexcheck.sh IMAGE.vm WORK [with|without]`, two minutes, on a Cortex-A57 (no atomics, as the Kryo) and an A76; part of `tools/vm/scenarios.sh`. Its own checks (`fexcheck.c`)
and Linux 6.1's own tests of `openat2` and `MAP_FIXED_NOREPLACE`, fetched [P]:

| Kernel | Own checks | Linux's `openat2_test` | `resolve_test` | `rename_attack_test` |
| --- | --- | --- | --- | --- |
| today's | "none here", as it should | | | |
| the test kernel of 2026-12-27 | 89 that fail | 7 of 116 fail | 61 of 88 fail | **1528 ways out in 40,000** |
| **this one** | **none fails** | **116 good** | **88 good** | **none in 80,000** |

- The same race with ours: 0 outside, 8791 `EAGAIN` in 20,000 (another CPU does nothing but rename). All mounts can be taken away after it, so no reference is lost.
- Two kinds of CPU: QEMU's machine has one, so a test kernel lets CPU 1 say that it has no AES and SHA2 (`tools/headset-dev/two-cpu-kinds.patch`). The old one showed both on every CPU, against `HWCAP`; now all CPUs
  say neither.
- `EAGAIN` reaches FEX too, which does not try again: it takes the headset's own file of that name, as it does for one that its x86 folder lacks [R]. It needs a rename anywhere on the system within the
  microseconds of a path with `..`, and is so on every Linux.
- The A76 found a fault in the first version of this day: half precision was shown, which `HWCAP` does not have here.
- Without `Q1_FEX` the source that is compiled is the same as before, line for line.

### What a program start costs

Traps for one start of a program of Holo's, counted in QEMU (`-d int`), with today's kernel and with this one. None of the others changed:

| | Undefined instructions before | With `HWCAP_CPUID` |
| --- | --- | --- |
| `true`, `bash -c true`, `git --version`, `python3 -c pass` | 0 | **1 each**: glibc's loader |
| `openssl version`, `curl --version` | 0 | **2**: OpenSSL makes one too |

A read takes about 290 instructions in the kernel, an emulated atomic 317, `getppid` 203; `true` from its start to its end 456,000, so **0.07 % more**. An `open` and `close` of a file takes 0.6 % more
instructions (the lookup asks for the new flags). **These are counts of an emulator, not the headset's times.** There an atomic's trap takes ~140 ns: a read could be some 200 to 500 ns [G], for each program once.

### What programs choose differently

From their sources, for the Kryo 280 (Qualcomm, parts 0x800 and 0x801 [R]) [R]:

| | Reads | Changes here |
| --- | --- | --- |
| glibc 2.31 to 2.42 | `MIDR_EL1`, once a program | nothing: its own `memcpy` and others are for ThunderX, Falkor (Qualcomm 0xc00), Oryon (0x001, 0x002), Kunpeng, eMAG, A64FX, Neoverse. The generic ones stay |
| OpenSSL 3.5, 3.6 | `MIDR_EL1` | nothing: only for Arm's A72, Neoverse, Apple, Ampere, Microsoft and Oryon. AES and SHA come from `HWCAP`, as before |
| FFmpeg up to 6.1 | `ISAR0`, `ISAR1` (6.1), for DotProd and I8MM | nothing: both read as "not there", which is so. From 7.0 it asks `HWCAP` |
| libatomic of GCC 15 | `ISAR1` | nothing: 0, no LRCPC3 |
| Abseil's CRC32 | `MIDR_EL1` | nothing: a CPU that it does not know |
| **Wine in Proton 11** | the `ID_AA64*` ones, only with `HWCAP_CPUID`, into the registry | **FEX's Windows side finds AES, CRC32 and SHA** and uses the CPU's instead of its own code. For Windows games this is the one gain |
| **FEX's Linux side** | all, without asking | starts at all, and has AES, CRC32 and SHA |

Among 2487 arm64 files of a Holo system on the PC (Steam and SteamVR are not among them), the ones above are those that hold such an instruction, with Go's and D's libraries. None calls `openat2` by a name or number that
the search knows. Container tools do (runc, crun, and libglnx in Valve's pressure-vessel [G]): the reason why it has to be the whole call.

### Can they be in every release's kernel?

| | |
| --- | --- |
| `MAP_FIXED_NOREPLACE` | **Yes.** Only calls with a flag that means nothing today |
| ID registers | **Yes, after a run of the whole system on the headset.** Each program makes a new kind of trap before `main`: if it failed on the Kryo, nothing would start. The boot image that is not flashed shows it in the first second |
| `openat2` | **Yes, after the same run.** The change is in the path lookup that each `open` takes; without the new flags it does what it did |

### On the headset

**Run on 2026-12-30**, started with `fastboot boot`: SteamOS, Steam and SteamVR start as always; `fexcheck` as root says "ALL AS IN LINUX", `ISAR0 11120`, 8 CPUs, no way out of a root in 20,000 renames and 20,000 mounts (from an ssh
session it has to be put into the root's cpuset first, or CPUs 0 to 3 are refused and it calls that wrong); Beat Saber 71.8 pictures a second, First Contact (32-bit) 66.8 to 72; nothing new in the kernel's log. Left: the log of a Windows game with Proton (step 5), a Linux game (step 6), a stream.

The steps, for another version: `fastboot boot` only, never a flash:

1. `Q1_FEX=1 tools/build-boot.sh kernel work ko-fex && tools/build-boot.sh image work ko-fex out/boot-fex.img`, then `fastboot boot out/boot-fex.img`. **Fails** if SteamOS does not start: every program reads `MIDR_EL1`.
   A restart brings the installed kernel back.
2. `aarch64-linux-gnu-gcc -static -O1 -o fexcheck tools/vm/fexcheck.c -lpthread`, copied and run as root. **Good:** "ALL AS IN LINUX", `ISAR0 11120` [G], 8 CPUs. **Not:** any "BAD line". It makes its mounts in a
   namespace of its own, and takes its two files at the root away.
3. `grep Features /proc/cpuinfo` ends with `cpuid`; `dmesg` has no "SANITY CHECK", "WARNING" or "undefined instruction" that the installed kernel does not have.
4. A start of Steam and SteamVR as always: times, the count in `/sys/module/lse_emul/parameters/count`, controllers and hands, a Quest game of 64 and one of 32 bits, a stream. Nothing may differ.
5. A Windows game with Proton 11: its log has no "Skipping ID register population".
6. A Linux game (VVVVVV, 70300) with FEX's root file system.
## #69: x86 games

### Two ways, only one worth starting with

On the Steam Frame a Windows game does **not** go through FEX's Linux emulator. Valve's Proton for arm64 is an arm64 program: Wine is
native, and only the game's own code is translated, by FEX built as two Windows libraries (`libarm64ecfex.dll` for x86-64,
`libwow64fex.dll` for i386) [R: Proton's `Makefile.in`, branch `proton_11.0`]. So there is no x86 root file system, no 32-bit ARM
code, and Vulkan is called by native arm64 code: our own library can serve it. The Quest 2 port runs OneShot that way
([its docs/PROTON.md](https://github.com/URFAVF3MBOY/quest2-steamos/blob/main/docs/PROTON.md)) [R].

x86 **Linux** games do need FEX's Linux side (`FEXInterpreter`), an x86 root file system and an x86 graphics driver.

### Requirements

| Requirement | State on this headset | Evidence | Fix and size |
| --- | --- | --- | --- |
| **Proton: kernel** | **Enough as it is.** x86-64 and i386 test programs (4 threads, 400,000 interlocked increments, SSE2) give the right result | [P] Armada's Proton 11 (`v11.0-20261203-7`) on `Image.base`: 6 s each, emulated | none |
| Proton: CPU instructions | Valve and Armada build it with `-march=armv8.2-a` [R]; the Kryo 280 is ARMv8.0. The missing atomics are emulated by our kernel (`kernel/lse_emul.c`) | [P] 150,000-190,000 traps for such a test program; [R] 5530 such instructions in DXVK-Sarek's `d3d9.dll`, 394 in `libarm64ecfex.dll` | works; costs ~140 ns each ([performance.md](performance.md)). A Proton built for `armv8-a` removes it: a flag and a build in Valve's SDK container |
| Proton: 39-bit addresses | Wine looks for the real limit itself (`get_host_addr_space_limit`) [R] | [P] the tests above ran with 39 bits | none. A game that asks for fixed high addresses may still fail [G] |
| Proton: features of the CPU | Wine reads the ID registers only when the kernel offers them (`HWCAP_CPUID`, Linux 4.11). Here it does not, so FEX believes there is no AES, CRC32 or SHA | [R] `ntdll/unix/system.c` | optional: the ID register patch below |
| Proton: synchronisation | no ntsync, no `futex_waitv`: Wine's server does it | [P] "using server-side synchronization" | slower in games with many threads; no small fix |
| **Steam's container** (pressure-vessel, Steam Linux Runtime 4 arm64, which Proton requires) | **Works as it is** | [P] `run -- sh` and a whole `proton waitforexitandrun` in it, exit code 0 | none for the CPU side |
| ... with our GPU stack inside | Not there: the container must see `/opt/hybris`, `/system`, `/vendor`, `/apex` and our `libvulkan.so.1`; Android's property area belongs to root, which bionic refuses in a user namespace | [R] the same three problems were solved for Chromium's Flatpak sandbox ([desktop.md](desktop.md), `src/bionictls/bionicprops.c`) | first test outside the container (a tool manifest without `require_tool_appid`); then a launch wrapper. Small, then medium |
| **Vulkan version** | 1.1.128. Valve's DXVK needs 1.3, VKD3D-Proton (Direct3D 12) too | [R] `recon/vulkaninfo_hybris.txt`; `DxvkVulkanApiVersion` in DXVK's `dxvk_instance.h` | **Direct3D 12: impossible.** Direct3D 8-11: DXVK-Sarek |
| **DXVK version** | [DXVK-Sarek](https://github.com/pythonlover02/DXVK-Sarek) (1.10.x kept alive, Vulkan 1.1): of its extensions only the surface and the swapchain are required, and what the GPU lacks is left off instead of refused. DXVK 1.10.3 itself demands geometry shaders, BC textures, `multiViewport`, `occlusionQueryPrecise`: all false here | [R] both sources against the recorded features | Armada's Proton holds Sarek and picks it by itself when the GPU has no Vulkan 1.3. **No build of ours needed for the first test** |
| BC textures (DXT1-5, BC4-7) | `textureCompressionBC = false`. Nearly every 3D PC game ships them; Sarek reports them as unsupported, it does not decode them | [R] | decode in our Vulkan library, as [bionic-vulkan-wrapper](https://github.com/leegao/bionic-vulkan-wrapper) does for old Adreno drivers. To RGBA8 it is 4-8 times the memory (its author measured 2 GB against 700 MB with ETC2 for one game): **ETC2 is the only target that fits**. Large |
| Geometry and tessellation shaders, stream output | absent from the GPU's driver | [R] | games that need them draw wrong or not at all. No fix |
| OpenGL games | software only (llvmpipe): Zink did not start on this driver ([steam-gpu.md](steam-gpu.md)) | [R] | fine for a small 2D game, hopeless for 3D. WineD3D goes through OpenGL, so it is no way out either |
| A flat game's window | Steam's X screen, shown as an overlay by `src/q1desktop`; our Vulkan library presents to X11 windows (`quest1_wsi_x11.c`) | [R] [desktop.md](desktop.md), [steam-gpu.md](steam-gpu.md) | likely works [G] |
| Ruby games (RPG Maker XP/VX/Ace, OneShot) | close at once on every arm64 Proton: Ruby looks for x86 code in `_isatty` that Wine leaves out of its ARM64EC build | [R] still so in Valve's `dlls/msvcrt/file.c` | the Quest 2 port's `q2rubyfix` (17 bytes in Proton's `ucrtbase.dll`; MIT, credit it). It edits a file of Proton at run time: in a Proton **we or Armada** build, fix the source instead, so that AGENTS.md's "never patch Valve's binaries" holds |
| **FEX's Linux side: ID registers** | FEX reads them first: illegal instruction | [P] SIGILL on `Image.base` | emulate the reads (Linux 4.11, 77c97b4ee212): 50 lines, no risk seen |
| ... `MAP_FIXED_NOREPLACE` | 4.4 ignores the flag, so FEX takes the 39-bit address space for a larger one and stops (64-bit programs) | [P] | Linux 4.17's flag in `do_mmap`: 11 lines |
| ... `openat2(RESOLVE_IN_ROOT)` | missing: programs load no library from the x86 root file system | [P] | on top of the kernel's own `file_open_root()`: 43 lines |
| ... all three together | static and dynamic x86-64, static i386 programs run | [P] `uname -m` says `x86_64`, bash and coreutils work | each unaligned atomic then prints "Unhandled fault: alignment fault" in the kernel log: silence it too |
| ... x86 root file system | the Frame's is 964 MB with Turnip, useless here. squashfs is in the kernel (LZ4, XZ, no zstd), EROFS is not | [R] | a plain folder will do |

### Memory

Python, Wine's services and the server took **~86 MB** on top of the container for a program that does nothing [P]. FEX's translated
code comes on top (tens to hundreds of MB [G]). With ~1.1 GB available, a title should need **less than ~700 MB** in all: 2D and older
Direct3D 9 games. `q1-memguard` must first count Wine's processes as applications ([performance.md](performance.md), 2026-12-21), or a
hungry game ends Steam's interface, and SteamVR with it.

### Plan

1. **On the PC**: DXVK-Sarek's test programs, or a small Direct3D 9 one, on our Vulkan library with a layer that reports the Adreno's
   features, to see what it asks for before the headset is touched. A test Proton with the Ruby fix in its source, built for `armv8-a`.
2. **First headset test: a Windows console program**, no graphics: Armada's Proton unpacked on `/userdata`, `wine` started by hand as
   `steamos`, SteamVR **stopped**. It confirms the results above on the real CPU. Read `/sys/module/lse_emul/parameters/count` around it.
3. **Then one Direct3D 9 test program** (a triangle, then an uncompressed texture) outside the container, with our `libvulkan.so.1`
   (`QUEST1_VKSHIM_WSI=1`). Before Steam: the memory guard's list.
4. **One title**: a 2D one, small, without BC textures. OneShot (OpenGL, so on the CPU, plus the Ruby fix) is the one another port
   has already proven; a Direct3D 9 2D game is the better proof of the GPU path.
5. Steam's own launch: the tool in `compatibilitytools.d`, the GPU stack inside the container.
6. Only then BC to ETC2, and the x86 Linux side with its three kernel additions.

Risks: **memory first** (AGENTS.md, section 2: never start the first title next to a starting Steam or SteamVR, log
`/proc/meminfo` to `/userdata`, a time limit on everything); a GPU hang from shaders this driver never saw, which takes SteamVR
down; heat. VR games through Proton (its `vrclient` and `wineopenxr`) are a second project: not looked at.

## #94: Android games through Lepton

### What Lepton is, from its sources

Valve publishes it: [frame-public/lepton](https://gitlab.steamos.cloud/frame-public/lepton) (read at v3.3.10; the scripts are MIT). What matters
here [R]:

- **Android 11** (API 30), arm64 only; an Android 14 image is in the same repository, so a later Lepton may switch.
- Everything in the container runs as **one user** (`--userns=keep-id:uid=0,gid=0`), Android's `bpfloader` and `lmkd` are off.
- `podman run --rootfs X:O`, two overlay volumes (`/data`, the app), **pasta** for the network. **No iptables, no nf_tables**: that
  question of #94 is closed.
- Each container mounts its **own binderfs** and falls back on nothing.
- SteamVR's client for Android is `bin/androidarm64/vrclient.so` of the headset's SteamVR, mounted in and set as the OpenXR runtime.

### Requirements

| Requirement | State on this headset | Evidence | Fix and size |
| --- | --- | --- | --- |
| **podman, crun, conmon, pasta, catatonit** | not in the image | #94 | packages in `device/`. crun 1.21 and podman 5.4 run on 4.4 as they are [P] |
| Namespaces, seccomp, capabilities | Lepton's own seccomp file, its capabilities and `--cgroupns=private` pass (there is no cgroup namespace before 4.6: crun goes on without) | [P] | none. The user's supplementary groups must stay (`--group-add keep-groups`, which Lepton passes): without group 3003 even `--network=none` fails |
| cgroup v2 | memory and pids only; delegation works | [P] with `cgroup_manager = "cgroupfs"` | the user's systemd as manager is untried |
| `--ulimit nice=20:20` | refused where the session has no nice limit | [P]; the cause of Armada's fix e555e5b3 [R] | `steam.service` has `LimitNICE=-10`, so it should pass here [G]; else drop the argument |
| **Overlay mounts in a user namespace** (`--rootfs X:O`, `-v X:/data:O`) | refused: overlayfs allows it from 5.11, FUSE (fuse-overlayfs) from 4.18 | [P] both `EPERM` on `Image.base` | **FUSE in user namespaces**: Linux 4.18's idea on 4.4's code, 5 files, 35 lines added. With it both forms work, whiteouts included [P]. fuse-overlayfs must be the C version (1.x): 2.x needs `openat2` [R, Quest 2 port] |
| ... without a kernel change | the overlay mounted by root beforehand and bound into the container works | [P] | a root helper: more code, and it does not solve the next line |
| Android's storage (`/storage/emulated`) | with `CONFIG_SDCARD_FS=y`, Android 11 chooses sdcardfs, which a rootless container may not mount: its storage service aborts [R, Quest 2 port]. Without it Android uses FUSE, so the patch above again | [R] | `CONFIG_SDCARD_FS` off. To check: nothing of Meta's that we start needs it [G] |
| **Network** (pasta) | refused: `CONFIG_ANDROID_PARANOID_NETWORK` wants the real root for any tunnel | [P]; group 3005 does not help [P] | the option off: pasta then works, a page fetched through it [P]. All programs may then open sockets, as on any Linux. `aid_inet` in `device/` becomes useless, not harmful |
| **binder** | the driver has one context per device name, and takes the names from its `devices` parameter | [P] `binder.devices=binder,hwbinder,vndbinder,anbox-binder,anbox-hwbinder,anbox-vndbinder` **on the kernel's command line** makes them, no new kernel; a transaction between two processes of a rootless container goes through (protocol 8) | one word in `tools/build-boot.sh`'s `CMDLINE`, a udev rule, and the three nodes bound at `/dev/binderfs/`. **No binderfs backport needed**; the price is one Android app at a time. Meta's tracking keeps its own contexts |
| ashmem / memfd | both there | [P] | Lepton uses ashmem when `/dev/ashmem` exists; Android 11 opens `/dev/ashmem<boot id>`, so bind it under that name too [R, Quest 2 port] |
| **Android 11 on Linux 4.4** | **it starts and stays up**: Waydroid's LineageOS 18.1 (its public image, not Lepton's), as root, the three `anbox-*` nodes as its binder, `sys.boot_completed=1` after 150 s of emulation, the display service connected to a headless weston | [P] `Image.base`, no kernel change. [R] the OnePlus 5, same SoC and Linux 4.4, has LineageOS from 14.1 to 22.2; a Waydroid developer: no binderfs needed there ([waydroid#2](https://github.com/waydroid/waydroid/issues/2)) | none. Two things learnt: `lmkd` quits on this kernel (no killer driver, pressure files or memory cgroup v1 for it [G]) and takes the boot with it, but Lepton turns it off itself [R]; `/data` needs a file system with user attributes (ext4, not tmpfs), or its databases do not open |
| BPF | none for cgroups on 4.4. Android 11 looks at the kernel's version itself and goes without below 4.9 (`BpfUtils.cpp`); an Android 14 image is another matter | [R]; [P] the start above | none for the Android 11 image |
| `androidboot.mode` | Android's init reads `/proc/cmdline`: `charger` after a start by the USB cable means no boot | [R, Quest 2 port] | a copy of the line with `normal`, bound over it |
| A Wayland compositor | Lepton always mounts one and its display service connects to it, VR games included. Steam runs on Xvfb here | [R] `mounting.sh` | a headless one just for it (weston or labwc). Small |
| **GPU driver in the container** | Lepton's default is Turnip: no 5xx. `LEPTON_USE_QCOM_DRIVER=true` sets `vulkan=adreno`, OpenGL ES through ANGLE and the `qti-display` allocator | [R] | in the container: Meta's `vulkan.msm8998.so` and its libraries from `/vendor` (read-only binds, never copies), under the name `vulkan.adreno.so`. An Android 10 driver under Android 11 is a pairing Android supports (its own matrix still lists allocator 2.0 and mapper 2.1), but Lepton is built without the vendor library set (`BOARD_VNDK_RUNTIME_DISABLE`), so missing libraries are likely [G]. Medium |
| ... its device node | Lepton binds `/dev/dri/renderD128` over `/dev/kgsl-3d0`: podman fails, there is no such node | [R] | bind the real `/dev/kgsl-3d0` and `/dev/ion` |
| ... graphics memory | `qti-display` was changed by Valve to allocate from the msm DRM driver, which we do not have | [R] patch `1003-Replace-ION-with-MSM-DRM-GEM-buffers` | Meta's `gralloc.msm8998.so` (ION, allocator 2.0 and mapper 2.1, which Android 11 still accepts), or `qti-display` rebuilt without that patch. **The largest unknown** |
| **SteamVR's client on that driver** | it shares images and timeline semaphores as file descriptors. The driver has no timeline semaphores and exports none | [R] [adreno-vk-extensions.md](adreno-vk-extensions.md); VRChat crashed on exactly this on the Quest 2 | our Vulkan layer built for Android (NDK) and put in through Lepton's own list of layers. Its shared counter in a memfd is the same idea as the Quest 2 port's. Large |
| SteamVR's sockets | abstract Unix sockets: one network namespace each | [R, Quest 2 port] `q2vrrelay` mirrors them; before that it used the host's network | start with `--network=host`, which needs neither pasta nor a relay (Android then has no DNS). Later the relay |
| `pidbridge` | a user service of the Frame, missing here | #94; not named in Lepton's scripts [R] | likely wanted by SteamVR or Steam, not by the container [G] |

What **armada-os** does ([packages/lepton](https://github.com/armada-os/armada/tree/main/packages/lepton)) [R]: its own compatibility tool that
copies only Lepton's scripts, links the rest of Valve's installation, and replaces single functions of the shell library (`podman()`,
`setup_podman_mounts`, `setup_props`). Commit e555e5b3 (Lepton 3.3): drops the `nice` limit, rebuilds the display service for the new
`lepton.active_app_id`, waits for it on a queue of its own, installs with `pm` instead of `adb`, links every file of Valve's (the `.acl`
files matter, and `setfacl` must be installed). **That shape fits us exactly**: nothing of Valve's is edited, and each line above that
says "bind" or "drop" is a few lines of shell in it.

### Memory

An idle Android 11 took **~400 MB** (3297 to ~2895 MB available) [P]: all of LineageOS, its launcher, its 32-bit side and software
rendering, where Lepton is arm64 only and trimmed, but without any GPU buffer. With ~1.1 GB available, **~700 MB are left for the
game** and its textures; Open Brush's own need is not known. On the Quest 2 (6 GB), VRChat leaves about 200 MB free [R]: it
cannot fit here. Open Brush is the right first title.

### Plan

1. **On the PC**: the kernel changes as real patches with their tests (`tools/vm`), then Lepton's real image in the same
   machine with `LEPTON_FORCE_SOFTWARE=true`, Valve's own switch to run it without a GPU (the image comes with Steam: from the
   user's own installation, never into the repository). Waydroid's image proves the kernel already; this one proves the rootless form.
2. **First headset test: the container alone.** SteamVR and Steam stopped, a boot image with the changes, podman with a busybox root,
   then Lepton's `dev` context in software. Watch memory; a time limit on it.
3. **The driver**: `vulkaninfo`-like program for Android in that container on Meta's driver, then an allocation through gralloc.
4. `hello_xr` for Android against the running SteamVR (host network), with our layer. This is where semaphores and image sharing show.
5. Open Brush, dashboard hidden.

Risks: **memory** (an Android system beside SteamVR: this very launch froze the headset on 2026-12-15); services of Android at normal
priority starving the tracking (the Quest 2 port runs them low, the game normal); a second user of Meta's GPU driver under
another Android release; and a Lepton update that moves everything: check its version before applying each change, do nothing when
it is unknown.

## Kernel changes worth making, all optional until then

None is needed by today's release. Sizes are of the experiment, not of a reviewed patch.

| Change | For | Size | Safe? |
| --- | --- | --- | --- |
| `binder.devices=...` on the command line | Lepton | one word | yes: three more device nodes |
| `CONFIG_ANDROID_PARANOID_NETWORK` off | Lepton (pasta) | config | yes for Linux programs; check Meta's tracking service still starts |
| `CONFIG_SDCARD_FS` off | Lepton (storage) | config | likely; same check |
| FUSE in user namespaces | Lepton (overlays, storage) | 5 files, +35/-19 | medium: any user may then mount FUSE. Needs a review next to 4.18's 8cb08329b080, 73f03c2b4b52 and 4ad769f3c346 (4.4 has no owner namespace on file systems) |
| `MAP_FIXED_NOREPLACE` | FEX (Linux side); any recent program | 9 lines | yes. Written, off by default: "2026-12-30" above |
| ID register reads | FEX (Linux side); faster Proton | ~160 lines | yes, once seen on the Kryo. Written, off by default: "2026-12-30" above |
| `openat2` | FEX (Linux side); container tools | ~230 lines | as a subset it was not (it let a race out of the root); the whole call is, once seen on the headset. Written, off by default: "2026-12-30" above |

## How it was tried

The kernel of `tools/build-boot.sh vm` (Meta's 4.4.205 and all our patches) for QEMU 10's `virt` board, on a **Cortex-A72: ARMv8.0,
no atomics, like the Kryo 280**, with the headset's own values for 39-bit addresses, namespaces, netfilter, binder, ashmem, paranoid
network and SELinux (`Image.base`). ION, KGSL and everything of the SoC are absent: **no GPU result can come from here**. `Image.scout` adds the changes of the
table above. Userspace: Debian 13 arm64 (podman 5.4.2, crun 1.21, pasta, fuse-overlayfs 1.x), FEX 2612.1 from its own archive
(the ARMv8.0 build), Steam Linux Runtime 4 arm64 (4.0.20261209), Armada's Proton, Waydroid's LineageOS 18.1. Times are an emulator's: they say nothing about speed.

- `Image.base`, as user 1000. Present: user, mount, pid, net, ipc and uts namespaces, `memfd_create`, `statx`, `pidfd_open`, `execveat`,
  seccomp filters, ambient capabilities; proc, sysfs, tmpfs, devpts and mqueue mounts in a user namespace. Missing: `clone3`, `close_range`,
  `openat2`, `faccessat2`, `pidfd_getfd`, `membarrier`, `userfaultfd`, `rseq`, `io_uring`, `futex_waitv`, `copy_file_range`, the new mount calls,
  cgroup and time namespaces, seccomp's user notification. Missing ones that did not matter to crun, podman or Wine: all of them.
- Proton's first start, making its prefix inside the container, had not finished after 10 minutes of emulation and was stopped; the
  next start ran the test program to its end in 41 s, exit code 0. Not looked into.
- Android was started as root, not in rootless podman: Waydroid's image needs its many users, Lepton's was changed not to.
- Not tried: Lepton itself (it comes with Steam only), Android's storage through FUSE in a rootless container, any Direct3D or Vulkan
  call, any game, anything on the Kryo.
