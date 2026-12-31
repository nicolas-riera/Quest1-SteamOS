# Direct scanout and 72 Hz reprojection

How SteamVR's frames reach the Quest 1 panels, and the plan for smooth head motion when vrcompositor
renders below 72 fps.


## 2026-12-27: the tones at each rate (issue #273)

Worn, the same picture was lighter at 60 Hz than at 72, darker and more contrasted at 80 and 90, and more contrasted again at 104.

**It is the panels.** They are set at the factory for 72 Hz, and Meta's tree has no gamma that goes with a rate (table in "60 Hz, on both makers'
panels"). The same level gives another light at another rate, and red, green and blue do not move by the same, green the most.

**Measured** on Samsung's panels, the right one, with a webcam (Logitech C110) held against the lens, its exposure and white balance locked. The
display engine's last table held flat levels on both panels (`tools/headset-dev/paneltone.c`), so nothing before it counts, brightness included. The camera is no light
meter: no level of light is read from it, each level is only matched with the level of 72 Hz that looks the same to it. Four exposures; the pictures' rows made
linear first, as the panels flicker in short exposures. 72 Hz measured again after the others: the same within 0.5 level (of 255).

What a level looks like, in levels of 72 Hz (red / green / blue):

| level | 60 Hz | 80 Hz | 90 Hz | 104 Hz |
| ---: | --- | --- | --- | --- |
| 24 | +1.0 / +1.8 / +1.1 | -0.9 / -1.2 / -0.8 | -1.9 / -2.3 / -1.5 | -0.7 / -1.6 / -0.6 |
| 32 | +1.1 / +1.6 / +1.1 | -0.8 / -1.0 / -0.7 | -1.5 / -2.0 / -1.4 | -0.2 / -1.1 / -0.2 |
| 72 | +1.1 / +1.5 / +1.0 | -0.6 / -0.9 / -0.6 | -1.2 / -1.7 / -1.1 | +0.9 / +0.3 / +1.2 |
| 112 | +0.8 / +1.1 / +0.9 | -0.7 / -0.9 / -0.7 | -0.9 / -1.4 / -0.9 | +1.9 / +1.5 / +2.3 |
| 208 | not sure, under 2 | -0.4 / -0.6 / -0.8 | not sure, under 2 | +3.1 / +3.1 / +3.6 |

Two levels at 24 are a fifth of its light, at 208 a fiftieth: that is why the dark parts show it. Under level 14 the panels gave nothing that the camera saw.

**The correction** (`quest1_tone.h`): for each rate a table, for the level of 72 Hz the level that gives the same light at this one. Monado writes it to the display
engine's PGC (`apply_tone`, `comp_window_mdp_panels.c`) when the measured rate changes and each time the panels are powered up. That stage comes after the PCC, so the
brightness and the colour gains stay as they are. No GPU time and no memory traffic: the hardware reads its table for each pixel. 72 Hz has none. AUO's panels are left
alone: nobody measured them.

**Checked through the whole path**: a fixed grey over the whole view, an overlay of SteamVR's, by vrcompositor and Monado to the camera, at 2 % of brightness, so in the
dark levels. The light's difference from 72 Hz over four greys and three colours, the least and the most:

| | without (the table off) | with |
| --- | --- | --- |
| 60 Hz | +5 to +25 % | 0 to +10 % |
| 80 Hz | -3 to -14 % | -5 to +7 % |
| 90 Hz | -8 to -26 % | -3 to +7 % |
| 104 Hz | -17 to +2 % | -9 to +7 % |

What is left is about what the rounding to the panels' 8 bits makes at such levels.

**The left panel** through the same path, its light against 72 Hz: without, 60 Hz +2 to +29 %, 80 Hz -1 to -13 %, 90 Hz -5 to -27 %, 104 Hz -18 to +2 %; with, 0 to +10,
-5 to +7, -4 to +8 and -9 to +7 %. It moves as the right one does, so one set of tables does for both. One headset was measured; its owner has worn it since and finds the colours right.

## 2026-12-26: the first picture, up to three seconds late (issue #227)

The owner: "when I put the headset on, a good second or two pass before there is anything on the panels". Their log: the proximity sensor at 13:06:19.32,
the panels lit 43 ms later, the first picture at 13:06:21.82. In between Monado made its warp's objects (lens mesh, buffers, a dozen pipelines), which it
did at the first picture it had to show: 1.5 to 3.2 s in 7 starts of that day. So it was the first time after each start of SteamVR, not each time.

- **Made as soon as the layer's buffers are there** (`warp_prepare`), while the panels show nothing of ours. On the headset: ready 3.2 s after the layer
  connected, panels dark, nobody wearing it.
- **A start with the headset on** showed what else was wrong: `target_check_ready` lit the panels when the layer connected, before any picture. The boot
  animation's last picture went away at 24.2 s and the first one came at 27.7 s: 3.5 s of black. The panels are lit by the layer's first frame now
  (`direct_tick`): the logo stays until 28.10 s, the picture is there at 28.12 s.
- `tests/test_monado_first_picture.py`. Worn: the panels are lit 0.40 s after the sensor when they were powered down and 0.12 s when they were
  only dark, with no late picture; the wearer says it is much better.

## 2026-12-24: the VR apps that run on the headset itself were black

Found with the first Quest game's engine, then with SteamVR's own OpenXR test (`helloxr`): 72 frames a second, no error, and nothing but black
around the dashboard. vrcompositor draws an app's picture in its **distortion pass** only, and scene mode drops that pass, since
Monado's warp has the lens. Steam Link VR had the same fault on 2026-11-11 and got its way out; nothing else on the headset was a scene
app then, so nobody saw that the way out was the stream's alone.

The pass's uniforms (2800 bytes, `quest1_modifier_pose.c`) begin with a number that is not 0 when it draws a picture (which of three it is:
next section). Since a frame drew one, `qs_pictured` is true for half a second, and the frames go as a stream's not composited by Monado: the eyes into vrcompositor's own images, its distortion
pass stretched over the eye's buffer. An app's frames read their pose from two memories in turn, where the layer kept one
(`quest1_pose_mems.h`, `test_pose_mems.c`), and the pose is taken at the submit: vrcompositor writes it after the bind.

Checked in snapshots of the panels: helloxr's surroundings show, the dashboard over them, 71.6 frames a second. A real stream at 104 Hz as before (103.7 at
rest, 0 to 2.4 late frames a minute with Steam's pages at work).

## 2026-12-24: an app's picture composited by Monado (issue #175)

That pass cost an app what it cost the stream before 2026-12-04, and more: the GPU's rings give vrcompositor's work before the app's. Per
frame at 72 Hz, with Quake: the distortion pass 3.4 ms, the eyes' images cleared 1.2 to 1.5. Now an app's picture goes the stream's way
(`src/vklayer-steamvr/quest1_appcopy.c`, rules in `quest1_appcopy.h`): copied into a stream buffer, and put under the frame by Monado in the
warp it runs anyway. Nothing changes in Monado.

| 72 Hz, the same boot, QuakeQuest, SteamVR's dashboard open over it | Before | Now |
| --- | ---: | ---: |
| the game's frames a second | 43 | 71 |
| GPU busy | 97 % | 85 % |
| vrcompositor, ms of GPU a frame | 8.8 | 5.5 |
| Monado's warp, ms | 2.2 | 2.7 |

What is left of vrcompositor's is mostly the dashboard's three panels. In snapshots the picture is where it was, in the same colours, in both eyes.

- **Which picture.** vrclient fills a ring of three textures an eye. vrcompositor's vertex shader takes the newest when it is of the right eye,
  else the frame's own (`q1_app_slot`). They are bindings 9, 10 and 11 of the pass's descriptor set, one picture each, as many as the pipeline
  was made for; the shader has them as one array at 9. Reading the array's elements only, the layer knew the first of the three and let go at
  each try.
- **When.** vrcompositor writes which is the newest, and its pose, after it recorded the frame. So the copy is recorded at the submit, in a
  command buffer of the layer's that runs right after vrcompositor's, in the same batch.
- **A copy, not the app's own texture.** vrclient writes a texture again once vrcompositor's frame is done with it, and Monado warps the same
  frame again after that, for as long as no newer one comes. The copy runs before the submission that gives the textures back, so nothing about
  that changes; read in place, each would need a release of Monado's that vrclient has no place for. Up to four buffers of 16 MB for
  textures of 1444x1444, freed 10 s after the last use.
- **When the old way is taken**: the first eight frames of an app, looked up at their submit as for a copy; while the picture has another size
  than the buffers (10 s); and for 1 s, 2 s, 4 s, then for good, when a picture is not known, which should not happen. That one frame shows the
  last picture where it was. From one way to the other nothing moves: the same uniforms place the picture. It is a little sharper the new way,
  resampled once instead of twice.
- **An app that loads, stops or ends.** SteamVR puts a picture of one pixel in the place of those that are not there: it is copied as any other,
  as vrcompositor's pass would draw it, and says nothing about the app. An app slower than the panels has its newest picture shown again
  with its own pose.
- **An app that stops for more than half a second** went black when it stood at the first picture of the ring: that number was taken for a count of
  layers, 0 for none. An app that drew is now shown until vrcompositor no longer runs the pass (`q1_pose_app_shows`).

The layer built with `tools/headset-dev/app-trace.patch` takes "drawapp" in `/tmp/quest1-layer` for the old way, to compare on one boot.

## Current state (2026-11-01)

`/etc/quest1-direct-scanout` = 1 enables it (read by `/usr/local/bin/steamvr-q1`, which exports
`QUEST1_DIRECT_SCANOUT=1` and `QUEST1_DISPLAY_SIZE=2880x1600`).

- **driver_quest1** (vrserver) declares the real Quest 1 lens distortion (`ComputeDistortion`, Meta's
  CatmullRom10 model, per-channel chroma) and a 2880x1600 display. The left eye is drawn in the
  right half of the display image and the right eye in the left half, because the panels show the
  framebuffer turned by 180°. `QUEST1_DIRECT_FLIP` (from `/etc/quest1-direct-flip`, 19) holds the
  orientation fixes found on the device: bits 1+2 (vrcompositor's distortion v runs bottom-up, on
  the output and on the texture side), and 16, which mirrors the lens model's vertical asymmetry
  (lens centre 2.72 mm, 47 deg up / 53 deg down) without turning the image: 19 is now the default,
  user-judged better than 3 for distortion and chromatic aberration at the top and bottom. Bit 8
  (mirror u) is wrong: it puts each lens centre on the temple side and the eyes look far too
  far apart.
- **The compat layer** (`src/vklayer-steamvr/quest1_scanout.c`, inside vrcompositor) gives
  vrcompositor plain 2880x1600 swapchain images that are never rendered to. Each eye's distortion
  render pass is redirected into a 1440x1600 gralloc buffer of its own at x = 0 (`half_*` fields
  of `struct qd_swapchain`; twin image views and framebuffers; the right half's viewports and
  scissors move left). Reason: on the Adreno 540 blob, a render area at x = 1440 of a linear image
  comes out as repeated 320-px columns, and rendering into a 2880-wide linear image is slow.
- **The commit**: when a frame is rendered, the layer itself commits the two half buffers on
  `/dev/fb0` (`MSMFB_ATOMIC_COMMIT`, DMA pipes 64 and 128, `MDP_BGRA_8888` because vrcompositor
  writes through B8G8R8A8 views). Retire fences answer `vkWaitForPresentKHR`, release fences free
  the images.
- **Monado** stops compositing while `/tmp/quest1-scanout` names a live process and only keeps the
  panels powered while the headset is worn (proximity). Before powering the panels down it creates
  `/tmp/quest1-panels-off`, waits 60 ms, and removes it after powering them up: the layer must not
  commit in between, because a commit queued while the panels power down never completes and wedges
  mdss (every later FBIOBLANK times out; only a reboot recovers).

Cost (GPU timestamps per render pass, `runuser -u steamos -- touch /tmp/quest1-gputime`, result
in `/tmp/quest1-compat-vrcompositor.log`): ~18.7 ms per frame with the Steam dashboard open and the
Aurora environment (per eye: ~3.4 ms environment, ~1 ms overlays, 2.7–5 ms distortion with 6 texture
samples per pixel), so ~40 fps. Monado no longer uses the GPU.

**Problem**: nothing re-projects between vrcompositor's frames any more (Monado used to, at 72 Hz),
so at ~36–40 fps the world judders when the head turns.

### 2026-11-06: 72 fps with the dashboard shown

vrcompositor's frames are serial: it records (CPU), submits, polls its fence every 100 µs until the GPU is done,
then waits for the next vblank event. Its CPU time and its GPU time add up, and a frame that ends after the vblank
costs a whole period. Measured with the panels on (`QUEST1_IGNORE_PROX=1` for Monado), head still, dashboard
shown, passthrough on (`/root/tmp/bench.sh`-style: average of the layer's `display:` lines over 30 s):

| Change | fps | render thread CPU per frame | GPU per frame |
|---|---|---|---|
| before | 53.1 | 4.04 ms | 11.5 ms |
| `vkCmdUpdateBuffer` through the layer's staging (quest1_compat.c, `ub_*`) | 54.2 | 3.11 ms | 11.3 ms |
| + UBWC scanout buffers (`QS_AHB_USAGE`) | 58.6 | 3.09 ms | 10.1 ms |
| + 4 swapchain images | **71.9** | 3.04 ms | 10.2 ms |

- **vkCmdUpdateBuffer**: the blob gave each one a 4 KB KGSL object of its own (alloc ioctl, mmap, IOMMU map, info
  ioctl, and the unmap and free when the command buffer is reset): ~18 a frame, ~940 a second on the render
  thread (`perf record -e kgsl:kgsl_mem_alloc --call-graph dwarf`). The layer copies the data into host-visible
  buffers it keeps per command buffer and records a `vkCmdCopyBuffer` (the same transfer write).
  `QUEST1_BLOB_UPDATEBUFFER=1` restores the blob's path.
- **UBWC**: gralloc's `VENDOR_0` usage gives compressed buffers. vrcompositor's distortion pass writes ~2.3 ms
  per eye into them instead of ~2.75 into linear ones, and Monado's warp reads them in ~1.2 ms instead of ~3 ms.
  Tiled surfaces ignore the B8G8R8A8 swap (the Adreno stores them as RGBA, like Mesa's freedreno does): mdss scans
  them as `MDP_RGBA_8888_UBWC` and Monado samples them without its red/blue swizzle (only applied when the layer
  says `bgra`). Checked against a CDP capture of the same Steam page. Snapshots of UBWC buffers are GPU copies
  into a linear buffer (`qs_snapshot_copy`); the linear snapshots used to have red and blue swapped.
- **4 images**: Monado holds the image on the panels and the one queued for the next vsync, so with 3 the
  next `vkAcquireNextImageKHR` waited for a vsync (~1.5 ms a frame on average, the margin that was missing).
  The app's 2880x1600 images are only handles (never rendered to or read): they share one allocation, so the
  fourth image costs only its two gralloc halves.

### 2026-11-07: vrcompositor renders straight to memory (RenderMode=Direct)

Worn, with the controllers in view, vrcompositor was at 37-46 fps: ~18 ms of GPU a frame in ~40 render passes
(per eye: distortion 2.5 ms, passthrough 2.2 ms, each controller part in a pass of its own, ~0.08 ms for the
smallest). The Adreno blob's tiled path loads and stores the 1500x1664 eye image around each pass; the Frame's
own setup avoids it for vrcompositor (`TU_DEBUG=sysmem`, docs/steamframe-stack.md). The blob's equivalent is
the `RenderMode` key of qgl_config.txt (`Direct`, docs/adreno-vk-extensions.md), given to SteamVR alone: its unit
binds `/etc/quest1/qgl_config-steamvr.txt` (the system's file plus that key, written by holo-frame-mode.sh) over
`/data/vendor/gpu/qgl_config.txt`. Same image (snapshot checked), measured head still, dashboard shown, no
controllers:

| | GPU per frame | smallest passes | distortion per eye | fps |
|---|---|---|---|---|
| tiled (blob's default) | 14.1 ms | 0.08-0.1 ms | 2.2 ms | 55 |
| `RenderMode=Direct` | 9.3 ms | 0.02-0.04 ms | 1.9 ms | 72 |

The first ~40 s after SteamVR starts run slower (shaders, the dashboard loading) before it settles. GPU clock
pinned at 710 MHz instead of the governor's 596: only +3 fps worn (the passes were memory-bound), not kept.
The GPU clock and the DDR vote (cpubw at its maximum already) are not the limit.

### 2026-12-28: so does Monado

The same key, for Monado's own process: `monado.service` binds the same file. Its re-projection is one pass over each panel without blending,
which a tiled path only loads, stores and cuts up. Measured with the panels lit and nobody wearing it, on one boot, Monado restarted each time [M]:

| GPU, ms | tiled (as before) | direct |
| --- | ---: | ---: |
| the warp, Beat Saber's menu, 72 Hz | 2.22, 2.24, 2.21 | 1.67, 1.67 |
| the same with a spectator | 2.28, 2.30 | 1.72, 1.73 |
| a picture for the spectator | 0.69 | 0.65 |
| the warp, SteamVR's home, menu closed, 90 Hz | 2.91 | 2.71 |

At 90 Hz with Steam's menu open the GPU is full, and what the warp leaves goes to vrcompositor. By turns, 8 s a scene (`accept.py alone`), its frames a
second: Steam's page still 86.7 and 87.0 -> 89.8 and 89.5, used 85.7 and 86.0 -> 89.4 and 88.0; with the room view 88.2 to 89.3 -> 89.0 to 89.8. A
first pair, not by turns, had said the opposite with the menu open: the first scenes after a start are slower, whatever the mode.

The picture is the same: SteamVR's home moves by itself, 1.7 to 1.9 steps of 255 on average from one second to the next in either mode, and two pictures
of the same moment, one of each, are 0.26 apart (`QUEST1_WARP_USAGE=0`, compared on the headset). No late commit and no GPU fault of Monado's.

**The heavy song of docs/quest-games.md, "Every second frame", was measured with too dear a warp**: that bench had `QUEST1_WARP_USAGE=0` on, which only
snapshots need and which takes the compression off the panels' pictures. The 4.3 ms of warp there are 2.7 on a headset as it is installed, and 2.1 now.

A harder song, "Power of the Saber Blade" on Expert+: panels at 90 Hz, SteamVR at 72, simulated hands that move but cut few notes, the same 100 s, the
game started anew each time. GPU times are ms of each 13.9 ms period, one second in ten [M]:

| in this order | tiled | direct | tiled | direct |
| --- | ---: | ---: | ---: | ---: |
| all of the GPU | 10.77 | 10.14 | 10.87 | 10.09 |
| Monado | 2.70 | 2.09 | 2.74 | 2.05 |
| the game's pictures a second, average | 66.3 | - | 67.7 | 68.4 |
| the same, the worst 5 s | 59.3 | - | 62.6 | 64.5 |

(The second run was stopped before its end: GPU times only.) The GPU's part is sure. The pictures' is not: the two runs without differ by more than the last two
do. The GPU has a quarter of its time free there, and what holds the game back is its main thread, 83 % of a core at its highest clock (docs/quest-games.md).

Looked at on the way, for the two copies that a game's picture goes through (the engine's 1.0 ms, the layer's 1.07) [M]: the `pow()`s of the layer's are
free (1.36 ms with, 1.30 without, alone on the GPU); the textures shared with SteamVR are compressed (13169484 bytes for 13074432 of pixels);
`vkCmdCopyImage` takes three times as long as a draw. Nothing is left but to leave one of the copies out, which means that Monado reads SteamVR's own
texture.

### 2026-11-07: the pose prediction follows the measured latency

Worn, the warp's delta (render pose against display pose) was 1.5-5 degrees on average while the head turned
(max 13), and the user saw the distortion come back. Monado now measures, for each new frame, how late it reaches
the panels against the time its pose was predicted for ("pose age" in its `direct_tick` line): 22-25 ms with 3 or
4 swapchain images alike, so driver_quest1's fixed 30 ms prediction (pose publication to photons) was short: the
path is ~53 ms at 72 fps. Monado writes the 2-second average to `/run/monado/quest1-pose-age`; driver_quest1
(`ReadPoseAge`) adds half of it to its prediction (20-90 ms; fixed when `QUEST1_POSE_PREDICT_MS` or
`/tmp/quest1-pose-mode` sets one). The age then averages about 0 (-10 to +10 ms per frame).

That did not remove the distortion (user): during head turns the warp's delta stayed 1.5-2.2 degrees and so did
the "o jitter". o, the constant rotation between Monado's device space and driver_quest1's LOCAL, was estimated
from every frame (its render pose against Monado's head pose at the same time), so each frame's prediction error
went into it; that error has the same direction for a whole head turn, and the 5 % average followed it (the
53 ms prediction makes it larger). Now o only learns from frames rendered while the head turns slower than
15 deg/s (Monado's head pose 50 ms apart), where the prediction error is small.

The distortion was still there (user). Three checks on the table (panels on, warp outputs made linear with
`QUEST1_WARP_USAGE=0` for Monado's snapshot, `thr=0`), with temporary driver_quest1 builds, image shifts measured
by block matching on the dashboard (40 px patches, normalised correlation):

- Geometry, yaw: SteamVR rendering with the head pose turned by 5 degrees moves the dashboard +78..+82 px; Monado's
  warp of the straight frame by the opposite 5 degrees (`yaw=5`) moves it -76..-82 px, the same profile over the
  whole panel (and the same small vertical components, mirrored). The lens model matches SteamVR's distortion.
- Pose to frame association: frames rendered with the pose turned by +-3 degrees by frame parity (and recorded
  so) come out of the warp within 0-1 px of the untagged frame: each frame is warped from the pose it was really
  rendered with. Pitch and roll the same way: within 0-6 px, the same residual in both, i.e. the slow drift of o
  the tagged frames cause (keep tags under the 4 degrees at which o is seeded again, or o jumps).
- Outside the rendered image the warp samples black (CLAMP_TO_BORDER), no smeared edges.

So the warp itself is right for a still head; what is left happens only while the head moves: the size of the
corrections (worn: 4 degrees average, 16 max during fast turns) and the latency behind them. The prediction the
driver settles on swings between 50 and 77 ms: SteamVR's frames take ~65 ms from the pose's publication to the
panels. Next: an A/B with the user wearing the headset, switched live (warp off, a fixed prediction), to tell the
warp's corrections from the rendering's own latency.

The A/B, worn, switched live: warp off, no deformation (but the image trembles: every frame carries its
prediction error); warp on with a fixed 30 ms prediction (larger corrections), worse. A temporary per-vsync log in
Monado (the head pose each image is warped to against Monado's head pose at that display time, read 80 ms later)
gave 0.3-0.5 deg even above 250 deg/s, no late commit, never the output set on screen reused; LOCAL against
Monado's device space is one fixed rotation (within 0.7 deg from yaw 28 to 172 and pitch -76 to +54 deg), and
snapshots of warped outputs taken while the head turned show nothing torn. What was left: when the image is
really on the panels against Monado's pose clock. The warp's display time, vsync + 1.5 periods (21 ms) for a video
mode panel (`mipi dsi video panel`), switched live with `delay=`: 21 ms deformed, 10 ms better, 3 ms no
deformation (user). Both clocks are CLOCK_MONOTONIC (q1trackd asks libossdk for "now"), so Meta's head pose is
most likely ~18 ms ahead of its stamp. `MDP_DISPLAY_DELAY_NS` (3 ms) is now the display time of the warp and of
the pose age the driver's prediction follows: the prediction settled at ~43 ms instead of ~65, the corrections
shrank with it, and a still head gets 0.05-0.09 deg (raw frames).

Tilting the head back and forth still trembled a little: its turn-arounds passed the 15 deg/s stillness test (no
net motion over 50 ms, the largest prediction error) and o took estimates 0.7 deg off. o now learns only when the
head turned less than 5 deg/s over each of the two 50 ms spans before the frame's pose time. What remains is the
warp's own limit: it turns the image, it does not move the eyes (tilting moves them sideways by centimetres).

### 2026-12-25: the pose prediction glides

In Beat Saber's menu the prediction went up and down between 26 and 83 ms, at 72 Hz as at 104 with the lock (quest-games.md, "Does it
tremble more?"). Read in the code and in the logs we have, then modelled; **not measured on the headset yet**.

**Whose estimate it is.** Ours. driver_quest1 gives vrcompositor the head's pose already predicted and without velocities, so vrcompositor
adds nothing to it. It is the head's only: the controllers and the hands are given to SteamVR with their velocities and a time, and
SteamVR predicts them itself. A wrong prediction of the head is made right by Monado's warp for its turning; for its movement it is not, and
all that is near shifts, the hands too.

**Why it does not settle.** With a steady path from the pose to the panels it settles, in the model, at 72 and at 104 Hz. With a path that comes
and goes by a period it swings as it was seen to: 22 to 79 ms with one or two periods for 0.4 s, every 2 s. In a log of the game
from 2026-12-24, 21 of the 30 reports of late frames are of 9 ms and more, and 23 of the 36 of early ones just over the 5 ms that make a report: the frames
get early little by little, then late by a period at once.

**What moves the path in a game** [M], the same day, Beat Saber with the recorded head, each frame's times written by bench builds of the
driver and of Monado. In a song at 72 Hz hardly anything does: 34 to 39 ms, and the prediction settles. While the game loads and in its menu,
(1) vrcompositor's frame is late for 0.3 to 1 s when the scene changes or the GPU is full, and (2) Monado's waiting frame, "Open: the waiting frame"
below. And at 90 and 104 Hz with the lock, all the time, (3) the panels' own rate: "72 in other panels" below.

**What the correction added.** Each slip is a step in the picture, and nothing can be done about it here: it is known 0.2 s later. But the
prediction then followed in one step, a second one, and a third when the path came back. Steps of more than 4 ms per minute in the model, at 72 Hz, those
of the path and those the prediction added, and the error's spread (a script of that day, not kept; the test below has the same paths):

| the path | before | glides | spread before, glides |
| --- | --- | --- | --- |
| a period late for 0.2 s, every 2 s | 49 + 31 | 50 + 0 | 5.0, 5.5 ms |
| one or two for 0.4 s | 50 + 43 | 50 + 0 | 9.0, 9.8 |
| for 1 s | 37 + 35 | 38 + 0 | 5.5, 5.9 |
| for 4 s, every 8 s | 9 + 12 | 9 + 0 | 3.2, 3.5 |
| early little by little, a period in 3.5 s | 17 + 48 | 17 + 0 | 4.9, 5.3 |
| the same in 1 s | 59 + 119 | 59 + 0 | 6.0, 6.4 |

So the prediction moves by 0.07 ms per ms now (`q1_pose_predict_glide`): a movement is 7 % faster or slower for the 0.2 s that a period takes. The
range it goes through stays as wide: it follows the path. Waiting until a slip has lasted 2, 4 or 6 averages was tried in the model too: steps
mostly stay (0 to 40 a minute), and with slips of 1 s and more the poses are wrong by more (5.5 ms to 6.5, 7.1, 7.5).

**Made up for twice.** After a report Monado left 24 frames out, those that still have the old prediction. The wait is a time: up to 90 ms from the pose to the panels, 100
until the file is written, ~140 until the driver has read it. 24 frames are 334 ms at 72 Hz but 231 at 104. It is 340 ms now, and the glide's
time. This is a fault of its own, not the cause of the swing: at 72 Hz the swing was the same.

`test_pose_age.c` runs both sides on made-up frame times at 72, 90 and 104 Hz; it fails with the step, and with 231 ms.

**On the headset** [M], 2026-12-25, Beat Saber with the recorded head, one run each at 72 Hz. Steps over 4 ms a minute that the prediction added: 28 while the game loads and in its menu, 4 in
the song and its scenes; with the glide none. The path's own, 106 and 149 a minute in the two runs, stay. The error's spread while it loads was 6.7 ms in the one run and 10.1 with the glide, but the runs differ: replayed on the
frames of either run, the glide costs 0.7 and 2.0 ms there and 0.1 to 0.2 in the song. The replay of the old rule on the first run gives what that run had (30 steps for 28).

### 2026-12-25: 72 in other panels, the pose for the vsync that shows it

A Quest game has 72 frames a second whatever the panels' rate (quest-games.md, "72, whatever the panels run at"). They are made evenly and shown at the panels' vsyncs, so from one frame to the next the way from the
pose to the panels is up to a period longer or shorter: at 104 Hz by more than 4 ms at nearly every frame. The prediction is an average, and was right for none of them. Monado's warp makes the head's turning right; its movement it does not.

So while that lock runs beside another rate, `driver_quest1` predicts the pose for the panels' own moment nearest to now + the prediction (`q1_pose_at_vsync`; Monado's vsync page, and half a period after the vsync, when Monado says a picture is
shown). The prediction still glides; only the moment is chosen. Never earlier than the frame before's, 20 to 90 ms ahead; without the page, or with one older than 0.5 s, it is as before.

By turns on the headset [M], the same day, the glide in all of them; the last 39 s of a song, alone and with the spectator:

| Panels | | steps over 4 ms a minute | error, mean and spread | new frames, late commits |
| --- | --- | ---: | ---: | --- |
| 104 Hz | now + the prediction | 4075, 4092 | -0.4 ms, 3.0; -0.5, 3.0 | 71.7, 71.7 fps; 0 |
| 104 Hz | the panels' moment | 612, 743 | -0.6, 2.5; -0.5, 2.8 | 71.7, 71.8; 0 |
| 90 Hz | now + the prediction | 1080, 1089 | -0.5, 3.3; -0.3, 3.3 | 71.7, 71.7; 0 |
| 90 Hz | the panels' moment | 338, 166 | -0.4, 2.2; -0.2, 1.6 | 71.8, 71.8; 0 |

While the game loads and in its menu: at 104 Hz 925 and 1012 against 1453 and 1394, at 90 Hz nothing gained (606 and 483 against 509 and 460), vrcompositor's late frames are the steps there. What is left in a song is a prediction near the edge between two
vsyncs. **At 72 Hz in 72 it is not used**: the way is the same for each frame, and that edge makes more steps than it takes away (replayed: 37 to 67 a minute). 80 Hz: made-up frames only [T]. Nobody has looked at it yet: what a person would see is something near, while
the head moves sideways.

### Open: the waiting frame after a load

Monado lets one frame wait when two come in a period (`quest1_frame_queue.h`), and every frame is then a period late. It keeps doing so while more than 6 % of
the last 256 ticks or so found no new frame, until fewer than 2 % do. Loading takes the share to 18 % [M]. From there that mean needs 3.6 s x ln(18 / 2), 8 s and more,
while nothing is late any more: in a run at 72 Hz the frame was kept from second 19 to 43, though from 29 on there were 0 to 2 ticks a second without a frame (7 and 3 in
two of them).

**What would end it**: 144 ticks in a row that each brought a frame, the share set to 2 % then. On the arrivals and ticks of that run, 58 s of start and menu, a replay [G] has 12.6 % of the frames a
period late instead of 22.8, and 88 irregular steps a minute instead of 69 (each time it catches up, a frame is skipped). Nothing changes in the song. At 104 Hz with the lock 16.8 % instead of 17.1:
4 ticks in 13 have no frame there by design. **The replay is not the headset**: as the rule is, it finds 929 late frames where there were 1352. A direction, no amounts.
Fewer ticks than 144 bring back what was mended on 2026-12-24, the rule that changes its mind: with 5 % of the ticks empty at random, at 104 Hz, 0.1 changes a minute now, 0.6 with 144, 7 with 72, 12 with 36.
Counting a stall of the loading as one late frame does nothing (20.9 %).

Not done for now: it gains some seconds after a load, nothing at 104 Hz, and this queue is what was unsteady the day before. Missing: a trace of a stream. The
rule is the same for all of vrcompositor's frames, so a stream and the dashboard can meet it after any busy moment; with the dashboard over a song at 72 Hz no frame waited.

### 2026-11-07 evening: the warp ticks just before the vsync, display time 18 ms

Worn with the 3 ms display time the user found the re-projection laggy when turning the head. Two findings:
- The 20 ms old IMU samples libossdk extrapolates from (its state's sample time against the time asked) only
  happen while the panels are off: with them on (the cameras and the display's TE running) the samples are 4.3 ms
  old (p95 5.0) and Meta's "Delayed IMU" warnings stop. So Meta's head pose is not ahead of its stamp, and 3 ms
  showed every turn ~15 ms late. The deformation that led to 3 ms predates the o fix above.
- Monado warped right after the vsync, for a commit latched at the next one: 13.9 ms of extrapolation for
  nothing. Its vsync thread now sleeps until 8 ms before that next vsync (`MDP_TICK_LEAD_DEFAULT_MS`), then picks
  the newest frame, warps and commits it. Measured with a warp every vsync (head still, `yaw=0.3`): late
  commits per 2 s with a 3 ms lead 51-143, 4 ms 60-99, 6 ms 0-9, 7 and 8 ms none; vrcompositor at 70-72 fps in
  every case. The warp's pose is ~6 ms fresher, and a frame done early in the period reaches the panels a vsync
  sooner.

The display time is now 18 ms after the vsync before the commit (the middle of the panel's scan is ~21 ms on
paper), fixed: a SteamVR setting for it existed for one day, the user wants no such knob (2026-11-08). The pose
age the driver's prediction follows uses the same value. `delay=` in `/tmp/quest1-reproj` overrides it for tests,
`lead=` sets the tick lead.
A frame whose render-to-display rotation exceeds 45 degrees is shown unwarped (worn, two such frames, 112 and 142
degrees, while Meta's tracking had lost the position: a render pose from another frame of reference). In lens mode it
is warped by the identity instead (2026-12-18, #117, below).

Left: for ~10 s after each put-on every commit blocks ~10.7 ms in `MSMFB_ATOMIC_COMMIT` (until the next vsync), so
every frame is a vsync late until it stops (seen three times worn, not with the panels forced on).

### 2026-11-08: every frame warped, each row for its own lighting time

User, worn: micro-tremors "at each heartbeat" with the head still, and the dashboard and Aurora stretching while
the head moves. Measured, worn, head still (Meta's poses recorded at ~370 Hz, `headrec`): libossdk's prediction is
good, the angular velocity is in the head frame and extrapolating with it beats holding the last pose at every
horizon (26 ms ahead: 0.039 deg p90 against 0.057 still, 0.6 against 5 deg at 150-200 deg/s). So the prediction
was not the tremor. Two causes:
- **Frames shown unwarped**: a fresh frame within 0.2 deg (`thr`) of its display pose was committed as rendered, to
  save the warp's GPU time: 37 of 40 frames a second with the head still. With the head moving a little, frames
  went back and forth between warped and unwarped, the image jumping by up to 0.2 deg. A/B worn: A (as was) and C
  (10 ms display time) trembled, B (no velocity) less but felt "heavy", D (`thr=0`, always warp) no tremor and not
  heavy. Every fresh frame is now warped (1.1 ms GPU, 3.4 ms CPU a frame; vrcompositor still 71.7 fps).
- **The scan-out**: measured with fb0's `mdp_line` (the line being scanned) against its `vsync_event` timestamp,
  3000 samples: 116 lines a millisecond (8.6 us a line), line 0 ~0.1 ms after the vsync, the 1600 rows in 13.75 ms;
  both panels in step, the buffer's row 0 first. A commit latched at vsync N+1 lights row r at vsync N + 14.0 +
  r * 0.0086 ms. The warp used one display time (18 ms) for the whole image: in a 100 deg/s turn the top and the
  bottom of the image are 1.4 deg apart, the image sheared and stretched. The warp mesh now takes each row's own
  time: the rotations for the first and the last row (Monado's head pose at both lighting times) are interpolated
  down the mesh's rows (`MDP_SCAN_FIRST_MS`, `MDP_SCAN_MS`; `scan=0` in `/tmp/quest1-reproj` turns it off for an
  A/B). The display time the driver's prediction follows is the middle row's, 20.9 ms.

This is what Meta's timewarp does on the same panels: never show a frame unwarped, warp late (ours 8 ms before
the latching vsync, the shortest lead without late commits), use the real time each part of the panel lights up,
and predict from the IMU (libossdk, which we already use).

### 2026-11-13: SteamVR's head-locked overlays drawn apart

The user: SteamVR's HUD (the volume and IPD overlays) jumped whenever the head moved, the dashboard and the
chaperone did not. Measured on the table (tools/headset-dev: `q1marker -0.4 head`, a head-locked overlay, next to the
world-locked one, under a fake head yaw): in vrcompositor's output the head-locked marker never moved (0 px in 50
snapshots while the world moved +-50 px). vrcompositor draws it right; the warp then turns the whole frame by the
frame's prediction error (its render pose against the head pose at the display time), which puts the world where it
is but moves what is fixed to the head by that error, a different one at every frame. With the head pose given to
both vrcompositor and the warp as a function of time (an exact prediction), the marker in Monado's output still
jumped -16 to +14 px between snapshots (render-to-display timing alone); Meta's runtime avoids it with head-locked
layers that are never re-projected.

So the layer draws them apart (`quest1_hud.c`): vrcompositor draws each overlay of an eye as a quad, with a 624-byte
uniform update before it (the overlay's model matrix, the eye's view, the projection). A quad whose transform in the
eye's space (view * model) is the same as one of the previous frame's while its model is not (the head moved, the
overlay followed) is head-locked; with the head still it keeps what it was. Its draw goes into a buffer of its own
(the eye render's size, one set per swapchain image, ~80 MB made at the first one), in a render pass of its own
between the eye's (rpmerge's state is settled first). The detection is hooked on every eye run of the frame, not on
one way of drawing it: in scene mode, on the layer's own frames, and while Steam Link VR streams, when vrcompositor
composes the overlays over the stream's frame in its distortion pass (the eye then goes on being drawn where
vrcompositor draws it; only its head-locked quads go apart). Q1D_FRAME says which halves have some and the part of
the buffer they cover; Monado's warp draws them over the re-projected frame with the lens only (no rotation), clipped
to the mesh cells that cover that part.

The lens correction is per colour channel (each channel of the frame is read at its own place), so the HUD is too:
blended with one alpha (the green channel's) its edges came out red and blue (user, 2026-11-13: "red/blue
edges"). Monado draws each head-locked part with the frame in one pass now (`q1_warp_hudc_*`): per channel, the
HUD read at that channel's place with its own alpha, over the frame read at that channel's place.

Measured with one test for every case (tools/headset-dev: a fake head yaw in Monado's head pose, with its angular
velocity, seen by vrcompositor, the warp, vrlink and the PC; a world-locked and a head-locked `q1marker` and a region
of the stream in the same snapshots of Monado's output): the head-locked marker 0 px in every snapshot, with and
without a stream, while the world moves +-60 px; head still, the same picture as before; the warp's GPU time 2.4 ->
2.7 ms a vsync while a HUD shows, nothing otherwise. The user: the HUD stays put. With 2 or 3 sets, 1 frame in 7
found none free (Monado can still hold three images while a fourth renders). "nohud" in `/tmp/quest1-layer` turns it
off live (A/B).

Then the warp missed its vsync whenever a head-locked overlay showed (found 2026-11-13 evening, from the stream's
trembling): `warp_hud_scissor` read the HUD meshes back from the vertex buffer's mapping, which is write-combined
(CPU reads ~220 MB/s), 5-7 ms of CPU at every vsync. With the stream's GPU load on top, the commit came after the vsync
about once in four (~17 "late commit" a second during the user's test, each a frame shown a period late: a jump
while the head moves, never while it is still). The snapshots never showed it: each frame was right, only shown late.
The meshes are kept in plain memory now (`hud_cpu`): with a stream and a head-locked overlay, 9.7-11 -> 5.3 ms of CPU
a vsync and no late commit (`late commit` and the `warped`/`kept` rates in Monado's log: every vsync covered).

## Plan: Monado presents vrcompositor's frames and re-projects them

Monado already has everything a 72 Hz re-projection needs: the head pose at any time, a
high-priority Vulkan queue (`VK_EXT_global_priority` is exposed by the blob, 3 queues), the vsync
thread and MDP commit code (`src/monado/src/xrt/compositor/main/comp_window_mdp.c`), the panel power
logic, and the Quest 1 lens model in the orientation the user validated
(`src/monado/src/xrt/drivers/quest1/quest1_hmd.c`: `hmd_compute_distortion`, views rotated by 180°,
view 0 = left eye = framebuffer right half). Having a single process commit also removes the
panel-power race for good.

### Data flow

1. driver_quest1, when it publishes the pose of frame N+1 (`PublishFramePose`, answered to the layer
   by `QD_POSED`), adds that pose to the `QD_POSED` message: orientation quaternion (x, y, z, w, in
   Monado's LOCAL space as returned by `xrLocateSpace`) and the predicted time it was located for.
   `struct qd_msg` grows by these fields (both sides are rebuilt together).
2. The layer, in direct mode, connects to a unix socket of Monado (`/run/monado/quest1_direct`,
   SOCK_SEQPACKET; vrcompositor runs as steamos, so the socket must be accessible to it). At
   swapchain creation it sends every half buffer once, with
   `AHardwareBuffer_sendHandleToUnixSocket` (libnativewindow, same hybris route as
   `AHardwareBuffer_allocate`), tagged (image index, half). For each rendered frame it sends
   {image index, frame number, render orientation, render time} instead of committing it.
   If Monado's socket is absent it keeps today's self-commit path (fallback, and for debugging).
3. Monado (`comp_window_mdp.c`): a receiver thread imports the buffers
   (`AHardwareBuffer_recvHandleFromUnixSocket`, then the same Vulkan AHB import it uses for its own
   targets, as sampled images) and queues frame messages. While a client is connected Monado's own
   compositing stays paused (as with `/tmp/quest1-scanout` today) and its vsync thread drives the
   panels:
   - at each vsync, for the next one: if a new frame arrived, commit its two half buffers directly
     (zero copy, today's layer commit code moves here) when its render orientation is within a small
     angle (≈0.2°) of the head orientation predicted for that vsync; otherwise
   - **re-project**: render the latest frame into Monado's own target images with a warp mesh and
     commit those. Per eye a grid (e.g. 48x48) over the output panel: for each vertex, the panel
     point → tangent direction by the lens model (green channel; the source is already
     chroma-corrected), rotated by `q_delta = conj(q_render) * q_display` (head frame, OpenXR axes:
     x right, y up, −z forward; direction = (tx, ty, −1)), → back to a panel point of the source
     frame by inverting the lens model (Newton on `hmd_compute_distortion`'s radial function,
     a few iterations), which is the texture coordinate in that eye's half buffer. One bilinear
     sample per pixel, high-priority queue; expected ≈1 ms per eye.
   - the frame's release goes back to the layer (message: image index free) once no commit shows it
     and it is no longer the newest frame (it stays the re-projection source until replaced).
   - "displayed" goes back to the layer (frame number, vsync time) for `vkWaitForPresentKHR`.
   - panel power: unchanged (prox); nothing is committed while the panels are off.
4. vrcompositor then simply renders as fast as it can (≈40 fps) and the user sees 72 Hz motion.

### Testing aids

- Snapshot of what is committed: Monado should keep an equivalent of the layer's
  `/tmp/quest1-snap` (PPM of the two halves) for its warped output.
- A test knob that adds a fixed yaw (e.g. 5°) to `q_delta` makes the warp direction obvious in a
  snapshot (the image must move the right way: content shifts left when the head turns right).
- `/tmp/quest1-gputime`-style timing of the warp pass.

## Panel calibration data and the brightness

Read-only, in `/persist/calibration/display/{left,right}/` (file names carry the panel serials: never
copy them into the repo):
- `<serial>.uniformity` (96 bytes, magic "UNIF", then 23 little-endian floats): factory colorimetry of the
  panel at full drive. [0..8] its RGB -> XYZ matrix (rows X, Y, Z, linear light; the white it gives matches the
  chromaticity stored further on), [9..11] its white luminance (~98.4 cd/m2 for both panels), then CIE xy
  chromaticities. The two whites differ slightly (xy 0.2931/0.3138 against 0.2949/0.3199).
- `<serial>.mura` (21-byte header "mURA", "gr", a float scale ~0.157, width 1440, height 1600, then
  1440x1600x3 bytes centred on 127) and `.mura.astc` (the same as an ASTC texture): a per-pixel correction
  map. Meta's boot animation shader (`/system/bin/vr_bootanimation`, GLSL in the binary) applies it in
  gamma-encoded space: `out += (mura - 0.5) * clamp(out * MURA_CLAMP_SCALE, MURA_CLAMP_MIN, MURA_CLAMP_MAX) *
  MuraScale` (sRGB output converted with pow(1/2.2) around it). Not applied: it needs a GPU pass over every
  frame, and frames shown without re-projection go to the panels untouched (zero copy).
- `{left,right}_screen_offset.json`: per-panel lens-to-panel alignment (`decenter` in pixels, about
  2.5-3.9 px x and -4.8 px y). Applied as Meta's OS does (docs/quest1-lens.md): truncated to whole pixels, the image
  shifts by it, the right eye's x negated; `roll` is not used by Meta. `quest1_lens_decenter.h` feeds Monado's lens model
  and driver_quest1's `ComputeDistortion`.

Brightness (2026-11-08). The Samsung dual-DSI panel (`Dual Samsung video mode dsi panel`) uses
`bl_ctrl_dcs` with `qcom,cmd-sync-wait-broadcast`: one `lcd-backlight` level drives both panels, but at low
levels the two OLEDs answer it differently (user: the right eye dimmer at reduced brightness). So the backlight
now stays at full (`QUEST1_BRIGHTNESS`, default 255) and Monado dims in the display engine instead: each DSI has
its own DSPP, whose PCC (polynomial colour correction) Monado programs per panel with `MSMFB_MDP_PP`
(`MDSS_PP_SPLIT_LEFT_ONLY` / `RIGHT_ONLY`; the fb's left half is the right eye; 1.0 = 0x8000). PCC works on
gamma-encoded values, so a brightness b (linear) is a coefficient b^(1/2.2). The same coefficients carry a
per-channel gain from the uniformity matrices: both panels are driven to the mean of their two whites (gains
left 0.972/0.981/0.957, right 0.984/0.976/1.000), so they match in colour and luminance. Applied by the MDP at
each commit: no GPU cost, also for frames shown without re-projection.

The brightness is SteamVR's own setting, as on the Steam Frame: driver_quest1 sets
`Prop_DisplaySupportsAnalogGain_Bool` (with min 0.03, max 1, UI min 0.2), so the dashboard's Video page shows
"Display Brightness" and Steam's quick menu its slider; both write `/settings/steamvr/analogGain` (the slider's
percent is 100 * gain^(1/2.2)). The driver writes the gain in percent of linear light (clamped to 2-100: SteamVR's
default gain is 1.3) to `/tmp/quest1-brightness`, which Monado polls twice a second. Tested through the
dashboard's slider (CEF remote debugging): 47 % on the slider -> gain 0.196 -> PCC 0.476.


## Notes moved from the to-do list (2026-11-08): Display

History of measurements, fixes and open points as they were written in docs/todo.md (the to-do list until
2026-12-15; the open work is in the GitHub issues since).

- Apply the per-panel calibration from `/persist/calibration/display` (decenter, roll, mura).
- 90 Hz mode, selectable from the headset refresh rate setting (the Frame's quick menu / SteamVR's
  setting) (low priority). Base: github.com/TheCez/quest1-90hz-orangefox.

- Steam's VR UI: the right controller's Oculus button used the menu button's texture (SteamVR's
  Quest render model, user 2026-11-03). Fixed 2026-11-07: src/steamvr-quest1/mkrendermodel.py copies the model
  into driver_quest1's resources with the Quest 2 controller's logo on that button (holo-steamvr.sh runs it).
  Checked through IVRRenderModels; to look at in the headset (user).

## Notes moved from the to-do list (2026-12-05)

The entries of docs/todo.md for this area as they stood on 2026-12-05, kept here for their history; what was
left moved to the GitHub issues on 2026-12-15.

- SteamVR's own trembling or over-prediction (user, 2026-11-17): in the spectator view the black edges tremble a lot,
  which is suspect. Measure the head pose vrcompositor renders with against the pose at display (Monado's), without
  a stream, and whether the re-projection then corrects it on the panels only.
- 90 Hz mode, selectable from the refresh rate setting (low priority). Base: github.com/TheCez/quest1-90hz-orangefox,
  and a Reddit write-up (r/OculusQuest "I got a Quest 1 running at a real 90 Hz", Juspertinry's boot image and module):
  only the device tree changes on Meta's kernel (`qcom,mdss-dsi-panel-framerate`, `max-refresh-rate` and the timing
  bytes scaled ~1.67x); the check that it really runs at 90 is the panel clock against the DSI bit clock
  (`pclk0_clk_src` rate = `dynamic_bitclk` / 6, 133.0056 MHz at 90), after a short blank to resync it. **Not every
  panel takes it**: Samsung's (`qcom,mdss_dsi_sdc_lightman_video` in `mdss_mdp.panel` on the command line, the dev
  headset's) does, AUO's stays at 72. So the setting shows 90 only on a panel known to work, and only once the kernel
  reports the rate, with a fall back to 72 if not.

## 2026-12-15: ComputeInverseDistortion inverts ComputeDistortion (#28)

`ComputeInverseDistortion` returned the identity, while with direct scanout (and Monado's lens off,
`/etc/quest1-warp-lens`) `ComputeDistortion` applies the whole lens model: vrcompositor's `distort_geom_*` shaders and
any app that asks for the inverse got points off by up to the lens's radial scale (2.3 at the edge). There is no
closed-form inverse of the CatmullRom10 model, so the driver now inverts `ComputeDistortion` itself with Newton's
method (finite-difference Jacobian, from the point clamped to the viewport, at most 30 steps, 2e-5 in texture
coordinates): every `QUEST1_DIRECT_FLIP` orientation and the decentring are followed with no second copy of the model.
When vrcompositor does no distortion (Monado's lens, or no direct scanout) both functions stay the identity.

The lens model and its inverse are plain functions in `src/steamvr-quest1/quest1_lens_model.h` (no OpenVR or OpenXR
types), which the driver calls and `src/steamvr-quest1/test_lens_model.cpp` tests with any C++11 compiler, on any OS:
`c++ -std=c++11 -O2 -o test_lens_model test_lens_model.cpp && ./test_lens_model` (MSVC: `cl /EHsc /O2
test_lens_model.cpp`). It checks the CatmullRom10 knots, the flips as mirrors, the channels' order, and the inverse
over a 41x41 viewport grid for flips 0, 3, 8, 16, 19 and 27, both eyes, each channel, with and without a decentring:
every forward image inside the texture comes back within 2e-4 of its viewport point, and every inverse returned maps
back to its texture point. Corners whose image is far outside the texture (1.4 to 1.9) return false, which OpenVR
allows. It checks properties, not counts, so it holds across compilers and architectures (FMA contraction, fast-math). The driver builds (native g++ against the public SDK headers). Not checked on
the headset: the distort_geom placement it changes, with direct scanout and Monado's lens off.

## 2026-12-18: the render's edge stretched on fast head turns, not black (#112)

User, worn, with the room view on during a stream: "a black half circle each time I turn my head fast", at the side of
the view only. The warp turns each frame from the head pose vrcompositor rendered it for to the newest one. In the
minute of quick turns, Monado logged that turn ("delta") at up to 6-13.5 degrees, against under 1.6 in calm use. The
turned mesh then read beyond the render's edge, where the frame's sampler gives its opaque black border. The lens curves
that edge into an arc, and the cells wholly beyond it were not drawn (black too). Shown at every fast turn, whatever
vrcompositor draws; the room view is where it is easiest to see.

The user prefers a slightly stretched fill to black. So in `warp_build_mesh` (lens mode), a vertex whose unturned
direction lies within the render's field has its turned place clamped to the render (`quest1_warp_edge.h`): the
render's edge is stretched over what the turn uncovered. Those cells are no longer beyond the edge, so they are drawn.
Vertices the panel never shows the render at, its corners beyond the eye's field, keep their place, so those corners stay
black as before. The stream picture's mesh is made from the frame's places, so the picture is stretched the same way.
No shader changed. Test: `test_warp_edge.c` (the clamp and the field test). Installed 2026-12-18, Monado restarted. Not
yet checked worn.

Before this, the passthrough's eye pictures were checked as a cause and ruled out. A coverage map made with the real
calibration and uniform camera pictures (no room) shows each eye's picture covering 96 degrees each side and 72 up and
down. It is black only in its corners, beyond ~100 degrees from straight ahead. vrcompositor's room view folds anything
more than 90 degrees from the picture's axis onto the 90-degree ring (its vertex shader clamps z to 0.001 before the
fisheye's atan2), and that ring lies inside the drawn part. Only on the nose side did the provider leave the picture
undrawn past 64 degrees, which vrcompositor stretched as black past the picture's edge. It now draws the whole picture
(`roomview_gpu.h`).

### 2026-12-30: that edge as bright as it is (#226)

The clamp was at the render's very edge, 0 or 1 of its buffer. The frame's sampler has an opaque black border, and a tap there is half the last pixel and half that black. So everything that
a turn uncovered had half the edge's stored value, a dark band that comes and goes with the turn. The pictures under the frame had it too, though their own fill was right (`q1_soa_fill`, a 1024th of the view inside):
the frame lies over them, and half of its black border with it.

The clamp is half a pixel inside now (`q1_warp_edge_fill`, half a pixel of the buffer that Monado reads, `in_w` x `in_h`), for each of the three colours. No shader and no sampler changed, and the same cells are drawn, so it costs the
GPU nothing. The black border stays, for the panel's corners beyond the eye's field.

`test_edge_fill.c` draws flat grays of 150 with the committed shaders on Mesa's software Vulkan: both eyes, the four sides, turns of 0.5, 2 and 5 degrees. `tests/test_warp_mesh.py` builds it with
`warp_build_mesh` itself. With that grid, of the 2.3 million pixels of a panel (the cells that the panel shows whole with the head still):

| | Turn | Too dark, before | Its value | Now |
| --- | ---: | ---: | ---: | ---: |
| vrcompositor's frame, a panel's cells | 2 | up to 724 | from 89 | 0 |
| | 5 | 20,317 to 42,056 | 75, in the corners 61 | 0 |
| a game's picture, a stream's, the home's surroundings, the room view | 2 | up to 720 | from 118 | 0 |
| | 5 | 20,211 to 41,844 | 109, in the corners 99 | 0 |

A small game's picture (480 pixels wide, a part of a larger texture between bright neighbours) takes nothing of them. A picture less than 512 pixels wide has its own clamp nearer than half a pixel: at 480 the
neighbour's share is 3 %. The spectator's picture has no fill, and its sampler no border: black beyond the frame, as before.

**Still black, then:** the lens' edge walked with the turn, and a late game's fill went away at once: the next section. A game that Monado does not composite (its first frames, or "the old way" in the layer's log) is
turned by vrcompositor, which draws black beyond its picture; that has not changed.

Not checked: the headset, worn or in pictures of the panels.

### 2026-12-30: the lens' edge stands still, and a late picture's fill draws back (#226)

**The lens' edge walked.** The panel's corners lie beyond the eye's field and are black. In the warp's cells across that edge only the inner corners were clamped to the render, so on a turn the black began at them, up to a cell (36 x 40
pixels) too soon, and on the opposite side the render went on past the edge. Both followed each vsync's turn: a black edge that trembles, in everything.

Where the edge lies is the lens' alone. Those cells are cut there once now, when the warp is made (`quest1_warp_split.h`): 1258 whole cells and 555 pieces, and nothing else is ever drawn. A piece inside of the edge turns as any cell, clamped to the render. The
three colours end one after the other there (the lens' chromatic aberration), and in that fringe, less than a cell wide, a piece keeps its unturned place along the axis that ends: each colour ends on the pixel it ends on with the head still. What the
fringe shows is a frame's turn behind the rest, which no cut can hide without twice the vertices (tried: 1940 more, for the grid's 1681).

**A late picture's fill** (a game's, a stream's) was all or nothing: one place further from the picture than 0.4 of the view, and all of the uncovered part was black in the next frame. It reaches less far now the further the picture is away, down to nothing when it is
out of view (`q1_warp_picture_reach`), so the black comes in from the side and goes out again. That is a function of the way alone, without a state or a step: around the limit it is a sliver, and cannot blink. A fade
would have needed work in every pixel's shader, and dimmed what is still right.

`test_edge_fill.c`, with `warp_build_mesh` itself (`tests/test_warp_mesh.py`), gray pictures, both eyes, nine kinds of content, 16 turns:

| | Before | Now |
| --- | ---: | ---: |
| pictures that are not, value for value, what they are with the head still | 270 of 270 | 0 |
| vrcompositor's frame, of the panel's 6.9 million values: gone black, black ones lit, at 0.5 degrees | up to 23,900 and 22,800 | 0 |
| ... at 2 degrees | up to 83,900 and 91,200 | 0 |
| ... at 5 degrees | up to 124,200 and 224,000 | 0 |
| a game's picture a quarter of a degree later: the most of the panel that goes black at once | 10 to 17 % | 0.8 to 1.1 % |
| ... black begins at (outer side, inner, down, up) | 13.25, 18.75, 13.5, 17 degrees | the same |

With the head still a frame is the same picture, to a rounding of 1 of 255. A picture under it is a little better: in the cells across the edge it was drawn out towards the corners (206,000 values off from the frame's own, 52,000 now).

**On the headset** (90 Hz, the dashboard with Steam's page, no room view, the picture turned by 0.5 to 5 degrees): the black pixels at a panel's edge that change with the turn went from 6,000 to 42,000, the more the further, to 2,100 to 5,000 at any
angle, a part of them dark things in the picture. But the mesh, which the CPU makes for each vsync, took (turned by 1 degree) 1.07 to 1.11 ms for 0.68 to 0.71 (1.40 for 0.89 at low clocks), and the GPU 3.64 ms for 3.5.

**The mesh's time taken back.** There were 657 more vertices, 330 of the grid's that nothing shows were still turned, and with a count that is not known when it is built, gcc no longer unrolled the loops. Now:
- only the vertices that a cell or a piece has are kept, the grid's in their rows and then the cuts': 2100, of which 1335 are the grid's;
- the turn of the head is made four vertices at a time as the rest is (`q1_soa_turn`). One by one it was half of the mesh's time;
- the places are made as arrays at once and go into the vertex buffer in whole registers (`q1_soa_store`). They were written as vertices, read back into arrays, written as vertices and copied;
- every count is a multiple of four, and each loop says so: no scalar rest. All of them are NEON in gcc 14's code for arm64;
- a panel's texture coordinates are made for the pieces that show some of it, no longer for all of them.

One panel's work, `warp_half` as it stands, on the PC (`test_warp_half.c`, which is a bench too), us:

| | Before the edge was cut | Cut | Now |
| --- | ---: | ---: | ---: |
| the home with Steam's page | 70 | 103 | 51 |
| a game, the menu closed | 48 | 70 | 32 |
| a stream with Steam's page | 73 | 121 | 57 |
| a game and two controllers | 73 | 104 | 60 |

The pieces end where the last colour does, too: what is black beyond it is no longer shaded. The GPU draws 1343 cells' worth of a panel for the 1412 to 1429 before the edge was cut and 1400 at first, in 1258 whole cells and 555 pieces. The shaders are the same.

**On the headset with it** (edaf8ec9, 90 Hz, the dashboard with Steam's page, turned by 1 degree, 16 s of Monado's own lines each):

| | Before the edge was cut | Cut | Now |
| --- | ---: | ---: | ---: |
| `mesh`, ms | 0.67 | 1.07 to 1.11 | 0.80 |
| the warp's whole CPU time, ms | 4.79 | 5.33 | 4.90 |
| GPU, ms | 3.55 | 3.64 | 3.55 |
| late | 0 | 0 | 0 |
| the bench above on the headset's CPU, us: Steam's page / a game / a game and two controllers | 385 / 245 / 386 | 605 / 395 / 594 | 336 / 190 / 388 |

The bench is below the old one where the mesh in Monado is a tenth of a millisecond above it: there the vertices go into memory that is not cached, and there are a quarter more of them. The black pixels that change with the turn: 1,800 to 4,900 at 0.5 to 5 degrees
sideways, for 5,900 to 42,600 (one of the twelve counts 8,600); 1,300 to 13,300 with a turn up or aslant, for 13,300 to 41,600.

Tests: `test_warp_split.c` (the pieces cover what shows once, and each colour ends at the same points), `test_warp_half.c` (every vertex and list that a warp gets), `test_warp_edge.c` and `test_warp_soa.c` (the reach), `test_edge_fill.c`. Not checked: worn.

## 2026-12-18: a jump of the tracking is not turned in lens mode (#117)

The user put the headset on after an hour off the head: for about a second "the SteamVR view was to the left, and in
front it was very stretched", then it came back. Monado's stats for those seconds: frames turned by 66 to 105 degrees on
average (115 at most, almost all yaw), "not warped (over 45 deg) 0", then under 1 degree from 4 s on. Meta's tracking
had given no head sample for 63 minutes (its service restarts at each wake from sleep, and it pauses off the head); put
on, it started again and relocalized in the room map ("relocalizing", then both room anchors found), a yaw jump, while
vrcompositor's first frames still carried poses from before it. At the two other put-ons that day the rotation stayed
under 1 degree (tracking never stopped) or jumped on one frame (94 degrees, after 74 s without samples).

The 45-degree guard above only worked outside lens mode (`!D->lens && angle > WARP_MAX_DEG`): its "show it as is" was a
raw commit, which in lens mode would show an undistorted image, so lens mode had no guard at all. The frame was turned
by the jump, and the edge fill of #112 stretched the render's edge over the rest of the view. Now
`quest1_warp_jump.h` holds the rule: over 45 degrees is a jump, not head motion (fast head turns reach 13.5 degrees),
and in lens mode such a frame is warped by the identity, i.e. shown as rendered, lens distortion included. The stats
line counts these as "shown as rendered (over 45 deg)". `test_warp_jump.c` checks the rule on the turns and jumps seen
worn.

Checked: the test on the headset; Monado rebuilt from the headset's tree, the patch regenerated from it and applied to a
clean `cfa6078` gives the same files; installed (backup `/root/monado-service.pre-jump`), Monado, SteamVR and Steam came
back. Not checked yet: a put-on after a long pause, worn (it needs Meta's tracking to stop first).

## 2026-12-22: what the GPU still uses is not taken away

From the review of the whole repository, found by reading; none was tied to a crash seen on the headset.

- **A warp the GPU does not finish in 50 ms** (`comp_window_mdp_warp_render.c`) was logged, then its fence was reset and its
  command buffer recorded again at the next tick, while the GPU still ran it. `warp_settle()` now knows whether the last one
  is finished: until it is, the panels keep what they show, and a buffer that goes (HUD, stream, the whole warp) waits for
  it, 1 s at most.
- **The spectator's stop** waited 100 ms for the thread that copies the picture out, then freed the mapping it reads. It
  waits until the thread is done.
- **Haptics during a restart of q1trackd**: Monado unmapped the shared memory while another thread could be writing a
  vibration into it. A mutex now holds it. The controllers are disconnected at that moment too: connected, they went on along
  their last velocity until the new q1trackd's first update.
- **The Vulkan layer's idle HUD buffers** (`quest1_hud.c`) could be freed by the completer thread between the check that they
  are there and the draw into them, when a head-locked overlay came back after 10 s without one.
- **A modifier image's note** was dropped after `vkDestroyImage`: another thread's new image could have the same handle by
  then, and lost its own.

Checked: the patch applies to a clean `cfa6078`, the layer and the driver files compile, the unit tests. On the headset
(2026-12-22, the simulated stream): the spectator started and stopped six times, 26.6 pictures a second and none black;
q1trackd restarted twice with two simulated controllers, the head tracked again after 2.0 s each time; Monado the same
process all along, no warp left unfinished. Not checked: a real controller in the hand.

## 2026-12-23: "Reduce black smearing", black shown as the lowest lit level (#61)

An OLED pixel that is fully off takes longer to light than one just above it, so dark areas leave a trail when the head
moves. A toggle on SteamVR's "Oculus Quest" page (`driver_quest1/reduceBlackSmear`, **off by default**) lifts the
picture's blacks to a level at which the pixels stay lit.

**The level is a start value, not a measurement.** `Q1_BLACK_LIFT_CODE` (`quest1_black_lift.h`) is 13 of 255, gamma-encoded,
~0.14 cd/m2 on these panels (98 cd/m2 white, gamma 2.2). No public source found gives the Quest 1's lowest lit level. The
13 is Meta's advice for apps (developers.meta.com/vr/design/display: levels under 13 are not told apart), which that page
gives for its **LCD** headsets; for OLED it is only a safe upper guess. A 2016 comment on the Rift CV1 and the Vive (Hacker
News, not documentation) says their runtimes stop "one notch" above zero, so the right level is probably lower. To
find it, worn: `tools/headset-dev/black-lift-level.patch` sets it live.

**The curve**: `c + lift * max(0, 1 - c / knee)^2`, knee = 4 lifts. Black becomes 13, 26 becomes 29, everything from 52 up is
unchanged to the bit. The slope goes from 0.5 at black to 1 at the knee without a step, and neighbouring 8-bit levels never
end up two apart, so it adds no banding.

**Where**: in the last stage that writes the panels, Monado's warp, so SteamVR, a stream, the dashboard and the passthrough
are all covered by one function. The warp's buffers hold gamma-encoded values (UNORM views, no sRGB conversion), and the
display engine multiplies them by the brightness (`apply_pcc`, `b^(1/2.2)`) afterwards. The lift is divided by that gain,
otherwise 20 % of brightness would bring 13 down to 6: the panels get 13 at any brightness. Not done in the display
engine, which would cost no GPU: its PCC is a polynomial whose constant term lifts the whole range (mid-tones too), and
like its lookup tables it cannot tell the picture from the panel's corners.

- **Off** costs nothing: the lift is a specialization constant (`LIFT`, id 4) of the warp's shaders, false in the pipelines
  used then. With their constants folded (`spirv-opt`), the frame's shader, the head-locked overlays' and all 16 variants of
  the stream's are instruction for instruction those of before.
- **On** uses a second set of pipelines, made when it is first switched on (14 at most; the log says how long it took).
  The picture may hold for that moment.
- **Black stays black** outside the picture (the panel's corners beyond the eye's render: cells that are not drawn, and in
  the cells across its edge a test of the pixel's place), when the panels go dark or off, and in the boot animation: none
  of these come from the warp's shaders. What lies in the render but behind the lens' rim is lifted with the picture: the
  warp does not know where the rim is (SteamVR's hidden area is empty, docs/performance.md).
- A change is shown at once, head still or not (`lift_shown`), and so is the brightness it follows.

Not covered: OpenXR apps shown by Monado's own compositor without SteamVR, the layer's fallback without Monado, and the
warp without its lens mode (`/etc/quest1-warp-lens` 0). The spectator's picture and SteamVR's screenshots are taken
before the lift and do not change.

Checked on the PC: `test_black_lift.c` (the curve at every brightness, the edge), `test_lift_shaders.c` (the committed SPIR-V on
a gray ramp in Mesa's software Vulkan, every variant: off exact, on as the C function, black beyond the render),
`tests/test_black_lift.py` (the setting's way to Monado); the patch applies to a clean `cfa6078` and `comp_window_mdp.c`
compiles for arm64. **Not checked on the headset yet**: the GPU time on and off, how long the pipelines take, the
snapshots, and, worn, whether the smearing goes and what the contrast loses.

## 2026-12-23: 90 Hz on the panels that take it (#57)

**State: runs on the development headset since that evening.** The panels alone: 89.775 Hz, the panel's own signal there, no
underrun, the picture worn the same as at 72 to the user. In SteamVR: "72 and 90 offered", switched both ways several times by the
user, 89.77 and 71.8 Hz measured each time. What is not measured yet is at the end.

### The panels: what is known, what is assumed

Known, from Meta's kernel (device trees and mdss driver) and from the development headset at 72 Hz:

- Two panel makers. Samsung's (`qcom,mdss_dsi_sdc_lightman_video`, "Dual Samsung video mode dsi panel", the development headset:
  "vs1 pvt b (SDC)") has a dynamic refresh rate, 60 to 72 Hz. AUO's three device trees have none. The bootloader picks the
  panel's node (`mdss_mdp.panel=` on the command line); at run time `fb0/msm_fb_panel_info` says `dyn_fps_en` and `max_fps`.
- A line is 910 pixel clocks (480 of DSC-compressed picture, 70 + 110 of sync and back porch, 250 of front porch), a frame 1624
  lines: 910 x 1624 x 72 = 106.4 MHz, 638 Mbit/s a lane. Read: `pclk0_clk_src` 106,403,308. The PLL spreads its clock
  downwards by up to 0.5 %, 0.25 on average: that is why the panels run at 71.82 Hz, and it makes 90 Hz 89.77.
- The kernel changes the rate **live**, with no blank: a write to `fb0/dynamic_fps` is taken after the next commit, in both
  panels at the same vsync, by the front porch ("dfps_immediate_porch_mode_hfp"). Meta declared 60 Hz that way (a porch of 432; offered
  since "60 Hz" below).
  90 Hz is the same arithmetic the other way: 250 -> **68**, a line of 728 pixel clocks. The DSI clock and the D-PHY timings
  do not change.
- The display engine's own clock does have to. It is voted for `panel_max_fps`, set once at 72: 176.8 MHz, and it runs at 200.
  One line is 1440 pixels at one a clock, and 200 MHz x 6.84 us are 1368: an underrun on every line. The vote is worked out
  again only when the layers change, not with the rate. So the patch votes for the highest rate from the start: 275 MHz, at the
  voltage of 200 (`mdp_clk_src`: "LOW" from 171 to 275).

Known from others, on their headsets, not ours: Samsung's panels run at 90 Hz (`Juspertinry/q1-modules`, 89.77 Hz measured on
the vsync; `daniellopezq/Oculus-Quest-1-90Hz`: a minute of a PC stream at 90 of 90 frames, 38 C). They got there by the
other way: the stock porches and the DSI clock at 133 MHz, which needs the panel powered down and up. `TheCez`'s kernel
repository, the source named in the issue, is gone. The first of them found the panel's controller at its limit at ~6 us a line; 90 Hz is 6.84.

**Assumed, and right on this headset's panels**: that the panel's controller also takes the short front porch. For the panel both ways are the same time a line and the same
lines; the picture's part of a line takes as long as at 72 (4.5 us, 3.6 with the faster clock); only the pause between two lines is
shorter than anybody is known to have tried: 2.3 us (4.0 at 72, 3.2 with the faster clock). If it does not, the way left is theirs, at the
panels' power-on. Assumed too: that these panels, like other OLED ones, dim by the share of lines lit, so that a frame at 90 is lit
0.8 of the time, 1.25 times as often, with the same light in all.

What can go wrong for the panels: 90 Hz is outside what Meta declared. A pixel has a fifth less time to take its charge, which may
show as a tint or uneven dark greys (the calibration is Meta's, at 72). Heat and wear: no measurement, here or elsewhere, beyond
the temperature above. Nothing is written to the panel: 72 Hz is one write, or a power-off, away.

### What changed

- `kernel/panel-90hz.patch`: `max-refresh-rate` 90 on Samsung's node, and the vote above.
- **Who decides.** SteamVR's own refresh rate setting (Video settings, Steam's quick menu), which shows with more than one rate in
  `Prop_DisplayAvailableFrameRates_Float_Array`. vrcompositor (2.19.3, read) accepts a change while it runs if
  `Prop_DisplaySupportsRuntimeFramerateChange_Bool` is set and the rate is within 0.1 Hz of one in that list; it makes no new
  swapchain, it names another display mode at each present. The layer gives it two modes, reads the one it names
  (`quest1_rate.h`) and says it to Monado with each frame; Monado writes it to the kernel. 72 stays the default.
- **The way back** (`quest1_refresh.h`). Within 1.5 s the vsyncs must come at the rate asked for; 8 underruns within 10 s, or half a second
  without the left panel's own frame signal, and Monado writes 72 and takes 90 off the offer; the driver puts SteamVR's setting
  back. A panel that shows garbage gives none of these signs: so until the headset has been worn at 90 for 30 s, once, a file
  says that it is on trial, and SteamVR starts at 72 when that is the rate chosen (until 2026-12-24 whatever the rate was: 104 tried for a
  moment put 90 back to 72 at each start). A black headset is a hold of the power button away from 72.
- **No 72 left** where the real rate belongs: Monado's period, its tick, the rows' lighting times (shares of the period), the layer's
  vblanks and tick lead, the driver's vsync-to-photons time and idle loops. The period estimate follows a change within 3 vsyncs.
  Left at 72 on purpose: the 2D stream client's display in name only (`quest1_streamdrm.c`) and the flat apps' upload cap
  (`q1apps`), which is above the 60 fps they make.
- **A stream** runs at the rate chosen in the PC's SteamVR (its settings, General), which offers the headset's own rates: vrlink sends the PC the
  whole list, the PC asks for the one it prefers, 90 if nobody chose, and the panels follow within a few seconds. Seen in a real stream on
  2026-12-24: headset at 104, PC at 90, the stream at 90. A filter that told the PC one rate only (2026-12-23) sat on a getter that vrlink never
  calls; it is gone rather than repaired, as it would have taken that choice off the PC's page. `vrlink.client`'s own setting follows
  SteamVR's when no stream runs, so the headset has its own rate back afterwards.

### What 11.1 ms leave

From the GPU times measured before at 710 MHz, both processes, ms a frame. **Worked out, not measured at 90**:

| scene | vrcompositor + warp | of 13.9 ms | of 11.1 ms |
| --- | --- | --- | --- |
| a streamed game, dashboard closed | 1.2 + 3.0 = 4.2 | 30 % | 38 % |
| the room view alone | 4.7 + 2.6 = 7.3 | 52 % | 65 % |
| the dashboard, nothing moving, no stream | 7.35 + 2.6 = 9.95 | 71 % | 89 % |
| the dashboard over a stream | 7.0 + 4.7 = 11.7 | 84 % | **105 %** |
| the room view under a keyed stream | 8.9 + 4.5 = 13.4 | 96 % | **120 %** |

- A streamed game fits. The dashboard over it does not, whatever the CPU does: vrcompositor will miss frames there, and the warp
  shows its last one again at the head's newest pose.
- With the dashboard alone 1.2 ms a frame are left for Steam's pages instead of 3.9: a second then holds 40 % of the GPU time for them that it holds now.
- The warp has less room too. A commit must be made 3.5 ms before the vsync (2026-11-09). At 72 Hz the tick comes 12.5 ms before it; at 90
  that is before the vsync before, so it comes 9.9 ms ahead, and the warp has 6.4 ms from its start to the commit instead of 9.
  It takes 3 to 4, but waited up to 8.7 behind Steam's batches: late commits are to be expected while Steam repaints.
- venus decodes the stream: 117.8 fps flat out at 1024x4096 in 10 bits (2026-12-02), so 89.8 is 76 % of it, against 61. A picture takes
  13 ms from packet to frame either way. **The size stays 1024.** At the same bitrate a picture has a fifth fewer bits.

### To check on the headset

1. The cameras: SyncBoss times them on the panel's signal. 30 frames a second, and the head's and the controllers' tracking, at 90.
2. A stream at 90 for 30 minutes; vrcompositor's fps and Monado's late commits in the table's scenes.
3. The power 72 Hz costs with the display engine at 275 MHz instead of 200.

## 2026-12-24: 80 Hz too

Asked for by the owner, as experimental, between the 72 Hz the panels were made for and 90. **It takes nothing new of the kernel**: with
`panel-90hz.patch` any rate from 60 to 90 can be written to `fb0/dynamic_fps`, live, and 80 Hz is a whole number of pixel clocks: a line of 910
at 72 becomes 819, all of it from the front porch (250 -> 159). The DSI clock, the D-PHY's timings and the display engine's clock stay
as they are for 90, so 80 lies inside of what those panels already do.

So the rates are 72, 80, 90 and 104 (`quest1_refresh.h`), each with a trial of its own as before: worn for half a minute once, or SteamVR starts at 72
again. From 104 it is reached by 72's power-up, as 90 is. The first start at 80 needs `quest1-frame-settings` to know it: an older one puts it back to 72.

Measured on the development headset, nobody wearing it, SteamVR's home with the dashboard, no stream (the left panel's own signal, TE):

| from | to | TE's period | the panels, by the vsyncs | vrcompositor | underruns |
| --- | --- | ---: | ---: | ---: | ---: |
| 72 | 90 | 11.135 ms | 89.78 Hz | | 0 |
| 90 | 80 | 12.531 ms | 79.83 Hz | 79.7 fps | 0 |
| 80 | 104 | 9.638 ms | 103.72 Hz | 103.3 fps | 0 |
| 104 | 80 (by 72) | | 79.79 Hz | | 0 |
| 80 | 72 | | 71.83 Hz | | 0 |

A frame has 12.5 ms at 80 Hz, against 13.9 at 72 and 11.1 at 90. Left: somebody to wear it.

## 2026-12-24: 60 Hz, on both makers' panels

**State: written and tested on the PC, not yet run on the headset.** Asked for by a user.

### What the sources say

Read in Meta's kernel (its public source) and in the last update's own files (`installer/sources.json`, `meta_ota`: the 14 device trees
of its boot image, the bootloader's display driver, `init.monterey.rc`, the display libraries):

| | Samsung's | AUO's |
| --- | --- | --- |
| Device tree | `qcom,mdss_dsi_sdc_lightman_video` | three: 960x1600, the same with DSC, 1440x1600 with DSC and SPR |
| Rate it starts at | 72 | 72, in the bootloader's tables too |
| Other rates Meta declares | **60 to 72, live, by the horizontal front porch** | **none** |
| A line at 72: picture, sync, back porch, front porch | 480 + 70 + 110 + 250 = 910 clocks | 480 + 8 + 8 + 16 = 512 (DSC and SPR) |
| ... at 60 | 1092 | 614 (whole clocks: 60.04 Hz, 59.89 with the clock's spread) |
| Commands that go with a rate (gamma, light, TE) | none | none |

- **Samsung's: 60 Hz is Meta's own mode**, in the source and in the image it shipped last. It needs nothing of the kernel, and it is not
  experimental: no trial, and no text. Its way back is that of the others.
- **AUO's: no source has them at another rate than 72.** Meta's display library reads `dyn_fps_en` from the same file as Monado, and there it is 0. So
  60 Hz is ours: `kernel/panel-60hz.patch` gives the three device trees the four lines that Samsung's has.
- Known for AUO's from the sources: the change goes through the same code, for the same SoC and both panels at once; the DSI clock, the
  D-PHY's timings, the voltages and the display engine's clock stay those of 72 Hz (fewer pixels a second go through); the panel gives
  a frame signal (TE), so one that stops is seen.
- **Known only once an AUO headset has run it**: that the panel's controller takes a line that is a fifth longer, its colours
  and dark greys there, and whether it flickers. So 60 has there all that 90 has here: the trial, the way back, the word "experimental".
- Why the front porch and not more lines (`..._vfp`): it is what Meta does on Samsung's. The light of such panels is taken to be a share of
  a frame's lines, and the rows' lighting times (`MDP_SCAN_MS`) are shares of the period: longer lines keep both.

### What it does

- Nothing changes the light: lit for the same share of each frame, so 1.2 times as long, 0.83 times as often. A low-persistence picture flickers
  more at 60 than at 72; nothing takes that away.
- The rates are 72, 60, 80, 90 and 104 for Monado and the layer (72 first: what everything starts from), and go to SteamVR in ascending order.
  The period taken for a real one went up to 16 ms: 60 Hz has 16.71, and vrcompositor's vblanks would have left the panels' (`q1d_period_ok`).
- The tick is 12.5 ms before the vsync as at 72, 9.5 with a game's picture alone: there is time to spare. The spectator's picture is made at every
  second vsync, 30 a second.
- The kernel has code that puts the panels back to 72 at an input event, which `panel-90hz.patch` held off for the higher rates. Nothing calls it in
  Meta's tree for panels like these (`mdss_mdp_video_early_wake_up`, which the compiler says is unused), so that change is gone rather than extended to 60.
- **A stream**: the PC's driver takes the rate of the headset's list that is closest to the one its SteamVR asks for (read in `driver_vrlink`,
  "Best client match"), whatever the order. Its default is 90, which is 72 on AUO's panels as before; 60 comes when it is chosen there.
- A rate that was chosen and is not offered (another headset's settings, an older version) is 72, at SteamVR's start and while it runs.
- "60 Hz is experimental" shows only where nothing above 72 is offered: that is how the two pages tell AUO's panels.

### To check on the headset

1. `tools/headset-dev/hzrates.py 5 60`, SteamVR and Monado stopped: 59.85 Hz twice, no underrun, `pclk` 106.4.
2. From SteamVR's Video page: 60 from 72, 90 and 104 and back.
3. The cameras (30 frames a second) and the tracking at 60; a stream at 60.
4. On an AUO headset: 1, then worn.

## 2026-12-23: 104 Hz (#139), and the word "experimental"

**State: written and tested on the PC, not yet run on the headset.**

### What the panels need

- **Not the way of 90 Hz.** At the clock the panels start with, a line at 104 Hz has 106.4 MHz / (1624 x 104) = 630 pixel clocks.
  The picture takes 480 of them, the sync and the back porch 180: 660 without any front porch.
- **So a faster DSI clock**: 133.1 MHz, 798.5 Mbit/s a lane, a line of 788 (a front porch of 128). Each part of it is known to work on Samsung's
  panels, only not yet together: that clock is the one others run them at for 90 Hz; the pause between two lines, 2.32 us, is that
  of our 90 Hz; the picture's part of a line, 3.61 us, is that of theirs. What is new is the whole line: **5.92 us**.
- **The link's timings go with the clock.** By the kernel's own rules (mdss_dsi_phy.c, run on the PC) Meta's are out of the D-PHY's limits
  at 798 Mbit/s: clk_zero 23 where 25 is the least, clk_trail 5 where 6 is. Times 1.25 and rounded up, all are within, and they are the
  values of the public 90 Hz image (`TheCez/quest1-90hz-orangefox`, its device tree read, the image never run): `00 1d 08 07 2a 28 08
  08 05 04 05 00`, pre 48, post 15.
- **The panels have to be powered down and up for it.** This SoC's driver has no live change of the clock (the D-PHY revision is not
  among those it knows for that), and both public projects find the panels torn or in false colours until that is done.
- **No voltage changes.** Pixel clock 133 MHz (the lowest corner goes to 175), byte clock 99.8 (131), display engine 255 of its 275 MHz,
  the same step as 90 Hz.

### Who runs it, and what is not known

- `Michy234/UnLinked` (GPL-3.0; nothing of it is used here) offers 72, 90 and 104 Hz for the Quest 1 in Meta's PC link, on "a 90/104 Hz
  retimed boot image" handed out on a Discord; its headset module speaks of tracking that stays smooth at 104 and of streams locked there. So
  people do play at it. The image itself, its clock and its porches are not public: ours are worked out as above.
- `Juspertinry/q1-modules` (dtpatch.py) measured where the panel's controller gives up: "a floor of about 6us per line", so that fewer lines
  are "the only way past ~104Hz". **104 is that edge, not a rate with room above it.**
- Not known: whether every Samsung panel holds it, cold and warm; what it does to the colours, the dark greys and the panels' life (90 is already
  outside what Meta declared); which rate SyncBoss's camera timing stops at. No source reports a damaged panel. None says it looked for one.

### What changed

- `kernel/panel-104hz.patch`: the second link in Samsung's node, and `fb0/power_on_fps`: 72 or 104, taken at the next power-up. While the
  panels are on the fast link `fb0/dynamic_fps` answers EBUSY: its porches are worked out for the other clock, and "90" would have
  been 112 Hz. A restart of the headset is always at 72.
- Monado changes between the links itself (`panels_repower_locked`): half a second of black. It is the one that commits, and a commit to
  panels being powered down wedges the driver. 90 from 104 goes through 72. Everything of the 90 Hz work that knew one other rate knows a
  list now, each rate with its own trial (`/var/lib/q1-refresh/good-90`, `good-104`) and its own way out.
- **What 9.6 ms leave.** The tick comes 8.4 ms before the vsync, so the warp has 4.9 ms until the commit (9 at 72); it takes 3 to 4. A
  streamed game: 4.2 ms of GPU, 44 %. The room view alone 76 %. The dashboard alone, nothing moving: 9.95 ms, **103 %**: it does not hold,
  with a stream less still. venus: 88 % of what it decodes flat out. Worked out, not measured.
- **Steam's quick menu** writes the rate it shows, rounded: 90. vrcompositor takes a rate within 0.1 Hz of one in the list (89.77), so by its
  code that slider changed nothing, while SteamVR's Video page, which writes the list's own value, did. SteamVR's page, through which both
  go, now takes the rate of the list that rounds to it; the driver does the same to a setting written by anything else.

### "Experimental"

SteamVR 2.19.3 and Steam's client of the same day have no text that goes with a refresh rate: whatever the Frame says of its 144 Hz is not in
them. The two places that offer the rates say it now, for those over 72 Hz only, so with panels that take one rate neither the choice nor
the text is there:

- SteamVR's Video page, under the buttons, as two strings `device/holo-steamvr.sh` adds to SteamVR's language files;
- Steam's quick menu, under its slider, by `src/q1qam/inject.js`.

(60 Hz on AUO's panels has the first sentence too since 2026-12-24.) Both say "90 Hz is experimental. 104 Hz is very experimental: display problems may occur." (the user's words after the panels came up wrong out of
104, below), each sentence for a rate the panels take. The words are `video.refreshRateExperimental` and `video.refreshRateVeryExperimental` of
`src/q1lang/lang`, in the 29 languages, English where one has none.

### The test on the headset, in stages

1. The boot image from RAM (`fastboot boot`). SteamVR and Monado stopped, `tools/headset-dev/hzrates.py 5 104`: 72, 104 and 72 for five seconds
   each, a dim still picture. Go on only if it says ok: 103.74 Hz twice, no underrun.
2. The same worn, `hzrates.py 10 104`, looking for tearing, false colours, flicker and a tint of the grey ramp. Then 60 s.
3. Monado, the layer and the driver of this change; 104 from SteamVR's Video page and back, ten times, also by way of 90 and with the headset
   taken off and put on in between.
4. The tracking at 104: the cameras' frames a second, "stale frame sync" in the tracking service's log, the controllers.
5. The panels warm, after half an hour of play: stage 2 again.

**On the headset, 2026-12-23, 23:28 to 23:49** (Samsung panels):

- Step 1: 72, 104, 72 all right. 103.740 Hz at the display engine and at the panel (99 % of the periods within 0.10 and 0.14 ms), 0 underruns.
- Step 3, worn, the user switching: 72, 90 and 104 by turns ten times, each rate measured after it (103.70 to 103.84, 89.70 to 89.81, 71.83 to
  71.85 Hz). "104 Hz works." Tearing, false colours and tint were asked about and nothing was reported.
- **SteamVR does not fill it:** in the one steady 2 s logged at 104, in the menu, Monado showed 103.2 pictures a second and got 87.8 from
  vrcompositor. At 90 it got 89.8 (vrcompositor's own line, for minutes).
- Not done: step 2 (the still picture looked at), long runs at 104, with warm panels, heat, battery, a stream.

**Out of 104, the panels come up wrong now and then** (the same evening, worn). 104 to 72 at 23:50:04: "the right screen completely broken,
coloured lines"; 104 to 90 at 23:55:06 the same. Both times the rate and the left panel's signal were as they should be, and the display engine
starved: 357 and 596 underruns in less than half a second. The next power-ups were right (104, then 72). In between SteamVR lost its 90 Hz button:
the underruns were only looked at above 72, so 90, live on the same power-up, got the blame.

- It is on the SoC's side, underruns, and nothing says that a panel is at fault. **Why it starts like that is not known.** Not reproduced with the
  panels alone (24 round trips 104 to 72, no underrun), nor by the user in SteamVR just after (5 more, none).
- So it is found and undone (`quest1_refresh.h`, `Q1_REFRESH_RESET`): 30 underruns within half a second at 72, or 8 at a rate this headset was
  worn at, and the panels are powered down and up again, three times a minute at most. Only then is a rate given up. In the logs both cases
  would have been found in under a second. `test_refresh.c`, test_came_up_wrong. **Not yet seen to work on the headset**: it takes the fault.
- 104 costs half a second of black each way, on purpose; 72 and 90 change without.

## 2026-12-25: 90 Hz gone from the list

Chosen in SteamVR's settings, 90 Hz was neither there nor in the PC's list after a restart. Monado's log: "90 Hz does not hold (the vsyncs come at 72 Hz, 0 underruns, the panel's own signal 5 ms ago): back to 72".
Nothing was wrong with it. The rate was written to `dynamic_fps` in the same tenth of a second as the panels were lit, when the headset was put on for the first time, and the kernel drops it then without a word
(`dynamic_fps_sysfs_wta_dfps`: "panel is off", and the write counts as done). A rate that fails is not offered again until Monado starts anew.

A rate is now written once the panels have been lit for half a second, and one that they never ran at, with nothing wrong about them, is written again, three times, before it is blamed (`quest1_refresh.h`,
`test_refresh.c`, `test_lost`).

## 2026-12-25: into 104 Hz, and no vsync at all

Rates changed one after the other during a stream, on a headset that had run benches for two hours: five of about nine power-ups to 104 Hz brought no
vsync. The kernel: "timeout (0) enabling timegen on ctl=0", then "vsync poll timed out", about 1000 ms instead of 620; the display engine's
timing generator had no clock. The next power-up was as likely to be right. After four such faults Monado took 104 Hz off SteamVR's list
until it started anew. 72, 80 and 90 were right every time.

- **The cause is not known: the fault did not come back** after a restart of the headset (the kernel differs by cfg80211 only). Right each time, about
  130 power-ups, half of them to 104: 20 with the panels alone, 57 more by way of 80 and 90, with every CPU busy and without the wait before the
  power-down, 11 through SteamVR's setting with nobody streaming, and some 40 during a stream, the last 6 at 66 to 71 degrees. So neither the way
  there, nor the load, nor that heat. #181.
- A power-up without a vsync is now a fault of the power-up, not of the rate (`quest1_refresh.h`, `Q1_REFRESH_MISSES`, `Q1_REFRESH_REST`): tried again, three
  times, then after a rest of 20 seconds, and the rate stays on offer. `test_refresh.c`. **Seen on the headset only with power-ups that went well.**
- During a stream the PC writes its own rate again two seconds after a change made on the headset: the panels go back to the stream's.

## 2026-12-25: one choice, one change

Worn: "far too many fades as the rate changes, sometimes at random with nobody touching the setting", and 72 Hz by itself. In that session's 31 minutes vrcompositor
was asked for 44 changes of rate; 12 of them were our own driver's corrections, which nobody had asked for. What was behind it, each cause apart:

| What was seen | Cause | Now |
| --- | --- | --- |
| A fade at every change, also from 90 to 80, and at a Quest game's start and end | vrcompositor's own: it fades to black over 0.07 s, changes, and comes back, whenever the rate it presents at moves by 0.1 Hz or more, unless the headset's driver says no with `Prop_Hmd_BlankOnFramerateChange_Bool` (2099, not in the public headers; read in 2.19.3 at 0x63ca8) | `driver_quest1` says no |
| One to three more fades in the seconds after each change, "at random" | Ours. The rates told to SteamVR were those measured. The estimate moves by up to half a Hz in the first seconds at a rate (103.28, 103.54, 103.65), and `driver_quest1` wrote each into SteamVR's setting to keep it "exact" | The rates are fixed: 59.849, 71.818, 79.798, 89.773, 103.738 (`q1d_rate_mhz`) |
| A list gone through from 104 to 60 and back to 90: each step a change | Every value was asked of the panels at once | Once it has stood for 0.4 s; 1.5 s if the panels have to be powered down and up for it |
| 104 to 90: two changes of the panels | 72 is on the way, by the power-up; 90 is live, and was written half a second and more later | The same way (the kernel's power-up knows 72 and 104 only), one dark moment, and 90 0.3 s sooner |
| A second dark moment at 104 as a stream started | 53 underruns in a tenth of a second, taken for a power-up gone wrong (8 were enough) | They have to keep coming: in 4 looks of a tenth of a second |
| Dark once more just after the headset was put on | A rate had been chosen, or a stream had ended, while it lay on the table: the panels came up at 104, then changed | They come up on the right link (`power_on_fps` written while they are off) |
| 72 instead of 90 on a headset that nobody wore | Something wrote SteamVR's setting, below | Put back within half a second |

**The rate has one owner.** SteamVR's setting `steamvr/preferredRefreshRate` holds it. `rate_choice.h` says what counts as a choice: what is written there while somebody wears the headset, or
in the three seconds after it was taken off. Anything else is put back, and `vrserver.txt` says so ("which nobody chose"). Nobody loses a way to choose by it: no program of ours changes the rate of
a running SteamVR, and what a PC watching by Remote Play clicks or types does not reach the headset (`src/rpspectator`). Two things have a rate of their own, and give it back at their end:

- a stream (`vrlink.client`), which runs at the rate the PC's SteamVR asks for. A start is one change if that is another one, an end is one more;
- a Quest game, which SteamVR presents at 72, with the panels at the rate chosen (`quest1_rate_lock.h`): nothing of the panels changes.

**Who wrote 72 at 13:13:49 is not known.** The headset had been off the head for two minutes. The file was saved three times within a second, then vrcompositor changed to 71.818 Hz, which is `driver_quest1`'s
own correction of a 72 written by something else. It was not Steam's performance manager, as first thought: its log (`systemperfmanager.txt`) ends at Steam's start, 5 minutes before. Steam's client and its pages have the
setting's name nowhere; they reach it only through SteamVR's dashboard page, by the quick menu's slider and its "reset" (which gives SteamVR's default, 90). None of our programs writes it. So an
input to that slider is the likeliest, and is not shown.

**On the headset, 2026-12-25, 19:12 to 19:17** (main 3e80a2b, unworn, panels lit, the dashboard; `SteamVR` is what vrcompositor was asked for):

- The 20 changes from each of 60, 72, 80, 90 and 104 to each other: each at the right rate by its vsyncs (59.85, 71.82, 79.80, 89.77, 103.74 Hz), one request each. Between the four live
  rates nothing dark in five or more pictures taken while it changed; to and from 104 one dark moment of 607 to 651 ms.
- 72, 60 and 104 written into SteamVR's setting with nobody wearing it: 90 again each time, also after SteamVR's restart.
- A Quest game at 90: SteamVR went to 72 and 12 s after its end back to 90, the panels were not touched.
- Streams begun at 80 and at 104: the PC asked for 104 both times. After the first the panels went back to 80 (by 72: one dark moment of 611 ms).
- Not measured: a sleep, a stream at a rate below 104, the look of a change to somebody who wears it.

**Seven power-ups to 104 as streams started, the same evening** (a Monado that also recorded each vsync): five right, two followed by a second one. One was the fault of
"into 104 Hz, and no vsync at all" above (the kernel's "timeout (0) enabling timegen", 1001 ms; 2.4 s without a picture in all; #181). The other was Monado's mistake: the panels
showed 10 to 11 new pictures in each 0.1 s, but 104 was never measured, so after 1.5 s they were powered down and up again. **Still so**: a change that also takes
the rate from nine vsyncs on its grid, however unevenly they are seen (`q1_vsync_fits`), passes its unit test and waits, out of main, for good power-ups to 104 on the headset.

**The clocks at the fault of #181** (the same evening, `powerups.py`, one fault, on a change from 72 to 104). Read just after the kernel's timeout, the display's clocks all ran and at the right
rate: both pixel clocks 132.756 MHz, both byte clocks 99.57 MHz, the PLL enabled, no underrun. So a clock that is missing or wrong was not seen; one that starts too late is not
excluded, as the reading comes after the 1 s wait. The bench was cut short there: no reading after a good power-up to compare with, and nothing on `q1_vsync_fits` on the headset.
