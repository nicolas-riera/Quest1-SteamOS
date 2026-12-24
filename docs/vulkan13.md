# Vulkan 1.2 and 1.3 for applications: what this GPU can be given

2026-12-24. The question: the Adreno 540's driver stops at Vulkan 1.1; can the headset offer 1.3, for programs that run on it?
The layer is `src/vk13`. It continues [adreno-vk-extensions.md](adreno-vk-extensions.md) (what the driver hides) and
[games-scouting.md](games-scouting.md) (what games ask for). **Nothing of this page has run on the headset yet.** Marks: **[V]** verified on
the PC (Mesa's lavapipe cut down to the headset's driver, with the test named), **[R]** read in a source, a registry or a recorded file,
**[G]** guessed.

## In short

- **A conformant Vulkan 1.3 is not possible here.** 14 of its requirements are missing. Some may be hidden in the driver and need one test on
  the headset ("On the headset", below); three or four need shader rewriting nobody would use here.
- **A good half of it is, and is cheap**: dynamic rendering, synchronization2, timeline semaphores, copy_commands2, imageless framebuffers,
  host query reset, maintenance4, 64-bit format flags, zeroed shared memory, SPIR-V up to 1.6. All of it is in the layer and tested [V].
- **Few programs need it.** Of those looked at, 1.1 is enough for all but WayVR and today's DXVK, Zink and gamescope. The layer alone opens none of these
  four; WayVR is one hidden extension away. So the limit of standalone use here is not the version number: it is the memory, the
  missing BC textures and geometry shaders, and for SteamVR's clients the shared semaphores, which we have.
- So: the layer stays off by default, out of the releases until it has run on the headset, and is a tool for the program that needs it.

## What 1.2 and 1.3 require, one by one

From the Khronos registry (`vk.xml`, 1.4.367) [R]. "Below": what Qualcomm's driver has (V@0555, `recon/vulkaninfo_hybris.txt`; "hidden": in the driver, switched off
for this GPU, `qgl_config.txt` can show it, whether it works is unknown). The public database has no newer driver for an Adreno 540 (Vulkan
1.1.128, 512.555, the Quest's own reports among them) [R].

| Required | From | Below | Here |
| --- | --- | --- | --- |
| multiview | 1.1 | yes | the driver's |
| separate depth/stencil layouts | 1.2 | yes | the driver's |
| create_renderpass2, driver properties, sampler mirror clamp, filter min/max | 1.2 | yes | the driver's |
| private data, pipeline cache control, creation feedback | 1.3 | yes | the driver's |
| timeline semaphores | 1.2 | hidden, and dead: the kernel has no timelines | **layer** [V]: `vk13_timeline.c`. One empty submission per GPU wait, no thread |
| imageless framebuffers | 1.2 | hidden | **layer** [V]: the framebuffer is made at the first use, then kept |
| host query reset | 1.2 | hidden | **layer** [V]: the reset goes in front of the next submission |
| image_format_list, separate_stencil_usage | 1.2 | hidden | **layer**: hints; the stencil's usage is added to the image's |
| synchronization2 | 1.3 | no | **Khronos' layer** [V], under ours: old barriers from new ones, a little coarser |
| dynamic rendering | 1.3 | no | **layer** [V]: a kept render pass and framebuffer. Costs nothing on a tiled GPU: it is a render pass |
| copy_commands2 | 1.3 | hidden | **layer** [V]: the same commands |
| maintenance4 | 1.3 | no | **layer** [V]: an object is made, asked for its size, destroyed |
| format_feature_flags2 | 1.3 | no | **layer** [V] |
| subgroup size control | 1.3 | hidden | **layer**: there is one size (32), so min = max and nothing to choose. `computeFullSubgroups`: **missing** |
| shader terminate invocation | 1.3 | hidden | **layer** [V]: `OpKill`, which means the same in Vulkan |
| zero-initialized shared memory | 1.3 | no | **layer** [V]: a store and a barrier at the shader's start |
| SPIR-V 1.4, 1.5, 1.6 | 1.2, 1.3 | 1.4 hidden | **layer** [V]: rewritten to 1.3 (`vk13_spirv.h`); a module that needs more is refused with a message |
| extended dynamic state 1 and 2 | 1.3 | 1 hidden; 2 no | **missing** until the probe. Without the driver: a pipeline per combination, compiled in the middle of a frame |
| uniform buffer standard layout | 1.2 | hidden | **missing**; probably only a rule the driver does not check [G] |
| subgroup extended types, broadcast with a dynamic id | 1.2 | hidden; no | **missing**; rewriting possible, no program asks |
| depth/stencil resolve | 1.2 | hidden | **missing**: listed, because dynamic rendering depends on its name, with no mode in its properties |
| demote to helper invocation | 1.3 | hidden | **missing** until the probe; rewriting possible (a flag, then a kill at the end), wrong for derivatives of written memory |
| buffer device address | 1.3 | hidden | **missing** until the probe. No emulation: a shader cannot make a pointer without the compiler |
| Vulkan memory model | 1.3 | hidden | **missing**; rewriting possible in most cases, delicate |
| robust image access | 1.3 | no | **missing**; the GPU likely does it, nothing says so |
| inline uniform blocks | 1.3 | no | **missing**; a buffer behind the set could do it, no program here asks |
| integer dot product | 1.3 | no | **missing**; expansion to multiplications, easy, no program here asks |

Optional, but asked for by many "1.3 programs": **descriptor indexing** (hidden: the probe says), 16 and 8-bit storage and `shaderFloat16`/`shaderInt8` (hidden), draw
indirect count (hidden), scalar layout (hidden). Impossible at any version: geometry and tessellation shaders, BC textures, 64-bit integers,
`multiViewport`, precise occlusion queries, `logicOp` (`recon/vulkaninfo_hybris.txt`) [R].

## What existed already

| | Licence | Use here |
| --- | --- | --- |
| [Vulkan-ExtensionLayer](https://github.com/KhronosGroup/Vulkan-ExtensionLayer), synchronization2 | Apache-2.0 | **taken as it is**: fetched and built by `src/vk13/build.sh` at `vulkan-sdk-1.4.363.0`, not copied into the repository |
| the same, timeline semaphores | Apache-2.0 | **not usable**: heap corruption when a value is waited for with later ones pending, and a crash when a value already reached is waited for with one to come (`vk13test timeline_early_value`, `timeline_wait_mixed`, on Mesa without our layer) [V]; by its source it also loses the binary waits of a submission that has both kinds [R]. Ours replaces it |
| the same, shader objects | Apache-2.0 | needs dynamic state below; nobody asks |
| Mesa's `vk_runtime` | MIT | the wrong way round: it makes the *old* calls out of the new ones (`vk_common_CmdPipelineBarrier` calls `CmdPipelineBarrier2`, render passes over dynamic rendering) [R], for drivers that have the new ones |
| the "wrapper" drivers of Android emulators (Mesa with an Android driver under it) | MIT | same runtime. Their gain is BC textures and window surfaces: the place to look for BC decoding, not for 1.3 [G] |
| `src/vklayer-steamvr` | ours | the ideas of its timeline and dynamic rendering parts. Its own semaphores stay the ones to use for SteamVR's clients: they are shared between processes |
| ANGLE, DXVK-Sarek | BSD, zlib | nothing to take: they live with 1.1 |

## Who needs it

| Program | Asks for | Does the layer open it? |
| --- | --- | --- |
| **WayVR** 26.12 | 1.3, `dynamicRendering`, `descriptorIndexing`, sampled images updated after bind [R, `wgui/src/gfx/raw.rs`] | **Not yet.** The version, dynamic rendering and its shaders (SPIR-V 1.6: all 14 come out valid for 1.1 [V]) are there; descriptor indexing is the driver's to give. It writes the set of a screen again for every new picture, so it does rely on it |
| **WiVRn** | 1.1 [R] | not needed; optional timeline semaphores |
| **Open Brush**, Unity on Android | Unity's own list lets any Qualcomm driver from 1.0.49 on use Vulkan ([Unity 6.6's manual](https://docs.unity.com/en-us/engine/6000.6/manual/platform-specific/android/developing/graphics/vulkanapi-graphics-jobs-configuration/introduction-vulkan-device-filtering-asset)) [R] | not needed. What it needs is SteamVR's layer built for Android (docs/lepton-prep.md, on the branch `feat/lepton-prep`) |
| Unreal, Quest 1 titles | made for this very driver: 1.0 or 1.1, or OpenGL ES [G] | not needed |
| **Venture** (Quest games) | 1.1; 1.3 only switches optional paths on [R] | not needed; do not announce 1.3 to it |
| ANGLE (Chromium, Venture) | 1.1 [R] | not needed; `QUEST1_VKSHIM_EMULATE` has its two extensions |
| **DXVK-Sarek** | 1.1, nearly everything optional [R] | not needed; its limits are BC textures and geometry shaders |
| DXVK 2.x and later | also geometry shaders, BC, `multiViewport`, 64-bit integers, buffer device address [R, `dxvk_device_info.cpp`] | **never** |
| VKD3D-Proton (Direct3D 12) | more than that [R] | **never** |
| Zink (OpenGL) | `logicOp`, maintenance5, robustness2, custom border colours, for its lowest version [R, `zink.rst`] | no |
| gamescope | 1.2 and more [R] | no, and the headset's session does not use it with the GPU |

By real use on this headset: 1. SteamVR's clients from Android (no 1.3 needed, but SteamVR's layer there); 2. BC textures for Sarek; 3. WayVR, if the probe is good and
upstream or the driver gives descriptor indexing; 4. the rest of 1.3, for no one today.

## The layer

- Off unless a program is started with it: `q1vk13 [ext|1.2|1.3] [--steamvr] PROGRAM`, or `QUEST1_VKSHIM_LAYER=.../libVkLayer_quest1_vulkan13.so` for our Vulkan shim. On a PC, and on Android,
  an ordinary explicit layer, `VK_LAYER_QUEST1_vulkan13`.
- **`ext` (default)**: the extensions are listed, the version stays 1.1.128. **`1.2`, `1.3`**: the version too. Every feature query still tells the truth, a device that asks for a missing one is
  refused, and the list of what is missing goes to stderr once. A program that uses something without asking gets a NULL function.
- The chain is made inside the layer, because our shim loads a single one: ours, Khronos' synchronization2, (SteamVR's with `--steamvr`), the timeline semaphores, the driver. With SteamVR's layer below,
  the extensions that it only pretends to have are taken off the list again.
- When `qgl_config.txt` shows one of the driver's own, the layer steps aside for it.
- Its limits: at most 8 distinct queues in one submission's waits; a host query reset on a device with several queues waits for the GPU; pipeline layouts destroyed by a program are kept until the
  device goes (maintenance4 lets it destroy them while in use).

## How it is tested

- `src/vk13/test/vk13test.c`: 19 tests by result (pixels, numbers) and 7 probes of the driver's hidden extensions. The same program runs on the headset.
- `src/vk13/test/hide11.c`, a layer under ours that makes Mesa's software driver look like the headset's: 1.1, its extensions, its missing features, later functions absent, its immediate timeout for
  an endless wait. It stops the program when anything newer gets through.
- `tests/test_vk13.py` runs both (skipped without the headers or lavapipe, which pr-checks.yml does not install today), `src/vk13/test/test_spirv.c` checks the rewritten shaders word by word.
- Also run by hand, 2026-12-24 [V]: the validation layer *below* ours (what the driver would get: no error but the test's own objects left at the end); the headset's own way of loading
  (`quest1_vkshim.c`, then the layer), alone and with SteamVR's layer below: 19 of 19 each time.
- **Khronos' conformance tests** (VK-GL-CTS `vulkan-cts-1.3.10.0`, its render pass, synchronization, query, imageless framebuffer and API groups only: `src/vk13/test/run-cts.sh`), 2026-12-24 [V],
  42,257 cases picked from their list, over the cut-down Mesa driver:

  | | Passed | Not supported | Failed |
  | --- | --- | --- | --- |
  | `ext` | 15,087 | 27,162 | 6: three also fail on Mesa alone, three come from `hide11` hiding what Mesa has (BC textures, dma-buf) |
  | `1.3` | 15,090 | 27,156 | the same 6; `robustImageAccess`, a gap of the table; functions given under their old KHR name without its extension; one structure left unfilled, fixed since. A smaller list of 9,353 also has the inline blocks' limits and the functions of the missing dynamic states and buffer addresses: gaps of the table |

  Among them 2,239 of dynamic rendering, 2,795 of timeline semaphores, 2,432 of ordinary render passes, all passed. "Not supported" is mostly geometry and tessellation shaders, several queue families, and extensions
  newer than 1.3. The tests found five faults of the first version (git log), two of them in how Khronos' layer reacts to ordinary programs.
  Not covered: windows (`wsi`), shaders beyond the ones above, and everything that Qualcomm's compiler and driver do in their own way.

## On the headset

Build with `src/vk13/build.sh` (WSL), copy `out/` to the headset (`scp -r out root@192.168.77.1:/userdata/vk13`). SteamVR and Steam stopped, through the lock (AGENTS.md,
section 5), nobody wearing it. As root:

```sh
chmod -R a+rX /userdata/vk13; chmod +x /userdata/vk13/{vk13test,q1vk13,probe.sh}
timeout 700 bash /userdata/vk13/probe.sh     # about a minute [G]; log: /userdata/vk13-probe.log
```

It installs nothing: each step has a private view of `qgl_config.txt` with one more extension shown. A GPU fault is possible in the probes (Qualcomm hid these for a reason); the log names the step.

| Step | What it decides |
| --- | --- |
| the layer, `ext` then `1.3` | whether Qualcomm's driver takes what Mesa's took: 19 `ok` expected. Fences and `OpKill` are the likeliest surprises [G] |
| descriptors kept in memory; `VK_EXT_descriptor_indexing` twice | WayVR. All three `ok`: worth a try with `0xc9bad40c=1`. Update after bind fails: WayVR is closed for good |
| extended dynamic state, demote, scalar layout, float16/int8, buffer address | which gaps of the table close with one line of `qgl_config.txt`, without code |

## Next, and not

Worth it: the probe (minutes). If descriptor indexing works, WayVR with `q1vk13 1.3 --steamvr`. If the layer is wanted in Lepton, the NDK build (no glibc-only call that I know of; not tried [G]). A place in `tools/build-native.sh` and an
installed `q1vk13` once a program uses it.

Not worth it: emulating dynamic state, the memory model, inline blocks or dot products for a "complete" 1.3 that no program here would use; anything for DXVK 2.x, Direct3D 12 or Zink; announcing 1.3 to every program, which switches the
heavier paths of programs that run well on 1.1.
