# Hand tracking (Meta's, in SteamVR)

Status 2026-12-05: worn, the hands work in SteamVR (its dashboard, home and apps that use controllers' poses): Meta's
hand mesh, the pinch, the laser from the hand, and the quick menu's switch (it took two presses until d44d210). Steam
Link VR passes the hands to the PC since 2026-12-09 (sections 21-22). Open items: the GitHub issues (area Hand
tracking). The sections below are the dated log from the first design (2026-11-17, nothing worn yet)
on. **[V]** = verified on the headset or in the binaries, **[I]** = inferred.

## 1. How Meta's OS v50 does hands

* Hand tracking runs inside `trackingservice` (`HandTrackingGlue`, models in `libtrackingengines.so`, Hexagon DSP).
  It publishes through `TrackingServiceHost::updateHandTrackingPose` into the Hand shared-memory region. Clients read
  it with libossdk `createHands(6)`: vtable[0] `getState(ts*)` (0xCE0 bytes, two 0x248 records, layout in
  `docs/tracking-ipc.md` 3.5), vtable[2] `getHandScale`, vtable[3] `getHandTrackingEnabled`. **[V]**
* Switch: the preference `hand_tracking_enabled` (`oculuspreferences --setc ...`, store in settingsserver).
  `TrackingFidelityService::setCameraMuxMode()` reacts at once: `cameramuxmodeservice` goes from mode `default` to
  `HandTracking` (verified with `dumpsys cameramuxmodeservice`; reverts when the preference is false). **[V]**
* Gatekeepers: trackingservice reads GKs (`oculus_mobile_hand_autotransition_v2`, killswitch strings in the runtime) but
  `hand_tracking_enabled` alone is enough here, no GK blocked it. **[V]**
* The UX layer (auto transition hands/controllers, double tap, "controller in hand" logic, the system gesture, toasts)
  is in `VrDriver.apk` (`libvrruntimeservice.so`: "HANDTRACKING going to hand mode since no controller detected in
  hand", "should fire system button for hand"), not in trackingservice. We do not run it, q1handsd replaces it. **[V]**

## 2. Multimodal (hands and controllers at once): no

`/system/etc/cameramuxmode/config.json` has three modes only. `default`: HEADSET + CONTROLLER frames (constellation
tracking for the controllers). `HandTracking` and `HandTrackingUseIOT`: HEADSET + HAND frames, no CONTROLLER frames.
The camera frames alternate by type, so the cameras serve one or the other. The strings `multimodal_hands_and_controllers_enabled`
and "Attempt made to enable multimodal hands+controllers when not supported by app" exist, but setting that
preference changes nothing (mode stays `HandTracking`, checked) **[V]**; the controllers are then only on their IMU
(3DoF-ish) and trackingservice puts them to sleep ("Controller sent to sleep as hand tracking is enabled and
controllers are not in use"). So like Meta's OS on Quest 1: **switch**. q1handsd does it (section 4).

(2026-12-24: what decides it was read in the binaries; it looks possible by the configuration alone: last section.)

## 3. Data path

```
trackingservice --libossdk--> q1handsd (bionic) --/run/q1track/hands--> driver_quest1 (hands.cpp, controllers.cpp)
                                                                          |--> SteamVR skeleton + pose of the two Touch devices
```

* `src/q1track/q1handsd.c`, `q1hands_shm.h`: seqlock shared memory (same scheme as q1trackd): the 2 hands (root pose,
  19 bone rotations, confidences), the head pose of the same instant, controller in-hand/connected flags, hand scale,
  Meta's bind skeleton. State is read only while `getHandTrackingEnabled` is 1: the state buffer is stack garbage
  otherwise and libossdk's Optional flag is unreliable. **[V]**
* The bind skeleton (24 bones: 19 + 5 tips, parents, local pose) is Meta's static data: `vrapi_GetHandSkeleton` in
  `libvrapiimpl.so` of the system's `VrDriver.apk`. `device/q1-vrapi-extract.sh` unpacks the libraries to a tmpfs
  (nothing stored or committed), `q1handsd skeleton` calls the function once (it ignores its session argument) and
  writes `/run/q1track/handskel.bin`. Layout: 8-word header, 24 x (quat xyzw, pos xyz), 24 int16 parents. **[V]**
  The bone rotations from libossdk are absolute local rotations (an untracked hand is the bind pose). **[I]**
* `q1hands_fk.h`: forward kinematics (joint world poses, palm normal, thumb-index distance).

## 4. Hands vs controllers

`/tmp/quest1-hands` (SteamVR setting) or `/etc/quest1-hands`: `off` (default, preference never touched), `auto`, `hands`. In `auto`
driver_quest1 decides and q1handsd sets `hand_tracking_enabled` as it asks (since 2026-12-02, section 10): hands once
both controllers lie still and untouched for 1.5 s, controllers the moment one is touched or a button pressed (not when it only moves, section "The way back"). Switching the
cameras takes ~1-2 s, as on Meta's OS. In hand mode the Touch devices carry the tracked hands.

### The switch: SteamVR settings, Oculus Quest page

"Hand tracking" (`driver_quest1/handTracking`, on by default since 2026-12-23): the driver writes `auto` or `off` to `/tmp/quest1-hands`
and q1handsd follows it (the file replaces `/etc/quest1-hands` as the normal switch; that one stays as a debug override,
`hands` = hands only). There is **no "Multimodal (hands + controllers)" toggle on purpose**: Quest 1's camera mux has no
mode with hand and controller frames at once (section 2), and the multimodal preference changes nothing. The
setting that does exist already gives the nearest thing, hands when the controllers are down and controllers when touched.

## 5. SteamVR side (driver_quest1)

* Each Touch device gets a skeleton component `/input/skeleton/left|right` (`/skeleton/hand/left|right`, base pose
  `/pose/raw`, 31 bones; partial tracking level, and full on the free hand's own device, since 2026-12-30: last section). With controllers: a hand holding the controller, fingers curled from
  trigger, grip and thumb touches. With a tracked hand: Meta's joints retargeted onto Valve's 31-bone skeleton
  (`/opt/steamvr/resources/skeletons/vr_glove_*_skeleton.glb`, read at run time): the frame change is derived from the
  two bind poses (wrist, index/middle/pinky knuckles), so no hard-coded axes. Index/middle/ring metacarpals follow the
  wrist, aux bones sit at the tips. The profile `quest1_touch_profile.json` lists the skeleton sources.
* The tracked hand is the device: pose = wrist, raw frame = a Touch controller held by the hand (its openxr_grip on
  the hand's grip pose, section 13); the laser (`/pose/tip`, `/pose/openxr_aim`, pose components) follows the ray
  from the shoulder through a point between the index and thumb knuckles, filtered (sections 10, 13). No render
  model while the hand is the device: q1handviz draws Meta's hand mesh (section 7).
* Gestures (debounced, section 10): pinch (thumb-index tip < 21 mm, release 34 mm) with the palm facing the head =
  the floating button (system: Oculus/Menu), otherwise trigger, only while the dashboard is open
  (`VREvent_DashboardActivated`).

## 6. Steam Link VR (checked in the binaries, 2026-11-17)

* The arm64 `vrlink` client (`/opt/steamvr/tools/vrlink/bin/linuxarm64/vrlink`) contains **no** string or protobuf
  field name about hands, skeletons, joints, bones, fingers (other than `capsense/*`), pinch or gestures. Its tracking
  upload is `PackControllerInput` plus the head pose; the input paths it knows are the Frame controller's
  (`/user/hand/<side>/input/...`: system, menu, a/b/x/y, trigger, grip, thumbstick, thumbrest, bumper, dpad, view,
  `capsense/{grip,trigger,ring,pinky,bumper}`, `handgrip1/2/touch`). So **no skeleton or joint data goes from this
  client to the PC**. **[V]** (absence of any code path/strings; it reads controllers only when their type is
  `frame_controller`, docs/streaming.md).
* The PC side (`driver_vrlink.dll`) has `SVLHandTrackingDriver`, an `svl_hand_interaction_augmented` device with
  Index-style `index/middle/ring/pinky_pinch` inputs, `enableHandTracking` and `HandAnimEvaluator`
  (`hand_right_closeanim.glb`): it is fed by the hand data of Valve's own Android/Frame clients, over a message our
  client does not have. **[V]** strings; the message format is not known.
* What works today over the stream: the Touch device the PC sees carries our gestures (pinch with the palm toward you
  = system, pinch in the dashboard = trigger) and the hand pose as the controller pose, so the dashboard and
  controller-style games work with hands.
* What would be needed for joints/skeleton on the PC: (a) reverse the hand message that `driver_vrlink.dll` parses
  (SVLHandTrackingDriver) and the client packing in the Android Steam Link APK, then send it from the shim
  (`src/v4l2shim/quest1_vrlink.c`); or (b) cheaper, partial: send finger curls through the Frame controller's
  `capsense/grip|trigger|ring|pinky` paths from Meta's joints, so the PC's controller skeleton curls the fingers
  (the thumb has no capsense path except thumbrest/touch).

## 7. Visualisation

`src/q1handviz` (`/usr/local/bin/q1-handviz`, unit from `device/holo-hands.sh`): Meta's own hand mesh, skinned
with every bone, drawn as Meta's OS draws it (translucent grey, bright rim, faded toward the wrist), with the floating
button while the palm faces the user. Since 2026-12-02 (section 10); before, a 2D skeleton picture. Drawn on the GPU
(section 11; the shaders are in `src/q1handviz/shaders`, compiled into `shaders.h` by `build-shaders.sh`). driver_quest1
publishes the skinning and flags in `/run/q1track/handviz` (made by q1handsd, world-writable tmpfs file). Nothing is
drawn while no hand is tracked.

## 8. Worn test and open items

`tools/headset-dev/hands-worn-test.sh on|log|off` and its header: the steps for the user.
* Check with real hands: the status values of a tracked hand, the root pose space, the retargeting (fingers, wrist twist),
  gesture thresholds, the overlay placement (skeleton picture offset, mark position).
* Deploy: image build runs `holo-hands.sh install`, the `android-q1handsd` unit comes from `holo-android-tracking.sh`.
  `tools/headset-dev/hands-fake.py` tests the driver without wearing the headset (it rewrites the file, so use
  q1handsd's in-place writes for long runs).

## 9. 2026-12-01: why no hand showed (code review) and the diagnostics

Worn test of 2026-11-17: the controllers went away (hands mode) but no hand appeared. Read end to end
(q1handsd `parse_hand` -> shm -> `hands.cpp` `Read()` -> `controllers.cpp` `UpdateHand` -> `PublishViz`): no bug found
by reading alone, so what is certain and what is not:

* **[V by reading]** The clocks agree: q1handsd stamps `update_ns` and reads libossdk with `CLOCK_MONOTONIC`, as
  q1trackd does for the head (its `(t - sample_ns)` age line is already used); `Read()` compares with the same clock.
  `head_valid` is set with the same test as q1trackd's `get_head` (`b[0xA0]` and `b[0x00]`), so it is set whenever the
  head tracker answers.
* **[I]** Everything that is still a guess is in `parse_hand`: the offsets of `status` (0x00), `sample_ns` (0x08), the
  root pose (0x18/0x28) and the confidences (0x1C0), and the `tracked` verdict (some confidence >= 0 and a unit root
  quaternion). A wrong offset gives `tracked 0` (nothing is shown, no error) or a stale-looking `sample_ns` (dropped by
  the 250 ms test in `Read()`).
* The chain in hands mode, with the log line that names each break: q1handsd `tracked`/`head_valid`/age (new, below);
  driver `quest1: hands: <side> hand not used: <reason>` (e963087); `quest1: <side> hand tracked: the hand is the
  device` once the device takes over; `quest1: hands: <side> retargeting ready`.

q1handsd's log line now carries `head_valid`, and each hand's `tracked`, `status` and sample age in ms (against its own
`CLOCK_MONOTONIC`), every 2 s while the system tracks hands (30 s otherwise), plus one `raw` line per hand (root pose,
confidences, first four words of the record) so the offsets can be checked against what a real hand gives:
`journalctl -u android-q1handsd -f`. The age must be tens of ms; a huge or negative age means `sample_ns` is not at
0x08 or is in another clock.

## 10. 2026-12-02: the switch, Meta's hand mesh, the floating button

User, after the first worn test with hands showing: the switch must make sure the controllers are put down (no
motion, nothing pressed, pushed or touched) and the hands are in front of the user and not where the controllers lie,
and must come back to the controllers the moment one moves or is touched (it waited for a press); real 3D hands with
each finger instead of the 2D picture; a floating Menu/Oculus button as on Meta's OS, and no easy double click; the
pointer moved with each pinch, so aiming was impossible; the controllers vibrated under the hand's pointer.

**The switch** (controllers.cpp, `State::UpdateMode`). driver_quest1 has everything OpenXR gives about the
controllers: every capacitive sensor (A/B/X/Y, trigger, stick, thumb rest), the buttons, the stick's position, the
angular velocity. To hands when both lie still (under 0.10 rad/s, or asleep) with nothing touched for 1.5 s; each
controller's last tracked position is kept as where it lies. In hands mode a hand becomes its device only when first
seen in front of the user (within 65 degrees of the view, 15 cm out) and 12 cm away from both resting places (a hand
still holding a controller does not take over); until then the controllers stay shown, frozen where they lie (their
pose is only IMU-predicted now). A hand lost for 0.3 s must qualify again; meanwhile its device shows nothing. Back
to controllers as soon as one is touched or turns faster than 0.5 rad/s for two updates. The request goes to q1handsd
through the handviz file (`wantHands`, `wantNs`); q1handsd reads it at 90 Hz and switches within ~10 ms (0.5 s apart
at most); without a fresh request (no SteamVR) it goes back to the controllers. Logs (vrserver.txt): `quest1: hands:
controllers put down`, `... controller <what> touched / picked up: controllers`, every 30 s `controllers in use:` with
each controller's state, and why a seen hand is not taken. Checked on the headset with the controllers on the desk:
asleep and still, the switch to hands came 1.5 s after SteamVR's start.

**Meta's hand mesh.** `vrapi_GetHandMesh` (system `libvrapiimpl.so`) loads it through Java's AssetManager from
`res/raw/hand_left.ovrhandmesh_v0` of `VrDriver.apk` (0x31d20 bytes: version 0xdf000001, 1360 vertices, 6942 indices,
positions at 0x40, int16 indices, normals, UVs, 4 bone indices and weights a vertex) and makes the right hand by
negating positions and normals and swapping each triangle's first and third index (read in its code). q1-vrapi-extract
unpacks that resource with the libraries; `q1handsd skeleton` converts it to `/run/q1track/handmesh.bin`
(`q1hands_mesh_file`); the unpacked files are then removed (~14 MB of RAM in a tmpfs). Nothing goes to storage or the
repository. Checked: the vertices bound to each bone sit along that bone of the bind skeleton (both hands).

**Drawing** (q1handviz). The driver publishes, per bone, the skinning from Meta's bind pose to the skeleton frame
(`skin[24][12]`, scale included) and the skeleton's root in the device's frame. SteamVR's compositor has no skinned
hand, so each hand is a stereo overlay (`SideBySide_Parallel`) attached to the hand's device: a quad through the hand,
turned to the eyes and fitted to both eyes' views of it; each half is the mesh projected from that eye onto the quad,
so the hand has its depth, and SteamVR's predicted device pose carries it between pictures. Drawn on the CPU (depth
test: the nearest surface only, a translucent shell; faces whose normals look away skipped; spans per row), 288 px a
side per eye, uploaded through Vulkan with a fence per picture (handed to SteamVR on a later pass: waiting at once
took ~25 ms behind vrcompositor's GPU work). Measured with synthetic hands (`tools/headset-dev/hands-fake.py`, now
writing in place): 6-7 ms a picture, ~45 % of a core for two hands at 25 pictures a second on the loaded headset
(load average 11): GPU drawing is in docs/todo.md. The pictures were checked as text dumps on the headset (alpha
channel only, no camera image): both hands, the two eyes' views, the wrist fade, the button.

**The floating button**: over the web between the thumb and the index finger, 4 cm out of the palm, 1.9 cm across;
a light disc with Meta's marks (Menu: three bars on the left hand; Oculus: the ring on the right), blue while
pressed. Pressing = a pinch while the palm faces the user. Debounce: the pinch must last 25 ms and its release 60 ms;
the palm must have faced the user for 0.2 s; a new press at least 0.6 s after the last release (the double clicks).

**The pointer**: the ray from the shoulder through 0.6 x the index knuckle + 0.4 x the thumb's base (they stay put
while the fingers pinch; the fingertips' midpoint moved with every pinch). Origin and direction one-euro filtered per
hand sample; from a pinch's first sign to 0.25 s after it changed, nearly frozen, so a click lands where the ray was.

**Haptics**: none while the hands are used (the dashboard's hover pulses went to the controllers on the table).

**The hands file was read stale after q1handsd restarted**: q1handsd makes a new `/run/q1track/hands` at each start
(rename), the driver kept its mapping of the old one and saw a frozen state until SteamVR restarted. It now maps the
file again when its inode changes (checked once a second).

## 11. 2026-12-02 (evening): after the first worn test of section 10

User: the controllers never came back, not even with a button; the hands were laggy ("10 fps?") and must cost next
to nothing; the pointer and the floating button sat too low; the Oculus mark was not Oculus's logo; the little finger
did not bend; a double click on Menu/Oculus was impossible.

**No way back to the controllers.** In hands mode trackingservice puts the controllers to sleep: their pose is
invalid, and q1trackd reports a controller without a pose as disconnected with nothing pressed (`liveness()`, meant
for a controller that is off), so Monado, OpenXR and the driver saw no press and no motion at all. q1handsd's own log
of that test showed "ctl in use 0" throughout. q1handsd now reads each controller from libossdk directly (buttons and
capacitive sensors, trigger, grip, libossdk's "in hand", and the angular speed of a pose when there is one) and
publishes `controller_active` and `controller_angvel` (`q1hands_shm` version 2); in hands mode the driver takes either
as a touch or a pick-up. Not checked yet with a press in hands mode (nobody to press): q1handsd logs `hands mode: left
controller in use` and `... turning N rad/s` when it sees one.

**The drawing went to the GPU.** The CPU drawing took 9-12 ms a picture with real hands and managed 15 pictures a
second for both hands (q1handviz's own log of the test), with ~45 % of a core. q1handviz now skins and shades Meta's
mesh in shaders (`src/q1handviz/shaders`: linear blend skinning with the 24 bone matrices, the fresnel rim, the fade, the
pinch glow; the button as a quad with its disc and mark computed per pixel), 4x MSAA, 384 px a side per eye, three
pictures per hand, command buffers recorded once: per picture the CPU fills ~1.5 KB of uniforms and submits
(0.13-0.25 ms). A picture is made for each new hand sample, unless no joint moved 1.5 mm and no eye 4 mm relative to
the hand since the last one (a still hand costs nothing). Checked with synthetic hands by reading the pictures back on
the headset (alpha and colours as text: both hands, both eyes' parallax, the fade, the two marks).

What remained was SteamVR's side. perf: 70 % of q1handviz's CPU in the kernel, under vrclient's `SetOverlayTexture`:
vrclient copies each picture into an image of its own shared with vrcompositor (`R8G8B8A8_SRGB`, mutable, 9 levels),
and between an UNORM and an sRGB image the Adreno driver records the copy with a 4.5 MB `vk_cmdbuffer` allocation
(seen churning in `/sys/kernel/debug/kgsl/proc/<pid>/mem`), zeroed and cache-cleaned, freed when vrclient resets its
command buffer: ~5 ms a picture, 50 % of a core for two hands moving at 60 samples a second. Neither a linear image
nor one without UBWC changed it; an `R8G8B8A8_SRGB` picture did: a plain copy, 19 %. The shaders write linear
colours, so the bits are the ones the UNORM picture had. With the still-hand test: 15 % of a core with two synthetic
hands moving all the time at 68 pictures a second; real hands give ~30 samples a second each. The rest is per picture
in vrclient (messages to vrcompositor) and the layer's timeline threads.

**The pointer and the button.** The ray went through the thumb's base (near the wrist): now through the middle of the
index knuckle and the thumb's knuckle, and its pivot is 26 cm under the eyes instead of 20 (it pointed down for a
hand at the chest). The button sits where the pinch closes, between the thumb's and the index finger's tips, 2.5 cm
out of the palm (it was over the web near the thumb's base).

**The Oculus mark** is now the logo's shape: a wide rounded ring with a thick stroke (outline 1.20 x 0.74 of the
disc's radius, stroke 0.18); it was a thin stadium a few pixels high, drawn on the CPU at a low resolution.

**Double click.** The 0.6 s pause between two system pinches (against one pinch giving two clicks) made a deliberate
double click impossible. One pinch giving two clicks is what the 25 ms / 60 ms debounce handles; the pause is now 0.12 s.

**The little finger.** Meta's data carries it exactly at rest, in its joint angles (the 22 at 0x34: per finger,
spread and three bends) and in its bone rotations alike, whatever the other fingers do: read on the headset, ring
86/106/80 degrees and pinky 0/1/0, and 0/0/0 in every sample logged (`bends` lines). A tracked finger is never exactly
at rest, so when all three of its joints are within 2 degrees of rest it follows the ring finger's bend (each joint
turned away from its bind pose as the ring finger's matching joint is). Meta's tracking engine has pinky degrees of
freedom (`PINKY_MCP_FE` ... in `libtrackingengines.so`), and the user notes the little finger bends fine on Meta's OS:
so what we read is not what Meta's runtime draws from, and the ring-finger copy is a stopgap (docs/todo.md).

## 12. 2026-12-02 (night): the switch went back and forth

User, worn: switching to hands, the controllers vanished and came back, no hands, and they stayed frozen until a
button press; holding a controller still, they vanished and came back every second. The user asked that after a
failed try nothing be tried again before the controllers move.

vrserver.txt: each "controllers put down: hands" was followed 12 ms later by "left (or right) controller in use:
controllers", once a second. The level q1handsd published as "in use" (section 11) counted every one of libossdk's 18
controller bits, and bits 11-15 are the capacitive sensors' *proximity* (a finger near the trigger, the stick, the
buttons, the thumb rest: the hand holding the controller sets them, Monado does not use them), so a controller held
still read "in use" for good while OpenXR, which the stillness test reads, said untouched. Each short hands mode put
the controllers to sleep, hence frozen controllers until a press woke them.

Now:
* q1handsd counts the *starts* of a use per controller (`controller_events`, `q1hands_shm` version 3): a press or a
  capacitive touch that begins (bits 0-10, 16, 17; no proximity bits), the trigger or the grip pulled past 0.25,
  libossdk's "in hand" turning on, or a sleeping controller woken with a button held. A level never counts (a
  sleeping controller keeps its last bits). In hands mode the driver goes back to the controllers when the count
  changes from its value at the switch, or when a controller turns faster than 0.5 rad/s for two updates.
* Stillness: every update under 0.03 rad/s (was 0.10) for 2 s when awake, 1.5 s when asleep. Logged: a controller on
  the desk turns at 0.00-0.01 rad/s, one held still at ~0.05.
* A try in which no hand became a device is not made again until a controller turns faster than 0.5 rad/s, at least
  1.5 s after the controllers came back (the pick-up that brought them back does not count): `quest1: hands: no hand
  was taken: waiting for a controller to move` and `... moved: the hands mode may be tried again`.
* q1handsd logs each change of a controller's bits in hands mode (proximity included) with whether a use starts.

Checked on the headset, not worn: with the controllers on the desk the switch to hands came after 2 s and stayed
(before, it went back at once and on again every 1.5 s). The way back on a press and the held-still case are for the
worn test.

## 13. 2026-12-04: the little finger, the held controller, the pointer, cost

User (the hands work resumed): much less cost and latency; the invisible controller the hands drive sat in the wrong
place, for both hands; the little finger never bends although Meta's OS shows it bending; the finger data must reach
SteamVR as Skeletal Input; a manual switch in an "Oculus Quest" tab of the quick menu.

**The little finger: libossdk's prediction dropped it** (read in the binaries). `IHands v6::getState(t)` reads the
hand state from trackingservice's shared memory (two buffers of 0xCE0 bytes and a sequence word). When `t > 0` it
then runs each hand through `libposeprediction.so`'s `HandPosePrediction` to the time `t`: its "add sample" copies
only 19 of the 22 joint angles at 0x34 (the last three are zeroed) and its "predict" writes back a hand rebuilt from
those angles (sin/cos/atan2 per joint), with angles 19-21 at zero. q1handsd asked for `t = now`, so it got that rebuilt
hand, and the little finger stayed at rest whatever it did. With `t <= 0` getState copies the raw state. Meta's own
runtime does exactly that: `OVRInput::OSHandDataQuerier::ProcessNewHandTrackingPoseData` (VrDriver.apk,
`libvrruntimeservice.so`) calls getState with 0 and copies all 22 angles and 19 bones (`UpdateInternalDataFromOSSDKData`).
q1handsd now reads the raw state too, the ring-finger stopgap and the `bends` line are gone from the driver, and
q1handsd's 2 s log has a `bends` line per hand (each finger's mean turn from the bind pose) for the worn check.
Not seen with a real hand yet (nobody wore the headset). Other things found on the way: the state also holds, per
hand, six 0x80-byte "future" poses at 0x650 + hand x 0x308 (Meta's `GetFutureHandPoses`), and `libtrackingengines.so`
has two hand tracking versions ("Hand version v{} is not available, fallback to v{}", GK `oculus_nimble_gk_hand_
version2_*`) that a client picks with `IHandTrackingService::setHandTrackingVersion`; we do not call it.

**The held controller.** The device was the pointer itself: its raw pose sat on the ray from the shoulder at the
knuckles, rolled level, and the render model was removed while the hand was the device. Everything a game or
SteamVR derives from a Touch controller's raw pose (its grip, aim, tip, the controller it draws) was then placed
from that ray, not from the hand. Now the raw pose is a Touch controller held by the hand: OpenXR's grip pose of
the hand (origin in the palm, 60 % from the wrist to the index/ring knuckles' middle, 3 cm out of the palm; -Z from
the ring knuckle to the index knuckle; +X into the palm for the right hand, out of it for the left; rigid with the
wrist, so the fingers never move it), with the render model's `openxr_grip` put on it:
`raw = grip * inverse(openxr_grip in raw)`. The dashboard's laser (`/pose/tip`) and OpenXR's aim (`/pose/openxr_aim`)
are now pose components of the driver (`IVRDriverInput_004::CreatePoseComponent`), with `openxr_grip` and `handgrip`:
the render model's values while the controller is used, and the shoulder ray (unchanged, one-euro filtered) while a
hand is the device. The skeleton's root is the wrist in the new raw frame; q1handviz follows the device as before.

**Latency.** With the raw state, the sample's time is the camera frame's; the driver already gave SteamVR the
sample's age and the wrist's velocity, and now its angular velocity too (from successive wrist rotations, filtered
like the velocity, a jump over 15 rad/s ignored), so SteamVR predicts the wrist's turn as well as its motion.

**Cost.** q1handsd: no prediction (two hands rebuilt 90 times a second before); 90 Hz only while the system tracks
hands, 30 Hz while the controllers are tracked and the setting is on (the driver's request is seen within 33 ms; the
cameras take 1-2 s), 2 Hz with the setting off; its log gives each hand's samples a second. The driver: the
skeleton, the hand overlay's data, the pointer and the held controller are computed once per hand sample, not on each
of the 90 updates a second (the skeleton went to SteamVR 360 times a second for two hands and two motion ranges).

**Manual switch** (user): SteamVR setting "Switch between hands and controllers automatically"
(`driver_quest1/handAutoSwitch`, on by default, below "Hand tracking"). Off: the hands come only from the "Hand
tracking" button of the "Oculus Quest" tab in Steam's quick menu (src/q1qam, docs/steam-quick-menu.md 5), which
writes `/tmp/quest1-hands-request` (`hands` or `controllers`, as steamos); the driver follows a new write (its
mtime), goes back to the controllers on the button or on a press or touch of a controller (not on motion), and
writes the mode to `/tmp/quest1-hands-mode` (`off`, `controllers`, `hands`) for the tab.
2026-12-05 (user: "the switch to hand tracking has to be pressed twice"): the driver takes a request file older
than its own start for a stale one, and when there was no file at all at its start (every boot: `/tmp` is empty) it
took the first request, the file it created, for that stale one too and dropped it. No file at the start now counts
as "nothing stale". The button also stays busy until `/tmp/quest1-hands-mode` shows the new mode (up to 4 s): it
looked once, 700 ms after the press, and a slower switch still showed the old label. User, worn: one press now.

**Skeletal Input**, read in the code: `/input/skeleton/left|right` on `/skeleton/hand/left|right`, base pose
`/pose/raw`, 31 bones in OpenVR's order, parent-space transforms, both motion ranges updated, a curled grip-limit
pose at creation; SteamVR computes the curl/splay summary from the bones. An OpenVR client to read them back
(`tools/headset-dev/skelcheck.cpp`: poses of tip/openxr_grip/openxr_aim/handgrip relative to raw, bone names, model-
space wrist and tips in both ranges, the summaries) got no active action at all on the headset while vrlink.client
was the scene application (overlay, background and utility application types; overlay global priority; a dummy
overlay; a binding for the headset too; the dashboard shown): to run again with no scene application.

## 14. 2026-12-04 (afternoon): after the worn test of section 13

User, worn: the hands and their buttons were white, Meta's are dark; the hands showed all the time; a double pinch
on Menu/Oculus was nearly impossible; the manual switch left the controllers frozen until a hand was seen, and
putting them down switched back; the PC got no hand skeleton over Steam Link VR; with the hand still and the head
turning, the drawn hand moved and came back.

**The hand moving with the head** (caused by section 13). libossdk's space and OpenXR's local space are both world
spaces: the driver links them with the two heads at one instant. It took OpenXR's head at the hand sample's time and
libossdk's head from q1handsd's read; with the predicted state both times were q1handsd's read, but the raw sample is
older, so the link turned with the head between the two. Now OpenXR's head is taken at q1handsd's read (`update_ns`,
when it reads libossdk's head), and the link is smoothed (~0.15 s; a jump over 3 cm or 2 degrees, a recentred space,
is taken at once). The driver logs the link's raw spread every 5 s in hands mode (it must stay near 0 with real
hands; with hands-fake.py's fixed fake head and a moving real head it is not meaningful). Not checked worn.

**Dark hands.** Hand: dark grey (0.05) and translucent (0.55), a lighter grey rim; button: a dark translucent disc
(0.45) with a white mark, blue while pressed.

**Shown as SteamVR shows controllers.** q1handviz asks `IVRSystem::IsSteamVRDrawingControllers()` (5 times a second):
when SteamVR draws controllers (its dashboard, its home with no scene application) the hands are drawn; otherwise
only the floating button, while the palm faces the user (the vertex shader puts the hand off the picture; the picture
is fitted to the button only). Logged on each change; seen on the headset: "does not draw" while vrlink.client ran,
"draws" after SteamVR's restart with no scene application.

**Double pinch.** The release needed the tips 34 mm apart for 60 ms (two hand samples): in a quick double pinch the
fingers open less, so the two pinches made one. Now: pinched under 22 mm for 20 ms, released over 28 mm for 30 ms,
50 ms at least between two presses. Each system pinch logs how wide the fingers opened before it and for how long,
the time since the last press, and on release its length and closest distance, for tuning from a worn test.
Worn, later: barely turning the hand sideways already gave the button. "Palm facing the user" was the palm normal
within 53 degrees of the head (69 to stop): now 30 degrees to start, 40 to stop, and the button's pinch still needs
0.2 s of facing. Each system pinch logs the palm's angle and how long it has faced the user.
Worn, later still: the hands showed only with the dashboard up, not in Aurora (SteamVR's home, drawn by
vrcompositor itself with no scene application), where SteamVR draws the controllers: `IsSteamVRDrawingControllers`
is false there with the dashboard closed. The hands now show when it is true or when there is no scene application
(`IVRCompositor::GetCurrentSceneFocusProcess() == 0`); they hide only in an application. Read on the headset with
`skelcheck state`: no scene application, the dashboard up: "draws controllers" true; vrlink.client as the scene
application (earlier log): false. And the button's disc and ring looked drawn behind the hand: blended over the dark
translucent hand, the translucent disc let the fingers show through it. The button now replaces the hand's pixels
(no blending; the world still shows through the disc; a hard edge) and sits 1.5 cm more toward the eyes.
Worn, 15:24 (double click "still capricious"): the logs show every pinch of the pairs seen as a button press, 0.18 to
0.31 s apart, closing to 4-10 mm and opening to 39-112 mm between; some attempts gave a single press, while the palm
drifted to 21-27 degrees from the head. A moment past 40 degrees ended "facing", and the second pinch then needed
0.2 s of facing again: it was nothing. Now the second pinch of a double click (within 0.6 s of the first's release)
needs only the palm within 60 degrees; the button stays pressed through a short loss of the hand (under 0.3 s) instead
of letting go and pressing again; a pinch with the palm under 60 degrees (or within 1 s of a button release) that is
not taken as the button is logged with why.
Worn, 15:32 (double click "often only one click"): every pinch was a press now (the log above), so the driver was not
it. The double click is SteamVR's: our vrcompositor bindings make the system button a `complex_button` (single: the
dashboard, double: the camera view), whose second press must come within `double_press_delay` of the first, 0.25 s by
default (read in the binding UI's defaults). The user's pinched pairs were 0.20-0.27 s press to press, right on it.
The bindings now give 0.4 s.

**Manual switch.** On the quick menu's request the controllers are hidden at once (no frozen controllers while no
hand is seen), and for 3 s nothing on the controllers brings them back (their uses counted by q1handsd are re-based
over that time). Checked with hands-fake.py: mode file `controllers` -> `hands` on the request -> `controllers` on
the second request -> `off` with the setting off.

**Steam Link VR gets no skeleton, by construction** (read on the headset, 2.19.3): the arm64 `vrlink` client uses
legacy input (`legacy_manifest.json`, no actions), reads the Frame controller's paths through IVRPaths and sends
controller slots; it has no string of skeletons, bones, joints or hand tracking (only `capsense/*` for the Frame's
finger sensors). The PC's hands (`SVLHandTrackingDriver` in driver_vrlink.dll, section 6) are fed by a message only
Valve's Android client sends. Making the PC get hands means writing that message from our shim (src/v4l2shim,
quest1_vrlink.c) after reversing its format on the PC side and in the Android Steam Link APK (docs/todo.md).

## 15. 2026-12-05: the v72 engine and models, taken by the installer

The next step for the hands (user, 2026-12-05) is Meta's v72 hand tracking, the Quest 2's: a community port runs it on
the Quest 1 (its own stand-in `libtrackingengines.so` sends the hands to the Quest 2's engine and keeps the head and
the controllers on the Quest 1's, and a `libhexagon.so` stand-in moves the hand thread to the big cores; no source for
either). Its pieces, compared with Meta's Quest 2 OTA of v72 (build 51272100125100150, 72.0.0.957):

- the engine (`libtrackingengines.so`, 39 MB, in that OTA's `system_ext/lib64`): the port runs it **unchanged**
  (same sha256);
- the hand models (`system/etc/handtracking/runtime`, 33 files): the hollywood weights and `emm.ptl` are Meta's as
  they are; `DETV62.bin/.json`, `DPEV23-26MG.ptl` and `MGV23-26MG.ptl` were changed by the porter (converted weights,
  not small edits: a binary delta of `DETV62.bin` is 1.16 MB of its 1.5 MB), and `nimble_release_config_input.json`
  is the porter's own.

None of it can be in this repository (AGENTS.md section 3). The installer now takes Meta's part from Meta's file, as
it does for the Quest 1's system (installer/README.md): the `hands` component (`installer/parts.py`) reads the engine and
`etc/handtracking` out of the Quest 2 OTA's `system_ext` and `system` partitions (pinned in `sources.json` `hands_v72`) with
`installer/payload.py` and `installer/ext4read.py`, into `/usr/lib/quest1/hands-v72` with a manifest of their hashes (until
2026-12-22 the whole 1.07 GB OTA was downloaded for it). Checked on the PC: the 34 files are identical to the same files read
with `debugfs`, the engine to the port's.

2026-12-08: the models converted for the Quest 1 come from the port's own module (`q1_ht72_models` v7, author
q1-hands), hosted by this project's author (`sources.json` `hands_v72.q1_models`, sha256 pinned, two addresses since 2026-12-23): the
`hands` component takes from it only what the port changed or added, over the OTA's files: `detection/DETV62.bin/.json`,
`dpe/DPEV23-26MG.ptl`, `microgesture/MGV23-26MG.ptl` (all different from the OTA's) and
`nimble_release_config_input.json` (new; the engine reads it when `persist.oculus.nrcversion` is `INPUT`). The
zip's hollywood weights and `emm.ptl` are the OTA's, byte for byte. The port also copies the Quest 1's own JLP
networks (`/system/etc/handtracking/runtime/quest/{release/release_jlp,release_candidate/release_candidate_jlp,
stable/fallback_jlp}`) into `runtime/hollywood/` at the same subpaths: they are on the headset already, to be bound
at run time. Checked on the PC: 35 files staged, the 11 from the zip with their own hashes.

Open (docs/todo.md): something that loads the v72 engine for the hands next to the Quest 1's for the rest (our own,
in place of the port's stand-ins).

## 16. 2026-12-08: the engine interface, our own engine library, the PC's hand message

**How trackingservice uses its engine** (read in the binaries; trackingservice's symbol names come from its
`.gnu_debugdata`). `libtrackingengines.so` is a DT_NEEDED of trackingservice, which imports three functions from it:
`capabilityRegistryGetAbiVersion` (36 in both the Quest 1's engine and the v72 one), `capabilityRegistryCreate(36,
host, config)` and `capabilityRegistryDestroy`. `host` is ten words (a thread priority callback, `"/vision/"`, a
telemetry sink, three device strings, a clock, the gatekeeper query, a context); `config` is ignored. The registry is
a C++ object: slot +8 `getCapability(name, version)` returns an interface pointer or NULL, +16 `getNames` the
gatekeeper names trackingservice registers (84 for the Quest 1's), +32 its deleting destructor. trackingservice asks
for `HandTracking` 8, `InsideOutTracking` 6, `ConstellationTracking` 5 and a few others; `HandTracking` 8 goes to its
`HandTrackingGlue`, which feeds the camera frames in and gets the hands back through callbacks.

**The v72 engine does not speak that version.** Its first registry holds almost nothing (`BoltMemoryAllocation` 2,
...); the tracking is in its second one (`capabilityRegistryCreateV2`, same arguments; slot +16 of that object is
its `getCapability`), as Meta's newer split interfaces. Dumped on the headset (`getCapability` asked for every
version 1-12): `HandTrackingState` 4, `HandTrackingApi` 4 and 5, `HandTrackingSensors` 3 (four bases of one
object), and the same split for the head, the controllers and objects. So the v72 hands need an adapter that is the
`HandTracking` 8 interface trackingservice knows, made of calls to those four: what the port's closed
`libtrackingengines.so` stand-in (31 KB) does. Its mapping is being read (next).
The v72 engine also needs one function the Quest 1's bionic (Android 10) lacks, `pthread_cond_clockwait`
(LIBC_R, Android 11); everything else it imports that bionic lacks is a weak reference.

**Our engine library** (`src/q1track/q1engines.c`, built by `build.sh`): exports the three functions and
`pthread_cond_clockwait`, opens Meta's Quest 1 engine and the v72 one (bound into trackingservice's mount namespace
under `/data/quest1/engines`, a path its linker namespace permits; it is itself bound over
`/system/lib64/libtrackingengines.so`), creates both registries, and for now answers every capability from the
Quest 1's. It is linked with `-z global`: an executable's DT_NEEDED libraries are not in bionic's global group, so
without DF_1_GLOBAL the v72 engine, opened RTLD_LOCAL, did not find `pthread_cond_clockwait`. Checked in
trackingservice with the panels on (a volatile drop-in, `QUEST1_IGNORE_PROX`): the head tracked through it (4,155 of
4,997 samples valid in 10 s), "v72 engine: second registry made", trackingservice at 93 MB resident, 41 threads, no
thread of the v72 engine running. Not installed: no `device/` script binds it yet.
After a restart of Meta's stack with the panels off, trackingservice runs no camera at all until the panels show
again (the IMU's time comes from the panels' TE, docs/tracking-6dof.md): engine tests need the panels on.

**The PC's hand message** (read in driver_vrlink.dll of SteamVR 2.19; the arm64 client has none of it):
- `03 17`, headset to PC, 0x133 bytes of data: 31 bones of 8 bytes at +0x08 (OpenVR's hand skeleton order, parent
  space; word 0 three 10-bit position fields, `v * 0.35 / 1023 - 0.175` m; word 1 a smallest-three quaternion, the
  dropped component's index in bits 30-31 in w,x,y,z order, the others 10 bits each, sign bit 9, magnitude
  `(f & 0x1ff) * (sqrt(2)/2) / 511`), then +0x100 bit 0 the hand, bit 1 valid (dropped without it), +0x101 the
  pinches as bits (bit 1 middle, 2 ring, 3 pinky, 4 system, hand 0 only, 5 index point), +0x103/+0x10f the tip pose
  (3 floats m, quaternion w,x,y,z), +0x11f/+0x12b the grip pose. The PC's handler is SVLControllerHand
  (0x180a1d000); the bones go to `UpdateSkeletonComponent` as they are.
- In the tracking message `03 01` (version byte 0x0a), each hand's input entry (+0x30 + 0x1c * i) has a `kind` byte
  at +0x10 of the entry: 0 controller, 1 hand; analog byte 0 is `index_pinch/value`.
- The PC's hand device activates when the client sends its static properties (VTE ids 0x0e/0x0f, 0x489 bytes: the
  0x488 of VTE_StaticProps_t plus 1 for a hand), in the VTE chunks of `03 0d`/`03 19`; `enableHandTracking`
  (default true) is sent back as VTE 0x2e. Not resolved: where the hand device's own pose comes from (likely the
  controller pose record of `03 01`), most of VTE_StaticProps_t, and the acknowledgements the PC will send for
  chunks vrlink did not send itself (the shim must take them out).

## 17. 2026-12-08 (evening): the v72 hands inside trackingservice, as far as the DSP

**The adapter** (`src/q1track/q1engines.c`). Both engines wrap their hand tracker in a class named
`HandTrackingCapabilityTranslation`: the Quest 1's is the v8 `HandTrackingCapability` trackingservice knows plus a v3
`FrameSetConsumer` (at +8, the cameras' frames go in there); the v72 one is a v4 `FrameSetConsumer` plus
`HandTrackingState` 4, `HandTrackingApi` 4 and 5 and `HandTrackingSensors` 3. q1engines answers
`getCapability("HandTracking", 8)` with an object of the first shape over the second's interfaces:
- v8 +0..+48 (getState, setup, start, resume, suspend, stop, tearDown) are State 4 +24..+72, the same states;
- v8 +88 is the frame consumer, +96/+104/+120 the pose/profile/prototype callbacks, given to Api 4 +24/+32/+40 (same
  function types, but the pose's extra data is `HandTrackingExtraPoseDataV8`, 2,488 bytes, where trackingservice
  reads a V6, 2,352: both default constructors set the same fields at the same offsets);
- v8 +112 (`setHandTrackingVersion`) has no v72 counterpart (its version comes from its configuration);
- the configurations (344 bytes) and frames (112 to 136 bytes) are converted field for field as the v72 engine's
  own v4-to-v3 consumer adapter does (`visiontypes::FrameSetConsumerAdapter`).

**"monterey" is unknown to the v72 engine**: it aborts on the cameras' configuration ("Could not find a matching
camera config type", the device name of the first stream looked up in a table of hollywood, seacliff, eureka,
panther, eltanin1, oatmeal, segundo) and again on the host's device strings when the hands are set up ("Invalid
string given"). Both are given the Quest 2's name, hollywood (the same four 640x480 mono cameras); the cameras'
calibration stays the Quest 1's (the JSON blobs of the configuration).

**The test** (panels on at minimum brightness, nobody wearing it; trackingservice on q1engines with the v72
models bound over `/system/etc/handtracking`, the Quest 1's JLP in `runtime/hollywood`,
`persist.oculus.nrcversion=INPUT`, hands mode asked through the quick menu's request file): the v72 hands are set up
(models loaded, state 1). Starting them fails in the v72 engine's DSP layer, boltlib, which opens `libhexagon.so`
(the ARM side of Meta's DSP code) and looks up its functions by name:
1. `dfs_init`, `boltCvp_*`, `boltEva_*` and ~200 more are missing from the Quest 1's library;
2. with those stubbed: "Mismatching ABI version detected: 98 vs hexagon:97": the Quest 2's DSP interface is version
   98, the Quest 1's 97, and the Quest 1's DSP library (`libhexagon_skel.so`, Hexagon v62) cannot be replaced.

The port's models say what it did: the detnet is a "HEXAGON-0.1" hexagon_nn graph and the DPE models are executorch
programs with `delegate_dsp_from_hta` delegates (the Quest 2's HTA accelerator taken to the DSP), so the hand
networks run on the Quest 1's DSP, through a `libhexagon.so` that takes the v72 engine's ABI-98 calls to the Quest
1's ABI-97 library. Ours is `src/q1track/q1hexagon.c`: the Quest 1's functions forwarded by a jump (the Quest 1's
engine, the head, shares the library: it opens it by the same name), the v72-only names as logging stubs; it must
depend on `libadsprpc_system.so` as Meta's does (boltlib looks `remote_register_buf_attr` up through its handle).
The two libraries' FastRPC stubs are being compared function by function (method index, arguments) to translate
the calls that differ.

Found on the way: camtap's `LD_PRELOAD` (holo-passthrough.sh) reached trackingservice's `ExecStartPost`, q1-cpuset,
which then never started (a bionic library in Python); fixed, `0b51968`.

**The DSP, done the same evening.** The two `libhexagon.so` compared stub by stub: the method numbers shift (the
Quest 2's inserted methods), the arguments mostly do not. `q1hexagon.c` is now the v72 engine's alone: boltlib takes
`libhexagon.so` from the directory in `BOLT_HEXAGON_LIBRARY_PATH`, which q1engines answers (its `getenv`, the
process's, since q1engines is in the global group) to calls from the v72 engine only; the Quest 1's engine keeps
Meta's library untouched. q1hexagon depends on Meta's, so every function that is the same is found there. Meta's
`hexagon_init` closes the open session and opens another, which would drop what the head's engine has on the DSP: the
v72 engine uses the open session and never closes it. 98 is reported for 97; model creation is translated; the CVP
and EVA blocks, HTA and the image kernels whose structures changed fail with -1, except what boltlib needs at its
start. Then the hands start and run: ~30 frame sets of 4 cameras a second, trackingservice at the same CPU as with
Meta's engine in hands mode (127 % / 131 %, no hand in view).

**The head pose.** Every frame was still skipped ("NIMBLE:HTEngine: Invalid headset transform received", in
fakelogd's journal): the hand tracker asks its own head tracker's data access object
(`coretech::iot::InternalDataAccessImpl`) where the headset was at the exposure, and that object answers "no pose"
unless the v72 head tracker runs. `q1engines_head.c` gives that object a copy of its vtable with the three methods
the hand tracker calls replaced (the headset at a time, the latest, a fixed transform: identity); nothing is touched
unless the objects' vtables are the ones read. The pose is the Quest 1's head from q1trackd's shared memory, taken
back to the raw tracking space (q1trackd publishes it with its room correction) and carried to the asked time with
its velocities. The frames' times are in the tracking clock (v3 ImageData +40, seconds since the cameras started);
the same exposure's `CLOCK_MONOTONIC` time is at +48, so the offset is read from every frame set. Result (bench,
hands mode, no hand in view): the head pose given for 1,000 of 1,000 frame sets, 994 hand results out (status 4, no
hand, as Meta's engine gives), q1handsd sees fresh hand states every 52 ms, the head tracked, 131 % CPU.

**Installed by** `device/holo-android-tracking.sh` when `/usr/lib/quest1/hands-v72` is there and
`/etc/quest1-hands-engine` is not `meta` (a trackingservice drop-in with the binds of the bench, and the property);
`tools/build-native.sh` builds both libraries. Not yet installed on the development headset.

To check worn: hands seen at all, their place against the real hands (the head pose is libossdk's head, the v72
engine's "headset" frame may differ from it by a fixed offset), the units of the wrist positions (the logged pose
lines: metres expected), the fingers, and the frame rate and CPU with hands in view.

## 18. 2026-12-08 (evening): the first worn test of the v72 hands

User, worn (trackingservice on the v72 hands for the test): "the hands work", but they are too big (as with Meta's
engine), they move when the head moves, and they feel laggy, "10-15 fps".

**Rate and age** (q1handsd's 2 s lines over the test): a hand held in view gives 25-30 new samples a second, the
cameras' rate in hands mode (30 frame sets a second); the samples are 40-80 ms old when q1handsd reads them (some
120-160 ms). Tracking dropped often (status 1 -> 4 and back within seconds, 8-20 samples a second over many 2 s
windows), which shows as a hand that stutters. The v72 engine gave 650-1,000 results per 1,000 frame sets.

**Moving with the head.** The driver's link between libossdk's space and OpenXR's held (raw spread 0.01-0.22 degrees,
0.1-2.9 mm per 5 s over the test), and libossdk's raw state is the engine's output copied (section 13), so the hand's
own world pose moved with the head. The v72 hand tracker builds it from the head pose it is given
(`q1engines_head.c`): libossdk's head, carried back from q1trackd's last update (~10 ms old) to the exposure with its
velocities, and an identity "static transform". If the engine expects the headset in another frame than libossdk's
head (the frame its camera extrinsics are given in), the error turns with the head; a wrong time does too.

The Quest 1's own hand engine (read in its binary): its per-frame worker calls a function (0xa4f334) with its head
tracker's data object (`InsideOutTrackingEngine::InternalDataAccessImpl`, `[IOT+608]`) and the frame's time in
seconds (v3 ImageData +40, the clock the v72 engine asks in); that function takes the headset at that time from the
head tracker's history (or the latest, if not newer than the frame), applies a fixed transform read from the cameras'
calibration (`[IOT+368..424)`), and returns a float quaternion and a position in mm. `q1engines_head.c` now finds that
object (the head tracker, `InsideOutDefaultTracking`, in a capability the Quest 1 engine gave trackingservice; every
vtable and the function's first instructions checked against the system's engine) and answers the v72 engine's
questions with that function (and an identity transform). Bench (panels on, headset still): 1,000 of 1,000 asked
times given, 994 results; the pose equals libossdk's head at the same time to the printed digits, so the frames were
already the same (the fixed transform is the identity here) and what changes is the time: the head tracker's own
history at the exposure instead of a pose carried there from q1trackd's last read. Whether that was the cause is for
the next worn test, with `handlog.py` (q1handsd's shared memory at 100 Hz: a hand held still while the head turns
says whether the drawn hand's error follows the head's angle, a frame, or its speed, a time).

Found on the way: after a restart of the tracking stack with nobody wearing the headset (panels off), the head is
not tracked at all, with Meta's engine as with ours: every camera frame is rejected ("Frame marked invalid by frame
time stamper", "stale frame sync"). With the panels on (the measure drop-in) the head is tracked within seconds: the
cameras' frame sync seems to follow the display.

**No controller: the hands** (user: dead batteries must not leave the headset without a pointer, the automatic switch
off or not). When libossdk lists neither controller for 5 s (counted only while q1handsd sees the head tracked: right
after trackingservice starts the list is empty), the driver asks for the hands mode, once per loss: a controller
listed again re-arms it, so "Controllers" asked from the quick menu with none listed is kept. A press on a controller
brings the controllers back as before. Seen in the driver's log: in hands mode trackingservice puts the controllers to
sleep and after a while they leave the list too; at SteamVR's restart in that state the driver took the hands ("no
controller connected"). With controllers lying unused in controllers mode, not seen yet whether they leave the list.

## 19. 2026-12-08 (night): fluid hands, the fingers, the size

**Drawn between two samples** (3007692): the wrist is drawn between the two samples around now minus the samples'
age (~90-115 ms), not carried forward from the newest. Worn: "much more fluid", but "the fingers are not fluid", "the
hands shake", "a lot when they don't move".

**What shakes** (`handlog2.py`, q1handsd's shared memory with the 19 bones, worn, 50 s, three phases):

| Phase | Wrist step per sample | Wrist turn per sample | Fingers per sample |
| --- | --- | --- | --- |
| hands and head still | 0.5 mm | 0.2 deg | 0.13 deg |
| head turning (55-63 deg/s), hands still | 1-1.5 mm | 0.5-0.6 deg | 0.3-0.4 deg |
| wrists still, fingers opening and closing | 2-3 mm | 1.5-2 deg | 6-7 deg |

The v72 engine gave 20 samples a second this time (25-30 before). The link between libossdk's space and OpenXR's
stayed within 0.03 deg, 0.1 mm per 5 s. So a still hand is still in the samples: its shaking came from the drawing.
q1handviz drew a picture per sample (or every 50 ms), with that sample's fingers and skeleton root; the driver put each
sample's grip offset (the device's raw pose in the wrist's frame, from the palm's normal: it moves with the fingers)
into the device's pose at once, a frame or two before the picture made with it reached the compositor; and the
fingers moved in steps of a sample. Now the driver keeps each sample's bones, joints, mesh skinning and grip offset and
draws all of them between the same two samples as the wrist, at each update (bones and grip rotations nlerped, the
rest lerped; never past the newest sample), for SteamVR's skeleton and for q1handviz, which draws a picture at each
update where the hand or the eyes moved (at most 80 a second; still under 1.5 mm, none). The engine moving the wrist
2-3 mm and 2 deg while the fingers move is left as it is (a filter on it is the next lever if it still shows).

**Size.** The v72 engine's own scale moves between sessions (1.14-1.28 for the same hands), so q1handsd keeps the
Quest 1 engine's settled estimate (`/var/lib/q1track/hand-scale`, written when that engine has held one for 10 s) and
the v72 hands use it x1.07: the kept 0.974 as it is was "too small" with the v72 skeleton, 1.04 right. Without a kept
one, the v72 estimate x0.86.

## 20. 2026-12-09: the shaking, the latency

Worn after section 19: the fingers "fluid", the size right, but "the hands still shake, held still and when I move
the fingers", then "a lot of visible latency". A 32 s worn recording of q1handsd's samples (hands still, fingers
moving, still) and replays of the driver's drawing (scratch scripts, not kept):

- **Still hands.** The samples step 0.4-0.8 mm and 0.2-0.3 deg; drawn between raw samples (~22 a second) that is a
  ~10 Hz shake of a point 12 cm off the wrist of 0.93 mm frame to frame, 30-40 % of it from SteamVR's prediction with
  each segment's velocity. The driver now holds a still wrist (`HandStill`, controllers_xr.cpp; the user's rule: "on
  when the hands don't move, off as soon as they move"): one speed for the hand (position, and rotation 12 cm off the
  wrist), from the raw samples smoothed at 8 Hz or from how far the new sample is from the held pose; under 0.08 m/s
  it follows at 0.5 Hz, above it 100 Hz more per m/s. Replayed: 0.17-0.22 mm still; at the start of a move at most
  2.3 mm (median) behind the raw path. A first one-euro with its speed smoothed at 1 Hz was 20 mm behind at the start
  of moves ("the release is too slow").
- **Fingers moving.** The engine moves the wrist 8-20 deg over the phase, in steps one way (not noise, no correlation
  with the curl): a filter cannot tell it from a move without lag; 3.0 -> 2.4 mm.
- **Latency.** The v72 samples were 60-100 ms old when first seen (the Quest 1 engine's 40-55), so the hand was drawn
  105-117 ms behind. Meta's tracking runs on the little cores (holo-cpuset.sh), which the interactive governor kept at
  0.75-1.25 GHz (it aims at 80 % load on average; the hands are computed in bursts per camera frame). A/B worn, 20 s
  each: 75 ms (median; p90 87) -> 56 ms (p90 75) with the cluster's floor at 1.9 GHz. q1handsd sets that floor while
  the hands mode is on (never above the cluster's current cap) and puts it back after. User: "the hand tracking is
  better, yes". Pushing the drawn hand ahead with its velocity was replayed: no gain on fast moves, more jerk.

## 21. 2026-12-09: Steam Link VR's hands, read in Valve's Android client

The PC's SteamVR ships the Android client (`drivers/vrlink/resources/android-steamlinkvr-release.apk`); its VR part,
`lib/arm64-v8a/libvrlink_scene.so`, has its symbols. Read there (nothing taken into the repository):

- **The message.** `QSVLClientXR::HandleHandTracking` fills an `SVLHandTrackingPacket_t` of two 0x13b-byte messages
  (one per hand) through `QSVLXRInput::GetHandTracking`, and hands each one whose byte +0x100 of its data has bit 1
  (valid) to `SVLDataLink::SubmitMessage(msg, false, false)`. The 8-byte header is `03 17 00 00 33 01 00 00`: type
  03 17, number 0, length 0x133. `SVLDataLinkUDP::XMITData` copies a message as it is into the datagram being filled
  (the number stays 0: hands are not numbered, not acknowledged) and sends the datagram when it is full or when asked.
  So the shim can append this message to one of vrlink's own datagrams and fix the datagram's check
  (src/v4l2shim/quest1_vrlink.c, `dgram_recheck`), without calling into vrlink. The data is section 16's format;
  `SVLCompressSkeleton` packs OpenVR's 31 bones (`ConvertJointsToSkeleton` makes them from OpenXR's 26 joints).
- **The hand devices.** `assets/config/controller_config.json`, `staticProps` of
  `/interaction_profiles/ext/hand_interaction_ext`: `sTrackingSystem` vrlink, `sSerialNumber` VRLINKQ_Hand_Left /
  _Right, `sManufacturerName` VRLink, `sModelNumber` "VRLink Hand Tracker (Left Hand)" / "(Right Hand)",
  `sRenderModelName` shuttlecock, `sResourceRoot` vrlink, `sInputProfilePath`
  `{vrlink}/input/svl_hand_interaction_augmented_input_profile.json`, `flLaserMouseHmdAngleDegrees` 0,
  `sControllerType` svl_hand_interaction_augmented, `sDeviceType` vrlink/VRLINKQ_HandTracker_Left / _Right,
  `ubDriverType` 1 (the byte after VTE_StaticProps_t's 0x488, section 16; 0 for controllers). The client sends the
  props of the active interaction profile (`QSVLXRInput::GetStaticProps`), so the PC's device becomes a hand when the
  hands are in use and a controller again with the controllers.
- **Our vrlink** (2.19.3, stripped) builds the same 0x489-byte block for VTE 0x0d/0x0e/0x0f from the devices'
  OpenVR properties in the same field order (1000, 1002, 1005, 1001, 1003, 1035, 1037, 11001, 7000, 1036; vrlink
  0x59e58), leaves the last byte 0, and sends the three at the session's start and on
  `VREvent_TrackedDeviceRoleChanged` (vrlink 0x29008 and its callers).

**Implemented on branch `vrlink-hands`** (2026-12-08, rebased and completed 2026-12-09; run against a PC in section 22):
driver_quest1 writes per update the hand message's content into the handviz file (`q1handviz_link`: the same 31
interpolated bones as SteamVR's skeleton, the pointer as the tip pose, the OpenXR grip, the middle/ring/little and
system pinches); the shim (`quest1_vrlink.c`) appends 03 17 to vrlink's datagrams (its bone packing checked against
the Android client's `SVLCompressSkeleton`), marks the hand's 03 01 input entry as a hand, and sends its own VTE
0x0e/0x0f values with the last byte 1 and the Android client's hand identity, numbered around vrlink's own. Test:
a Steam Link VR session in hands mode with `tools/headset-dev/vrlink-fakehand.patch` first (a still fake hand on
both sides), then the real hands; on the PC, a hand device per side in SteamVR and the skeleton in a game.

## 22. 2026-12-09: Steam Link VR's hands run against the PC

First run against the PC (user worn, VRChat): nothing at first, then the hands placed wrong, then the fingers wrong.
What was found and fixed, in order (all checked in packet captures on the headset and the PC's vrserver.txt):

- **The PC's acknowledgements are in its video frame headers.** The shim looked for them in 03 0d messages only. The
  PC sends none: its VTE records (its acknowledgements and its own values) go in each frame header, 05 02, in a block
  at +0x110 of the data (driver_vrlink.dll 0x180a05a20): version byte 3 at +0xc, the counts of its 32-byte and 8-byte
  entries at +0xd and +0xe, the records' length at +0xf, the records after the entries. Seen there: `04 0e 08 00`,
  the acknowledgement of chunk 8 of our value numbered 4 for id 0x0e. Without them the shim never learnt that the PC
  held the hand, so it never marked the hand in 03 01 nor sent 03 17. Since then: properties to "the PC took the
  right hand" in 5-95 ms, and vrserver.txt says "Switched active controller driver to: 1".
- **The value went out whole.** The 0x489-byte value is 10 chunks and a datagram has room for about six: from chunk 0
  each time, chunks 6-9 never left. The shim now sends them round robin from where the last datagram stopped.
- **Both links get the same datagram.** vrlink sends each datagram twice, on USB and on Wi-Fi, and the PC keeps the
  first copy to arrive. The shim's additions are made once per datagram and copied onto the second copy.
- **The devices follow the mode, not the samples.** Following each hand sample, the PC went back to the controller 2 s
  after a hand left the cameras' view. The shim now keeps the hands while driver_quest1 asks for the hands mode
  (handviz_shm.h's request), as the Android client keeps its hand interaction profile.
- **The root, as the Android client sends it.** Its `ConvertJointsToSkeleton` starts from a constant root (the
  identity) and a constant wrist, and puts every other bone under the wrist joint. driver_quest1's root held the hand's
  place (turned ~117 degrees, 14 cm out) and its wrist was the identity; the PC drew the hands ~30 cm away, the offset
  turning with the hand (user). The shim sends the root as the identity and folds it into the wrist and the five aux
  bones. Decoded the way the PC decodes them, the sent bones match the driver's to 0.001.
- **The fingers pointed at their joints** (src/steamvr-quest1/hands.cpp). The bones' rotations were Meta's away from
  Meta's bind pose, put on Valve's bind pose; the two bind poses do not bend the fingers alike, so on the PC an open
  hand stayed half closed, the thumb and index tips did not meet and VRChat's gestures failed. The hand seen in the
  headset is Meta's mesh on the joints themselves, which is why it looked right there. Each finger bone now takes first
  the swing from its bind direction (its child's bind translation) to the measured one, and the tip bone takes its
  parent's. User, worn: "the hand tracking works without a problem now".
- **Cost.** Reading every datagram under the lock (with the check's words summed) took vrlink's two receiving threads
  (real time, one per link) to 40-46 % of a core each, and the stream trembled once. Now a datagram is only looked at
  without the lock unless it holds a record for ids 0x0e/0x0f: 35 % each. The user saw no trembling after switching to
  the controllers and back to the hands.

## Notes moved from the to-do list (2026-12-05)

The entries of docs/todo.md for this area as they stood on 2026-12-05, kept here for their history; what was
left moved to the GitHub issues on 2026-12-15.

## Hand tracking (docs/hand-tracking.md)
Resumed on 2026-12-04 (section 13). Open:
- **Worn checks of section 13** (nobody wore it): the little finger bends (q1handsd's `bends` lines in
  `journalctl -u android-q1handsd`: the pinky number must move with the finger); a game's controller or held object
  sits in the hand, for both hands; the laser starts at the hand and points where the hand aims (it was placed
  through the Touch model's tip before: if it now points too high, the shoulder pivot of section 11 goes back up);
  rotation lag of the wrist; the quick menu's "Hand tracking" button with the automatic switch off.
- **Worn checks of section 14**: the hand stays put while the head turns (and the driver's "link ... spread" lines
  stay near 0); dark hands; hands only in SteamVR's dashboard and home, the button alone in apps; a double pinch on
  Menu/Oculus (send the "system pinch" lines of vrserver.txt if it fails); the manual switch.
- **Hands to the PC over Steam Link VR**: the arm64 vrlink client has no hand path (section 14); the PC's
  `SVLHandTrackingDriver` is fed by a message of Valve's Android client: reverse it (driver_vrlink.dll, the Android
  Steam Link APK) and send it from src/v4l2shim/quest1_vrlink.c.
- Skeletal Input read back by an application: `tools/headset-dev/skelcheck.cpp` got no active action while
  vrlink.client was the scene app; run it with no scene app (or find what SteamVR wants from an overlay app).
- **The switch** (section 12, checked only with the controllers on the desk): worn, no back and forth with a
  controller held still; back to the controllers on a press, a touch or a pick-up (q1handsd logs a sleeping
  controller's bits and motion in hands mode: do presses and motion show at all?); the hands taken once both
  controllers are down; no retry after a failed try until a controller moves.
- **To check worn** (section 11, never seen by the user since): the hands' frame rate with the GPU drawing, the
  floating button's height, the Oculus mark's shape, a double pinch on Menu/Oculus, no vibration.
- q1-handviz's remaining cost is per picture, on SteamVR's side (vrclient's copy and messages to vrcompositor, the
  layer's timeline threads): ~2 ms of CPU a picture (2026-12-02). Real hands give ~30 samples a second each; a still
  hand is not redrawn.
- Lower latency still: trackingservice's "future" hand poses (section 13) or a higher hand tracking frequency
  (`com.oculus.handtracking.frequency`, "sethandtrackingfrequency" in Meta's runtime): layout and control unknown.
- Test Controller (SteamVR settings) with hands: opening the controller drop-down crashed vrcompositor (2026-12-01,
  "Fatal: VkResult UNKNOWN_ERROR", vulkanrenderer.cpp:3719, right after CHmdWindowVulkanWSI::CreateHMDWindow with
  eHMDWindow=1: a second HMD window; the failing call builds a pipeline). Reproduce it, then find what the layer does
  with that second window. Worn 2026-12-15 (user): Test Controller with hands opens without a crash (issue #30
  closed). With Touch controllers it shows no controller picture and every button's line goes to the top-left
  corner (issue #87). Cause: our input profile had no `input_bindingui_left/right` and no `binding_image_point`, and
  the Frame's SteamVR has no `drivers/oculus/resources/icons/`: its own Touch profile points at SVGs that are missing.
  Fixed the same day: SteamVR's two Touch SVGs (from the PC's SteamVR) are in `quest1/resources/icons/`, an
  exception approved by the user (AGENTS.md section 3). A first try pointed our profile at them, with no effect: the
  pages take a controller type's pictures from the profile SteamVR registered for that type. For `oculus_touch` that
  is its oculus driver's, which asks for `/oculus/icons/oculus_touch_right.svg` (a 404 in
  `vrwebhelper_controllerbinding.txt`). `device/holo-steamvr.sh` now copies the two SVGs to
  `drivers/oculus/resources/icons/` of SteamVR, at every install. The binding points are already in that profile.
- Worn 2026-12-15 (user): the fingers still follow badly; likely a lack of headroom, to measure (issue #84).
- Optional (user): "multimodal" toggle (Quest 1's cameras cannot track both: docs/hand-tracking.md section 2), the
  Quest 2's hand tracking model; the vrlink hand path (controller inputs only today).

## 2026-12-19 Prepare static hands alongside tracking startup

The pinned Quest 1 VrDriver.apk supplies 15 arm64 libraries. For skeleton
conversion libvrapiimpl needs the keyboard and haptics plugins and the shared
Trex loader. The keyboard plugin also needs libloaderimpl. Extracting only the
direct dependencies failed at dlopen. With all five libraries and the mesh,
both converted files matched the full extraction. The new extractor uses
bsdtar from libarchive, listed in device/packages.txt.

The skeleton command exits before loading libossdk. A separate oneshot now
runs it after android-tracking-setup supplies the Android properties. The
live bridge waits for this job and trackingservice. Extraction failure blocks
the bridge. Conversion remains best effort as before. ExecStopPost removes
the unpacked files, including after failure. The job does not stay active,
so a later hand service start can regenerate the data.

The headset verified the temporary unit with systemd-analyze and ran ten
isolated conversions in RAM with a private Android linker environment
([timings](performance.md)). The live daemon kept its PID and had zero
restarts. Boot ordering, wake and worn hands still need live checks.

## 2026-12-19 Reuse the static skeleton and mesh within a boot

The Android library load dominates conversion ([timings](performance.md)).
The preparation unit now runs one helper and owns the unpack directory
through RuntimeDirectory. Systemd removes that directory when the oneshot
exits. The two converted files and a metadata stamp stay in /run/q1track
until reboot. No vendor content is persisted.

The helper compares device, inode, size and change time for the APK,
extractor, converter, tracking script and both outputs. It stages both files
before replacing existing results and records the stamp only after success.
Extraction errors still fail the unit. A conversion failure preserves the
previous files and leaves the stamp empty so the next start retries.
Reboot always needs one generation. The repeated-start path was tested in
temporary headset jobs with the live tracking directory read-only.

## 2026-12-21 The hands' camera exposure

Worn that day, the hands were lost most of the time, with the fingers barely answering: "the hands work roughly only
in front of my screen; everywhere else, with the sunlight, they don't" (issue #84).

The cause was the cameras' exposure in hands mode. trackingservice takes it from the Quest 1 engine's
`ExposureControl` capability (version 2): one algorithm per camera purpose, whose settings ({duration in seconds, gain}
per camera) it reads at each frame set. Read in trackingservice's memory:

- purpose 0 is the headset's tracking;
- purpose 1 is the hands: the Quest 1 hand tracker's `HandTrackingExposureControlWrapper`, a vector of 4 settings, all
  5 ms at gain 3 for good. The Quest 1 hand tracker that would move them never runs with the v72 hands;
- purpose 6 is the controllers' LEDs (a `FixedExposureControl` at 38 us, gain 3).

The v72 engine's own auto exposure runs but never adjusts: "NIMBLE:ExposureControl: Unable to compute adjustment
without histogram data" (its histograms come from DSP kernels that `q1hexagon.c` cannot translate).

Measured: at 5 ms gain 3 the hands' pictures were saturated in a sunny room (median and 98th percentile both at
255 of 255).

The fix (`src/q1track/q1engines_expo.c`) is an auto exposure of ours. The frame sets that go to the v72 engine are
measured: a histogram of every 8th pixel of each camera, every third frame set. The pixels' address is at +104 in
ImageData v3; +16 and +24 hold the exposure and gain the frame was taken with. The product of duration and gain moves
toward a 98th percentile of 200 (`expo_next` in `q1engines_expo.h`, tested by `test_q1engines_expo.c`):

- the gain moves first, down to 1, then the duration, between 50 us and 4 ms (longer blurs a moving hand);
- the product is halved at once when the pictures clip.

The result is written into the wrapper's settings in place. Two other objects hold the wrapper directly, so replacing
it in the capability's table changed nothing: the first try did that, and on purpose 6, the LEDs, which trackingservice
never read again.

- `/run/q1track/hands-exposure` ("<ms> <gain>") sets the exposure by hand, read once a second.
- The journal of `android-trackingservice` has a line every 10 s with the setting, the pictures' median and 98th
  percentile, and what the cameras had.

Checked on the headset: within a second the setting went from 5 ms gain 3 to 0.05 ms gain 1, and the cameras had it;
the pictures' median went from 255 to 80. Worn, in the same sunny room: "it's fixed".

Left open: with a light source in view, the 98th percentile stays at 255, and the exposure sits at its floor. A darker
room with a lamp in view may then give dark hands. A percentile that ignores the brightest spots, or the median, would
handle that; to be measured worn before changing it. (Done on 2026-12-26, below.)

### 2026-12-26 A light in view no longer darkens the hands

Issue #221: by day the hands are lost more often. Worn, facing a window, both hands moving in front, four durations at gain 1,
9 s each, forwards then backwards (18 s a setting: a short run, one person, one room):

| Duration | Pictures' median, 98th percentile | Left tracked | Right tracked |
| --- | --- | --- | --- |
| 0.45 ms | 57-60, 136-255 | 81.0 % | 85.0 % |
| 0.9 ms | 77-79, 221-255 | 87.5 % | 100 % |
| 1.8 ms | 115, 255 | 96.5 % | 100 % |
| 3.6 ms | 147, 255 | 96.7 % | 100 % |

The automatic setting was at 0.33-0.45 ms there right after, and at its floor (0.05 ms) for a moment, the user reporting that only the
direct sun still lost the hands. A clipped window costs the hands nothing, dark pictures do. So the median now holds the exposure from below: 110,
up to 1.8 ms at gain 1 (`EXPO_MEDIAN`, `EXPO_MEDIAN_S`). Beyond that the 98th percentile alone decides, as before: nothing changes in
a dark room. Not measured: the sun on the hands themselves, which the longer exposure may clip.

## 2026-12-23 The hand simulator, a drawing that runs ahead of the samples

User (issue #71): the hands are too smoothed, they lag. No worn recording was possible, so the drawing was worked on off
the headset. Worn later that day (user): "much more reactive, I confirm".

**The simulator** (`src/steamvr-quest1/hand_sim.h`, run by `test_hand_draw.cpp`). Known hand motions, sampled as the v72
engine does, go through the driver's own code (`hand_draw.h`, taken out of the driver for this) at the driver's rate, then
through SteamVR's prediction (half the velocity, 35 ms) to a 72 Hz display. `test_hand_draw table` prints, per motion: the
lag (the time shift that fits best), the error at the time shown, how far past a stop or a turn-back the hand is drawn (90th
percentile), the shake of a still hand and the change of velocity from frame to frame, both without the hand's own; the
point is 12 cm off the wrist, the fingertip is in the wrist's frame.

How far it can be trusted. It gives back what was measured with real hands:

| | Documented | Simulated |
| --- | --- | --- |
| Drawn behind, samples 75 ms old (p90 87) | 105-117 ms | 109-112 ms |
| Still hand, frame to frame, raw samples | 0.93 mm | 0.92 mm |
| The same with HandStill | 0.17-0.22 mm | 0.16-0.18 mm |
| Fingers moving, wrist still, raw / HandStill | 3.0 / 2.4 mm | 3.0 / 2.1 mm |
| Carried to now with the velocities instead of drawn between samples: error on fast moves | 103 against 106 mm | 108 against 102 (wave), 138 against 151 (swing) |
| The same: change of velocity | 3.9 against 1.0 m/s | 3.0 against 1.3, 3.8 against 1.6 |

For the still hand the noise needed a long tail that nobody measured, chosen to give the 0.93 mm. Also assumed: the noise of
a moving hand (2 mm per axis at 1 m/s), the 35 ms, and the motions. So the comparison of two drawings is worth more than
the figures alone. Not simulated: the link between Meta's space and OpenXR's, any smoothing inside Meta's engine (it would
come on top of every lag here), q1handviz's own picture delay, the pointer, the PC's side of a stream.

**Where the lag comes from.** The newest sample is 58 ms old when the driver sees it, 80 on average until the next one,
and the panel shows a pose ~35 ms after it is read: 115 ms. The drawing had 116: the hand on the panel was, on average,
the newest sample as it was. Drawing between two samples cost nothing over that, and nothing under it is possible without
guessing ahead. Two polls at 90 Hz in series (q1handsd's, the driver's) are ~11 of the 58 ms.

**The new drawing** (`HandDraw`). What is drawn is a weighted sum of the last samples, one set of weights for the wrist and
one for the fingers, given to everything that is drawn (the skeleton, the mesh, the held controller's offset, Steam Link
VR's hand message):

- the time drawn is 17 ms more than the samples' usual age behind now for a slow hand, 18 ms less for a fast one
  (before: the oldest age of the last 8, +15 ms);
- past the newest sample the last segment's motion is carried on, damped (75 ms at most for the wrist, 40 for the fingers,
  which were not carried at all). Slowing down between the last two segments, it brakes as measured, to a stop and never
  back; hardly moving, nothing is carried;
- a new sample's correction is blended in (26 ms) instead of jumping: that is what pays for the prediction, the plain
  velocity of 2026-12-09 had none;
- HandStill is unchanged, before it.

Measured on seeds other than the tuning's, before -> after:

| Motion | Lag (ms) | Error (mm) | Past a stop (mm) | Change of velocity (m/s) |
| --- | --- | --- | --- | --- |
| slow drift | 134 -> 131 | 9.2 -> 9.1 | 0 | 0.095 -> 0.072 |
| reach | 115 -> 99 | 67 -> 58 | 8.3 -> 1.0 | 0.50 -> 0.48 |
| wave | 117 -> 102 | 101 -> 92 | 29 -> 21 | 1.31 -> 0.87 |
| swing, hard stops | 116 -> 99 | 149 -> 131 | 48 -> 24 | 1.53 -> 1.11 |
| wrist turn | 117 -> 99 | 45 -> 39 | 11 -> 4.9 | 0.42 -> 0.36 |
| reach and grab | 116 -> 99 | 55 -> 48 | 13 -> 11 | 0.43 -> 0.40 |
| reach, tracking lost | 130 -> 116 | 84 -> 80 | 16 -> 1.8 | 0.92 -> 0.55 |
| shapeless gestures | 119 -> 107 | 57 -> 55 | 18 -> 21 | 0.78 -> 0.55 |
| fingers, pinch | 138 -> 120 | | 0.2 -> 2.4 | 0.47 -> 0.37 |

Still hand: 0.16 -> 0.10 mm frame to frame (its fingertips 0.063 -> 0.059); fingers moving, wrist still: 2.1 -> 1.8 mm.

The costs: a finger that stops is drawn up to ~2 mm too far (4.6 with 2.5 times the assumed noise), and motions without
any shape go 4 mm further past their turns. With 2.5 times the assumed noise the wave (32 -> 34 mm) and the swings (48 ->
53 mm) also go slightly further; the lag gain stays. With 15 samples a second (tracking half lost) the lag gain is 3-11 ms,
fingers 13-15, except the slow drift, 8 ms later; fingertips then pass a stop by 5-7 mm. With older samples (+19 ms) the
gain is the same. With the pose predicted over 70 ms, as
a PC may, it is 7-13 ms (the slow drift none) and the wrist's overshoot is lower on every motion.

**The limit.** The constants were searched at random (a few thousand sets). Among the last 520, those within today's
overshoot and jerk on every motion gained 9 ms of lag at most, on average over the motions; the set kept gains 14, the
shapeless gestures' overshoot being 1.2 times today's; 17 takes 1.5 times on the worst motion. The rest of the lag is the
samples' age: a millisecond off that is a millisecond off the hand, with no guess.

**Worn check, one minute**, hands mode, dashboard open, two moments to compare with the version before: (1) a hand held
still, then only its fingers moving; (2) reach and stop dead, wave, then close the fist: does the hand or do the fingers go
past the stop and come back? The driver's log says every 10 s "drawn N ms behind, its fingers N (samples N ms old when
first seen)": about 75 with a still hand, less while it moves.

## 2026-12-23 Woken by each sample, fingers that stop where they stop

The new drawing was worn: "much more reactive, I confirm". Next: the age of the samples, then the fingers' overshoot. As
above, worked on in the simulator, then installed on the headset the same night (7d88c8d): q1handsd made 30 updates a
second, 24-30 of them for a result announced, 0-1 "not there yet", so the hand state is there when trackingservice's callback
returns. Worn (user): "it works really well, except when I move my fingers fast, the whole hand trembles very hard": next
section.

**Woken by each sample** (`src/q1track/q1hands_wake.h`). A hand result waited for two loops in series, q1handsd's and
the driver's, each looking 90 times a second: ~11 ms. Now each step wakes the next, through two futex counters in
`/run/q1track/hands-wake`:

- trackingservice -> q1handsd: our engine library already stands in the v72 engine's pose callback (`h_pose`); once
  trackingservice's own callback has returned, it counts the result and wakes q1handsd. If the hand state
  cannot be read yet, q1handsd looks again up to three times, 1 ms apart, and its log says how often ("not there yet").
- q1handsd -> driver: each new sample of a tracked hand, once published. The driver's loop then runs at once
  (`hand_pace.h`).

Cost. A futex was tried for the head's poses on 2026-12-05 and dropped: 500 wakes a second cost more than the polls.
Here there are 20-30. q1handsd makes ~30 updates a second instead of 90 (one per result, one every 40 ms at least, so a
press on a controller or the driver's mode request is seen within 40 ms instead of 11). The driver's loop has its own
rate at 76 a second instead of 90 in the hands mode, plus the samples; one that comes close before an update stands for
it: 88 a second in the simulator, as before. In controllers mode, with nobody wearing the headset (10 a second) and with
hand tracking off, nothing changes.

If something is missing or dies: every wait has an end time, so a dead writer gives back the old loops (q1handsd at 90
Hz when no result was announced for 0.3 s, the driver at 76). Meta's own Quest 1 engine announces nothing: q1handsd
polls, and still wakes the driver. The file is kept over a restart of q1handsd, so the maps stay good.
`test_q1hands_wake.c` kills a writer, breaks the futex and sends signals.

Found on the way: glibc's `errno` is a function bionic does not have, and `build-native.sh` links against stubs of
whatever is asked for, so using it would build, and trackingservice would not start. `tests/test_bionic_symbols.py` now
checks the programs built that way.

**The fingers' stop.** A finger brakes faster than an arm: the measured slowing down counts four times (1.8 for the
wrist), and when a sample is missing between the two last ones their speed is believed less, in proportion to the gap.
The same two rules on the wrist were tried and left out: they took as much lag as they saved overshoot.

Seeds not used for the tuning (5000), the same samples for both, before -> after (the simulator draws its random numbers
in another order since this change, so "before" is not quite the table above's "after"):

| Motion | Lag (ms) | Error (mm) | Past a stop (mm) | Change of velocity (m/s) |
| --- | --- | --- | --- | --- |
| slow drift | 132 -> 122 | 9.1 -> 8.4 | 0 | 0.073 -> 0.070 |
| reach | 98 -> 88 | 58 -> 52 | 0.9 -> 0.8 | 0.47 -> 0.43 |
| wave | 102 -> 91 | 92 -> 84 | 21 -> 22 | 0.87 -> 0.82 |
| swing, hard stops | 97 -> 87 | 129 -> 117 | 21 -> 21 | 1.05 -> 1.05 |
| wrist turn | 99 -> 89 | 39 -> 36 | 5.6 -> 5.7 | 0.38 -> 0.35 |
| reach and grab | 99 -> 89 | 48 -> 43 | 9.8 -> 11 | 0.40 -> 0.39 |
| reach, tracking lost | 122 -> 113 | 85 -> 81 | 2.3 -> 2.1 | 0.59 -> 0.57 |
| shapeless gestures | 106 -> 96 | 55 -> 51 | 21 -> 20 | 0.54 -> 0.52 |
| fingers, pinch | 118 -> 107 | | 1.7 -> 1.0 | 0.37 -> 0.35 |
| fingers, pinch, 15 samples a second | 136 -> 128 | | 5.8 -> 3.0 | 0.44 -> 0.41 |

Still hand: 0.16 mm both. On the seeds the fingers were compared on (3000, 10 runs) the overshoot went from 2.4 to 0.7
mm, and from 6.7 to 2.9 at 15 samples a second, for 0.5 ms less and 1.7 ms more lag. The wrist at 15 samples a second
gains the same 7-10 ms from the wake but its overshoot stays (swing 53 -> 52 mm, wave 40): nothing found takes it down
without lag.

**Where the rest of a sample's age goes.** From the figures above and in section 20, not measured again: the cameras'
frames reach the engine ~37 ms after their exposure when nothing waits before it; the engine took ~30 ms per frame set,
less since the little cores' floor; then the two polls. Out of our hands or already done: the exposure and the cameras'
readout (Meta's HAL), a frame set waiting behind the engine (skipped since 2026-12-08), libossdk's pose prediction (not
used: section 13). Our own exposure measurement and logs run after the engine, not before. To know instead of guessing,
q1engines now logs, every 1,000 frame sets, the age at which results come "out of the engine" and are "given to
trackingservice", next to the age at which frame sets go in.

The one lead left there was the engine's thread (HandCam) on a big core, as the community port does (section 15): measured in
the next section, no gain.

## 2026-12-23 Fast fingers no longer shake the hand

User, worn, with the two sections above installed: "it works really well, except when I move my fingers fast, the whole hand
trembles very hard".

**The cause is in Meta's samples.** A 90 s recording of real hands (kept on the headset, deleted since) shows the wrist
going back and forth at about 5 Hz while the fingers move fast and the arm does not: 12 cm off the wrist, 4-6 mm off its
smooth path (median) with the fingertips over 1 m/s, 8-11 at the 90th percentile, 1-1.4 with the fingers still. Meta's
confidence stays at 0.98-0.99. That is 0.1-0.3 m/s, over HandStill's 0.08: the drawing took it for a move of the arm, let
the hand go and carried the motion on. The fingers do not explain it well enough to subtract it: a linear fit on the
fingertips takes away 40 % of it on the half of the recording it was made on, 2-7 % on the other half.

**The fix** (`HandStill`, `hand_draw.h`). An arm's move goes somewhere, the shake comes back. From the wrist's speed is
taken what the fingers may have put in it (0.6 m/s per m/s of the fingertips, 0.8 at most, fading in 0.25 s), but never
below the speed at which the hand got away from where it was 0.22 s before. Under the limit the hand is held, and it is let
go more gently while the fingers shake it.

**Samples that are not the hand.** The recording also has the hand 0.3-0.6 m away and turned by 77-114 degrees from one
sample to the next, and back: the tracker took something else for it. Over 8 m/s or 40 rad/s a sample now waits for the next
one to agree with it, and two that agree put the hand there at once instead of drawing it across the room.

**The same recording through the drawing of the section above and the new one** (`tools/headset-dev/hand-replay.cpp`;
trembling is what the drawn points 12 cm off the wrist have over ~3 Hz, before -> after):

| | Trembling, median (mm) | 90th percentile (mm) | Change of velocity, 90th pct. (m/s) | Lag (ms) |
| --- | --- | --- | --- | --- |
| arm slow, fingers fast | 1.78 -> 0.26 | 4.8 -> 1.5 | 0.43 -> 0.11 | 115 -> 171 (held) |
| arm slow, fingers moving | 0.71 -> 0.41 | 2.3 -> 2.4 | 0.21 -> 0.21 | 115 -> 134 |
| arm slow, fingers still | 0.34 -> 0.29 | 1.3 -> 1.3 | 0.12 -> 0.13 | 130 -> 147 |
| arm 0.1-0.3 m/s, fingers fast | 2.6 -> 2.1 | 7.8 -> 8.0 | 0.63 -> 0.62 | 108 -> 118 |
| arm over 0.3 m/s, fingers slow | 6.3 -> 6.4 | 17 -> 17 | 1.46 -> 1.50 | 103 -> 103 |
| arm over 0.3 m/s, fingers fast | 8.1 -> 8.5 | 25 -> 24 (99th: 169 -> 87) | 2.03 -> 2.01 | 104 -> 106 |

The cost is in the slow moves of the arm: they come 10-20 ms later, more
with fast fingers. The distance to the hand's
smooth path does not grow there (11.5 -> 9.7 mm with fast fingers, 6.8 -> 7.9 with moving ones). No true path is known: the
reference is the samples smoothed from both sides, so it holds a part of the shake.

**In the simulator** two motions have this shake (`Engine::shake`, set on the recording's figures): the hand still, fingers
fast, 3.9 -> 0.7 mm from frame to frame; a reach with fast fingers, 3.9 -> 0.8 mm for 2-3 ms more lag. The motions without
fingers are the same to the digit. `TestShake` and `TestJump` fail without the change.

**The engine's thread on a big core: no gain.** Hands mode, panels on, no hand in view (nobody there), 70 s each, twice:
from the frame set given to the engine to its result, 14.0 and 14.4 ms on the little cores, 11.9 and 16.1 on CPUs 4-6.
HandCam's own CPU is 5-6 of those ms, the rest waits for the DSP. Monado did not show 7 pictures with it on the little cores
and 25 on the big ones. Left where it is. With hands in view the engine took longer (up to ~37 ms, the engine's log of the
worn session), so the DSP is the wall; a worn A/B would tell the rest.

**The samples' time wanders when nobody wears the headset.** The same log has the frame sets "given" 5 to 50 ms after their
exposure, sliding by 1-5 ms every 33 s once the headset was put down, 11 ms with the panels on. 5 ms is less than the
cameras need, so it is the time stamp that slides (Meta's HAL ties its clock to the panels' TE, docs/tracking-ipc.md 7), not
the pictures. The drawing follows the samples' usual age and does not care; a figure of latency taken from these stamps with
the panels off means nothing.

**Cost.** The recorded hands played into the installed driver (`hand-record.py play`): its loop took 103 ms of CPU a second
with two hands, 46 in controllers mode. The joints, bones and mesh of a sample were worked out at each of its 88 updates,
now once per sample: 95 ms.

**Skeletal Input reads back** (open since section 13): with no scene application, `skelcheck.cpp` gets both skeletons
active, 31 bones, "full" tracking level, both motion ranges, and curl and splay summaries that follow the fingers. The empty
answer of 2026-12-04 was the scene application's.

**A short loss of the hand: left as it is.** While the hand is lost (under 0.3 s) the driver publishes nothing. Drawn on from its
last samples instead, the simulator's "reach, tracking lost" came out the same (error 66.9 and 67.4 mm, 60.6 and 61.0 on other
seeds), so the driver was not changed.

## 2026-12-23 The hands asked for and never there; a hand on a controller

**The first start after the owner's reinstallation had no hand at all**, with hand tracking on by default. `q1handsd` had asked for
the hands five times in four minutes (`hand_tracking_enabled -> true`), trackingservice never followed: the camera mode stayed
`default`, the v72 engine was never started (`v72 hands: start` missing), while the head and the right controller worked. The next start
was fine. The change of the preference did not reach trackingservice; why is not known:

| Replayed on the headset | The hands |
| --- | --- |
| without the preferences' database | come |
| trackingservice started 0, 0.2, 0.4, 0.6, 0.8, 1, 1.5 and 2.5 s after a new database's settingsserver | come, 8 of 8 |
| left controller dead (docs/controllers-native.md, "Announced once its calibration is there") | come |
| `/data` as after an installation, the hand engine's drop-in written during the start (systemd reloads) | come |
| the same with udev 20 s late | come |

Found on the way: settingsserver refuses the key for up to 2.6 s after it starts (`[hand_tracking_enabled ] has wrong type`), and
`q1handsd` did not look at the answer.

So `q1handsd` looks at the result (`src/q1track/q1hands_asked.h`): the hands asked for, the head tracked, and no hands mode after
1.5 s: asked again (off, then on); after three times, `holo-android-tracking restart`, twice in a boot at most. The whole stack and not
trackingservice alone: with that one alone the room view stayed black at times (seen by the owner). Checked on the headset with an `oculuspreferences`
that answers "stored" and does nothing: asked again after 1.5 s, the stack started again after 6 s, the hands there 11 s after they were
asked for; with a fault that stays, two restarts and no more.

**A hand on a controller that lies still.** The hands came while a controller was held without moving (the Windows Mixed Reality ones
have no touch sensors, so nothing says that they are held). `src/steamvr-quest1/hand_hold.h`: a hand seen for 0.4 s within 12 cm of where a
controller was put down holds it: back to the controllers, and no new try before one moves. And a controller that is awake but was
never seen by the cameras has no known place, as in the first seconds of a session: 10 s of rest instead of 2 before the hands. This is
a first step: the hands are only seen once their mode began, so the controllers go away for a moment. Not checked worn.

## 2026-12-23 The switch: a controller held still is not one put down

**Why.** User: the headset must not switch to the hands when the controllers are put down and nothing is touched, but a
hand is at a controller (mostly the Windows Mixed Reality ones, which have no touch sensors); and the controllers must not
be switched off to look. Also: "at the start, sometimes a single controller and a single hand, and touching the controllers
makes everything disappear, then brings back the controllers".

**What looks.** Before the hands mode the cameras give no hands (section 2), so three ways were looked at:

- *The controller's own motion* (taken). WMR: every IMU sample from q1wmrd (gyroscope with its bias removed, orientation).
  Touch: Meta's turn rate and orientation through libossdk, Monado and OpenXR, at the driver's 90 Hz; libossdk gives no
  rawer IMU.
- *The HEADSET pictures of the default mode* (not taken). The cameras are monochrome, so there is no skin colour to look
  for; telling a hand from a sofa around a controller would take a model, or motion between pictures with the head's own
  taken out. Neither is small.
- *Meta's hand engine fed HEADSET frames* (not taken). It runs inside trackingservice, which starts and feeds it by its
  own states (sections 16-17): a second consumer of another frame type is a heavy, risky change.

**The decision** (`hand_hold.h`, `Motion`): the last 2 s, averaged over 40 ms (which takes out a fan's 30-100 Hz). In a
hand when any of these:

| Figure | Over | Why |
| --- | --- | --- |
| Tilt's furthest from its mean | 0.6 deg | a hand does not keep one tilt; a gyroscope's bias does not move it |
| RMS of the turn rate around its mean, with a tilt over 0.15 deg | 0.015 rad/s | tremor; a shaking table turns the controller as fast but brings it back to the same tilt |
| Mean turn rate | 0.1 rad/s | turned steadily about the vertical, which the tilt does not see |

A controller Meta's cameras have not seen since SteamVR started has no pose in OpenXR (q1trackd, `liveness`), so it read
as asleep and the hands came after 1.5 s even while it was held: its turn rate is now read from q1handsd (libossdk, no
tilt: mean over 0.03 or RMS over 0.015), and 10 s of rest are asked, as for one awake and never seen. One libossdk has no
pose for (asleep, off, dead batteries) is put down after 1.5 s as before. The rest is unchanged: a press or a touch, the
2 s, the way back (a touch, or 0.5 rad/s twice), no new try before a controller moves.

**The figures are not measured.** No recording of a held or lying controller existed (the WMR recordings of this area are
camera and tracker replays). The thresholds rest on two logged figures (on a table 0.00-0.01 rad/s, held still ~0.05,
section 12) and on the usual figures of hand tremor; `test_hand_hold.cpp` checks them on synthetic signals (table, fan,
subwoofer, typing, bias, thigh, held, picked up, asleep, never seen). `tools/headset-dev/stillrec.cpp` records real ones.

**What this cannot see:** a hand that rests beside a controller, or on it without moving it, and a controller held braced
so firmly that its tilt stays within 0.15 deg. For those the check after the switch stays (`HeldStill`: a hand seen at the
place a controller was put down brings the controllers back, once). It does switch the controllers off for a moment.

**The start** ("one hand and one controller", "everything disappears"):

- A controller put down was shown, still, until *its own* side had a hand: with one hand seen first, a hand and the other
  side's controller were there together. Both controllers now go with the first hand taken (`ShowPutDown`).
- Back from the hands, a controller has no pose while it wakes and no tracked position until the cameras find it, and was
  not shown at all. It was then shown where it was left until tracked again, for a few hours: see the next section.
- The held, never seen controller above, which sent the headset to the hands.

**Logs** (vrserver.txt, 300 lines a session at most): `quest1: hands: to the hands, ...`, `... not to the hands, ...`
(a controller moves as in a hand, or every 30 s while the hands do not come), each with both controllers' RMS, mean, tilt,
quiet time and whether they have a place.

**Only a worn test can tell:** whether the thresholds separate a held controller from a lying one (Touch and WMR: on the
thigh, the sofa, arm supported), whether a WMR controller held still ever rests by itself, whether a desk typed on still
lets the hands come, and whether the controllers shown after the hands are where the hands pick them up.

## 2026-12-23 (evening) The switch, worn: three faults

The owner, with the version of that day:

1. **"Back from the hands, for a second I see the controllers frozen at their last known place."** The bridge of the section
   above did that, on purpose. It is gone: on the way back a controller stays connected and is not drawn until the cameras have it
   again (`ShowOnWayBack`; the log of that session: 0.9 to 1.4 s, 0.7 s of it the preference and Meta's service, the rest the
   search). It is still drawn where it lies after a try that a hand at a controller ended, no hand having been taken: nothing
   changed for the user then, so nothing may blink. A touch or a motion ends that too.
2. **"My hands beside the controllers, not touching them, still switch to the hands."** A hand was taken from 12 cm on. Now
   (`MayTake`), while no hand is in use, neither is taken as long as one is within 25 cm of a controller that lies there. The
   controllers stay drawn where they lie, and the hands come once both are away. With the hands in use, or asked for from the quick
   menu, the 12 cm hold as before (one works beside a controller on the desk). The 25 cm count only from a controller that lay
   still when it was last heard: the last place of one lost while it moved is no place to keep hands away from.
3. **Hands while a controller was held** (the log, three times: a controller turning at 0.1 to 1.1 rad/s, lost by the cameras, "put
   down" 1.5 s later). No pose was taken for sleep, and sleep for rest. Now 1.5 s hold only for one that lay still when it was last
   heard (or was never heard); lost while it moved, or not heard of since the controllers came back, it takes 10 s, counted from the
   last tremor libossdk hears of it, if it still hears it (`PutDown`).

**The way back: a touch or a button** (the owner, the same evening: "hands to controllers: a touch or a button; between two
controllers: a button only"). Turning a controller faster than 0.5 rad/s for two updates brought the controllers back until then,
so a knock on the table did too, and a WMR controller, which has no touch sensors, came back when it was picked up: it now needs a
button. A hand held at a controller (`HeldStill`) still ends a try, but only while no hand has been taken: the controllers are the
ones shown then. Between a Quest 1 and a Quest 2 controller: docs/controllers-native.md, section 9.

`test_hand_hold.cpp` has each fault of the list. The figures' log lines now say "lost while it moved" or "out of sight, moving". Not known: whether
libossdk goes on hearing a controller out of the cameras' sight (the 10 s do not need it).

## 2026-12-26 The switch, measured worn: a controller held still froze in place

**The fault** (the owner, a fresh installation of 86f3a2f): with a controller held still and nothing on it touched, the hands do not
come, but the controllers freeze in place. In vrserver.txt, five times in a minute and a half, the other controller lying beside:

| | RMS (rad/s) | Tilt (deg) | What followed |
| --- | --- | --- | --- |
| Held, taken for one put down | 0.014, 0.022, 0.038, 0.023, 0.015 | 0.33, 0.14, 0.11, 0.11, 0.34 | the hands mode, for 0.7 to 7.4 s |
| Probably held, a quarter of an hour later | 0.023 | 0.03 | the hands mode |
| Lying | 0.002 | 0.00-0.01 | |

So the thresholds of 2026-12-23 (0.015 with 0.15, or a tilt of 0.6), which no recording had checked, let a steady hand through. In the
hands mode the controllers sleep and are drawn where they were; the hand is not taken, being at a controller; and since the way back takes
a touch or a button, moving the controller did nothing.

- **Held is told from lying by about half of what was measured**: an RMS over 0.008 with a tilt over 0.02 (`kTremorRms`, `kTremorWanderDeg`), 4 and 2
  times what the lying one showed. Without a tilt (a controller never seen by the cameras) the 0.015 stay.
- **A controller that is moved while a hand seen beside one is what keeps the hands from coming** brings the controllers back (`TakenAlong`):
  0.5 rad/s for 0.1 s, once it was heard still. With a hand in use, or none in sight, a touch or a button alone, as before (the owner's rule).

**Worn the same evening (03289b6a, #258): still twice in 8 s.** Every line of four worn sessions' vrserver.txt, awake and with the cameras:

| | RMS (rad/s) | Tilt (deg) |
| --- | --- | --- |
| Right, taken for one put down, touched 3 and 10 s later | 0.006, 0.006 | 0.09, 0.18 |
| The other holds of the four sessions | 0.007 to 0.044 | 0.02 to 1.09 |
| Lying (both controllers; some then left for 30 s with the hands in use) | 0.002, 0.003 | 0.00 to 0.07, 0.23 and 0.51 once each |

The tremor tells them apart, and nothing lies between 0.003 and 0.006; the tilt does not, as the cameras' corrections move it on a table. So
`kTremorRms` is 0.0045 now. What was held and what lay is read from what followed (a touch, or the hands in use for long), not filmed. A table
that shakes over it keeps the controllers a little longer, which is the lesser fault.

**Worn with it (2026-12-26, 23:54, #258): no better, and the figures cannot do it.** A controller held as still as possible showed 0.002 rad/s at a tilt of
0.00: what one on a table shows, as Meta's tracking takes the trembling out once it holds it for still. Another one had 0.023 with 0.01. Then the controllers froze, and
lifting one brought the hand: in the hands' mode a Touch controller sends no motion at all (q1handsd has a line for one that turns over 0.5 rad/s; none in four
sessions), so `TakenAlong` never saw a Touch controller move.

What is seen every time is the hand: "left hand seen, not taken: beside a controller", 0.9 s after each such switch and as long as it lasted. `HeldStill`
wanted the palm within 12 cm of the controller's place; it is 12 to 25 cm from it. So:

- **A hand that stays beside a controller for a second, as far from it as before (3 cm), holds it**: the try ends, the controllers are live again after about 2 s.
- A hand that only rests beside a controller on the table looks the same. The hands are therefore tried again without a controller having moved: 5 s
  later, then 10, 20 and every 40 (`Again`). Until now only a controller that moved allowed it.

- **The headset put on: the controllers first** (`PutOn`). The hands came 0.3 s after it was put on, the controllers lying still; the touch that took one back
  made Meta's tracking start again (0.7 to 2.2 s), and the controller flew off, vanished and came back. Now the controllers are live as it is put on, and the
  hands wait 3 s.

**Worn (2026-12-27, the owner): good.** A controller taken at once as the headset is put on, both on the table, one held still in view and on the lap, and
the changes with the dashboard open. Left: a controller lifted within those 2 s can still bring the hand.

**Measured the same night, not used yet: the gyroscope itself.** The records of a real Touch controller, before Meta's filter, go on in the hands' mode too. Over
2 s, one on the table has an RMS of 0.0007 to 0.0011 rad/s for minutes on end, whatever the mode. One in use had 0.013 and more. With it the try itself would not be needed.

`test_hand_hold.cpp` has the measured figures. Not known: a controller on a desk that is typed on (synthetic only), the Windows Mixed Reality
ones (same thresholds, not measured), whether libossdk's turn rate wakes with the controller soon enough for `TakenAlong`.

## 2026-12-27 A lost hand was drawn behind the head: half of the view blue

The owner, worn: "sometimes, as it goes between the hands and the controllers with the dashboard open, half of the view turns blue; I suspect the laser". A
hand that Meta's tracking has lost (status 4) still comes with a place, the same one each time, 20 cm behind the head, and with a confidence of -1 or -0.0 for each finger. q1handsd took
any confidence ">= 0" for a tracked hand, and -0.0 is: 21 times in the three minutes of that session. The hand was then drawn from there for a sample or more, and its laser went from behind the
head through the eyes. Status 4 is no hand now (`src/q1track/q1hands_tracked.h`, `test_q1hands_tracked.c`). That this is what turned the view blue
was read from the traces, not seen in a picture. Worn with it (2026-12-27, the owner): no blue in the changes with the dashboard open.

## 2026-12-24 Multimodal: what keeps a hand and a controller apart (issue #177, read only)

Read in Meta's binaries (trackingservice, the sensors HAL, libsyncboss, `cameramuxmode/config.json`). Nothing below was run.

**Where the frame types come from.** The frames alternate between two kinds. SyncBoss's exposure command has a one-bit flag:
one setting for the HEADSET frames, one for the others, and the HAL's CONTROLLER and HAND streams both write that second one
(`syncboss_camera_set_exposure_gain_tag` for type 2, `..._set_controller_exposure_gain_tag` for any other). The setting carries a tag that
comes back in each picture's metadata (1 HEADSET, 2 CONTROLLER, 4 HAND), so a picture's type is always known. Three kinds of frames
with an exposure each, all at 25-30 a second, do not fit in that.

**Who gets which frames** is in the configuration: per mode, the kinds of frames, the engines that get each, the exposure rule of
each. trackingservice only picks the mode's name: `default`, `HandTracking` or `HandTrackingUseIOT`, the last for a hand tracking
fidelity over 3. In `HandTrackingUseIOT` Meta gives its hand engine the HEADSET frames too, so the glue code takes them.

**The preference `multimodal_hands_and_controllers_enabled`** does two things in v50: it lets a client set the multimodal feature's
fidelity (refused otherwise, "not supported by app"), and it keeps the 5 s timer from starting that puts unused controllers to sleep in
hands mode (`persist.ovr.tracking.sleepcontrolleronhandtracking` starts it). It chooses no other frames, which is why setting it alone
changed nothing (section 2).

| Way | Headset | Controllers | Hands | Needs |
| --- | --- | --- | --- | --- |
| A mode of ours: HEADSET + CONTROLLER frames, the hand engine given the HEADSET ones | 25-30 a second | 25-30 | 25-30 | a configuration of ours bound over Meta's |
| The second setting changed at each frame, CONTROLLER then HAND | 25-30 | 12-15 | 12-15 | a preload in the sensors HAL; both worse than alone |

The first is the one to try: it takes no frame from the head or the controllers. **To prove, in this order:** that the hand engine finds hands
in frames exposed for the head's tracking; that the v72 engine takes them through `q1engines`; what the engines cost together (the
controllers' camera thread took 109 ms of CPU a second with the controllers asleep, and the DSP is shared with the head's); that the
controllers stay awake. Then the driver has to give one hand and one controller.

## 2026-12-25 Multimodal: the first try, made ready (issue #177; nothing run on the headset)

**[R]** read in our sources, Meta's binaries or the headset's configuration file (a local copy); **[M]** measured earlier, here;
**[G]** guessed. One hand and one controller has never run.

### The configuration

`/system/etc/cameramuxmode/config.json` **[R]**: each mode has `frameConfiguration` (the frame kinds that alternate),
`consumerToFrameTypesMap` (which engine gets which) and `frameTypeToExposureAlgorithmMap`. Only `cameramuxmodeservice` holds its
path; trackingservice asks that service by binder. trackingservice picks a mode by name from the hands preferences (`default`,
`HandTracking`, `HandTrackingUseIOT`), so ours needs no new name: it goes **in place of the two hands modes**, and is `default` with
one consumer more, `HandTrackingEngine: [HEADSET]`. `default` itself is unchanged: with the hands preference off, nothing differs from
today **[G]** (the service also answers for one consumer's frame kinds over all modes, which trackingservice may use at its start:
step 3 of the try is there for that).

| | How |
| --- | --- |
| Made | at run time from the headset's own file, in `/run/q1track` (nothing of Meta's in the repository, no partition written) |
| Put in place | a drop-in in `/run/systemd/system/android-cameramuxmode.service.d/` with `BindReadOnlyPaths=`, then the stack restarted (as `powerhint.json` and the v72 binds) |
| Chosen | `hand_tracking_enabled true`; `multimodal_hands_and_controllers_enabled true` so that unused controllers are not put to sleep after 5 s |
| Undone | preferences false, drop-in removed, stack restarted; a reboot removes the drop-in by itself (not the preferences, which are in `/data`) |

### The try (`tools/headset-dev/multimodal_try.py`)

One worn slot of about 10 minutes, the headset in Meta tracking mode, both Touch controllers. Copy the script to `/root`, then
`timeout 30 python3 /root/multimodal_try.py check` (reads only; expected `ready`) and `timeout 900 python3 /root/multimodal_try.py run`.
It says before each step what to do, restarts Meta's tracking twice through `/root/q1restart.sh` (as `main`, so worn does not block
it; `WHO=` to change), undoes everything when it ends or is cut (a timer too, after 15 min), and leaves the hands setting as it was.
Risks: ~30 s without tracking at each restart; a trackingservice that does not take the file (crash, or no frames): the undo, or a reboot.

| Step | Configuration | Hands and controllers |
| --- | --- | --- |
| 1 | Meta's, `default` | both controllers held: the baseline |
| 2 | Meta's, `HandTracking` | controllers down, both hands: what hands give today |
| 3 | ours bound, `default` | as 1: must equal 1 |
| 4 | ours, hands on | right controller held and moved, left hand free |
| 5 | ours, hands on | both controllers lying, both hands |
| 6 | undone | as 1: must equal 1 |

Each step prints: HEADSET and CONTROLLER frames a second (camtap's rings; HAND frames are not tapped), the head's and each
controller's share of samples with a tracked position, q1trackd's valid head samples, the tracked hand samples a second and hand
(q1handsd), q1engines' frame and result counts, CPU per thread of trackingservice and q1handsd, all cores' load, and what
`cameramuxmodeservice` says it runs.

| Figure | Passes if |
| --- | --- |
| HEADSET / CONTROLLER frames, steps 4 and 5 | each as in step 1 (~30/s **[G]**) |
| Head: valid samples, position tracked | no lower than step 1. Any loss is a no |
| Right controller in 4, both in 5 | tracked as in 1, connected 100 % through the step (no sleep after 5 s) |
| Left hand in 4 | the first thing to prove: tracked samples at all; good from ~20/s and step 2's rate |
| CPU of trackingservice, all cores | step 4 compared with 1 and 2 (hands mode was ~130 % of a core against ~93 % worn **[M]**) |

What a failure says: no hand but CONTROLLER frames there: the hand engine refuses HEADSET frames or their exposure is wrong for
hands (the HEADSET exposure is the head tracker's; our auto exposure of the hands then moves a setting no frame uses, and finds its
way back after **[R]**). CONTROLLER frames gone or controllers untracked: trackingservice stops the constellation engine in hands mode
whatever the mode says **[G]**, and the next thing to read is its `TrackingFidelityService`. Mux not switched: its own log line
`Can't find mode` or `Failed to parse`.

### What has to change for one hand and one controller (after a try that passes)

| File | Change | Size **[G]** |
| --- | --- | --- |
| `device/holo-android-tracking.sh` | `setup()` makes the file and the drop-in, as `v72_dropin`; a mark in `/run/q1track` for the others; a way to turn it off | ~30 lines |
| `src/q1track/q1handsd.c`, `q1hands_shm.h` | with the mark: the multimodal preference on, `hand_tracking_enabled` as the driver asks, a third mode `BOTH` in the shared memory (version 4) | ~30 |
| `src/q1track/q1engines_expo.c` | only HAND frame sets measured | ~5 |
| `src/steamvr-quest1/controllers_update.cpp`, `hand_hold.h`, `hands.cpp` | the switch per side (below) | ~150, and tests |
| `src/steamvr-quest1/controllers.cpp` | haptics stopped for the side that is a hand, not for both (`wantHands`) | ~3 |
| `src/steamvr-quest1/handviz_shm.h`, `src/v4l2shim/quest1_vrlink.c` | a "this side is a hand" per hand in place of `hands_mode()` for both | ~20 |
| texts | the setting's text says the cameras cannot do both (`src/q1lang/lang`, every language), README, site, the app's tip | |

**The camera mode then follows "any controller put down", not "both".** With both held it stays `default`, so the hand engine costs
nothing then; and since both modes carry the CONTROLLER frames, switching no longer takes the other controller away.

**The switch rules, per side** (today's are global: `wantHands`, `ShowPutDown`, `MayTake`'s "other hand near", `handsArmed`):

- A side becomes a hand when its controller is put down (`PutDown`, unchanged) and its hand is seen in front, away from both
  controllers: from the live pose of the one that is tracked, from the last place of one that is not. Both put down: both change
  together, as now (user, 2026-12-23: no hand and controller mixed by accident at the start).
- Back to the controller: a touch or a button on that side's controller only, never a motion (unchanged). OpenXR now says it,
  the controllers no longer sleeping; libossdk's `controller_events` stay for one that sleeps anyway.
- A hand holding a controller still (`HeldStill`) still ends the try for that side.
- A side's controller stays drawn where it lies until its own hand is taken. Between a Touch and a WMR controller: unchanged; only
  the hand side's WMR one is put aside (`Quest1WmrSetIgnored`).
- Tests: `test_hand_hold.cpp` gains the cases one held and one down, the other side's touch, a hand at the tracked controller.

### SteamVR and Steam Link VR

- **SteamVR**: each side is its own tracked device with its own pose and skeleton component (section 5), so one carrying a hand and
  the other a controller is nothing special to it **[R]** (our driver; no worn or fake-hand run of the mixed case).
- **Steam Link VR**: the protocol is per hand everywhere our shim touches it **[R]**: properties `0x0e` / `0x0f` per side
  (`hands_on[h]`), the `kind` byte of each hand's entry in `03 01`, one `03 17` per hand (sections 16, 21, 22). Only our
  `hands_mode()` is global. Whether the PC's SteamVR takes one hand device and one controller at once has not been tried, and
  Valve's Android client may never send that **[G]**. To try without this camera mode: a fake hand on one side only
  (`tools/headset-dev/vrlink-fakehand.patch`) with the shim's per-side change, in a stream.

## 2026-12-26 The laser of a hand is SteamVR's again

Worn: "with hand tracking, the pointer in SteamVR only teleports to a random position every half second". Since the night before, the layer draws the
controllers and their laser itself at each vsync (docs/performance.md, 2026-12-25 "the controllers and their laser at the panels' rate"), from the newest pose
and the place where each part sits in the hand. A controller's laser has such a place. A tracked hand's has none: its ray goes from the shoulder through the
hand (section 13), so its place in the hand changes with every movement. The layer kept one and took a new one only from a frame as still as the last, or
after 250 ms of disagreement: the laser stayed behind, then jumped. In the log the hand's laser had a "seat" up to 68 mm from the pose, a controller's 0 to 2.

The driver now tells the layer of no drawable device while the pointer is a hand's (`q1_ctrl_drawable`, quest1_ctrl_pose.h): vrcompositor draws that laser,
at its own rate, as before that night. Read from the code and the log, with a test of the rule (`test_ctrl_pose.c`); not seen worn yet.

## 2026-12-30 A device for the free hand, another for the controller (#288)

A held controller was, for a moment after each finger's move, a free hand to a game that tracks hands (docs/quest-games.md, "The thumbstick's
click"). One device was both, and its skeleton was declared `VRSkeletalTracking_Full`.

**Why the level decides.** Read in SteamVR's OpenXR runtime on the PC (`vrclient_x64.dll`, `version.txt` 1796954977) **[V]**: each `xrLocateHandJointsEXT`
asks the skeletal tracking level of the hand. Full gives `XR_HAND_TRACKING_DATA_SOURCE_UNOBSTRUCTED_EXT`; Estimated, Partial and an unknown one give
`CONTROLLER_EXT`. A tracker that did not ask for that source gets `isActive` false. That the headset's `vrclient.so` does the same, and that the
level asked for is the hand's connected device's at that moment, is **[I]**. A game that names no source gets the hand in both cases, as with every
SteamVR controller that has a skeleton.

**What the driver API allows.**

- Two skeletons of different levels on one device: no. `CreateSkeletonComponent` takes the level, and the name "must" be `/input/skeleton/left` or
  `/input/skeleton/right` ([Valve's driver documentation](https://github.com/ValveSoftware/openvr/blob/master/docs/Driver_API_Documentation.md)), so a hand has one name.
  The input profile and the bindings have no field for a level.
- A level that changes: no. `UpdateSkeletonComponent` takes the motion range and the bones, and there is no property for it (`openvr_driver.h`).
  [VRChat's guide for SteamVR drivers](https://creators.vrchat.com/platforms/pc/steamvr-drivers/) says too that it cannot be changed once the component is made, and asks for a separate
  virtual controller for the hands, the devices taking turns through `poseIsValid` and `deviceIsConnected`.
- What others do: [ALVR](https://github.com/alvr-org/ALVR/blob/master/alvr/server_openvr/cpp/alvr_server/alvr_server.cpp) declares its controllers Partial, and Estimated beside separate hand trackers, which are Full;
  [OpenVR-CloudXR](https://github.com/mbucchia/OpenVR-CloudXR/blob/main/driver_cloudxr/HandDriver.cpp) has hand devices with vrlink's profile and type (`svl_hand_interaction_augmented`), Full, preferred by
  `Prop_ControllerHandSelectionPriority_Int32`. Valve's documentation gives the Index controllers as the example of Partial.

**Now** each hand has two devices (`hand_device.h`): `QUEST1-Touch-*`, Partial as our Sense, and `QUEST1-Hand-*`, Full, one connected at a time, as the WMR
controllers already take a Touch's place. The one device had a reason: every game can be played without controllers. It holds: the free hand's device has
the Touch's type, profile, bindings and model name, so a pinch is still the trigger, and no render model, by which Encore knows it. It is no hand
tracker of vrlink's type for that same reason. It is given to SteamVR the first time the hands come, and stays the connected one while a hand is out of sight.
The press that ends the hands' mode goes to the controller alone: on both devices it would open and close the dashboard.

What it costs: a second device for each hand in SteamVR's list, off while the other is in use; and a game that keeps the device number it found at its start, as
some made before SteamVR Input do, loses that hand when the player goes from one to the other, as between a Touch and a WMR controller.

**No model, but not from the start.** The first driver gave the free hand's device no render model as it came. Worn, 2026-12-30: SteamVR's own `generic_controller` in both hands
(vrcompositor's log loads it as the device comes). A model taken away later leaves nothing, as with the one device before. So the device comes with the Touch's model, its pose not valid, loses
it after 0.4 s and is seen 0.2 s later, once in a SteamVR session (`ModelTakenAway`). With a made-up hand: `generic_controller` is no longer loaded.

**Checked**: `test_hand_device.cpp` has the rule. Worn, 2026-12-30: from the controllers to the hands and back works. **Not run yet**, `tools/headset-dev/handsource.cpp`:

| | Before | Must be |
| --- | --- | --- |
| `handsource held`, buttons pressed all along | FAIL | PASS, with frames counted as "controller" |
| `handsource free`, controllers put down, hands seen | PASS | PASS |

NOTHING SEEN says nothing either way. If "held" passes and "free" fails, SteamVR kept the level of the first device: the free hand is then to be tried with
a higher hand priority. And by hand: the change both ways, the dashboard opened by the press that brings a controller back, the pinch, the fingers around a
controller, Steam Link VR's hands, the Test Controller page.

## 2026-12-30 Scrolling with the hands (#220)

Worn, 2026-12-26: a pinch and drag scrolls neither the dashboard's pages nor windows. The gesture chosen by the maintainer is [UmeFrame](https://github.com/Minty245/UmeFrame)'s, hand
tracking for the Steam Frame (MIT; read at 43296a2): **the thumb and the middle finger pinched, moved up or down, scroll; let go while moving and the page goes on by itself; any pinch
stops it.** The index finger's pinch stays the click and the grab. The code is ours (`src/steamvr-quest1/hand_scroll.h`); from theirs come the gesture, the hand's
speed that is a full stick (0.45 m/s at 1 m), the glide's 0.25 s, the laser that stays in place, and that the pinch that stops the page is no click.

**How each menu scrolls** (read in the PC's SteamVR, `version.txt` 1796954977, and the PC's Steam client; the headset's arm64 ones are **[I]** the same):

- vrcompositor reads two actions for the hand that has the laser, `/actions/scroll_smooth/in/Scroll` and `/actions/scroll_discrete/in/Scroll`, and sends the overlay
  under the laser `VREvent_ScrollSmooth` or `VREvent_ScrollDiscrete`, as its flags ask **[V]**. A drag of the laser is a mouse drag, no more.
- **Steam's page**: smooth. Steam's browser gives its page a wheel of `delta * viewport scale * 0.1 * page height`, cut to whole pixels at each event **[V]**.
- **SteamVR's settings**: smooth, through its own web helper **[V]**. Some of its lists also follow a pressed mouse, so the index pinch and drag may already have moved them **[I]**.
- **Desktop mode's windows and Encore**: discrete, as notches of a mouse's wheel (`q1overlay.h`) **[V]**.
- All of it comes from the stick, by the bindings' mode "scroll" (`vrclient_x64.dll`): `deflection * 20 * time` for the smooth one, dead zone 0.01; for the discrete one the
  deflection past 0.1, times 20, is added up at each picture and a notch goes out past 120 **[V]**.
- Valve's own binding for tracked hands (Steam Link's, `vrcompositor_bindings_svl_hand_interaction_augmented.json`) has the index pinch as the click, the little finger's as the
  right click, and nothing that scrolls **[V]**. No hand tracking of Valve's own on a Steam Frame was found to compare with **[G]**: UmeFrame is what brings hands to it.

So the free hand's device moves its own `/input/joystick/y`, and every menu scrolls by the binding that is there already. The stick's bench had shown that it does (#220).

**Why the trackpad of 2026-12-27 scrolled nothing.** At its start vrserver makes the controller type `oculus_touch` from Valve's `{oculus}/input/touch_profile.json`; the profile of a device
whose type exists already is not looked at again **[V]**. Our `/input/trackpad` was in ours alone, so the binding's source had no type. The same holds for any new input: UmeFrame has one
of its own (`/input/middle_pinch_scroll`) because its hands are a controller type of their own, which ours must not be (#288: games know the Touch).

**More than a full stick.** 20 units a second is where a stick ends, a hand at 26 degrees a second at the scale taken from UmeFrame. In Steam's library #220 measured 180 pixels a second there, 2 to 3 pixels at each picture, and
nothing at a deflection of 0.2: the cut to whole pixels explains those figures; why the library gets a sixth of what the store gets is not known. vrserver cuts a value to -1..1
for the unit "two sided" and takes that of an unknown unit as it comes **[V]**, so the free hand's stick has one and goes to 3. If the headset's vrserver cuts it all the same, a fast drag scrolls less far. Slow drags
never give less than 0.4, by turns, so that whole pixels and the discrete dead zone leave something of them.

**The pinch.** Middle finger under 22 mm from the thumb, apart over 30 mm (the index finger: 22 and 28), each seen in two samples in a row, with the index finger further than 28 mm and 6 mm further
than the middle one, and the palm not towards the user (the floating button's pinch). The index finger wins as long as nothing has scrolled, and no middle pinch starts within 0.15 s of a click. The way is the unfiltered ray's
elevation: nothing below 1.5 degrees, then what stays within 0.5 is no move (a still hand's samples step 0.2 to 0.3). A hand not seen for a moment
goes on from where it comes back; lost, or the dashboard closed, everything stops. Sideways scrolls nothing.

**In games nothing is new**: all of this needs the dashboard open, as the index pinch's trigger does. Before, the middle, ring and little fingers' pinches were only bits of Steam Link VR's
hand message for the PC (sections 21-22), and they still are. The headset's own menus have no right click by the little finger.

**Checked**: `test_hand_scroll.cpp`, 40 made-up hands of each kind with the tracker's noise (a tremble of 10 s, a click, a slider, slow and fast drags both ways, let go while moving, stopped by each pinch, one wrong
sample, a hand lost for 0.25 s), through a copy of SteamVR's formulas; the driver compiles for the headset. On the headset, 2026-12-30: a made-up hand scrolled Steam's page (the stick went to 3, so vrserver does not cut it), and worn it works. Still to be tuned, should somebody find it
wrong: how the tracker sees a middle pinch
(the driver logs each: "middle pinch: ... closest 17 mm (index 41), moved 23 deg, stick up to 1.40, let go"), the scale (`kFullRadS`), the glide, and whether an index pinch with the middle finger close by ever scrolls.
