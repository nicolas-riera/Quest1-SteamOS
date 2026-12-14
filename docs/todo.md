# To do

Only what is left to do, roughly by priority. Done work leaves this list: it is described in the other docs
(`docs/*.md`) and in the commit log. The measurement history of the items below, as it stood on 2026-12-05, is in
each area's page, in its "Notes moved from the to-do list (2026-12-05)" section.

Priority (user, 2026-11-18): Steam Link VR first (it is what this headset can do really well), then the tracking,
then the stability; the rest after.

## Worn checks

Changes made and checked on the table, waiting for someone to wear the headset:

- YouTube 1080p60 in Chromium (2026-12-05; pick 1080p60 in the quality menu): smooth in the dashboard, also while
  doing something else on the headset.

## Steam Link VR and streaming (first)

- The stream freezing when the game's frame rate is unstable (worn in VRChat, 2026-12-13/14): the gate's cuts and asks
  fixed on 2026-12-14 (user: shorter, still too present), then the PC's sending paced from the headset (gLimitMBPS
  350, docs/streaming.md "The PC's sending paced from the headset": no link pause left in 11 paced runs on the table,
  0 gaps in a steady 10 min run). Worn check pending, in VRChat over Wi-Fi. Left on the table: gaps of 2.2-2.7 s
  where the PC encodes no frame while the link is up, in runs of both builds, cause unknown (catch one with a
  two-way capture of the headset's Wi-Fi). The stream dying when joining a world (2026-12-13) may be the same
  pauses: check at the same time.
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
  back. A network cut still freezes the picture for itself plus the PC's throttle (~0.3 s; vrlink's own recovery
  after it was fixed 2026-12-08): the network gaps are the lever.
- The room view switching itself on and off at each head turn (user, 2026-12-06, worn: it began after the room view
  was toggled during a stream freeze, just as the picture came back; toggling it off during a later freeze stopped
  it, "a state bug"). The headset's vrlink logged "Room view enabled/disabled, telling host" several times a second;
  the driver forces the room view outside the boundary (Prop 2500 ForceRoomViewOutsideChaperone, camera.cpp,
  `QUEST1_CAMERA_FORCE`). Find which state goes out of step while the stream is frozen and fix it in the code.
- The microphone's latency in Steam Link VR (user, 2026-12-05: "still a bit of mic latency, but better"; the sound's
  delay and the crackle are fixed). Measured 2026-11-30: 107-167 ms round trip, no clock drift on the headset.
- Hidden area mesh (2026-12-04): the driver declares none. Worn test first (`tools/headset-dev/q1rings.cpp`: the
  last ring seen whole), then a mesh for vrcompositor's eye passes and Monado's warp. vrlink does not pass it to the PC.
- Latency (docs/streaming.md item 15): decode 12.3 ms, decoded frame to vrlink 7.2, then 30.9 ms to the light
  (2026-11-29). Levers left: vrcompositor's GPU time, the PC side (`driver_vrlink/maxVideoQueueLatencyUs`: ask the
  user). The head's prediction brakes since 2026-11-21: fast turns and stops to judge worn; a deceleration-aware rate
  is left (the controllers' rate is in their own frame since 2026-12-06, docs/controllers-native.md).
- Start of a session: vrcompositor at 22-45 fps for 2-4 s (not seen in two starts on 2026-12-13, panels on, 71.3-71.9
  fps from the first picture: check it worn in a heavy game); left the 10-bit references made at the first sequence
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
- Steam Link 2D, decoder stalls (docs/streaming.md, "how the client decodes, and how a stall ends the stream"): the
  client resets its decoder after one 30 ms wait without a frame, again and again while frames stay late, then gives
  up on hardware decoding and the session ends. Left: the lag while the headset's dashboard is open (vrcompositor at
  51-64 fps instead of 72, and more frames over 30 ms; measured, cause not found), realtime priority and the turbo
  clock for this client's decoder (display order kept: decode order broke the picture), and the 270x1080
  capture-size change (twice on 2026-12-12, the firmware's system error; not reproduced; the change tried answers
  `SOURCE_CHANGE`, which this client never takes).
- Hardware video decoding system-wide: GStreamer's v4l2 decoders (CAPTURE set up after SOURCE_CHANGE). Chromium
  (Flatpak) decodes H.264 on venus since 2026-12-05 (docs/desktop.md, "Chromium: the GPU and hardware video"); left
  there: VP9 in the VA driver (hidden frames) for YouTube's 4K, and other VA-API clients untried.

## Tracking and stability

- Whole-system freezes under memory pressure: the cause found on 2026-12-12 was holo.img's loop device waiting on
  its own journal from reclaim (fixed in the kernel, docs/performance.md, "the freezes were holo.img's loop device").
  The earlier ones (2026-12-05 desktop mode, System Monitor and the passthrough; 2026-12-08 Open Brush with Steam
  downloading) had no capture and may have been the same. Keep the serial capture (kernel log, a line of counters a
  second, blocked tasks' stacks) during heavy tests, and close this item after a few weeks of use without a freeze.
  The user wants such loads to hold without apps being killed: with five YouTube tabs, q1-memguard still ends one or
  two of Chromium's processes.
- vrcompositor crashed at 2 of ~12 Steam restarts on 2026-12-12 (12:03 and 15:13; SteamVR's unit restarted it in
  15 s and the stream came back). Both cores (`/var/lib/q1-cores`, read there) are in the same place: a frame's
  fence has signalled and vrcompositor runs the deletions it had deferred to it (vulkanrenderer.cpp, near
  "vkGetFenceStatus"), here a `CSharedResourceBaseLinux` whose `CSharedResourceData` (a semaphore-only resource
  that vrcompositor itself made, key pid 2894) is disposed: vkDestroyImage/Buffer/Semaphore, vkFreeMemory, then the
  GL names. At 12:03 the driver crashed destroying the semaphore; at 15:13 the GL semaphore field held -1 (Valve's
  constructor zeroes it and vrcompositor never makes GL objects), so it loaded the GL functions (the two ASSERTs
  `pGetUnsignedBytevEXT != nullptr`, no GL context) and called a null `glDeleteSemaphoresEXT`. The data had already
  been freed and its memory reused: a double release in vrcompositor as Steam's resources go away, a Valve bug. Our
  layer's DestroySemaphore passes the call through. Likely the dashboard slot bug below (a texture released twice
  frees its shared image early), set off earlier that day: 2026-12-13, Steam makes and destroys no dashboard overlay
  of its own at a start or a clean stop (overlay lists every 2 s against vrcompositor's disconnect log: all its
  `valve.steam.gamepadui.*` overlays go at the disconnect), and a vrcompositor with no destroy behind it went through
  8 Steam restarts of 8 and ~30 steamwebhelper crashes without a crash. If one comes back, look for a destroy before it
  in that vrcompositor's life.
  Two more on 2026-12-12 during 2D streams, with no core (Steam's breakpad took them: `/tmp/dumps`, read on the
  headset with a minidump reader): 17:19, as the stream client died; 17:45, 30 s after the dashboard was opened
  with a simulated system button over the stream, a virtual call on an object whose vtable pointer is 0 (freed:
  `vrcompositor+0x2d5718`, called from `+0x2df0bc` in a resource import function that logs "Failed to create vulkan
  semaphore"). The same family: an object of the compositor's shared resources used after it went. 19:14, the same
  again as a 2D stream ended: the client crashed first as it closed (vrclient.so, address 0xc), then vrcompositor
  (a call to address 0 from `+0x2d1b94`); it died and SteamVR restarted (`TZ` set, below). The 2D stream ones are the
  dashboard slot bug below, avoided since in the stream client.
  On 2026-12-12 at 18:07:35, as a 2D stream session ended, vrcompositor did not crash but hung (the picture froze, its
  render loop stopped, new clients timed out on its pipe after 8 s: "openvr not available"). The journal has glibc's
  "corrupted size vs. prev_size in fastbins": a `free()` in vrcompositor's own code (an `fclose` in the function that
  reads `/proc/self/status` and `/etc/os-release`, under its ipcposix.cpp robust-mutex code) found the heap already
  corrupted. glibc aborts with that arena's lock held; Steam's crash handler (`crashhandler.so`) catches the signal
  and calls `localtime()`, which with `TZ` unset does a `free` + `strdup` on every call (glibc's tzset), so the thread
  waits on the arena lock it holds itself, while holding `tzset_lock`. Every thread that then stamps a log line (the
  main thread, Valve's ThreadWatchdog) waits on `tzset_lock`, and the main thread holds the lock the render thread
  needs. Read without attaching: the futex address in `/proc/PID/task/TID/syscall`, the lock words and the stack
  scanned for return addresses through `/proc/PID/mem`. The heap was corrupted by the dashboard slot bug below (the
  process had run since 17:46, and one 2D stream from 17:58 ended at 18:07). The hang has a fix since: `TZ` is set for
  every service (device/holo-perf.sh), so `localtime()` no longer allocates (1000 calls: 1000 stats of
  /etc/localtime before, none after) and the crash handler should get to the end and let the process die and restart.
  Not yet seen on a real corruption.
- Steam's client crashes now and then ~40 s after boot (`threaded-ml`, 2026-12-09 and 2026-12-12, 14:29:56, as
  SteamVR's apps came up): Valve's `libaudio.so`, `PulseSinkInputCallback` (audiosink_pulse.cpp) files a new
  sink-input, then walks its map of sinks and reads a node index of 0x4c400000, most likely the map changed by another
  thread at the same moment. A Valve race on audio streams appearing while Steam starts. It restarts itself, and
  each Steam restart risks the vrcompositor crash above.
- Tracking freezes worn (2026-11-30): the sensors HAL's `SBEventHandler` takes up to 670 ms on an IMU packet, the
  SyncBoss FIFO overflows and the tracker stops. See whether they still come since the Wi-Fi's interrupts left CPU 0.
- Meta's tracking in standby: the cameras stop, the controllers' tracking does not (CtrlTracking 31 %, IOTmotion
  19 %). Find the management client's sleep call (libsyncboss `syncboss_input_sleep`) for ovrstub or quest1-standby.
- The room after a new map (docs/boundary.md "A new map, made walking the room"): a boot with the headset moved
  elsewhere; the 5.4 degrees of yaw across a reboot. Map state worn: the chaperone hidden while relocalizing,
  `collisionBounds` alpha live, BAD_WINDOW/BAD_COUNT and kBadHideS tuned.
- Controllers: one woken up late must still connect; after a real tracking loss the headset keeps its last position.
- The floor's direction seen adjusting at a put-on (user, 2026-11-12).
- vrcompositor 2.19.3 frees a texture twice when a client destroys a dashboard overlay the dashboard has drawn
  (found 2026-12-12, docs/streaming.md "The crash at a stream's end"): a dashboard slot keeps a pointer that the next
  use of that slot releases again. Avoided where we can: Steam's stream client (its `libopenvr_api.so` leaves its
  dashboard overlay to its exit, which SteamVR destroys cleanly) and q1apps (parks closed apps' overlays while
  others are open, exits once none is left). Left:
  - a vrcompositor that went through one such destroy keeps the stale pointer until it restarts;
  - q1apps still parks a closed app's overlay while other apps are open, so SteamVR keeps it (hidden). The user's
    cleaner way, a helper process per app that owns its overlay and exits with the app, works only if the helper also
    gives the textures (2026-12-13, docs/desktop.md: a disconnect crashes vrcompositor as a destroy does when another
    living process gave the overlay's texture): a Vulkan device per app, ~27 MB resident and ~12 MB of GPU memory
    each. The user's call; or a texture path without Vulkan in the helper (OpenVR's dma-buf textures, untried here).
- Theater mode: vrcompositor's transfer ring is taken round by the layer (`quest1_ringwrap.c`, docs/desktop.md):
  remove it once SteamVR's own ring stops asserting (check after each SteamVR update).
- A GPU page fault in a Steam process at each SteamVR stop (~4 s after `quest1-frame stop`, an address in no live
  buffer): harmless so far.
- The telemetry HAL's busy loop (2026-11-11): restart ovrstub on a test boot; if the HAL loops, make its unit
  `PartOf=android-ovrstub.service`.
- Audio: a click at each Steam start (docs/audio.md).
- Microphone echo at 100 % speaker volume (docs/audio.md, 2026-12-13): WebRTC removes 5-10 dB of an echo as loud as
  the voice, mostly not linear. A residual echo suppressor fed with the speakers' signal (our filter), or the ADSP's
  echo cancelling with Meta's calibration as on Horizon OS. The voice must stay clear (docs/audio.md 2026-12-08).
- Code review of 2026-12-12 (docs/steamvr-port.md section 10), left open on a rare path: in the v4l2 shim, a decoder
  or encoder entry whose fd was closed behind the shim (a raw system call) is left allocated with its thread and
  buffers (on purpose: another thread may be in its close, and freeing it once froze the headset; a fix needs a
  reference count on the entries).

## Performance

- Steam's VR UI (user, 2026-12-02: twice as fast, as instant as possible, no visual concession). Leads left
  (docs/performance.md, docs/steam-gpu.md): the page's readback and the browser's copy into llvmpipe (Steam's browser
  process on ANGLE works but brought GPU page faults: find them); the 1920x1080 pass of each page frame in the GPU
  process; the top bar's blur(100px); Valve's `:root:has(...)` accent rules rewritten once in sp.css; clicks spending
  1.5-2.3 s of CPU in Valve's JS. Steam's "Low Performance Mode" and "Reduce motion": the user's call.
- GPU per frame during a stream (docs/performance.md, docs/streaming.md): the dashboard's curved panels (1.15 ms),
  the controllers' cost worn (~2 ms), sRGB conversions in hardware.
- Memory: Steam's UI renderer holds ~100 MB of live JS heap (not garbage: a forced GC gave 13-20 MB back).
- Passthrough: q1-ptprovider takes 32-33 % of a core while the room view shows; depth artifacts at object edges
  (snap the mesh across a depth step); the top cameras' part mapped at 3 m; Meta's route to depth (the Venus
  encoder's motion vectors).
- The camera test in SteamVR's settings: the dashboard panel lags while it runs.
- Slim the install: drop what this headset never uses (other controllers' render models).

## Display

- 90 Hz mode on panels known to take it (docs/direct-scanout.md: Samsung's does, AUO's stays at 72).
- `ComputeInverseDistortion` returns identity while direct scanout distorts.

## Passthrough

- The black second when the passthrough turns on (fixed on 2026-12-13 for the first activation after a restart,
  docs/passthrough.md): check worn, and after ~1 min off without a restart (not reproduced on the table; if it comes
  back, log the record states with `tools/headset-dev/recstate.py`).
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
- The `prebuilt` branch (installer/sources.json): last built from cfb7ece (2026-12-09), pushed by the user. Rebuild
  it (`tools/publish-prebuilt.sh`): its boot image lacks the kernel's lazy rings' trim and the loop worker fix (the
  freezes), and 16 commits of the layer, driver and shim came since (the stream client's own `libopenvr_api.so`).
- Updates (user, 2026-11-17): Steam's client updates itself; SteamOS and SteamVR only through this project, never
  deleting the user's data, and keeping our changes.
- The install system's power LED: blink white <-> purple while it builds.

## Later

- Light overclocks within what other MSM8998 devices run stable.
- x86 games (FEX, Proton), very low priority (Ruby games: quest2-steamos's `_isatty` fix, credit it).
- Other controllers (Windows Mixed Reality, Quest 2), Quest 3 controllers once TouchPlus-on-Quest-1 is finished.
- Hand tracking extras: lower latency (the samples are 56 ms old at best, the engine's own time: trackingservice's
  future poses, a higher frequency), the wrist that drifts with the engine while only the fingers move (not
  filterable without lag, docs/hand-tracking.md), Skeletal Input read back by
  an app, Test Controller with hands crashing vrcompositor (a second HMD window), the "multimodal" toggle.
- Dual boot with a boot selector (very low priority).
- Valve's Steam Frame kernel (7.2) instead of Meta's 4.4 once the port is stable (issue #5, the overpressure
  organization): KGSL as a module first.

## Other

- Anti black smearing (user, 2026-12-12): the OLED panels smear dark areas when the head moves (the pixels are slow
  to turn on from full black). Lift the black level just enough to hide it (the panel colour correction, PCC, or
  Monado's warp), measured against the loss of contrast.
