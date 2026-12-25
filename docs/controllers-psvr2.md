# PlayStation VR2 Sense controllers (issue #80)

Scouted 2026-12-25 from public sources only. **No controller is at hand: nothing here was tried on one.**

Marks: **[R]** read in source code (ours, or Monado's at the commit in `src/q1sense/NOTICE.md`), **[M]** measured or reported
by others (link), **[G]** guessed.

## Verdict

Doable, with one big "if" and one piece missing.

- No wall was found on the link or the protocol: Monado drives them on Linux from an ordinary Bluetooth host, with no
  secret, key exchange of its own or challenge [R]. The input report ends with an 8-byte field Monado names `aes_cmac`: the
  controller signs what it sends, and a host that ignores it works [R].
- **The if:** that the Quest 1's cameras see the LEDs well enough. No wavelength was found published. Monado's author
  corrected the LED places with recordings from a Rift CV1's camera [R], so an infrared camera made for another headset sees
  them; the Quest's own have not been tried [G].
- **The missing piece:** a LED model (17 places and normals) that we may publish. See "The LED model".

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

## Not checked

The wavelength; the firmware's behaviour with a 33 ms cycle; Steam's and SDL's handling of these ids; the PC's controller
type string; `docs/development.md`'s index does not list this page yet.
