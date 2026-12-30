# Steam client UI on the Adreno (webhelper GPU process)

The Steam client UI is Chromium (CEF 126.0.6478.183, `steamwebhelper`). Out of the box, on the native
Quest 1 its GPU process used ANGLE's OpenGL backend on Mesa **llvmpipe** (GPU report:
`ANGLE (Mesa, llvmpipe (LLVM 21.1.5 128 bits) …)`, `gl=egl-angle,angle=opengl`) and burned 1.4-3 cores
whenever Big Picture animated. It now runs ANGLE's **Vulkan** backend on the Adreno 540 blob through
libhybris:

```
GL implementation parts: (gl=egl-angle,angle=vulkan)
GL_RENDERER: ANGLE (Qualcomm, Vulkan 1.1.128 (Adreno (TM) 540 (0x05040001)), Qualcomm Technologies Inc. Adreno Vulkan Driver-512.555.0)
```


## 2026-12-26: Chromium flags, and what still holds Steam's VR UI

Desk notes for [#47](https://github.com/nicolas-riera/Quest1-SteamOS/issues/47). The headset was not on USB for this
pass: the numbers below are those already on this page and in [performance.md](performance.md) ("Steam's page at
1280x720", 2026-12-25). Nothing new was measured.

Steam's VR interface is CEF 126 (`steamwebhelper`), drawn off-screen and handed to SteamVR as overlays. The GPU
process draws with ANGLE Vulkan on the Adreno. Chromium reads each frame back; the browser uploads it; vrclient
copies it into the overlay; Monado samples that texture in the warp. The panels can stay at 72-104 Hz while the
page itself updates much more slowly. That is the chop: scrolling and hover only look as smooth as new page frames.

Over a 104 Hz stream, with the library moved every page frame (performance.md, 2026-12-25):

| Page size | Page frames/s | GPU per page frame | Time until the frame is done |
| --- | ---: | ---: | ---: |
| 1920x1080 | ~10 | ~12.5 ms | 85-90 ms |
| 1280x720 | ~16 | ~6.4 ms | 26-31 ms |

A click still waits 1.8-2.9 s to settle, mostly Valve's React on one core. After the 720p change, the main thread
of Steam's GPU process runs 50 % of the time and waits for a CPU another 36 %. Pinning that thread to CPU 7 gave
16.4 instead of 16.3 frames a second.

### Chromium flags

Asked about: `--enable-gpu`, `--enable-gpu-rasterization`, `--enable-zero-copy`, `--enable-accelerated-2d-canvas`,
`--enable-accelerated-video-decode`.

| Flag | Worth trying? | Why |
| --- | --- | --- |
| `--enable-gpu` | No | For headless Chromium, which otherwise uses SwiftShader. Steam is not headless. GPU compositing already runs. |
| `--enable-gpu-rasterization` | Unlikely | Linux already has `DefaultEnableGpuRasterization`. The launcher already sets `--gpu-rasterization-msaa-sample-count=0`, and a 2026-12-03 trace saw every Steam GPU pass at 1 sample. |
| `--enable-zero-copy` | A small A/B at most | Tile raster into GPU memory. Steam's VR pages are off-screen: the GPU process still reads each frame back, then the browser uploads it. Zero-copy raster does not skip that path. |
| `--enable-accelerated-2d-canvas` | No | Already the default when GPU compositing works. Steam's UI is HTML/CSS. |
| `--enable-accelerated-video-decode` | No for the Steam UI | Current Chromium has no enable switch; decode is on unless `--disable-accelerated-video-decode`. Steam already probes the venus decoder. The library pages are not video-limited. |

Most of these belong on steamwebhelper's command line. `steam-webhelper-gpu` only starts the GPU process.
`--enable-zero-copy` is the only one that could change raster cost, and this Adreno stack has already shown
corruption when memory paths change: check the picture, not only the frame rate.

Flags that already matter here: Steam's `--use-angle=vulkan`, the ANGLE workarounds, `--avoid_stencil_buffers`,
the GPU memory caps. Flatpak Chromium also has `--use-vulkan` and VA-API. Steam itself is not on Skia Vulkan
(`-cef-use-vulkan`).

A flag dump on the headset (`logs/webhelper_gpu.txt`) would confirm Canvas, Rasterization and Video Decode already
say hardware-accelerated. That was not done in this pass.

### What is still worth doing

1. Trace the GPU-process main thread: which CPUs it runs on, whether it waits for a CPU or is blocked in a GPU
   fence or readback. Scheduling helps only in the first case.
2. Drop the last pass of each page frame, whose picture nobody seems to read (2026-12-23 on this page). A first
   skip was too broad and showed an old picture. Identifying that one image is still a GPU saving, especially at
   720p where a page frame is ~6.4 ms. A later try (performance.md, 2026-12-25) left no proven gain.
3. Draw the other Steam windows at scale 1. The dashboard page is 1280x720; the bar, popups, quick menu, keyboard
   and notifications are still at 1.5. Together they are about 2.4 times the page in texels, and they redraw when
   they change.
4. Stop redrawing the whole page for a small change. Chromium gives no damage rectangles, so a pulsing focus
   outline still costs a full composite, readback and upload.
5. Take the CPU copies out of the overlay path. A GPU-buffer handoff would be the large win, and the dangerous
   one: earlier ANGLE and shared-texture attempts hung the GPU until the import layout was fixed.

Poor bets: more `--enable-gpu*` switches; raising Steam to vrcompositor's GPU priority (Steam got faster, the
compositor fell to 44-57 fps); patching Valve's React; skipping visible CSS.

| Target | Realistic? |
| --- | --- |
| Page from ~16 fps toward ~24-30 while scrolling | Yes, if (1)-(4) land |
| Overlay latency well under 100 ms | Yes, mainly from (5), partly from (1) |
| Steam UI as smooth as the 72 Hz world, over a 104 Hz stream | Unlikely without a shared-texture path and spare GPU |
| Clicks that settle in well under a second | Only a little; most of that time is Valve's JS |

Suggested start, once the headset is on USB: the GPU-process main-thread trace, then the unread last pass and the
1.5-scale chrome windows.

## 2026-12-24: an extension named twice, and the heap written past its end

The first Quest game's engine tried on the headset died as it made its Vulkan instance: "malloc(): smallbin double linked list corrupted", another
place each time. With glibc's checks (`libc_malloc_debug.so`, `MALLOC_CHECK_=3`) the bad block was the one that Android's own loader frees at the end of
`vkCreateInstance`: Meta's `/system/lib64/libvulkan.so` (Android 10, `CreateInfoWrapper`) makes room for as many extension names as the
smaller of two counts, those asked for and those the driver has, and then writes every name it finds in the driver's list. Vulkan allows a name
to be given twice, and this engine joins its own list with the OpenXR runtime's: the names past the driver's count went over the next block.

A program that does this need not die there: it may do so minutes later, somewhere else. Our two ways to the driver, the shim (`quest1_vkshim.c`, which
Steam's pages, Chromium and the other programs load) and the layer, pass each name once now (`quest1_names.h`, `test_names.c`); the layer's log says
when an instance named some twice. With it the same engine starts and submits its frames.

## 2026-12-23: a page's frame read back straight into its buffer: 13.8 -> 11.3 ms of GPU

While SteamVR runs, each frame of Steam's page is read back by the GPU process for the browser. Since 2026-12-03 the shim did it
in two steps, a blit into an uncompressed image it kept, then a copy of that into the buffer. The blit now goes into a linear image
laid over the buffer's own memory (`rd_image`, quest1_vkshim.c), when the rows of both fall on the same bytes
(`quest1_readback.h`, `test_readback_direct.c`); in any other case the two steps stay, as for the bar's 450 pixel wide pages.
The driver does not list the cached memory type for a linear image, but takes it.

Alone on the GPU (a test program, 1920x1088, 20 copies a way, twice): 3.0 ms in two steps, 0.95 ms straight; the driver's own copy
3.1. In Steam, panels on at brightness 2, nobody wearing the headset, both ways alternated in one session by a test build:

| | two steps | straight |
| --- | ---: | ---: |
| GPU time of a page frame, a box animated (medians of 6 one-second kgsl traces a way) | 13.81 ms (13.07-14.47) | 11.33 (11.03-12.47) |
| page frames a second in those (GPU 98-100 % busy) | 21.2 | 23.8 |
| `uibench.py`, frames a second: pointer to another tile (18) | 18.8 | 21.3 |
| wheel down / up (6 each) | 21.7 / 23.1 | 25.4 / 26.3 |
| quick settings opened / closed (6 each) | 16.4 / 15.8 | 16.8 / 18.5 |
| last frame of these, ms | 1062, 1466 / 2185, 1365 / 1589 | 1052, 1403 / 2080, 1309 / 1548 |
| vrcompositor, fps | 71.5 | 71.5 |

So the movement is smoother (+13 to +17 % for the pointer and the wheel); an answer does not come much sooner: that is Steam's
JavaScript. Same pixels: on the still page at three scroll positions, 0 of 3450 cells of the frames uploaded differ (a hash of every
4th pixel of every 4th row). Installed, 5.5 minutes of the same actions: no crash, the GPU process between 277 and 328 MB of GPU
memory, the browser's at 418-422 MB after its first 90 s. Not looked at by anyone wearing the headset, and not tried with the Flatpak
Chromium, which has the same shim.

- **The GPU page faults at `5CF978A00` come all the time Steam's page moves**, not only after a restart as written below: 28 in 42
  actions in two steps, 24 in 42 straight, 2 at each turn of the wheel upwards. Harmless as far as seen.
- **Next: the frame's last pass.** After the readback each frame draws the whole page once more, 1920x1080 in RGBA (2.1 of the
  frame's 15.2 Mpixels), into an image of its own that no barrier hands to a reader: likely the "screen" of Chromium's off-screen output,
  which is never shown. A first rule, "drawn whole 60 times in a row and never read", left out other targets (1920x1088) one of
  which was then read: an old picture for a frame. Not kept. That one image has to be recognised for sure.

## 2026-12-20: black after the Steam logo while the GPU node was still inaccessible

On an installed Quest 1, the boot journal recorded 40 Adreno errors opening `/dev/kgsl-3d0` (permission
denied) between 91 and 106 s. Monado selected the headset, but vrserver's OpenXR client got
`VK_ERROR_INITIALIZATION_FAILED` creating its Vulkan instance at 96 and 102 s. The driver failed twice.
vrserver stayed up without a headset. Retrying vrcmd gave error 108 and the dashboard waited for a
vrcompositor that never started (26 session and 6 dashboard restarts at the first check).

Two udev workers timed out and were killed at 196 s. The KGSL node's permission change and udev database
timestamp were also around 196 s. With the node accessible, a Vulkan 1.1 probe as steamos succeeded even
in vrserver's mount namespace. Restarting just SteamVR through the restart lock gave `VK_SUCCESS`,
a running compositor, session and dashboard, and the wearer confirmed the UI was visible.

`holo-steam-session.sh` now writes `quest1-gpu.conf` for systemd-tmpfiles to set the existing devtmpfs
GPU and ION nodes to root:render 0660 before udev starts. The udev rules still cover later events.
On a normal reboot of the same Quest with just these rules added for the GPU, temporary stat calls
around the two systemd-tmpfiles device units measured both nodes at root:root 0600 at 3.97 s and
root:render 0660 at 4.18 s. systemd-udevd started at 4.188 s. Checked read/write access as steamos.
No KGSL permission errors. The driver got `VK_SUCCESS` at 35.39 s and the session and dashboard
stayed up without retries. Steam and SteamVR each restarted once around a separate user manager
shutdown at 24.52 s. This boot used the installed image's older service ordering and a silent splash.
The test verified permission ordering. It did not reproduce the udev timeout or measure a boot time gain.

## 2026-12-20: a fence wait before the submission reaches Adreno

`vkQueueSubmit` returns once the layer queues a job. An application can immediately wait for its fence while
the worker is still processing the submission. Adreno returns `VK_TIMEOUT` at once on a fence it hasn't seen.
Short waits then reported a false timeout. Long waits and vrclient's guarded wait (see 2026-12-02 below)
retried it in a tight loop.

The layer keeps the job at the head of the list until the driver's submit returns. A wait on a queued fence
sleeps on the worker's condition variable, with one monotonic deadline for submission and GPU completion.
For a wait for any fence, a fence already with the GPU can finish without waking the worker. When both kinds
are present, use a 1 ms recheck interval for those already submitted. A zero timeout still
polls. The special handling of the display's pooled vblank fences stays separate.

Measured on the Quest 1 through the Vulkan shim, original / patched / patched / original, three trials each.
An empty batch waited on an emulated timeline semaphore and carried the application's fence. The host either
released the semaphore after the wait returned or signalled it from another thread after about 8 ms. The
queue was drained and the fence checked before reuse. Times below are medians of six trials per build.

| Wait | Original | Patched |
| --- | --- | --- |
| 12 ms, semaphore held | timeout after 6.5 µs | timeout after 12.12 ms |
| 100 ms, release after about 8 ms | 6/6 timeouts, median 3.2 µs | 6/6 successes, median 9.34 ms |
| Wait for either that fence or an already signalled one | 6/6 timeouts | 6/6 successes |
| 500 ms, delayed release, waiting thread CPU | 10.65 ms | 0.061 ms |
| 100 ms via vrclient's guard, waiting thread CPU | 7.53 ms | 0.050 ms |

The last row used a test caller with `vrclient` in its name to exercise the existing guard. Both builds
succeeded in that case (median wall time 8.24 and 8.35 ms). `test_fdleak ev 6` kept the same six immediate
event timeouts and zero descriptor growth during the EV and EV2 cases. These were isolated processes.
No frame-rate measurement with the new layer in the running compositor. A fresh fence that the application
has never submitted still goes directly to the driver.

## How

```
steam.service -> steam-q1 (QUEST1_STEAM_GPU=1, default)
   STEAM_CEF_GPU_CMD_PREFIX=steam-webhelper-gpu, steam args -cef-disable-gpu-sandbox -cef-disable-xcomposite-workaround
 steamwebhelper (browser) --gpu-launcher='steam-webhelper-gpu'
   -> /usr/local/bin/'steam-webhelper-gpu' (symlink) -> steam-webhelper-gpu:
        LD_PRELOAD  libbionictls (hybris TLS) + libquest1_vkredirect (dlopen("…/libvulkan.so.1") -> shim)
        env         QUEST1_VKSHIM_WSI=1 QUEST1_VKSHIM_LAYER=none
        args        --use-angle=vulkan --disable-angle-features=supportsExtendedDynamicState
                    --enable-angle-features=disableFlippingBlitWithCommand --avoid_stencil_buffers
      steamwebhelper --type=gpu-process: ANGLE Vulkan -> quest1_vkshim (X11 WSI) -> hybris libvulkan -> Adreno blob
```

Pieces (sources in `src/vklayer-steamvr/`, installed by `device/holo-steam-session.sh`):

- **X11 WSI in the shim** (`quest1_wsi_x11.c`, built into `quest1_vkshim`'s `libvulkan.so.1`, enabled by
  `QUEST1_VKSHIM_WSI=1`). The Android loader under libhybris only has Android/Wayland surfaces; this adds
  `VK_KHR_xcb_surface`, `VK_KHR_xlib_surface` and a `VK_KHR_swapchain` for them, like Mesa's software X11
  WSI: swapchain images are ordinary optimal images; `vkQueuePresentKHR` submits a pre-recorded copy into
  a host-visible (cached) buffer waiting on the app's semaphores; a per-swapchain thread waits for it,
  pushes the pixels with MIT-SHM (`xcb_shm_put_image`, PutImage strips as fallback) and syncs with the X
  server (`GetGeometry` round trip, which also detects resizes -> `VK_SUBOPTIMAL_KHR`, a destroyed window
  -> `VK_ERROR_OUT_OF_DATE_KHR`). Acquire returns an idle image and signals the semaphore/fence with an
  empty submission; app queue submissions are serialized with a mutex because of that. Non-X11 surfaces
  and swapchains pass through. Generic: any Vulkan app that resolves through
  `vkGetInstanceProcAddr` (ANGLE/volk, SteamVR...) can use it with the shim; the shim does not export
  the core entry points, so apps linking `libvulkan` directly (vkcube) don't.
- Installed separately from SteamVR's shim: `/usr/local/lib/quest1-vk-steam/libvulkan.so.1` (SteamVR uses
  `/usr/local/lib/quest1-vk/`), linked with `-z nodelete`: Chromium loads Vulkan once to collect GPU info,
  unloads it, and ANGLE loads it again; a second copy of the shim crashed in the already initialized
  hybris loader.
- **dlopen redirect** (`quest1_vkredirect.c`): ANGLE opens `libvulkan.so.1` from its own directory first
  (Steam ships a Khronos loader there, which finds no ICD), so `LD_LIBRARY_PATH` is not enough.
- **GPU launcher**: Steam turns `STEAM_CEF_GPU_CMD_PREFIX` into `--gpu-launcher='<value>'` *with* the
  single quotes, and Chromium `execvp()`s that token as is; a symlink literally named
  `'steam-webhelper-gpu'` in `/usr/local/bin` (in `PATH`) makes it work. With a launcher, Chromium execs the
  GPU process instead of forking it from the zygote, so only that process gets the hybris environment.
- Device nodes: `/dev/kgsl-3d0` and `/dev/ion` group `render` 0660 (`/etc/udev/rules.d/70-quest1-gpu.rules`,
  steamos is in `render`); the GPU process also opens `/dev/hwbinder` (0666 by `60-quest1-binder.rules`).

Steam knobs found in the client binaries (`steamclient.so`, `chromehtml.so`): `-cef-use-vulkan`
(adds `--use-angle=vulkan` and features `Vulkan,DefaultANGLEVulkan,VulkanFromANGLE`), `-cef-disable-gpu`,
`-cef-disable-gpu-sandbox`, `-cef-force-gpu`, `-cef-disable-xcomposite-workaround`, env
`STEAM_CEF_GPU_CMD_PREFIX`, `STEAM_DEBUGCEF`. We do not use `-cef-use-vulkan` (Skia-Vulkan compositing in
Chromium needs more than the WSI); ANGLE-Vulkan with GL compositing is enough.

## Steam's VR pages: GPU queue limit, readback memory, memory budget

While SteamVR runs, Steam's VR UI pages are off-screen (CEF OSR): the GPU process composites each 1920x1080 frame and
reads it back for the browser process, which hands it to vrclient. Three settings of the launcher keep that from
eating the headset (measurements: docs/performance.md, 2026-11-08 night):

- `QUEST1_VKSHIM_MAX_INFLIGHT=4` (quest1_wsi_x11.c): at most 4 submissions of this process waiting for the GPU. It
  runs on the low-priority ring behind vrcompositor; unthrottled, 17-20 batches waited (Steam seconds behind the laser)
  and the buffers ANGLE frees only when the GPU is done piled up to ~700 MB more GPU memory, which froze the headset.
- `QUEST1_VKSHIM_CACHED_READBACK=1` (quest1_vkshim.c): the blob's HOST_CACHED|HOST_COHERENT memory type is
  write-combined (`test_readback`: CPU reads ~220 MB/s); it is reported without HOST_CACHED and buffers may also use
  the real cached (non-coherent) type, so ANGLE reads each frame back from cached memory (~36 -> a few ms of CPU).
- `--force-gpu-mem-available-mb=384` (was 192): Skia keeps its scratch textures instead of allocating new 12 MB ones
  every frame.

## Programs linked with the shim (2026-12-24)

SteamVR's `helloxr`, started with our environment, ended with "undefined symbol: vkGetPhysicalDeviceQueueFamilyProperties". Steam, Chromium and vrcompositor open `libvulkan.so.1` and ask it for each function; a program
linked with `-lvulkan` wants them as symbols, and the shim had eight. It has every one of Khronos' loader's now (`quest1_exports.c`): the list, `quest1_exports.inc`, is made from Khronos' registry by `gen_exports.py`, never by hand.
A symbol calls what the shim's own `vkGetInstanceProcAddr` or `vkGetDeviceProcAddr` gives, from a table per instance and device filled at the first such call: 9.2 ns a call against 7.9 by pointer on the PC. The programs that ask by name do not
go through it. A function that the driver lacks answers an error and says its name on stderr. `tests/test_vkshim_exports.py` compares the symbols with the registry and Khronos' loader, and runs a linked program on Mesa. Not tried on the headset yet.

## Adreno 512.555 blob workarounds (ANGLE features)

- `supportsExtendedDynamicState` **off**: with `useVertexInputBindingStrideDynamicState`
  (`vkCmdBindVertexBuffers2EXT` strides) every draw renders nothing - clears worked, Chromium's output was
  fully transparent black. Disabling only that sub-feature is enough; the whole extension is disabled to
  stay away from the other dynamic states of this old driver.
- `disableFlippingBlitWithCommand` **on**: `glBlitFramebuffer` from the window surface came out wrong
  (`vkCmdBlitImage` path); ANGLE enables this for Qualcomm on Android only.
- Chromium workaround `--avoid_stencil_buffers` (GPU process switch named after the workaround):
  stencil-based drawing does not work on this stack. Skia's stencil-then-cover path renderer, used for
  paths too big for its small-path atlas, filled SVG icons over their whole bounding box: most Steam
  UI icons of ~32 px and more came out as solid squares/blobs (very visible in the VR dashboard, whose
  panels are rendered at a high scale: Home/Downloads/Power menu icons, search, Stream button...).
  With the workaround Skia draws such paths (and complex clips) from coverage masks. Reproduced and
  verified with cefsimple on a page of Steam's own 36x36 icons at 16/24/32/48 px. The root cause in
  ANGLE/the blob (stencil attachment or stencil state) was not investigated further.

## Steam's xcomposite workaround

Steam's webhelper redirects its CEF windows offscreen (XComposite) and re-composites them in a
"GL Composer Thread" (SDL3 + GLX = Mesa llvmpipe again, texture-from-pixmap). With the UI rendered fast on
the GPU, that composer became the bottleneck (~2 cores while navigating). `steam-q1` passes
`-cef-disable-xcomposite-workaround` in GPU mode: CEF windows are plain X child windows and our
swapchains present into them directly. Menus/overlays (main menu, VR modal) render fine.
`QUEST1_STEAM_CEF_ARGS=` (empty) keeps the composer.

## Measurements (Big Picture, 1280x800 Xvfb, headset otherwise running Monado + xscreen)

| | GPU process | browser | renderer | Xvfb |
|---|---|---|---|---|
| before, llvmpipe, navigating the home carousel | 301 % | 30 % | 58 % | 3 % |
| Adreno + Steam composer, navigating | 84 % | 205 % (llvmpipe composer) | 116 % | 32 % |
| Adreno, no composer, idle home screen | 0-4 % | 6 % | 1-3 % | 2 % |
| before, home screen 10 min after boot (first sample, UI busy) | 228 % | 158 % | 21 % | 11 % |

cefsimple (Steam's CEF test app) on an animated page with 20 blurred/shadowed moving boxes (800x600,
`bench.sh` below): **Adreno 60 fps**, GPU process 55 % + renderer 55 %; **llvmpipe 25 fps**, GPU process
105 % + renderer 117 % - about 5x less CPU per frame. MIT-SHM upload of a 1280x800 frame costs the X
server ~0.5 ms; Xvfb is at ~30 % at 60 fps.

## Known issues

- **`backdrop-filter` content is mirrored vertically** (blurred background behind Big Picture menus and
  modals shows the page upside down). Reproduced with cefsimple and a two-color page with a
  `backdrop-filter: blur()` box (`/tmp/bd.html` in the test notes below); fine with llvmpipe. ANGLE-level
  tests of the same operations (window -> texture with `glCopyTexImage2D`, sub-rect `glCopyTexSubImage2D`
  drawn back, `glBlitFramebuffer` incl. flipped, with/without `EGL_SURFACE_ORIENTATION_INVERT_Y_ANGLE`)
  all pass, and no copy/blit reads the swapchain image, so it is in how Chromium/Skia read the root pass
  on this renderer; `forceDriverUniformOverSpecConst` and `--disable-gpu-driver-bug-workarounds` don't
  change it. Also seen: `glReadPixels` on the default framebuffer returns rows top-down while draws are
  bottom-up, which may be the same root cause (ANGLE default-framebuffer Y flip on this driver).
  2026-12-18, still there with the browser on ANGLE as shipped: cefsimple on a private Xvfb with a page red above /
  blue below and a `backdrop-filter: blur(3px)` box, read back from Xvfb's framebuffer file (pixel colours only).
  Inside the box blue above, red below (mirrored) with the GPU launcher as installed, without
  `disableFlippingBlitWithCommand`, with `supportsNegativeViewport` disabled, and without the shim's
  `NO_MUTABLE`/`MEM_CACHE`/`CACHED_READBACK`; right way up with `--use-angle=swiftshader` (its own WSI, no Adreno).
  So it comes with the Adreno driver: next suspect, Skia's or ANGLE's Adreno-5xx workarounds chosen from the
  renderer string (`--disable-gpu-driver-bug-workarounds` only drops Chromium's), to test by reporting another
  vendor/device from the shim in a test build.
- **While SteamVR runs**, the webhelper's VR overlay renderer (browser process, `logs/webhelper_vr.txt`:
  "Initializing graphics device … Loaded GL 4.5") draws with GLX on llvmpipe: ~2 cores (5 llvmpipe threads
  at 40 %). Not touched here; candidates: Mesa zink on top of this shim (needs timeline semaphores - the
  compat layer emulates them - and the X11 WSI), or an EGL/GLES path. Steam also shows "This device is
  being used in VR" over Big Picture then.
- Startup is still heavy (~1 min of 100-200 % in browser/renderer while Big Picture loads): that is
  JavaScript/layout, not rendering.
- The WSI copied every frame in full. Since 2026-12-20 it copies only the bounding box of the rectangles an app gives
  at present (`VK_KHR_incremental_present`, `quest1_damage.h`, issue #36), but Chromium gives none: measured on the
  headset with cefsimple on a second Xvfb (the test setup below), a 40 px spinner and two corner texts changing twice a
  second, then a page scrolling 3 px a frame, 60 fps in both, A/B with the shim built from main and from the branch:
  100.0 % of the pixels copied in every frame, the GPU process at 60.8 / 59.8 % of a core and Xvfb at 11.1 / 11.1 %
  (spinner), the same within noise while scrolling, and the final framebuffers byte for byte the same. ANGLE does
  enable `VK_KHR_incremental_present` on the device, and its EGL offers `EGL_KHR_swap_buffers_with_damage`, but not
  `EGL_NV_post_sub_buffer` (`logs/webhelper_gpu.txt`), which is what Chromium's partial swap uses on X11: it swaps
  whole frames, so ANGLE presents without regions. The copy pays only for apps that give them (a Vulkan app's own
  incremental present); for Chromium the damage would have to come from elsewhere (a GPU diff of the frame against
  the last one, or ANGLE reporting the post-sub-buffer extension).

## Revert / debug

- `QUEST1_STEAM_GPU=0`, and `QUEST1_FREEDRENO=0` since 2026-12-30 ([freedreno-kgsl.md](freedreno-kgsl.md)), in steam.service's environment (e.g. a drop-in
  `/run/systemd/system/steam.service.d/gpu.conf` with `[Service]` `Environment=QUEST1_STEAM_GPU=0`, then
  `systemctl daemon-reload; systemctl restart steam`) -> Mesa llvmpipe as before.
- `QUEST1_STEAM_GPU_ARGS` adds GPU-process args (e.g. `--use-angle=swiftshader`).
- Shim logging: `QUEST1_VKSHIM_DEBUG=1` (device/queue, swapchains, every 300th frame with a pixel
  sample), `QUEST1_VKSHIM_TRACE=1` (render passes/copies into and out of swapchain images),
  `QUEST1_WSI_NO_SHM=1`. GPU process stderr ends up in `~/.local/share/Steam/logs/steamwebhelper.log`;
  the Chromium GPU report in `logs/webhelper_gpu.txt`, errors in `logs/cef_log.txt`.
- Tests (headset, sources in `src/vklayer-steamvr/`): `test_wsi_x11` (raw Vulkan through the WSI, reads
  the window back; `reload` arg = Chromium's unload/reload), `test_angle_x11` (Steam's ANGLE on an X
  window: `TEST=clear|draw|copy|blit|flipblit|backdrop`, `ORIENT=1`). `test_wsi_damage_x11` (an app that gives its changed
  rectangles: the window must be its scene pixel for pixel, and a frame that says only an 8x8 rectangle changed changes
  only that one; 2026-12-20, with the shim from this branch: no wrong pixel with and without MIT-SHM, the partial copy
  ran, the rectangle's rows without MIT-SHM; the shim from before copied everything). Run them as steamos on a second
  Xvfb (`Xvfb :2 -fbdir /run/xvfb2`) with the same environment as `steam-webhelper-gpu`
  (and `ANGLE_FEATURE_OVERRIDES_DISABLED=supportsExtendedDynamicState` for the ANGLE test).
  cefsimple: `steamrtarm64/cefsimple --no-sandbox --disable-gpu-sandbox
  --gpu-launcher=/usr/local/bin/steam-webhelper-gpu --user-data-dir=/tmp/cefs --url=…` on `:2`.

## The browser process on ANGLE (2026-11-16, tried, not shipped)

What the browser process does with Steam's VR pages (read in steamwebhelper, arm64): an SDL3 desktop OpenGL 4.3 context
on a hidden 1x1 window (GLX: host libglvnd, Mesa llvmpipe; Xvfb has no DRI3), one RGBA8 texture per overlay
(`glTexImage2D` with no pixels), and per CEF paint a `glTexSubImage2D` of the whole BGRA frame (the dirty rect is not
used, no PBO), then `IVROverlay::SetOverlayTexture` with that OpenGL texture. No setting picks another way;
`SetOverlayRaw` takes ~200 px at most. vrclient, in that process, shares an OpenGL texture with vrcompositor through
`GL_EXT_memory_object_fd`; steam.service hides those from llvmpipe, so it takes its fallback: a blit and a
`glGetTexImage` into shared memory, on llvmpipe's threads. Mesa's zink is no way out: no GLX visual on Xvfb, and on
EGL its screen fails on this Vulkan 1.1.128 driver with no message (after our shim's `VK_EXT_debug_utils`, which the
blob refuses, is hidden).

Tried: the browser process (steamwebhelper without `--type=`) given the stream client's ANGLE libEGL.so.1/libGL.so.1
(`quest1_streamclient.c`), in a directory of its own (the stream client's fake libdrm.so.2 breaks libcef:
"undefined symbol: drmPrimeHandleToFD"), with `SDL_VIDEO_FORCE_EGL=1`, its RGBA textures made `GL_BGRA_EXT` (OpenGL ES
refuses BGRA pixels into RGBA storage) and ANGLE's `disableFlippingBlitWithCommand` (vrclient's copy into the shared
texture is upside down, and the blob's flipped `vkCmdBlitImage` left the panel flat grey). Then "Loaded GL 3.1", no
llvmpipe thread, the panel right (colours and orientation checked with test boxes). With a small box animating on the
main page for 20 s: the browser 20 % of a core before, 8-13 % after; vrcompositor at 71.6-71.9 fps instead of
61-66 (its CPU upload of the shared memory is gone). vrclient's semaphore still fails ("Failed to get cross-process
semaphore FD -1000072003", glFinish instead), as in the stream client. But ~5 minutes in, vrcompositor's context hung
the GPU (`gpu fault ctx 3`, "GPU hang detected", right after a "Wait for global ctx=5 ... error=-110" on a context
being destroyed; VK_ERROR_DEVICE_LOST, SteamVR restarted): the only GPU hang of that boot. Not shipped. Suspects: a
shared texture freed or replaced by vrclient (overlay reallocation) while vrcompositor still read it, with no
semaphore between them. The patch is not in the repo; the pieces above are what it needs.


### The browser process on ANGLE, again (2026-12-02, not shipped)

Tried again (`tools/headset-dev/browser-angle.patch`, the pieces above plus what follows), panels on, Steam's VR page
with a box animating (`pagebench`) and a pointer sweeping its tiles (`hoverlat`, Event Timing over CDP):

- Steam's VR page 18-20 -> 35-55 fps, the browser process 48 -> 10-20 % of a core, vrcompositor 71.6-71.8 fps.
- **Washed out** (user, worn): vrclient makes the texture it shares with vrcompositor `VK_FORMAT_R8G8B8A8_SRGB` /
  `GL_SRGB8_ALPHA8` and fills it with `glBlitFramebuffer`. Desktop OpenGL copies the bytes (GL_FRAMEBUFFER_SRGB off);
  OpenGL ES always encodes into an sRGB target, so the page's pixels, already sRGB, were encoded twice. Taking that
  texture as RGBA8 in `glTexStorageMem2DEXT` copies the bytes as they are (darkest tenth of the dashboard 23 -> 9 of
  255; user: fixed).
- **vrclient's 100 ms wait.** `CVRCompositorSharedTextures::EndCommandBuffer` (vrclient, 2.19.3) waits 100 ms for its
  copy (`vkWaitForFences`, 0x5f5e100 ns), then logs "Timed out waiting for gpu!" and goes on as if it were done. With
  Steam's processes below vrcompositor on the GPU, 100 ms is often not enough (one wait took 1048 ms). The compat layer
  now makes vrclient's short waits wait until the GPU is done (5 s at most; `quest1_compat_sync.c`, kept: Steam
  Link's stream client takes the same path).
- **Hover latency** 30 -> 160-280 ms (median: 37 ms before the event reaches the page, 0 of processing, ~130 waiting
  for the frame to be shown). The browser's slow CPU copy had kept Chromium from making more frames than the GPU could
  take; on ANGLE every stage queues. Not changed by the GPU process's queue (`MAX_INFLIGHT` 2), nor by the browser's
  GPU priority raised to vrcompositor's.
- **GPU page faults** (`kgsl_iommu_fault_handler`, read translation fault), always at the same address, in the
  contexts of Steam's GPU process, vrcompositor and once Monado (the fault's CIDR is the process id): bursts of a few,
  mostly in the minutes after Steam starts. Not the GPU process's `NO_MUTABLE` nor `MEM_CACHE` (each turned off: still
  there). Then vrcompositor crashed (SIGSEGV in the Adreno driver, vulkan.msm8998.so +0xc7a98, a null object at
  +536) 6 minutes into a soak, and once more at the same place 1 minute after the browser went back to llvmpipe
  (Steam restarting). Back on llvmpipe, a 15-minute soak (same hover and animation loop) gave no fault and no crash.
  Not shipped.

GPU budget behind it (kgsl trace, dashboard shown, nothing moving): vrcompositor 69 % of the GPU (8.9 ms a frame in
scene mode, 52 passes), Monado 17 %: ~2 ms a frame are left for Steam, whose frames (~11 ms of GPU at LOW priority)
then span several vsyncs. A faster Steam UI needs that GPU first (docs/todo.md).

### The browser process on ANGLE, shipped (2026-12-15)

**What hung the GPU: the shared texture was imported in another layout than vrcompositor's.** vrclient, in the
browser, draws each paint into a texture that vrcompositor allocates and exports (OPAQUE_FD), and imports it into
OpenGL with `glTexStorageMem2DEXT`. vrcompositor makes it `R8G8B8A8_SRGB` with usage TRANSFER_SRC, TRANSFER_DST,
SAMPLED and COLOR_ATTACHMENT and no flag, and the Adreno driver compresses such an image (UBWC). ANGLE made its side
with every usage the format allows, STORAGE included, and `MUTABLE_FORMAT` without a list of view formats (ANGLE
does not use VK_KHR_image_format_list on this driver). The compat layer, given a test probe that logged every image
made for external memory and the driver's memory requirements of each combination of parameters (1920x1080, 11
mips):

| image | size | alignment |
|---|---|---|
| vrcompositor's export (sRGB, usage 0x17, no flag) | 11318092 | 4096 |
| vrclient's own Vulkan import (sRGB, 0x17, MUTABLE with the list sRGB/UNORM) | 11318092 | 4096 |
| ANGLE's import (UNORM, 0x9f, MUTABLE without a list) | 11066892 | 64 |
| ANGLE's import with STORAGE only, or MUTABLE without a list only | 11066892 | 64 |
| ANGLE's import without STORAGE, MUTABLE with the list (UNORM or sRGB) | 11318092 | 4096 |

So ANGLE wrote plain pixels where vrcompositor read compressed blocks and their metadata. The import now goes through
`glTexStorageMemFlags2DANGLE` (GL_ANGLE_memory_object_flags, `src/v4l2shim/quest1_angle_egl.c`): every usage but
STORAGE, and `MUTABLE_FORMAT` with the list of the image's UNORM and sRGB forms. The probe then showed ANGLE's imports
at the exporter's size and alignment for every overlay (1920x1080, 1800x120, 450x1200), and the panel right in a
snapshot. Steam's stream client imports through the same function and had the same mismatch (sRGB, usage 0x9f): it gets
the same fix. The compat layer logs an import whose image is not the size of the memory it is given ("likely not the
exporter's layout"); none since.

This was taken at first for the cause of the hangs below. It was not: with it fixed, the GPU hung again 18 minutes into
a soak. It is a real fault all the same, and the fix stays.

**What hung the GPU: Steam's GPU process slowed down by the browser on the same kgsl ring.** In both runs of the
browser on ANGLE (2026-11-16 and 2026-12-15, three times in two 45-minute soaks) Steam's ring stopped while the others
ran: `q1hang: D for >5 s: ... adreno_ringbuffer_waittimestamp` in Steam's GPU process or the browser, Monado at 71.8
fresh frames a second through the 30 s that followed, then `adreno_drawctxt_detach| Wait for global ctx=N ...
error=-110`. kgsl waits up to 30 s for the ring of a context being destroyed (`adreno_drawctxt_detach`), and on that
timeout it resets the GPU (the `gpu fault ctx 1` of Monado and the `GPU PAGE FAULT ... pid=0 CIDR=0x0` that come with
it are the reset's, not the cause). Monado then lost its device (`warp: vkQueueSubmit: -4` at every frame until it was
restarted). Nothing in the snapshots looked corrupted, before or during the stall: the panel only stopped changing.

The rings, from the kgsl contexts: Monado 1 (priority 4), vrcompositor 2 (8), Steam's processes 3 (12, the LOW the
compat layer and the Vulkan shim give them). kgsl traces (`tools/headset-dev/ktab.sh`, `ktab.py`, `kgslwatch.py`) of
the same load, the VR page animated (`pagebench.sh`), panels on:

| | Steam's GPU process: batches a second | its longest batch, in its ring's time | ring pauses |
|---|---|---|---|
| browser on llvmpipe | 23 | 16 ms | none |
| browser on ANGLE, both on ring 3 | 8-13 | 150-640 ms (seconds now and then) | 2-4 s about every minute, once 30 s |
| the same, vrcompositor idle (2 fps) | 52 | 23 ms | none |
| browser on ANGLE on ring 2, GPU process on ring 3 | 24 | 17 ms | none in 20 minutes |

Ring 3 got its usual share all along (~28 % of the GPU, slices of 2-4 ms between vrcompositor's and Monado's batches),
but a batch of the GPU process took ten to thirty times its own cost of that ring's time, only with the browser's batches
next to it on that ring and vrcompositor running. Why was not found. Ruled out: GPU page faults (`kgsl_mmu_pagefault`:
none), the blob's tiled rendering (`RenderMode=Direct` for Steam: still 170 ms), the number of preemptions
(`tools/headset-dev/vrcompositor-one-burst.patch`: 347 -> 252 a second, slices 2.1 -> 3.8 ms, the same), a frame rate
cap on the page (CEF's `--off-screen-frame-rate=24`: still 150 ms).

So the browser process keeps its GPU priority (`quest1_compat_device.c`, `steam_browser_process()`): its work goes on
vrcompositor's ring, Steam's GPU process stays on the low one. Its batches are small (3.6 ms in the median, 7 at most,
~12 a second): vrcompositor 71.6 fps. On that ring ANGLE frees the buffers of its uploads about once a frame and
allocates them again (perf: `__dma_flush_range`, `memset`, page faults, the browser at 45 % of a core), so the browser
also gets the Vulkan shim's memory cache (`QUEST1_VKSHIM_MEM_CACHE`, as Steam's GPU process): 27 %.

What else was read again:

- **The GPU page faults are Steam's GPU process's, at every Steam start, ANGLE or not.** On 2026-12-15, with the
  browser on llvmpipe, the kernel had logged 38 since boot, all at the same address (`5CF978A00`), all from
  steamwebhelper, in bursts in the minutes after each Steam restart. The 2026-12-02 soak saw them start with Steam and
  blamed the browser.
- **vrcompositor's crash** of 2026-12-02 (SIGSEGV in the Adreno driver) came once with the browser on llvmpipe too,
  right after a Steam restart; vrcompositor 2.19.3 frees a dashboard overlay's texture twice when the overlay is
  destroyed (docs/streaming.md, "The crash at a stream's end"), and a Steam restart destroys its overlays. Not proven
  (no dump is left).
- libquest1_memtrim.so (`src/memtrim/quest1_overlayupload.c`, 2026-12-03, for llvmpipe) turns the format of the
  browser's `glTexImage2D` into `GL_BGRA` before ANGLE's libEGL sees it; the BGRA texture of the 2026-12-02 patch only
  took `GL_RGBA`. Both are taken now.
- `RenderMode=Direct` for Steam (the 2026-11-08 test froze the headset) ran twice a few minutes without trouble this
  time, but brought nothing, so it is still not set.
- The kernel's debugfs (`/sys/kernel/debug/kgsl/kgsl-3d0/ctx/N`) shows `priv: detached` on live contexts too.

So the browser (steamwebhelper without `--type=`) draws with ANGLE: `src/v4l2shim/quest1_streamclient.c` starts it
again with `/usr/local/lib/quest1-steambrowser` first in its library path (libEGL.so.1 and libGL.so.1 are
libquest1_angle_egl.so, links made by device/holo-steam-session.sh), `SDL_VIDEO_FORCE_EGL`, BGRA textures, vrclient's
sRGB texture filled as it is, ANGLE's own flipped copy and the memory cache. `QUEST1_STEAM_BROWSER_ANGLE=0` in
steam.service's environment keeps llvmpipe. `webhelper_vr.txt` says "Loaded GL 3.1" (llvmpipe: "Loaded GL 4.5").

Measured on one boot, panels on, nobody wearing it, the dashboard shown with the library (its focused tile pulsing),
`pagebench.sh` (a box animated on the VR page, 15 s, three runs) and `hoverlat.py 3` (the pointer sweeping the page's
tiles over CDP; Event Timing, input to next paint):

| | llvmpipe | ANGLE (as shipped) |
|---|---|---|
| Steam's VR page, frames a second | 21.6-24.6 | 21.8-24.9 |
| browser process CPU | 47-50 % | 26-28 % |
| Steam's GPU process CPU | 64-70 % | 58-63 % |
| vrcompositor | 71.4-71.7 fps | 71.6-71.8 fps |
| hover, input to next paint | mean 223 ms, max 384 | mean 206 ms, max 384 |

The 35-39 frames a second the page drew on ANGLE with the browser on ring 3 were the queue filling up, not a frame
rate the ring could keep: the page's frame costs ~1.15 % of the GPU (GPU process and browser, vrcompositor idle), and
ring 3 gets ~28 %. The hover latency of 2026-12-02 (30 ms on llvmpipe) was not seen again on either: every event took
16 ms or more. Left open: that latency, and the frame cost itself (docs/performance.md). The browser's environment
reaches its children, so Steam's GPU process also gets `ANGLE_FEATURE_OVERRIDES_DISABLED=supportsExtendedDynamicState`;
this changes nothing (checked 2026-12-15): `steam-webhelper-gpu` already passes
`--disable-angle-features=supportsExtendedDynamicState` (the diagram at the top), with or without the browser on ANGLE.

Soak of the shipped configuration (30 minutes, panels on, `bangsoak.sh`: the quick settings and streaming popups opened
and closed, the dashboard hidden and shown every third round, the page animated; `kgslwatch.py` alongside): 34 rounds,
no pause of Steam's ring of 2 s or more, no GPU hang or reset, Monado's device never lost, vrcompositor 71.61 fps on
average (1 of 450 samples under 70), the browser 28 % of a core, six snapshots of the dashboard (two with a popup open)
drawn right. A 20-minute soak before it, the browser at the default priority without the memory cache: the same, no
pause, vrcompositor 71.64 fps.

#### SteamVR restarts crashed the browser process (2026-12-15, night; fixed)

With the browser on ANGLE, every SteamVR restart crashed Steam's browser process 2-3 times (8 restarts that day, 0 with
llvmpipe in the same test), and Steam's VR UI reloaded until SteamVR was back. Two causes, both in what
`quest1_angle_egl.c` gives the browser:
- **vrclient's GL semaphores.** vrclient (2.19.3, `CVRSharedGLTexture`) uses GL/Vulkan interop semaphores when all
  seven `GL_EXT_semaphore(_fd)` functions are found. ANGLE has them, but vrclient's Vulkan semaphore is a binary one
  exported as an OPAQUE_FD, which the Adreno blob cannot export (the layer emulates that for timeline semaphores only).
  The first frame's attempt failed ("Failed to get cross-process semaphore FD -1000072003 ... falling back to
  glFinish()"), and that failure pushed a null entry into the texture's in-flight list, which its destructor
  dereferenced in `VR_Shutdown` (core: `CVRSharedGLTexture`'s destructor, reached from `VR_ShutdownInternal`). The shim
  no longer gives those functions: vrclient takes the glFinish() path from the start, as every later frame already did.
- **Steam's desktop compositor.** Without SteamVR the browser moves its pages to its GL compositor
  (`browsercomposer_gl.cpp`, "GL Composer Thread"), which loads GLX through a glad loader and calls
  `glXQueryVersion` and `glXQueryExtensionsString` unchecked; both were NULL (core: a call to address 0 from that
  thread, with `glXQueryExtensionsString(dpy, 0)`'s arguments). The shim now answers GLX 1.4 with no extensions and a
  stub that fails (returns 0) for every other GLX function; the compositor finds nothing to draw on and the browser
  waits for SteamVR.
Checked: three SteamVR restarts in a row, no crash, the same browser process throughout, Steam's 9 VR pages there
after each; vrclient's log without the semaphore fallback line.

#### Window surfaces left at each SteamVR restart (2026-12-15, night)

Steam's browser process held 862 MB of KGSL memory after an evening of SteamVR restarts, more than vrcompositor (378).
Its allocations (`/sys/kernel/debug/kgsl/proc/<pid>/mem`) were 45 sets of three: a 1280x800 image (4,124,672 bytes,
UBWC), a 4,096,000-byte host buffer, and a 4,096,000-byte `vk_cmdbuffer`, in runs of three sets: the swapchains of
our X11 WSI (`quest1_wsi_x11_swapchains.c`), whose images each had a host buffer for the copy to X and a recorded
copy, for which the Adreno blob allocates a staging buffer as large as the image (a copy out of a UBWC image). With the
browser on ANGLE, each of Steam's SDL windows gets an EGL window surface, so a swapchain.

- **Each SteamVR restart leaves three of them.** A Steam restart starts with none (the browser at 297 MB, the system's
  KGSL `page_alloc` 951 -> 415 MB); one SteamVR restart later the browser has 9 images of 1280x800 more (+112 MB),
  while no X window of that size exists any more (Xvfb's tree: 21 windows, none 1280x800). Steam makes desktop windows
  while SteamVR is away and keeps their surfaces; not ours to change.
- **None of them ever presents.** The WSI now makes an image's host buffer and records its copy at the image's first
  present (`img_ready`), not with the swapchain. Same test with it: after a SteamVR restart, 9 images and 0 buffers;
  the browser 342 MB instead of 413, `page_alloc` 396 instead of 492 MB. A restart costs 36 MB instead of ~108.
- **Of each three images two give their memory back now** (2026-12-27). Read from Steam's browser process while it ran: of all its
  1280x800 swapchains whose window was gone, one image was acquired, none was ever presented. 10 s after such a window goes, the
  images that Steam has not acquired lose their memory (`unused_let_go`); the app may not touch those, and an acquire says out of date from then on.
  The acquired one stays: Steam may still draw into it, and a GPU page fault there would end its browser process. The window is asked
  for over a connection of our own, as Steam may have closed its. `test_wsi_x11 60 unused` checks the cases on the headset.
  Steam started anew, then SteamVR restarted three times, read 65 s after each. Without the change (a first version of it, which gave nothing back): 9, 18
  and 27 pictures, the browser 336, 379 and 419 MB. With it: 3, 6 and 9, and 312, 332 and 348 MB. So a restart costs 16 to 20 MB instead of about 41. Steam and
  SteamVR stayed up; the known page faults at `5CF978A00` came at six moments in both runs.
- **And the acquired ones lie in the same memory** (2026-12-27). That third image, 3.9 MB for each window and 12 MB for each restart of SteamVR, cannot be freed. But a window that has shown nothing needs no
  picture of its own: the first image of all such windows of Steam's is one memory (`park`). At its first present a window's frame goes out as always, then its swapchain is out of date, and the next one has
  memory of its own. `test_wsi_x11 60 unused`, copied to the name `steamwebhelper`, checks it (`tests/test_vkshim_exports.py` does so on Mesa's software driver; it passed on the headset too, chosen by a switch then). It ran on the headset through the
  night's tests; the megabytes after several restarts were not measured again.
- Checked: vkcube through the shim (`QUEST1_VKSHIM_DEBUG=1`): frames presented, their sampled pixels non-zero and
  changing, a swapchain recreated after out-of-date; no core.
- Found on the way: after a good submission, present tested `r != VK_SUCCESS` to replace the image's fence, and `r` was
  `VK_SUBOPTIMAL_KHR` whenever the window's size differed from the swapchain's: the fence of a copy still running was
  destroyed, and the present thread could read the buffer before the copy ended. It now tests whether it submitted.

#### The latency left, measured end to end (2026-12-15, night)

- **The real latency is ~100 ms, the same on both renderers.** `e2elat.py` (with `e2elat-probe.patch`: Steam's browser
  logs when its upload of a page frame carries a colour change made over CDP), panels on, same boot, two runs of 30
  changes each way: ANGLE median 101-105 ms (p90 115-126), llvmpipe 99-100 ms (p90 127-129); 72-81 ms at best. The
  3 December's llvmpipe figure was 126-129 ms. Event Timing's "input to next paint" (`hoverlat`, ~210 ms) counts about
  twice as much: in Steam's off-screen views its paint time is not when the frame reaches the overlay. The 30 ms of
  2026-12-02 was not a comparable measure.
- **Not the GPU process's queue.** `QUEST1_VKSHIM_MAX_INFLIGHT` 2, 8 and 4 (in that order, one boot, Steam restarted
  for each, the value checked in the process's environment): page 22.7-23.0 / 21.9-24.6 / 21.2-24.2 fps, hover 213 /
  220 / 210 ms, popups drawn in 0.7-1.7 s alike, vrcompositor 71.4-71.7 fps. 4 stays.
- **Where it goes**: a page frame is ~15 ms of GPU alone, ~45-50 ms of wall time on Steam's ring (it gets about a
  quarter of the GPU next to vrcompositor), then the readback and the browser's upload. A change waits for the frame in
  flight, then is drawn in the next one.
- **The page's resolution is not ours to change** (wrong, 2026-12-25: Steam's scripts choose it, with a flag they give the window as they open
  it; docs/performance.md, "Steam's page at 1280x720"). Steam's VR views are 1280x720 CSS pixels at a device scale of 1.5
  (1920x1080 frames), probably more than the panel resolves at the dashboard's size, and the frame's GPU cost follows
  its pixels. The scale is not Steam's Display Scaling setting (`flCurrentDisplayScaleFactor`, 0.95 here for the
  1280x720 X screen) nor CEF's forced scale (Valve's CEF exports `cef_set_force_device_scale_factor`; Steam does not
  call it): Steam's render handler returns it (`get_screen_info`). Valve's CEF 126 ("6478v") is not the public one
  (its `cef_client_t` is 208 bytes, the public 126 headers say 192), so reaching that handler would mean guessing
  Valve's layout, which a Steam update can change. A CDP override (`Emulation.setDeviceMetricsOverride`, scale 1)
  changes the page's `devicePixelRatio` but not the frames (still 1920x1080) nor their cost: no test of the gain.

## Steam VR page frame cost: UBWC and the readback allocation (2026-11-17)

Measured with the kgsl trace (uncontended = vrcompositor stopped for 2 s, so the batch times are the GPU's own) and a
shim that logs every render pass (`vkCmdBeginRenderPass`, areas, draws, load/store ops): a frame of Steam's 1920x1080
VR page is 2 GPU batches, ~40 render passes (22 Mpixel, 13 of them 1920 wide, 80 draws in all), 23.7 + 1.1 ms. It is
memory-bound, not draw-bound: ~1 ms per Mpixel of pass area. ANGLE creates every image with
`VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT`, which the Adreno blob does not UBWC-compress. `QUEST1_VKSHIM_NO_MUTABLE=1`
(quest1_vkshim.c, set by steam-webhelper-gpu) drops the flag on optimal colour attachments without external memory:
the heavy batch is 11-12 ms, Steam's GPU submissions 23.0 -> 35.6 a second (animated page, 3 x 3 s, steady state;
pages look right in a vrcompositor snapshot). The same flag removal in vrcompositor's process changed nothing (7.7 vs
7.8 ms).

Second limit, the CPU of the GPU process's main thread (58-61 % of a core at ~18 fps, 100 % at the ~29 fps it reaches
with the GPU free): perf shows 35 % in the kernel, and the shim's trace shows why: every frame Chromium allocates and
frees an 8.3 MB readback buffer (vkAllocateMemory 6.8 ms on average, up to 14.5 ms; kernel memset + cache
invalidate), 4 MB buffers 3-6 ms, and ~75 `vkFlushMappedMemoryRanges` of 64-1000 bytes (25-200 us each, 8 % of the
thread). `QUEST1_VKSHIM_MEM_CACHE=1` keeps freed allocations of 1 MB or more for the next one of the same size
(<= 4 per size, 48 MB, dropped after 3 s idle): 35.6 -> 39.6 submissions a second, uncontended 57 -> 68.

What does not help: GPU priority of Steam equal to vrcompositor's (`QUEST1_COMPAT_KEEP_PRIORITY`: Steam 42 batches/s but
vrcompositor falls to 44-57 fps), a bigger Skia budget (768 MB: no change), dropping backdrop filters/masks/shadows
in the page (each 2-5 ms of the 24, no visual-neutral choice). The GPU is shared 56 % vrcompositor, 19 % Monado, the
rest Steam, so 30 fps needs the Steam frame under ~7 ms GPU or less vrcompositor/Monado work.

Both flags are off again (same day): worn, Steam's UI showed corruption everywhere, white flashes and missing
pictures (the avatar, the sidebar), and the kernel logged GPU page faults from steamwebhelper (48 in one 90 s
hover/scroll run, none in four later runs with any combination: intermittent). Without the flags the user found
the UI clean. A likely cause for NO_MUTABLE: ANGLE does view some images in another format (sRGB/UNORM pairs), which
the flag promises it won't; MEM_CACHE reuses memory the GPU may still read. To find out which one, and a safe form
(e.g. drop the flag only for formats with no view of another format), before turning either back on.

Both back on (2026-12-02). The corruption of that day was, at least mostly, the V4L2 shim's stale fds (next section,
fixed the same evening), which gave the same white panels and missing pictures. The shim now keeps the images it made
without the flag and logs, once per format pair, any view of one in another format and any format list with another
format in it (`CreateImageViewNoMutable`, `quest1_vkshim.c`). Panels on, nobody wearing it, `pagebench.sh` (dashboard
shown, a box animated on the VR page, 15 s, three runs each, same boot): without the flags the page drew 9.5 / 8.8 /
11.1 fps; NO_MUTABLE 13.6 / 13.1 / 14.4; NO_MUTABLE and MEM_CACHE 20.5 / 18.0 / 18.6; vrcompositor 71.4-71.7 fps in
all. Nothing logged by the shim (ANGLE views those images in their own format only); GPU page faults of steamwebhelper
only within a minute of a Steam, SteamVR or Monado restart, as many without the flags; Steam's page crisp in cropped
snapshots (text, pictures, prices); no new error in `cef_log.txt`. Set in `steam-webhelper-gpu`
(device/holo-steam-session.sh). To judge worn: Steam's UI and the dashboard for corruption or white flashes.

## White panels, missing text and pictures: the V4L2 shim's stale fds (fixed 2026-11-17)

The corruption that stayed with both flags off (whole panels white, the sidebar missing, pages without text or
pictures, in Steam and in the dashboard) was the webhelper's GPU process losing its shared memory. Its
`logs/cef_log.txt` had thousands of `raster_command_buffer_stub.cc: Failed to map shared state buffer`, then
`glRasterCHROMIUM: Can not read paint buffer`, `Invalid font discardable handle`, `Invalid shm for discardable
handle`, `Can not read transfer cache entry data`: no raster context for a renderer (a white panel), no glyphs (text
gone, the DOM still had it), no decoded images. strace showed no failing `mmap` at all.

`libquest1_v4l2.so` (Steam's encoder and stream-client shim, src/v4l2shim) is preloaded into the Steam client and so
into every webhelper process. Chromium's GPU process probes the venus decoder (Steam enables `V4L2VideoDecode`); the
shim tracks that fd as a decoder, and Chromium closes it without going through the shim's `close()`. The number then
went to a shared memory region, and the shim served its `mmap` as a decoder buffer: EINVAL, no system call. The
bursts came with each Remote Play start (2800 failures at 18:32 for one session) and at startup.

Fix (quest1_v4l2.c `find()`, quest1_vdec.c `q1dec_find()`): an encoder or decoder remembers the device and inode its
fd was opened on, and a lookup that hits checks them with `fstat`; a stale entry is forgotten and logged
("fd 68 is no longer the decoder (closed behind the shim): forgotten", seen in steamwebhelper.log right after the fix).
No cost when no encoder or decoder is tracked.

## A streamed game's close crashed Steam's browser process: a double free in steamwebhelper (2026-12-02)

User report: closing a game streamed from the PC crashes Steam on the headset. Reproduced without anyone wearing the
headset: `steam steam://rungameid/<appid>` as `steamos` starts the stream, the game is closed on the PC, and
steamwebhelper's browser process aborts a moment later in glibc ("corrupted double-linked list", "smallbin double
linked list corrupted", or a SIGSEGV on a C++ object with a garbage vtable), most often inside the Adreno driver
under vrclient's next overlay upload (vkResetCommandBuffer / vkBeginCommandBuffer): the heap was already broken.

Found by A/B on Steam's preloads (a copy of steam-q1 in /run, one cycle of stream and close each):
- it happens only when Steam's web UI believes it runs under gamescope (src/gamescopeid's answer, kept for the quick
  menu's Performance tab): 7 crashes in 7 closes with it, 0 in 9 without it (and 0 in 2 with the library loaded but
  answering no). memtrim, rpspectator, the V4L2 shim, the lazy KGSL ring and the compat layer's asynchronous
  submission were each ruled out;
- in that mode the UI makes an OpenVR dashboard overlay browser for each running game (`overlayBrowserInfoForVROnSteamOS`:
  `browserType=2`, `pid=<appid>`), and the crash follows its close ("vroverlay_uid<appid>: Applying safe browser
  shutdown workaround"; disabling that workaround, `STEAM_DISABLE_BROWSER_SHUTDOWN_WORKAROUND=1`, changed nothing).

Cause (steamwebhelper of client build 1794536281, disassembled, then traced with gdb `dprintf`s on the browser
process): each browser drawn into a SteamVR overlay keeps a 12-byte holder of the OpenGL texture its pages are uploaded
through (browser +1408: texture id, width, height). Destroying the overlay (0x242e08 -> 0x242a38) frees the holder
(0x246a88: glDeleteTextures, then operator delete) and leaves the pointer; the browser's destruction frees it again
through the same function (0x23fef0 -> 0x246a88). The trace showed the same pointer freed from 0x242b1c and then from
the destructor, and the SIGABRT right after. On the Steam Frame the holder is never made: steamwebhelper runs with
`--prefer-gamescope-composer-vr` and gamescope composes the overlays (the upload, 0x240140, returns at once). Here,
without gamescope, the overlays go through that CPU/OpenGL upload, where the double free is.

Fix (src/memtrim/quest1_overlayholder.c, in libquest1_memtrim.so, preloaded into Steam): free() is wrapped, and a
free whose return address is the one right after the holder's operator delete (which branches straight to free) is
not done; the holder's texture id is zeroed, so that the second pass deletes texture 0 (ignored by OpenGL) and frees
nothing. 12 bytes are kept per overlay closed or resized. The instructions there are checked once at the start; any
other steamwebhelper build leaves free() alone and logs "overlay holder guard off". Checked: with the UI in Frame
mode, 3 stream closes, 3 holders kept ("q1-memtrim: overlay texture holder ... kept" in steamwebhelper.log), no
browser crash. Left open (docs/todo.md): vrcompositor crashed in one of those closes.

## SteamVR restarted alone (no longer breaks Steam's VR UI, 2026-11-29)

On 2026-11-11 a SteamVR restart with Steam kept running left the dashboard with its lower half empty and no bottom
bar (steamwebhelper's GPU process took GPU page faults as vrcompositor stopped; restarting Steam fixed it). Checked
again 2026-11-29 (`quest1-frame restart` through the lock, Steam left running): the new vrcompositor came up at
71.7 fps and a snapshot of the dashboard panel (`snapcrop.py`) showed the whole library with its bottom bar, as
before the restart; no GPU page fault at the restart (that boot's only ones were steamwebhelper's at Steam's start,
132 s after boot).

## The GPU page fault at each SteamVR stop: Steam's GPU process, at an address it never had (2026-12-18, issue #74)

Every SteamVR stop logs a few `GPU PAGE FAULT: addr = 5CF978A00 ... name=steamwebhelper` (read translation fault)
about 3 s after SteamVR's processes exit. The guess until now was a read of a vrcompositor texture that Steam's
browser process (which holds vrclient) had imported and freed in the teardown. A capture rules it out.

**How it was caught.** `quest1-frame stop` through the lock, nobody wearing the headset. A script copied the kgsl
tables (`/sys/kernel/debug/kgsl/proc/<pid>/mem` and `sparse_mem`) of both steamwebhelper processes that have a GPU
context, every 70-100 ms, and followed the kernel log (`dmesg -W`) until the fault, with uptime stamps on both.

- **Whose fault it is: Steam's GPU process.** The fault line's `CIDR` is the process id (0x97061 = the GPU
  process's pid), and every CIDR in this boot's log comes with its own `TTBR0`, so the kernel names the process whose
  page tables took the read. The 5 Steam GPU processes of the boot (one per Steam start) all faulted at this same
  address, 3 to 29 times each.
- **When**, from the moment SteamVR's processes had left the GPU (t = 0):
  - +0.1 to +0.4 s: the browser process tore down its Vulkan device (275 -> 160 allocations, its 22 imported `ion`
    buffers among them);
  - +0.7 s: it made a new one (191 allocations), then nothing changed in it;
  - +3.2 s: the fault, in the middle of a burst of the GPU process's own allocations (819 -> 872 in 0.3 s: Steam
    drawing its pages again once VR is gone).

  The browser process's imports were freed 2.9 s before the fault, with no fault then.
- **What it reads: an address it never had.** No allocation of either process covered 0x5CF978A00 in any of the
  72 copies, nor any sparse binding. The highest GPU address in use was 0x514a7e000 in the GPU process
  (0x52402c000 in the browser process). The read is 3 GB above anything either one ever mapped. It is not a buffer
  freed too early: the GPU reads an address that was never valid in this process. The 2026-12-02 soak saw the
  same address in vrcompositor's and Monado's contexts too. A constant address, never allocated, in several
  unrelated processes points at Qualcomm's Vulkan driver (`vulkan.msm8998.so`) or the code it builds, and not at
  Steam's own memory. Nothing of ours can change it without patching Meta's binary, which this project does not do.
- **Harm: none from the fault itself.** A translation fault on a read does not stop the GPU here
  (`ft_pagefault_policy` 0), and no GPU hang was logged. The three crashes of Steam's browser process that night came
  right after SteamVR restarts too, but they had another cause: the next section.

Seen in the same log, not chased further: 195 lines of another address, `51C275000`, between 00:01 and 00:11 that
night, in Monado's and q1-ptprovider's contexts only, while Meta's stack was being restarted with its cameras left
off (the ovrstub bug fixed that night, docs/tracking-6dof.md). Neither process ever mapped that high
(0x503b18000 and 0x50182e000), and none came after the fix.

## Steam's browser crashed after a few SteamVR restarts: the layer's table of 8 instances (fixed 2026-12-18)

Three crash dumps of Steam's browser process in one evening (`/var/lib/q1-cores`, read with gdb on the headset), each
about 25 s after a SteamVR restart: SIGSEGV at address 0, called from vrclient.so (SteamVR's client library, loaded
into Steam), the same place each time. The pointer it called was the `vkEnumeratePhysicalDevices` entry of vrclient's
own table of Vulkan instance functions, and it was NULL. In that table, every function our layer wraps was set and
every other one was NULL: the layer's `vkGetInstanceProcAddr` had not found the instance, so it passed nothing on.

The cause: the layer kept its live instances and devices in two fixed arrays of 8, and an instance that found no
free slot was never recorded. vrclient leaks one VkInstance each time it connects to SteamVR. The layer's log, with
the live count it now prints: Steam starts with 3 instances (4 after the first connection); from then on, at each
SteamVR restart vrclient destroys one and makes two. The 6th restart of a Steam session needed a 9th slot, and each of
the three crashes came at the 6th restart of its session (22:20-23:23, 23:23-23:44, 23:44-00:16).

The fix (`quest1_registry.h`, used by `quest1_compat.c`): the tables grow as needed, and an instance the layer has no
record of is still resolved through the next layer's `vkGetInstanceProcAddr` instead of NULL. The leak itself is
vrclient's (a VkInstance a connection, small); the layer now logs `active (N live instances)`, `instance destroyed`,
`device created` and `device destroyed` with their counts. Test: `test_registry.c` (tests/test_native.py).

Checked on the headset (2026-12-18, nobody wearing it): the new layer installed, Steam restarted, then 8 SteamVR
restarts in a row through the lock, 45 s apart. Steam's browser stayed the same process all along, with 5 -> 12 live
instances (one more each restart, past the old 8), no crash, and vrcompositor back after each restart.

A lesson from reading the dumps: gdb on a Steam core (~1 GB once unpacked) while SteamVR ran made vrserver and
vrcompositor abort (their ThreadWatchdog, SIGABRT) a minute later, from the memory it took. Stop SteamVR before
opening a big dump on the headset.
