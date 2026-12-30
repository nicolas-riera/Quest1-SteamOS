# Notice

`quest1-mesa-kgsl.patch` patches upstream **Mesa 25.2.7** (MIT license,
https://gitlab.freedesktop.org/mesa/mesa) to add the Freedreno Gallium KGSL kernel-mode driver
backend and Linux X11/Wayland/Surfaceless `/dev/kgsl-3d0` integration.

- **Upstream source:** Mesa 25.2.7 (`https://archive.mesa3d.org/mesa-25.2.7.tar.xz`), MIT License.
- **KGSL backend origin:** Ported from Mesa Merge Request `!21570`
  ("WIP: freedreno/drm: Add KGSL backend for freedreno", by Lucas Fryzek, closed there, MIT License).
- **Local Quest 1 changes:**
  - Updated `src/freedreno/drm/kgsl/` for Mesa 25.2.7 APIs (`fd_device_funcs`, `fd_pipe_funcs`,
    `fd_bo_funcs`, `msm_kgsl.h` `__user` macro).
  - Forced lowest KGSL context priority (`15 << KGSL_CONTEXT_PRIORITY_SHIFT`, ring 3) in
    `kgsl_pipe_new` so Freedreno never preempts Monado (ring 1) or SteamVR `vrcompositor` (ring 2).
  - Added writeback-cached scanout BOs (`KGSL_CACHEMODE_WRITEBACK`) for fast linear readback, and a
    `cpu_sync` hook of `fd_bo_cpu_prep()` that syncs the CPU's caches (`IOCTL_KGSL_GPUMEM_SYNC_CACHE`)
    before each read of one.
  - Merged submits keep their buffers until the kernel has them, as the `msm` backend does; file
    descriptors and handles that the merge request left open are closed.
  - Added `/dev/kgsl-3d0` auto-detection in `src/loader/loader.c` and surfaceless EGL probing in
    `src/egl/drivers/dri2/platform_surfaceless.c`.
  - Added hardware Freedreno KGSL screen + linear readback presentation in
    `src/gallium/frontends/dri/drisw.c` for X11/Xvfb and Wayland `wl_shm` (honoring
    `LIBGL_ALWAYS_SOFTWARE=1`).
