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
- driver_quest1: the controllers in SteamVR (next step).

## The protocol (from Monado's drivers/wmr, BSL-1.0; checked 2026-12-18 on a reference controller)

- BlueZ connects a paired controller as a classic Bluetooth HID device (HID service 0x1124), exposed as hidraw through
  uhid. Pairing: hold the button under the battery cover until the LEDs blink, then pair from Steam's Bluetooth page.
- Paired from Steam's page, the controller was paired and bonded but not Trusted; turned on, it lit up and vibrated
  and the headset still showed it not connected (bluetoothd: "connect ... Host is down", no HID device). Once marked
  Trusted it connected at its next start. q1wmrd marks paired WMR controllers Trusted itself (`bluetoothctl trust`,
  checked from BlueZ's store `/var/lib/bluetooth/<adapter>/<device>/info` every 5 s).
- Firmware commands (64-byte output report `06 cmd block addr32`, 78-byte answers): blocks 0 (firmware info), 2 (the
  configuration: JSON XOR-ed with a 1 KB key), 3 (serial number). **Asking for a block that does not exist makes the
  controller restart** (it dropped its connection each time, 2026-12-18): only these three are read.
- The configuration: the IMU calibration (accelerometer and gyroscope: mixing matrix, bias, the sensor's rotation in
  the controller) and the LEDs (32 on the reference controller: position and normal). 7124 bytes, read in 4.1 s over
  Bluetooth; cached in `/var/lib/q1wmr` under a hash of the serial number (local only).
- Input report 0x01 (44 bytes): buttons, 12-bit stick, trigger, trackpad (G2: analog grip and A/B), one accelerometer
  and one gyroscope sample, a 100 ns timestamp. ~115 reports a second measured (Monado's comments say ~70).
  - The byte Monado calls the battery fell from 189 to 156 in 20 s of use: not the charge. Not published as one.
  - The stick rests off centre (0.04, 0.14): a round dead zone of 0.2.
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
be shown matt (SteamVR's own are; only the base colour texture is used). To do: convert them to SteamVR render models
with the same animations as SteamVR's WMR models (rotate trigger and grip, translate the buttons, joystick and
trackpad motions).

## Left to do

- driver_quest1: the devices (`holographic_controller` for the reference and Odyssey, the HP profile for the G2), input
  profile, an arm model hung from the head until optical tracking, roles next to the Touch controllers.
- Optical tracking: the LEDs flash when the host tells them (a "timesync" packet with the next exposure time and the
  pulse length, thaytan's Monado branch `dev-constellation-controller-tracking`); sync them to Meta's short-exposure
  CONTROLLER frames that camtap sees, find them in the images, fit the pose with the IMU's orientation as a guide.
  Windows also re-phases the LEDs from the images (`OpticalSyncProcessor`, "RoughSync" then "EstimatedSync").
- LED brightness from what the cameras see, full when the controller is not seen (user, 2026-12-18; Windows does it:
  `ControllerLedBrightness`, `LedBrightnessClipDistance` in `MotionControllerSystem.dll`).
- Haptics: not in Monado; the command is to be found (`MotionControllerHid.dll` has a "haptics ordinal").
- The battery level: not in report 0x01 as Monado reads it.
