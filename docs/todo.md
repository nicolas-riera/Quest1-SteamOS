# To do

Only what is left to do, roughly by priority. Done work leaves this list: it is described in the other docs
(`docs/*.md`) and in the commit log. The measurement history of the items below, as it stood on 2026-12-05, is in
each area's page, in its "Notes moved from the to-do list (2026-12-05)" section.

Priority (user, 2026-11-18): Steam Link VR first (it is what this headset can do really well), then the tracking,
then the stability; the rest after.

## Worn checks

Changes made and checked on the table, waiting for someone to wear the headset:

- The stream's width slider (fixed 2026-12-02).
- YouTube 1080p60 in Chromium (2026-12-05; pick 1080p60 in the quality menu): smooth in the dashboard, also while
  doing something else on the headset.

## Steam Link VR and streaming (first)

- Micro-freezes of the picture in a heavy game (user, VRChat, 2026-12-05). The headset's frame rate held 71-72 fps;
  the PC's counts for the session (`vrlink_pa_*.json`, 37,393 frames): 8 % skipped by the PC's pacing
  (DegateSkipped, with AppSlow and RenderGpuSlow), 4 % not displayed (the room view's GPU cost then, fixed since),
  3.4 % displayed late. The PC also sent black pictures ("WaitForAcquire timed out" in its vrcompositor log at the
  same seconds), which the layer replaces with the last picture: a short freeze instead of a black flash. On the
  headset's side: the decoder at the edge of its budget (DecodeSlow on 25-80 % of the frames, venus ~11-13 ms), and
  1 % of the frames 170-200 ms late on the network (`vrlink_aftm` Send End -> Receive p99), one gap of 411 ms.
  Next: the network gaps (catch one with the Wi-Fi driver's counters), the decoder (the PC's 8-bit setting saves
  ~1.5-2 ms: the user's call).
  The "jump" the user saw at those freezes (2026-12-05): measured, a held picture stays in place for the head's
  rotation (1-4 px, docs/streaming.md, end of "Micro-freezes"); what jumps is the picture's content when it comes
  back. A 300 ms network cut gives up to 1 s with no new picture (vrlink's recovery): the network gaps are the lever.
  2026-12-08: the one-frame jump of the whole stream as the PC's grid fades out after a game freeze is likely the
  insets' pairing fixed that day for the dashboard (docs/streaming.md, "Each picture drawn with its own insets"):
  check it worn.
- Stalls of 1-11 s with a lagging game over Wi-Fi (user, VRChat; 2026-11-30 to 2026-12-06). Reproduced on the table
  and explained 2026-12-06 (docs/streaming.md, "Stalls with a lagging game: vrlink's bad-link loop", with the test):
  an encoding spike on the PC (the game's GPU load) is a "bad link" for vrlink, its sender then holds the frames for
  ~0.3-0.9 s (ping unchanged), and the headset's vrlink throws the late frames away and resets again and again, each
  keyframe held the same way. 2026-12-07, read in both sides' code: the PC throttles while more than 5 frames are
  unacknowledged, and the headset acknowledges a frame only once it is decoded (venus: ~10 ms longer than a Quest 3).
  Measured the same day (docs/streaming.md, "How each stall starts"): nothing is lost on the way; each stall starts
  when a slowly encoded frame is still arriving and the headset already asks for its "missing" packets (following a
  count the PC announces), then the PC stops sending and throttles. What makes it last seconds (same evening,
  "Why a stall lasts seconds"): each PC stream reset skips message numbers, and the headset's vrlink takes the gap
  for a loss, resets on its 5-frame backtrack window and asks for the next reset, once a second. 2026-12-08 ("A gate
  for whole frames"): the shim hands vrlink whole frames only, numbered without gaps; on the table with `lagvr`, A/B
  over 12 runs: 10 stalls of 1 s or more without it, 1 with it, no "unknown message" left. Installed on the
  development headset 2026-12-08. The freeze of 1-1.5 s left after each cut (the keyframe held by vrlink's link
  layer, then its reset): fixed the same day, 0.24-0.55 s on the table ("After a cut: the keyframe held by vrlink's
  link layer"). Left: worn in VRChat; the `prebuilt` branch still has the shim without the gate.
  Also: vrlink drops ~93k datagrams at each stream start (it does not read its socket for ~15 s).
- The room view switching itself on and off at each head turn (user, 2026-12-06, worn: it began after the room view
  was toggled during a stream freeze, just as the picture came back; toggling it off during a later freeze stopped
  it, "a state bug"). The headset's vrlink logged "Room view enabled/disabled, telling host" several times a second;
  the driver forces the room view outside the boundary (Prop 2500 ForceRoomViewOutsideChaperone, camera.cpp,
  `QUEST1_CAMERA_FORCE`). Find which state goes out of step while the stream is frozen and fix it in the code.
- The microphone's latency in Steam Link VR (user, 2026-12-05: "still a bit of mic latency, but better"; the sound's
  delay and the crackle are fixed). Measured 2026-11-30: 107-167 ms round trip, no clock drift on the headset.
- The microphone while the speakers play (user, 2026-12-06: "if there is sound in the speakers, other people talking
  included, I become completely inaudible"; one microphone only, so it will be hard). The likely cause is the echo
  canceller (PipeWire's echo-cancel with WebRTC, `device/holo-audio.sh`, the output's monitor as reference): its
  echo suppression mutes the voice whenever the reference plays (double talk). To measure first: a recording of
  `quest1-mic` and `quest1-mic-aec` together while speech plays and someone talks; then the levers: WebRTC's settings
  in `aec.args` (suppression level, extended filter, delay estimation, high-pass filter), the reference's alignment
  (the speakers' real delay), the speakers' level, and noise suppression without echo suppression when nothing loud
  plays.
- Fingers in PC games (user, 2026-12-05: "still no finger tracking in streaming"). The arm64 vrlink client has no
  hand path (docs/hand-tracking.md section 6). Cheaper first step: Meta's finger curls sent as the Frame
  controller's `capsense/grip|trigger|ring|pinky` inputs, so the PC's controller skeleton curls the fingers; the
  full path is the hand message of Valve's Android client (driver_vrlink.dll's `SVLHandTrackingDriver`), to reverse
  and send from src/v4l2shim/quest1_vrlink.c.
- The PC's keyboard closes at once in VRChat over Steam Link VR (user, 2026-12-05: most likely SteamVR's own bug, a
  quick look only): see whether the headset's dashboard or vrlink closes it.
- Hidden area mesh (2026-12-04): the driver declares none. Worn test first (`tools/headset-dev/q1rings.cpp`: the
  last ring seen whole), then a mesh for vrcompositor's eye passes and Monado's warp. vrlink does not pass it to the PC.
- Latency (docs/streaming.md item 15): decode 12.3 ms, decoded frame to vrlink 7.2, then 30.9 ms to the light
  (2026-11-29). Levers left: vrcompositor's GPU time, the PC side (`driver_vrlink/maxVideoQueueLatencyUs`: ask the
  user). The head's prediction brakes since 2026-11-21: fast turns and stops to judge worn; a deceleration-aware rate
  and the controllers' world-frame angular rate (controllers.cpp) are left.
- Start of a session: vrcompositor at 22-45 fps for 2-4 s; left the 10-bit references made at the first sequence
  (~127 MB, up to 1.1 s under memory pressure).
- A picture that reaches the compositor without the PC's overlays now and then with the room view on (2026-12-04):
  find whether the decoder or the stream gives it.
- Stopping a stream: the next crash at a stream's end (`dmesg | grep q1-core`, then gdb on the headset).
- `streaming_client` died (SIGSEGV in vrclient.so) during a Discord stream with the headset off the head
  (2026-12-05 12:31): read its core in `/var/lib/q1-cores` at the next one.
- A long run drifts: 16.6 px rms off the world after hours (2.5-3 fresh), 64-71 -> 55 fps over 90 minutes: follow
  it over a long run (`mjit.py`, vrcompositor's fps, fds and memory).
- Picture quality, the user's calls: a larger sharp centre (`steamvr/preferredFoveatedAngle`), the PC's sharpening.
- Steam Link 2D: a gamepad connected to the headset itself, untested.
- Hardware video decoding system-wide: GStreamer's v4l2 decoders (CAPTURE set up after SOURCE_CHANGE). Chromium
  (Flatpak) decodes H.264 on venus since 2026-12-05 (docs/desktop.md, "Chromium: the GPU and hardware video"); left
  there: VP9 in the VA driver (hidden frames) for YouTube's 4K, and other VA-API clients untried.

## Tracking and stability

- Whole-system freezes under memory pressure (2026-12-05: two hard freezes with desktop mode, System Monitor,
  Steam and the passthrough; trackingservice froze at 11:20:26; not reproduced since). The user wants such a load
  to hold without apps being killed. Keep a capture to `/userdata` running during tests (meminfo, D-state stacks,
  kmsg: AGENTS.md section 2) and read it first after a freeze.
- Tracking freezes worn (2026-11-30): the sensors HAL's `SBEventHandler` takes up to 670 ms on an IMU packet, the
  SyncBoss FIFO overflows and the tracker stops. See whether they still come since the Wi-Fi's interrupts left CPU 0.
- Meta's tracking in standby: the cameras stop, the controllers' tracking does not (CtrlTracking 31 %, IOTmotion
  19 %). Find the management client's sleep call (libsyncboss `syncboss_input_sleep`) for ovrstub or quest1-standby.
- The room after a new map (docs/boundary.md "A new map, made walking the room"): a boot with the headset moved
  elsewhere; the 5.4 degrees of yaw across a reboot. Map state worn: the chaperone hidden while relocalizing,
  `collisionBounds` alpha live, BAD_WINDOW/BAD_COUNT and kBadHideS tuned.
- Hand tracking v72 (user, 2026-12-05: after Chromium): the installer takes Meta's Quest 2 v72 engine and hand models
  into `/usr/lib/quest1/hands-v72` (docs/hand-tracking.md section 15). Open: loading that engine for the hands next
  to the Quest 1's for the head and controllers, the models converted for the Quest 1 (the port's or our own), the
  hands' cost on the big cores, then hands through Steam Link VR.
- Controllers: one woken up late must still connect; after a real tracking loss the headset keeps its last position.
- The floor's direction seen adjusting at a put-on (user, 2026-11-12).
- vrcompositor dies when dashboard overlays are destroyed and made again: it imports a stale fd number (the driver's
  own fd of a freed exported memory, then one of the layer's timeline memfds) as an image (docs/desktop.md, "The crash
  that parking avoids", 2026-12-05). q1apps parks closed apps' overlays instead; Steam's own 2D stream overlay can
  still abort vrcompositor at a start or close. Next: where vrcompositor gets that number (what it keeps per shared
  image after `vkGetMemoryFdKHR`), then make it hold.
- Theater mode: vrcompositor's transfer ring is taken round by the layer (`quest1_ringwrap.c`, docs/desktop.md):
  remove it once SteamVR's own ring stops asserting (check after each SteamVR update).
- A GPU page fault in a Steam process at each SteamVR stop (~4 s after `quest1-frame stop`, an address in no live
  buffer): harmless so far.
- The telemetry HAL's busy loop (2026-11-11): restart ovrstub on a test boot; if the HAL loops, make its unit
  `PartOf=android-ovrstub.service`.
- Audio: a click at each Steam start (docs/audio.md).

## Performance

- Steam's VR UI (user, 2026-12-02: twice as fast, as instant as possible, no visual concession). Leads left
  (docs/performance.md, docs/steam-gpu.md): the page's readback and the browser's copy into llvmpipe (Steam's browser
  process on ANGLE works but brought GPU page faults: find them); the 1920x1080 pass of each page frame in the GPU
  process; the top bar's blur(100px); Valve's `:root:has(...)` accent rules rewritten once in sp.css; clicks spending
  1.5-2.3 s of CPU in Valve's JS. Steam's "Low Performance Mode" and "Reduce motion": the user's call.
- GPU per frame during a stream (docs/performance.md, docs/streaming.md): the dashboard's curved panels (1.15 ms),
  the controllers' cost worn (~2 ms), sRGB conversions in hardware.
- Memory: vrclient's upload ring in Steam's browser keeps ~59 MB; Steam's UI renderer holds ~100 MB of live JS heap.
- Passthrough: q1-ptprovider takes 32-33 % of a core while the room view shows; depth artifacts at object edges
  (snap the mesh across a depth step); the top cameras' part mapped at 3 m; Meta's route to depth (the Venus
  encoder's motion vectors).
- The camera test in SteamVR's settings: the dashboard panel lags while it runs.
- Slim the install: drop what this headset never uses (other controllers' render models).

## Display

- 90 Hz mode on panels known to take it (docs/direct-scanout.md: Samsung's does, AUO's stays at 72).
- `ComputeInverseDistortion` returns identity while direct scanout distorts.

## Passthrough

- Turning it on takes about a second before the room shows (user, 2026-12-05): make it faster.
- The depth is not good enough yet (user, 2026-12-05): improve it (artifacts at edges, the top cameras' part at 3 m,
  see Performance; Meta's route to depth).
- Passthrough sometimes went black and came back with its fade-in (2026-11-10, CPU saturated; not seen since): if it
  comes back, catch it with `PT_DUMP=1`.
- Camera power-up race at some boots (trackingservice "Timeout: (power: SLEEP) => (power: STANDBY)"): read
  q1-hangwatch's stacks in pstore at the next such boot.

## Steam and the Frame's features

- Pairing Touch controllers from Steam's "Add controllers" page (docs/controller-pairing.md): the page shows the
  Frame's controllers; the real pairing call is not wired (never without the user's go).
- The quick menu's frame rate limiter: untested, no game runs on the headset itself yet.

## Power

- The sleep animation shows inside the dashboard panel instead of full screen.
- Real sleep (suspend to RAM, opt-in): on resume Meta's tracking is lost, no sound, the proximity sensor wakes it
  while worn, the fan and power LED stay on.
- Restart and shut down from Steam once the OS is flashed (booted by `fastboot boot`, a restart goes to Android; a
  power-off on USB likely starts charger mode). Then drop the sshd `pam_systemd` workaround (device/holo-perf.sh).
- Charging while off: done on branch `charger-mode` (1ffaf00: the initramfs runs Meta's charger in charger mode),
  not merged; merge and test once SteamOS is flashed.

## Hardware

- Bluetooth, in depth: keyboard and mouse, A2DP, Steam's and Plasma's settings, the chip's power from Plasma's toggle.

## Installer

- A whole install from the defaults, then on a fresh install: tracking, controllers, the Frame setup's Wi-Fi with no
  network at first, Steam's login, quest1-vrsession's "HMD not found".
- The `prebuilt` branch (installer/sources.json): built locally 2026-11-29, to be pushed by the user.
- Updates (user, 2026-11-17): Steam's client updates itself; SteamOS and SteamVR only through this project, never
  deleting the user's data, and keeping our changes.
- The install system's power LED: blink white <-> purple while it builds.

## Later

- Light overclocks within what other MSM8998 devices run stable.
- x86 games (FEX, Proton), very low priority (Ruby games: quest2-steamos's `_isatty` fix, credit it).
- Other controllers (Windows Mixed Reality, Quest 2), Quest 3 controllers once TouchPlus-on-Quest-1 is finished.
- Hand tracking extras: lower latency (trackingservice's future poses, a higher frequency), Skeletal Input read back by
  an app, Test Controller with hands crashing vrcompositor (a second HMD window), the "multimodal" toggle.
- Dual boot with a boot selector (very low priority).
- Valve's Steam Frame kernel (7.2) instead of Meta's 4.4 once the port is stable (issue #5, the overpressure
  organization): KGSL as a module first.
