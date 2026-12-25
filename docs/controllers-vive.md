# HTC's Vive controllers (Focus 3, XR Elite, Focus Vision) on a Quest 1 (issue #81)

## 2026-12-25: scouting

**Verdict: a wall, on what was read.** These controllers talk to their headset over a 2.4 GHz link of HTC's own, through a
Nordic radio chip that the headset has for them. The Quest 1 has no radio we can use for it. The one cheap check left was
made the same day with a real controller: nothing over Bluetooth ("The Bluetooth check"). Issue #81 is closed as not
possible. No code was written, and nothing was tried on a Quest 1.

Marks: **[R]** read in a source or a binary, **[M]** measured or stated by others (link), **[G]** guessed.
The binaries are those of an XR Elite, system 1.0.999.738, the user's own copy. Nothing of HTC's is in this repository.

### Which controllers

- HTC sells one controller for Focus 3, XR Elite and Focus Vision [M: [VR & AR Wiki](https://vrarwiki.com/wiki/HTC_Vive_XR_Controllers),
  a secondary source]. So the three names are taken as one controller here.
- The XR Elite's software knows several controller kinds by name (`vive_bt_controller`, `vive_bl_controller`,
  `vive_fog_controller`) [R: `libhorusd.so`]. Which one is the retail controller was not found.

### 1. The radio

- The headset's device tree has a `nordic,nordic_rf` device on a SPI bus (8 MHz), with an interrupt, a reset, a supply for a
  radio front end and a "syncline" interrupt line [R: `dtbo_a`]. The kernel has the driver for it [R: `boot_a`]; it shows up
  as `/sys/class/nordic_rf/nordic_rf/` (`command`, `data`, `nrf_power`, `sw_version`...) [R: `vendor/etc/init/nordic.init.rc`].
- It is separate from the headset's Wi-Fi and Bluetooth chip (QCA6390) [R: `dtbo_a`].
- The radio's firmware (`vendor/firmware/SUE_RX_FW.ota`, updated by `rfcmd_car` and `sue_update_manager`) names its states
  after Nordic's Enhanced ShockBurst (`ESB_STATE_DISCOVERY`, `PAIRING_CONNECT`, `PAIRING_BOND`, `CONNECTED`,
  `ENCRYPT_CONNECTED`...) [R]. ESB is Nordic's own packet radio, not Bluetooth.
- The service is HTC's: `vendor/bin/rf_router` and the same code in `libhorusd.so` (pairing, reports, haptics, LED commands,
  the controller's calibration, firmware updates) [R].
- Pairing on the headset is automatic at setup, or by holding Menu + Y and VIVE + B; the controllers then flash blue [M:
  [HTC's help](https://www.vive.com/au/support/focus3/category_howto/pairing-controllers.html)].
- The link is encrypted after pairing (the state above, and a firmware string that names a pre-shared key) [R]. No key was
  looked for or extracted, and none will be.
- **Not settled:** the same service also has a "BLE" transport (a local socket that takes data in "DLE" and "non-DLE" sizes, a
  property `persist.horusd.rf.use.ble`, devices `BLE1`-`BLE5`) [R]. The program that would feed that socket was not found in
  the applications searched. It may be a development path or serve other devices [G].

The Quest 1 has a WCN3990 (Bluetooth, through the normal host interface: no raw 2.4 GHz packets [G, strong]) and SyncBoss's
nRF52, which runs Meta's firmware, that this project never changes. Neither can speak ESB for us.

### 2. The reports

Read off the service's log formats [R]; the byte layout was not worked out.

- Buttons (a key bitmap), stick (two axes), trigger and grip (Hall sensors), four capacitive values and twelve "finger"
  values, two battery values and a charging flag.
- IMU: accelerometer, gyroscope, temperature, with the controller's and the headset's timestamps.
- Haptics: the host sets amplitude, duration and frequency.
- Sensors on the retail controller: capacitive on the stick, trigger and thumb rest [M: the wiki above].
- Rates: not determined (the service only logs what it measures).

### 3. The optics

- Infrared LEDs under the tracking ring, five of them inside it [M:
  [Road to VR's teardown](https://www.roadtovr.com/htc-vive-focus-3-teardown/), a pre-production Focus 3]. The tracking
  library has identification networks for 15 and 20 LEDs [R: `libcrtracking.so`]; which is this controller's is unknown [G].
- The host drives the LEDs over the radio: a duty, on or off, with a time, placed against the cameras' exposure [R:
  `rf_router`]. Without the link they cannot be put on the Quest 1's controller exposure (40 us,
  [wmr-controllers.md](wmr-controllers.md)) [G].
- The LED calibration comes from the controller itself: it sends it over the radio, compressed, with a CRC, and the host
  keeps the file [R]. So no file of HTC's would have to be shipped for the LED model.
- `vendor/etc/controller0.csv` and `controller1.csv` (about 32,000 points each) are read by the tracking libraries [R]; they
  look like the controllers' surface, not the LED list [G]. They could not be shipped.
- With a link and the calibration, the Quest 1's cameras and our own tracker (`wmr-controllers.md`, "Our own tracker") would
  have the same kind of job as for a WMR controller [G]. Not tried, and no LED was seen by a Quest camera.

### 4. SteamVR

- vrlink's PC side accepts Vive Focus 3 controllers ([wmr-controllers.md](wmr-controllers.md), "Steam Link VR") [R]. The PC
  could be told the real type instead of being shown Touch controllers.
- On the headset they would need our own driver part, input profile and render model, as the WMR controllers have; HTC's
  models cannot be shipped. The exact controller type string was not checked on a SteamVR installation.

### Ways, by chance of working

1. **The controllers also speak Bluetooth LE.** Then: GATT reports, and the same questions about the LEDs' timing and
   encryption. Not seen in the check below.
2. **A radio the user buys** (an nRF52840 USB stick on the headset, with firmware of our own speaking HTC's protocol). It
   means working out the whole protocol from HTC's firmware, and it needs whatever keys the encrypted link uses. If those are
   built-in secrets, it stops there: we do not take them. Very unlikely [G].
3. **HTC's VIVE Wireless Dongle.** HTC gives it as a dongle for its Ultimate Trackers, and nothing says it pairs controllers
   [M: [HTC](https://business.vive.com/au/accessory/vive-wireless-dongle), [pyvut](https://github.com/rocketmark/pyvut),
   which covers trackers only]. The service has USB HID paths that mention controllers [R], cable or dongle unknown. Not
   worth buying for this.
4. **SyncBoss or the WCN3990:** no (above).

### The Bluetooth check (2026-12-25)

The left controller of an XR Elite, put in pairing mode again and again by its owner (Menu + Y) while a PC's Bluetooth
listened, without connecting to anything: Bluetooth LE for 40 s and 25 s, LE again with Bluetooth 5's extended
advertisements for 30 s, and one classic inquiry.

**Nothing that looks like the controller** [M]. The listener worked: it heard about a dozen other devices each time. It fits
the radio read above. What it does not prove: the colour of the controller's light was not noted, the right controller was
not tried, and a mode that only another command turns on would not show.

It would open again if the controllers were shown to have a Bluetooth mode.

### Not checked

No hardware beyond the Bluetooth check. Not worked out: the report format and rates, the pairing exchange, the calibration's format, which
controller kind is the retail one, the applications of the system beyond a search for the socket and controller names, and
whether a Focus 3's own system does the same (only the XR Elite's was read).
