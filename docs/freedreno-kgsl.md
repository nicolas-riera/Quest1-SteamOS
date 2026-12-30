# Freedreno on KGSL (Adreno 540 OpenGL / GLES)

Engineering log for replacing Mesa `llvmpipe` on host OpenGL / GLES (KDE Plasma desktop, X11/Xvfb apps,
OpenGL games, WineD3D) with Mesa's open-source **Freedreno** Gallium driver (`a5xx` / `FD540`) running
over the existing 4.4 kernel's **KGSL** interface (`/dev/kgsl-3d0`).

Vulkan remains on Meta's Adreno 540 blob through `libhybris` + `src/vklayer-steamvr` (`Turnip` has no
Adreno 5xx support; see [kernel-7.2-study.md](kernel-7.2-study.md)).

## 2026-12-27: Headset baseline

Measured on a Quest 1 over USB (`4.4.302-monterey-proteus`, build `2-f6fc2b3`, `monado` and `steam` active):

- **GPU node:** `/dev/kgsl-3d0` (`root:render` `0660`), `gpu_model = Adreno540v2`, `max_gpuclk = 710000000` Hz.
- **ION node:** `/dev/ion` (`root:render` `0660`).
- **DRM:** `/dev/dri` is empty (created empty by `device/holo-desktop.sh`; no `drm/msm` driver on 4.4).
- **Installed Mesa:** `mesa 1:25.2.7-1`, `mesa-utils 9.0.0-7`, `libglvnd 1.7.0-3`, `wayland 1.24.0-1`,
  `xorg-server-xvfb 21.1.20-1`.
- **Freedreno KGSL status in stock Holo Mesa:** `/usr/lib/dri/kgsl_dri.so -> libdril_dri.so` is present and
  `libgallium-25.2.7-arch1.1.so` contains `freedreno` / `FD540`, **but the `kgsl` KMD backend is not
  compiled in** (no `kgsl-3d0` / `kgsl_device` support in `libgallium`).
- **OpenGL baseline (`DISPLAY=:1 glxinfo -B` as `steamos`):**
  - `Device: llvmpipe (LLVM 21.1.5, 128 bits)` (`Accelerated: no`, GL 4.5 / GLES 3.2).
  - `eglinfo -B` (default and with `MESA_LOADER_DRIVER_OVERRIDE=kgsl`) fails to find a DRM device and falls
    back to `surfaceless swrast`.
- **Memory & storage:** 3810 MB RAM total (~1004 MB available with `monado` + `steam` active), 92 GB free on `/`.

## 2026-12-27: Mesa 25.2.7 & 4.4 KGSL compatibility audit

Inspected Mesa `25.2.7` (`src/freedreno/drm/`, `src/egl/drivers/dri2/`, `meson.options`), upstream WIP
MR `!21570` (`freedreno/drm: Add KGSL backend for freedreno`, 1338 lines across 20 files), and Meta's
4.4 `include/uapi/linux/msm_kgsl.h`:

- **Upstream Mesa 25.2.7 status:** `meson.options` explicitly notes that `-Dfreedreno-kmds=kgsl` currently
  wires **Turnip** only, while Gallium `freedreno` only includes `msm` and `virtio` (`freedreno_device.c`
  already has an `#if HAVE_FREEDRENO_KGSL` hook calling `kgsl_device_new(fd)`, but `src/freedreno/drm/kgsl/`
  is not yet in upstream Mesa 25.2.7).
- **4.4 KGSL ioctl compatibility (10/10 match):** Every ioctl used by MR `!21570` (`DEVICE_GETPROPERTY`,
  `DEVICE_WAITTIMESTAMP_CTXTID`, `DRAWCTXT_CREATE`, `DRAWCTXT_DESTROY`, `GPU_COMMAND`, `GPUMEM_ALLOC_ID`,
  `GPUMEM_FREE_ID`, `GPUOBJ_IMPORT`, `GPUOBJ_INFO`, `TIMESTAMP_EVENT`) and every required flag/property
  (`KGSL_PROP_UCHE_GMEM_VADDR = 0x13`, `KGSL_TIMESTAMP_EVENT_FENCE = 2`, `KGSL_CMD_SYNCPOINT_TYPE_FENCE = 1`,
  `KGSL_MEMFLAGS_GPUREADONLY`, `KGSL_CONTEXT_PRIORITY_*`) exist in our 4.4 `msm_kgsl.h`. No timeline ioctls
  (`0x58-0x5d`) and **no kernel patches** are required.
- **Adreno 540 (`a5xx`) specifics:**
  - `fd_ringbuffer_sp` (softpin) is used on `a5xx` whenever `FD_VERSION_SOFTPIN` is advertised, and KGSL
    assigns fixed GPU virtual addresses (`gpuaddr`) at allocation time.
  - `freedreno_device.c` keeps `use_heap = false` for `gen < 6`, avoiding a6xx-only suballocation heaps.
  - **Priority safety:** MR `!21570` omits `KGSL_CONTEXT_PRIORITY` in `IOCTL_KGSL_DRAWCTXT_CREATE`, which
    would default to medium priority (ring 2 — `vrcompositor`'s ring). We must set lowest priority
    (`15 << KGSL_CONTEXT_PRIORITY_SHIFT`, ring 3) so Freedreno never preempts Monado (ring 1) or
    `vrcompositor` (ring 2).
- **Linux loader gap (no `/dev/dri/renderD128`):** MR `!21570` only wired Android (`platform_android.c`).
  On SteamOS Linux without DRM render nodes, we need `/dev/kgsl-3d0` detection in `freedreno_device.c`
  (falling back when `drmGetVersion(fd)` returns `ENOTTY`), `loader.c` (identifying `"kgsl"` via
  `KGSL_PROP_DEVICE_INFO`), and EGL `platform_surfaceless.c` first (for Step 5 smoke tests), followed by
  X11/Xvfb MIT-SHM and nested Wayland presentation in Step 6.

## 2026-12-27: First Freedreno `FD540` render & A/B benchmark on the Quest 1

Built Mesa `25.2.7` (`-Dgallium-drivers=freedreno -Dfreedreno-kmds=kgsl -Dvulkan-drivers= -Dllvm=disabled`)
with our ported `src/freedreno/drm/kgsl/` backend (ring 3 lowest priority) and surfaceless `/dev/kgsl-3d0`
probing into `/opt/freedreno-test` on the headset (Steam and SteamVR stopped).

- **`eglinfo -B` (Surfaceless platform, `MESA_LOADER_DRIVER_OVERRIDE=kgsl`):**
  - OpenGL core/compat: `freedreno` / `FD540`, `3.1 (Core Profile) Mesa 25.2.7`
  - OpenGL ES: `freedreno` / `FD540`, `OpenGL ES 3.1 Mesa 25.2.7`
- **A/B offscreen benchmark** (same boot, `1280x720` RGBA8 FBO, GLES 3.0 6-light procedural fragment shader,
  `glFinish()` per frame, Steam and SteamVR stopped):

| Test (`1280x720` GLES 3.0) | `llvmpipe` (stock) | Freedreno `FD540` (KGSL) | Delta |
| --- | ---: | ---: | ---: |
| 4-quadrant RGBA pixel check | PASS | PASS | exact match |
| Render-only (200 frames) FPS | 14.2 fps | **445.6 fps** | **31.4x** |
| Render-only frame time (mean / med / p95 / p99) | 70.23 / 69.76 / 73.00 / 87.76 ms | **2.24 / 2.31 / 2.62 / 2.63 ms** | **-96.8%** |
| Render-only CPU usage | 392.6% | **13.4%** | **29.3x less** |
| Render + `glReadPixels` (60 frames) FPS | 14.1 fps | **61.6 fps** | **4.4x** |
| Render + `glReadPixels` frame time (mean / med / p95 / p99) | 70.79 / 70.56 / 73.78 / 74.42 ms | **16.23 / 16.32 / 17.11 / 17.19 ms** | **-77.1%** |
| Render + `glReadPixels` CPU usage | 389.9% | **85.2%** | **4.6x less** |
| KGSL faults / GPU hangs in `dmesg` | 0 | **0** | clean |

Notes for next steps:
- Add `FD_UCHE_TRAP_BASE` (param 13) silent `-1` handling in `kgsl_pipe_get_param` and KGSL auto-detection
  in `src/loader/loader.c` so `MESA_LOADER_DRIVER_OVERRIDE=kgsl` is not required.
- `glReadPixels` currently reads back from uncached write-combined KGSL buffers (~14 ms at 720p); cached
  readback staging can further cut readback cost if needed for X11/Xvfb SHM presentation.

## 2026-12-27: X11 (Xvfb) GLX/EGL and Wayland (`kwin_wayland`) presentation

Added:
- `/dev/kgsl-3d0` auto-detection in `src/loader/loader.c` (`fstat` device match -> `"kgsl"`, no
  `MESA_LOADER_DRIVER_OVERRIDE` required) and silent `-1` for `FD_UCHE_TRAP_BASE` in `kgsl_pipe.c`.
- Freedreno KGSL hardware screen + linear readback presentation (`PIPE_BIND_LINEAR | PIPE_BIND_SCANOUT`)
  in `src/gallium/frontends/dri/drisw.c` (backs GLX on Xvfb, EGL on X11, and EGL on Wayland `wl_shm`,
  while still honoring `LIBGL_ALWAYS_SOFTWARE=1`).
- Writeback-cached scanout BOs (`KGSL_CACHEMODE_WRITEBACK` + `IOCTL_KGSL_GPUMEM_SYNC_CACHE` in
  `kgsl_bo_cpu_prep`) in `kgsl_bo.c`.

Measured on Quest 1 (no `MESA_LOADER_DRIVER_OVERRIDE`, Steam and SteamVR stopped):
- **`glxinfo -B` on `Xvfb :2`:** `Vendor: freedreno (0x5143)`, `Device: FD540`, `Accelerated: yes`,
  OpenGL 3.1 Core/Compat + GLES 3.1.
- **`eglinfo -B`:** `freedreno` / `FD540` on **X11**, **Surfaceless**, and **Wayland** (verified against
  a headless `kwin_wayland --virtual` compositor).
- **Xvfb `glxgears` pixel check (`320x240`, read from `Xvfb_screen0`):** PASS (`non_black=28546/76800`,
  `red=17926`, `green=4520`, `blue=3686`).
- **`glxgears -geometry 800x600` on `Xvfb :2` (5 s runs):**

| Configuration | FPS | Mean frame time |
| --- | ---: | ---: |
| `llvmpipe` (stock) | 194.1 fps | 5.15 ms |
| Freedreno `FD540` (uncached WC readback) | 118.4 fps | 8.45 ms |
| Freedreno `FD540` (writeback-cached `PIPE_BIND_SCANOUT`) | **231.7 fps** | **4.32 ms** |

## 2026-12-27: Coexistence stress test alongside SteamVR + Monado

Panels on (`QUEST1_IGNORE_PROX=1`, brightness `2`), Monado + SteamVR (`vrcompositor`) running while
Freedreno `FD540` drove `glxgears -geometry 800x600` continuously on `Xvfb :2` for 16 s (ring 3 lowest
KGSL priority):

| Metric | Idle baseline (10 s) | Under Freedreno `FD540` load (16 s) |
| --- | ---: | ---: |
| `vrcompositor` FPS | 71.8 fps | **71.8 fps** (`13.22 ms`, `0.00 frames behind`) |
| `vrcompositor` present-to-rendered | 2.86-2.95 ms | **3.12-3.22 ms** |
| Monado late commits | 0 | **0** |
| Freedreno `glxgears` (800x600) FPS | — | **183.1 / 195.6 / 200.0 fps** (~5.0 ms) |
| `MemAvailable` | 794-987 MB | **758-802 MB** (~36 MB delta) |
| Freedreno KGSL faults / GPU hangs | 0 | **0** |

`zz-measure.conf`, `/tmp/quest1-brightness`, and the temporary memory log were removed afterwards and
Monado/SteamVR restored cleanly.

## 2026-12-27: Steam container (`pressure-vessel`), Factorio live check, Steam UI A/B, and MIT-SHM + double-buffered `drisw`

- **Steam & `pressure-vessel` integration (`device/holo-freedreno.sh`, `device/holo-steam-session.sh`):**
  Registering `/opt/quest1-freedreno/lib` in `/etc/ld.so.conf.d/00-quest1-freedreno.conf` + `ldconfig`
  makes Steam's `SteamLinuxRuntime_4-arm64` (`pressure-vessel`) automatically import Freedreno `FD540`
  instead of stock `llvmpipe`.
- **Factorio 2.1.28 (native `arm64`, inside `SteamLinuxRuntime_4-arm64`, alongside SteamVR + Monado):**
  `Initialised OpenGL:[1] FD540; driver: 3.3 (Core Profile) Mesa 25.2.7` on KGSL context 27 (priority 15 /
  ring 3), 22.8 FPS presented on `:1` (109.6 KGSL submits/s, GPU 37% at 710 MHz, CPU 73.8%, RSS 425 MB)
  while `vrcompositor` stayed at 71.2-71.6 FPS (`0.00 frames behind`).
- **Steam VR UI (`steam-webhelper-gpu`) A/B test on Freedreno (`--use-angle=gl`, OpenGL 3.3 override):**
  `webhelper_gpu.txt` confirmed `ANGLE (freedreno, FD540, OpenGL 3.3 (Core Profile) Mesa 25.2.7)`, but
  human-worn inspection showed menu artifacting and more sluggish UI than Meta's Adreno Vulkan blob.
  Reverted `steam-webhelper-gpu` to Meta's Vulkan blob.
- **MIT-SHM (`putImageShm2`) + double-buffered ping-pong `drisw` + cached `FD_BO_CACHED_COHERENT`:**
  Added per-drawable SysV SHM upload (`put_image_shm`) and 2-buffer ping-pong swap in `drisw.c`
  (`dri_drawable.h`, `dri_drawable.c`), plus writeback-cached `FD_BO_CACHED_COHERENT` (excluding
  `_FD_BO_NOSYNC` control memory) in `kgsl_bo.c`. Verified Xvfb pixel check PASS, `kwin_wayland` on
  `FD540`, `glxgears` 160.7 FPS at `1280x720` and 230.2 FPS at `800x600`.
  On live Factorio 2.1.28 (`FD540`, OpenGL 3.3 Core): 22.8 -> **26.2 FPS**, mean frame time 43.89 ->
  **38.18 ms**, median 57.17 -> **37.54 ms (-34%)**, p95 74.96 -> **52.18 ms (-30%)** while
  `vrcompositor` stayed at **71.8 FPS** (`0.00 frames behind`).
- **Dashboard safety (`quest1-frame-dashboard`):** Global `/etc/ld.so.conf.d/00-quest1-freedreno.conf`
  caused `vrwebhelper` (`quest1-frame-dashboard`) to load Freedreno, stalling startup for 38 s and
  leaving `dashboard visible: 0`. Removed the global `ld.so.conf.d` entry in `device/holo-freedreno.sh`;
  restarting `quest1-frame-dashboard` immediately restored `dashboard visible: 1` in 1 s. Desktop mode,
  `steam-q1`, and `quest1-freedreno-run` opt into `/opt/quest1-freedreno` explicitly.

## 2026-12-30: review: what a window shows, and who gets the library

Read against Mesa's `msm` backend, and run on a PC without a GPU: `src/freedreno-mesa/fake` stands in for `/dev/kgsl-3d0` under the built
Mesa (arm64, through qemu, on Xvfb), and a program swaps five frames 300 ms apart, three times over. **Nothing of this section has run on
the headset yet**: the numbers above are those of the library before it, and are to be measured again.

- **A window showed the frame before the last one.** The double-buffered swap kept each frame back until the next swap. A game swaps
  again at once; Plasma and its programs draw only when something changed, so what had just changed was not on the screen, and the second
  frame of each window was not even given to the kernel (seen with the stand-in). The swap waits for its own frame again, as Mesa's own
  does, and shows it. Factorio's 22.8 -> 26.2 FPS above came with that swap and MIT-SHM together; what MIT-SHM alone gives was not measured.
- **The cached back buffer was read without its cache being synced.** The sync was in the backend's `cpu_prep`, which
  `fd_bo_cpu_prep()` never reaches for a buffer that is idle or not shared, so for a window's: 0 sync calls in 15 swaps with the
  stand-in, one a swap now (a `cpu_sync` hook). On the headset old lines are mostly pushed out of the cache by the rest of the picture, so what
  it gave was at worst stale pieces of a picture. The sync costs time on each frame: glxgears' 231.7 fps was without it.
- The front buffer is no longer cached: programs that take other windows' pictures (`GLX_EXT_texture_from_pixmap`) have the CPU write it, and
  nothing cleaned the cache for the GPU after that.
- Submits that Mesa merges into one let go of their buffers before the kernel had the commands; `msm` hands them to the last one. A buffer that
  nothing else held could be freed under the GPU. Found by reading only.
- One `/dev/kgsl-3d0` stayed open for each display that a program closed; a fence's descriptor for each submit that failed.
- **It did not reach a game's container** once the `ld.so.conf.d` entry was gone, by the scripts: `steam-q1` set
  `PRESSURE_VESSEL_FILESYSTEMS_RO` again further down, without `/opt/quest1-freedreno`, and the container's start script
  (`pressure-vessel-unruntime`) drops `LD_LIBRARY_PATH` in the Steam Runtime of x86 and looks for the system's OpenGL with `SYSTEM_LD_LIBRARY_PATH`.
  On arm64 it does neither: Steam gives the game library paths of its own, and the container takes the OpenGL that those lead to.
- **`LIBGL_ALWAYS_SOFTWARE=1` left a program with no OpenGL at all**: our Mesa has no software renderer.

### Who has it, and how to turn it off

On for **Steam and all that it starts** (the client, native games, those in Steam's containers, the "+" menu's programs) and for **Desktop mode**: the
owner's decision, it is what the library is for. Both are started through `quest1-freedreno-run` (`device/holo-freedreno.sh`), the one
place that knows the environment: the library's folder at the end of `LD_LIBRARY_PATH`, so behind the Vulkan shim's, and in `SYSTEM_LD_LIBRARY_PATH` and
`PRESSURE_VESSEL_FILESYSTEMS_RO` for the containers. `LIBGL_DRIVERS_PATH` is not set, Mesa 25.2.7 does not read it, nor the path of the EGL
description, which a Flatpak would look for in its sandbox. Steam's web pages stay on ANGLE over Vulkan, and `MESA_EXTENSION_OVERRIDE` stays as it is.

| To have the system's Mesa (llvmpipe) | |
| --- | --- |
| for all of it | `Environment=QUEST1_FREEDRENO=0` in a drop-in of `steam.service`, then Steam restarted |
| for one game | `QUEST1_FREEDRENO=0 %command%` in its launch options |
| the usual way of any Linux | `LIBGL_ALWAYS_SOFTWARE=1 %command%` does the same |
| by itself | the library is missing, or `/dev/kgsl-3d0` can't be opened, as Steam or the desktop starts |

A game inherits Steam's paths, so its launch options have to take them back out: `src/memtrim/quest1_glchoice.h` does, in the library that every
process of Steam loads. It cuts them in the first process of the game's start (Steam's `reaper`), before the container looks for OpenGL.
For a game that has it, the same place puts the library's folder back at the end of the `LD_LIBRARY_PATH` that Steam gave it, and sets
`MESA_GL_VERSION_OVERRIDE=3.3` when nothing else is said: Mesa has OpenGL 3.1 for this chip, for want of geometry shaders, and refused a 3.2 or 3.3
context, which most games ask for without using those. A game that needs 4.x, or geometry shaders, has to go back to the processor (above).

**SteamVR's programs do not have it**: vrserver, vrcompositor, the dashboard and its web pages (`vrwebhelper`, which stalled for 38 s with it) are
started by units of their own (`quest1-steamvr`, `quest1-vrsession`, `quest1-frame-dashboard`), which take nothing from Steam's. One way
round is left, a vrserver that SteamVR's client library starts for a program of Steam's while there is none: the same header cuts the paths for any
program in `/opt/steamvr`. vrlink, which Steam starts for Steam Link VR, has them in its own environment; it draws with Vulkan.

With `QUEST1_STEAM_GPU=0` or `QUEST1_STEAM_BROWSER_ANGLE=0` (steam-gpu.md), Steam's pages would now be on Freedreno, which drew them wrong:
set `QUEST1_FREEDRENO=0` with them.

### On the headset (2026-12-30)

`glxinfo -B` through `quest1-freedreno-run`: `FD540`, `Accelerated: yes`; `llvmpipe` with `LIBGL_ALWAYS_SOFTWARE=1` or `QUEST1_FREEDRENO=0`. Of SteamVR's programs none has it mapped;
Steam's client and its web helper do, and its pages still draw through ANGLE over Vulkan (`Loaded GL 3.1` in `webhelper_vr.txt` as before).

A small GLX program in Steam's own container (`SteamLinuxRuntime_4-arm64`): llvmpipe with the folder in `SYSTEM_LD_LIBRARY_PATH` alone, `FD540` with it in `LD_LIBRARY_PATH`.

**Geometry Dash** (Windows, OpenGL, in Proton's container), at its menu, 1280x720, whole pictures counted by XDamage for 8 s [M]:

| | llvmpipe | Freedreno |
| --- | ---: | ---: |
| Pictures a second | 23.8 | **59.4** |
| Longest gap | 66 ms | 37 ms |
| The game's CPU, of one core | 339 % | 72 % |

Its picture is right. **Each frame is the one just swapped**: a window that draws once a second and is read back 60 ms later was right 30 times of 30. That has its price:
glxgears at 800x600 has 122 pictures a second beside SteamVR (llvmpipe 112), where it had 231.7 before the CPU's cache was synced.

**Memory**: none seen. Steam 70 s after its start, on, off, on, off: its processes held 779, 799, 800 and 836 MB, the driver 262, 280, 278 and 275.

**Desktop mode**: Plasma's shell has it. KWin has not: in its window on an X server without DRI3 it composes with the CPU, for 2 to 3 % of a core, with the library or without. A window's new
colour was on the desktop's screen 27 to 118 ms later with it, 43 to 75 without, 8 changes each.

Not measured: OpenGL games other than this one, and nobody has worn it. Tests: `tests/test_freedreno_kgsl.py`, `src/memtrim/test_glchoice.c`.

## Plan

1. Audit Mesa `25.2.7` `src/freedreno/drm/kgsl/` and `src/gallium/winsys/freedreno/drm/` against our 4.4
   KGSL ioctl surface (ioctls up to `0x57`, no timeline ioctls `0x58-0x5d`) and `a5xx` requirements.
2. Build Mesa (`-Dgallium-drivers=freedreno,llvmpipe -Dfreedreno-kmds=kgsl -Dvulkan-drivers=[]`) into an
   isolated test prefix (`/opt/freedreno-test`) without touching the live Vulkan stack.
3. Smoke-test offscreen EGL / GLES and OpenGL on the headset with SteamVR stopped (`FD540`, pixel checks,
   KGSL fault check in `dmesg`, FPS/CPU vs. `llvmpipe`).
4. Wire X11 (`:1` Xvfb) and nested Wayland (`steamos-nested-desktop`) presentation, keeping Freedreno KGSL
   contexts on the low priority ring (below Monado and `vrcompositor`).
5. Stress-test alongside SteamVR + Monado (72 Hz, 0 late commits, `/proc/meminfo` and `gputrace.sh` checks).
6. Integrate into `tools/build-native.sh`, `device/`, `tests/`, and `docs/release-notes.md`.
