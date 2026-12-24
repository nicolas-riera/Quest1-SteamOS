# Vulkan 1.2 and 1.3 for applications: what this GPU can be given

2026-12-24. The question: the Adreno 540's driver stops at Vulkan 1.1; can the headset offer 1.3, for programs that run on it?
The layer is `src/vk13`. It continues [adreno-vk-extensions.md](adreno-vk-extensions.md) (what the driver hides) and
[games-scouting.md](games-scouting.md) (what games ask for). Marks: **[H]** seen on the headset (`vk13test`, 2026-12-24, "On the headset" below), **[V]**
verified on the PC only (Mesa's lavapipe cut down to the headset's driver), **[R]** read in a source, a registry or a recorded file, **[G]** guessed.

**The second probe, on the headset, 2026-12-24 (08:27)**: 25 tests passed, none failed, 3 skipped, announced as 1.1 and as 1.3: query reset and imageless
framebuffers are the layer's own now. `VK_EXT_shader_demote_to_helper_invocation` works in the driver once shown.

## In short

- **A conformant Vulkan 1.3 is not possible here.** 14 of its requirements are missing with the driver as it is, 12 with the
  extensions it hides and that work. Of the hidden ones tried, five work and three are dead.
- **A good half of it is, and is cheap**: dynamic rendering, synchronization2, timeline semaphores, copy_commands2, imageless framebuffers,
  host query reset, maintenance4, 64-bit format flags, zeroed shared memory, SPIR-V up to 1.6. All of it is in the layer, and works on
  Qualcomm's driver [H].
- **Few programs need it.** Of those looked at, 1.1 is enough for all but WayVR and today's DXVK, Zink and gamescope. The layer opens none of these
  four; WayVR is one untrue answer away ("WayVR", below). So the limit of standalone use here is not the version number: it is the memory, the
  missing BC textures and geometry shaders, and for SteamVR's clients the shared semaphores, which we have.
- So: the layer stays off by default, out of the releases until a program uses it, and is a tool for the program that needs it.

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
| timeline semaphores | 1.2 | hidden, and dead: the kernel has no timelines | **layer** [H]: `vk13_timeline.c`. One empty submission per GPU wait, no thread |
| imageless framebuffers | 1.2 | hidden, **dead** [H]: it crashes | **layer** [H]: the framebuffer is made at the first use, then kept |
| host query reset | 1.2 | hidden, **dead** [H]: just after the reset it calls the queries available | **layer** [H]: the reset goes in front of the next submission |
| image_format_list, separate_stencil_usage | 1.2 | hidden | **layer**: hints; the stencil's usage is added to the image's |
| synchronization2 | 1.3 | no | **Khronos' layer** [H], under ours: old barriers from new ones, a little coarser |
| dynamic rendering | 1.3 | no | **layer** [H]: a kept render pass and framebuffer. Costs nothing on a tiled GPU: it is a render pass |
| copy_commands2 | 1.3 | hidden | **layer** [H]: the same commands |
| maintenance4 | 1.3 | no | **layer** [H]: an object is made, asked for its size, destroyed |
| format_feature_flags2 | 1.3 | no | **layer** [H] |
| subgroup size control | 1.3 | hidden | **layer**: there is one size (32), so min = max and nothing to choose. `computeFullSubgroups`: **missing** |
| shader terminate invocation | 1.3 | hidden | **layer** [H]: `OpKill`, which means the same in Vulkan |
| zero-initialized shared memory | 1.3 | no | **layer** [H]: a store and a barrier at the shader's start |
| SPIR-V 1.4, 1.5, 1.6 | 1.2, 1.3 | 1.4 hidden | **layer** [H]: rewritten to 1.3 (`vk13_spirv.h`); a module that needs more is refused with a message |
| extended dynamic state 1 and 2 | 1.3 | 1 hidden, **dead** [H]: cull mode and depth test set by a command change nothing; 2 no | **missing**. Without the driver: a pipeline per combination, compiled in the middle of a frame |
| uniform buffer standard layout | 1.2 | hidden | **missing**; probably only a rule the driver does not check [G] |
| subgroup extended types, broadcast with a dynamic id | 1.2 | hidden; no | **missing**; rewriting possible, no program asks |
| depth/stencil resolve | 1.2 | hidden | **missing**: listed, because dynamic rendering depends on its name, with no mode in its properties |
| demote to helper invocation | 1.3 | hidden, **works** [H] | the driver's, for a program started by `q1vk13` |
| buffer device address | 1.3 | hidden, **works** [H] | the driver's, for a program started by `q1vk13` |
| Vulkan memory model | 1.3 | hidden | **missing**; rewriting possible in most cases, delicate |
| robust image access | 1.3 | no | **missing**; the GPU likely does it, nothing says so |
| inline uniform blocks | 1.3 | no | **missing**; a buffer behind the set could do it, no program here asks |
| integer dot product | 1.3 | no | **missing**; expansion to multiplications, easy, no program here asks |

Optional, but asked for by many "1.3 programs": **scalar layout**, `shaderFloat16`/`shaderInt8` and **non-uniform descriptor indexing** (hidden, **work**
[H]: compute shaders only were tried), **update after bind** (hidden, **dead** [H]: a recorded set keeps the contents it had), 16 and 8-bit storage and draw indirect count (hidden, not tried). Impossible at any version: geometry and tessellation shaders, BC textures, 64-bit integers,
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
| **WayVR** 26.12 | 1.3, `dynamicRendering`, `descriptorIndexing`, sampled images updated after bind [R, `wgui/src/gfx/raw.rs`] | **No**, as long as the layer tells the truth: update after bind does not work here [H], and WayVR leaves out a GPU that says so. It may not need it: "WayVR", below. The version, dynamic rendering and its shaders (SPIR-V 1.6: all 14 come out valid for 1.1 [V]) are there |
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

By real use on this headset: 1. SteamVR's clients from Android (no 1.3 needed, but SteamVR's layer there); 2. BC textures for Sarek; 3. WayVR, if one
wants it enough for the untrue answer below; 4. the rest of 1.3, for no one today.

Who can use it now: a program of one's own, or one that asks for extensions and takes what it finds. Among those above, nobody gains a start from it today.

### WayVR

Update after bind means: a set written again *after* it was bound shows its new contents to commands already recorded. On this driver a draw or a
dispatch takes the contents when it is recorded: written between the bind and the dispatch, the new ones are read; written after the dispatch, the old ones [H]. **A copy of
the set in the layer would not do**: the driver already behaves as if it made one, and that is what is wrong. To do it right the layer would have to
keep each command buffer and record it at the submission: a driver's worth of code.

But by its source (v26.12.0, `capture.rs` `render_screen`, `pass.rs`) WayVR never needs that: for each picture it writes the set, *then* records the bind and the draw. The earlier
frame, still on its way, keeps the old picture, which is what one wants. It asks for the feature because writing a set that is in use is
forbidden without it. So it would likely draw right here [G], if the layer answered "yes" to `descriptorIndexing` and `descriptorBindingSampledImageUpdateAfterBind`. That answer is untrue, and the
rule of this layer is to give none; it could only be an option named for what it is, for that one program. Not made: a decision, not a technical question.

## The layer

- Off unless a program is started with it: `q1vk13 [ext|1.2|1.3] [--steamvr] PROGRAM`, or `QUEST1_VKSHIM_LAYER=.../libVkLayer_quest1_vulkan13.so` for our Vulkan shim. On a PC, and on Android,
  an ordinary explicit layer, `VK_LAYER_QUEST1_vulkan13`.
- **`ext` (default)**: the extensions are listed, the version stays 1.1.128. **`1.2`, `1.3`**: the version too. Every feature query still tells the truth, a device that asks for a missing one is
  refused, and the list of what is missing goes to stderr once. A program that uses something without asking gets a NULL function.
- The chain is made inside the layer, because our shim loads a single one: ours, Khronos' synchronization2, (SteamVR's with `--steamvr`), the timeline semaphores, the driver. With SteamVR's layer below,
  the extensions that it only pretends to have are taken off the list again.
- `q1vk13` shows the program, and it alone, the driver's hidden extensions that work: scalar layout, float16 and int8, descriptor indexing, buffer addresses, demote. bwrap gives it
  its own view of `qgl_config.txt`; the system's file is not touched, and the key of timeline semaphores is never in it. `Q1VK13_HIDDEN=0` leaves them hidden.
- When `qgl_config.txt` shows one of the driver's own, the layer steps aside for it, **except for the three dead ones on this GPU**, which it takes off the list: the installed `qgl_config.txt` shows two of
  them to every program. Update after bind is answered "no" whatever the driver says.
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

First run, 2026-12-24, version 1 of the layer, SteamVR and Steam stopped, `probe.sh`:

| Step | Result |
| --- | --- |
| the layer, `ext` and `1.3` | 18 of 20 the same in both: everything passed but the two below. It took what Mesa took, `OpKill` and the fences included |
| host query reset | **failed**: right after `vkResetQueryPool` the queries were available. The cause was not the layer's reset but the **driver's own**: the installed `qgl_config.txt` shows that extension, so the layer had stepped aside; the step that asked for the driver's own failed with the same words |
| extended dynamic state | **dead**: four strips drawn with different cull modes and depth tests all came out the same. Shown by the installed file as well |
| a set written after the bind, with descriptor indexing and without | **the old contents** are read, both times |
| imageless framebuffers, the driver's own | **crash** in the driver; the layer's own pass |
| scalar layout, float16 and int8, non-uniform indexing, buffer device address | **work** |
| demote | not known: this layer refused the shader before the driver saw it. It goes through now when the driver's extension is shown |

No GPU fault came from it; the ones in the log were one of Steam's from hours before, printed at each step (the script shows new ones only now).

Second run, the same day, b01d60d, started by `q1vk13`: **25 passed, none failed**, 3 skipped as they should be, as Vulkan 1.1 and as 1.3. The layer's own query reset works, bwrap's private file is read, demote
works with the driver's key (it has joined the others in `q1vk13` since), and the driver is right about queries reset by a command.

To run it again: build with `src/vk13/build.sh` (WSL), copy `out/` to the headset as `/userdata/vk13`, SteamVR and Steam stopped, through the lock (AGENTS.md, section 5), nobody wearing it. As root:

```sh
chmod -R a+rX /userdata/vk13; chmod +x /userdata/vk13/{vk13test,q1vk13,probe.sh}
timeout 200 bash /userdata/vk13/probe.sh     # four steps, seconds each; log: /userdata/vk13-probe.log
```

## The two dead extensions that everyone is shown

The installed `qgl_config.txt` shows extended dynamic state and host query reset to every program that sees that file. Who uses them, by source (2026-12-24):

| | Extended dynamic state | Host query reset |
| --- | --- | --- |
| vrcompositor (2.19's binary) | **needs the name**: in its list of 18 with the timeline semaphores. Its use of the functions was not looked at again (steamvr-port.md: not on the default path) | **needs the name**, and calls it for its GPU times |
| SteamVR's client in programs | not in its list | in its list with dynamic rendering, for a newer renderer |
| Steam's pages (CEF 126.0.6478.183, ANGLE 5d4df51d) | ANGLE would turn it on: no check of Qualcomm's. `steam-webhelper-gpu` turns it off since 2026-11 (nothing was drawn) | **used**: the only condition is the feature |
| Chromium's Flatpak (157, ANGLE c56e2a4a) | the same, and turned off in its flags | the same condition; but its sandbox does not have `/data/vendor`, so the driver hides both there |
| vrwebhelper | draws on the CPU | the same |
| Any other program on our shim (now that linked ones start) | gets the dead one | gets the dead one |

- **Extended dynamic state can only hurt.** Nothing is wrong today: the two that would use it have it turned off by a flag. Proposed: the shim leaves it out for every program but vrcompositor (the list, the feature, the functions as NULL).
  Then a new program is safe without a flag. To measure: Steam's dashboard and SteamVR as before, and `vk13test probe_dynamic_state` without the layer must say `skip`.
- **Host query reset is perhaps not dead where it counts.** What fails is a read *between* the reset and the next submission. ANGLE and SteamVR read after the submission, and there the driver
  says "not ready" as it should: our layer counted 629-649 such reads in 10 s from vrcompositor (steamvr-port.md), which has only the driver's reset. ANGLE without the extension waits for the submission to end instead. So hiding it could cost
  something, and should wait for one test, the driver's own reset with queries used again:

  ```sh
  runuser -u steamos -- env QUEST1_VKSHIM_LAYER=none LD_LIBRARY_PATH=/usr/local/lib/quest1-vk:/opt/hybris/lib \
      LD_PRELOAD=/opt/hybris/lib/libbionictls.so timeout 40 /userdata/vk13/vk13test query_reuse
  ```

  `ok`: leave it. `FAIL`: hide it in the shim too, and give vrcompositor the reset of `quest1_facet.c` (`fx_ResetQueryPool`), which is there and off; to measure then, vrcompositor's frame rate and its `query results` line.

## Next, and not

Worth it: the one test above, then extended dynamic state hidden in the shim. If the layer is wanted in Lepton, the NDK build (no glibc-only call that I know of; not tried [G]). A place in `tools/build-native.sh` and an
installed `q1vk13` once a program uses it.

Not worth it: emulating dynamic state, the memory model, inline blocks or dot products for a "complete" 1.3 that no program here would use; anything for DXVK 2.x, Direct3D 12 or Zink; announcing 1.3 to every program, which switches the
heavier paths of programs that run well on 1.1.
