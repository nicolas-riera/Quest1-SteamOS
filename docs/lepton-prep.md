# Preparing Open Brush through Lepton, and apps that do not come from Steam

2026-12-24, for [#94](https://github.com/nicolas-riera/Quest1-SteamOS/issues/94) and
[#69](https://github.com/nicolas-riera/Quest1-SteamOS/issues/69). It continues [games-scouting.md](games-scouting.md), which has the
requirements one by one; this page has what was made since, the layer that shares SteamVR's semaphores with an Android application, the steps on the headset, and two subjects that page left out: WayVR and
WiVRn, and the Quest 1 games one owns. **Nothing here has run on the headset yet.** Marks as there: **[P]** proven on the PC (QEMU, the
headset's kernel, ARMv8.0), **[R]** read in a source, **[G]** guessed.

## What was made

| What | For |
| --- | --- |
| `kernel/fuse-userns.patch`, `kernel/lepton.config`, `Q1_LEPTON=1 tools/build-boot.sh kernel ...` | the test kernel. **A release has none of it** (`tests/test_lepton_prep.py` checks) |
| `tools/headset-dev/lepton/guard.py` | runs one experiment under a memory limit, a time limit and a watchdog, with its log on `/userdata` |
| `tools/headset-dev/lepton/setup.sh install\|remove` | podman and what it needs, and all of it gone again |
| `tools/headset-dev/lepton/lepton-check.sh` | what the headset has and lacks: read only, seconds |
| `tools/headset-dev/lepton/blob-try.sh`, `hello-try.sh`, `appwatch.py` | steps 5 to 8 as scripts, and where a program waits |
| `tools/headset-dev/lepton/lepton-q1`, `liblepton-q1.sh` | Valve's Lepton with this headset's differences, Valve's files untouched |
| `src/vklayer-steamvr/quest1_android.c`, `build_android.sh` | our Vulkan layer for an Android application: SteamVR's shared semaphores on Meta's driver |
| `src/vklayer-steamvr/quest1_android_hal.c` | what opens Meta's driver in Lepton: it gives it the graphics memory module it expects |
| `src/vklayer-steamvr/test_share.c`, `test_share_apk.sh` | two processes that share semaphores and an image through it, one of them in Android |
| `tools/headset-dev/lepton/userns-caps.c` | proves that the kernel patch gives nobody the real root |

## The kernel

Three changes, for the test image only:

- **FUSE in user namespaces** (Linux 4.18's 8cb08329b080 and 73f03c2b4b52 on 4.4). The scouting's version had a hole: a user could serve
  a file with every file capability from a FUSE of their own, hand it out of the namespace through a file descriptor, and run it
  outside as the real root. Linux closed that in 4.8 (380cf5ba6b0a, "treat foreign mounts as nosuid"); its mount namespace half is
  now in the patch (`mnt_may_suid`). `userns-caps` does exactly that attack [P]: without that half a normal user gets every capability of the
  system, with it none.
- `CONFIG_ANDROID_PARANOID_NETWORK` and `CONFIG_SDCARD_FS` off, three more binder devices. The names go in the configuration, not on the
  command line: a boot image's command line has 512 bytes.
- Left to watch on the headset: Meta's tracking service with the two options off; and the sleep, as a process that waits for a
  FUSE server cannot be frozen, so a container must be stopped before the headset sleeps [G].

## What froze on 2026-12-15

#94 and the scouting put it down to an Android system beside SteamVR. **It was very likely not that**: our image never had podman
(`device/packages.txt`; missing on the same headset on 2026-12-21), and without it no container starts [R]. Nothing in Lepton 3.0.5's
scripts is heavy then (tag `v3.0.5`: a hash of the 300 MB APK, xattrs written again on the image) [R]. What is left: Steam installing Lepton and the game at that moment, or a
headset short of memory already [G]. No log was kept. So the first launches need a log and a limit, not a theory.

Found on the way [P]: **when podman refuses to start the container, Lepton never ends.** Its script asks ten times a second whether the
container is there; each time is a podman of 40 MB. 14 processes and 100 MB, for as long as one waits. `liblepton-q1.sh` ends the launch
then. A headset with podman but without the rest (a half installation) would have that in the background of every Android title.

## Lepton here: what `lepton-q1` changes

Read at v3.3.16 (2026-12-23); the headset had v3.3.11. Each line is a wrapper around one function, which says so when a new Lepton
no longer has it.

| Valve's | Here | Why |
| --- | --- | --- |
| a binderfs in each container | `/dev/anbox-*` bound at `/dev/binderfs/` | no binderfs on 4.4. One Android title at a time |
| `/dev/ashmem` or memfd | `/dev/ashmem` and `/dev/ashmem<boot id>` | Android 11's names; its memfd needs Linux 5.1 |
| `/proc/cmdline` as it is | `androidboot.mode=normal` | a start by the USB cable says `charger`, and the serial number is in there |
| `devpts` | with `newinstance` | 4.4 refuses it in a user namespace otherwise [P] |
| `--ulimit nice=20:20` | left out | above the session's limit |
| `/sys/kernel/debug`, `/sys/kernel/tracing` | left out | AGENTS.md, section 2 |
| `/dev/dri/renderD128` as `/dev/kgsl-3d0` | the real one, with `/dev/ion` | |
| pasta, all ports forwarded | no network; `Q1_LEPTON_NET=pasta`: out only; `host`: SteamVR's sockets | adb in the container asks for no password |
| Fossilize and the Frame's layers | ours, when `libVkLayer_quest1_android.so` is beside the scripts and `Q1_LEPTON_GPU=blob`; `Q1_LEPTON_LAYER=FILE` or `none` | Frame-only files |
| a cgroup and a cgroup namespace of its own | neither | with either, crun refuses every `podman exec` on 4.4 (it reads `cgroup.freeze`, Linux 5.2, and enters `ns/cgroup`, 4.6) [P]: Lepton never learns that Android has started and can't install the app. Without, the container also stays inside `guard.py`'s memory limit |
| a sound server's socket, and other binds that may be missing | left out when missing | podman refuses the whole otherwise [P] |

**How far that goes [P]**: Valve's own scripts (v3.3.16) with these wrappers, a small stand-in for the Android image (Steam gives Lepton to
an account only, so the real one can only be tried on the headset), as a normal user in `guard.py`'s unit, on the test kernel: rootfs and
`/data` as FUSE overlays, a binder transaction between two processes, ashmem, a compositor, `podman exec`, "Boot complete!", a
clean end, with no network and with pasta. Podman and its helpers take ~140 MB meanwhile, 20 processes: that comes on top of Android's ~400 MB.

**The GPU, and a way around the largest unknown.** The scouting's open question was graphics memory: Lepton's `qti-display`
allocates from a DRM driver we do not have. Android's own display can stay in software (`egl=swiftshader`, `gralloc=default`: Valve's
`LEPTON_FORCE_SOFTWARE`) while `ro.hardware.vulkan=adreno` alone gives the app Meta's driver: a VR app draws into images that SteamVR's
client makes, not into Android's windows. `Q1_LEPTON_GPU=blob` does that. It holds if Unity makes no Vulkan swapchain for its Android
window, or takes its failure well [G]: step 6 tells.

**Open Brush** [R, its project settings, 2026-12]: Unity 6000.6, OpenXR, **Vulkan only**, arm64 only, Android 10 and up. Vulkan only is good
news: no OpenGL ES needed. It asks for Quest 2 and newer; nothing enforces that outside Meta's store. The Quest 2 port runs it at 72 fps [R].

**SteamVR's client on Android** shares timeline semaphores as file descriptors, which Meta's driver never does
([adreno-vk-extensions.md](adreno-vk-extensions.md)): the next section.

## The layer in an Android application

2026-12-24. `src/vklayer-steamvr/quest1_android.c` is the layer that vrcompositor runs with, less all that is vrcompositor's, Steam's or
Monado's: the same files for the semaphores, the submissions, the fences, the instance and the device, so that both sides of a
semaphore can't drift apart. 91 KB, needs `liblog`, `libdl` and `libc`, Android 10 and up. It adds `VK_KHR_timeline_semaphore`, and `VK_EXT_debug_utils` with functions that do nothing (below, "On the headset").

### What crosses over

Read in SteamVR 2.17.10's Android `vrclient.so` (its symbols are in it) [R]; **2.19.3's, the headset's, was not at hand** [G: the same].

| | How | On Meta's driver |
| --- | --- | --- |
| **the code** | `CSharedImageLinux`, `CSharedSemaphoreLinux`, `CSharedBufferLinux`: the Linux client's, not another for Android | as SteamOS's own programs |
| images, buffers | the memory as an `OPAQUE_FD` (`vkGetMemoryFdKHR`, `vkImportMemoryFdInfo` with a dedicated allocation), over SteamVR's sockets. No `AHardwareBuffer` anywhere in the file; dma-buf only by a call of its own (`ImportDmabuf`), which we have not seen an application make | the driver does it. Both sides must have the same driver and `qgl_config.txt` (bound read-only by `Q1_LEPTON_GPU=blob`): without `VK_KHR_image_format_list` the client does not start, and another layout of the same image is noise |
| semaphores | timeline ones, exported and imported as an `OPAQUE_FD` | **the layer**: a page of a memfd, the value at 0, a futex word at 8 |
| device extensions it wants | `external_memory(_fd)`, `external_semaphore(_fd)`, `timeline_semaphore`, `dedicated_allocation`, `get_memory_requirements2`, `image_format_list` | all there with the layer and `qgl_config.txt` |
| a binary semaphore for OpenGL ES applications | `OPAQUE_FD` | refused by the driver; the client then says "falling back to glFinish()" and goes on. Not Open Brush's case |

### How Android loads it, and what that asked for

Android has no manifests [R, `frameworks/native/vulkan/libvulkan` at Android 11 and 14; Lepton's Android 11 has the 1.3 loader patched in]. The loader takes files called
`libVkLayer*.so` in the application's own library folder, when the system is a debuggable one (Lepton's is) and the settings name them. Valve does exactly that for its
own layers, so `liblepton-q1.sh` only adds ours to its two lists: the file is bound at `lib/arm64/` of the application, and `gpu_debug_app`, `gpu_debug_layers` and
`enable_gpu_debug_layers` are written before it starts. Nothing of Valve's is changed. Two traps:

- a layer that is not in the **device's** list of layers too, with the same properties, is left out of `vkCreateDevice` without a word;
- a layer named in the settings whose file is missing makes **every** `vkCreateInstance` fail with -6 [P]. `lepton-q1` checks the file first.

`debug.vulkan.layers` as a property would load it as well, but only from the same folders, and does not list its extensions: not used. Ours must be the last of the list
if there is ever another one: it takes the loader's links out of what it hands on.

**The application's seccomp filter** kills on a call that is not in bionic's lists. The layer's calls (`strace`, qemu): `futex`, `memfd_create`, `ftruncate`, `mmap`, `munmap`, `fcntl`,
`close`, `clone`, `prctl`, `sched_getscheduler`, `sched_getparam`, `clock_gettime`, `ioctl`. All in Android 11's and 14's lists [R], and run under the real filter [P]. `memfd_create`,
shared futexes and `F_DUPFD_CLOEXEC` are older than Linux 4.4; Android 11's own trouble with memfd here (a seal of 5.1) is not ours: the layer sets none.

**One difference with vrcompositor's side**: `vkQueueSubmit` returns before the driver has the work. An application that presents to its Android window, or exports a sync file,
would give the driver a semaphore nobody signals yet; those calls wait until the work was handed over.

### Proven on the PC, and not

| Test | Result |
| --- | --- |
| `test_share.c`: vrcompositor's layer in one process, this one in another, 200 rounds of "wait for the other on the GPU, draw, signal", each side exporting one semaphore. The driver is a small stand-in that refuses what Meta's refuses | [P] glibc with glibc; glibc with bionic (x86_64); the arm64 library as shipped with arm64 bionic, in qemu: 0.9 ms a round. With private futexes 13 ms (the layer's own 10 ms look): found by the test. `tests/test_android_layer.py` |
| the same as an **application** in Android 11 and Android 14 (Google's emulator, x86_64), the layer loaded by Android's loader through the settings Lepton writes, the filter on (`Seccomp: 2`), vrcompositor's build outside with glibc | [P] 300 rounds, both. SELinux was set to permissive: Lepton has none |
| Valve's own scripts (v3.3.16) with `liblepton-q1.sh` | [P] the settings and the mounts above |
| the image: made by one process, drawn by the other, read back | [P] with Mesa's software driver only |
| vrcompositor's build, unchanged by the split of its files | [P] same symbols, same size of each of its 1411 functions and objects |
| Meta's driver in Android 11, its images between the container and SteamOS, SteamVR's client itself | **not at all**: steps 6 to 8 |

### Building

```sh
export ANDROID_NDK=... ANDROID_SDK=... VULKAN_HEADERS=.../Vulkan-Headers/include      # NDK r23 or later; the SDK for the .apk only
sh src/vklayer-steamvr/build_android.sh   $PWD/out/lepton      # the layer and libquest1_vkhal.so
sh src/vklayer-steamvr/test_share_apk.sh  $PWD/out/lepton/test_share.apk
aarch64-linux-gnu-gcc -std=gnu11 -O2 -I$VULKAN_HEADERS -o out/lepton/test_share src/vklayer-steamvr/test_share.c -lpthread -ldl
```

## Steps on the headset

Copy `tools/headset-dev/lepton` to `D=/usr/local/lib/lepton-q1` first (`chmod -R a+rX $D; chmod +x $D/guard.py $D/lepton-q1 $D/bin/steamvr`; not in `/root`, which
steamos can't read), with `userns-caps` built (its first lines), and from `out/lepton` the five files of steps 5 to 8: `libVkLayer_quest1_android.so` and `libquest1_vkhal.so` (these names, beside the scripts:
`lepton-q1` uses them by itself, and refuses `blob` without the second), `test_share`, `test_share.apk`, and Khronos' `hello_xr-Vulkan-release-1.1.65.apk` ([its release](https://github.com/KhronosGroup/OpenXR-SDK-Source/releases/tag/release-1.1.65),
SHA-256 `80eaa7105fdefda2936fc74622ac91fec7cf60a9940090b6bb58d92e0a73c2ab`). Everything as root; each experiment ends by itself, and its log is in
`/userdata/lepton-prep/` (`guard.log` is written at once: read it first after a freeze). `G=$D/guard.py`, `L=$D/lepton-q1`; "as steamos" is
`runuser -u steamos -- env HOME=/home/steamos XDG_RUNTIME_DIR=/run/user/1000`.
SteamVR and Steam are stopped and started through the lock (AGENTS.md, section 5). Times are guesses until the first run.

| # | Command | Expected | Risk | Time |
| --- | --- | --- | --- | --- |
| 1 | `bash $D/lepton-check.sh`, on today's system | a list; missing: `anbox-*`, FUSE and tunnel in a namespace, podman | none: read only | 10 s |
| 2 | `fastboot boot boot-lepton.img` (the headset on USB) | SteamVR, tracking, controllers, Wi-Fi and Bluetooth as before; step 1 again: the kernel lines are all `ok` | Meta's tracking may want one of the two options turned off. A restart undoes it | 5 min |
| 3 | `bash $D/setup.sh install`, then `userns-caps` as steamos | step 1 all `ok`; "refused, as it should be" | packages from Holo's own repository (~45 MB); `setup.sh remove` undoes it | 4 min |
| 4 | Steam and SteamVR stopped: `$G android --minutes 6 --max-mb 900 --floor-mb 400 -- $L start dev` | `out.log`: "Boot complete!"; `guard.log`: what an idle Android takes. Again with `--env Q1_LEPTON_NET=pasta` | memory, bounded three ways | 2 × 6 min |
| 5 | step 4 with `--env Q1_LEPTON_GPU=blob`, and from a second shell, as steamos, `$L exec dev /system/bin/cmd gpu vkjson` | the JSON names "Adreno (TM) 540" | first use of the GPU from there: a GPU hang, so SteamVR stays stopped; a missing library is more likely, `$L logcat dev` names it | 10 min |
| 6 | No container, SteamVR stopped, two shells as steamos. `V="env QUEST1_STEAMVR_COMPAT=1 LD_LIBRARY_PATH=/usr/local/lib/quest1-vk:/opt/hybris/lib LD_PRELOAD=/opt/hybris/lib/libbionictls.so"`, then `$V $D/test_share gpu @q1share compositor 300` and `$V $D/test_share gpu @q1share app 300` | both: "Adreno (TM) 540", "4 of the 4 extensions", "300 rounds with an image", "OK" | a new program on the GPU; a hang resets it | 1 min |
| 7 | The first command of 6 again, and in the other shell as root `$G share --minutes 5 --max-mb 900 --floor-mb 400 --env Q1_LEPTON_NET=host --env Q1_LEPTON_GPU=blob -- $L start $D/test_share.apk`. The compositor's side waits 10 minutes for the application, the application 1 minute for it. Again without a new start of Android: `$L exec test_share.apk /system/bin/cmd activity start -S -n org.quest1steamos.share/android.app.NativeActivity` | the same lines from `test_share`; `$L exec test_share.apk /system/bin/logcat -d \| grep -E "q1share\|quest1_compat\|vulkan"`: "added global layer 'VK_LAYER_QUEST1_steamvr_compat'", "app: 300 rounds with an image", "app: OK" | as 5 | 5 min |
| 8 | SteamVR started, Steam stopped: `$G hello --minutes 5 --max-mb 900 --floor-mb 260 --need-mb 1000 --env Q1_LEPTON_NET=host --env Q1_LEPTON_GPU=blob -- $L start $D/hello_xr-Vulkan-release-1.1.65.apk` (its defaults: Vulkan, stereo, opaque). Its log: `$L exec hello_xr-Vulkan-release-1.1.65.apk /system/bin/logcat -d` | cubes in the headset, at the controllers and around, but only with Steam running ("Why it draws and is not seen"); logcat: "emulating VK_KHR_timeline_semaphore", then every 5 s "timeline waits in 5 s" | the memory beside SteamVR, for the first time; the GPU shared with vrcompositor | 5 min |
| 9 | the same with `--max-mb 1000 --need-mb 1100` and `$L start "Open Brush"` | the app is installed, starts, finds SteamVR, and draws | as 8 | 5 min |

What a failure of 6 to 8 says:

| Seen | Cause |
| --- | --- |
| every `vkCreateInstance` is -6 | the layer's file is not in the application's library folder: `$L exec <the .apk's name> /system/bin/sh -c "ls /data/app/*/*/lib/arm64 /vendor/enabled_vulkan_layers"` |
| "VK_KHR_timeline_semaphore is listed 0 times" | the settings came after the application's start, or the system is not debuggable: `settings list global \| grep gpu_debug`, `getprop ro.debuggable`; start the application again |
| "3 of the 4 extensions" | `qgl_config.txt` is not seen in the container: `image_format_list` is missing, SteamVR's client would stop too |
| "the same image takes ... bytes here and ... there" | the driver chooses another layout under Android 11: a finding for this page, nothing to tune |
| a wrong pixel, with equal sizes | the layouts differ inside: the same |
| SLOW, 8 ms a round or more | the wake-ups do not cross: the futex words are not the same page |
| `SIGSYS` in logcat | the filter: the line has the call's number |
| `hello_xr` stops at `xrCreateInstance` or a "timed out contacting vrserver" | SteamVR's sockets, not this layer: `Q1_LEPTON_NET=host`? |

**Steps 5 to 7 in one go**: Steam and SteamVR stopped, `bash $D/blob-try.sh` as root, under 4 minutes. It runs the test on SteamOS alone, then Android with
Meta's driver and the test in it, then the same as Steam would start it; or, when Android does not start, once in software to tell whose fault it is. Everything goes to one
file, `/userdata/lepton-prep/blob-try-DATE.txt`, whose last lines are the result. **Step 8** likewise: `bash $D/hello-try.sh`, with SteamVR running, Steam stopped and
the panels on at the lowest brightness (AGENTS.md, section 6; the script changes neither); `Q1_SNAP="command"` runs a command while the application draws.

### On the headset, 2026-12-24

- **1 to 4 as expected**, Lepton 3.3.11: the test kernel with tracking, Wi-Fi, Steam and SteamVR as before; "refused, as it should be"; Android up in ~30 s, 520 to 600 MB
  in the unit, 2269 MB still available.
- **5 stopped, and it was not the driver**: with `Q1_LEPTON_GPU=blob` Android never came up, 60 processes and 518 MB that did not move. Its log has no error of Vulkan, the driver or
  the linker. It has "hwcomposer: failed to open wayland connection" every 5 s: no display service, so SurfaceFlinger waits for it and all the rest for SurfaceFlinger. `lepton-q1`
  looked whether the file of the Wayland socket was there, and the file stays when the guard ends an experiment and weston with it: the most likely cause [G], as the start after
  step 4 found it (confirmed the same day: "Connection refused", and Android up in 18 s with weston started again). It now asks the socket for an answer, starts weston when there is none, and stops with weston's own words when that fails (`tests/test_lepton_prep.py`).
- Android itself draws in software in both modes (the log: "Google SwiftShader"); only an application that asks for Vulkan gets Meta's driver. That stays so.
- **6 good**: `test_share` twice on SteamOS, 300 rounds with an image, 0.43 ms each. **7 failed, at the driver's very first call**: Android's loader took our layer, Meta's
  driver read its `qgl_config.txt`, and `vkEnumerateInstanceVersion` died in `gralloc_free` of `gralloc.default.so`; so did `gpuservice` for `vkjson`, by the same path.

- **5 to 7 good with that** (`quest1_android_hal.c`, below), the second run: Android up beside nothing else, `test_share` between SteamOS and the container with the image, and
  the same started as Steam starts a game. 47 s for all.
- **8, first run: SteamVR answers, `hello_xr` stops before it draws.** Android up in 29 s beside SteamVR, which stayed at 71.8 fps. The OpenXR runtime 2.19.3 loaded, connected to
  vrserver from the container (its process number put right by itself), gave its sizes. Then `vkCreateInstance` failed with -7, before our layer: **Meta's driver lists `VK_EXT_debug_utils`
  until it has opened the GPU once, and never after** [P, the driver in qemu: 6 instance extensions, then 5]. The application sees it listed, SteamVR's client makes an instance to look
  at the GPU, and Android's loader refuses the application's. The layer now names the extension as its own (it did nothing with it already, and never passes it on), so the
  loader accepts it. `test_share` now does the same three steps. The layer also says what each application asks for when it makes its instance and device.

- **8, second run: a session, SteamVR's images in the application, and a crash in its first pipeline.** With that extension `hello_xr` got its instance, its device and its
  session; vrcompositor made six images for it (1496x1664, colour and depth), which it imported. Then the driver aborted in `vkCreateGraphicsPipelines`: its shader compiler,
  `libllvm-qgl.so`, is opened with the first shader only, and was not in the container. The list of libraries had been read from what vrcompositor had open, and its
  shaders come from the cache on disk. The list is now fixed, four libraries, in `liblepton-q1.sh`. [P], the driver in qemu with `hello_xr`'s own shaders and
  pipeline: made with these four, the same abort without the last.

- **8, third run: it draws, and SteamVR shows its waiting room**, taking the application for one that does not answer. How slow it is was not measured: "timeline waits in 5 s: 3 on the
  CPU" counts only the submissions that found the semaphore not yet signalled, not the frames; it comes with the first submission after 5 s, up to 0.23 s late, so they were
  rare all the same. vrcompositor's pictures took 30 ms to be drawn meanwhile, 5 ms after. SteamVR's events between processes are futexes in shared memory, with no process
  number in them [R, 2.17.10's `IPC::SharedObjectEvent`]: the container does not break those. Suspected, not proven: all of Android shares one low priority with the application.
  `hello-try.sh` now measures it three ways (as it is; the application at a normal priority; Android's own pictures stopped), then runs SteamVR's own `helloxr` without Android.
  `appwatch.py` says for each thread how long it ran, waited for a CPU and slept, in which system call, and the functions it is in; our layer says every 5 s how many
  submissions there were, the longest pause, and what was waited for.

- **8, fourth run: nothing ran, so nothing was measured.** "The application is gone" was wrong: it was never installed. The script was started from `/root`, which `steamos` may
  not enter, and `podman exec` refused every command ("cannot chdir to /root"). The scripts now go to `/` first, and say "NOT INSTALLED" when that is what happened [P, against
  stand-ins]. SteamVR's own `helloxr` stopped at `CreateVulkanInstanceKHR` in the same run. It was started without our Vulkan, which `steamvr-q1` gives to vrcompositor alone;
  the script now gives it, which is not tried yet.

- **8, fifth and sixth runs: it draws to the end** (10 and 11 times 5 s, SteamVR beside it unharmed) **and SteamVR's waiting scene covers it**: next section.

### Why it draws and is not seen: Steam is stopped

**SteamVR's dashboard covers every VR application while it waits for Steam**, and the bench stops Steam to save memory. Nothing is lost in the container, and it is not the speed, which was the first reading.

- `systemui.js`, the dashboard's page [R, 2.19.3]: with `dashboard.expectSteam` on (`device/holo-frame-mode.sh` sets it, so that the dashboard waits for Steam instead of showing SteamVR's own) and Steam's VR
  page not ready (`valve.steam.gamepadui.main`, its overlay flag 32768), it shows the Steam logo and asks vrcompositor for three things: `construct-alpha-override` 1, the room view, and the anti-aliasing of its own scene.
- vrcompositor [R, 0x12e1ec to 0x12e6b0]: with that override, the grid's strength is the page's number, whatever the application does. The same page does it for a locked Steam, Steam's first setup and the recovery session.
- So `FadeGrid` cannot end it: `seen-try.sh` sent the message, SteamVR took it ("0 0"), the grid stayed at 1.00 and the second picture showed the waiting scene [M].
- **It makes the application slow too.** `seen-try.sh`, one second of the GPU, 100 % busy [M]: vrcompositor 8.8 ms of its own in each 13.9, Monado's warp 3.3, the application 1.1, on a ring below both. SteamVR's own
  `helloxr` without Android is as slow (111 and 64 ms between frames in its two turns, against 67 and 43): nothing of the speed is Android's.

**What ends it**: Steam's page being there, as on a headset in use; or `expectSteam` off while Steam is stopped on purpose. That takes away the grid, the forced room view and the anti-aliasing together [R; not tried,
nor whether the page follows the setting without a new dashboard]. It should not stay off: SteamVR's own bar would come back while Steam starts.

**So a bench that wants to see its application needs Steam running, or that setting off.** The same will happen to a game when Steam is ended to give it memory, and when Steam dies under it.

What had been read before the cause was known, and holds [R, 0x1615a8 to 0x162a7c, 0x1589fc]: without an override, vrcompositor uncovers a new application the first time two of its own frames running had a new one each, and calls it hung after 10 without
one (139 ms at 72 Hz). It was not what hid `hello_xr`: 1 to 13 of its frames a second stayed for one period only, so there were such pairs [M].

vrcompositor's count at an application's end tells whether it was ever uncovered: "Startup" equal to "Total" means never (3665 of 3665; Steam Link, seen, 399 of 18023). New frames a second are "presents" less "reprojected"; the number of waits for a
fence, "17 to 20", was not that. "GPU 26 %" in the runs above means nothing: `gpu_busy_percentage` stands still while the panels are on (frame-features.md). `appwatch.py` reads `gpu_clock_stats` now.

### Meta's driver and Android's graphics memory module

The driver asks Android for its "gralloc" module and opens it. Without looking at its version it takes the function at 128 bytes of the device: in the second
generation of modules, the one Meta's belongs to, `getFunction`; in the first, Lepton's `gralloc.default.so` for drawing in software, `free`. It calls that with 0x1000 (Qualcomm's
PERFORM), and dies [R, its code at 0xa78dc]. Without any module it refuses to start.

`quest1_android_hal.c` is installed in the container under the driver's name, `vulkan.adreno.so`, and has the driver as its first dependency, so Android's loader finds the driver's
entry through it. Its own `hw_get_module` comes before `libhardware.so`'s for whatever it brings in: the driver alone gets a module from us, with a PERFORM that knows no
buffer; Android keeps its own. Nothing of Meta's or Valve's is changed.

[P], with Meta's own driver, linker and C library from the OTA's `system.img`, in qemu, over a small stand-in for `/dev/kgsl-3d0`: through our library `vkCreateInstance` and `vkCreateDevice`
succeed ("Adreno (TM) 540", 46 extensions, the same with Android 10's and 11's API level); without it and without Meta's module, `vkCreateInstance` fails.

What it does not give: an application's **Android window** drawn with Vulkan. Those buffers come from Android's module, in memory this GPU does not know; the driver now refuses them.
A VR application draws into SteamVR's images. If Unity insists on its window, the way is Meta's own module for all of Android, with its display service.

Stop at the first step that does not give what is expected; 1 to 7 need no one in the headset. With the Quest 2 port's numbers (Open Brush at
72 fps on an Adreno 650), 72 on this GPU is not promised.

## What a working Lepton would change in the system

- `kernel/fuse-userns.patch` and `kernel/lepton.config` for every image, after a review of the patch and step 2 on more than one start.
- `setup.sh`'s packages and files in `device/packages.txt` and a `device/` script; `lepton-q1` as a compatibility tool of Steam's.
- The layer's Android build made by `prebuilt.yml` (GitHub's runners have the NDK) and installed beside `lepton-q1`.
- **`q1-memguard` must know the game**: Android's programs run from `/system/bin`, as Meta's own services do, so by their path they are not
  apps, and a short memory would end Steam's interface instead. Their cgroup tells them apart.
- Containers stopped before the headset sleeps; Android's services at a low priority, the game at a normal one (the Quest 2 port's experience).

## Apps that do not come from Steam

### First, for both: which OpenXR runtime a program finds

On the Steam Frame `~/.config/openxr/1/active_runtime.json` leads to SteamVR ([steamframe-stack.md](steamframe-stack.md)). **Here only the
system's file exists, and it leads to Monado** (`device/holo-monado.sh`): an OpenXR program that the user starts reaches Monado directly, beside
SteamVR, which has the panels. It needs the user's link as on the Frame, to `/opt/steamvr/steamxr_linuxarm64.json`; our own programs name
Monado themselves (`steamvr-q1`, `XR_RUNTIME_JSON`). Then the Vulkan stack: a program not started by Steam gets no libhybris and no layer.
SteamVR's own `helloxr` is the test of both, native, no download:

`XR_RUNTIME_JSON=/opt/steamvr/steamxr_linuxarm64.json steamvr-q1 helloxr -g Vulkan2`, as steamos, SteamVR running, 1 min: cubes in the headset.

### WayVR (once wlx-overlay-s)

[wayvr-org/wayvr](https://github.com/wayvr-org/wayvr) v26.12.0 (2026-12-03) has an arm64 AppImage for the Steam Frame, `frame-desktop.AppImage`, installed
with Gear Lever from Discover; it takes the place of the Frame's desktop there (its README calls it experimental) [R]. It is an OpenVR or OpenXR overlay and a
Wayland compositor of its own (`--session`): no compositor of ours needed.

**It cannot start on the driver alone [R]**: `wgui/src/gfx/raw.rs` (v26.12.0, lines 443-463, and `main`) takes no GPU under Vulkan 1.3, with dynamic
rendering and descriptor indexing (sampled images updated after bind). The Adreno 540's driver is at 1.1, and descriptor indexing is switched off in it for
this GPU ([adreno-vk-extensions.md](adreno-vk-extensions.md)). **Since 2026-12-24 the verdict depends on the Vulkan 1.3 layer for applications** (branch
`feat/vk13`, over the 1.1 driver): what WayVR then really uses of 1.3 is little, `vkCmdBeginRendering` with one colour attachment and
no resolve, and the update-after-bind flags on sets of its own pools; its barriers and submissions are Vulkan 1.0's. To be tried once that layer
runs. Until then, `q1apps` shows windows in VR here.

### WiVRn

[WiVRn](https://github.com/WiVRn/WiVRn) streams from a **Linux** PC. Its client for the Frame is a native arm64 program built by its workflow (`build-steam-frame`,
an artifact `wivrn-frame-client.zip`, 13 MB, which GitHub gives to signed-in users only; no release has it yet, v26.11 included) [R]. On the PC: the server, from Flathub.

| It needs [R] | Here |
| --- | --- |
| an OpenXR runtime | SteamVR, with the link above |
| Vulkan 1.1, push descriptors, multiview, YCbCr conversion, clip distance | the driver has them |
| dma-buf import with DRM modifiers | our layer has it, for programs with `QUEST1_VK_DMABUF=1` |
| **a decoder whose driver is called `iris_driver`** (`v4l2_decoder.cpp`, `is_iris_decoder`), H.264 or H.265, MMAP buffers, NV12 | venus, through `src/v4l2shim`, written for FFmpeg's and vrlink's way of using it. It must give that name to this program |
| `VIDIOC_EXPBUF` on the decoded frames | **not in the shim**: its frames are ION buffers already, so it is a `dup` of a file descriptor |
| PipeWire, mDNS (its own code) | there |

So: a launcher with our environment, two additions to the shim, and the frames' way into Vulkan to be tried (a linear NV12 image with plane offsets, close to
what Chromium does here). Medium. Without a Linux PC, one can test that it starts, finds the runtime and shows its lobby and its server
list. The decoding needs a server; WiVRn's has a software encoder (x264), so WSL 2 might do for a still picture [G], not for a judgement on latency. Steam Link VR stays the
way for a Windows PC.

## x86 games (#69)

Nothing new against [games-scouting.md](games-scouting.md): Windows programs already run on the kernel as it is [P]. ARMv8.0 costs time, not function: the atomics and LDAPR
that Proton and FEX use are emulated (`kernel/lse_emul.c`, ~140 ns each); 39 bits of addresses were enough for the tests. **The cheapest first test** is still its step 2, a
Windows console program with Armada's Proton, by hand, now with the guard: `$G proton --minutes 5 --max-mb 900 -- <proton's wine> test.exe`,
SteamVR stopped, no GPU, nothing installed. Read `/sys/module/lse_emul/parameters/count` before and after.

## Quest 1 games one owns

The owner's idea (2026-12-23), after Steam's Android games: sign in to Meta, get the Quest games one bought, play them here. **No copy, no way around a
check**: a game that is not owned must not start. Desk research only; no game was downloaded, and nothing of these projects was run.

**What such a game needs** [R]: `libvrapi.so`, whose real half is a service of Meta's system (until 2022; OpenXR with Meta's loader after), often through
`libOVRPlugin.so` (Unity, Unreal); `libovrplatformloader.so`, which talks to Horizon's services for the ownership check. That check is the
game's own code: [Meta](https://developers.meta.com/horizon/documentation/unity/ps-entitlement-check/) does nothing by itself when it fails, the game must stop. It
is optional in Meta's text, so not every title has one.

**Meta's own services from the headset's partitions?** Unlikely to work [G]: they are Android system services and apps (signatures, permissions, binder, an account manager),
made for a whole Horizon OS, not a library like the tracking. It would mean Horizon's framework in a container, next to SteamVR.

**[Venture](https://github.com/Villagers654/Venture)** (GPL-3.0-or-later, v0.3.2.1 of 2026-12-23) is the project the owner had seen, and it fits better than Lepton [R, its source at `5da065b`]:

- **No Android and no container**: an ordinary Linux program that loads the APK and answers Android's libraries itself (libc, NDK, a Java machine for the Java half).
  There is an arm64 Linux build, for the Steam Frame, where the game's arm64 code runs directly on the CPU. That wants 4 KB pages and a seccomp filter
  by instruction address, both here. It handles 39-bit addresses by name. 32-bit games are translated.
- VrApi (`src/runtime/hle/vrapi`, ~7000 lines) and OpenXR go to the host's OpenXR: SteamVR here. OpenGL ES goes through ANGLE on Vulkan. It has an identity "Oculus Quest, monterey, Adreno 540".
- **Ownership**: the user signs in to Meta; the game's check becomes a live question to Meta about that account ("no cache and no inference from downloaded files"), and "not entitled" goes back to the
  game. An attestation, which only a real Quest can give, is refused. I found nothing in it that goes around a check. **Two reserves**: it calls Meta's private interfaces with the user's token, which
  Meta's terms may forbid and Meta can break; and multiplayer services are partly answered by itself.
- Licence: a program of its own beside ours, installed by the user or shipped with its source, is fine; its code can't go into our MIT parts, nor into the kernel (GPL-2.0 only).
- Unknown: whether its Vulkan side is content with a 1.1 driver. The code asks for 1.1 and branches at 1.3.

Others: [ovrplugin-openxr-shim](https://github.com/daniel-lynch/ovrplugin-openxr-shim) (MIT, replaces `libOVRPlugin.so`; no check touched), [openxr-dispatcher-open](https://github.com/Molier/openxr-dispatcher-open) (MIT), FramePort and OVRPort (GPL-3.0). They
**change the APK and sign it again**, and FramePort's list has stand-ins for Meta's platform library: that part is out for us.

**Memory**: Horizon OS leaves 2186 MB available just after a start (someone's OVR Metrics overlay on a Quest 1, 2026-12-23; 1216x1344 per eye, 72 fps); here 1200-1300 MB with Steam and SteamVR, and an ~800 MB game
was found to fit. So the small titles only, and Steam's interface closed would help more than anything in the game. Meta's limit for Quest 1 was not found: today's pages start at Quest 2 (4.4 GB).

**The honest first test**: an open source title that asks no ownership and that its authors give away: Khronos' `hello_xr` for Android, then a VrApi one (a sample of the old Mobile SDK, or a free port such as those of
Doom or Quake, with the shareware data). Then a small game the owner bought, with the check answered by Meta.
