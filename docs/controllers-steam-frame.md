# Steam Frame controllers on a Quest 1 (issue #158)

## 2026-12-25: what can be known without a controller

Nobody in this project owns a pair, and nothing below was run on a headset. **[R]** read in a binary or source,
**[M]** measured by others (link), **[G]** guessed.

**Verdict.** Buttons, sticks, touches, inertial sensors and battery: very likely, over the Quest 1's own Bluetooth.
Position: possible with a big "if", the command that lights the LEDs in time with the cameras. Haptics: the same if.

### "Already done on a Quest 2"

From a screenshot seen on Discord (the project's owner, 2026-12-25), of a project that does not seem to be public: so probably
true, and nothing to read. [quest2-steamos](https://github.com/URFAVF3MBOY/quest2-steamos) (main at cdda29c) has no code and no
document about the Frame's controllers: it drives the Quest 2's Touch controllers with Meta's tracker [R].
[overpressure](https://github.com/overpressure)'s repository descriptions show none either; their code was not read.
The reverse is public: Quest Touch Plus controllers on a Frame ([nice-touch](https://github.com/Futuremappermydud/nice-touch)).

### Public work on these controllers

| Project | What works | Licence |
| --- | --- | --- |
| [framepad](https://github.com/parkerlreed/framepad) | both as one Xbox pad, from an nRF52840 dongle or a Linux PC (BlueZ); IMU decoded | Apache-2.0 |
| [frame-controller-dongle](https://github.com/AirPostall/frame-controller-dongle) | the same from an ESP32-S3, touches, grab, battery | none: facts only |
| [nice-touch](https://github.com/Futuremappermydud/nice-touch) | notes on the Frame's radio chip and SPI messages; reads the controllers with the Frame's Qualcomm adapter | none: facts only |
| [frame-rechargeables](https://github.com/kekkodance/frame-rechargeables) | battery: driver_cv maps the millivolts of record 0x23 | not checked in detail |

None of them tracks a position outside a Frame. None lights the LEDs or drives the haptics.

### The radio

- The controllers are **Bluetooth LE peripherals**, name "Frame Controller", Valve's company id 0x055D, service
  `75c276c3-8f97-20bc-a143-b354244886d4`, one characteristic `d3d46a35-4394-e9aa-5a43-e7921120aaed`
  (read, write, notify) [M: framepad, frame-controller-dongle]. Static random addresses.
- No bond and no encryption: connect, raise the ATT MTU (247), subscribe. Standard SMP pairing is refused [M].
  Whether they must be put in pairing mode (Steam + View or Menu until the beep) each time differs between the two
  sources. A controller that knows a Frame advertises to that headset only [M: framepad, nice-touch].
- The Frame's own radio is a Nordic chip inside the headset ("Roy"), on SPI (`/dev/spidev0.1`), driven by
  `driver_cv.so` [R]. It runs the links at 2 ms with Nordic's LLPM, not part of standard Bluetooth [M].
- **Without LLPM it still works**: the Frame's Qualcomm Bluetooth adapter received both at 7.5 ms, one IMU sample per
  notification, ~132 a second (~220 through Roy) [M: nice-touch, docs/pulsar-host.md]. At first 33 a second, until
  the connection interval was asked for. (Those controllers were paired to that Frame: the adapter took the Roy chip's
  Bluetooth address.) The Quest 1's WCN3990 is such an adapter, with BlueZ (docs/bluetooth.md);
  nothing was tried on it [G].
- `driver_cv` has two commands, `set_radio_mode_ble` and `set_radio_mode_valve` [R]; what they change is not known.
- They offer **no standard gamepad**: a plain Bluetooth host sees only that private service [M, G]. Steam and SDL
  will not use them by themselves.
- A USB dongle on the Quest 1's USB-C port (framepad's firmware) would give an Xbox pad, without motion. It needs
  the port as a USB host: not checked. Nothing found says Valve's Steam Controller puck or the Frame's PC adapter
  takes these controllers [G].
- The new Steam Controller ("Triton", supported by SDL and Linux 7.3) is another device. Its reports were not
  compared and nothing here uses them.

### The reports

`[type][length][payload]` records in the notifications. `tools/headset-dev/frame_ble_decode.py` decodes them
(`tests/test_frame_ble.py`, made-up bytes).

| Type | What [M] |
| --- | --- |
| 0x14, 8 | buttons (16 bits), stick X and Y (int16), grab, trigger (0-255). Left: d-pad, view. Right: A B X Y, menu |
| 0x19, 14 | capacitive touch levels |
| 0x1e, 22 | accelerometer, gyroscope (int24), time in 16 MHz ticks |
| 0x03, 6 | the controller's clock (16 MHz), a packet counter |
| 0x23, 3 | battery: millivolts of the one AA cell |
| 0x24, 1 | signal strength, probably dBm |
| 0x09 | text from the controller's console |

Unknown over Bluetooth: the haptics, and whatever the host sends.

### The position

- The shells carry infrared emitters, on the top, the underside and the stem
  ([iFixit](https://www.ifixit.com/News/119488/steam-frame-teardown-were-fans-except-of-the-fan)). XRService reports
  statistics on **18 LEDs** [M: nice-touch].
- The Frame **schedules** them: a message from its radio's host to the controller, about once a second: `0x64`, start
  and period (33.332 ms, start in 1/16 µs) and three numbers not all understood; `0x66` sets their supply
  [M: nice-touch, docs/roy-spi-protocol.md]. Seen on SPI, **not on Bluetooth**. That these are written to the
  characteristic in the same framing as the reports is a guess: the types match the reports' style [G].
- Whether the LEDs light at all under a host that never sends this: unknown.
- The period is 30 Hz, that of the Quest 1's CONTROLLER frames (docs/wmr-controllers.md) [R]. Wavelength, pulse
  width and brightness against our cameras: unknown.
- The LED positions and normals are in a JSON (`lighthouse_config.modelPoints`, `modelNormals`, IMU place) that the
  Frame reads from each controller and caches; base files are in the SteamVR each headset downloads,
  `drivers/frame_controller/resources/config/*_base.json` [R: the names in driver_cv; M: the contents, nice-touch].
  We would read them there at run time, never copy them.
- **Our tracker** (`src/q1wmr`, docs/wmr-controllers.md "Our own tracker") takes a list of LEDs with normals, an IMU
  and camera frames, and `wmr_leds.h` `Phase` lets the cameras say where the flash is. That last part matters here:
  over standard Bluetooth the two clocks are only known to a few ms. What would differ: 18 LEDs on the controller's
  shape instead of WMR's ring (the ring's shadow model, `SetRing`, does not apply), and ~130 IMU samples a second [G].
- Meta's tracker is out: it knows Touch constellations only, and failed with WMR's.

### SteamVR on the headset

- No driver that runs here speaks to them. The one that does, `driver_cv`, needs the Roy chip on SPI and is built for
  the Frame's SoC; `device/holo-steamvr.sh` removes it (docs/steamvr-port.md) [R].
- What is there by nature: `drivers/frame_controller` (resources only: input profile, render models, LED base files)
  and the controller type `frame_controller`, which games bind to [R]. A device of that type from **our** driver would
  also make Steam build its "Steam Frame Controllers" virtual gamepad (docs/controller-pairing.md) [R].
- To build: a small service that holds the two Bluetooth links, and two devices in `src/steamvr-quest1` fed by it
  (3DoF first). Not written: it would rest on an interface nobody here has seen live.

### What an owner of a pair tries first

In this order. Steps 1 to 3 only read from the controller. No Frame headset must be on nearby.

| # | Step | Settles | Risk, undo |
| --- | --- | --- | --- |
| 1 | On any Linux PC: framepad's `scripts/frame_xpad.py`, or `bluetoothctl` as below | the pair speaks as published | a controller paired to a Frame may need pairing to it again (not known) |
| 2 | The same `bluetoothctl` on the Quest 1 (ssh), one controller, then both; Wi-Fi on 5 GHz | the WCN3990 connects; MTU; reports a second | none lasting: `disconnect`, `remove <address>` |
| 3 | Ask for 7.5 ms (kernel's `conn_min_interval` / `conn_max_interval` in `/sys/kernel/debug/bluetooth/hci0`, before connecting) | ~130 IMU samples a second on both | volatile: a reboot |
| 4 | `ls /opt/steamvr/drivers/frame_controller/resources/config` | the LED models are there | none |
| 5 | Controller in front of the headset, connected as in 2: look at the CONTROLLER frames (camtap) | whether the LEDs light without a command | none; delete the pictures after |
| 6 | **Needs the owner of a Frame**: capture what the host writes to a controller (`0x64`, `0x66`, haptics), over the air with an nRF52840 sniffer or on the Frame's SPI as nice-touch did | the wall of position and haptics | nothing sent by us |

```sh
bluetoothctl
  scan le                      # hold Steam + View/Menu: "Frame Controller"
  connect XX:XX:XX:XX:XX:XX
  menu gatt
  select-attribute d3d46a35-4394-e9aa-5a43-e7921120aaed
  notify on
```

Save the output and give it to `python3 tools/headset-dev/frame_ble_decode.py left < file`. The addresses are
personal data: not in an issue or a commit.

**Nothing is written to a controller before its bytes were seen from Valve's host.** The same link carries firmware
updates (`CRoyUpdater` in driver_cv [R]), which this project never does; a guessed write is not worth that.

### Ways, by chance of working

1. Buttons, sticks, touches, 3DoF over the Quest 1's Bluetooth (steps 1-3, then the service and the driver).
2. The same through a framepad dongle: gamepad only, and only if the port can be a USB host.
3. Position with our tracker: needs step 6 (and 5), then the clock, the exposure and the LED model. Without step 6 it
   is a wall.

Not checked: any behaviour of a controller or of the Quest 1's radio; the LED base files' content; the LED
wavelength; the FCC filings (2AES4-1013 is the left controller); the Frame controllers' chip; overpressure's code.
