# Windows Mixed Reality controllers (issue #76)

Goal: WMR motion controllers paired to the headset's Bluetooth, shown in SteamVR with their own render models and
animations, tracked like on a WMR headset (the LEDs seen by the Quest's cameras), next to the Touch controllers and
cheap in CPU. Three models: Microsoft's reference design (USB id 045E:065B: Acer, Dell, HP G1, Lenovo...), Samsung
Odyssey (065D) and HP Reverb G2 (066A). The reference one is the only one at hand (2026-12-18); the other two are
written from Monado's code and are untested.

## Pieces

- `src/q1wmr/q1wmrd.cpp` (`q1-wmr.service`, `device/holo-wmr.sh`): finds the controllers in `/sys/class/hidraw`
  (Bluetooth bus, Microsoft vendor, the three product ids, the hand from the HID name), reads each one's
  configuration, turns its reports on, fuses its IMU and writes `/dev/shm/quest1-wmr` (`q1wmr_shm.h`). One thread per
  controller. It also marks the paired controllers Trusted in BlueZ (below).
- `src/q1wmr/q1wmr_proto.h`, `q1wmr_config.h`: the protocol, the calibration, the fusion; `test_q1wmr.cpp`.
- `src/steamvr-quest1/wmr.cpp`: the controllers in SteamVR. Each one is added the first time q1wmrd shows it
  connected (`QUEST1-WMR-Left` / `-Right`): `holographic_controller` for the reference and Odyssey models (SteamVR's
  type for WMR controllers, which games have bindings for), `hpmotioncontroller` for the G2; input profiles
  `quest1_wmr_profile.json` / `quest1_wmr_g2_profile.json`, render models `quest1_wmr_<kind>_<hand>`.
  - Pose (since 2026-12-20): our own tracker (below, "Our own tracker"): `wmr_blobs.h`, `wmr_optical.h`, `wmr_fusion.h`,
    `wmr_track.h`, `test_wmr_track.cpp`. `wmr_pose.h` puts the grip (the model's origin) on the body it gives: Monado's
    per-model aim and grip offsets (thaytan's branch; the reference controller's P_aim_grip is the inverse of the
    immersive-web model's POINTING_POSE), from the centre of the LED ring. `test_wmr_pose.cpp`.
  - The Touch controllers' hands mode (`wmr_mode.h`, `test_wmr_mode.cpp`): while a WMR controller is connected the
    automatic switch to the tracked hands does not happen, and with either switch (automatic or manual) a WMR
    controller that connects brings the controllers back. User, 2026-12-18: with the Touch controllers off, the hands
    mode came on and a tracked hand was drawn on the WMR controller; then, with the manual switch (the setting on the
    headset), the hands came on while the WMR controller was away a moment and stayed after it was back.
    The switch to the hands when no controller is left (once per loss) is re-armed by a connected WMR controller too:
    with the Touch controllers off, turning the WMR controller off did not bring the hands once that switch had been
    used (user, 2026-12-18). Checked in the log: the WMR controller away during a q1wmrd restart, hands at 18:58:01,
    back to the controllers 5 s later when it reconnected ("a WMR controller connected"); then twice in a row (19:29
    and 19:30, both WMR controllers away during bluetoothd restarts): hands, controllers, hands again, controllers.
  - The shared memory is mapped again when q1wmrd restarts (`q1wmr_shm_map.h`): q1wmrd makes a new file at each start
    (renamed over the old one), and the driver, which kept the old mapping, lost the controllers until SteamVR restarted
    (2026-12-18). While nothing in it is live, the driver checks every 2 s whether the path names another file (device
    and inode); measured: the right controller back in SteamVR 6 s after `systemctl restart q1-wmr`.
- `src/steamvr-quest1/mkwmrmodel.py`: the render models (below); `tests/test_mkwmrmodel.py`.
- `src/q1track/q1wmrhal.c` (`libq1wmrhal.so`, preloaded into Meta's sensors HAL): the CONTROLLER frames exposed for the WMR
  LEDs while a WMR controller is awake, and the Touch controller of our own that it is for Meta's tracking ("A Touch controller of our
  own for Meta's tracking", below); `test_q1wmrhal.c`, `tests/test_vtouch_hal.py`.
- `src/steamvr-quest1/wmr_leds.h`: the LEDs' brightness from what the cameras see (below); `test_wmr_leds.cpp`.
- `tools/headset-dev/wmr_sandbox.cpp`: wmr.cpp as it is between a simulated SteamVR, q1wmrd and camtap, on the PC.
- The order of the tracking sections below is that of the work: our first tracker (2026-12-18 to 19, removed), Meta's
  (2026-12-19 to 20, removed), then the one in use, "Our own tracker".

## The protocol (from Monado's drivers/wmr, BSL-1.0; checked 2026-12-18 on a reference controller)

- BlueZ connects a paired controller as a classic Bluetooth HID device (HID service 0x1124), exposed as hidraw through
  uhid. Pairing: hold the button under the battery cover until the LEDs blink, then pair from Steam's Bluetooth page.
- Paired from Steam's page, the controller was paired and bonded but not Trusted; turned on, it lit up and vibrated
  and the headset still showed it not connected (bluetoothd: "connect ... Host is down", no HID device). Once marked
  Trusted it connected at its next start. q1wmrd marks paired WMR controllers Trusted itself (`bluetoothctl trust`,
  checked from BlueZ's store `/var/lib/bluetooth/<adapter>/<device>/info` every 5 s).
- Right after pairing, BlueZ's read of the controller's service records (981 bytes, more than its default SDP MTU)
  stopped half-way: the controller never sent the second part, and only worked once turned off and on. bluetoothd now
  asks for a large SDP MTU (`src/btsdpmtu`, docs/bluetooth.md "SDP and the WMR controllers"): the records come in one
  answer and the controller works right after pairing (2026-12-18).
- Firmware commands (64-byte output report `06 cmd block addr32`, 78-byte answers): blocks 0 (firmware info), 2 (the
  configuration: JSON XOR-ed with a 1 KB key), 3 (serial number). **Asking for a block that does not exist makes the
  controller restart** (it dropped its connection each time, 2026-12-18): only these three are read.
- The configuration: the IMU calibration (accelerometer and gyroscope: mixing matrix, bias, the sensor's rotation in
  the controller) and the LEDs (32 on the reference controller: position and normal). 7124 bytes, read in 4.1 s over
  Bluetooth; cached in `/var/lib/q1wmr` under a hash of the serial number (local only).
- Input report 0x01 (44 bytes): buttons, 12-bit stick, trigger, trackpad (G2: analog grip and A/B), one accelerometer
  and one gyroscope sample, a 100 ns timestamp. ~115 reports a second measured (Monado's comments say ~70).
  - Byte 7 is the HID usage Battery Strength (page 6, usage 0x20, 0..255, in the report descriptor). It sags while the
    controller works (189 at rest, 156 after 20 s of use): the driver smooths it over ~1 minute for SteamVR's battery.
  - The stick rests off centre (0.04, 0.14): a round dead zone of 0.2.
  - Trackpad x and y are 0..0x64 (0xff when not touched), y growing upwards: a finger held at the top edge read 0x64
    (2026-12-18; the first version negated y and the 3D model's pad tilted the wrong way, found by the user).
- Haptics: report 0x04 is a standard HID haptic controller (descriptor read 2026-12-18). Its feature report lists one
  waveform, ordinal 3 = 0x1004 Buzz Continuous; output {0x04, 3, intensity 0..100} starts it, {0x04, 2, 0} (Stop) ends
  it. A 0.3 s buzz at 60 % was felt by the user. driver_quest1 passes SteamVR's vibration events to q1wmrd through the
  shared memory (amplitude, duration, a counter; 20 ms at least so short pulses are felt), q1wmrd times the stop.
- No 3D model in the controller: neither its protocol nor Microsoft's `MotionControllerHid.dll` has a model command
  (strings read 2026-12-18; Windows gets the models elsewhere).

## The IMU frame (measured 2026-12-18)

The configuration's `Rt.Rotation` (row-major) must be used transposed: calibrated = F * transpose(R) * (M * raw + bias),
F the WMR-to-OpenXR flip (y and z negated). Held still pointing forward, up and down, gravity in the controller's
frame came out as (0.08, 0.96, 0.26), (0.25, 0.38, -0.89) and (0.07, 0.22, 0.98): the controller's -z is where it
points and its +y is up when held level, as OpenXR's aim pose. With R itself the frame was about 90 degrees off about x.

Orientation: Mahony's filter (gyroscope integrated, tilt pulled towards gravity while the accelerometer reads about
1 g, a gyroscope bias learnt on the tilt axes). Yaw drifts: the IMU alone does not see it (optical tracking, later).
At rest the remaining rotation rate read 0.02 to 0.04 rad/s.

## Render models

The immersive-web WebXR input profiles (`@webxr-input-profiles/assets`, MIT licence) have all three controllers, left
and right (`microsoft-mixed-reality`, `samsung-odyssey`, `hp-mixed-reality`), as glTF with the moving parts' min/max
nodes (trigger, grip, menu, home, stick, trackpad, A/B). The user compared them with SteamVR's WMR models: close, to
be shown matt (SteamVR's own are) and animated the same way.

Colour: their base colour is near black for the plastic (mean 0 of 255 on the reference model, 33 on the G2's); the
grey comes from physically based lighting, which SteamVR's render models do not do, so the first conversion showed
black controllers (user, 2026-12-18). SteamVR's own WMR models use a baked texture whose plastic is 32-63 of 255 (95 %
of it). `mkwmrmodel.py` bakes max(base colour, 52 x ambient occlusion) and draws the emissive map (the LEDs, small
white dots) over it: 96 % of the reference texture is then in 32-63, as SteamVR's.

`mkwmrmodel.py` converts them (tools/build-native.sh downloads the 9 files pinned in `wmr-models.txt`): one OBJ per
part, the base colour texture, and SteamVR's "motion" for each moving part, from the profile's min/max nodes:
trigger and grip "rotate" (pivot, axis, angle: 20 and 8 degrees on the reference controller, 14 and 14 on the G2),
the Windows, menu and A/B/X/Y buttons "translate" (0.2 to 0.55 mm), the stick "joystick" and the pad "trackpad".
SteamVR's joystick motion (read from its oculus_quest2 models) turns the stick about its frame's z for x and about its
x for y, from +20 degrees at -1 to -20 at +1; the frame is found from the glTF's two turns (the shaft leans 35 degrees
forward on the reference and G2 sticks, 26 on the Odyssey's). The pad tilts 7 degrees where it is pressed, as SteamVR's
WMR trackpads. The G2's file names its parts differently (SELECT, GRASP, PRESSED.003...); its TRACKING_MESH is the
ring and stays in the body. 2026-12-18: SteamVR loads the reference model and its 7 parts (vrserver log); how it
looks and moves is the user's check.

## Optical tracking (the first tracker, removed 2026-12-19)

The cameras (2026-12-18, measured on the headset): in Meta's default camera mode the four cameras take HEADSET frames
(the SLAM exposure: 14 ms at gain 15 in a dim room) and CONTROLLER frames (the Touch controllers' LED exposure: 40 us
at gain 3), each 30 times a second, a CONTROLLER frame half-way between two HEADSET frames. The CONTROLLER frames are
black but for the lamps of the room (one small blob per camera here): a LED that flashes during that exposure stands
out alone. In hands mode the cameras take HAND frames instead and there are no CONTROLLER frames (docs/hand-tracking.md:
the WMR controllers then have no optical tracking, as the Touch controllers). After a restart of Meta's stack with the
panels off there are no frames at all until the panels light up.

camtap copies them (`src/camtap/camtap.c`, `camtap_pick.h`, `test_camtap_pick.c`): the HEADSET frame sets into the
passthrough's ring as before, the CONTROLLER ones into `/dev/shm/quest1-ctlcams` (same layout, `quest1_camera_ring.h`),
each only while a reader touches the ring's `.want` file.

The pose from the blobs (`src/steamvr-quest1/wmr_optical.h`, `test_wmr_optical.cpp`), in SteamVR's raw tracking space:
the blobs' pixels are turned into rays (the Fisheye62 model inverted: the tangential part by fixed point, the angle by
bisection; Newton strayed past ~70 degrees off axis), put in the world with the head pose at the frame's capture.
- Acquisition, with nothing but the IMU's tilt: two blobs of one camera and two LEDs less than 6 cm apart. The LEDs'
  offset must lie in the plane of the two rays, one equation in the heading (two solutions); the depths follow. Each
  candidate is scored by the LEDs it explains within 3 px in every camera; the 6 best are refined.
- Tracking, from the IMU's orientation and the last position: the shifts that put one predicted LED on a blob within
  8 px are scored the same way, the best refined.
- Refinement: Gauss-Newton on the angles between the LEDs' rays and the blobs' (in pixels), the IMU's tilt as a soft
  constraint; matched again at 8, 4, then 2 px. A pose counts when it explains 5 LEDs or more, 60 % of those facing a
  camera by more than ~60 degrees, at 1 px RMS or better. The radius matters: LEDs 1-2 cm apart are ~5 px apart at
  50 cm, and with 6-9 px a pose one LED off explained as much as the right one (first synthetic runs: 18 wrong of 60).
- Synthetic check (32 LEDs on an irregular ring of Monado's sizes, the Quest's four cameras roughly, 0.35 px noise, 10 %
  of the LEDs missing, two lamps per camera, the heading unknown): 60 poses of 60 found, the worst 4 mm and 1.4 degrees
  off, none wrong; tracked 59-60 of 60 after a 1 cm, 3 degree step. Time: acquisition up to 25 ms on the PC, 96 ms on
  the headset (a worker's job, while a controller is lost); tracking is a few hundred projections. A regular ring would
  be ambiguous (the same picture turned about its axis); the real constellations are irregular.

The chain (2026-12-18, first worn test the same evening):
- q1wmrd (`q1wmr_ledsync.h`) publishes each controller's LEDs in the shared memory (version 3: body frame, OpenXR
  axes). While driver_quest1 sets the controller's `led_pulse`, it follows the CONTROLLER frame sets' capture times
  in camtap's ring and, for each, sends the controller a LED control packet (report 0x03, Monado thaytan's format) for
  the next exposure at least 10 ms ahead, in the controller's clock: the smallest delay between a report's sample time
  and its arrival over the last second is taken for the Bluetooth link's. Plus Monado's keepalive (report 0x05) every
  125 ms.
- The phase (`kLedPhaseNs`), measured with `tools/headset-dev/wmr_ledsweep.cpp` (it sends the packets itself and counts
  the bright pixels per 0.5 ms step over 33 ms; reference controller, pulse 399): the LEDs showed when the time sent
  was the exposure's minus 14.7 to 12.7 ms (~1,800 bright pixels against 300-500 elsewhere: the room's lamps), and a
  fainter second flash 11 ms later (Windows' cameras take two CONTROLLER frames 11 ms apart). Monado's value, a third
  of a 90 Hz frame early (-3.7 ms), showed nothing. -13.6 ms is used. At a fixed phase the LEDs' brightness still
  wandered slowly (200 to 2,600 bright pixels over minutes): the clock estimate drifts.
- driver_quest1 (`wmr.cpp`, thread "quest1 wmropt"): while a WMR controller is connected it asks camtap for the
  CONTROLLER frames, finds the blobs (threshold 64, 8 dark pixels at a time), puts their rays in the world with the
  head pose at the capture (`LocateRawAt`, as the passthrough), takes each controller's IMU orientation nearest the
  capture, and runs `wmr_track.h`: tracked hands first, one search per frame set for a lost one, alternating hands. The
  controller's pose then uses the optical position (carried forward by its velocity, 100 ms at most) and heading
  (taken at once when found, then followed at 10 % per update). Every 30 s a log line: frame sets, blobs, fixes,
  acquisitions, time, and for the tracked frame sets that lost a controller the LEDs explained and expected.
- Tracking accepts less than an acquisition (4 LEDs, 35 % of those expected, 2 px RMS), the pose staying within the
  IMU's tilt and the last heading (150 px per radian): the hand hides LEDs. The best few shifts are each refined.
- Lost (no fix for 0.5 s): the controller stays where it was seen last; found again, the difference fades in 0.1 s.
  It used to jump to the arm model, which looked like the controller vanishing, then followed the arm model's changes;
  the user did not want any arm model (2026-12-18), so it is held still, as Windows does, and a controller never seen
  yet is reported not tracked.
- The LEDs' pulse (1..399) is full while a controller is not found (user, 2026-12-18: as Windows, full brightness when
  the headset does not see them), then lowered while its blobs saturate (mean peak over 235) and raised while they are
  dim (under 150).
- Synthetic sequence (`test_wmr_optical.cpp`): two controllers, the left one's LEDs mirrored, moving for 2 s, each
  IMU with its own heading: found in 60 and 59 frame sets of 60, worst 2 mm and 1.8 degrees of heading.
- First worn test (2026-12-18, user): the position is right while found, but it is lost very easily, and it was
  sometimes taken for one of the Touch controllers (their LEDs flash in the same CONTROLLER frames). Not usable yet.
- Measured on the headset: 6-9 LED blobs per camera in all four; 37 blobs a frame set, 13.7 ms per frame set (the
  searches).

Towards a WMR headset's tracking (2026-12-18, after the first worn test; checked on synthetic data, not yet on the
headset):
- The position filter (`wmr_fusion.h`, `test_wmr_fusion.cpp`): q1wmrd now publishes every IMU sample (shared memory
  version 4: a ring of 32) with its own time, the controller's clock mapped with the link's smallest delay rather than
  the report's arrival (a few ms later, and jittery), and its acceleration without gravity (the 1 g followed at rest).
  The driver runs a Kalman filter per axis (position, velocity, accelerometer bias) on them; each optical fix is taken
  at its capture, 20-40 ms in the past: the filter goes back to the sample before it and runs the later ones again.
  Synthetic swings up to 18 m/s^2, 2 mm of optical noise, 2 degrees of tilt error, the IMU 4 ms late: 4.5 mm RMS off
  (the last fix carried by its velocity, the earlier way: 43.6 mm); 200 ms without a fix in a swing: 17 mm off at the
  end (185 mm without the IMU). The controller is shown from the filter for 300 ms after the last fix, then held. A fix
  more than 6 standard deviations from the filter is refused, unless three in a row agree.
- Tracking from the filter's prediction at the capture, the search radius from its spread (8 to 40 px): synthetic fast
  swings (up to ~13 m/s^2) were found in 90 of 90 frame sets, 66 from the last fix's velocity.
- A search after a loss uses the last fix's heading (the IMU's drifts slowly): only headings within 11 degrees of it,
  plus 1 degree per second since, up to 34 degrees, for 20 s; 2.3 ms instead of 10 on the PC. A search's pose more
  than 3 standard deviations plus 5 cm from where the filter still puts the controller is refused.
- Every pose must agree with the IMU's tilt within 7 degrees (and, tracking, with the heading within 9 degrees): the
  LEDs are on a ring, and the ring turned about its axis by a few LEDs fits nearly as well (synthetic: 94 degrees off,
  19 of 22 LEDs at 0.97 px). A search also needs 70 % of the LEDs facing a camera (was 60 %).
- The Touch controllers: their LEDs flash on the same CONTROLLER exposures, and a search took them for the WMR
  controller (synthetic, same constellation and tilt: 20 times of 20; the user saw it). The driver's Touch update
  gives wmr.cpp each Touch grip Meta's tracking sees; blobs whose ray passes within 15 cm of it are kept out of the
  searches, and out of the tracking unless a tracked WMR controller is near it: 0 of 20.
- The LEDs' phase from the images (`LedPhase`, as Windows' `OpticalSyncProcessor`): q1wmrd sends the flash alternately
  0.3 ms later and earlier (its `led_sent` ring says which, for each exposure); over 16 pairs of frame sets, the
  brighter side moves the phase by up to half the dither. A controller not found for 1 s is searched for with the
  phase 1 to 5 ms either side of the last good one, every other frame set. Synthetic (a ±1 ms window, the phase
  drifting 2 ms in a minute, then jumping 3 ms out of view): found in 100 % of the frame sets, again 0.1 s after the
  jump. The pulse goes no lower than 120 (thaytan's notes: "intensity / pulse length"); 250 since the first recording
  (below).
- Tools: `tools/headset-dev/wmr-record.patch` (test only) records what the tracking sees (blobs, IMU samples, head
  poses, LED timing; no image) while `/tmp/quest1-wmr-record` exists; `wmr_replay.cpp` runs the tracking again on it
  on the PC.

### The first recordings (2026-12-18, evening)

The user, worn, with the tracking above: "still too poor, unusable", and the LEDs seen in the room view changing
brightness a lot, the controller caught at one brightness only. Three recordings (`wmr-record.patch`), replayed on the
PC (`wmr_replay`, which now also gives the statistics by pulse):

- Free motion, 3 min, cameras at 60 Hz: the replay found the left controller in 1387 of 6754 frame sets (the driver
  live: 1397) and the right in 1471 (1494). Of the tracked frame sets lost, most had a fit at about 1 px that
  explained too few of the LEDs it expected (4 of 19 typically: under the 35 % tracking needs), or no blob near the
  prediction at all. Even the frame sets found explained under half the LEDs expected in a third of the cases. Half
  the blobs were saturated, with areas up to 400 px when a controller came close.
- The phase loop walked: a controller back in view after a second away was found first on a frame set of the search,
  and the phase it was found at became the phase. The right one's went to the 8 ms limit, where it was found as
  often as at 0 (353 of 569 frame sets near a fix, against 319 of 464): the flash shows over a wide window, and the
  losses were not the phase. Now a find at a tried phase is checked on the next frame set at the last good one: found
  there too, the controller had only been out of view, and the phase stays (`TestLedPhaseBackInView`: 1000 us moved
  before, 0 now).
- Both controllers held still, the pulse stepped from 30 to 399 every second (`wmr-pulse-sweep.patch`, test only),
  60 Hz: at 40 cm tracked in 2-3 frame sets of 30 at pulse 30, none at 50-70, a third to two thirds at 100-160 (blobs
  of 2.6 px, peak 135), 75-95 % at 250-399 (86-95 % of the LEDs expected explained, blobs of 3.5-5 px even at 399).
  At arm's length, the right one 60-75 % at 250-399; the left one was found in 28 of 863 frame sets: the search
  found no candidate in 731 of them, and the tracking explained 4-7 of the ~40 LEDs it expected in two cameras (not
  understood yet). So brightness is not what loses it: the pulse now stays at 250 or more; the room view's changing
  LEDs were this sweep.
- What made the LEDs flicker (the user saw it in the camera test, and found it was what lost the constellation): the
  flash time. Held still at full pulse, a controller's blobs stepped between about 0, 17, 34 and 68 per frame set, a
  level holding 0.5-1 s; when found at arm's length all four cameras saw it (29 of 34 LEDs), and a frame set later 0-5
  blobs per camera. q1wmrd took the controller's clock from the smallest Bluetooth delay of the last second, and 60 s
  of report arrivals and ticks (read from hidraw on the headset, both controllers) showed that minimum wandering 0 to
  7 ms over the link's from second to second, while the two clocks drifted 0 to 6 us a second only: the flash moved
  by milliseconds once a second against a 40 us exposure. `DeviceClock` now takes the smallest delay over 20 s, the
  drift followed from a minute of 1 s minima, and starts again when the link becomes slower for good. On that capture:
  2.2 ms RMS (up to 8.7-10.3 ms) before, 0.15-0.17 ms (up to 0.3-0.6 ms) now; `TestClockJitter` (two minutes, the
  measured jitter, 40 us/s of drift, the link 5 ms slower after 80 s): 0.08 ms at worst, 6.75 ms with the old one.
- With that clock (worn, 23:08, a minute held still then moving; user: "better, but it still drops"): the right
  controller found in 2503 of 2692 frame sets live (whole stretches of 100 of 100), against 290-470 of 900 per 30 s
  before. The left one in 1154: on every other frame set only while held still, its blobs alternating 16 and 30 per
  frame set. Its phase sat at the edge of the flash's window, and one side of the dither (+-300 us on alternate
  frame sets) fell out of it. The phase loop took only pairs found on both sides, so the strongest sign, a dark side,
  never moved it. A side not found while the controller is in view (found within 0.1 s) now counts as dark
  (`TestLedPhaseEdge`: found in 150 of 300 frame sets before, 300 now).
- Losses of a tracked controller that moved: mostly fits at about 1 px, 2.5 mm from the prediction, refused for
  explaining under 35 % of the LEDs expected (the hand and the ring hide more than the LEDs' normals tell). From a
  prediction sure to 1 cm, a quarter is enough now: replayed, 2858 -> 3362 fixes on the first recording, the left
  controller 1214 -> 1769 on the last; jumps over 4 cm between frame sets about as many per fix. Not from the last
  fix's velocity alone: there a pose a LED along fitted (TestFastWithPrediction, 2 cm off).
- At rest (user, 2026-12-18: the tracking kept searching for a controller asleep on the table; Windows keeps it where
  it was): `StillDetector` (wmr_fusion.h) calls a controller at rest after 3 s without turning past 0.15 rad/s or
  accelerating past 0.6 m/s^2 (a hand's tremor breaks it: `TestStill`). At rest it is never searched for
  (`HandInput::noSearch`, `TestRestNoSearch`), only tracked where it was seen once it stopped (a fix after its last
  motion, or within the 0.3 s before), and shown held there. Replayed: no fewer fixes on either recording.
- First acquisition: the search finds candidates with 6 or more LEDs under 1 px, refused for explaining under 70 %
  of the LEDs expected (the same hiding as above). 40-50 % found more on the last recording (3771 -> 4445 fixes) but
  passed false poses on the first (refused by the IMU 84 -> 272-296, jumps doubled): to do with a second frame set
  confirming the pose before it is taken.
- At 50 Hz (the cameras at 25 frame sets a second, issue #104) the cameras saw 2-3 blobs per frame set instead of
  12-50, and the controllers were found in 11 of 2647: the LEDs' phase, measured at 60 Hz, does not fit the 40 ms
  period. To measure (`wmr-phase-sweep.patch`). The room view was black at 50 Hz (user), not looked at yet.

### The flash on the exposure, the same every frame set (2026-12-18, late evening)

- The packets asked for flashes already past: each was for the first exposure at least 10 ms ahead, but the flash
  comes 13.6 ms before its exposure, so up to 3.6 ms in the past. The controller then lit a later frame set than the
  driver thought, and the dither's side read off the frame sets slipped (the phase loop ran to its limit).
  `Exposures::Target` now takes the first exposure whose flash is at least 12 ms ahead.
- The phase measured again with the packets in time, worn, both controllers held still at 40 cm, the driver stepping
  it from -16 to +16 ms around -13.6 ms (`wmr-phase-sweep.patch`): three windows ~11 ms apart (the controller flashes
  for Windows' 90 Hz cameras), lit from -14 to -11, -3 to 0 and +7 to +11 ms; the middle one the brightest (49 blobs
  and 17,700 of brightness a frame set at -1 ms, ~2.5 ms wide at that level). `kLedPhaseNs` is -15.1 ms.
- The phase loop is gone (`LedPhase`, its dither, its search). It moved the flash by itself: 0.3 ms later and earlier
  on alternate frame sets, and 1 to 5 ms either side on every other frame set once a controller was lost for 1 s. The
  user saw the LEDs change brightness in the camera test and the constellation lost when they did; the left
  controller was found on every other frame set only, its blobs alternating 16 and 30; and half the frame sets of a
  search after a loss were dark. It was there for the clock's error, which wandered by milliseconds with the 1 s
  minimum; over 20 s it is 0.12-0.3 ms, inside the window. The flash is now the same on every packet, as in Monado.
  The shared memory is version 5 (no dither); `led_phase_adj_us` is left for the phase sweep (removed at version 6).
- The clock's drift estimate is gone too: the capture measured 0 to 6 us a second (0.12 ms over the 20 s window),
  while the estimate read 35-55 us a second on the headset, the minima's own jitter.
- Not checked yet on the headset with the controllers in view: two recordings made then are worthless (the
  controllers were lying out of view).
- Worn after this (user, 2026-12-19): "better, the brightness is steady", but the tracking still drops. In the 30 s
  of motion logged, each controller found in ~55 % of the frame sets; the tracked frame sets lost had fits at 0.64 px
  explaining 4.3 of the 18 LEDs expected.

### The IMU's tilt taught by the LEDs (2026-12-19)

`wmr_replay --orient` fits each fix of 8 LEDs or more again without the IMU's orientation and writes the difference
(three recordings, 7153 fixes). The LEDs' orientation is 1.8 degrees of tilt from the IMU's at rest (median, 90 %
under 2.5), 2.7 while turning faster than 2 rad/s (90 % under 4.9), and those are only the frame sets found. The
difference points nearly the same way in the world for both controllers and every recording (about +1 and +1.4
degrees about x and z): the tracking space's up against the IMU's gravity, not the IMU's mounting. A few degrees put
the LEDs 2-3 px off at 50 cm, past the 2 px a LED is matched within, and the tracking holds the IMU's tilt at 150 px
per radian. Now a tenth of each such difference (about the horizontal axes) goes into a per-controller correction
of the IMU's orientation (`Tracker::LearnTilt`): replayed, 0.3 degrees at rest (90 % under 1.1) and 1.3 turning fast
(90 % under 2.8); `TestTiltTaught` (IMU 2.6 degrees off): the prior 0.06 degrees off, 2.61 without. The frame sets
found barely changed on those recordings (rec1: left 1531 -> 2052, right 1832 -> 1725): their losses were mostly
frame sets without a single blob, the flash's old wander.

Also seen: the IMU's orientation lags the cameras' by 1.3 to 6.2 ms depending on the recording (a regression of the
difference on the angular velocity; the clock takes the Bluetooth link's fastest delay for zero). Not corrected yet:
the recordings with the current clock had too little motion to measure it. And a tracked controller can lock on
other lights with 4 LEDs (the left one "found" 2.5 m away, 1 m below the head, on the first recording).

### The LEDs that show, by their angle (2026-12-19)

The user, worn: "it holds while it tracks the same LEDs, it drops as soon as it switches" (turning the controller).
`wmr_replay --vis` lists every LED the fixes of 8 LEDs or more put in a camera's image (five recordings, 370,000): how
often it was matched by the angle between its normal and the direction to the camera:

| angle | 0-10 | 10-20 | 20-30 | 30-40 | 40-50 | 50-60 | 60-70 | 70-80 | 80-90 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| matched | 95 % | 89 % | 81 % | 63 % | 50 % | 47 % | 38 % | 24 % | 2 % |

The ones missing had no blob within 5 px (4.8-74 %; 2-5 px: 0.1-18 %): the LED's own cone, the ring and the hand hide
them; the pose was right. The tracking counted every LED within 63 degrees as one expected LED and needed 35 % of them
(25 % from a sure prediction): turning, the LEDs facing the cameras at 40-60 degrees, half of which show, took the
share under it. Now the tracking counts each LED by how likely it shows at its angle (`LedVisibility`, `Likely`) and
needs 40 % of that (30 % from a sure prediction). `TestTurningLedSets` (half a turn in 2 s, the LEDs showing as
measured and a hand hiding half, the prediction sure to 2 cm): found in 52 of 70 frame sets, 35 before. Six recordings
replayed: 10776 -> 10893 fixes, refused by the IMU 247 -> 207, jumps over 4 cm between frame sets 122 -> 136. The
30 s log line gives the weighted count of the missed frame sets too.

A search keeps its criterion (70 % of the LEDs facing a camera within 63 degrees). By the weighted count (all of it),
the recordings gave fewer false poses (refused 83, jumps 108, 11085 fixes) but fewer searches found (132 against 160),
and a synthetic hand hiding 40 % of the LEDs kept it from finding the controller at all: to weigh with the first
acquisition, which the user also finds slow. `wmr_replay --diag` (each failed tracked try searched for from scratch):
on the old recordings 98 % of them had nothing to find, the frame sets the flash's old wander left dark, so these
recordings cannot tell more about today's losses.

### The first acquisition (2026-12-19)

Worn with the above (user: "still crap": a controller can take 30 s to appear, and it drops whenever it moves). The
driver's log: the right controller in view (17 blobs a frame set) and not found in 900 frame sets, so the search;
and the tracked frame sets missed explained 3-5 LEDs of the 14-18 likely to show, so a prediction off (below).

- A search's pose that explains 60 % of the LEDs likely to show (`Params::searchLikelyFrac`) but not 70 % of all
  those facing a camera is now kept for the next frame set (`Result::maybe`), and taken if that one tracks it within
  6 cm. `TestAcquireHidden` (a hand hiding half the LEDs): found at the 3rd frame set, never in 60 with the strict
  share alone.
- Lenient, the search put a controller on the other one (its ring is the mirror image): 149 times on the recordings,
  3 before. A search's pose within 8 cm of the other controller (its fix of the last 0.5 s, or its prediction) is
  refused, and so is a tracked pose there when the other one was found in the same frame set: 0 times, and 0 out of
  arm's reach more than before (127 against 117 fixes over 1 m from the head). `TestSearchNotOnOther` (the left one
  lost for 0.5 s, its LEDs in view): the right one put on them 4 times without the rule.
- Six recordings replayed: 10522 -> 11700 fixes, searches found 145 -> 194, refused by the IMU 222 -> 360, jumps over
  4 cm 115 -> 156 (more fixes taken back after a loss; per fix 1.1 % -> 1.3 %).

### thaytan's constellation tracker, and the reach limit (2026-12-19, night)

A recording of the user moving standing (worn, 75 s, after the above) shows why the controller drops while it moves:
in the frame sets lost, its blobs were 35-40 px from where the prediction put its LEDs, 15-25 px further each frame
set. The prediction (the position filter with the IMU's acceleration) is right to 7-8 mm (median against the fixes of 8
LEDs or more) but 18-22 mm at 90 % and 60 mm at 99 %, and the tracking searches only near it. A synthetic case showed
worse: with the prediction 6 cm off, `wmr_track.h` does not lose the controller, it fits the ring a few LEDs along,
5-6 cm off, every frame set (5-6 LEDs explained, where the right pose explains 18-21).

The user asked why not take the tracker WMR headsets use. Microsoft's is not public; Monado's, written by Jan Schmidt
(thaytan) for the Rift and WMR controllers, is (branch `dev-constellation-controller-tracking`, BSL-1.0). Its pieces
are vendored in `src/steamvr-quest1/constellation/` (NOTICE.md: source, licences, the local changes), without
OpenCV (RANSAC PnP written again on its Lambda Twist P3P, `ransac_pnp_q1.h`). The idea it brings: blobwatch follows each
blob from frame set to frame set and keeps the LED label the last fix gave it, so a controller the prediction misses
is still found where its labelled blobs are.

- Alone (`wmr_replay --constellation`), it found fewer frame sets than ours on the recording (about 700 / 570 against
  1229 / 774): it takes a pose from one camera at a time, and its LED match radius, made for a WMR headset's cameras,
  is under a pixel at the Quest's focal length (its prior matched under 3 blobs in 10048 of 10659 tries).
- So the driver runs `HybridTracker`: ours first, then every fix labels its blobs in every camera. A controller ours
  lost is taken back from its labelled blobs (with the IMU's orientation, the position by least squares on their rays,
  then ours fits and accepts it as usual), or failing that by thaytan's own recovery (RANSAC PnP in one camera). And
  thaytan's LED identity check: a fix 2 cm or more from the pose the labels give, which explains at least as many
  LEDs, is replaced by it. `TestHybridRecovers` (the prediction 6 cm off for 10 frame sets): right in 10 of 10;
  without the check, 10 of 10 wrong by 5-6 cm.
- A pose more than 1.1 m from the head (the cameras' mean centre) is now refused by both: no arm holds a controller
  there; such fixes were lamps or a ring fitted to a few LEDs, and they dragged the position filter along.
  `TestOutOfReach` (a ring 1.4 m away): found 29 times of 30 without the limit, 0 with.

Five recordings replayed (`rec1-4` from the evening, `rec7` the one above), frame sets found / fixes over 1 m from the
head / refused by the IMU:

| tracker | found | over 1 m | refused |
| --- | --- | --- | --- |
| ours, before | 12622 | 130 | 495 |
| ours, with the reach limit | 13230 | 77 | 533 |
| hybrid, with the reach limit (the driver) | 14284 | 109 | 629 |

On `rec7` (worn, today's LED timing): 1350 / 822 frame sets (left / right) against 1229 / 774. The recordings are
chaotic (one decision changes the rest of the replay): `rec4` gave the left one fewer frame sets (353 against 683)
and the right one more (1124 against 444). The worn check decides.

### A failed tracked try searched for at once (2026-12-19, later that night)

Worn with the above (user: "better, but it still drops far too much"). Two findings:

- thaytan's one-camera recovery passed poses that explained the 1-2 LEDs they expected: with the controllers out of
  view, the driver's log counted 725 fixes "taken back from the labelled blobs" in 30 s. Held to our fit's rules it
  did worse on the recordings than nothing (13960 / 200 / 739 against 14014 / 81 / 669, as in the table above), so it
  is off (`HybridTracker::parts`). The recovery from the labelled blobs and the LED identity check stay.
- `wmr_replay --diag` on the worn recording: in the tracked frame sets lost, a search from scratch found the
  controller in 551 of 903, its orientation the IMU's within 2 degrees (so the controller, not lamps), but its
  position 26-34 cm (median) from the prediction, which claimed a spread of 2 cm. While the prediction claimed that,
  the tracker kept tracking from it and never searched: the losses of 11-30 frame sets. Now a failed tracked try is
  searched for at once (the heading as a hint, the search's strict share of the LEDs facing a camera, one search per
  frame set), and the position filter starts again from a search's fix instead of refusing it three times
  (`HandFilter::Correct`, `fresh`). `TestPredictionFarOff` (the prediction 25 cm off and sure of itself for 10 frame
  sets): found in 10, 0 without.

Replayed: 13955 -> 14842 frame sets found, refused by the IMU 636 -> 697. On the worn recording 1767 / 1408 (left /
right) against 1349 / 929, and the losses of 11-30 frame sets 34 / 33 -> 2 / 2. Fixes over 1 m from the head 61 ->
299: 263 of them on one recording (`rec4`, the right controller), a place tracked for 30 s with 7 of 18 LEDs, the
IMU's orientation exactly and barely moving: most likely the controller put down, which the search found again.

A second tracking try over 45-60 px around the prediction did not help (13830 and 13078 frame sets): the prediction
was 26-34 cm off, not 40 px. Left: why the prediction drifts that far while claiming 2 cm (the IMU's acceleration
during fast turns, 4.7 rad/s at the median of the losses: a lever arm between the IMU and the ring's origin?).

Worn right after (2026-12-19, ~02:20), the user found the whole headset lagging. Two causes. On the headset, the
search at every failed frame set took the optical thread from 8-11 to 21-24 ms a frame set, and a third of the frame
sets were dropped. It now runs at most every 100 ms per hand (`Tracker::rescueEveryNs`): 12.7-13.6 ms a frame set
measured after the change, and on the worn recording 1681 / 1151 frame sets instead of 1767 / 1408 (1349 / 929 before
the search). The other cause was not ours: Steam's GPU process held 1.03 GB of GPU memory (`gpumem_mapped`, after a
day and a half up), so only 290 MB was available and kswapd was at 51 % CPU. The passthrough failed to get its
frame images ("frame image allocation failed") and went black. Restarting Steam freed it.

The user also said "the right WMR controller keeps getting stuck on the Touch controllers". A Touch controller's
blobs were left to a WMR hand predicted near it, so a ring fitted onto a Touch's LEDs was then predicted there and
stayed. Now a Touch's blobs are always kept out, and a WMR pose within 8 cm of a Touch Meta's tracking has is refused
(the hybrid's recoveries too). `TestNotStuckOnTouch`: taken for the Touch 0 of 25 times, 25 of 25 before. The 30 s
log line now says in how many frame sets the Touch positions were known: the worn logs had "0 kept out" with 40-49
blobs a frame set, so they may not reach the tracker at all; to check next.

### What Microsoft's driver does that ours did not: the flash and the link (2026-12-19, evening)

The user: "look at how Microsoft's tracking works, something crucial is missing". Read in the `hololenssensors` driver
10.0.19041.2054 (Microsoft's public update catalogue; `MotionControllerSystem.dll`, `MotionControllerHid.dll` and the
controller's firmware inside the latter). None of it is in the repository.

- The exposure: Windows takes the controllers' frames at 400 us and gain 16 (`Camera\ExposureUs`, `Camera\Gain`). Ours
  were the Touch controllers': 38 us at gain 3. See the next section for the fix (the sensors HAL's side).
- The LED packet (report 0x03): what we called the pulse's length is the brightness (1..399, the duty of a 48 kHz PWM);
  the "unknown value" is the flashes' width, 1000 us + 2 us a unit. The firmware (`ramp_controller.c`) flashes three
  times, in the middle of three 11.1 ms camera frames from the start time on, which explains the three windows found by
  the sweep of 2026-12-18. `kLedPhaseNs` is now that arithmetic (-1.5 frames), and the width 3 ms (2 ms by chance).
- The clock: each report carries the counter of the last packet that reached the controller and the middle between its
  arrival and the report's time ([39]..[44]), so the offset is bounded from both sides, as NTP does (`TimeSync`). The
  reports' smallest delay, used until then, leaves the link's delay unknown.
- The link: the Bluetooth chip fetches a controller's reports when it has something to send it, else every ~25 ms only.
  In motion the samples came with gaps of 15 ms (median), 30 ms (90 %), up to 70 ms, for a 5 ms sample period: no
  tracker can carry a position across that. The chip ignores the QoS setup and flow specification commands (measured).
  With a time sync packet every 5 ms the delay above the fastest report went from 11 ms (median) and 20 ms (90 %) to 2.5
  and 6.5 ms, and every sample arrives: 200 reports a second, 4.99 ms apart at the 99th percentile. Only while the
  cameras run; q1wmrd then takes 3 % of a core.
- The LED packets went out after a report only: 20 a second for a controller at rest, for 30 exposures (a third of the
  frames dark). Now one for each exposure: 840 of 844 set (the train's id in the reports).

Measured on the table, both controllers in view, 400 us at gain 4: the light of each camera's frame varies by less than
1 % from one frame set to the next (it stepped between levels before: what the user saw as flicker). A controller left
still for some minutes goes idle by itself (20 reports a second, its LEDs off, the trains ignored) until it is moved.

## Meta's tracker (2026-12-19, removed 2026-12-20)

The user, after a day of our own tracker dropping the controller at every turn: an official algorithm must track it,
Meta's or Microsoft's, with layers as cheap in CPU as possible. Meta's runs natively on the headset already, so it came
first.

- **Impersonation** (`q1wmrhal.c`). Meta's sensors HAL reaches the controllers only through libsyncboss' C API. The shim
  answers for the hands that have a WMR controller: the LED model as the Touch controllers' calibration JSON
  (TrackedObject, one point per LED: position, normal, angles; no lens), IMU records (type 3) from q1wmrd's samples,
  input records (type 8) with nothing pressed (the buttons go to SteamVR from q1wmrd), and the Touch controller's own
  records dropped. The Touch controller of that hand is off in SteamVR (`controllers.cpp` adds a device only after it
  has been connected 1 s).
- **The IMU's place.** The configuration's `Rt` maps the LEDs' frame to the accelerometer's, `x_imu = R x + t`, so the
  IMU sits at `-R^T t` in the LEDs' frame: in the handle, ~11 cm behind the ring's centre (left (0.010, -0.022, 0.111)
  in OpenXR axes). Microsoft's driver does the same: it inverts the accelerometer's `Rt` (`[R^T | -R^T t]`,
  MotionControllerSystem.dll 0x1800507bc) and composes it with a fixed y-z flip and a per-hand offset of
  (+-8.9, -19.1, -42.9) mm (0x18004d1e3). Taken as `t` itself (10 cm below the ring) or as `[0,0,0]`, Meta's filter read
  the lever arm's acceleration as motion at every turn of the wrist. The LEDs are now given around the IMU, with
  `ImuPosition` `[0,0,0]`, which means the same whatever Meta's tracker takes that field for (it reads it: "ImuPosition
  field has invalid size"); q1wmrd publishes the ring's centre in that frame (`ring_pos`, shared memory version 7),
  which the driver needs for the render model and the LED brightness (`wmr_pose.h`, `RingInMeta`). Two calibrations in
  the HAL's cache that looked like Touch controllers' were our shim's older ones, written before it marked them: there
  was no real Touch calibration to compare with (the visibility angles 85/80 are ours too).
- **Exposure.** Meta's CONTROLLER frames are made for the Touch LEDs (35 us flashes, 40 us at gain 3-4); the WMR LEDs are
  dimmer and lit 1-5 ms. While a WMR controller is awake the shim asks for 400 us at gain 4 (Windows: 400 us at gain
  16; the sensor refuses more than 12), and Meta's own exposure otherwise.
- **Rest.** A controller left still goes idle by itself (a report every 50 ms, LEDs off, flash trains ignored).
  q1wmrd sees it (`RestDetector`: 20 steps of 40 ms to 0.5 s) and stops flashing and fast polling; the shim then
  reports it asleep to Meta's tracker, as a Touch controller put down, and stops its IMU records.
- **Capture times only.** q1wmrd needs the CONTROLLER frames' times, not their pixels: camtap writes the slots without
  images while only the `.times` file is fresh (`q1cam_want`), so nobody pays the 37 MB/s copy for nothing.

### LED brightness (`wmr_leds.h`)

The user: the headset must set the LEDs' brightness itself, as a WMR headset does, "a fixed value won't do". Microsoft's
`MotionControllerSystem.dll` (DynamicBrightness, read from its code 2026-12-19): the median amplitude of the
controller's LED blobs, brightness * 300 / median when that differs by 10 % or more, +5 % of 399 when no LED is seen,
within [51, 399] (200 for a secondary controller), 200 when off. The driver does the same about 5 times a second on the
newest CONTROLLER frame set: each controller's place in each image from Meta's pose (the ring's centre, the head frame,
the cameras' factory calibration), its blobs within that place (the peak above the surroundings), their median to a
target of 200 DN. What differs from Microsoft's, measured on 2026-12-19:

- At a fixed 399, 54 % of the blobs were saturated, up to 18 px, and Meta's tracker reset its matches on "Anomalous blob
  size". At 51 (Microsoft's floor) a controller 25 cm from the cameras still gave saturated blobs of 11-33 px
  (camera capture, 20:13): the floor is 4.
- "No LED seen, brighter" drove the LEDs to 399 within 2 s whenever the controller was lost or in sight with its LEDs
  turned away (the user: "they shine like a diamond", nothing tracked). In sight without a blob it is kept; it rises
  only from blobs measured too dim, by 1.25x a step at most, and a step goes half way (in ratio).
- Only the blobs in the controller's own place count, as Microsoft counts only the LEDs it matched. A lost controller
  that took every unowned blob followed the room's lamps once the controllers were put down (LEDs off): down to 46 and
  on, and too dim to be found when picked up again (21:15).
- Lost, a fixed value never suited every distance (200 saturated at arm's length, 80 was too dim further away): it sweeps
  40, 80 and 160, 0.6 s each, and the tracker finds it at the level that suits.
- The place is ~8 cm around the ring's centre plus 15 px (it was 12 cm plus 30 px around the pose: ~140 px at 30 cm took in
  the other controller), and a tracked controller keeps its brightness while the other one is awake and lost: the lost
  one's sweeping LEDs, taken for its own, drove it down until it was lost in turn, then the other way round, one
  controller tracked at a time (21:37).

Cost: a scan of the four images 5 times a second, plus camtap's copy of the frames while the driver asks for them.

### IMU timing (2026-12-19, evening)

The WMR controllers' IMU samples reach the shim 9 to 18 ms after they were taken (p10-p90; Bluetooth, a report every
~5 ms), a Touch controller's within a ms or two. Meta's constellation tracker waits 5 ms for the IMU to reach a camera
frame's time ("Camera is ahead of IMU by 2-13 ms! Sleeping vision thread"), then drops that frame's optical fix ("Cam
ahead of IMU ... Ignore this pose sample"). Dated ~6.7 ms later than they were taken, so that fewer fixes were dropped,
the samples put the IMU that far off the cameras: slow motions held, any acceleration lost the controller ("LED
Mahalanobis distance p50" 5-8, "Too large Mahalanobis distance" up to 2085, "Flyaway detected").

Microsoft's fuser is made for late IMU samples: it takes inputs up to 1 s late (`Fuser\MaximumAllowableDelayInFilterInputUs`,
1000000 by default). Meta's can't be changed, so the camera side waits instead: camtap holds each CONTROLLER frame set
until every awake WMR controller's newest IMU sample is 6 ms past its capture time, 25 ms at most (`camtap_hold.h`; 2 ms
left Meta's tracker short of IMU by 1.2-3.4 ms, the samples come in bursts), and the shim dates the samples when they
were taken. The optical fix comes a little later; Meta's tracker predicts with the
IMU anyway. Worn right after (21:24): the right controller "almost perfect, even at high speed"; the Mahalanobis warnings
fell to two of 2.1-2.3.

The calibration's IMU models were checked on the way: the temperature terms and `SecondOrderScaling` are all zero on both
controllers (only the constant terms, which q1wmrd applies), and the units are Meta's (m/s^2, rad/s, as libsyncboss gives
the headset's IMU).

### A controller turned back on (2026-12-19, evening)

A controller switched off and on was not tracked for up to a minute, and its buttons did nothing meanwhile in some cases.
q1wmrd had it again within 4 s, but the shim looked at q1wmrd's controllers only when the HAL's device thread called
`syncboss_input_wait_for_device_change_and_enumerate` or `syncboss_input_enumerate`, about once a minute (21:33:01,
21:34:01; 21:28:27, 21:29:31). Until then Meta's tracking had a missing Touch controller: no IMU records and the Touch
exposure (38 us), at which a WMR controller's LEDs don't show. Once both controllers were dropped after a moment without
samples (21:38:20) and nothing looked again. The HAL's stream thread, which comes by for every headset IMU sample, now
looks every 250 ms (`ids_update`, one thread at a time): the shim had the controllers back 0.2 s after q1wmrd (21:53:45).
Meta's tracking still waited for the HAL's next enumeration ("No tracked objects initialized!!" until 21:54).

That minute was ours. `syncboss_input_wait_for_device_change_and_enumerate` keeps its timeout and returns 0 when it runs
out, as it does after a change; it returns -ETIMEDOUT only for a zero timeout, and -ECANCELED when cancelled (read in
libsyncboss, 2026-12-19). The shim cuts the HAL's wait into 250 ms slices to put its own changes in, and took the 0 at the
end of the first slice for a change: the HAL got an unchanged list back and waited its whole timeout again, about a minute.
A slice that ends with the generation unchanged is now one more slice (22:03): after a tracking restart both controllers
were back in Meta's tracking within 6 s.

2026-12-20, read in the HAL's service binary (`vendor.oculus.hardware.sensors@1.0-service`, 0x59004-0x595fc): its device
thread calls the wait with 1000 ms and 6 entries, and calls it again at once whatever it returns (-110 and -125
included). With that loop the slice taken for a change only made the HAL come back every 250 ms instead of every second,
so it does not explain the minute above, whose cause is still open; the sandbox below runs the old slice code without a
failure. The fix stays (it is what libsyncboss' return means).

For a while a controller gone stayed in the list for 2 minutes as a sleeping one, to bridge that minute. It made things
worse and was removed: the WMR controller held its hand, so a Touch controller switched on meanwhile was put to sleep at
each enumeration and seemed to disconnect at once (worn, 22:17). A controller gone now leaves the list at once.

### The sandbox (2026-12-20)

The user, after the worn evening of 2026-12-19: stop trying things blind on the headset, and be sure of the result
first, with local tests, simulators, sandboxes. `src/q1track/test_q1wmrhal_sim.c` runs `q1wmrhal.c` as it is (included,
its `dlsym` pointed at a simulated libsyncboss) between a simulated sensors HAL and a simulated q1wmrd, in real time, one
process a scenario, ~26 s in all (`tests/test_native.py`, so in CI too; `Q1SIM_LOG=1` prints the shim's log and the lists
the HAL is given). The simulated parts:

- libsyncboss: two Touch controllers that can be paired, switched on and off, put to sleep (by the shim) and woken by a
  button; its device wait returns 0 when its time is up; the stream gives the headset's IMU every ms and each awake
  Touch controller's IMU every 2 ms and inputs every 20.
- the HAL: its device loop as read in its binary (above); what the logs showed of trackingservice: one place a hand, given
  to the first controller listed there, any other ignored; the calibration read at each connection from the cache file,
  else from the controller, then cached.
- q1wmrd: the shared memory with each hand's controller on or off, at rest, hidden, or q1wmrd dead (slots left as they
  were).

Each scenario is what a person does, with what Meta's software must see within a deadline: which controller has each
hand, listed awake or asleep, its calibration, its IMU records (~500 a second, from the WMR controller and none from the
Touch one, or the other way round), the exposure. Scenarios: Touch controllers only; WMR on then off, the Touch controller
at its first button; a Touch controller switched off, the WMR one on, the Touch one on again meanwhile (it waits), then the
WMR one off; a WMR controller without a Touch one, off and on; at rest and hidden; q1wmrd dying; both hands; a WMR
calibration left in the cache from another boot.

Run against the shim before fb5285d (the 2-minute keep) it fails 6 of the 8 scenarios: the Touch controller put to sleep
again after the WMR one was off, and a hidden controller not listed asleep, the two failures of the worn evening. It found
a bug the development headset could not show, where both Touch controllers are paired: on a hand without a paired Touch
controller, a WMR controller switched on after the HAL had started never reached Meta's tracking. After a slice of the
device wait, the count the shim gave libsyncboss held libsyncboss' own count (0 on that hand), and the shim took it for the
HAL's room: the WMR controller found none. The shim now gives the HAL's room back before it lists, and a hand's id, once
the HAL has had it, stays that hand's (a WMR controller listed later under another id would have no place in
trackingservice, and its IMU records would go to nobody).

The model checked against the real HAL and trackingservice (2026-12-20, nobody wearing the headset, SteamVR stopped, a
stand-in for q1wmrd writing the shared memory with the LED model of the last real one, the left controller still): the
shim built from fb18999 installed, the left controller on, at rest after 20 s, awake 10 s later, off 10 s after that.
trackingservice saw the left Touch controller's place disconnect (the shim's 0.5 s) and connect again
("connected=2"), and the HAL took the WMR calibration (32 LEDs); the exposure went to the WMR one, back to Meta's at rest,
to the WMR one when awake; when the controller went off the shim gave the hand back, and the HAL fetched the Touch
controller's own calibration into its cache again at once (no mark). One difference with the model: the HAL fetched the
WMR calibration 13 ms after the shim removed the cache file, during the 0.5 s the hand showed disconnected, not at the
connection: it fills a missing cache file at the next list, connected or not. The sandbox's HAL does the same now, and
all scenarios still pass. The SensorService messages dropped by the log bridge (~4800 every 10 s) and "Frame associated
with stale frame sync" were there before the test too.

On GitHub's macOS runner the sandbox failed a different scenario at almost every run (2026-12-20), for two causes,
both reproduced on Linux by running it with a 2-5 ms timer slack (`prctl(PR_SET_TIMERSLACK)`, which coarsens sleeps
as macOS does):

- the simulated libsyncboss scheduled each record a period after it was given, so a 200 us sleep that lasted a ms or
  more lost records: ~196 a second from a Touch controller instead of 500. It now keeps its schedule and gives missed
  records back to back, as libsyncboss queues them.
- the shim's 0.5 s gap (the hand shown disconnected so that trackingservice reads the WMR calibration at the
  reconnection) ended by the clock alone. A HAL that did not enumerate during those 0.5 s never saw the disconnection
  and kept the Touch controller's calibration for the WMR one ("calibration Touch, IMU 492/s from the WMR"). This
  could happen on the headset too, with the HAL's device thread held up. The gap now ends only once the HAL has been
  given a list with the hand disconnected. The scenario "the HAL busy while a WMR controller takes the hand" keeps
  the HAL's device thread away for 1.5 s across the change: it fails with the old shim and passes now. With a 5 ms
  slack, three runs of the whole sandbox pass.

What neither can show: what Meta's tracker does with the images (which LEDs it matches, the left and right confusion,
the controller flying away). That needs Meta's tracker itself with real images.

### Installed by the scripts

`device/holo-wmr.sh` writes the sensors HAL's drop-in (`zz-wmrhal.conf`: `libq1wmrhal.so` bound into `/odm/lib64`, a
directory the HAL's linker namespace loads from, and preloaded), `tools/build-native.sh` and `src/q1track/build.sh`
build the library into `/data/local/tmp`, as camtap. Checked on the development headset: the drop-in in `/etc` gives the
unit the same preload as the hand-made one in `/run` (removed). Not yet built by `build-native.sh` on a headset or in CI.

### Left or right

A Touch controller's LEDs blink an identifying pattern; a WMR controller lights all of them on every exposure, and the two
hands' layouts are mirror images. Meta's brute matching, run for a lost controller, takes any blob group that fits its
model, the other controller's included: worn, a lost left controller settled on the right one (21:23). Microsoft tells
them apart with its fuser's prediction (`Correspondence\UseFuserErrorForDisambiguation`,
`ControllersVeryCloseDistanceMeters`); Meta's tracker uses its prediction too once a controller is tracked, and the IMU's
gravity direction narrows the brute matching's hypotheses, so a correct and well-timed IMU also helps here.

Meta's tracker can't be told which is which, so the driver hides one controller from it while the two can be confused
(`wmr_acquire.h`): its LEDs at the lowest brightness and the controller asleep for Meta (shared memory version 8,
`hidden`). Both awake and lost for 0.5 s: the right one hidden, the left one looked for alone, turns every 3 s; the
visible one found: the hidden one back, looked for with the other one tracked. Both tracked with their rings closer than
7 cm: the one found last hidden for 1.5 s at least.

Worn (22:04-22:07) it did not work: the right controller tracked until the left one jumped onto it, then flew away as if
disconnected (its buttons still worked), then nothing tracked. The hidden controller had only its IMU records held back.
Meta's tracker went on matching it in the images, found the camera seconds ahead of its IMU ("Camera is ahead of IMU by
2820 ms! Sleeping vision thread for 5 ms", every frame set) and slept its vision thread, for both controllers. A hidden
controller is now asleep in the device list (`ids_update_one`), as one at rest; not checked worn.

### Paused (2026-12-20)

The user paused the WMR work after that evening: nothing tracked reliably, and the Touch controllers were blocked after
the WMR ones were switched off (the 2-minute keep above, removed). On the development headset `q1-wmr` is stopped and
disabled; without q1wmrd's controllers the shim passes libsyncboss' list through and camtap holds no frame set. The
shim installed there is fb18999's (2026-12-20, the sandbox's fix); the one before is kept as
`/root/libq1wmrhal.so.pre-sandbox`.

### What Meta's controller tracker does with our controllers (read 2026-12-20)

Read in `libtrackingengines.so` (firmware v50, the constellation engine's code and log strings; nothing copied), to know
what a bench has to reproduce and which inputs matter:

- **Device type.** The tracker takes a controller's type from the device list, and a calibration can override it
  (`"Device":{"DeviceType":...}` next to `TrackedObject`; "Overriding OS reported device type"). Ours gives none, so a WMR
  controller is a Quest 1 Touch controller (JEDI) for it. The type picks a built-in tuning file (`Constellation_<type>`)
  and, for JEDI and LCON only, a blob size checker made for those LEDs: the "Anomalous blob size detected => Resetting
  matches" seen on 2026-12-19 comes from it. A type without a built-in tuning file is a fatal error in the engine (it
  aborts), so the type is not something to try on the headset blind: one more thing for the bench.
- **Online LED calibration.** The tracker refines the LED positions while it tracks ("Calibration moved too far from
  base positions, restarting optimization"; LEDs not seen often enough dropped) and can write the result to a file. On the
  development headset no such file exists (checked 2026-12-20): what it learns does not outlive the service.
- **Flyaway and resets.** It detects a controller flying away itself ("Flyaway detected: Reset"), skips or resets on a
  too large Mahalanobis distance, and re-initialises the 6DoF filter only once enough blobs match ("Not reinitializing
  6DoF filter yet"). A lost controller goes through brute matching (model pairs and triangles, with a time budget),
  which is where the other controller's LEDs can be taken (left or right, above).
- **No way to record from inside.** The engine has a frame log of its own inputs (`frameLogEnabled`, a JSON dataset
  with IMU, frame, compute, config and button logs), but it is switched by its built-in configuration only: no system
  property or file turns it on. `/data/misc/tracking/recordings/debug_sequences` is the hand tracker's. So the bench
  records with our own hooks.
- **Head pose needed.** The constellation engine places controllers from the head's pose ("No HMD prediction for
  Constellation"). With nobody wearing the headset and the panels off, Meta's head tracking gives no valid pose (q1trackd:
  0/500 head samples valid, 2026-12-20 03:23); with the panels on (`QUEST1_IGNORE_PROX`) it did (2026-11-21).

### A bench for Meta's tracker (2026-12-20, in progress)

The headset still on a table, panels on at the lowest brightness, someone moving the WMR controllers in front of it:
the head's pose is then the same live as in the recording, so only the controllers' side has to be replayed: the
CONTROLLER frame sets (their pixels replaced inside trackingservice by the recorded ones, where camtap hooks) and
q1wmrd's shared memory (the IMU samples, buttons, rest), dated again against the live frames' capture times.

- Recording: `tools/headset-dev/wmrrec.c` (test only) writes every CONTROLLER frame set camtap copies (the four cameras,
  lossless, zstd), q1wmrd's shared memory with each frame set and at least every 10 ms while samples come (its ring
  holds ~280 ms), and q1trackd's poses every 5 ms (Meta's result, to compare a replay with). Its test
  (`test_wmrrec.c`, simulated producers): 30 frame sets in 1 s, none missing, every pixel as written, every IMU sample.
  On the headset with zstd: 7.1 ms a frame set (19.3 at most) for the 33 ms between them; it runs in the `rest` CPU set
  (4-7), Meta's tracking in `tracking` (0-3). The recording shows the room and holds a head motion: it stays on
  `/userdata` and is deleted after use.
- Replay: to write (a preload next to camtap that swaps the CONTROLLER pixels, and a stand-in for q1wmrd fed from the
  recording); checked first on the recording itself: two replays must give the same poses, close to the recorded ones.
- First recording (2026-12-20 03:29-03:33, 240 s, the user moving both WMR controllers in front of the headset on a
  table, panels on at brightness 2, removed after): 7164 CONTROLLER frame sets (22 lost: real frames took 24.9 ms a
  frame set to compress, 100.7 at most, more than the 4-slot ring allows at times), 2.7 GB stored for 8.8 GB raw; the
  left controller's 33230 and the right one's 26754 IMU samples, none lost; the head valid throughout. Meta's tracker
  placed neither controller: no position tracked in q1trackd's poses, and its log says why before any optics: "Could not
  retrieve 3dof fallback pose" for both hands, "No attitude buffer entries for prediction", the right hand's camera
  "ahead of IMU by 96779 ms". The IMU records did not reach its filter, though the shim gave both hands their place,
  calibration (32 LEDs) and exposure. The replay feeds it the same input, so this can be found on the bench.

## Our own tracker (2026-12-20)

Meta's tracker held the right controller at best. Given all 32 LEDs it never matched; given the outer ones it lost a
controller that shows its inner ones; given another device type it took 4 LEDs for a controller (a wrong rotation, poses
flying away); it has no way to tell the left one from the right one; and the Touch controllers were lost with it (below).
The user asked for Microsoft's way instead: its constellation, its handling of two controllers, its fast brightness. So this
is our code, written on the recipe of Microsoft's driver (its settings' defaults and the order of its work, read in
MotionControllerSystem.dll 10.0.19041.2054; none of its code).

| | Microsoft | Ours |
| --- | --- | --- |
| Blobs (`wmr_blobs.h`) | connected pixels over 45 DN at gain 16, contrast 30, 150 px at most | 11 DN over the surroundings at gain 4, 150 px |
| Known place | the fuser's prediction, then a translational search | the filter's prediction, the shifts that put a LED on a blob |
| Lost | deep search: 3 blobs and a 4th to check, 20 ms at most | 2 blobs and the IMU's tilt (closed form), 3000 candidates at most |
| Accepted | 6 LEDs, 0.5 px (1 px from a prediction), 1.25 m | 7 LEDs at first, 5 with the heading known, 4 with the place known; 0.6 px (0.9); 1.25 m |
| Two controllers | every hypothesis against both, used blobs taken out | the same: the likeliest pose first, its blobs taken out |
| Without vision | 2.5 s on the IMU | while the filter is sure to 6 cm (~0.4 s in motion), then held, the orientation going on |

What was wrong in our first tracker, and is not here:

- **The IMU's place.** It took the ring's centre for the IMU, 11 cm in front of it: every turn of the wrist was an
  acceleration the position filter could not explain. (q1wmrd gives the LEDs around the IMU since 2026-12-19.)
- **The ring's own shadow.** 18 LEDs are on the ring's outer face and 14 on its inner one, where the ring's wall hides them from
  most sides. A LED of the inner face is now hidden when its ray to the camera crosses that wall (a cone fitted to the LEDs
  themselves, `SetRing`, `Led::Clear`). On two pictures of both controllers it explained 20 of 20 blobs, and 76 % of the
  LEDs expected showed, against 36 % with their angle alone.
- **A first pose believed too fast.** 4 LEDs with a wrong heading kept the right controller lost for 20 s: every search after
  it was held to that heading. How much to believe was measured with 4503 searches whose tilt was made wrong on purpose:
  with blobs within 0.5 px, 4 LEDs were "found" 537 times, 5 LEDs 51, 6 LEDs 17, 7 or more 4 times. Poses are compared by a
  likelihood (each LED expected counts for its blob or against), which includes how far they are from what is known of the
  orientation; one pose in three is searched at any heading, and a likely enough one overturns a heading, the more easily
  the less the controller was followed with it.
- **A controller put down.** Its velocity is zero: the filter drifted away otherwise, and once found 8 LEDs of the other
  controller 25 cm from where it lay.

Checked, in this order, before the headset:

- The recording of 2026-12-20 (240 s, both controllers moved in front of the headset, the LEDs swept 1 / 40 / 80 / 160 and
  half the time hidden, which is no favour), its blobs extracted on the headset (0.45 ms an image; no picture left it) and
  replayed: the left controller found in 2867 of its 3432 frame sets with the LEDs on, the right one in 904 of 2486 (our first
  tracker, with the LEDs' shadow and place corrected: 822 and 396). Searched again with the heading known, the frame sets
  without a pose held the controller in 16 of 2417: the rest are out of sight. No pose with a wrong heading. The filter's
  prediction at a frame set is 0.3 / 0.7 mm from the pose found there (median; 90 %: 2.1 / 3.1).
- Time on the headset: 0.13 ms a frame set while following (p99 1.7), 1.9 ms while searching (p90 8, worst 29: 230 before the
  limit and the early rejections).
- `test_wmr_track.cpp`: both controllers crossing, 30 % of each ring under a hand, 10 lamps, up to 3 times the speed: found in
  more than 93 % of the frame sets, never one for the other; put down, out of sight, a wrong heading, a Touch controller in
  the way, lamps alone.
- `wmr_sandbox.cpp`, the driver's own code in real time with pictures and late IMU samples: both followed in 283 of 283 frame sets,
  0.2 to 0.5 mm and 0.1 degrees off (median), 2.5 mm (95 %); the same at 4 times the speed; found at once after 2 s behind
  the back.

Two threads in the driver: "quest1 wmropt" (blobs, search, its own filters) and "quest1 wmr" (90 Hz: its copies of the filters,
which take the fixes, and the poses to SteamVR), so that a search never holds the poses up. Every 10 s it logs how many frame
sets each controller was found in, with how many LEDs, and the time taken.

### LED brightness, at every frame set (2026-12-20)

`wmr_leds.h` goes at once to the brightness that gives 120 DN (median of the controller's own blobs): q1wmrd says which brightness
lit each frame set (`led_sent`), so the answer is known from one picture, and the two frame sets between asking and seeing don't
make it hunt. Not seen for 3 frame sets: up to the full brightness in 4 more. Measured on the recording: a LED gives ~6 DN at
1 m at brightness 100, gain 4; 399 saturates within ~30 cm only, and saturated blobs are still within 0.5 px. The levels swept
while lost (40 / 80 / 160) were for Meta's tracker, which throws its matches away on large blobs.

### The Touch controllers back to themselves (2026-12-20)

The WMR controllers switched off, the Touch ones were "completely broken" (user, 14:08): "Anomalous blob size" on both, no match,
though the HAL had their own calibration again (its cache, 13:49) and the exposure was Meta's. Tracking restarted without
q1wmrhal: both tracked at once. Meta's tracker had gone on with the WMR controllers' LED model for those hands. q1wmrhal no longer
touches the devices, their calibration or their records, and camtap no longer makes Meta's tracking wait for the WMR IMU.
Taking the library away first made the HAL fail to start (its bind mount leaves an empty file behind, which bionic's linker does
not accept): the unit now preloads it only when it is there.

### The flash put on the exposure by the cameras (2026-12-20, evening)

What went wrong that afternoon, worn, in the driver's "WMR tracking" lines (`light`: the median blob amplitude brought to 1 m and
brightness 100):

- **The exposure at 60 us, gain 3** (nearly Meta's 38 us, tried against the sunlight): light 4 to 7, the left controller never
  found, the right one in 5 to 100 % of the frame sets ("tracks 5 % of the time", user). Back to 400 us at gain 4
  (`q1wmrhal.h`). Sunlight is the blob finder's job.
- **The clock read from fast-polled exchanges only** (3221734, 7324d0f), with the phase measured on the table (-15.5 ms):
  worn, light 7 to 21 for both. Back to the clock of fe33b72, the one in use when the user found the tracking "really good":
  both controllers found in every frame set for about 30 s after q1wmrd starts (light 300 to 1300), then one of them in 0 to
  45 %, light 10, its brightness at the top ("too bright", user). The q1wmrd log shows why. While a controller rests, its
  link is polled slowly and the clock's bounds tighten to 1.9 ms. Once it is polled fast again, those bounds put the
  middle 3.3 ms off, and the flash is 3 ms wide (q1wmr_ledsync.h, TimeSync). No reading of that clock held: four were
  tried that day.
- A brightness cap (80) was tried for a minute and taken out: the user wants the brightness set from what the cameras see,
  as Windows does, and the brightness was only the symptom.

The fix does not read the clock better: it lets the cameras say where the flash is (`wmr_leds.h`, `Phase`).
- **Following the flash:** the driver asks q1wmrd for a phase (`q1wmr_shm::led_phase_us`, in the 4 bytes of padding that
  were there, so the layout and its readers are unchanged). The phase alternates 0.7 ms either side of the one kept.
  Every 6 frame sets a side, the one kept moves toward the side that gave more light: light over the brightness that lit
  that frame set, the phase that lit it read back from `led_sent`.
- **Found again:** not seen for half a second, the controller is looked for up to 6 ms either side, half the time on the
  phase kept, so a controller that was only out of sight is found again at once.
- **Safety:** only the time of the flash moves, never its brightness (LedLevel).

Checked:
- **Unit tests (`test_wmr_leds.cpp`):** the exposure gets all of the flash within 1.3 ms of its middle and a hundredth
  beyond; two frame sets between asking and seeing.
  - Off by ±1, ±3.3 or ±5 ms: found in 100 % of the frame sets 3 s on, within 0.5 ms of the middle.
  - Out of sight for 3 s: found again in the first frame sets.
  - A minute of ±30 % noise and 7 % lost sightings: within 0.73 ms.
- **`wmr_sandbox.cpp`, the driver's whole code with the same flash model:** both clocks' readings jump by 3.3 ms at
  b + 5 s.
  - Without the lock: 17 to 20 cm off and the LEDs at 399, the afternoon's failure.
  - With it: both followed, 1 to 4 mm (95 %), brightness 13 to 40, also at 3 times the speed and in the daylight room.
- **On the headset:** installed (q1wmrd, driver), not yet seen with the controllers on.

### The binding and Test Controller pages (2026-12-20, evening)

The user saw the Steam UI crash on SteamVR's Test Controller page with these controllers. Its code reads
`SelectedControllerTypeInfo.input_bindingui_right.transform` without checking that the field exists
(`controllerbindingui.js`). Our two WMR profiles had no `input_bindingui_left/right`, and the Frame's SteamVR has no
other profile for `holographic_controller` or `hpmotioncontroller` (no WMR driver), so the page threw.
- **The pictures:** both profiles now have the pictures of the Windows Mixed Reality driver for SteamVR, taken from the
  user's PC with their approval (AGENTS.md section 3). The same files are in the Oasis driver. `motion_controller.svg`
  is for the reference and Samsung controllers, `hp_motion_controller.svg` for the G2. As in Microsoft's profiles, they
  are drawn for the left hand and the right one gets `transform: scale(-1,1)`.
- **The points:** each control has its `binding_image_point`. The page reads points in pixels of the picture's
  natural size, its height scaled. `motion_controller.svg` had only a viewBox (800 x 1160), and Microsoft's points
  for it are in hundredths of its width. So the SVG got `width`/`height` and the points were multiplied by 8.
- **The Windows button:** Microsoft gives it no point; it was placed by drawing every point over the two pictures.
- **Legacy bindings:** `quest1_wmr_legacy_bindings.json` and `quest1_wmr_g2_legacy_bindings.json`, our own, in the
  layout Windows Mixed Reality uses: axis 0 the trackpad, axis 1 the trigger, axis 2 the thumbstick. The G2 has no
  trackpad, so its thumbstick is axis 0 too.
- **G2 fallback:** SteamVR applies its own `default_hpmotioncontroller_remapping.json` to the G2, so games
  without G2 bindings take their Touch ones (a `fallback_controller_type` in our profile was ignored: SteamVR takes one
  or the other, and warns).
- Checked on the headset with `wmrfake`: SteamVR loaded the legacy bindings for every application, with no error.
  The Test Controller page itself is for the user to open.

The dashboard's own bindings for these two types come from SteamVR (`resources/config/vrcompositor_bindings_holographic.json`,
`..._hpmotioncontroller.json`): an application's bindings win over a driver's. So `quest1_wmr_*_vrcompositor_bindings.json`
are not used. SteamVR's also toggle the dashboard with the Windows button, but they have no recenter on a long press.

### Steam Link VR (2026-12-20, evening)

- **What the PC accepts:** its `driver_vrlink.dll` takes Frame, Touch, Pico, Vive Focus 3 and PS VR2 controllers only
  ("[SVLController] Activate Error: Unsupported controller type", read in the DLL's strings). It has no WMR type, and
  Valve's driver is not ours to change. So vrlink shows the WMR controllers to the PC as Touch controllers, the type
  Microsoft's own G2 profile falls back to.
- **Nothing was sent before:** vrlink sends nothing for a controller without a legacy controller state, and the WMR
  types had no `vrlink.client` binding. They have one now, in the Touch one's layout.
- **The hands:** `quest1_vrlink.c` told the hands apart by "Left"/"Right" in the model, which a WMR model lacks
  ("WindowsMR: 0x045E/0x065B"), so they got no identity. The serial is read too now (`quest1_vrlink_role.h`,
  `test_vrlink_role.c`).
- **The controls:** vrlink reads them by their Touch paths. The G2 has the same ones (A, B, X, Y, stick, trigger, grip).
  The reference and Samsung controllers have no A/B/X/Y: their trackpad and menu button reach the PC only through the
  legacy state. Feeding them into those slots means hooking vrlink's ReadPathBatch too, to do with a stream to test
  (the PC's SteamVR is the user's).
- Not yet tried with a stream.
- Tried with a stream (user, 2026-12-20 evening): the controllers were too low on the PC, the grip did nothing and the
  trackpad gave no A / B. Fixed:
  - **The place.** The PC draws a Touch controller from the Touch's raw frame; a WMR controller's pose is its grip, so the
    Touch's origin sat in the fist, 10 cm behind and 20 degrees under. The shim appends inverse(GripInRaw) (the Quest render
    models' openxr_grip, controllers_xr.cpp) to a WMR controller's driver-from-head part before vrlink reads it
    (`quest1_vrlink_grip_to_touch`, `test_vrlink_role.c`: the Touch raw frame's grip is the WMR grip again).
  - **The grip.** vrlink reads the Touch's grip value; the reference controller had a click only. Every WMR controller
    has `/input/grip/value` now (0 or 1 on the reference and Samsung ones).
  - **The trackpad.** The reference and Samsung controllers get the Touch's `/input/a|b/click|touch` (`x|y` on the left),
    from the half of the trackpad the thumb is on, the lower one A or X, with a hysteresis of 0.15 across the middle
    (`wmr_pad.h`, `test_wmr_pad.cpp`). They are not in the input profile: games on the headset keep the trackpad.
  - Checked: SteamVR creates the components without a warning (a simulated G2 and Odyssey); the stream again is the user's.

### A lost controller kept with the head, as Meta's tracker does (2026-12-20, evening)

Until then a controller the IMU no longer placed (its position's uncertainty over 6 cm, about 0.4 s after the cameras lost
it in motion) was held where it was in the room, as Windows does (user, 2026-12-18: no arm model's guess). Worn, the user
missed what Meta does with the Touch controllers: "no Meta prediction when it loses the tracking". Meta's tracker
dead-reckons a lost controller for a time that depends on its speed, then gives it a "3dof fallback pose" kept with the
body. `wmr_lost.h` does the same from the last placed position and velocity:
- **Going on:** the controller goes on in its direction, its velocity fading with 0.15 s, 25 cm at most, so a
  controller swung out of view does not stop dead.
- **With the head:** it keeps its place relative to the head's position and heading. Yaw only, so a nod does not swing
  it. Turning round does not leave it behind in the room.
- **Orientation:** it stays the IMU's. Found again, the difference fades out in 0.06 s, as before.
- **Fix on the way:** a controller connected but not placed yet was shown at the room's origin. It is reported out of
  range now.

Checked: `test_wmr_lost.cpp` (going on and stopping, the 25 cm cap, a 90 degree turn of the head carrying it round at the
same distance, a nod, a roll and looking straight down not moving it, a step aside moving it, the head unknown holding
it in the room); wmr_sandbox's 21 checks. Installed; to be judged worn.

Removed the same night: a model of ours, not Meta's prediction, and the user refused it. Meta's own tracker now carries a
lost controller on ("Meta's prediction for a lost WMR controller", below).

### The optical thread's time (2026-12-20, evening)

Worn that afternoon, a frame set took 18 to 23 ms of the 33 between them (worst 75), and 10 to 35 % came late.
Profiled on the headset: perf, `wmr_sandbox` built for it with the daylight room picture, on CPUs 4-7 like the driver's
thread. A frame set took 15.3 ms. The blob finder took 59 % of it, 19 % in `std::nth_element` for the tiles' medians.
`atan2` in `MatchLeds` took 12 %, one per LED and blob pair.
- **The tiles' medians:** median and median deviation by counting. When more than half the samples are within 1 of the
  median, the deviation is 0 or 1 and is read from the first count.
- **The dark rows:** the scan takes the maximum of 16 pixels in one NEON instruction.
- **The LED matching:** a dot product turns away the pairs farther than the match radius before the angle is computed.
- **Result:** the same blobs and matches (exact tests in `test_wmr_track.cpp`), 10.9 to 11.8 ms a frame set, 0 or 1
  late in 300.

### Both controllers lost when the memory ran short (2026-12-20, evening, issue #150)

Worn, a stream started at 17:45 and 17:48: both controllers dropped each time, with "Frame reassembly failed (-12)" in the
kernel's log 649 and 379 times, the Wi-Fi driver failing its own receive buffers at the same moments ("NBUF alloc failed").
hci_uart's QCA protocol takes a buffer for each frame from the UART with GFP_ATOMIC (`h4_recv_buf`); when that failed, the
rest of the UART buffer was dropped in the middle of a frame, the stream lost its framing and bluetoothd closed both HID
links. (Not a sign of it: "ACL packet for unknown connection handle 3804". 3804 is 0x2EDC cut to 12 bits, the handle on
which the WCN3990's firmware sends its own debug log; newer kernels pass it to the diag channel. It comes every few
seconds while controllers are connected, memory short or not: 689 times in 2 hours on 2026-12-20, none of them a drop.) `kernel/bt-rx-reserve.patch`: a
failed allocation takes a buffer from a reserve of 32 (about 75 KB), refilled by a work item that may sleep and reclaim.
`vm.min_free_kbytes` was already 48 MB there: the atomic reserve itself had run out.

Checked: the kernel built and booted (the boot image as before, only the kernel changed), Bluetooth up. The stream with two
controllers and the memory short is the user's check.

The issue's check (2026-12-20, 23:56, to 00:10, unworn): Steam restarted 10 times, 80 s apart, through the restart lock, with
SteamVR running and both WMR controllers connected. Both stayed connected (no "controller gone" from q1wmrd, no disconnect
in vrserver's log), and the kernel logged no "Frame reassembly failed" over the run nor over the 6-hour boot before it,
worn sessions with the controllers included. What it does not show: the memory never ran short. MemAvailable stayed at
426 MB or more (253 MB at the drop of 15:04), and the boot had no failed atomic allocation at all ("NBUF alloc failed" 0
times), so the reserve itself was not needed. The kernel has no fault injection (`CONFIG_FAULT_INJECTION` is off) to
force the path, and starving the headset on purpose risks a freeze. If both controllers drop again with "Frame
reassembly failed" in the kernel's log, the reserve was too small or not reached: reopen issue #150.

### The controllers under load: real-time threads (2026-12-20, evening)

Worn: "as soon as the headset starts lagging, the controllers just die" (user). The driver's two WMR threads and q1wmrd's
controller threads were normal threads, on CPUs 4-7 with Steam's web helpers, SteamVR and the stream. Reproduced on the
headset with `wmr_sandbox` (its simulated cameras and controllers made SCHED_FIFO 20, as the hardware and q1wmrd they stand
for) and 8 busy loops on CPUs 4-7, 20 s each:

| | frame sets in 10 s | time a frame set | late | checks |
| --- | ---: | ---: | ---: | --- |
| normal threads | 31-46 of 300 | 134-231 ms (worst 1063) | 18-20 | 0 of 7, 14-24 cm off |
| SCHED_RR 1 / 2 | 300 | 6.5 ms (worst 14) | 0 | 7 of 7, 0.2-0.5 mm off (median) |

Now "quest1 wmropt" is SCHED_RR 1 and "quest1 wmr" SCHED_RR 2 (vrserver has CAP_SYS_NICE; the frame's path is at 50, Meta's
tracking at 48 and up), and q1wmrd's controller threads SCHED_FIFO 20 (below vrlink's 40). Idle, a frame set took 14-15 ms on
the headset against 6.5 under load: the busy loops held the CPUs at their top frequency.

### The hands mode and the hotswap (2026-12-20, night)

Worn: "Switch to hand tracking" from the quick menu with the WMR controllers left them shown, in 3DoF (the cameras serve
the hands then, so our tracker lost them), while the hands came (user). The automatic switch never went to the hands while
one was connected (a rule of 2026-12-18). The user asked for the Touch controllers' behaviour, Touch and WMR mixed included,
and for a hotswap: with both controllers of one hand there, a press on the one put aside takes it.
- **Put aside** (`Quest1WmrSetIgnored`): the WMR device is reported disconnected to SteamVR, its LEDs go to the lowest
  brightness (5, one step: no ramp), the optical thread stops looking for it. Still connected, still read: its buttons and
  IMU go on. In use again, it is looked for afresh, and the press that took it is not given to the game.
- **The hands mode:** both kinds of controller are put aside and the hand is the Touch device of its side (as before).
  A WMR controller ends it as a Touch one: with the manual switch a new press (a press already held when the hands came
  does not count), with the automatic one also picking it up (over 0.5 rad/s for two updates). It lets the hands come
  automatically once put down: the firmware's rest (its reports slow down) for 1.5 s, or two seconds of IMU samples that
  say it lies, not that a hand holds it, with nothing pressed (docs/hand-tracking.md, 2026-12-23; until then under
  0.03 rad/s for 2 s), as the Touch controllers. Its last tracked place counts as where a controller was put down, so the hand
  that holds it is not taken. One that connects brings the controllers back, as before.
- **The hotswap** (`WmrHotswap`, wmr_mode.h): only where a WMR controller takes the place of its side's Touch one (the other
  hand has a controller). A press of a button, or the trigger or grip pulled halfway, on the one put aside takes it: not a
  touch, a stick push or a motion. The press must start after 0.3 s with nothing pressed on that controller, nothing pressed
  on the one in use for 0.5 s, and 1.5 s after the last change. A WMR controller turned on is taken; a Touch controller
  that wakes is not until it is pressed. The Touch controller put aside is muted and no device, as before (it is no longer
  put to sleep: bbccfdf).

Checked on the headset with `tools/headset-dev/wmrfake.cpp` (now with a script of timed presses, rest and turn rates, a
print of the LED brightness the driver asks for, and `setbool` for a SteamVR setting), SteamVR running, nobody wearing it:
- the quick menu's hands with two WMR controllers: both disconnected in SteamVR, LEDs at 5, the Touch devices up as the
  hands; the right trigger 8 s later: the WMR devices back, LEDs to 100, the Touch devices gone;
- the automatic switch (set on for the test, then back off): moving, then still and at rest: the hands in 1.7 s; a turn of
  the left one at 0.8 rad/s: the controllers; at rest again: the hands; the right trigger: the controllers;
- the right WMR and a simulated press of the right Touch's A: the Touch one in use, the WMR one disconnected, LEDs at 5;
  the WMR trigger: back to it; a Touch press 0.6 s later: nothing (the cooldown).
- `test_wmr_mode.cpp`: the hotswap's rules (the cooldown, a button held through a wake-up, the one in use pressed 0.2 s
  before, a press 0.1 s after a release, connections and disconnections).

### The Touch controllers' LEDs kept out by their model (2026-12-20, night)

Worn: "the tracking tends to drop when the controllers are very close, above all with a WMR and a Touch" (user). Meta's
tracking flashes the Touch controllers' LEDs on the same exposures as the WMR ones, and since 2026-12-18 (a WMR controller
taken for a Touch one) every blob whose ray passed within 15 cm of a Touch controller's grip was kept out. A cylinder along
each camera's line of sight, not a sphere: a WMR controller beside the Touch one, or in front of it or behind it, lost its
own LEDs.

Reproduced in `wmr_sandbox` (new modes: `close`, the two WMR rings 13 to 25 cm apart; `touch`, the right hand a Touch
controller there, its LEDs drawn in the same frames and its pose given as Meta's tracking gives it; `touchonly`, the same with
the WMR controller never in sight, which counts the times it is "followed"):

| | close, 2 WMR | touch: found | touch: out of sight and back | touchonly: followed |
| --- | --- | --- | --- | --- |
| before | 100 %, 95 % within 2 mm | 262 of 283 frame sets | not found again: 95 % 30 mm off, worst 71 | 0 |
| blobs kept, a WMR pose refused there | | 100 % | found | 6-7 (7-12 of the Touch's LEDs) |
| now: its LEDs kept out by its model | 100 % | 100 %, worst 4 mm | found, 95 % within 1 mm | 0 |

So the two WMR controllers close were never the problem; a Touch controller was. Now (`wmr_touchleds.h`):
- **Its model:** the calibration the sensors HAL keeps for each controller, `/data/vendor/misc/sensors/controllercal/<id>`
  (readable by all; 15 LEDs on the Quest 1's Touch controllers), the hand's id from q1trackd's `/run/q1track/controllers`.
- **Its pose at the capture:** the controllers' update gives Meta's pose of it (OpenXR local space) at each update;
  the optical thread takes it between the two around the capture.
- **Kept out:** each of its LEDs a camera can see is placed there, and the blobs within 4 px of one are no WMR controller's.
- **The model's frame:** four are tried (as given or from its `ImuPosition`, the axes as given or with y and z negated
  like the WMR configurations'); the one whose LEDs land on blobs is used (the sandbox: 96-98 % for the right one, under
  10 % for the others), and at least half must. The "WMR tracking" log gives the share for each, every 10 s.
- **Without a model or a fit:** a WMR ring is refused within 7 cm of its grip, and within 25 cm it needs 12 LEDs from a
  search, 6 from a track (a WMR controller in sight gives 25 to 30).

Checked: the sandbox's 21 checks; `close`, `touch` and `touchonly` at 1 and 3 times the speed, on noise and on the daylight
room's picture; `test_wmr_touchleds.cpp` (the calibration's format, the ids, the pose between samples, the marking);
`test_wmr_track.cpp` (a pose where a Touch controller is is still refused). On the headset the model is read; the frame the
real controllers' poses are in is to be seen with one awake in front of the cameras.

### Meta's prediction for a lost WMR controller (2026-12-20, night)

The user: a WMR controller out of the cameras' sight must be carried on by Meta's own prediction, as a Touch controller
is. No model of ours: no arm model, nothing kept with the head. So the WMR controller stands in for its hand's Touch
controller in Meta's tracking, under that controller's id and with its calibration. Meta's tracker follows it as it
follows a Touch controller, and goes on with it the same way when it is out of sight:
- **The list (`q1wmrhal`, in the sensors HAL):** the hand's Touch controller is listed connected, at rest when the WMR one
  is. The real one is put to sleep once it has been awake for 3 s (its LEDs would be a second set of that model), from
  the HAL's device thread. A press on it still reaches Meta's software, and the hotswap takes the hand back.
- **The IMU (`q1wmrhal`):** the WMR controller's samples are given as that Touch controller's records, in its IMU's raw
  axes (`raw = M^-1 (model - bias)` from its calibration, `q1wmr_hal_to_raw`). The real one's IMU records are dropped.
- **The LEDs (`camtap`, in trackingservice):** the driver writes, for the coming CONTROLLER captures, where the Touch
  controller's LEDs would be with the WMR controller's pose (`/dev/shm/quest1-vtouch`, `q1vtouch_shm.h`; `wmr_vtouch.h`
  draws them: peak 60-230, a sigma from the distance). camtap holds each CONTROLLER frame set until the WMR IMU is 6 ms
  past its capture (25 ms at most), then draws them into a copy of the frames Meta's tracker gets.
- **The pose (the driver):** while our tracker is sure of the controller, ours is shown. Once it is not, Meta's pose of
  that Touch controller is: its OpenXR grip pose, put back on the WMR controller by a link learnt while both were sure
  (`q1vt::Link`, 11-13 deg and 10-25 mm: the grip is not the model's frame). A change of source fades out as before.
  Without a Touch controller paired on that hand there is no place in Meta's tracking: the controller is held where it
  was.

Five things went wrong on the headset, each fixed and in a test:

| What was seen | Cause | Fix |
| --- | --- | --- |
| both hands' stand-ins off and on again every few seconds; Meta's pose then up to 0.4 m off | q1wmrhal read the driver's file while it was being written, and took a failed copy for "nothing on" | it copies the header alone, and a failed copy keeps the last decision for 300 ms (`q1vtouch_read_head`, `q1vtouch_keep`; `test_camtap_pick.c`) |
| Meta's sensors HAL aborted at the stack's start ("Fragmented controller info ...; expected fw version empty"), and the cameras stayed without frame sync | a Touch controller not awake since libsyncboss started is listed without its versions; listed connected so, the HAL aborts | its information is kept from when it was seen, in `/dev/shm/quest1-vtouch-pads`, and given; no stand-in without it (`q1wmr_hal_info_*`; `test_q1wmrhal.c`) |
| one hand off and on again while in use | a moment's gap in what the stand-in needs | off only once it has wanted to be for 0.5 s; the log says why (`q1wmr_hal_vt_step`) |
| hidden, the controller was "held", not carried on by Meta | unworn, the controllers' update gives Meta's pose 10 times a second; a pose 0.1 s old reset the link | the link learns from Meta's fresh poses only (20 ms), is forgotten when Meta lets the controller go or says nothing for 1 s, and Meta's pose is used up to 0.25 s old (wmr_sandbox's `standin10`: 63 mm off before, 4 mm now) |
| after the hotswap from the real Touch controller, Meta's pose 0.26 to 1.3 m off | Meta's tracker went on from where the real one was and never found the drawn LEDs | the Touch controller is listed disconnected for 0.5 s as a stand-in begins: Meta's tracker starts it over (`q1wmr_hal_vt_step`) |

**No pose of Meta's after a restart of its stack (2026-12-23, found with the made-up Touch controller; every controller had it).** The HAL
listed ours, its calibration was asked for, 500 IMU records a second went in, and Meta's tracker had 0 poses: each `onStatus` of ovrstub
ended in `BR_DEAD_REPLY`. trackingservice finds ovrstub's `OVRRemoteService` as it starts, registers its callback there, then puts a
service of its own under the same name ("ALREADY REGISTERED, OVERRIDE"), for libossdk. When it ends, the name is gone with it: the next
trackingservice found nobody, and was told of no controller until the headset restarted. ovrstub registers its own again half a second
after trackingservice's end (`ovr_remote_gone`). Worn, two restarts of the stack in a row: the callback registered each time. Then the WMR
controller, with no Touch controller on: 812 poses of Meta's in 10 s, 324 to 490 seen by the cameras, 11 mm (median) from ours, carried on
for 4.9 to 5.7 s of each 10 s.

A restart of Meta's stack with nobody wearing the headset can leave the cameras without frame sync ("stale frame sync",
"Frame marked invalid by frame time stamper") until the panels come on (hand-tracking.md, 2026-12-02); that was not these
libraries: putting the headset on for a few seconds brought the head back each time.

Measured on the headset, the WMR controllers moved in front of it by hand, then each hidden behind the back for 5 s (the
driver's "as a Touch one for Meta's tracking" line, every 10 s per hand):
- Meta's pose of the drawn Touch controller 9 to 19 mm from ours before the link (the grip offset), 0.2 to 7.5 mm through
  it (median);
- hidden: 3.1 to 4.0 s of each 10 s carried on by Meta's tracker, 0.0 s held (before the last two fixes: 4.3 s held);
- after a hotswap from the Touch controller and back: Meta's pose 13 mm from ours within a second.

The user checked it worn: the hotswap and the controllers carried on out of sight, "all good". wmr_sandbox's `standin`
mode (Meta's pose there is the truth): drawn spots 0.13 px from the truth's, the controller hidden carried on 0.3 mm off.

Left: for about a second after a hotswap the link is not learnt yet (10 poses), and a controller hidden then is held.

### The sensors HAL polled SyncBoss every 5 ms (2026-12-21)

A CPU census of the headset at rest, WMR controllers off: Meta's sensors HAL took 19 % of a core and wrote ~316 lines a
second into the journal (it lives in RAM, 64 MB: it held only 12-15 minutes). Its controller thread (`CtrlStChanger`)
asked SyncBoss for the controller list every 5 ms and logged "Reporting controller info" 60 times a second, always with
the same change token, 153092144.

libsyncboss' `syncboss_input_wait_for_device_change_and_enumerate` ends with a call to `syncboss_input_enumerate`
through its own PLT (read in its code), so that call lands in q1wmrhal's wrapper too. That wrapper added our part of
the generation (the stand-in changes, `g_vgen << 20`), and the wait's wrapper added it a second time: 153092144 is
libsyncboss' 48 plus 2 x 73 << 20. The HAL then waited for a generation libsyncboss never had, and every wait returned
at once, from the first stand-in change after a start of Meta's stack until its next restart.

The wrapper now passes the call through untouched on the thread that is inside libsyncboss' wait (its thread id is kept
around that call); the wait's wrapper adds our part once. `src/q1track/test_q1wmrhal_wait.c` includes q1wmrhal.c with a
libsyncboss that ends its wait the same way: the old code gives 153092144 and waits that return at once, the new one
waits its whole time with the generation unchanged, and still sees a change of the list and of a stand-in.

On the headset, after the restart of Meta's stack (panels on for it, bench drop-in at brightness 2): the new library
mapped in the HAL, 5000 of 5000 head samples valid, 14 journal lines a second instead of 316, the HAL at 16 % (19.4 %
before; most of the rest is its IMU stream thread, `SBEventHandler`), `CtrlStChanger` near 0. The case itself needs a
stand-in change, i.e. a WMR controller in use: to check the next time they are (`journalctl | grep -c "Reporting
controller info"` over a minute stays small).

## Left to do

- The flash phase lock worn: the "WMR tracking" lines give `flash at` (the phase kept) and `looking` (frame sets spent
  looking for it).
- Our own tracker worn, both controllers; the cameras' gain (4 now; 8 and 12 to compare: Windows uses 16).
- Next to the Touch controllers: which one SteamVR gives each hand role (both have the role hint).
- Steam Link VR: tried with a stream; the reference controller's trackpad and menu button in the Touch A/B slots.
- The dashboard's WMR bindings are SteamVR's (no long press to recenter).
- The CPU time of the driver's two threads with both controllers, on the headset.

## A lost controller stays where it was lost; the hand it is given (2026-12-21)

Worn, two reports:

- "Meta's prediction works badly: each time it loses the tracking the controller teleports to a random place; it must
  stay where it lost it." At each change of source the shown place faded to the new source's in 60 ms, so a loss moved
  the controller to Meta's own place for it, wherever Meta's tracker had it: in one 10 s window Meta's tracker had seen
  the stand-in in 55 of its 781 poses (`Meta's poses ... tracked`), the rest its IMU-only prediction. `q1vt::Shown`
  (`wmr_vtouch.h`) now keeps the offset at the switch for as long as Meta's tracker carries the controller: it stays
  where ours lost it and moves only as Meta's prediction moves it; at the other changes (found again, held) the
  difference fades as before. Each change logs how far the new source is from the shown place and how long ago Meta's
  tracker saw the controller (the first one after the install: lost 47 mm off, Meta's sight 3.8 s old; found again
  0.4 s later 252 mm away). Test: `test_wmr_vtouch.cpp`. User, worn: "the WMR controllers are fine".
- "With just the left WMR controller it is the left Touch in Steam Link VR, until it randomly becomes the right one." The
  driver log: "the right hand in SteamVR", then "the left hand" 10 to 30 ms later, each time. The right Touch controller
  was asleep on the table: listed by libossdk, without a pose. When q1handsd's shared memory could not be read for one
  update (a copy during its write, or an update over 300 ms old), the listing fell back to "a pose within 5 s": the
  right hand counted as empty for that update, and `WmrTakesOtherHand` gave the WMR controller SteamVR's right hand.
  `ListedWithoutQ1handsd` (`wmr_mode.h`) keeps the last answer while q1handsd was read less than 5 s ago. Test:
  `test_wmr_mode.cpp`.

## The stand-in drawn with the wrong model (2026-12-23)

Worn, two reports: "when it loses the tracking, its rotation goes wrong", then "Meta's prediction is gone, it flies away and then only
turns in place". The log had the link learnt at 168.5 and 176.6 degrees (4 to 13 in truth), and Meta's pose of the stand-in up to 1.5 m off.

The cause was ours, and came with the Quest 2 controllers. A WMR controller stands in for its hand's **Quest 1** Touch controller, but the
driver drew the LEDs of the hand's **first** controller in `/run/q1track/controllers`. With a Quest 2 controller paired on that hand too,
even off, it was that one: Meta's tracker looked for one model in the picture of another, took it the wrong way round or not at all, and
predicted from that.

- `q1touch::HandId` (`wmr_touchleds.h`) now has two answers: the Quest 1 controller stood in for (drawn for Meta's tracker), and the
  connected one, of either type (its LEDs kept out of the WMR tracker's blobs).
- What each side sees does not change: SteamVR a WMR controller (reference or G2), Meta's tracker and vrlink a Quest 1 Touch one.
- Checked in `wmr_sandbox`'s `standin` mode, with a Quest 2 controller off and listed first: spots 38.3 px from the truth's before (95 %),
  0.55 px now. Test: `test_wmr_touchleds.cpp`. Worn: to be checked.

Before the cause was known the turn out of sight was made our filter's own: the IMU's from our last fix on, the same samples that Meta's
tracker is given, with no step at a loss. That stays; Meta's prediction gives the place alone. The learnt turn stays in the log line: far from
4 to 13 degrees, Meta's tracker has the wrong model again. Test: `test_wmr_vtouch.cpp`.

## A controller at rest stays where it is (2026-12-23)

Worn, "for a while now": as it goes to sleep, a WMR controller teleports lower instead of staying in place. The driver's log showed only what
came after; the place SteamVR had for it, written every 10 ms, showed the fault: still at 1.453 m, then a fall that gained 10 m/s in each
second, 0.98 m and 1.55 m/s down 0.27 s later, and then a turn of half a degree a second for as long as it slept.

**A controller at rest switches its motion sensors off, and its reports go on with six zeros.** `q1wmrd` took them for samples: no gravity is
a free fall, and a gyroscope at 0 less its learnt bias is a slow turn. `q1wmrd` said "at rest" only after 20 slow reports, a second later. In
that second the driver's filter fell, and so did the Touch controller it stands in for, in Meta's tracker.

- `SensorsOff` (`q1wmr_proto.h`): all six at 0. The controller is at rest at that report, and lies where it was, turned as it was: no turn, no
  acceleration, nothing for the orientation filter. Meta's tracker gets no more records, as from a Touch controller put down.
- Before the cause was known the driver was changed too, and keeps it (`q1vt::Shown`): held means where the controller is shown, not where our
  tracker saw it last (263 to 356 mm away in that evening's log); at rest it is held whatever the trackers say; without motion for 0.3 s it is
  not given to Meta's prediction. The log says how far Meta's prediction took it at each change.

Tests: `test_q1wmr.cpp`, `test_wmr_vtouch.cpp`. Worn: "the sleep is good".

## A Touch controller of our own for Meta's tracking (2026-12-23)

Until now a WMR controller borrowed its hand's real Quest 1 Touch controller for Meta's tracking: its id, information, IMU calibration
and LED model. So Meta's prediction needed one: none for somebody with WMR controllers only, none after a restart until the real one had
been switched on (what was known of it was in `/dev/shm`), and with a Quest 2 one paired on the same hand the models got mixed up. The
user: it must work without any Touch controller, and nothing but Meta's tracking service may see it.

**One made-up controller a hand** (`src/q1wmr/q1vtouch_model.h`): an id, a ring of 15 LEDs of our own on which no part looks like another
nor like the other hand's, and a calibration whose IMU is the identity. Nothing of Meta's or of a real controller is in it.

| Piece | What it does |
| --- | --- |
| `q1wmrhal` (sensors HAL) | While the driver says the hand is on: adds it to libsyncboss' list, answers for its calibration and its LEDs, gives the WMR controller's IMU as its records. It is listed disconnected first, until the HAL has been given that list, 0.5 s at least. Once listed it stays, disconnected when off, until the HAL restarts |
| The hand's real ones (Quest 1, Quest 2) | Listed as not connected, their motion dropped. Their buttons go on, as ours'. A Quest 1 one is put to sleep, as before |
| `/dev/shm/quest1-vtouch-hal` | What `q1wmrhal` tells the driver: when ours was listed, whether a real one is connected, when one was pressed |
| `driver_quest1` | Draws its LEDs, for a WMR controller alone too. A hand has a Touch controller when the HAL knows a real one, whatever libossdk lists. Ours is no device in SteamVR, nor a kind of controller |
| `fakelogd`, `ovrstub` | It is in `/run/q1track/controllers` for `ovrstub` to announce it, beside the real ones; `q1pairing` (Steam's page, our settings page) and the driver leave it out |

- **A lone WMR controller keeps its hand.** libossdk lists ours as a Touch controller: taken for a real one, that is "a Touch and a WMR
  controller of one side", and the WMR one goes to SteamVR's other hand. Hence the HAL's word, also for the 10 s in which libossdk may still
  have ours after it went.
- **The hotswap no longer needs Meta's tracker.** `q1trackd` holds a controller's buttons back until Meta's cameras have tracked it once:
  with ours not found, a press on the real one was lost. The HAL sees the press itself and says so.
- **What Meta's tracker expects is drawn.** The calibration says that a LED shows within 85 degrees, fully within 80; the driver drew
  them within 70. In `wmr_sandbox` 15.7 % of the LEDs Meta's tracker expects were missing, 1.0 % now. Told of more LEDs than show, its
  matching runs out of time (2026-12-20, above).
- **One Touch and one WMR controller of the same side, nothing on the other:** a hand each, as before; the real one has the place in
  Meta's tracking, and a lost WMR controller is held.

Read in the sensors HAL's code, for the made-up one: it asks for a calibration at each list as long as its cache file is not there (8 bytes
of length, then the text, 8192 bytes at most); a connected controller without an expected firmware version aborts it; what it logs as
"revision", which `fakelogd` takes for connected, is the entry's `desc`.

### Why Meta's tracker may not lock on, and what starts it over (read in `libtrackingengines`)

On 2026-12-23, 22:12 to 22:21, the right LEDs were drawn and Meta's tracker still did not follow: its attitude 25 degrees off gravity for
25 s with the controller still, the samples right, its accelerometer bias about 1.5 m/s^2.

- A controller's object lives in the engine by its id until the service ends. **Disconnected in the list, it is deactivated, and both
  its filters start anew**, attitude and 6DoF, the same calls as when it is made. Asleep does not do that.
- A gap in the IMU resets the attitude filter alone: partly over a first limit, wholly over a second. Over 1 s the 6DoF filter only asks for a
  new start, which waits for a pose from the matching.
- **Such a new start keeps what the filter had learnt, the accelerometer bias included**, after a lost track or a "Too large
  Mahalanobis distance". It is dropped after "Flyaway detected" only, or with the last vision update over 5 s old.

So a bias learnt from the wrong LEDs, or from the false free fall at each sleep, could outlast both fixes until the service or the hand's
stand-in started again. That fits what was seen; it is not proved, and 1.5 m/s^2 alone makes 9 degrees, not 25. Ours starts with a
disconnection, under an id no spoilt filter has.

What else could keep it from locking on: LEDs expected and not drawn (above); the WMR controller's own LEDs, 32 of them, in the same
frames right where ours are drawn, saturated when close ("Anomalous blob size detected" drops all matches). If it happens again, those are to
be painted over in `camtap` before ours are drawn: the driver knows where they are.

**Done the same evening, worn with WMR controllers only:** with no real Touch controller on, `camtap` gives Meta's tracker a dark
picture with our LEDs alone (`q1vtouch_base`): 250 of 250 frame sets, no "Anomalous blob size detected" since. Meta's place for the
controllers was then 0.2 to 15 mm from ours (median of 10 s, both in sight). A real Touch controller on, for the other hand say, still
leaves the camera's picture as it is, the WMR controller's LEDs included.

**With one controller only, Meta's tracker does not carry it on as with two** (the user, worn, the same evening): "no prediction" for an
hour of tries with the left one alone, there at once with both on. A single Touch controller does the same on Meta's own system, says the
user, so nothing is made up for it.

### The controller's clock known to 5 ms instead of 2 (looked at, not changed)

`TimeSync` run on a simulated link with the queues measured on 2026-12-20 (reports 9 ms more when polled fast, packets 3): connected while
already polled fast, the offset is really 3.0 ms off, 1.5 with half the queue, 0.0 after a rest or a slow start. About half of what the
error is above its best: at 5 ms the samples are dated some 1.5 to 2 ms late or early, a degree in a fast turn. That alone does not explain
the drops the user saw.

The cameras measure it: the flash phase the driver finds ("flash at" in the "WMR tracking" line) moves by the same amount. To do
before any change: compare it in a start at 5 ms and one at 2 ms. If it moves with the error, `q1wmrd` can take the difference off the
samples' dates (`led_phase_us` is in its shared memory already).

### A controller that flew away to infinity (2026-12-23)

Worn: "the right one flies away to infinity". The driver's log: put down at 23:35:24, picked up six seconds later, "followed, 1.6e20 mm
from where it was shown", then found by the search and lost again 30 times a second for 75 s, its Meta's place unused all that time.

Two faults of `HandFilter` (`wmr_fusion.h`), both ours:

- **Its covariance blocks went unsymmetric by rounding**, and that part grew at each update, fastest at rest. Reproduced on the PC with
  random runs (moved, at rest, silent, seen or not): in 1 of about 360 a variance went negative or the place left for good. The blocks are
  made symmetric again after each step: none in 30,000 runs, the error while followed unchanged (10.7 mm against 10.8, on those
  runs' noise).
- **A search's fix kept the accelerometer bias learnt**, whatever it was: started again at the right place, the controller left at once.
  One over 2 m/s^2 is no longer kept.

`test_wmr_track.cpp`, TestSound: fails with the filter as it was. Worn that night, 90 s: picked up from rest once each, neither flew
away. The left one, which "drops as it changes camera" before, was followed in 83 to 92 % of the frame sets of the last 50 s (5 to 71 % before), out
of sight once; the user no longer sees the fault. The gestures were not the same, so that the filter was its cause too is not proved.

### A controller that stood still, only its buttons working (2026-12-27)

Worn: a WMR controller laid on the wearer's legs for a minute, then taken again, did not move any more, not even turn, while its buttons
worked. Its IMU's samples came as usual (200 a second, 10 ms old, turning with it). From the second it woke up the optical thread had
half its usual work: no search was run. Off and on again, it was back.

**Cause.** A controller at rest can start its clock again. `TimeSync` (q1wmr_ledsync.h) counts that clock's 32-bit ticks on: a smaller
number was read as the counter having gone round, up to 429 s later. The two bounds of the offset were then the old one and one minutes
away, and half of that went into the samples' dates until the bounds had been crossed for 100 reports, half a second. `HandFilter::Imu` takes no
sample older than its newest: with that one dated minutes ahead, it took none for as long, in the shown pose's filter and in the
optical tracker's alike. Without an IMU orientation there is no search either.

**Fix.** A report's ticks that gain more than 0.5 s on the time between two arrivals mean a clock that started again: nothing is kept of the old
one. And a filter whose newest sample is more than 0.5 s ahead of the one that comes starts afresh. Tests: `TestTimeSyncClockStartsAgain` (the
clock starting again after 30, 200 and 420 s: no sample is dated after its report), `TestDatedAhead`. Both fail without the fix. That the
controller's clock did start again is read from the log (the offset's bounds were lost at that second), not seen in its reports.

### Its flashes beside the exposures now and then (2026-12-27)

Worn, the same evening: the controller was lost every few seconds, came back, was lost again; tracked in 30 to 50 % of the frame sets, where half an hour
before it was in 98 %. The phase was right (-8.9 ms, both sides of the dither lit), but 100 frame sets and the packets sent for them said:

| Packets | |
|---|---|
| exposures without any | 16 of 96 |
| exposures with two | 15 of 96 |
| left 16 to 20 ms before the flash | 7 of 21 lit their exposure |
| left 43 to 58 ms before it | 74 of 78 |

**Cause.** q1wmrd sent a packet as a frame set came, for the first exposure whose flash was 12 ms away or more. Frame sets come 12 to 27 ms after their capture, so with
the phase in some places (near -9 ms at 50 Hz's 25 frame sets a second) the choice fell on the next exposure and on the one after in turn; and 16 ms are
too few. Near -17 ms, where it had settled before, neither happens: the fault came and went with where the phase settled.

A first fix, never the same exposure twice and 24 ms at least, was no better: once pushed one exposure further it stayed there, 80 ms ahead, with three trains
waiting in the controller, and 28 of 96 exposures were lit.

**Fix.** The packet leaves by the clock, not by the frame sets: 36 ms before its flash (24 at least), one for each exposure (`Exposures::Due`). On the headset: one packet
for each of 96 exposures, none of 100 frame sets dark, tracked in 251 frame sets of 251 (243 and 214 in the 20 s before, taken in hand).
Test: `TestEachExposureLit`, every phase at 25 and 30 frame sets a second.

### Its laser moved with the other hand's Touch controller (2026-12-27)

Worn, in SteamVR's menu, a Touch controller in the left hand and a WMR one in the right: with the Touch one close to the WMR one, or pointing at
it, the WMR one's laser moved with it. The layer draws the controllers and their laser itself (docs/performance.md), from the poses the
driver shares (quest1_ctrl_pose.h). Only Touch controllers' were shared: the right hand had none, and the laser went to the nearest hand
within 30 cm, the left one. Now the controller that has the hand shares its pose, WMR ones and the Sense included (`Quest1SharePose`), so the
layer draws them at each vsync as well; and a laser belongs to the hand in which it has kept its place for half a second
(`q1k_beam_hand`). One that keeps its place in neither is left to vrcompositor. Test: `test_ctrls_fit.c`.

### Connected, and never started (2026-12-27)

From the logs of somebody whose WMR controllers did not work (version 0.1.0): a reference controller (0x065b) connected over Bluetooth, and
q1wmrd's "start failed" 139 times in 155 s, one a second. The other one never connected.

What the log shows is the loop, not its cause. The reset or the restart of the tasks was not answered within 0.5 s, or could not be sent
(the configuration's failures have their own lines, and none was there); q1wmrd gave up, and a second later reset the controller again, for ever. One that needs
longer than 0.5 s could never start, and nothing said which it was. Now (`q1wmr_start.h`):

- an answer has 3 s;
- a controller that does not answer the reset or the restart is still asked for its configuration, the only thing needed from it;
- the tries come after 1, 2, 4, 8, then every 16 s, and at once when the controller was switched off and on;
- the log says which command failed, and how: not sent, gone, or no answer and which reports came instead (their number and size only).

Tests: `TestStart` (fails with 0.5 s), `TestRetries`. Not checked with a controller that fails so: none here does. If theirs still does not
start, their next log says why.

### Tests, and what is not checked

- `tests/test_vtouch_hal.py`: `libq1wmrhal` and `libq1jedi` preloaded as on the headset, over a made-up libsyncboss, HAL and `ovrstub`. No Touch
  controller at all; a Quest 1 and a Quest 2 one of the same hand, either order, on or off, and a press on them; a restart with an
  older calibration in the cache; a busy HAL; an unpair that must not reach the radio.
- `test_wmr_mode.cpp`: the driver's decision in a loop with what the HAL and libossdk list. A lone WMR controller keeps its hand, off and on.
- `test_wmr_touchleds.cpp`: the calibration read back is the ring drawn. `wmr_sandbox standin`, without any Touch controller's file: drawn
  0.15 px from the truth's, 7 of 15 LEDs in the best camera, out of sight 3 mm off.
- `test_pair_list.cpp`, `test_controller_kind.cpp`, `test_fakelogd_controllers.py`: absent from the lists shown.

Worn: to be checked. On the headset nothing of it has run yet. In particular a controller that Meta's software never had paired was never
listed there: on 2026-12-19 and 20 both hands had a real one, whose id was used.

## The shared memory between q1wmrd and the driver (2026-12-22)

From the review of the whole repository, found by reading:

- The driver reads a controller's slot between two reads of its sequence number, 4 tries. When each fell into a write the
  controller counted as not there for that update: its optical track started again, and Meta's stand-in was off for one
  update. The last good copy is now used; `Live()` still ends an old one.
- With hand tracking off, q1handsd writes twice a second and most updates find its data too old. Each such update cleared
  the time since libossdk last listed the Touch controller, so an absent one counted as listed for ever, and a lone WMR
  controller could not take the other hand. `listedAt` holds the last time it was listed.
- An empty answer to a block read made q1wmrd ask again for ever. The LEDs of a controller put aside during a search were
  turned on again by its result.
- The missing fences: docs/passthrough.md, "camera slots read while they are written".

Compiled, with the unit tests of the WMR code. Not checked on the headset yet: two WMR controllers, then one with a Touch
controller in the other hand, hand tracking on and off.
