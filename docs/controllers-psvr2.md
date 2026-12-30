# PlayStation VR2 Sense controllers (issue #80)

Scouted 2026-12-25 from public sources only, then made to work on a contributor's pair on 2026-12-26: "In SteamVR" below says what works.
The sections before "Measured on a pair" are the study as it was written, before any controller was at hand.

Marks: **[R]** read in source code (ours, or Monado's at the commit in `src/q1sense/NOTICE.md`), **[M]** measured or reported
by others (link), **[G]** guessed.

## Verdict

Doable, with one big "if" (settled: the cameras see the LEDs) and one piece missing (since measured).

- No wall was found on the link or the protocol: Monado drives them on Linux from an ordinary Bluetooth host, with no
  secret, key exchange of its own or challenge [R]. The input report ends with an 8-byte field Monado names `aes_cmac`: the
  controller signs what it sends, and a host that ignores it works [R].
- **The if:** that the Quest 1's cameras see the LEDs well enough. No wavelength was found published. Monado's author
  corrected the LED places with recordings from a Rift CV1's camera [R], so an infrared camera made for another headset sees
  them; the Quest's own have not been tried [G].
- **The missing piece:** a LED model (17 places and normals) that we may publish. See "The LED model, measured".

Done means 6DoF in SteamVR. Buttons and orientation alone (3DoF) is a much smaller first stage. A community wiki says that
is all Monado's users get [M: [vronlinux](https://vronlinux.org/docs/hardware/psvr2/)], although the source now has a
constellation tracker and an LED clock search for these controllers [R].

## The controllers

Classic Bluetooth HID devices, vendor 054c, products **0e45 (left)** and **0e46 (right)** [R]. Each has an IMU, capacitive
touches, finger proximity on trigger and grip, a trigger with programmable resistance, a voice-coil haptic actuator and
17 infrared LEDs: 14 round the ring and 3 elsewhere [M: [UploadVR, Sony's teardown](https://uploadvr.com/playstation-vr2-sense-controller-headset-teardown/);
R: 17 in Monado's model].

Pairing: hold PS + Create (left) or PS + Options (right) until the light blinks, then pair as any device
[M: [Sony](https://www.playstation.com/en-us/support/hardware/pc-ps-vr2-set-up/)]. So Steam's Bluetooth page, as for the
DualSense, which works here (docs/bluetooth.md) [G for these two].

## The protocol

All from Monado's `drivers/pssense` (BSL-1.0) [R]. `src/q1sense/q1sense_proto.h` holds it as pure functions, with unit
tests on made-up reports (`test_q1sense.cpp`); nothing links it yet.

| Report | What |
| --- | --- |
| Input 0x31, 78 bytes | stick, trigger and its proximity, grip proximity, buttons, touches, sequence number, one gyroscope and accelerometer sample with its time, temperature, trigger effect state, battery (0..10 and charging), the host time of the last output report it took, its own clock, CRC-32 |
| Feature 0x05, 64 bytes, read twice | IMU calibration (116 bytes). Reading it also switches the controller from a short "compatibility" report to the full one |
| Feature 0x08, 48 bytes | the report rate; Monado sets the one "for PCs", ~133 a second. Its comments put the other at up to 800 |
| Output 0x31, 78 bytes | rumble (amplitude; 120 Hz, 60 Hz or pad-like), trigger effect, **the LEDs**, status light, and 32 haptic samples (signed 8-bit, 3000 a second), CRC-32 |

- Times are in thirds of a microsecond, 32 bits.
- Haptics are either the simple rumble (enough for SteamVR's vibration events) or a continuous audio-like stream, one
  report every 10.7 ms. Monado sends an output report at that pace all the time; whether the controller needs one when
  nothing changes is not known [G: no].
- Calibration: per axis, the raw values at +1 g and -1 g, and the gyroscope's bias and its values at a reference turn rate.
- The IMU is tilted about 50 degrees against the LED model's axes [R].

### The LEDs and the clocks

Unlike a WMR controller, which takes one packet per flash (docs/wmr-controllers.md), a Sense controller **flashes by itself
every cycle** [R]:

- the settings give the cycle's length (thirds of a nanosecond: the camera's frame period), the flash's length (50 us a
  unit, up to 2.1 ms) and where it falls: in the first mode ("prescan") an absolute time of the controller's clock, later a
  shift from where it is. They are read when their sequence number changes;
- there is **no brightness setting**: only the flash's length;
- up to four LEDs can be named to flash apart from the others. Monado uses that to find the clock: an 11-frame Gray code,
  then a brightness curve, then all LEDs steady. The LEDs carry no identity of their own while tracked;
- clocks: each input report carries the controller's time and echoes the host time of the last output report it took.
  Monado keeps the offset from the smallest delays seen.

For us: Quest's CONTROLLER frames are 30 a second, so a 33.3 ms cycle. The field holds it; whether the firmware takes a
cycle twice as long as the PS5's is not known. If not, 16.7 ms puts every second flash on the exposure, at the cost of
battery [G]. Our way of finding the flash from what the cameras see (`wmr_leds.h`, `Phase`) fits: the prescan mode takes an
absolute time, as a WMR flash does. It has to change for one flash a cycle instead of a train of three 11.1 ms apart, and
its brightness control becomes a flash-length control.

## The link

- A report is 78 bytes. At ~133 a second a controller sends ~90 kbit/s, and needs few packets back while the LED settings
  stand and nothing vibrates. That is less traffic than a tracked WMR controller, which takes ~290 packets a second from us
  and sends ~115 (docs/bluetooth.md) [R for the sizes, G for the airtime next to Wi-Fi].
- **Set the rate first.** At the highest rate two controllers are reported unstable even on a PC
  [M: [PSVR2Toolkit, Linux](https://github.com/BnuuySolutions/PSVR2Toolkit/wiki/Linux-support)], which also reports that
  BlueZ does not let them sleep between exchanges ("sniff mode") without a patch. Not checked against our BlueZ.
- Some PC adapters do not get on with them [M: [Sony](https://www.playstation.com/en-us/support/hardware/pc-ps-vr2-set-up/),
  vronlinux]. The WCN3990 is one nobody has reported.
- Haptic streaming adds ~94 packets a second per controller: leave it for later.
- Kernel: 4.4 has no driver for these ids, so `hid-generic` and a hidraw node, which is what is wanted [G]. Feature reports
  through BlueZ's uhid have not been used here yet (the WMR controllers have none) [G: they work].
- `99-quest1-gamepads.rules` gives every 054c hidraw node to the `input` group (docs/bluetooth.md), so Steam would open
  these too and might write to them. Our daemon would need them to itself, as the WMR ones are (root, 0600) [R, G for
  Steam's behaviour].

## The LED model

Monado's `pssense_led_model.h` is under BSL-1.0, but says its LED places were **taken out of Sony's PC driver** [R]. A
licence on the file does not make the numbers ours to publish, and this project does not copy other companies' tables.
Nothing of it is in this repository. The controllers do not hand their model to the host as WMR ones do (Monado hardcodes
it) [R].

Ways, best first:

1. **Measure it with our cameras.** Record a controller turned in front of the headset, with the LEDs named a few at a
   time so that each blob has a name, and solve for the 17 places (a bundle adjustment). Ours, publishable, and it includes
   what the plastic does to where a LED appears, which Monado had to correct by +1 to +2 mm [R]. The work: a solver and a
   recording, days [G].
2. Ask the maintainer whether a user's installer may download Monado's header (pinned by hash), as other third-party
   files are downloaded. It keeps the tables out of the repository; where they came from stays the same. Their decision.

## What our tracker keeps

| Part | For Sense |
| --- | --- |
| `wmr_blobs.h` (blobs), `wmr_fusion.h` (filter) | as they are [G] |
| `wmr_optical.h` (search, track) | as is in principle: it takes any LEDs. `SetRing` (which LEDs the ring's wall hides) is shaped on the WMR ring; 3 of these 17 are not on the ring [R, G] |
| `wmr_track.h` (two controllers, left and right) | as is; 17 LEDs against WMR's 32, so fewer to spare under a hand [G] |
| `wmr_leds.h` | the phase lock with the changes above; brightness becomes flash length |
| `q1wmr_shm.h` | holds it (32 LEDs at most, IMU samples, one slot per hand): a `q1sensed` could write the same memory with a new kind [G] |
| `wmr.cpp` | a new controller kind, profile and models; the Touch stand-in for Meta's tracking is WMR's and would need its own look |
| `q1wmrhal` | must lengthen the CONTROLLER exposure (400 us) for these controllers too |

## SteamVR

- **Input profile:** ours to write (face buttons, their touches, trigger and grip with proximity, stick, Create/Options, PS).
  Games' bindings go by controller type; the type Valve and Sony's PC driver use was not read [G].
- **Render models and pictures:** Sony's cannot be shipped, and the immersive-web set that gave the WMR ones has no PS VR2
  controller [M: [its file list](https://data.jsdelivr.com/v1/packages/npm/@webxr-input-profiles/assets@1.0.20)]. We would
  draw our own.
- **Steam Link VR:** the PC's `driver_vrlink.dll` accepts PS VR2 controllers (docs/wmr-controllers.md, "Steam Link VR")
  [R]. How our side must name them, and whether a PC without Sony's app has their profile, is not checked. Showing them as
  Touch controllers, as the WMR ones are, is the fallback [G].

Someone reports these controllers working on a Steam Frame through an OpenVR driver of their own, tracked by the headset's
cameras [M: [PC Guide](https://www.pcguide.com/news/modder-makes-steam-frame-compatible-with-psvr-2-controllers-with-quest-3-controller-support-planned-soon/),
October 2026]. No source was found.

## Test plan, for an owner of the controllers

Least risk first. Steps 1 to 3 write nothing to a controller beyond what any host does; no step touches firmware.
Addresses and serial numbers stay out of what is sent to us.

| Step | What is done | Settles | Undo |
| --- | --- | --- | --- |
| 1 | Pair both from Steam's Bluetooth page. Send: whether a `/dev/hidraw*` appears, its `report_descriptor`, and `bluetoothctl show`/`info` with the addresses removed | the link, the kernel's side | "Forget" in Steam |
| 2 | Run a recorder (to be written, ~100 lines on `q1sense_proto.h`): read feature 0x05, then save 30 s of input reports at rest on each of six sides, then with each button, touch, the stick and both proximities one at a time, with a note of the order | the parser, the calibration, the report rate. The first thing we need | turn the controller off |
| 3 | The same with the rate set (feature 0x08), both controllers, Wi-Fi busy with a stream, 10 minutes: reports a second, gaps, drops | the radio | turn off |
| 4 | Headset still, a controller 50 cm away: LEDs in prescan mode, the flash's time swept over a cycle, bright pixels counted in the CONTROLLER frames (as `wmr_ledsweep.cpp`) | **whether the cameras see them**, and the cycle the firmware takes | turn off |
| 5 | Record frames and reports while turning each controller slowly, LEDs named four at a time | the LED model | delete the recording |
| 6 | Replay through the tracker on a PC, then the driver | 6DoF | remove the driver's files |

Steps 1 to 3 can also be done on any Linux PC with Bluetooth.

## Measured on a pair (November 2026, by a contributor)

On a Quest 1 under Horizon OS, with a program of their own; on SteamOS nothing has been run yet.

- **The cameras see the LEDs** [M]: sharp dots on all four, at the controller frames' 38 us exposure there. This settles step 4's first half.
- **The firmware takes a cycle of about 33 ms** [M]: flashes of 2.1 ms, 3000 ppm off the cameras' 30 a second, came into view
  every ~11 s, as that difference gives. On a PC, 19.2 ms was kept to well under 1 us.
- The LEDs light only from whole settings: the cycle, the flash's length, a new sequence number and a time. "All off" needs a cycle too [M].
- At about 30 cm a camera sees 4 to 6 LEDs of a ring, so the tracker's limits have to go down with 17 LEDs [M].
- Calibration (feature 0x05) reads well over Bluetooth. Setting the rate (0x08) failed, but that was Android's Bluetooth, which never answers
  a HID SET_REPORT: to try again with BlueZ [M].

**The LED model** was measured afterwards: see below. The measurements above used Sony's numbers through Monado's header; nothing of it is here.

## The LED model, measured (2026-12-26)

`src/q1sense/q1sense_leds.h`, from the Quest 1's own cameras: way 1 above, without naming the LEDs. The right controller was turned by hand
for 80 s in front of the headset. What was recorded: the light spots of the four cameras, the head's poses and the IMU's samples, no picture.

- **Solved from nothing**: spots followed from frame to frame, the controller's orientation from its IMU, its heading, its place in each frame
  and the LEDs' places left open. A stretch of 2.5 s gave 14 LEDs, all of it 17. The spread of the cameras gives the scale.
- **How good**: the recording's two halves, solved apart, are 0.36 mm from each other (median; 0.74 at worst). The left controller, solved from
  its own 80 s, is 0.61 mm from the right one's mirror image (1.0 at worst).
- **Which way each shines**: from the directions it was seen from and those it should have been seen from and was not. Three recordings.
- **Where the IMU is**: from the accelerometer against the places the cameras gave, for each hand. It is not mirrored: 10 mm to a side.
- **Checked against Monado's table** once the places were fixed, and none was moved toward it: 0.60 mm (median, 1.07 at worst) and 3 degrees.
  Through the tracker, the two find a controller as often. The check did show that the left IMU's place, first taken from too little,
  was wrong; it was measured again from the left controller's own recording.
- Not checked: another pair. How much they differ from one to the next is not known.

## In SteamVR (2026-12-26)

- **q1wmrd reads them** (`RunSense`, `src/q1sense/q1sense_motion.h`) into the WMR controllers' slots, as one more kind, so the hand switch,
  the hotswap, the tracker and Meta's stand-in are the same code. Their hidraw nodes are root's now, as the WMR ones.
- **driver_quest1 gives them as Touch controllers**: the same buttons and touches (Square / Cross is X / A, Triangle / Circle Y / B, Create Menu).
  Options, which a Touch controller lacks, is `/input/options` in a profile of their own (`quest1_sense_profile.json`), and how close the
  fingers are is `/input/grip_sensor` and `/input/trigger_sensor`: just held, the grip one reads 0.7 to 1, so it moves the skeleton's fingers and
  is not the grip's value. Their serials are not the WMR ones': Steam Link VR's shim moves those by 10 cm into the Touch's frame, where
  these are already.
- **Render models**: the installation and each update download Sony's two, put together and hosted by the contributor of the tracking
  (`installer/sources.json`, `sense_models`, by its sha256), into `/usr/lib/quest1/rendermodels`; none is in this repository or a release. An installation that could not
  get them downloads them later by itself ([updates.md](updates.md), "What an install goes on without"). Without them
  (the server gone), the user's own two folders `playstation_vr2_sense_left` and `_right` in `/home/steamos/rendermodels`, which
  `src/steamvr-quest1/sensemodel.py` makes from their PS VR2 app; without those either, the Touch's.
- **The parser holds on a pair** [M]: every button, touch and axis, no report refused in several minutes, 100 to 125 a second, gaps up to 65 ms.
- **The IMU** is 45 degrees about x from the controller's axes, measured on a pair held level and then pointed up. Gyroscope and accelerometer
  share their axes.
- **The flash** is asked for at each frame set, a cycle of 33.3 ms from an absolute time, 2.1 ms long; the driver's phase search (`wmr_leds.h`)
  finds the exposure. It may go 12 ms either side, as for the WMR ones: the clock's reading moves by several ms while worn. With 5 ms it
  came to the end of its range and stayed there, about 10 LEDs seen instead of 20 (2026-12-26).
- **The IMU's samples are 4 ms older than their time says**, against the cameras. Shaken at 30 rad/s that is 7 degrees. Taken off, a left
  controller turned and shaken for 80 s was found in 88 % of the frame sets instead of 78, a right one swung in 63 instead of 59, as few
  false ones (six replays each, a twelfth of the blobs left out at random).
- **Where the handle is** around the IMU (`wmr_pose.h`): from our LEDs laid on the shell of the PS VR2 app's render
  model, 1.9 mm off in the mean. Worn, the hands are where they should be.
- **Asked every 8 ms** (an output report) a controller's samples come at 265 a second instead of 147, 5.5 ms late (median) instead of 11: the
  Bluetooth chip fetches reports when it has something to send, as with the WMR ones.

### The tracker's settings (2026-12-26)

Chosen on 55 s of blobs, head poses and IMU samples (no picture) of a pair swung, aimed up and turned back at the wearer, replayed through
the tracker. Each setting ran twice: on the recording, and with the controllers' own blobs taken out, where whatever is found is a lamp or a
reflection. These were chosen with Monado's LED model, on the headset only, before ours was measured.

| | Found | False |
| --- | --- | --- |
| The WMR controllers' settings, 0.2 m shown by the IMU | 63 % | 13 % |
| LEDs seen up to 89 degrees from their normal | 70 % | 1.8 % |
| the same, a search's score 4 higher (**in use**) | 69 % | 1.0 % |
| looser residuals (1.2 and 0.9 px), looked for up to 10 cm off | 77 % | 21 % |

- The loose ones were tried first, on the first column alone: worn, the controller followed lamps and was thrown by metres. Count both.
- Less noise in the filter, since the IMU carries a controller four times better than it says, was no help either.
- A new track checked against the IMU's double integral refused as many true ones (69 to 55 %) as it kept false ones out.
- **Above the head it is not followed**, the ring towards the cameras (worn). The LEDs are in the pictures: with them switched off the upper left
  camera lost about 3 of its spots and the upper right 4 or 5 (roughly: the head moved in between). A search wants 5 to 7. The cause is not
  proven. Tried without effect: spots of up to 500 px instead of 150, and a hinted search's score of 22 when two cameras have three LEDs each;
  lower scores there gave 3 to 8 % false. A strong lamp was in the upper cameras' view too.
- **Up close** (under about 30 cm) it was lost: the limits were in pixels, and a LED's spot and a millimetre's error in its place both grow as it
  comes near. Under 35 cm they now grow too, and a spot may have 600 px (`SenseTuning`, the Sense only). On a recording of it brought to the
  headset (60 s): 52 % of the frame sets instead of 42, 121 fixes at 20 to 30 cm instead of 15, 0.6 % false; on the swung pair's 71 % instead
  of 69. Either change alone gave next to nothing. Nearer than 20 cm it is still seldom found.
  Worn, the same day: it can be brought somewhat closer than before, and is still lost nearer than that.
- Held still, a fix counts for 6 mm at best: 0.07 mm of shake instead of 0.20 (median).
- Worn with our LED model and the two timings above, 2026-12-26: both hands followed through fast swings and found again after hard shaking.
  One pair, one room.

## Not checked

The wavelength; Steam's and SDL's handling of these ids; the PC's controller
type string; another pair than the one measured; closer than 20 cm and above the head, where they are still lost.
