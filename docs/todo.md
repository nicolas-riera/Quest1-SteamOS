# To do

Only what is left to do, roughly by priority. Done work leaves this list: it is described in the other docs
(`docs/*.md`) and in the commit log. The measurement history of the items below, as it stood on 2026-12-05, is in
each area's page, in its "Notes moved from the to-do list (2026-12-05)" section.

Priority (user, 2026-11-18): Steam Link VR first (it is what this headset can do really well), then the tracking,
then the stability; the rest after.

## Worn checks

Changes made and checked on the table, waiting for someone to wear the headset:

- The stream composited by Monado (docs/streaming.md "The picture composited by Monado"): a game with the dashboard
  closed and the dashboard open over a stream. The PC's keyed picture over the room view (69-72 fps): checked worn,
  no lag (user, 2026-12-05).
- The proximity sensor's 1.5 s debounce: no black flash from a bouncing sensor while worn (docs/streaming.md item 16).
- The VR keyboard in Steam's own pages (issue #6, docs/frame-features.md): the library's search field and another
  text field; then answer the issue.
- SteamVR's render resolution (docs/frame-mode.md): no custom resolution offered, games as sharp as before.
- The dark blue while Meta's tracking is stopped: its colour against Meta's, and whether a fade back is wanted.
- The first passthrough activation after a SteamVR start (the pipeline cache): no lag; and the room view turned on
  (fresh frames at once since bb278e3): no black flash or second fade.
- A put-on during a stream (72 fps kept with the panels off since e17c0f1), and the stream's width slider (fixed
  2026-12-02).
- Hand tracking, sections 11-14 of docs/hand-tracking.md: the little finger's bend, a held object in each hand, the
  laser's start and aim, the wrist's lag, the switch (no back and forth, back to the controllers on a press), the
  hands' frame rate, the floating button, a double pinch on Menu/Oculus.
- Frame mode (docs/frame-mode.md): the library's compatibility ratings, Steam's System and update pages.
- The quick menu's Performance tab: the manual GPU clock and the performance overlay's levels (`q1-perfhud`).
- q1apps: a closed app's tab goes, the next app's comes with its own name and icon (docs/desktop.md).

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
- Stalls of 1-10 s worn (2026-11-30, 2026-12-02: the received datagrams fall to a sixth with no socket drop, then
  vrlink's reset loop). The Wi-Fi's interrupts are on CPU 7 since 2026-11-30; what makes the dips is not found.
  Count them in a long Wi-Fi-only session (30+ min, the PC's "Bad link event: d=" over 300 ms).
- The audio a little behind in Steam Link VR, and the microphone's latency (user, 2026-12-05: "still a bit of mic
  latency, but better"). Measured 2026-11-30: 107-167 ms round trip, no clock drift on the headset. Left: whether it
  creeps up over hours (the PC's clock), and the speakers' delay against the picture.
- Microphone crackle (user, 2026-12-02, worn, ~40 min of games). Not reproduced on the table: catch it worn
  (record "Steam Link Microphone" on the PC, `pw-top` errors on the headset), then A/B the echo canceller.
- Fingers in PC games (user, 2026-12-05: "still no finger tracking in streaming"). The arm64 vrlink client has no
  hand path (docs/hand-tracking.md section 6). Cheaper first step: Meta's finger curls sent as the Frame
  controller's `capsense/grip|trigger|ring|pinky` inputs, so the PC's controller skeleton curls the fingers; the
  full path is the hand message of Valve's Android client (driver_vrlink.dll's `SVLHandTrackingDriver`), to reverse
  and send from src/v4l2shim/quest1_vrlink.c.
- The PC's keyboard closes at once in VRChat over Steam Link VR (user, 2026-12-05; seen with this headset only,
  likely SteamVR's): find whether the headset's dashboard or vrlink closes it.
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
- The controllers' battery levels reach the PC (2026-11-29, an OpenVR probe on the PC): ask the user where they
  looked.
- Steam Link 2D: a gamepad connected to the headset itself, untested.
- Hardware video decoding system-wide: GStreamer's v4l2 decoders (CAPTURE set up after SOURCE_CHANGE) and Chromium
  (VA-API only in Arch's build).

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
- Controllers: one woken up late must still connect; after a real tracking loss the headset keeps its last position.
- The floor's direction seen adjusting at a put-on (user, 2026-11-12).
- vrcompositor's overlay bug (Valve's: a shared image released while still referenced, 2.19.3): q1apps parks closed
  apps' overlays instead (docs/desktop.md); Steam's own 2D stream overlay can still abort vrcompositor at a start or
  close. Find what vrcompositor imports then (the fd from 0x2cd2d0) and why the blob refuses it.
- A closed app's window: SteamVR's floating frame (its buttons and resize handle) stays after the app closes (user,
  2026-12-05, again the same afternoon with VLC; a transparent texture did not hide it). The frame is the dashboard's
  (SteamVR's `dashboard/chunk~8012d0c89.js`: frames with a state, `desktopWindowFrames`, undocked frames,
  `onFrameDockLocationRequest`; Steam's `valve.steam.gamepadui.frame.menu.*` overlays are its controls) and lives as
  long as its overlay: q1apps parks a closed app's overlay instead of destroying it (vrcompositor's crash, docs/desktop.md).
  Next: on parking, dock the frame back (the request the dashboard's own dock button sends) or find what ends a frame
  whose overlay is hidden.
- After `quest1-apps` restarts, SteamVR's dashboard bar is missing until SteamVR restarts (its unit's cgroup holds
  vrdashboard's processes).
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
- Code layout: `quest1_wsi_x11.c`, the driver's `driver_quest1.cpp` and `controllers.cpp`, Monado's
  `comp_window_mdp.c` still long single files.
- Slim the install: drop what this headset never uses (other controllers' render models).

## Display

- 90 Hz mode on panels known to take it (docs/direct-scanout.md: Samsung's does, AUO's stays at 72).
- The spectator view's black edges tremble: measure vrcompositor's render pose against Monado's display pose.
- `ComputeInverseDistortion` returns identity while direct scanout distorts.

## Passthrough

- Passthrough sometimes goes black and comes back with its fade-in (2026-11-10, CPU saturated): catch it with
  `PT_DUMP=1`.
- Camera power-up race at some boots (trackingservice "Timeout: (power: SLEEP) => (power: STANDBY)"): read
  q1-hangwatch's stacks in pstore at the next such boot.

## Steam and the Frame's features

- Pairing Touch controllers from Steam's "Add controllers" page (docs/controller-pairing.md): the page shows the
  Frame's controllers; the real pairing call is not wired (never without the user's go).
- SteamVR's playspace setup: wrong controller models, runs poorly.
- Steam's first-run setup on a fresh install (installer/README.md): Steam's own update, the reboot, the login.
- A frame rate limiter in the quick menu (gamescope's atoms outside VR; the Playtime profile in VR).
- More settings in our quick menu tab (src/q1qam) if wanted.

## Power

- The sleep animation shows inside the dashboard panel instead of full screen.
- Real sleep (suspend to RAM, opt-in): on resume Meta's tracking is lost, no sound, the proximity sensor wakes it
  while worn, the fan and power LED stay on.
- Restart and shut down from Steam once the OS is flashed (booted by `fastboot boot`, a restart goes to Android; a
  power-off on USB likely starts charger mode). Then drop the sshd `pam_systemd` workaround (device/holo-perf.sh).
- Charging while off: done on branch `charger-mode` (1ffaf00: the initramfs runs Meta's charger in charger mode),
  not merged; merge and test once SteamOS is flashed.

## Hardware

- Heat after hours of use: thermal zones after a long session, throttling.
- Bluetooth: keyboard and mouse, A2DP, Steam's and Plasma's settings, the chip's power from Plasma's toggle.
- USB OTG: keyboards and other devices (drives work: exFAT, NTFS, ext4, FAT).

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
