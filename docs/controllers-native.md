# Touch controllers via Meta's libsyncboss (no Android)

Static analysis of `system/vendor/lib64/libsyncboss.so` and of
`vendor/bin/hw/vendor.oculus.hardware.sensors@1.0-service` (Quest 1 build 49845030443200410).
Symbols come from `.gnu_debugdata` (see `docs/syncboss-imu.md`). The library's own `__assert2`
strings also give several exact prototypes. This is for personal interoperability use only.
Test program: `src/sbinput/sbinput.c`.

Tags: **[V]** = verified by disassembly, **[I]** = inferred, still to be confirmed on the device.

## 1. TL;DR

* Quest 1 controllers are hardware type **LCON** (`type 2`). They talk to the nRF radio inside
  the SyncBoss MCU (Meta calls the radio "pulsar"). libsyncboss expects LCON app firmware
  **1.17.2** and SPL **1.13.0** (constants inside the library) [V].
* **The pairing list lives on the MCU** and holds at most 6 devices. libsyncboss reads it with
  MCU data register `0x7c`. `unpair` sends MCU command `0xd1`. No host file holds pairing data:
  neither the library nor the HAL has a `/persist` or `/data` path for it [V]. A native process
  only has to:
  1. call `syncboss_init`;
  2. call `syncboss_input_start`, which starts "beacon mode" (MCU command `0x85`);
  3. call `syncboss_wait_on_stream_data_exclusive` continuously.

  Paired controllers then connect when a button wakes them up [V for the code path; I that the
  MCU keeps the list across reboots, because nothing re-sends it].
* The controller data arrives through the **same stream API as the headset IMU**:
  * record type **3**: controller IMU, about 500 Hz, already in m/s² and rad/s;
  * record type **8**: full input state, sent once per radio notification.

  Each record starts with the 64-bit controller id. Left or right comes from
  `syncboss_input_enumerate` (`subtype` 1 or 2) [V].
* All raw-packet decoding, including controller notifications and "devices changed" events,
  runs **inside `syncboss_wait_on_stream_data_exclusive`, in the caller's thread**. That
  function must therefore be pumped continuously, in a dedicated thread [V].
* Haptics: `syncboss_input_set_haptic(h, id, amp 0..255)` writes controller register `0x97`.
  Re-send it while the pulse should last, then send 0 [V/I].
* Firmware updates and pairing only happen when they are explicitly requested
  (`syncboss_input_update_firmware`, work item 6; `syncboss_input_pair`, work item 4). Nothing
  in input start or streaming triggers them [V].

## 2. API (exported C functions)

`syncboss_handle` is `void *`. `syncboss_input_id_t` is a `uint64_t` controller id (logs print
only its upper 32 bits). Unless noted, the return value is 0 or `-errno`.

| Function | Prototype | Semantics |
|---|---|---|
| `syncboss_input_start` | `int (h)` | Fails with -22 unless pulsar state (`h+0x4160`) is 0 = idle. Reads props `vendor.syncbosshal.pulsar_blocklist` / `pulsar_afh`: if they are set, writes MCU data `0x7f` / `0x96`. If they are absent it only logs. Writes MCU data `0xd5 = 0` (auto-whitelisting off). Then **queues** start-beacon-mode (work item 9, MCU cmd `0x85`, timeout 125 ms) and returns 0 at once. State becomes 2 = beacon [V]. |
| `syncboss_input_stop` | `int (h)` | Fails with -22 unless state = 2. Queues stop-beacon-mode [V]. |
| `syncboss_is_input_started` | `int (h, bool *out)` | Reads MCU data `0xd2`. `*out = (byte0 == 2)` [V]. |
| `syncboss_input_enumerate` | `int (h, syncboss_input_device_info_t *out, int *inout_count, uint32_t *generation /*nullable*/)` | `*inout_count` = capacity on input. The function lists the connected devices from the cache, sorted. It then reads the MCU pairing list (data `0x7c`) and appends paired devices that are not connected (`connected = 0`). Returns -12 if more devices are connected than the capacity. `*generation` = device-change counter [V]. |
| `syncboss_input_wait_for_device_change_and_enumerate` | `int (h, uint32_t *generation, uint32_t timeout_ms, info *out, int *inout_count)` | Waits until the generation differs from `*generation`, then enumerates. Returns -110 on timeout and -125 if cancelled (`syncboss_input_cancel_device_wait`). The HAL calls it in a loop with 1000 ms and 6 entries [V]. |
| `syncboss_input_get_device_info` | `int (h, uint64_t id, info *out)` | Connected devices only. Returns -22 if the device is not found [V]. |
| `syncboss_input_set_haptic` | `int (h, uint64_t id, uint8_t amplitude)` | Returns 0 without doing anything if the controller is asleep. Otherwise it does a low-priority queued write of controller register `0x97` = amplitude, with pulsar timeout 4. The write is dropped when more than 24 work items are queued. The HAL passes an `unsigned char` intensity straight through [V]. |
| `syncboss_input_send_haptic_syncbuffer` | `int (h, uint64_t id, syncboss_input_haptic_sample_buffer_t *)` | Buffered haptics (not needed) [V prototype]. |
| `syncboss_input_wake` / `_sleep` | `int (h, uint64_t id)` | Synchronous write of controller register `0x06` = 0 / 1 [V]. |
| `syncboss_input_get_imu_temp` | `int (h, uint64_t id, float *out)` | Reads controller register `0x33` [V]. |
| `syncboss_input_pair` | `int (h, uint64_t id)` | Queues work item 4 (`input_pair`: DMM session, then legacy or ECDH pairing). Refused while wireless is running. **Do not call.** |
| `syncboss_input_unpair` | `int (h, uint64_t id)` | Writes controller register `0x13`, then MCU cmd `0xd1`. **Do not call.** |
| `syncboss_input_update_firmware` | queues work item 6 | **Never call.** |
| `syncboss_set_stream_filter` | `int (h, const int *record_types, int n /*<=16*/)` | Maps record types to MCU packet types, then calls ioctl `SYNCBOSS_SET_STREAMFILTER_IOCTL` (`0x40110a01`) on this handle's stream fd. With no filter, the kernel delivers everything. Filterable types: 0,1,2,3,4,5,6,8,9,14 [V]. Not needed. |
| `syncboss_wireless_device_stats_streaming_set_interval` | `int (h, int)` | The HAL calls it with 1 right before `input_start` (record type 9 stats). Optional [V]. |

### `syncboss_input_device_info_t` (0x148 bytes) [V offsets, I meanings marked ?]

```c
struct syncboss_input_device_info {
    uint64_t id;            /* +0x000 */
    uint8_t  connected;     /* +0x008 */
    uint8_t  asleep;        /* +0x009 cache+29; set_haptic is a no-op when != 0 */
    uint8_t  fw_up_to_date; /* +0x00a */
    uint8_t  _pad;
    uint32_t type;          /* +0x00c 2 LCON, 4 Jedi, 5 Starlet, 6 Ruby, 7 EXT_SYNC, 8 Raven */
    uint32_t subtype;       /* +0x010 0 invalid, 1 left, 2 right, 3 unconfigured, 4 none */
    char desc[64];          /* +0x014 from register device_desc (?) */
    char serial[16];        /* +0x054 assembly_sn ("(no serial)" when empty) */
    char pcb_serial[16];    /* +0x064 pcb_sn */
    char fw_version[64];    /* +0x074 "%i.%i.%i" app fw */
    char fw_expected[64];   /* +0x0b4 "%i.%i.%i" expected by this lib */
    char imu_info[64];      /* +0x0f4 register imu_info (?) */
    float accel_scale;      /* +0x134 g/LSB   (register imu_config) */
    float gyro_scale;       /* +0x138 deg/s/LSB */
    uint32_t gyro_range;    /* +0x13c constant 2000 (dps ?) */
    double battery_percent; /* +0x140 */
};
```

Pulsar type, internal: byte0 = 0x01 (input), byte1 = hardware byte (0x11 = LCON), byte2 = side
code (0 = left, 1 = right) [V].

## 3. Stream records

Record = `struct sb_record { u64 seq; u32 type; u32 pad; u8 data[96]; }` (see syncboss-imu.md).
MCU stream packet dispatch: 0x50 IMU, 0x51 mag, 0x56/0xe0 camera shutter, 0x55 display, 0x92
telemetry, 0x90 pulsar advertisement, **0x8f pulsar data**, 0x93 devices changed, 0xd8 assert,
0xcf prox, 0xd9 wireless stats [V].

| rec type | from | content | HAL route [V] |
|---|---|---|---|
| 0 | 0x50 | headset IMU (`docs/syncboss-imu.md`) | `Imu` |
| 1 / 14 | 0x56 / 0xe0 | camera shutter / v2 (the ~30 Hz "type 14" seen by sbimu) | camera |
| 2 | 0x55 | display frame (vsync), used for clock drift | VsyncClock |
| **3** | 0x8f | **controller IMU** | `ControllerImuData` |
| **8** | 0x8f | **controller input state** | `ButtonData` |
| 9 | 0xd9 | wireless device stats | `WirelessDeviceStats` |
| 11 | 0x8f chunk 11 | 0x30 bytes, unknown; the HAL does not route it | dropped |
| 20 | 0x8f | IMU sample-loss counter `{u64 id; u32 1; u32 missed}` | n/a |
| 24 | 0x8f chunk 8 | ADC stream (only after `syncboss_input_set_adc_stream_enable`) | `ControllerInputADCData` |

Pulsar data is only decoded in beacon mode (state 2). If the controller's app or SPL firmware
differs from the expected version, **all its data is silently dropped**
(`process_beacon_mode_pulsar_data`). Setting the environment variable
`SYNCBOSS_DISABLE_FW_VERSION_CHECK=1` (or prop `persist.vendor.syncbosshal.disable_fw_version_check=true`)
skips this check. It does not trigger any update [V].

### Radio notification (`LCON_process_notification` → `controller_process_notification`) [V]

A pulsar data packet is `{u64 id; u32 pulsar_type; ...; u8 reg @18; payload @19}`, 19 to 71
bytes in total. The payload is at most 52 bytes and is a sequence of chunks. Each chunk has a
`u16` header: the low 5 bits are the chunk type, the next 7 bits are the length.

| chunk | bytes | meaning |
|---|---|---|
| 0 | u8 | battery % (logs the change, triggers device-change) |
| 1 | 18 | IMU sample: `u48 ts_us; i16 accel[3]; i16 gyro[3]`. Gives record 3 (and 20 when gaps occur). Stall if the gap is over 48 ms; missed = (gap+1000)/2000-1 once the gap reaches 2100 µs, so the **nominal period is 2 ms, 500 Hz**. |
| 2 | 4 | thumbstick `i16 x, y` |
| 3 | 3 | trigger/grip: 24-bit LE, low 12 bits = trigger, high 12 bits = grip |
| 4 | 1 | buttons: bit0 A/X, bit1 B/Y, bit2 stick click, bit3 system. Bit4 = IR-LED 60 Hz flag, checked against the camera shutter. |
| 5 | 1 | capsense (LCON): bit0 A/X, bit1 B/Y, bit2 stick, bit3 trigger touch; bits 4/5/7/6 = "prox" for A/X, B/Y, trigger, stick |
| 6 | 1 | state flags: bit0 low_power, bit1 assert, bit2 cap_touch_err, bit3 imu_err, bit4 asleep |
| 7 | 4 | analog capsense bytes: A/X, B/Y, stick, trigger |
| 8 | 10 | gives record 24 (ADC) |
| 9 / 10 / 11 | 16 / 4 / 32 | cached, unknown (11 also gives record 11) |

### Record 3: controller IMU (0x30 bytes) [V]

```c
struct sb_imu_event {        /* identical layout to the headset IMU record (type 0) */
    uint64_t id;             /* +0  controller id (0 for the headset) */
    uint64_t timestamp_us;   /* +8  48-bit µs from the IMU chunk */
    uint32_t aux;            /* +16 0 for controllers */
    float accel[3];          /* +20 m/s²  = raw * accel_scale * 9.80665 */
    float gyro[3];           /* +32 rad/s = raw * gyro_scale  * π/180  */
    uint32_t pad;
};
```

The scales are per controller and come from register `imu_config`, which is cached at
connection time. The axes are passed through unchanged, so the convention still has to be
checked on the device [I].

### Record 8: controller input state (0x40 bytes) [V]

```c
struct sb_ctrl_input {
    uint64_t id;               /* +0 */
    uint64_t timestamp_us;     /* +8  ts of the last IMU chunk received */
    uint8_t  btn_ax, btn_by, btn_sys, btn_stick;                              /* +16..19 */
    uint8_t  touch_ax, touch_by, touch_trigger, touch_stick, touch_thumbrest; /* +20..24 */
    uint8_t  prox_ax,  prox_by,  prox_trigger,  prox_stick,  prox_thumbrest;  /* +25..29 */
    int16_t  cap_ax, cap_by, cap_trigger, cap_stick, cap_thumbrest;           /* +30..39 raw */
    float    stick_x, stick_y; /* +40 i16 / 32767 (>0) or / 32768 (<=0) → -1..1 */
    float    grip_raw;         /* +48 12-bit / 4095; 1.0 = released */
    float    trigger_raw;      /* +52 12-bit / 4095; 1.0 = released */
    uint8_t  battery_percent;  /* +56 (100 until the first battery chunk) */
    uint8_t  _pad[7];
};
```

* **The analog values are inverted.** The HAL forwards `1 - clamp(x, 0, 1)` for grip and
  trigger [V], and libsyncboss reports 1.0 before the first analog chunk arrives. So
  `trigger = 1 - trigger_raw`.
* Until the first chunk of each kind arrives, the fields stay at their defaults: buttons and
  touch bits 0, stick 0, analog 1.0 (released).
* LCON never sets `touch_thumbrest`, `prox_thumbrest` or `cap_thumbrest`. Those fields belong
  to other models [V].
* `btn_sys` is Menu on the left controller and Oculus on the right one [I]. AX/BY are A and B
  on the right controller, X and Y on the left one.
* HAL `ButtonData` bitmasks [V]:
  * buttons: `sys<<0 | ax<<2 | by<<3 | stick<<5`;
  * touch and prox: `ax<<2 | by<<3 | trigger<<4 | stick<<5 | thumbrest<<6`.

  trackingservice then maps these to the OSSDK bits listed in tracking-ipc.md §3.4.
* The stick sign convention (whether up is +y) is unverified [I].

## 4. Pairing and connection

* Pairing state: the MCU's whitelist (`pulsar_whitelist_t { u8 n (<=6); { u64 id; u32
  pulsar_type; ... } [n] }` at 16-byte stride, read with get_data `0x7c`) [V]. The host never
  writes it at start-up. `syncboss_input_start` only writes the blocklist/AFH (if props are
  set) and `0xd5 = 0` (auto-whitelisting disabled, same as Android) [V]. The HAL's only files
  are `/data/vendor/misc/sensors/controllercal/<id>` (calibration cache) and a haptics debug
  CSV [V].
* Connection: the radio only runs in beacon mode. After `input_start`, a paired controller
  connects when a button wakes it up. libsyncboss gets event 0x93, refreshes its cache by
  reading the controller registers (fw versions, imu_config, serials, battery), and bumps the
  generation counter [V]. `enumerate` then reports `connected = 1` and records 3/8 start
  flowing [I: to confirm live].
* New pairing (not needed if Android already paired them): `syncboss_input_pair` with input
  stopped, the controller in pairing mode, and its id from
  `syncboss_input_enumerate_advertising_devices`. Leave it to Android or `pairing_ctl`.

### Announced once its calibration is there (2026-12-23)

The sensors HAL reads a controller's factory calibration over the radio about a second after it connected, and keeps it in
`/data/vendor/misc/sensors/controllercal/<id>`. trackingservice looks for it once, at the first `onStatus` that `ovrstub` sends. At the
first start of a new installation there is no file yet: the left controller, announced at 36.26 s, was refused at 36.38 s ("Could not load
factory calibration for controller") and its file came at 37.3 s. In SteamVR it stayed without a pose or a button for the whole start,
with its LED on, battery out and in included. The right one, announced at 37.26 s, worked.

`ovrstub` waits for the file now (`src/ovrstub/ovr_announce.h`), 20 s at most. Checked on the headset without the files: with a stub that announces
at once, the right controller, then the left one in another start, dead as above; with the fix, both work, announced 2 s after they connected.

## 5. Time base

* The headset IMU (record 0) and the controller records (3, 8) are in µs. The HAL wraps every
  record in a `StreamPacket` with two extra fields:
  * +112: a clock-drift offset in ns, updated from display records (type 2) against the panel
    TE timestamps in `/sys/bus/spi/devices/spi12.0/control/te_timestamp`;
  * +120: host `CLOCK_MONOTONIC` at receive time.

  It converts **both** headset and controller timestamps as `ts_us*1000 - offset` [V]. They
  therefore share the SyncBoss MCU time base. The radio must keep the controller clocks synced
  to it, since the stall and loss logic compares 48-bit controller timestamps at 2 ms
  resolution [I].
* Natively there is no TE path. Estimate `offset = min(host_mono_us - ts_us)` over the 1 kHz
  headset IMU and apply it to the controller records too. `sbinput --headset-imu` prints this
  minimum for both kinds of source so the shared time base can be checked live.

## 6. Native call sequence

```
android_dlopen("libsyncboss.so")                       # LD_PRELOAD=libbionictls.so
syncboss_init(&h, opts = {0,0,1,1, 0...})               # telemetry off
thread: loop syncboss_wait_on_stream_data_exclusive(h, 100, &rec)   # never stop pumping
        type 3 -> IMU, type 8 -> input, type 0x14 -> loss counter
[optional] syncboss_imu_enable(h)                       # headset IMU, for time-base offset
syncboss_input_start(h)                                 # beacon mode (async)
poll syncboss_is_input_started(h, &b) until b           # ~100 ms
loop: syncboss_input_wait_for_device_change_and_enumerate(h, &gen, 1000, info, &n)
      -> id -> left/right (subtype), connected
haptic: syncboss_input_set_haptic(h, id, amp) every <=50 ms, then (h, id, 0)
exit:   set_haptic 0; syncboss_input_stop(h); keep pumping ~300 ms; stop thread; syncboss_deinit(h)
```

Prerequisites are the same as for `sbimu`: system_a mounted read-only, `/system` binds, the
firmware path set, and the property area. No Android daemon is needed for this path:
`syncboss_get_str_prop` failures are harmless [I].

## 7. To verify on the device (`sbinput 30 0.5 --haptic --headset-imu`)

1. Enumeration lists 2 paired LCON devices (left and right) before any button press.
2. After a button press: `connected`, record 3 at about 500 Hz and record 8 per notification.
   `fw` should be 1.17.2. If it is not, the data is dropped: retry with `--no-fw-check`.
3. Button, touch and analog mapping. Check the trigger inversion and the stick sign.
4. Haptic pulse is felt; it stops when 0 is sent.
5. `min(host-ts)` is about equal for the headset and the controllers (shared time base).
6. Controller IMU axis convention, for Monado 3DoF.

## 8. In SteamVR (driver_quest1)

`src/steamvr-quest1/controllers.cpp` reads both controllers from Monado through OpenXR actions on
the driver's own session (profile `/interaction_profiles/oculus/touch_controller`) and adds two
SteamVR controllers:

* `controller_type` **oculus_touch** with our input profile (`{quest1}/input/quest1_touch_profile.json`): games
  see Touch controllers and use their Touch bindings (user, 2026-11-07: they must stay Touch controllers; from
  2026-11-06 22:00 to 2026-11-07 they were the Frame's `frame_controller`, which also broke the render models'
  animations: the Quest models move `/input/joystick` and the left `/input/x`, `/input/y`). SteamVR takes the
  dashboard bindings of `oculus_touch` from its own Oculus driver, so the driver selects ours
  (`quest1_touch_vrcompositor_bindings.json`, setting `oculus_touch_250820_CurrentURL_steamvrinput`) unless the
  user picked another. Laser always shown, trigger clicks, Menu (left) or Oculus (right) = system (dashboard,
  double click = room view, held 1 s = SteamVR's quick recenter `/actions/quickrecenter/in/Recenter`, the Frame's
  binding), A/X home, B/Y back, grips middle click and laser hand, sticks scroll, locomotion and
  room setup (floor adjust, A/X accept, B/Y back). No gamepad mode (user, 2026-11-07: it does not suit these
  controllers): no property 2117, no grip mode switch.
  Render models: the Quest's (`oculus_quest_controller_left`, and the right one
  with the Oculus logo on its button, `src/steamvr-quest1/mkrendermodel.py`).
* Gamepad mode (not used, see above): vrcompositor (`UpdateInputFocus`) hands a controller's buttons to Steam only
  if the controller has property 2117 (`Prop_Reserved_2117` in the public header, Bool) set to true; without it
  the `VR_InputFocusState` masks (shared memory, left buttons in bits 0-23, right in 32-55) stay 0.
* Components, the Touch profile's: `system` click+touch (left Menu, right Oculus button), `x`, `y` (left) and
  `a`, `b` (right) click+touch, `trigger` value+touch, `grip` value (+touch = value > 0.05, the Touch grip has no
  capacitive sensor), `joystick` x/y/click/touch, `thumbrest/touch`, `/output/haptic`
  (`VREvent_Input_HapticVibration` → `xrApplyHapticFeedback`).
* Pose: Monado's orientation is the controller IMU frame. `aim = yaw * imu * imuToAim`, with
  `imuToAim` = rotX(40°) by default (Monado's `rift_s` convention for the same controllers) or a
  per-hand calibration. SteamVR's device pose is the Oculus "raw" controller frame; the Quest
  render model gives `openxr_aim` and `openxr_grip` in that frame (60° apart), so the driver
  reports `raw = aim * rotX(60) * inverse(openxr_grip)` via `qDriverFromHead`.
* Heading: aligned with the head on the first pose and when the system button is held 1.2 s
  (Monado recenters the IMU heading at 1 s; the driver then aligns the aim heading).
* Position: Monado's if it ever reports `POSITION_TRACKED`, else an arm model in the driver
  (elbow 17 cm beside, 45 cm below, 5 cm in front of the head, turning with the head heading;
  30 cm forearm along the aim). Monado's own 3DoF controllers used to live in a different
  tracking origin than the HMD (fixed in `quest1_controller.c`; needs a Monado rebuild).
* Battery (`src/steamvr-quest1/battery.cpp`): Monado's quest1 driver keeps each controller's level
  from the enumeration (`battery_percent`, double) and record 8 (`battery_percent`, u8, ignored
  while it is still the 100 placeholder) and reports it through `xrt_device::get_battery_status`
  (never charging: AA cell). The SteamVR driver reads it every 10 s with libmonado
  (`mnd_root_get_device_from_role("left"/"right")` + `mnd_root_get_device_battery_status`) and sets
  `DeviceProvidesBatteryStatus` / `DeviceBatteryPercentage` / `DeviceIsCharging`; the headset comes
  from `/sys/class/power_supply/battery`. Steam's VR UI shows `/user/head`'s level with a percentage
  in the dashboard bar (it hides the UPower system battery while VR runs) and the controllers in
  the quick access device list (in the bar only when at 25 % or less).

### The Oculus and Menu buttons while the controller moves (2026-11-16)

They sit where the thumb lands when a Touch controller is swung, and get pressed by mistake (user, 2026-11-12; Meta's
OS and the Rift S ignore them then). driver_quest1 (controllers.cpp, `IgnoreSystemWhileMoving`) ignores a press of a
hand's system button (left Menu, right Oculus) that begins while the controller turns faster than 2.5 rad/s (~145
deg/s) or, tracked, moves faster than 0.8 m/s, or within 0.15 s of it, until the button is released (the hold to
recenter included). The setting `driver_quest1/ignoreSystemWhileMoving` (default on) is the toggle "Ignore Oculus and
Menu buttons while moving" in the VR settings' Oculus Quest category. Checked worn by the user (2026-11-18): it
works with these thresholds.

### The controllers' turn rate, and its scale while streaming (2026-12-06)

User, worn in Steam Link VR: during a fast move a controller's angle was wrong, up to ~46 degrees, right again once
still. Two causes, both in the rate the driver gives with each pose (`vecAngularVelocity`, which SteamVR predicts the
pose with; in a stream the PC does, over its own 30-97 ms):

- The rate was in the base space, as OpenXR gives it. SteamVR takes it in the device's frame, the frame of
  `qRotation` (the head's had been moved there for vrlink on 2026-11-12, docs/streaming.md item 12; camera.cpp's pose
  conversion reads it that way too), so a turn was predicted about another axis as soon as the controller was not
  upright. The hands' rate (hand tracking) had the same mistake.
- The rate was halved (`velocities` 0.5: Meta's full rates over SteamVR's own prediction overshot when the hand
  stopped, user 2026-11-03): fine for the headset's own SteamVR, but a stream's PC then predicted half the turn.
  While vrlink streams (it reads the head's pose, `quest1_hmd_pose.h`'s `reader_ns` within the last second) the
  scale is now `streamVelocities` 1.0; the journal says when it switches.

Measured with a fake steady 300 deg/s turn of the right controller about a tilted axis
(`tools/headset-dev/fake-ctrl-spin.patch`, `/tmp/q1-ctrl-spin`) and `tools/headset-dev/ctrlpred.cpp` (SteamVR's pose
predicted 50 ms ahead against its pose 50 ms later), on the headset's own SteamVR:

| rate given | scale 0.5 | scale 1.0 |
| --- | --- | --- |
| base space (before) | 10.8 deg mean, p95 24.0 | 9.2, p95 19.9 |
| `qRotation`'s frame (now) | 9.5, p95 22.5 | 4.2, p95 14.1 |
| `qRotation * qDriverFromHead`'s frame | | 8.3, p95 18.6 |

At 20 ms ahead: 4.0 deg (before) against 1.1 (now). What is left at 50 ms comes from the poses' irregular update times,
not the frame. Not yet checked worn in a stream.

2026-12-08, worn (VRChat, Beat Saber): the controllers overshot far too much at 1.0 ("some overshoot is normal, but
this is far too much", user). The PC predicts them at a constant rate over its whole horizon (~90 ms), so each fast
move ends past the hand. `streamVelocities` is now 0.5 again. Offline (a constant rate 90 ms ahead, the rate with a
few deg/s of noise, 60 s of each motion):

| scale | swings of 100-140 deg in 120-200 ms: past the hand p99 | lag p99 | gestures 0.3-2 Hz: past p99 | lag p99 |
| --- | --- | --- | --- | --- |
| 1.0 | 102 deg | 93 | 10.9 | 11.4 |
| 0.7 | 60 | 95 | 5.8 | 14.0 |
| 0.5 | 34 | 99 | 3.6 | 18.3 |

The lag at a swing's start is the same at any scale (nothing predicts a start). The head's braking (`brake_rate` in
the shim) did not help on swings that short. The scale stays a live knob (`/tmp/quest1-ctrl`, 4th value) for the user
to dose worn. Worn at 0.5 the same day (user): better.

### Calibrating the IMU mounting (two static poses, both hands at once)

```
echo forward > /tmp/quest1-ctrl-cal   # both controllers pointing straight ahead, level, no roll
echo down > /tmp/quest1-ctrl-cal      # both pointing at the floor, buttons facing forward
```

Hold each pose still for 2 s before the command. World up is aim +Y in the first pose and aim +Z
in the second, which fixes `imuToAim`. The result is logged (`calibrated: imu->aim ...`, with the
angle between the poses, 90° expected) and saved to `~steamos/.config/quest1-controllers.txt`
(loaded at every start). `echo reset > /tmp/quest1-ctrl-cal` returns to the default. Knobs:
`/tmp/quest1-ctrl` = `<default pitch deg> <velocity scale> <debug 0|1> <stream velocity scale>` (debug logs the IMU up
vector, aim heading/pitch and positions once a second). Debug: `echo "left system" >
/tmp/quest1-ctrl-press` holds a control for 150 ms; the full form is `<left|right> <control> [value] [hold s]
[delay s]`, controls `system`, `a`/`x`, `b`/`y`, `trigger`, `grip`, `stick` (its click), `stick-x`, `stick-y` (value -1..1),
`thumbrest`, and the touches `a-touch`/`x-touch`, `b-touch`/`y-touch`, `trigger-touch`, `grip-touch`, `stick-touch`,
`system-touch`. From the file's write to the press's end the hand counts as connected, held still below and in front of
the head when its controller sleeps, so the buttons can be tested with no one wearing the headset (Steam Link VR's:
`tools/headset-dev/vrlink-buttons.py`). One line each; a line `<left|right> connected <s>` keeps that hand connected
for that long (0 ends it), across later presses. Each hand's controls hold their presses separately (2026-12-06): a
file with only `right b` leaves a `right stick-x -1 600` written before held, so a stick can stay pushed while a button
is pressed again and again (the stream stall test with a game's menu opened and closed while turning).

## 9. Quest 2 Touch controllers (2026-12-23, issue #77)

Status: **the left one works, worn by the owner on 2026-12-23** (render model, tracking, buttons, thumb rest, Steam Link VR, and
taking turns with the Quest 1 one of the same hand). The right one was **never tried**, the owner has none; what says that it works is in
"The right controller" below. [R] below = read in the binaries or in other people's code, [G] = guess.

### What Meta's Quest 1 software needs (read, after github.com/Juspertinry/q2ctrl-module)

The module is for Meta's Android with Magisk. It replaces two libraries with patched copies and sets one property; it
flashes **no** controller or SyncBoss firmware (it blocks the controller update). Nothing of it is in this repository.

* `libsyncboss.so` (stock sha1 `85a17881…`) knows one controller, LCON (radio hardware byte 0x11, device type 2) [R].
  A Quest 2 controller advertises 0x14 and is refused ("Unexpected pulsar hardware type"). The code for it is there
  (types 4 "Jedi", IR LED configuration, extra registers), only its type table entry is missing [R]. Its firmware is not
  LCON's, so its data would be dropped, and the library could try to write the entry's firmware (LCON's) into it [R].
* `trackingservice` refuses a Jedi controller on a Quest 1 ("Controller … is of unsupported type, ignore.") unless
  `persist.ovr.tracking.freepair` is set [R].
* `libtrackingutils.so` `getControllerModel` picks the LED model from the controller type: 4000 for LCON, 6000 for Jedi
  [R]. The module gives its Quest 2 controllers 7001, by address; so do we, and the left one is tracked with it. The LEDs'
  places do not come from this number: see "The right controller".

### What we do: `src/q1track/q1jedi.c` (libq1jedi)

A bionic library preloaded into the sensors HAL and into `trackingservice` (`device/holo-android-tracking.sh`,
`holo-wmr.sh`, `holo-passthrough.sh`). Meta's files are not changed.

* Sensors HAL: after checking the type table, the LCON entry and the first instructions of both functions, it adds a
  Jedi entry (a copy of LCON's), answers "firmware up to date" for a Jedi and makes every controller firmware update
  fail. If anything differs it changes nothing and Quest 2 controllers stay unknown, as before.
* Firmware updates are also refused by the existing guards (`persist.ovr.skipctrlfwupdate=1`, the firmware archives
  hidden from the HAL; the Quest 1's system has no `jedi_archive.bin`), and the library refuses
  `syncboss_input_update_firmware` itself.
* `trackingservice`: it defines `getControllerModel` (7001 for a Jedi, Meta's answer for anything else), and the
  tracking property area gets `persist.ovr.tracking.freepair=1`.

Around it:

* `fakelogd` adds the device type to `/run/q1track/controllers`, and keeps one controller a hand (the one that connected
  last): before, a replaced controller stayed listed until a reboot.
* The thumb rest: a Jedi sends its touches in two bytes, bits 0-4 the touches (A/X, B/Y, stick, trigger, thumb rest), 5-9
  the proximity in the same order (seen on the wire: `21 00`, `20 02`, `21 02`), where LCON sends one. `q1jedi_touches`
  decodes them; Monado, the driver and vrlink already knew the thumb rest.
* `driver_quest1` (`controller_kind.h`): a hand holding a Quest 2 controller keeps its device (serial, `oculus_touch`
  type, input profile, bindings) and gets the model number "Oculus Quest2 (… Controller)" [G: the name], SteamVR's own
  `oculus_quest2_controller_left/right` render model and that model's tip. Its aim and grip poses are the same as the
  Quest 1 model's [R]. The binding pages keep the `oculus_touch` pictures.
* Steam Link VR (`quest1_vrlink_role.h`): the PC is told the Quest 2 name and render model for that hand.
* A WMR controller has Meta's prediction with either kind paired, or none: it is a Touch controller of our own for Meta's tracking
  (docs/wmr-controllers.md, "A Touch controller of our own for Meta's tracking").

### Limits and unknowns

* Meta mode only (the default). In IMU mode Monado loads `libsyncboss` itself, without this library.
* Pointing direction: the IMU mounting of `controllers.cpp` (and a saved calibration) was made on a Quest 1 controller;
  a Quest 2 one may point off by some degrees [G]. The calibration is per hand, not per kind.
* `ovrstub` still tells `trackingservice` controller model 2; the left Jedi is tracked all the same.

### The right controller (looked at on 2026-12-23, none to try)

Each step a controller goes through, and what in it depends on the side:

| Step | The side | Checked |
| --- | --- | --- |
| Radio, `libsyncboss` | One table entry for both hands, as LCON's; the side is a field the controller gives (`subtype` 1 or 2) | Read; the Quest 1's two controllers share their entry the same way |
| LED model, `trackingservice` | None: the engine has no table for 7001 (the number is nowhere in it). The 15 LEDs' places and normals (`ModelPoints`) are in the factory calibration each controller sends | Read on the headset: the left Quest 2 controller's file has them, and the Quest 1 pair's are each other's mirror |
| Handedness, `libtrackingutils` | Two bits of the HAL's record, whatever the type | Read |
| One controller a hand, the change by a button | By side | Unit tests, both sides (`test_q1ctlpick.c`, `tests/test_pick_wait.py`) |
| Buttons, touches | Same bits: A and B where the left one has X and Y | Read; unit test |
| Name, render model, pointer | `oculus_quest2_controller_right` is in SteamVR, its poses the left one's mirrored, as the driver has them | Read on the headset; unit test |

### A Quest 1 and a Quest 2 controller for the same hand

Both can stay paired, and both can be on. Meta's service takes one controller a hand, the first that connects, and holds on
to it; with two on, the first version showed neither, or the Quest 1 controller drawn as a Quest 2 one (worn, 2026-12-23). So:

* **The last one a button was pressed on is the one in use** (`src/q1track/q1ctlpick.h`; the owner's rule: between two
  controllers a button only, never a touch or a motion). A trigger or a grip pulled half way is a press. The one in use must
  have been left alone for 0.5 s, the other for 0.3 s before its press, and 1.5 s pass between two changes.
* `libq1jedi`, in the sensors HAL, reports the other one as off and keeps its records back. It stands between the HAL and
  `libsyncboss` for the list, the wait for a change and the stream. The wait asks for the list through the library's exported
  name, so **the list is picked from once, there**: picked from twice, the controller put aside read as really off, and its
  button did nothing (the first version, worn).
* A change made by a press gets a **part of its own in the list's generation**. `libq1wmrhal` waits through this library and takes an
  answer with the same generation for a wait whose time is up (libsyncboss answers so): of the owner's first four presses, one
  reached Meta's service; the controller let go of disappeared and the new one "came only sometimes".
  `tests/test_pick_wait.py` runs both libraries as they are preloaded, over a made-up libsyncboss: 20 presses, 20 changes.
* `ovrstub` announces one controller a hand (`ovr_pick`), and tells `trackingservice` that the hand's controller left before
  it announces the next: without that the service kept the first one. It looks at the list ten times a second (once until then).
* **The model goes with the place.** `q1trackd` publishes the LED model of each controller beside its pose (`q1track_shm.h`,
  `type`), and `driver_quest1` shows that one (`controller_kind.h`, `Shown`); with none tracked, between the two, the connected one
  of the list, and nothing is drawn for 0.25 s after a change, the time SteamVR takes to change the model. Before, the kind came from
  the list alone, read every 3 s: the new controller showed as the old one for a second, or the old one as the new one before
  it went (worn). `q1trackd` looks for a new device ten times a second instead of two.

Worn, the last version, seven changes in a row (the headset's log): the model changes 0.1 to 0.4 s after the press, at the moment
the old controller is let go of, and the new one is tracked 0.1 to 0.8 s later. The owner: "perfect, everything goes perfectly well".

Changing the battery from one to the other works too, about 6 s, without a restart.

### Test plan (left Quest 2 controller; done on 2026-12-23, for whoever has a right one: the same steps)

Read only, before installing (any of these differing means: stop):

```
sha1sum /android/system/vendor/lib64/libsyncboss.so     # 85a1788113f1faff2af91cd204f9d59a01e1040a
sha1sum /android/system/lib64/libtrackingutils.so       # 1ee35835de7cba4ad25407bef6612ad21a63b365
ls /android/system/vendor/firmware/ | grep archive      # lcon_archive.bin only
ls /opt/steamvr/resources/rendermodels/ | grep quest2   # oculus_quest2_controller_left, _right
/usr/local/libexec/q1-pair-hal paired                   # the Quest 1 controllers, with their ids
```

1. Install, reboot, pair nothing. `journalctl -u android-sensors-hal | grep q1jedi` says "Quest 2 controllers known to
   libsyncboss", head tracking works and both Quest 1 controllers work as before.
   Back: `rm /data/local/tmp/libq1jedi.so`, reboot (everything that preloads it skips a missing file). The same if the
   sensors HAL does not start.
2. Pairing. It writes the SyncBoss MCU's pairing list and the controller's bond: the Quest 2 controller will then need
   pairing again with its Quest 2. It is the call Steam's "Add controllers" page makes (docs/controller-pairing.md).
   `q1-pair-hal unpair <Quest 1 left id>`; hold Menu + Y on the Quest 2 controller until its LED blinks;
   `q1-pair-hal scan` (one id); `q1-pair-hal pair <id>` (result 0).
   Back: `q1-pair-hal unpair <id>`, then pair the Quest 1 left controller again the same way.
3. `journalctl -u android-sensors-hal | grep "hardware type 4"`; `cat /run/q1track/controllers` ends the line with 4;
   no "unsupported type" in `journalctl -u android-trackingservice`; `ls /data/vendor/misc/sensors/controllercal/`
   has the id (about 8 KB).
4. Worn, in SteamVR: the left hand shows a Quest 2 controller; it follows the hand in position and rotation, also near
   the edges of the view and close to the face (jumps or drift there would point at the LED model); the laser leaves it
   straight ahead; X, Y, Menu, trigger, grip, stick and its click, the touches, a vibration (Test Controller page) and
   the battery level.
5. The Quest 1 right controller at the same time; then hands, and a WMR controller if one is at hand, swapping while
   running.
6. Steam Link VR: the PC's SteamVR shows a Quest 2 controller on the left and the buttons work.
