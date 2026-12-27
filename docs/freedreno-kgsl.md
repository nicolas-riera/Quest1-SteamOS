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
