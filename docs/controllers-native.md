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
  user picked another. Steam's client has a binding of its own there too, that binds nothing (docs/performance.md, "a page nobody had opened"). Laser always shown, trigger clicks, Menu (left) or Oculus (right) = system (dashboard,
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
for that long (0 ends it), across later presses; `<left|right> moving <s> [speed]` does so and swings it in front of the head, 6 cm to the
sides with a turn of the wrist, whatever the real controller does, for benches of what moves with a hand (2026-12-25; with a speed of 0 it is held still there). Each hand's controls hold their presses separately (2026-12-06): a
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

## 10. Quest 3 Touch Plus controllers: can they work? (2026-12-23, issue #78)

Status: **tried on 2026-12-23: the pairing is refused**; since 2026-12-29 the SWD debug port is being explored as a non-flash route.
The Quest 1 and Quest 2 (v72) MCU firmwares were read offline: the link crypto is keyable (AES-CCM), the secure pairing is X25519
ECDH, and the gap is that the ECDH sequence must run in the MCU, which the Quest 1 fw lacks. The route is **not closed** — it is a
SWD runtime-injection project (volatile, no flash), decided next by a Phase-1 SWD session (see the two "2026-12-29 (cont.)"
subsections near the end of this section). What follows was read off the
headset, in Meta's files (the Quest 1's OTA, the Quest 2's v72 OTA, as `installer/sources.json` pins them) and in
[Noculus-VR/TouchPlus-on-Quest-1](https://github.com/Noculus-VR/TouchPlus-on-Quest-1) (a patched Quest 1 `libsyncboss.so` and a probe
script, November 2026, "only limited pairing has been achieved"; nothing of it is in this repository). [R] = read, [G] = guess.

### Which controller it is to Meta's software

* A retail Touch Plus advertises radio hardware byte **0x17** (23) to a Quest 1 [R, Noculus' probe script: its patched builds map
  type 23].
* The Quest 1's `libsyncboss.so` (built 2022-10-27, v2.28.0) knows one controller, LCON (0x11); its type names stop at Raven (8);
  nothing in it names 0x17 [R].
* The Quest 2's last `libsyncboss.so` (v72, built 2025-01-16) has an entry for 0x17: device type 11, "Ruby PRQ", files
  `ruby_prq_archive.bin` and the elk/deerfly firmware of two chips; 0x16 is "Ruby" (type 6), 0x23 "Coulee" (type 10), 0x15 "Starlet"
  (type 5) [R]. v72's tracking engine calls Ruby PRQ the final Ruby device type (`constellation.device_type.rubyprq_as_final_device_type`)
  [R]. So **Touch Plus = Ruby PRQ** [G, strong]. Starlet, with SLAM strings in the tracking engines and a Wi-Fi component in its
  version file, looks like the Touch Pro [G].
* Every field of the Ruby PRQ entry that the Quest 1's library reads is the Jedi's (side codes 0 left 1 right, pairing mode 1, IR LED
  flag 1), except the type, the files and the radio decoder [R]. So the q1jedi way (a copy of LCON's entry with another hardware byte,
  the Jedi's device type 4 for the HAL and `trackingservice`, as Noculus does) is what the Quest 1's library can take.

### (a) The radio: pairing first, and it is the wall

* On the Quest 1 **the pairing is done by the SyncBoss MCU** (nRF52), on one command from the host (`0xca`: the advertised type, a
  zero, and a "secure" byte). The host's `input_pair` always sends that byte 0: the Quest 1's build has the secure path compiled out
  ("Device type 0x%x supports secure pairing but host does not", then "Using legacy pairing") [R].
* The Quest 1's MCU firmware (`/vendor/firmware/syncboss.bin`, built 2022-10-27, nRF SDK 12, sha1 `464ab56f...`) has no ECDH code; its
  one string on it is "Secure pairing not supported" [R].
* The Quest 2's v72 MCU firmware has ECDH pairing (`ecdh_pairing.c`, per-device keys, "ECDH failed - falling back on global key"),
  and the v72 `libsyncboss` refuses to pair any type whose entry is not ECDH-capable: there is no legacy path left on that side [R].
* Noculus' third build "treats a non-zero firmware status in the pair reply as success": the Quest 1's MCU got as far as the device
  management connection to a Touch Plus, then the pairing step answered an error [R, their script's own notes; the status value is
  not published].
* So: the Touch Plus most likely refuses (or half-does) the legacy pairing the Quest 1's MCU offers [G]. **If it does, nothing on the
  host can change it**: the exchange runs inside the MCU's firmware, and writing that firmware is out (AGENTS.md section 2). The pairing
  attempt of the test plan (step 3) settles it.

If it pairs, what follows is small [R, the v72 library's "crystal" decoder (Ruby) against its "rainier" one (Jedi) and the Quest 1's
own processor]:

* battery (chunk 0), IMU (1, 18 bytes), stick (2), trigger and grip (3), buttons (4), state (6) and chunks 8, 9, 11 have the Jedi's
  sizes; their meaning is taken to be the same [G];
* the touch chunk (5) is 4 bytes; bits 0-4 the touches of A/X, B/Y, stick, **thumb rest, trigger** (bits 3 and 4 the other way round
  from a Jedi), bits 5-9 their proximity as a Jedi's, bits 10-11 a sixth pair the Quest 1's record has no field for; bytes 2-3 two
  analog values only later records carry. `q1tp_touches` (`src/q1track/q1touchplus.h`) decodes it;
* chunks 7 and 10 are unknown to crystal, 14, 15 and 17-21 are new: the Quest 1's processor logs an unknown chunk (rate-limited) and
  goes on with the packet [R], so they cost nothing;
* the firmware version check must answer "up to date" (a mismatch drops all the controller's data) and every firmware update stays
  refused: q1jedi already patches the update out for every controller and refuses `syncboss_input_update_firmware`, the only firmware
  function the sensors HAL imports (its `syncboss_internal_*_force_*_update` exports are imported by nothing) [R]; the entry's
  firmware names point to no file;
* haptics (register 0x97) and the IMU scales (register `imu_config`) are taken to be the same registers [G].

### (b) The position

* The IR LEDs are synchronised by the same radio mechanism as the Jedi's (the 60 Hz flag in the buttons chunk, the host setting the
  LED period on a shutter mismatch), and the entry's IR LED flag is the Jedi's [R]. Whether the Quest 1's cameras see them well: not
  known [G].
* The LED model is per controller, in its factory calibration (8168 bytes for a Touch Plus, Noculus), which the HAL reads over the
  radio into `controllercal/` [R for the path, G for the content]. The Quest 1's tracking engine names `CONTROLLER_RUBY_LEFT/RIGHT`
  but has no Ruby PRQ and no Ruby model; v72's engine has both, with an 8-point Ruby LED model built in [R]. Whether the Quest 1's
  `trackingservice`, told "Jedi", takes a Ruby calibration: not known. If it refuses it, the controller gets no pose and no buttons
  in Meta mode, as at the first start without calibration files (section 4) [G].
* Fallbacks if Meta's tracker refuses: 3DoF from the controller's IMU (Monado's IMU mode, which would need this library preloaded),
  or our own WMR tracker fed with the LED model from the calibration file. Both are real work; neither is started.

### (c) SteamVR

* SteamVR's files (an arm64 build with the Frame's drivers, read on the PC; step 0 checks the headset's) have
  `oculus_quest_plus_controller_left/right`, whose aim, grip, hand grip and tip are the Quest 2 model's [R].
  No SteamVR file names a Quest 3 model number; "Meta Quest 3 (Left Controller)" is a guess [G].
* Done, tested for both hands: `controller_kind.h` (device type 11 = a Quest 3 controller: model number, render model, tip) and Steam
  Link VR's `quest1_vrlink_kind` (what the PC is told).
* Left for the integration: `controllers.cpp` to take `q1kind::KindOf(HandType(...))` where it takes `type == JEDI` now; the list
  (`/run/q1track/controllers`, fakelogd) and q1trackd's per-pose type to carry 11 for a Touch Plus, which needs libq1jedi to say which
  connected controller has radio byte 0x17 (the HAL's own log line will say type 4).

### What the Quest 3's own image says (2026-12-23)

Read off the headset in the Quest 3's last full OTA (`eureka`, Android 14, build 53145330037100520, security patch 2026-10-08), a
third party's download given by the owner, kept outside the repository. It looks genuine: the payload's metadata and file hashes match
`payload_properties.txt`, and the metadata signature checks against the zip's own OTA certificate (Meta Platforms,
`stinson_AOSP_releasekey`); there is no independent copy of that certificate to compare with, so this proves consistency, not origin.
Nothing of it is in the repository; the values below are described, and code would read them on the headset at run time.

* **Pairing: no change.** The Quest 3's `libsyncboss` pairs every type by ECDH only ("does not support ECDH pairing" otherwise; the
  advertisement carries an ECDH flag), and knows Jedi, Starlet, Ruby, Ruby PRQ, Coulee, four Caldera variants and some sync devices,
  no LCON [R]. Its SyncBoss firmware (built 2026-12-05) does the ECDH exchange itself and falls back on a "global key" when ECDH fails
  [R]: so a non-ECDH mode still exists in the protocol, which is the only door the Quest 1's firmware has. Whether a Touch Plus walks
  through it is what step 3 shows; Noculus' result says it did not [G].
* **The LED model number.** `trackingservice`'s `OVR::Sensors::ControllerType` is, in order, LCON, JEDI, STARLET, PEN, RUBY, RAVEN,
  RUBYPRQ, BARISTA, COULEE, CALDERA_BARISTA, RUBYSE, COBALT, RUBYBE, RUBY3; its `getControllerModel` table gives RUBY and **RUBYPRQ
  8000** (RUBYSE and RUBYBE 8001, RUBY3 8003, LCON 4000, JEDI 6000, STARLET and RAVEN 7001, PEN none) [R]. The Quest 1's own table
  (`libtrackingutils.so`) is the first six of these, same numbers: **it knows RUBY = 8000, not RUBYPRQ** (type 6 is "unsupported")
  [R]. So a Touch Plus told "Jedi" gets 8000 by its address, as q1jedi gives a Jedi 7001 (`q1tp_controller_model`).
* **The calibration the controller carries.** As on the Quest 1, the HAL reads an opaque blob from the controller
  (`syncboss_input_get_calibration_data`), keeps it in `controllercal/` and the tracking engine decodes it [R]. The Quest 3's engine
  has Ruby calibrations built in for tests, a JSON with the IMU's accelerometer and gyroscope calibration (a 3x3 matrix and an
  offset each), the IMU's position, a lens model and the LED model: **8 LEDs per hand** (7 within about 3 cm on the face, one about
  8 cm away under the handle), each a position, a normal and two more numbers (cone angles? [G]) [R; G that retail units carry the same layout]. The
  IMU's axes are a quarter turn about x from the controller's, the other hand also mirrored [R in those files]. The engine can also
  use built-in nominal ("CAD") LED and IMU models instead (`use_led_cad_calibration`) [R].
* **Does the Quest 1's engine decode it?** Its decoder parses JSON calibrations with the same IMU keys (`TrackedObject`,
  `AccCalibration`, `GyroCalibration`, `ImuPosition`), names `CONTROLLER_RUBY_LEFT/RIGHT`, but has none of the lens or model-point
  keys the Ruby files use, no Ruby PRQ and no CAD models [R]. So it most likely reads the IMU part and fails on the LEDs
  ("invalid_led_data_size" exists for that) [G]. One read-only look at the owner's own Quest 1 and Quest 2 calibration files would tell
  which LED key they use (test plan, step 0).
* **LED timing.** The host sets the controllers' LED on-time at run time from the cameras' exposure (the Quest 3 caps it at what the
  headset allows); the Quest 1's library and `trackingservice` have the same control ("dynamic LED ontime") [R]. The Quest 1's
  cameras' exposure and the LED period would have to match for the blobs to show; not known [G].
* **What the Quest 3 itself runs for it is a hybrid**, out of reach here: `trackingservice.cfg` selects the Ruby pipeline
  (`nice_constellation = "ruby"`), whose engine fuses LED blobs (classic and CNN-detected) with hand tracking and learned models
  stored per headset (`/odm/etc/input_tracking/runtime/eureka/ruby/`: a blob detector, direct pose regression, extended-volume pose
  regression, an IMU-only tracker per hand), run on the XR2 Gen 2's NPU. The Quest 1's engine has no Ruby pipeline, its NPU is not
  that one, and its four cameras are not the Quest 3's. What stays possible is plain constellation: Meta's Quest 1 engine if it takes
  the LED model, else our WMR tracker fed with the 8-LED model read from the controller's own calibration at run time.

### What libq1jedi needs for it (not done until step 3 passes)

`src/q1track/q1touchplus.h` has the logic, with its unit test: the entry (`q1tp_entry`), the table `{LCON, Jedi, Touch Plus, NULL}`
(`q1tp_table`, written last), the version check skipped for both (`q1tp_skip_version_check`), the touches by radio type
(`q1tp_decode_touches`). In `q1jedi.c`: a 4-slot table and a second entry, `up_to_date()` through `q1tp_skip_version_check`, and
`touches()` through `q1tp_decode_touches` with the radio type at `dev+16`. The all-or-nothing check stays `q1jedi_check`: same library,
same bytes. It waits because with the entry in, Steam's "Add controllers" page would pair a Touch Plus held in pairing mode
(`q1-pair-hal watch` pairs the first one it finds), which takes it from its Quest 3 (step 3).

### Test plan, least risky first

Each step: what it changes, how to undo it, what says yes. Stop at the first no. No step writes a firmware, anywhere.

0. **Read only** (nothing changes). On the headset:
   ```
   sha1sum /android/system/vendor/lib64/libsyncboss.so      # 85a1788113f1faff2af91cd204f9d59a01e1040a
   sha1sum /android/system/vendor/firmware/syncboss.bin     # 464ab56fbdcb24cf7c89ca4cbea800483093b7e9
   ls /opt/steamvr/resources/rendermodels/ | grep quest_plus # oculus_quest_plus_controller_left, _right
   journalctl -u android-sensors-hal -b | grep -i -m5 "version"
   ```
   Yes: both sums, both models. A different `syncboss.bin` means the MCU may run another firmware: stop and read it first.
   Then, for the LED model's format, the owner's own Quest 1 / Quest 2 calibration files, sizes and keys only (no id printed):
   ```
   for f in /data/vendor/misc/sensors/controllercal/*; do echo "$(stat -c %s "$f") $(head -c 1 "$f" | od -An -c) $(grep -a -o -E '"[A-Za-z]*(Point|Led|LED|Lens|Model)[A-Za-z]*"' "$f" | sort -u | tr '\n' ' ')"; done
   ```
1. **Advertisement only**, no pairing. One Touch Plus in pairing mode (left: Menu + Y, right: Meta + B, until the LED blinks [G: the
   Quest 2's buttons]), then `/usr/local/libexec/q1-pair-hal scan --raw` and
   `journalctl -u android-sensors-hal --since -2min | grep -i -E "hardware type|advert"`. It holds the HAL's management client: the
   Quest 1 controllers drop and come back in ~1 s (docs/controller-pairing.md). Undo: none needed; let the Touch Plus time out.
   Yes: one advertiser listed (type 0, as the stock library has no entry for it) and "Unexpected pulsar hardware type received: 23".
   Do not write its address anywhere.
2. **Install the entry** (a build of libq1jedi with the integration above), reboot, pair nothing. Yes: "Quest 2 controllers known"
   and a Touch Plus line in the HAL's journal, head tracking and the Quest 1/Quest 2 controllers as before. Undo: put the previous
   `libq1jedi.so` back (or remove it) and reboot.
3. **The pairing**, the step that decides (a). It writes the MCU's pairing list and the Touch Plus's bond: **the Touch Plus will need
   pairing again with the Quest 3.** Touch Plus in pairing mode, `q1-pair-hal scan` (one id), `q1-pair-hal pair <id>`, then
   `journalctl -u android-sensors-hal --since -2min | grep -E "pairing|fw status|status"`.
   Yes: "Using legacy pairing.", result 0, no "fw status", then a connection ("hardware type 4") a few seconds later. No: "Failed to
   pair with device with fw status N": write N in this section, stop; (a) is then closed unless Meta's MCU firmware changes, which
   this project will not do. Undo: `q1-pair-hal unpair <id>` if it was added, re-pair the Touch Plus on the Quest 3.
4. **The data** (if 3 passed), not worn: buttons, touches (thumb rest and trigger in particular), stick, trigger, grip, battery, a
   vibration, in SteamVR's Test Controller page and the HAL's journal ("Unknown chunk type" lines are expected and harmless). The IMU
   at rest: no drift in Monado's 3DoF.
5. **Meta's tracking**: `ls -l /data/vendor/misc/sensors/controllercal/` (a new ~8 KB file), `journalctl -u android-trackingservice |
   grep -i -E "calibration|unsupported|controller"`. Yes: no refusal; then worn, the position near the edges of the view and close to
   the face. No: (b) needs a fallback (above).
6. SteamVR and Steam Link VR: the Quest 3 model in the hand, then on the PC.

### The pairing, tried (2026-12-23)

Steps 0, 2 and 3 on the development headset, with a retail right Touch Plus. Step 0: both sums, both render models; the owner's Quest 1 and
Quest 2 calibration files have the keys the Quest 3's have (`LedOnTime`, `Lensing`, `ModelPoints`), so the format would not have been the
obstacle. Step 2: libq1jedi with the Touch Plus entry (a third in the table; Meta's decoder copies a fixed size for each chunk, so a
longer touch chunk overflows nothing): head tracking and the other controllers as before.

- The scan finds it at once, with the entry in.
- `pair`: `Failed to pair with device with fw status -1`, 0.1 s after the command. **Three times out of three**, the last two from a
  clean list. The SyncBoss adds it to its own list all the same (4 paired, not connected), which is what "limited pairing" looks like
  from the host.
- The controller goes on blinking in pairing mode: for it, nothing was agreed. It never connects.

So the Touch Plus does not take the exchange the Quest 1's SyncBoss offers, and that exchange is in the SyncBoss's firmware, which this
project does not write. Closed on the host's side. The entry was unpaired and the previous library put back. libq1jedi does not
use `q1touchplus.h`: with the entry in, Steam's page would list a controller that cannot work.

### 2026-12-29: a path that is not the host and not a flash — the SWD debug port (issue #78 reopened)

The 2026-12-23 entries closed (a) "on the host's side" and treated the SyncBoss MCU firmware as untouchable because **writing it (flashing) is out** (AGENTS.md section 2, and it risks bricking the one headset). That overlooked a third thing, between "host software" and "flash the MCU": the nRF52's **SWD debug port**, which the Quest 1 kernel already drives. Read in the public GPL kernel (`facebookincubator/oculus-linux-kernel`, the commit `tools/build-boot.sh` pins), nothing of Meta's copied; not yet tried on the headset. [V] = read in the public source, [I] = inferred.

**The channel exists and our build has it.** [V]

* `drivers/staging/oculus/mcu/swd/` is a full ARM CoreSight SW-DP driver, bit-banged over three GPIOs (`oculus,swd-clk`, `oculus,swd-io`, `oculus,pin-reset`). `swd.c` exports, in-kernel: `swd_memory_read`/`swd_memory_write` (**raw read/write of any 32-bit address** via MEM-AP: RAM, core registers, peripherals — not only flash), `swd_halt` (DHCSR), `swd_reset` (AIRCR), and CTRL-AP access (`ERASEALL`, `APPROTECTSTATUS`). It binds to DT `oculus,swd`, a child of `oculus,syncboss`, and inherits the parent's `is_busy`.
* Our SteamOS kernel is configured from `recon/kernel.config` (which has `CONFIG_OCULUS_SWD_SYNCBOSS=y`) + `kernel/steamos.config` (`tools/build-boot.sh`, the real-kernel branch), so the driver **is compiled into our build**.
* The `oculus,syncboss`/`oculus,swd` DT nodes are **not** in the public DTS (the whole `apq8098-v2.1-svr20` include chain, SoC base and pinctrl included, has zero mentions): they live in Meta's unpublished `internal/`/dtbo overlay, present at run time on the device. The `swd` node is in the **retail** DT because Meta field-updates the SyncBoss firmware through this very driver (sysfs `update_firmware`, `oculus,fw-path = "syncboss.bin"`). [I, strong]

**MEM-AP (raw memory) access is open: APPROTECT is disabled.** [V] On nRF52, APPROTECT blocks MEM-AP and leaves only CTRL-AP ERASEALL. But `syncboss_swd_ops.c` updates firmware by **page erase + MEM-AP program** (`syncboss_swd_erase_app`, `syncboss_swd_write_chunk`), never ERASEALL, and `syncboss_swd_finalize` notes *"In Meta OS, we've just completed an update without ERASEALL"*. Page program only works with APPROTECT disabled, so raw `swd_memory_read`/`write` answer on these units.

**What this does and does not buy (honest).**

* It is a **volatile** door: halt + write-RAM/core-regs + run uses no flash (NVMC untouched); a power cycle reverts everything. It is **not flashing** — so no permanent brick, a far lower risk than the flash the owner wants to avoid. This is the "without flashing the MCU" access asked for (2026-12-29).
* It does **not** by itself make a Touch Plus pair. It turns "impossible on the host" into "reverse-engineer Meta's per-device ECDH link pairing in the 2022 nRF firmware, then either drive the firmware's handshake from the host by poking its RAM over SWD, or inject a host-computed session key into a key register the firmware's own AES already uses." Linux does ECDH trivially; the radio is the MCU's.
* **Decisive unknown:** does the stock firmware have **keyable AES link crypto** (just missing the ECDH key agreement), or no link crypto at all? If none, the only SWD route is a volatile *custom* pulsar firmware — which would displace the firmware that also runs the **headset IMU and camera sync**, so it is not realistic. Answered by disassembling `syncboss.bin` (sha1 `464ab56f…`): look for the nRF AES **ECB** (`0x4000E000`) / **CCM** (`0x4000F000`) peripherals in the pulsar/pairing path and for a "set link key" command.
* The steady-state link is ~500 Hz and (per v72's "per-device keys") encrypted; it must be crypted **in the MCU** in real time. SWD bit-banged over GPIO is far too slow to sit in that loop, so only the **pairing handshake** (a few round-trips) can tolerate the host in the loop, never the data stream.

**Staged plan, read-only first, each step reversible, nothing flashed.**

0. **Read-only on the headset** (needs ssh; the owner's install changed its host key, my key is not authorized yet): confirm the driver bound — `/sys/bus/platform/drivers/oculus_swd/`, the `update_status` attribute — and the DT node under `/proc/device-tree`; confirm `CONFIG_OCULUS_SWD_SYNCBOSS=y` in the running `.config`.
1. **A read-only SWD diagnostic** (a small, test-only addition to the swd driver, `tools/headset-dev/`): attach to the **running** core without halting it, read CTRL-AP `APPROTECTSTATUS` + FICR `PART`/`VARIANT`, and dump nRF flash/RAM via MEM-AP. This both proves the channel **and yields `syncboss.bin` directly** (no OTA needed), and can watch the pairing attempt in situ. Run with the owner, headset free, recovery ready: a bad SWD poke can hang the MCU (watchdog → reboot into Android, AGENTS.md section 2) — recoverable by power cycle, no brick.
2. **Offline RE** of the dumped firmware: the crypto capability above, the pairing state machine and its RAM buffers, and the full MCU command table.
3. **If keyable AES:** host-assisted ECDH pairing over SWD + key injection; then the data path already written (`q1touchplus.h`, `src/q1track/q1jedi.c` integration in section 10), tracking (the 8-LED Ruby model), and SteamVR (`controller_kind.h`, already done for device type 11).
4. **If no keyable AES:** the route is effectively closed short of changing the MCU firmware, which this project will not do; prefer the Quest 2 controllers, which already work (section 9).

Nothing above writes the headset or commits a Meta file; a dumped `syncboss.bin` is read for interoperability and kept out of the repository.

### 2026-12-29 (cont.): the firmware read — keyable AES-CCM confirmed, and where the real wall is

Steps 0 and 2 of the plan above are done, read-only, without touching the MCU. The firmware was read off the filesystem, not over
SWD, so no SWD poke was needed to get it. [V] = read on the headset or in disassembly of `syncboss.bin` (sha1 `464ab56f…`).

**Step 0 — the SWD channel is live on the retail device, not only compiled in.** [V]
* The `oculus_swd` platform driver is **bound** to a real DT node: `/sys/bus/platform/drivers/oculus_swd/` links
  `c1ba000.spi:oculusnrf@0:swd@0` → `.../spi12/spi12.0/…:swd@0`, a child of the SPI nRF node. `update_status` reads `idle`
  (and `update_firmware` is the write trigger — never touched).
* The DT node (`/sys/firmware/devicetree/base/soc/spi@c1ba000/oculusnrf@0/swd@0`) gives the MCU and the pins: **`oculus,swd-flavor
  = nrf52832`** (Cortex-M4, 512 KB flash = 128 pages × 4 KB, with AES **ECB** and **CCM** peripherals), `oculus,fw-path =
  "syncboss.bin"`, `flash-page-retained-count = 3` (the top 3 pages, 0x7D000–0x7FFFF, survive a firmware update — the persistent
  pairing/whitelist store), SWD on host GPIOs reset=126, clk=58, io=59.
* So the "needs ssh / my key not authorized" note above is resolved: the owner handed over the other session's key, read-only.

**The firmware came from the filesystem (no SWD dump needed).** [V] `/vendor/firmware/syncboss.bin`, 147920 bytes, sha1
`464ab56f…` — the same build. Read for interoperability, kept out of the repository.

**Step 2 — the pair command, disassembled.** [V] `dispatch_cmd_pulsar_pair` (app_interface.c) decodes its payload as
`{ u32 id_lo @0, u32 id_hi @4, u8 secure @8 }`. `if (secure != 0)` → it fails at once with `app_interface.c:966 "Secure pairing
not supported"` (this is the only secure/ECDH-related code in the image; no curve/Diffie/ECDH strings anywhere). `if (secure == 0)`
→ legacy pair (0x12c60 → core connect 0x12440 → an async work item run by `pulsar_worker.c`, which is where the radio handshake
happens and where a status comes back). The HAL's `input_pair` always sends `secure = 0`, so the 2026-12-23 `fw status -1` was the
**legacy** path's async result — the controller declining the legacy exchange — not the `secure != 0` assert.

**The "decisive unknown" is answered: the link crypto IS keyable.** [V] The firmware has a full link-crypto layer
(`pulsar_crypto.c`, log tag `pulsar.ll.crypto`, `g_crypto_init`, `PULSAR_CRYPTO_BITS_IN_PKTCTR`, encrypted/decrypted packet
queues, `AES key not found`). It is **AES-128-CCM on the nRF CCM peripheral** (base `0x4000F000`, 5 literal refs, all in the
`pulsar_crypto.c` region; **no** ECB use — `0x4000E000` has zero refs), with RNG (`0x4000D000`) for nonces/counters and per-device
keys. The CCM peripheral takes its key from a **RAM** structure via `CCM.CNFPTR` (`0x4000F508` → `{ key[16], pktctr[5], dir,
iv[8] }`). So a host-computed link key could be placed into the live cipher by reading `CNFPTR` over SWD and writing 16 bytes —
**key injection is a concrete, trivial SWD primitive.**

**So the SWD route splits into two halves, and only one of them is reachable without flashing:**
* *Key injection* — **solvable** over SWD (write the 16-byte CCM key at `[CNFPTR]`), volatile, no flash. ✔
* *The ECDH handshake with the controller* — **the wall.** A Touch Plus will only agree a key through the secure (ECDH) radio
  handshake. That handshake must run **in the MCU, in real time, over the pulsar radio** (the same radio also carries the headset
  IMU and camera-sync at ~500 Hz). The 2022 firmware has no ECDH code and no generic "relay this pairing payload" path, so it
  cannot conduct the exchange the controller expects. Adding that code is flashing (out, AGENTS.md §2). The only non-flash
  alternative — driving the nRF RADIO peripheral directly from the host over bit-banged SWD to speak the handshake, while the
  firmware is live on that radio — is not realistic: halting the core to drive it stops the IMU/tracking, and SWD over GPIO is far
  too slow to share the radio's real-time loop.

**Honest conclusion (2026-12-29).** Confirming keyable AES-CCM removes the *key* barrier the 2026-12-23 analysis worried about,
but it does **not** open the route, because the barrier that remains is the *handshake*, which only in-MCU code can perform and
which this project will not add by flashing. On this analysis, **a fully working Touch Plus on the Quest 1 without flashing the MCU
is not achievable.** The one thing not settled from the Quest 1 side alone is the exact controller-side behaviour of that fast
`-1` (local decline vs. immediate radio NACK); a Phase-1 SWD session that *watches* a legacy pair attempt in the MCU's RAM/radio
state (owner present, headset free, recovery ready) could settle it, but even the best case only helps if the Touch Plus has a
non-ECDH acceptance path — and Meta's own v72 library (ECDH-only, no legacy left) and the Quest 3 firmware's secret "global key"
fallback both say it does not. Unless that session surprises us, the recommendation stands: **use the Quest 2 controllers, which
already work (section 9).** Issue #78 reflects this.

### 2026-12-29 (cont.): the v72 reference firmware read — the pairing protocol, and the route is not closed

The owner pushed back: no wall is unbreakable without flashing, keep digging. Right call — the earlier "not achievable" was premature.
The missing piece was the *protocol the Touch Plus expects*, which is not in the Quest 1 firmware but in the **Quest 2 v72 MCU
firmware**, and that OTA is already a pinned dependency (`sources.json` `hands_v72`, hollywood `SQ3A.220605.009.A1`). Pulled offline
from it (repo tools `installer/payload.py` + `ext4read.py`, local file), read for interop, kept out of the repo:
`odm/firmware/syncboss.bin` (v72 MCU fw, sha1 `f7eab2cf…`, 222196 B), `odm/firmware/syncboss-unwind.bin`,
`odm/lib64/libsyncboss.so`, `odm/firmware/jedi_archive.bin` (the Jedi controller fw). [V]

**v72 is a usable reference: same architecture as the Quest 1 MCU** — nRF52 (`nrf52_*.c`), AES-**CCM** link crypto (CCM `0x4000F000`,
no ECB), image based at 0x0. So its pairing code reads directly against the Quest 1's. [V]

**The secure-pairing protocol, from v72's `ecdh_pairing.c` strings and code.** [V/R] It is **ECDH over Curve25519** (`x25519.c`):
* `Starting secure pairing` → `Generating keypair` → `Done generating public-private pair`;
* read the controller's public key over the link (`Failed to enqueue public key read for ECDH sequence`, `Bad response to
  ecdh_public_key request`);
* `Calculated shared secret` (X25519);
* `Sending encrypted pairing info` (`ecdh_pairing_with_pdk request`, PDK = per-device key), with two fallbacks: on a bad PDK
  response, `falling back to ecdh pairing without per device keys` (`ecdh_pairing request`); and on ECDH failing outright,
  `ECDH failed - falling back on global key`;
* states `PAIRING_STATE_INITIATED / SENDING_KEY / SENDING_KEY_NO_PDK / INVALID`; `Secure pairing success!` / `failed. Status %d`.

The exchange runs **over the connected pulsar link as part of the pairing sequence** (reads/writes to the controller), not as generic
host commands. So to pair a Ruby PRQ the MCU must *run this sequence itself*. The Quest 1 fw has none of it (no `x25519`, no
`ecdh_pairing`, only the one `Secure pairing not supported` reject). That is the whole gap — precise now, not a mystery.

**So the non-flash route, restated honestly.** It is **not** closed; it is a real reverse-engineering + runtime-injection project:
* The handshake math (X25519, HKDF/CCM key) is trivial on the host (Linux). The hard part is making the **MCU's radio** carry the
  ecdh public-key read and the encrypted-pairing-info write to the controller, which only in-MCU code does.
* The non-flash way to add that code is **SWD runtime injection**: with the core briefly halted (a one-off pairing is not the 500 Hz
  data loop, so a short tracking pause is acceptable), write a pairing routine into the MCU's RAM and run it — or use the
  Cortex-M4 **FPB** (flash-patch/breakpoint unit, volatile, no flash) to splice it into the pulsar pairing path — with v72's
  `ecdh_pairing.c` as the reference for every message, and the derived link key dropped into the live cipher at `CCM.CNFPTR`
  (`0x4000F508`). Volatile throughout: a power cycle reverts it, no brick.
* The `global key` is a lead (a constant extractable from v72) but likely does **not** shortcut this: it is reached only after the
  ECDH sequence has started and failed, so it still needs the sequence machinery; it would only help if the controller accepts it
  with no ECDH attempted, which is unverified.

**The one thing static RE can't settle** is whether a Ruby PRQ will even *connect* (associate) to the Quest 1 MCU before any ECDH —
i.e. whether the fast `-1` is the controller refusing to associate, or associating then refusing the legacy key step. That decides how
big the injection must be (drive only the ECDH over an existing link, vs. drive association too). It is answered by a **Phase-1 SWD
session that watches a pair attempt in the MCU's RAM/radio state** (owner present, headset free, recovery ready) — the next concrete
step. Effort is real (weeks, not an afternoon) and the payoff is uncertain, so whether to spend it on the one headset is the owner's
call; the Quest 2 controllers remain the working option meanwhile.

### 2026-12-29 (cont.): the Touch Plus's own firmware read — a host-version gate, and a legacy path in the controller

The owner offered a Quest 3 firmware. Found the exact `eureka` build the recon used (`q3_53145330037100520`) on the same mirror the
OTAs are pinned to, and pulled **only the `odm` partition by ranged reads** (repo `payload.py` + `q1net.Remote`, ~tens of MB, not the
1.26 GB zip). Read offline, kept out of the repo. It carries the piece that was missing: **the Touch Plus's own controller firmware**,
`ruby_prq_archive.bin` — a tar of `elk-app.bin` (the controller's main MCU, 127 KB, load base **0x14100**, stored in its `dAeH`
header), `deerfly-app.bin` (the radio chip) and their SPL updaters — plus the Quest 3 MCU `syncboss.bin` (current ECDH) and
unwind/symbol blobs. [V]

Two strings in `elk-app` reframe the problem, away from "must inject full ECDH":
* **`Invalid host Pulsar version detected, stopping seek`** (elk seek path). The controller, while *seeking* a host, checks the
  **host's pulsar protocol version** and gives up if it is incompatible — a gate that fires **before** any pairing crypto. In the
  seek-result mapping (elk 0x1492c) the internal result `0x10` is exactly this case → it logs and returns error 5. If the Quest 1's
  2022 pulsar version is below what a Ruby PRQ requires, the controller never proceeds — which would look just like the fast
  `fw status -1` of 2026-12-23. [R]
* **`Must use legacy nonce for connection negotiation`** (`device_pairing_packet_handlers.c`) — the controller *does* carry a legacy
  path in its connection negotiation. [R]

So the blocker may be a **version handshake**, not a hard ECDH-only wall. That matters: bumping the pulsar version the Quest 1 MCU
advertises (a small, volatile SWD/FPB poke) is a far smaller intervention than injecting an X25519 handshake. **Not yet confirmed** —
open RE questions, all answerable offline from the firmwares now in hand:
1. what pulsar version a Ruby PRQ requires at seek, and what the Quest 1 MCU advertises (find both constants);
2. whether the elk legacy path covers initial *pairing* or only *reconnection* of an already-paired device;
3. what exactly produces the 2022 `-1` — this version gate, or a later crypto step.

If (1) shows a version gap and (2) shows legacy pairing is accepted, the route could be a small version-advertisement patch plus the
AES-CCM key handling already mapped — no ECDH at all. The Phase-1 SWD session (watch a pair attempt) then confirms on the device.
Firmwares held for RE in the session scratchpad only; none enters the repo.

### 2026-12-29 (cont.): Phase-1 done on the device — the SWD channel works read-only, MEM-AP is open [V]

The owner freed the headset. Ran a **read-only** SWD probe (`tools/headset-dev/swdprobe.c`, a userspace sysfs-GPIO port of the kernel
`swd.c` DAP sequence; drives only swdclk gpio 58 / swdio gpio 59, never the reset gpio 126, no halt, no target writes). Method: unbind
`oculus_swd` to free the GPIOs, run the probe, rebind — all reversible. Results, all clean:
* **IDCODE `0x2ba01477`** — the nRF52 SW-DP. The bit-banged channel works from userspace, no kernel rebuild.
* **`APPROTECTSTATUS = 1` → MEM-AP OPEN.** Raw read/write of any nRF52 address over SWD is available (this is what makes the whole
  non-flash route possible — key injection at `CCM.CNFPTR`, FPB patching, reading live pairing state).
* **FICR.PART `0x52832`**, CODEPAGESIZE 4096, CODESIZE 128 (512 KB flash), INFO.RAM 64, INFO.FLASH 512 — nRF52832, as the DT said.
* **Flash read over SWD == our `syncboss.bin` byte for byte** (SP `0x2000f000`, reset `0x00018589`, `0x185b1`, `0x8bd1`, …) — the live
  MCU runs the firmware we RE'd and MEM-AP reads are correct.
* **No disturbance:** the MCU kept streaming the IMU (`/dev/syncboss_stream0` returned live data right after), driver rebound, system
  stable. The `0xcacacaca "SPI transaction rejected"` lines in dmesg also appear in the baseline (a normal SyncBoss SPI hiccup); the
  `swd-core ... dummy regulator` line is a harmless bind-time warning.

So the entire **non-flash foundation is proven on the hardware**: we can read and write the nRF52's RAM, registers and (if ever needed)
flash over SWD, at runtime, without stopping the IMU. What remains is *what* to poke, which is the RE above (the version gate / legacy
path) plus a device session that watches a real Touch Plus pair attempt (owner + a controller in pairing mode).

### 2026-12-29 (cont.): the pair attempt watched on the wire, and the deviceid/whitelist-mode fix [V]

Owner + a Touch Plus in pairing mode. Two results.

**1. deviceid → whitelist mode (fixed, verified).** The sensors HAL logged `syncboss_hal_hw_rev.c: Failed to read property
ro.vendor.hw.deviceid` → `syncboss_hal_impl_input.c: Failed to get hardware rev, not configuring whitelist mode`. Android's
`/vendor/bin/board_init` sets that property at boot from libdeviceid (`/sys/devices/soc0/platform_version`); it never runs under SteamOS,
so the controller whitelist (the MCU per-device key store that secure pairing needs) was never configured. `device/holo-android-blobs.sh`
now seeds `ro.vendor.hw.deviceid` + `ro.vendor.product.model_extended` from `board_init`'s read-only dump (this board: deviceid 2006,
model DVT). Verified on the device: after a tracking-stack restart the HAL no longer logs the error, and the working Quest 2 controllers
still connect (no regression).

**2. the pair, captured on the SyncBoss command channel.** A small bionic `LD_PRELOAD` into the HAL (`tools/headset-dev/sbtrace.c`,
shadowing the `libq1wmrhal.so` preload for the test only) hex-logged the `/dev/syncboss0` + `/dev/syncboss_control0` traffic during a
`q1-pair-hal pair`. The command wire format is `[opcode][seq][len][payload]`; replies come on the control fd as `01 03 00 [reg] [seq]
[len] [data]`. The pair sequence to the Touch Plus (controller address/serial redacted — personal data):

* `0x02`/`0x03` with `reg 0x7c` → reads the **device list** (one entry each = `[8-B addr][01 hwtype subtype rev][00000000]`; the Touch Plus
  is **hwtype `0x17`**, as `q1touchplus.h` has it, subtype/rev `01 9a`; Quest 2 is hwtype `0x11`/`0x14`).
* `reg 0x90` → **device info** (type + ASCII serial + version string); `reg 0x8f` → the **whitelist** entries (addr + metadata, **no key
  bytes on the wire**).
* `0xc8 [addr][b8 0b 00 00]` → status **0** (a DM/connect step succeeds).
* `0xca [01 17 01 9a …]` (the device descriptor, hwtype `0x17`) = the **pair command** → reply `ffffffff` = **-1**. This is the
  `pulsar_manager_pair.c:129 fw status -1`.

**Decisive:** the MCU rejects the pair of a secure-pairing device (hwtype `0x17`) **at the pair command, before any handshake** — there is
**no X25519 public-key read, no ECDH packet, no 32-byte key anywhere** in the exchange (checked the whole capture). So there is no "pubkey
register" to read on the Quest 1 side, and the host command interface offers no raw DM-packet send (only the high-level `0xca`, which is
refused). Host-driven ECDH over the normal command channel is therefore blocked. The remaining non-flash routes are: **(a)** drive the
nRF52's radio/DM a level below the firmware's pair gate over **SWD** (proven read/write foundation above) to run the ECDH handshake with the
controller ourselves; **(b)** find whether the `0xc8` DM-connect step opens a lower-level data path to the controller that reg read/write can
drive (needs active probing, not just the passive capture). The `sbtrace.c` harness is the basis for that next, active probe.

### 2026-12-29 (cont.): the firmware reverse-engineered with Ghidra — the complete secure-pairing protocol [V/I]

Everything above says *where* the wall is (the MCU refuses the pair of a secure-pairing device before any handshake) and that the only
non-flash way through is to run the handshake ourselves. To do that we first had to know, exactly, what the handshake *is*. This section is
the write-up of that reverse engineering: the method, the protocol, the two firmwares' function maps, and the plan it feeds. None of the
binaries it describes are in the repository (they are Meta's; see section 3); these are our own notes about them.

Tags as elsewhere on this page: **[V]** = read off the disassembly, **[I]** = inferred, to be confirmed on hardware. Addresses are
Ghidra's auto-names (`FUN_<addr>`, `DAT_<addr>`) at the load base below; they are handles into firmware we do not ship, kept here so the next
person does not redo the decompilation.

#### Method (so it can be redone)

- **The binaries.** Three nRF52 firmwares, all obtained from public OTA images and kept out of the repo: the Quest 1 `syncboss.bin` (the MCU
  we must drive), the Quest 2 **v72** `syncboss.bin`, and the Quest 3 `syncboss.bin`. The v72/Q3 images are the "Rosetta stone": they contain
  the secure-pairing code the Quest 1 lacks, for the **same** nRF52 + AES-CCM architecture, so their handshake is directly transferable.
- **Loader.** All three are **base-0** raw Cortex-M images (`ARM:LE:32:Cortex`, `-loader BinaryLoader -loader-baseAddr 0x0`). Base 0 is
  confirmed by the reset vector table at `0x0` and, for the Quest 1, by the SWD flash read matching the file byte-for-byte. (The *controller*
  blobs `elk-app.bin`/`deerfly-app.bin` are header-wrapped, not base-0 — a separate exercise, not needed for the host-side handshake.)
- **Toolchain.** Ghidra **12.2**, which requires **JDK 25** (`application.java.min=25`; JDK 21 is rejected). Both are kept portable in the
  session scratchpad. It runs headless from WSL as a **harness background task** — a plain `nohup` is killed when the `wsl` invocation exits.
  Scripts committed in `tools/headset-dev/ghidra/`: `Q1Dump.java` (dump every function + a keyword-string→code search) and `Q1Decomp.java`
  (decompile a comma-separated list of addresses, listing callees). `README.md` there has the exact recipe.
- **The one real obstacle: token-based logging.** The firmware does **not** reference its log/format strings by absolute address — the
  logger takes a numeric token and the string lives in a descriptor table, so a naive "find the string, follow the xref" turns up nothing
  (zero literal-pool xrefs resolve to the message text). `Q1Dump.java`'s 2-hop pointer search works around it for the console/dispatch
  strings, which *are* referenced; for the ECDH internals the way in was the **state machine's shape** (a function that X25519-multiplies,
  then fills a session struct, then calls a CCM routine) rather than any string.

#### The Quest 3 secure-pairing protocol: X25519 ECDH (`ecdh_pairing.c`) [V]

Pairing is a short exchange of **Device-Management (DM) packets** between the headset MCU and the controller, carried over
`pulsar_dm_host.c`. One session struct holds the whole state; one framing primitive sends each request and matches its reply.

**The session struct** (offsets within it, [V] for the layout, [I] for a couple of the meanings):

| Offset | Size | Contents |
|---|---|---|
| `0x00` | 1 | state: 1 = start, 2 = sent our pubkey, 3 = got controller pubkey, 4 = sent PDK, 5 = sent no-PDK |
| `0x01` | 32 | our X25519 **private** key |
| `0x21` | 32 | our X25519 **public** key |
| `0x41` | 32 | **controller's** X25519 public key |
| `0x61` | 32 | X25519 **shared secret** |
| `0x88` | 8 | nonce / counter for CCM [I] |
| `0x90` | 8 | device address |
| `0x98` | 1 | device handle |
| `0xa1` | … | encrypted pairing-info output |

**The framing primitive** `FUN_00045eec(req_type, dev_handle, resp_ptr, req_hdr_ptr, len=0x20)` builds a DM packet
`[req_type(1)][dev(1)][len(1)][20-byte header][data]`, where header byte `0x13` is a **tag** that both selects the operation and matches the
reply. Three tags are used: `0x12` = public-key request, `0x1d` = pairing-info-with-PDK, `0x11` = pairing-info-no-PDK. It queues through
`FUN_00022a68` + `FUN_000476cc`.

**The handshake, step by step** (functions: `initiate_secure_pairing` = `FUN_0004835c`; enqueue pubkey read = `FUN_0004800c`; response
handler = `FUN_00048404`; compute+send = `FUN_000481d4`; send pairing info = `FUN_00048118`; result = `FUN_00047f6c`):

1. **Keypair.** `FUN_0002682c` = X25519 `scalarmult_base`: private key at `+0x01` → public key at `+0x21`. State → 1.
2. **Send our pubkey.** `req_type 0`, tag `0x12`, payload = our 32-byte pubkey, 2000 ms timeout. State → 2.
3. **Receive controller pubkey.** The response handler `FUN_00048404(handle, status, resp, len)`, at state 2, checks `status == 0` and
   `resp[0x13] == 0x12`, then copies the 32 bytes at `resp[0x14]` to session `+0x41`. State → 3, and it schedules the compute step.
4. **Shared secret.** `FUN_000268c8(out, scalar, point, 0)` = X25519 of our private key (`+0x01`) with their public key (`+0x41`) →
   session `+0x61`.
5. **Key + plaintext.** `FUN_0001b328(session+0x61)` loads the key into the nRF **CCM** peripheral; the plaintext is
   `[4-byte header][16-byte PDK]` = 20 bytes (`0x14`).
6. **Encrypt.** `FUN_0001b428` = AES-128-**CCM**; it returns `len + 4`, i.e. it appends a **4-byte MIC**, giving 24 bytes (`0x18`) written at
   session `+0xa1`.
7. **Send pairing info.** `req_type 1`, tag `0x1d` (with PDK) or `0x11` (no PDK), payload = the 24-byte ciphertext (in a 0x20 field). State →
   4 or 5.
8. **Result.** On success the **16-byte PDK is now the per-device link key**, held by both sides. On failure the state machine retries
   without a PDK (state 5) and, failing that, falls back to a fixed "global key" (`ECDH failed - falling back on global key`).

**The crypto, exactly** (the last functions decompiled, 2026-12-29):

- **KEK = the first 16 bytes of the X25519 shared secret, loaded directly as the CCM key.** `FUN_0001b328` copies 16 bytes from the shared
  secret at `+0x61` into the CCM key buffer. No key-derivation step (no HKDF, no hash) was found between the shared secret and the CCM key —
  the raw secret's low half *is* the KEK. [V for the copy, I that nothing derives it]
- **The 4-byte header** (`FUN_0004663c` → `FUN_000191e4`) is the **low 32 bits of the nRF52 FICR `DEVICEID`** (`FUN_000191e4` returns
  `CONCAT44(*0x10000064, *0x10000060)`, the factory 64-bit device identifier at `FICR.DEVICEID[0..1]`). Its role in the plaintext is most
  likely a key-id / associated bit of identity; it is **not secret** (FICR is readable, including over SWD). [V for the source, I for the role]
- **The 16-byte PDK** (`FUN_0004458c`) is read from a fixed store via `FUN_000444f8` (returns the pointer `DAT_000444fc`), guarded by
  `FUN_00015cc0`, which is a **"region is blank" test** — it returns 1 only if every byte of the region is `0xFF` (erased flash). So the PDK
  is a **persisted** key: if the store is blank it is (re)generated, otherwise the stored one is reused. `FUN_00018850` is the byte-by-byte
  NVMC/flash writer that persists it (polls a ready flag, writes each byte). [V]
- **The nonce** is the 8-byte field at session `+0x88`; the nRF CCM peripheral builds its full nonce around it. Exact construction not yet
  pinned. [I]
- Helpers seen alongside: `FUN_0004a538` = `memcpy`, `FUN_0004a554` = an overlap-checked `memmove` wrapper (calls `memcpy` or the real
  `memmove` after a range check). [V]

In one line: **shared secret = X25519(ours, theirs); KEK = shared_secret[0:16]; ciphertext = AES-CCM(KEK, nonce, [FICR-id || PDK]) with a
4-byte MIC; the PDK is the link key.** All of X25519 and AES-CCM are trivial to do on the host — the only thing the host cannot do today is
*carry the DM packets to the controller*, because the Quest 1 MCU refuses before the handshake.

#### The Quest 1 MCU: the transport it *does* have (`syncboss.bin`, base 0) [V]

The Quest 1 firmware has **no** ECDH / X25519 / PDK / secure-pairing code — that is the entire, exact gap. But it has the complete DM
transport and the AES-CCM key store underneath the pair gate, which is what an SWD-driven handshake would call:

- **DM connect** — `FUN_00012b50(dev_lo, dev_hi, retries)` → 0 OK / -116 timeout / -22 if not in DM mode. This is the `0xc8` wire command
  seen in the capture (which *succeeds*). Path: `FUN_00012b04` → `FUN_00010e94` (fires DM op type 8).
- **DM send** — `FUN_00010f44(dev, pkt_id, len, data)` (pkt_id < 0x40, len ≤ 0xfd); low-priority variant `FUN_00010fbc`. The core enqueue
  `FUN_00010bc8` writes header `(pkt_id<<1)|flag` at struct `+0x27a`, length at `+0x379`, data at `+0x27c`, a busy flag at `+0x278`, and
  fires the send via `FUN_0000d6cc`. **This is the primitive our handshake would call to push each ECDH DM packet.**
- **DM handlers / RX** — `FUN_00010df8` registers the DM handlers at struct `+0x214..+0x220`. The RX landing buffer (where a reply's bytes
  arrive, which SWD would read to get the controller's pubkey) is **still to be located**.
- **AES key injection** — `FUN_0000eb1c(key16_ptr, …)` copies 16 bytes into the CCM key buffer `DAT_0000eb88` and sets state
  (`+0x304 = 2`, `+0x500 = 2`). **This is where our host-derived PDK would be dropped** for the live session.
- **Whitelist (persistent key store)** — add via `FUN_000040d8` → `FUN_00012f64(dev_lo, dev_hi, …)`; per-device key lookup `FUN_0000443c`
  (the `AES key not found` path). This is where the PDK must land to survive a reconnect.
- **The pair gate** — `FUN_00001ffc` dispatches the pair (`FUN_00012440` worker, `FUN_00012c04`); this is the `0xca` command that returns
  `-1` for a secure-pairing controller. CL-host start: `FUN_0000f2ec`.

#### The plan this feeds: an SWD remote-procedure-call harness

The read/write SWD foundation is already proven on the device (MEM-AP open, any RAM/register readable and writable while the IMU keeps
streaming — see the Phase-1 entry above). The handshake above is a short, one-off exchange. So the route is: **halt the MCU at a safe point,
call its own DM functions over SWD to run the exchange, do the maths on the host, and inject the result** — flash is never written:

1. Host generates an X25519 keypair.
2. SWD: `FUN_00012b50` to DM-connect the Touch Plus (the Quest 1 already does this step — `0xc8` succeeds).
3. SWD: `FUN_00010f44` to send our pubkey as a DM packet with the controller's expected tag; read the reply from the RX buffer to get the
   controller's pubkey.
4. Host: shared secret = X25519(ours, theirs); KEK = secret[0:16]; ciphertext = AES-CCM(KEK, nonce, [id || PDK]).
5. SWD: `FUN_00010f44` to send the pairing-info packet.
6. SWD: inject the PDK as the live CCM key (`FUN_0000eb1c`) and add it to the whitelist (`FUN_00012f64`) so the connection survives.

After step 6 the pairing is persistent in the MCU's own whitelist, and ordinary (legacy-nonce) reconnection works with **no SWD at all** —
SWD is needed once, for the pairing, not for use.

The three items left open at the time of writing — the Quest 1 DM RX path, the request-framing details, and the CCM nonce — were then all
pinned; see the next entry.

### 2026-12-29 (cont.): the three open items closed, and the SWD surface shrinks [V/I]

A second Ghidra pass (callers via a new `Q1Xref.java`, then the handler table and the request/stream functions on both firmwares) closed the
three items above. The picture is now complete enough to build the harness, and smaller than it looked.

**1. The CCM nonce, and a correction.** The compute-and-send step (Q3 `FUN_000481d4`) does, in order: shared secret =
`X25519(priv@+0x01, their_pub@+0x41)` → `+0x61`; load the key (`FUN_0001b328`, which copies **16 bytes from the shared secret at `+0x61`** into
the CCM key buffer — KEK = `shared_secret[0:16]`, no KDF, confirmed again); **fill 8 random bytes at `+0x88`**; build the plaintext
`[4-byte header (FICR id)][16-byte PDK]` (20 bytes); AES-CCM encrypt into `+0xa1` (24 bytes = 20 + 4-byte MIC). The nonce is those **8 random
bytes**, and the generator `FUN_00018850` (which a previous entry mis-read as a flash writer) is in fact the **nRF RNG reader** — it polls the
RNG `VALRDY` event and reads the `VALUE` register byte by byte. After the encrypt, the 8-byte nonce is copied to `+0x99`, immediately below the
ciphertext at `+0xa1`, so the pairing-info payload sent to the controller is the contiguous **32 bytes `[8-byte nonce][24-byte CCM(header‖PDK)+MIC]`**
— the controller gets the nonce it needs to decrypt. [V for the layout, I that `+0x99` is the send pointer]

**2. The request framing (tag ↔ pkt_id).** The pairing requests are built by Q3 `FUN_00045eec(req_type, dev, header_ptr, data_ptr, len)` and
sent by its two callers:

* `FUN_0004800c` (public-key read): `req_type = 0`, a 20-byte header that is all zero except `header[0x10..0x11] = 2000` (the reply timeout,
  little-endian) and **`header[0x13] = 0x12`** (the tag), and `data` = our 32-byte public key.
* `FUN_00048118` (pairing info): `req_type = 1`, header with `header[0x13] = 0x1d` (with-PDK) or `0x11` (no-PDK, when the state is 5), and
  `data` = the 32-byte pairing-info payload from item 1.

So **`req_type` (0 or 1) is the DM pkt_id / endpoint**, and the **tag** at `header[0x13]` (`0x12`/`0x1d`/`0x11`) is what the response is matched
against. `FUN_00045eec` pushes the whole `[req_type][dev][len][20-byte header][data]` into a ring (`FUN_00022a68`) and kicks a **DM op type 8**
transfer (`FUN_000476cc`) — the same op the Quest 1 fires for a DM transfer.

**3. The Quest 1 RX path — and it is register-based, so the host already receives replies.** On the Quest 1 the DM handlers are registered by
`FUN_000123f8` → `FUN_00010df8` from a table at `*0x12420` = `0x21144`, into the DM struct at **`0x2000a1a8`** (RAM): `+0x218` =
`FUN_00011f0c`, `+0x214` = `FUN_00012060`, `+0x21c` = `FUN_00011f50`, `+0x220` = `FUN_00011ec0`. What those handlers do with a received packet
is the key finding:

* `FUN_00011ec0` (`+0x220`, generic DM data) assembles `[header][data]` and calls `FUN_000041e0` → **`FUN_00013324(0x8f, …)`**.
* `FUN_00011f0c` (`+0x218`, a 32-byte payload) calls `FUN_000041d4` → **`FUN_00013324(0x90, 0xff, …, 0x29)`**.
* `FUN_00011f50` (`+0x21c`) is the connect-completion handler (sets a status + done flag).

`FUN_00013324(reg, flag, data, len)` builds `[reg][flag][len][data]` and enqueues it **onto the stream the host reads** (`/dev/syncboss0`) —
exactly the `01 03 00 [reg][seq][len][data]` replies that `sbtrace` captured. In other words **a DM reply is delivered to the host
automatically, tagged by a register id** (`0x8f` for generic DM data, `0x90` for device info). There is no separate "RX buffer to read over
SWD": the reply flows to the host on the normal stream.

The Quest 1 also already has the **tag-framed request primitive** itself — `FUN_00012440(req_type, dev, header_ptr, data_ptr, len)`, the exact
counterpart of Q3's `FUN_00045eec` (same `[req_type][dev][len][header][data]` layout, pushed to a ring `DAT_0001254c`, kicked by
`FUN_00004260`). Today it is reached only from the legacy pair worker (`FUN_00001ffc` → `FUN_00012440(1, dev, …, 0x14)`), with the type byte at
`header[0x12]` rather than Q3's `header[0x13]` — a one-byte layout difference between the firmware versions, to confirm on the wire.

**What this does to the plan.** The SWD surface is smaller than the earlier entry assumed. Of the three things a pairing needs:

* **Send the ECDH requests** — the *only* real gap. The host command interface has no raw/tag-framed DM send (only the high-level pair command
  `0xca`, which the MCU refuses for a secure-pairing device). So this is what SWD does: call `FUN_00012440` (preferred — it does the framing and
  reply-correlation) or the lower `FUN_00010f44`, to push our public-key and pairing-info requests.
* **Read the replies** — **not a gap.** They arrive on the host stream tagged `0x8f`/`0x90` (`FUN_00013324`). The host just reads them; no SWD,
  no breakpoint, no hunting a RAM buffer.
* **Inject the derived key** — a gap. No host command sets a per-device AES key to a value we choose. SWD writes the 16-byte PDK as the live CCM
  key (`FUN_0000eb1c`) and stores it in the whitelist (`FUN_00012f64`) so the connection survives.

### 2026-12-29 (cont.): the controller firmware (elk-app) read, and why the pubkey request gets no reply yet [I]

With the DM connect solid and the request framing matched to the Quest 3 syncboss (above), the Touch Plus still sends no reply. To find out why
without guessing, both the Quest 3 syncboss and the **controller's own firmware** were read (the user: read the Quest 3 firmware and the
controller's, not blind trial).

The Quest 3 syncboss, unlike the Quest 1's, keeps its log strings, so its pairing path reads directly: the pair command handler `FUN_00047770`
("Pairing controller", which checks the host version `(w>>8)&0xff < 0x12`) calls `FUN_0004835c` ("Starting secure pairing"), which only sets the
host session state and schedules `FUN_0004800c`; that generates the X25519 keypair and sends the public-key request. So the **first on-wire packet
to the controller is the public-key request itself** — there is no separate "start pairing" packet to the controller before it. And the Quest 3
`dmm_connect` (`FUN_00046708`) is byte-for-byte the Quest 1's `FUN_00012b50`: the connect carries no pairing flag. So a well-formed public-key
request to a controller in pairing mode should, in principle, be answered.

The controller firmware is `elk-app.bin` inside the Quest 3 controller OTA (`ruby_prq_archive.bin`), a Cortex-M Thumb image with a 0x100-byte
header and load base **0x14100**. Loaded into Ghidra (base 0x14000 so the header sits at 0x14000 and code at 0x14100), it keeps its strings. The
pairing machinery is there: `device_pairing_packet_handlers.c` (the packet dispatch `FUN_00028500`, a switch on the command byte), `pulsar_crypto.c`,
a connection-negotiation step with its own endpoint and a **legacy nonce** ("accept_pkt->endpoint != CONN_NEG_SLOT", "Must use legacy nonce for
connection negotiation"), rejection paths ("Received connection rejection from host", `WIRELESS_CONNECTION_REJECTED`), and — the strongest lead for
a controller on old firmware — a **host-version gate during seek**: "Invalid host Pulsar version detected, stopping seek". The controller checks the
host's pulsar version; if it is unacceptable it stops. Several of these functions (the crypto user, the negotiation, the version gate) are reached
through function pointers and were left unanalysed by Ghidra's auto-analysis, so pinning the exact required version and the public-key responder
needs forcing those functions in (next step).

So the three live-settleable hypotheses for the silence are: (a) the request is not actually transmitted over the radio (verify by breakpointing the
Quest 1 DM transmit, not just the enqueue `FUN_00012440`); (b) the controller's secure-pairing responder is not armed on this connection — the
connection negotiation (legacy nonce) or the pairing-start that the Quest 1's `0xca` would carry (but rejects locally before transmit) may be
required first; (c) the host-version gate rejects the Quest 1's advertised pulsar version. The capture harness itself is proven (it reliably catches
the firmware's host-push calls `FUN_00013324`/`FUN_000133d4`), so the silence is real, not a capture miss.

So the harness is: **over SWD, call `FUN_00012440` to send the two ECDH requests; read the controller's replies from the normal
`/dev/syncboss0` stream; do X25519 + AES-CCM on the host; over SWD, inject the PDK with `FUN_0000eb1c` + `FUN_00012f64`.** Flash is never
written. The handful of things left are live-only: the tag's wire offset (`0x12` vs `0x13`), the exact controller endpoint the requests must
target, and confirming that an SWD-injected `FUN_00012440` request has its reply routed to the stream like a firmware-issued one.

Tooling committed for this pass: `tools/headset-dev/ghidra/Q1Xref.java` (headless caller/data-reference finder, the companion to `Q1Dump`/
`Q1Decomp`).

### 2026-12-29 (cont.): the host-side pairing crypto, in software and proven

With the protocol pinned, the whole pairing crypto was written as a self-contained, dependency-free C module and proven against the
standard test vectors, with no headset and no controller — the "do the crypto in software" half of the route, and the part that can be
made certain offline. In `tools/headset-dev/touchpair/` (its `README.md` has the detail):

* `x25519.{c,h}` — X25519 (RFC 7748), clean-room, radix-2^51 field arithmetic (needs `__int128`: GCC/Clang, as on the headset and the
  Linux CI), constant-time Montgomery ladder.
* `aes_ccm.{c,h}` — AES-128 (FIPS-197) and AES-128-CCM (RFC 3610), clean-room, the primitive the nRF52 CCM peripheral computes on both ends.
* `tp_proto.{c,h}` — builds the two ECDH DM requests and derives the link key, byte-for-byte as reconstructed above.
* `test_touchpair.c` — known-answer tests (X25519 RFC 7748 §5.2 and §6.1 plus a full Alice/Bob agreement; AES FIPS-197; CCM RFC 3610
  vectors #1 and #3) and the DM request / payload byte layout. Wired into `tests/test_native.py`; the full suite is green.

This crypto is **independent of the controller's firmware version** — X25519/CCM/PDK is Meta's core pairing security, which does not
change between Touch Plus firmware revisions, so it holds whatever firmware a controller is on. Only the transport around it
(the pulsar protocol version and framing) can be version-sensitive; see the runbook below.

### 2026-12-29 (cont.): the SWD-RPC harness — design and the live runbook [plan]

This is the design for the one part left, written before touching the headset. Nothing here has run yet; it is the blueprint the live
session will follow, and it only runs with the maintainer's explicit go, because it halts the MCU and uses its pairing path (`AGENTS.md`
§2).

**What is already proven on the device** (earlier entries): the SWD channel works read/write with the MEM-AP open, so any nRF52 memory
and register can be read and written over SWD while the IMU keeps streaming; the method is to unbind the `oculus_swd` driver, drive
`swdclk` (gpio58) and `swdio` (gpio59) from userspace, and never touch `reset` (gpio126). `tools/headset-dev/swdprobe.c` is that
read-only foundation.

**The debug primitives the harness adds** (standard ARMv7-M, all through the already-proven MEM-AP memory access):

* halt / run / status — `DHCSR` at `0xE000EDF0` (write `0xA05F0003` to halt, `0xA05F0001` to run; `S_HALT` bit 17 says it halted);
* read/write a core register — `DCRSR` `0xE000EDF4` (register select + direction) with `DCRDR` `0xE000EDF8` (the data);
* a code breakpoint without writing flash — the Flash Patch and Breakpoint unit (`FP_CTRL` `0xE0002000`, `FP_COMP0..` `0xE0002008`),
  which can break on a flash address in place (the MCU's flash is read-only to us, so a software `BKPT` in flash is not an option);
* memory read/write — already have it.

**Calling an MCU function over SWD (the RPC).** To run, say, `FUN_00012440(req_type, dev, hdr_ptr, data_ptr, len)` on the halted MCU:
stage the argument buffers into a scratch RAM area (free SyncBoss RAM, located from the map); set `R0..R3` to the first four arguments
and push the fifth per the AAPCS; point `LR` at a chosen trap address (an arbitrary flash address we set an FPB breakpoint on, Thumb bit
set); set `PC` to the function entry (Thumb bit set) and the `xPSR` Thumb bit; save the registers we clobber first; resume; poll `S_HALT`;
read `R0` for the return value; restore the saved context. The same technique calls `FUN_00012b50` (DM connect), `FUN_0000eb1c` (load the
CCM key) and `FUN_00012f64` (whitelist add).

**Two ways to build the debug layer, and the call.** (a) Extend `swdprobe.c` with the handful of primitives above — self-contained, no
new dependency, matches the project's own bit-bang SWD, and the MEM-AP path it needs is already proven; the cost is implementing halt /
register access / FPB correctly. (b) Drive the pins with **OpenOCD** (its `linuxgpiod`/`sysfsgpio` adapter) and script the calls in its
TCL — a mature, correct ARM-debug implementation, at the cost of getting OpenOCD onto Holo and handing it the GPIO lines. Recommendation:
**(a)**, to stay self-contained like the rest of the headset tooling, keeping (b) as the fallback if the hand-rolled debug layer fights
us. Either way the crypto is `touchpair/` and the packets are `tp_proto`.

Route (a) is started: `tools/headset-dev/swdrpc.c` reuses the proven SWD core and adds MEM-AP write plus the spec-defined debug
primitives (halt / run / status via `DHCSR`, core-register read/write via `DCRSR`/`DCRDR`), behind an explicit CLI (`regs`, `halt`,
`run`, `regw`, `mem`, `memw`). It has not run on the device yet; the first bench session brings it up incrementally — halt, read the
registers, resume — to confirm the debug layer before adding the FPB breakpoint and the call-a-function step on top.

**The live runbook** (version-robust, after the 2026-12-29 note that the user's controllers are not on the latest firmware — the aim is
to pair whatever the firmware):

1. Open a bench window (panels handling per §2/§6); read the controller's **firmware and pulsar version** first, over the *normal* host
   path (DM-connect + read register `0x90` device info, and watch the seek result) — before halting anything. This says which framing and
   which version gate we face.
2. Unbind `oculus_swd`; attach the SWD-RPC harness; halt the MCU.
3. `FUN_00012b50` — DM-connect the Touch Plus (the host already does this step; `0xc8` succeeds).
4. `FUN_00012440(req_type 0, dev, header{tag 0x12}, our_pubkey, 32)` — send our X25519 public key. Read the controller's reply from the
   normal `/dev/syncboss0` stream (tagged register `0x8f`/`0x90`), which carries DM replies without SWD.
5. Host: `x25519` + `aes_ccm` (`touchpair/`) → the shared secret, the KEK, and the 32-byte pairing-info payload.
6. `FUN_00012440(req_type 1, dev, header{tag 0x1d}, payload, 32)` — send the encrypted pairing info; on failure retry with tag `0x11`
   (no-PDK).
7. Inject the derived key: `FUN_0000eb1c` (live CCM key) and `FUN_00012f64` (whitelist store), so the connection survives.
8. Restore the MCU context, resume, re-bind `oculus_swd`, restart the stack; verify the Touch Plus connects (`q1-pair-hal paired`, then
   `q1handsd` / SteamVR).

**Version-robustness hooks** (the user's firmware point): read the device version in step 1 and keep the handshake adaptive — try the tag
at `header[0x12]` then `[0x13]`, and read each reply before advancing rather than assuming a fixed format; if the framing differs from the
reference, pull the elk-app of the user's exact firmware and cross-check. Because the controller gates on the *host's* pulsar version, an
older controller is more likely to accept the Quest 1's ~2019 pulsar stack, not less.

**Open risks to settle live.** Whether an SWD-injected `FUN_00012440` request has its reply routed to the stream like a firmware-issued
one (if not, read the reply register store over SWD instead); and the **pulsar version gate** — if the controller rejects the Quest 1's
advertised version at seek, the advertised version has to be bumped (a RAM patch of the beacon field, its location to be found by a probe)
before any over-the-air step works. **Safety throughout:** a short bench window, flash never written, `reset` never driven, context saved
and restored, and a clean abort = resume + re-bind `oculus_swd` + restart the stack.

### 2026-12-29 (cont.): Step 1 done on the device — halt / read registers / resume works [V]

The first live bring-up of `swdrpc.c`, on the bench, not worn, with `oculus_swd` unbound and the owner's go. It found and fixed a real bug
and then proved the debug layer.

The bug was in `swdrpc`'s SWD bit layer, which had been reimplemented instead of copied from `swdprobe.c`: its `wire_header` did not retry a
WAIT ack and did not realign with a turnaround on a non-OK ack, and `dpap_read`/`dpap_write` ignored the ack. The nRF52 DP answers WAIT often,
so the first WAIT desynced the bit framing and every subsequent read came back `0xffffffff` with a parity error. Running the known-good
read-only `swdprobe.c` in between read FICR correctly throughout, which proved the hardware and the link were healthy and the fault was the
code. Replacing the wire layer with `swdprobe.c`'s exact version (WAIT retry, turnaround, ack check) fixed it. A second lesson: the IDCODE
banner must not read a PPB register, because a PPB fault sets the DP's sticky error and wedges every later read until a DP `ABORT`.

With that fixed, on the device: IDCODE `0x2ba01477`; the PPB/System-Control-Space reads (`CPUID 0x410fc241` = Cortex-M4 r0p1, `DHCSR` with
the halt bit clear = core running); and **halt → read `r0`–`r15`/`xPSR`/`MSP`/`PSP` → resume** all work. The registers read sane (`PC` in
flash, `SP` = `0x2000efa8`, just under the `0x2000f000` reset stack pointer, the Thumb bit set in `xPSR`). Crucially the **tracking stack
survived**: the sensors HAL and `q1trackd` kept the same PIDs (no restart) and Monado stayed active across the halt/resume; the only effect was
one transient `SyncBoss SPI transaction rejected` in `dmesg`, which the driver recovered from (the same hiccup `swdprobe`'s line reset causes).

So the debug layer — the foundation of the SWD-RPC — is proven on hardware, and a brief halt does not disturb the running stack (good news for
the handshake, which halts and resumes around each DM call). Next (Step 2, offline then a short live check): add the FPB breakpoint and the
call-a-function step, then locate a free RAM scratch area from the map for staging the arguments.

### 2026-12-29 (cont.): Step 2 done on the device — calling an MCU function over SWD works [V]

`swdrpc` gained a `cm_call`: halt, save `r0`–`r15`+`xPSR`, set the arguments in `r0`–`r3`, point `LR` at a flash "trap" address and set an FPB
(Flash Patch and Breakpoint, FPBv1) comparator there, point `PC` at the function, resume, catch the return at the trap, read `R0`, then restore
the whole context and resume. It does not change the core's mode (`IPSR`) and reuses the live stack (which has ample headroom), so the
interrupted firmware resumes cleanly. No flash is written (the FPB breaks in place).

Validated on the device with two zero-side-effect calls into existing flash instructions: a `bx lr` with a sentinel in `R0`
(`hit_trap=1, R0` preserved — proves set-args/run/trap/read-`R0`/restore), and a `mov r0,r1; bx lr` called with `(0xdead, 0xbeef)` returning
`R0 = 0xbeef` (proves argument passing through `R0`/`R1`). Tracking survived both (the sensors HAL and `q1trackd` kept their PIDs, Monado active).

So we can now call the Quest 1 MCU's own functions over SWD. Two more mechanisms were then added and validated. The RAM above the reset stack
pointer (`0x2000f000`+) turned out to be full of live data, not free, so buffers are staged in the firmware's **free stack headroom**: `cm_call`
lowers `SP` below the saved stack pointer and writes the buffers (and any 5th+ stack argument) there — a region the halted firmware will not
touch and that interrupts, which push below the lowered `SP`, will not reach. Validated on the device with a `stagetest` verb: it writes a
pattern to a staged `src`, calls the Quest 1 `memcpy` (`FUN_00018884(dst, src, len)`) with both staged pointers, and reads `dst` back equal
(`hit=1, memcpy_ok=1`), tracking surviving. The fifth-argument-on-the-stack path (`cm_call_full`) is AAPCS-standard and will be exercised by
`FUN_00012440`.

Every mechanism the handshake needs is now proven on hardware: halt/resume, call a function, pass register and stack arguments, stage buffers
and pass their pointers, read the return value, and restore the context without disturbing the running stack. What is left is Step 3 — the live
pairing itself (needs a Touch Plus in pairing mode): enter DM mode and connect, send our public key, read the controller's reply, compute the
key with `touchpair/`, send the pairing info, and inject the PDK (`FUN_0000eb1c` + `FUN_00012f64`).

### 2026-12-29 (cont.): Step 3 live — DM connect + request send over SWD work; the BM mode was the blocker [V]

With a Touch Plus in pairing mode, the first live attempts to DM-connect it from SWD (`swdrpc dmconnect`, which calls `FUN_000123f8` enter-DM
then `FUN_00012b50(dev_lo, dev_hi, retries)`) **timed out** (`-116`), even though the controller was advertising (confirmed by
`q1-pair-hal scan`) and with the retry count raised from 4 to 400. The return value was decisive: `-116` (timeout), not `-22` (not in DM mode),
proved enter-DM worked and the DM machinery was running — the connect simply never completed.

The cause, from the decompilation plus the firmware's own command surface: in normal operation the MCU is in **BM (beacon) mode**, maintaining
the link to the connected Quest 2 controller, so the radio cannot connect to a new device in DM. The HAL's pairing flow stops this first — holding
its management client "stops both controllers' input" (the `MANAGEMENT_FORCE_STREAMING: Not enabled` log). A new `q1-pair-hal hold <seconds>`
verb was added (gets the management client, enumerates once, then just holds it) to reproduce that state out of band. With the BM mode stopped
this way, the **DM connect succeeded immediately** (`FUN_00012b50` → `R0 = 0`), and the follow-up `FUN_00012440(req_type 0, dev, header{tag
0x12}, our pubkey, 32)` returned `0` (queued). The word order for the address is natural (low 32 bits first); the swapped order ran off and did
not return. The tracking stack recovered cleanly afterwards (`holo-android-tracking restart`, which re-inits the HAL and takes the MCU out of DM
mode so it can sleep again — **leaving the MCU in DM mode hangs the SyncBoss sleep wait exactly as a left-on `C_DEBUGEN` does, so every Step-3
run must end with a HAL restart or an explicit exit-DM**).

So two of the three Step-3 mechanisms are proven live: **DM-connect and DM-request-send over SWD**. What is confirmed by the firmware map and
being wired next is the reply read: a DM reply is delivered by the RX handler **`FUN_00011ec0(info, flag, len, data_ptr)`** (generic DM data →
host reg `0x8f`) — the controller's bytes are at `data_ptr`, length `len` — and `FUN_00011f0c` (→ reg `0x90`, fixed 41 bytes) for device info.
The clean capture is an **FPB breakpoint on `FUN_00011ec0`**: when the controller's public-key reply arrives the core halts there and `r3`/`r2`
give the reply pointer and length, with no stream or HAL read needed. The whole handshake must run in **one SWD session** (the DM link drops when
the core resumes to normal and the HAL takes over), so the `touchpair/` X25519 + AES-CCM is to be linked into the SWD tool: connect → send pubkey
→ breakpoint-capture the reply → derive the key on the host → send the pairing info → inject the PDK (`FUN_0000eb1c`) and whitelist it
(`FUN_000040d8` → `FUN_00012f64`), which is what makes the pairing persist so the HAL reconnects the controller normally afterwards.

### 2026-12-30: forcing the controller's hidden code open, and reading the Quest 1's advertised Pulsar version live [I/V]

The controller is silent after a DM connect (previous subsection). To stop guessing I went after the two questions that the strings pointed at —
the host-version gate ("Invalid host Pulsar version detected, stopping seek") and the connection negotiation — in the controller firmware itself.

**The obstacle and the tool.** The firmware is HSM- and function-pointer-driven: the functions that hold the answers are never reached by a direct
call, so Ghidra's auto-analysis leaves them as raw data. Three small RE helpers now live beside the others
([tools/headset-dev/ghidra/](../tools/headset-dev/ghidra/)): `Q1Force.java` force-disassembles a range, creates a function there and decompiles it
(removing any stray tail-functions first); `findfn.py` finds the enclosing function's start by scanning backward for the Thumb `push {…,lr}` prologue
and rejecting any candidate that returns before the target; `ctx.py` dumps bytes, resolves literal-pool data cross-references and reads strings
(`file_offset = vaddr − 0x14000` for elk-app, `− 0` for the Quest 1 image).

**Corrections to earlier reads.** Two things in the 2026-12-29 notes were over-reads and are retracted. (1) The reference "at 0x14980" to the version
string is a **literal pool**, not code; the string is logged by a small reason→event mapper at `0x1492c`. (2) `FUN_00014984`, whose switch handles
`{7, 8, 9, 13, 17, 19, 23}`, is the **HSM dispatch** (`hsm.c` — its asserts say "same_state_transition", "is_valid_state"); those numbers are **HSM
event codes dispatched through a vtable function pointer** (it has no direct caller), **not** a list of accepted Pulsar versions, and the `0x12` seen
near the version error is a **reason code, not a version threshold** — the Pulsar CL version is a 4-bit nibble (max 15), so 18 cannot be a version.
The controller's connection-negotiation state machine is `FUN_00024ab4` (the "legacy nonce" assert lives there); it builds a nego/beacon packet from
a timing value. Whether the Touch Plus's seek accepts a given host version is **still not resolvable statically** — every path is fn-pointer/HSM.

**So I read the Quest 1's advertised version from the live MCU instead** — a read-only SWD access that needs **no controller and no pairing mode**
(unbind `oculus_swd`, `swdrpc mem …`, rebind; tracking verified active afterwards). On the host side the Quest 1's `prepare_beacon_handler` is
`FUN_0000d2b4` (it is `*(DAT_0000f250)[0]`, read live). It writes the outgoing beacon as byte[0] = type and **byte[1], low nibble = the Pulsar
connection-layer version**, which it takes from `FUN_0000d6bc()` = `*(uint32_t*)0x20008b68`. The live read is **`0x20008b68 = 7`**: the Quest 1
advertises **Pulsar CL version 7**. Important context: the **Quest 2 controllers connect to this headset fine at version 7** (they are paired and
connected live), so version 7 is a valid, working host version for at least the Quest 2 Touch. The question therefore narrows to whether the Touch
Plus's seek accepts host version 7 or demands a higher one.

**The next experiment is live and targeted, not blind.** Over SWD, patch `0x20008b68` to a higher nibble (so the beacon advertises a higher CL
version), then connect + send the pubkey + capture. If the controller then replies, the version gate is confirmed and the exact value it wants can be
pinned; if it stays silent, the version is not the wall and the remaining hypotheses are that the request is not actually transmitted over the radio,
or that the controller's ECDH responder is not armed by a plain (non-pairing) connection. It is RAM-only and reversible (write 7 back), and ends with
`swdrpc detach` + a HAL restart as every SWD session does. This needs the Touch Plus in pairing mode — the one place the work pauses for the user.

### 2026-12-30: how the controller arms pairing, and the framing is already correct (plan B) [I]

The controller stays silent after a DM connect, so I mapped how it actually enters pairing and what it then expects, from the elk-app firmware.

**The controller's pairing path.** Its event enum (name table at `0x202d4`) and top-level device state machine `FUN_00014984` (`hsm.c`) are now
mapped. The state machine handles events 7, 8, 9, 13, 17, 19, 23 — which are `SLEEP_DISABLED`, `FORCE_SHUTDOWN`, `FORCE_SLEEP`, `MOVEMENT_DETECT`,
`DEAD_BATTERY`, `ENTER_FACTORY_MODE` and **`ENTER_PAIRING_MODE`** — so **`ENTER_PAIRING_MODE` (event 23) transitions to state 9**, the pairing state.
This matters because the wireless-init function `FUN_00018a54` (the one that logs "No pairing info found. Skipping wireless init.") **only starts the
wireless/seek stack when there is stored pairing info**: a paired controller seeks and reconnects its known host, an unpaired one does nothing until
the buttons are held and it enters pairing mode. So putting the Touch Plus in pairing mode is exactly what arms its responder — which the user does.

**The packet framing is already correct — a useful negative result.** I compared the Quest 1's DM request builder `FUN_00012440` with the Quest 3's
`FUN_00045eec` byte for byte. They build the same enqueued structure `[req_type][dev][len][app header][data]`; the only difference is that the Quest 3
copies a 20-byte header (tag at header `[0x13]`, public key in the data at wire `[0x14]`) and the Quest 1 copies a 19-byte header (tag at header
`[0x12]`). The previous session worked around that by prepending the tag byte to the data, which places it at wire offset `[0x13]` and the public key at
`[0x14]` — **byte-identical to what the Quest 3 sends**, and the controller's reply check is `reply[0x13] == 0x12`. So the public-key request we send is
well-formed; the only residual difference is the `len` field (`0x21` vs `0x20`), a metadata byte. The wall is therefore **not** the packet format.

**Where that leaves it.** The remaining explanation (hypothesis b) is that the controller's ECDH responder is not armed by the connection we make: the
strings `accept_pkt->endpoint != CONN_NEG_SLOT`, "Must use legacy nonce for connection negotiation" and "Received connection rejection from host" show
the pairing connection is negotiated on a specific slot, and our host-initiated `dmm_connect` (which the Quest 3 also uses, `FUN_00046708` is identical
to the Quest 1's) may establish a link the pairing state machine does not treat as a pairing connection. The next step is live and targeted, with the
Touch Plus in pairing mode: connect, send the correctly-framed public-key request, and capture at a lower level than the app dispatch to see whether the
controller emits a connection negotiation or a rejection at all — and, in the same window, test the version bump. New RE tooling for the
function-pointer-reached code is in [tools/headset-dev/ghidra/](../tools/headset-dev/ghidra/).

### 2026-12-30 (cont.): the controller now reacts — an anti-debug trap, the on-air framing, and a wall at the pairing endpoint [V/I]

A long live session. The headway: the Touch Plus went from ignoring us entirely to **physically reacting**, and the remaining wall is now pinned to one
thing — the DM endpoint its pairing responder listens on. All of this is RAM/SWD only; flash is never touched.

- **An anti-debug trap blocked every transmit [V].** At flash `0x0000ca30` the firmware runs `bkpt #0`, reached by code that loads `DHCSR`, tests
  `C_DEBUGEN` and breakpoints only when a debugger is attached. It sits in the DM transmit critical section, so with SWD attached the asynchronous DM
  transmit halted there and our packets never left. The harness now skips it (on a halt at `0xca30`, set `PC = 0xca32` and resume); after that the direct
  send `FUN_00010f44` returns 1 and the packet is actually sent. This was the reason the controller had been totally silent before.
- **The Quest 1 sees the Touch Plus [V].** `q1-pair-hal scan` returns it on every call while it advertises, so the two-way radio works; silence was never
  a visibility problem.
- **Connecting engages the controller — the breakthrough [V].** With the trap skipped and a well-framed send on an active connection, `FUN_00012b50`
  (DM connect) makes the controller **stop advertising and hold the link** (its LED goes from blinking to solid for the whole window, then blinks again
  when we tear down). So the DM connect does reach it on-air and it accepts the connection. Skip-connect (ring to the advertising device) produces **no**
  reaction, so pairing requires the connect first — consistent with the Quest 3 ("pair the *connected* DM device").
- **On-air framing, from the Quest 1 RX handler [V].** `FUN_00011ec0` (the DM-data receive handler that pushes to reg `0x8f`) copies the received
  application bytes to `+0x13` **after a locally-built 0x13-byte address header taken from the connection struct** (not from the packet). So the on-air
  application payload is `[tag][data]` with the **tag at offset 0**; the host's `reply[0x13]` check reads exactly that first app byte. The Quest 3's
  20-byte "header" is its internal request-queue layout (`[req_type][dev][len][header][data]` built by `FUN_00045eec`, enqueued via `FUN_00022a68`), not
  the wire layout. So the public-key request app payload is `[0x12][32-byte public key]`, 33 bytes.
- **The real wall: the DM endpoint (pkt_id) [I].** The controller routes DM packets by `pkt_id` to one of several handlers, registered by the
  wireless-init `FUN_00018a54` at connection-struct `+0x2c..+0x3c`. `pkt_id 0` = `FUN_00028500` (`device_pairing_packet_handlers.c`), whose opcode switch
  makes **`0x12` a no-op**; `pkt_id 1` = `FUN_000260a0`, an opcode table that turns out to be **IMU register access** (ICM-426xx, "Burst reads are not
  supported…", `icm476xx.c`). So neither of the obvious channels is the ECDH responder. The harness now sweeps `pkt_id 0..7` in one connected session,
  sending the public-key request on each and breakpointing the RX handlers (`FUN_00011ec0`/`FUN_00011f0c`) to catch which endpoint elicits a reply. Across
  every send variant tried so far (ring and direct, tag at `[0x12]`/`[0x13]`/`[0]`, pkt_id 0 and 1) the controller **connects but sends nothing back** —
  the RX handlers never fire. Determining the ECDH endpoint (or what else arms the responder in the connected state) is the open item.
- **A hardware-safety lesson, learnt the hard way [V].** Trying to reset a wedged MCU by unbinding the **SyncBoss SPI driver** (`oculus_syncboss`,
  `spi12.0`) triggers a **kernel BUG in `drivers/staging/oculus/miscfifo.c`** and leaves the sensor subsystem unrecoverable at runtime (rebind fails, no
  `/dev/syncboss*`, tracking dead). **Never unbind `oculus_syncboss`** — only `oculus_swd` (the SWD GPIO driver) is safe to unbind/rebind. Recovery is a
  reboot: the headset boots straight back into SteamOS (it is installed to a partition), clean, with tracking restored. Also: do not run the SWD harness
  while `oculus_swd` is still bound — it glitches the HAL↔MCU SPI; always unbind it first.

The harness (`tools/headset-dev/swdrpc.c`) gained: the anti-debug-trap skip, a non-halting RAM watch (`SWDRPC_LISTEN=1`, AHB-AP reads while the core runs
so the radio RX is not disturbed), the on-air `[tag][data]` framing, and the `pkt_id` sweep (`SWDRPC_PIDS=N` to pin one). The pairing crypto itself
(`tools/headset-dev/touchpair/`, X25519 + AES-CCM, KAT-tested) is version-independent and ready for whenever the controller replies with its public key.

### 2026-12-30 (cont.): ECDH is a dead end on this controller — the legacy negotiation makes it stream, and the wall moves to persistence [V/I]

Re-reading the Quest 3 and controller firmware against each other resolved why the public-key request never gets a reply, and found a path that **does**
work. All of it is RAM/SWD only; flash is never written.

- **The public-key send was being framed wrong — and even corrected, it is the wrong protocol [I].** The Quest 3's `ecdh_public_key` send
  (`FUN_0004800c`) calls its request/reply primitive `FUN_00045eec(req_type=0, dev, header, data=public_key, len=0x20)` with `header[0x10..0x11]=2000`
  (reply timeout) and the tag `0x12` in the header. The Quest 1's twin primitive `FUN_00012440` has the identical signature but reads the tag from
  `header[0x12]` (its header is one byte shorter). The harness now mirrors the Quest 3 faithfully (`req_type=0`, `header[0x12]=0x12`, the pure 32-byte key,
  `len=0x20`); earlier tries used `req_type=1`, a tag prepended to the data and `len 0x21`. The corrected send still draws **no reply**.
- **The controller firmware does not implement the ECDH responder on any reachable channel [I].** In `elk-app` the `pkt_id 0` dispatch (`FUN_00028500`,
  `device_pairing_packet_handlers.c`) handles opcodes `5,6,9,0x13,0x15,0x16,0x19,0x1a,0x20,0x28,0x34,0x43,0x47,0x49,0x4b,0x4c,0x4e,0x4f,0x50..0x53,…` — the
  ECDH opcodes `0x11/0x12/0x1d` fall through to `default → return 0`. There are **no** `ecdh`/`public_key`/`25519` strings, and **none of the Curve25519
  constants** (notably `a24 = 121665 = 0x1DB41`) appear in the binary. So this controller cannot answer a public-key read. A connected Touch Plus sends only
  its periodic beacon/keepalive (reg `0xe0`, 14 bytes) and never fires the DM-data receive handler `FUN_00011ec0` for our requests.
- **The Quest 1 host is legacy-only, and that is the working path [V].** The host string is "Secure pairing not supported"; its connection handler
  `FUN_00001ffc` sends a **legacy nonce negotiation** — `FUN_00012440(req_type=1, dev, header, data[20] = host nonce/key, tag 0x14 @ header[0x12])` — then
  whitelist-pairs the device (`FUN_00012c04 → FUN_00012f64`). It *asserts* "Secure pairing not supported" only when the device struct's "secure required"
  byte (`param_2[8]`) is non-zero.
- **Breakthrough — the legacy negotiation makes the Touch Plus behave as a controller [V].** Calling `FUN_00001ffc` directly over SWD with `param_2[8]`
  forced to 0 (new harness verb `legacyneg`: build `param_1` with the dev handle at byte 1 and `param_2` with the address and `secure=0` in RAM, then call)
  runs without the assert, and **immediately the MCU starts pushing controller IMU reports up to the HAL** — reg `0x50`/`0x51`, 36/22 bytes, a timestamp +
  an accelerometer unit vector (|·|≈1 g) + a constant ≈34.5 (temperature). These reports appear **only after the negotiation**: a plain `FUN_00012b50`
  connect (210 push samples) shows reg `0xe0` beacons and nothing else. So the Touch Plus **accepts the legacy negotiation** and comes alive as a streaming
  controller; the ECDH detour was unnecessary for this (old-firmware) unit. Its reported IMU is an ICM-20601, firmware 1.17.2.
- **The remaining wall is persistence, and it is in flash [I].** The secure-required guard is `FUN_00001ffc+0x24`: `ldrb r3,[r4,#8]; cbnz r3, <assert>`
  (`FUN_00011a58`, which does not return — i.e. it *panics/resets the MCU*, matching the observed "connects then the stack wedges"). NOP-ing that `cbnz`
  would make the host's **own** auto-reconnect negotiate legacy for the Touch Plus — but `FUN_00001ffc` is at `0x1ffc`, in **flash**, so it cannot be
  RAM-patched, and flashing is off the table. Options under study: an FPB flash-patch/remap (needs `C_DEBUGEN`, which blocks MCU sleep), or relying on the
  whitelist entry the legacy path created (the Touch Plus is now in the HAL `paired` list) so the host's reconnect reads a stored `secure=0` and never hits
  the assert. The latter is the next test: with the unit whitelisted and the normal stack running (SWD rebound), does the host reconnect and stream it on its
  own, without the harness driving the link.

New harness verbs: `nativepair` (call the host's pair-by-address `FUN_000040d8` and watch the negotiation / assert / reply) and `legacyneg` (call
`FUN_00001ffc` with `secure=0` and watch the controller's reply, the MCU→HAL push, and the conn-state). The faithful-Quest-3 public-key send is now the
default `dmconnect` path (`SWDRPC_REQT`/`SWDRPC_TAG` to sweep).

### 2026-12-30 (cont.): the secure guard lives in flash, and the no-flash FPB patch fights the MCU's sleep [V/I]

The legacy negotiation makes the Touch Plus stream, so the only thing between that and the headset's own auto-reconnect is the secure-required panic
(`FUN_00001ffc+0x24`: `cbnz r3 → FUN_00011a58`). Neutralising it persistently **without writing flash** was explored in depth and hit a hard wall.

- **A SWD write-size bug, found and fixed [V].** `CSW_OFF32` was `0x23000010`, whose MEM-AP SIZE field is `0b000` (byte), so every "word" write to SRAM
  stored only one byte (PPB/debug registers are word-forced, so `memw` to them had always looked right). Fixed to `0x23000002` (SIZE=word, no
  auto-increment). That is why the first remap-table writes read back `0xffffff00`.
- **The Cortex-M4 FPB here supports flash-patch remap [V].** `FP_CTRL = 0x00000260` → FPBv1 (REV 0), 6 code + 2 literal comparators; `FP_REMAP` is
  writable (it defaults to `0x20000000`, which holds live firmware data, so the table must be relocated). New verbs `srammap` (scan SRAM for zero /
  `0xffffffff` runs) and `sramtest` (write a sentinel, run the core, re-read — reject words the firmware touches) found a stable free run; `0x20000d60`
  (a 129-word zero run in low SRAM, clear of the connection structs at `0x2000a1xx..0x2000c7xx`) is writable and untouched.
- **The remap works — verified by single-step [V].** New verb `fpatch` writes the patched word `0x6862bf00` (`nop ; ldr r2,[r4,#4]`, replacing
  `cbnz ; ldr`) into the remap slot, points `FP_REMAP` at it, arms `FP_COMP1` in remap mode (`REPLACE=00`) for `0x2020`, enables `FP_CTRL`, and self-tests
  by stepping `0x2020` with `r3=1` (secure set): the core advances to `0x2022` (the NOP), proving the fetch is remapped. Flash is never written.
- **But keeping the FPB enabled stops the MCU sleeping [V].** With `FP_CTRL.ENABLE=1` left on after detach, the next idle window hit `SyncBoss failed to
  asleep within 5005ms` (`wait_for_syncboss_wake_state`, `syncboss_spi.c:1485`); the driver force-reset the MCU, released the cameras and brought
  `android-trackingservice`/`android-sensors-hal` down, after which `syncboss_init()` timed out (`-110`) — the MCU wedged (it had taken the anti-debug
  `bkpt` at `0xca30`, "Bad magic 0xcacacaca"). `cm_detach` does not drop the debug-power request either, yet ordinary sessions sleep fine, so the cause is
  `FP_CTRL.ENABLE` itself, not debug power. Recovery without a full reboot: SWD `SYSRESETREQ` (`AIRCR = 0x05FA0004`) to unwedge the MCU, then restart the
  tracking stack — tracking, sensors-hal and monado all came back and `paired` worked again. (libsyncboss logs "Quest 2 and Touch Plus controllers known
  to libsyncboss; controller firmware updates refused" — the HAL recognises the type.)
- **The wall.** The secure guard must be neutral during *every* connect (initial pair and auto-reconnect), but the no-flash way to neutralise it (an
  enabled FPB remap) blocks the MCU's sleep and crashes the sensor stack; and any RAM/FPB state is wiped on the next MCU reset (frequent in normal use). On
  normal power the Touch Plus "turns on but connects to nothing" (owner-observed). So the clean persistent fix is a 2-byte host-MCU flash patch
  (`cbnz`→`nop` at `0x2020`), which the no-flash rule forbids. Being weighed with the owner: session-only SWD-driven operation, or revisiting the
  constraint.

Harness verbs added this step: `fpatch` (on/off; FPB flash-patch remap of `0x2020`, self-tested), `srammap`, `sramtest`. The `CSW_OFF32` byte-write bug
is fixed.

### 2026-12-30 (cont.): the legacy stream is only a flicker, and the refusal is the HAL's — where the no-flash wall really is [V/I]

Re-measuring the legacy path objectively (output captured to a file, no `tail` truncation) and re-reading the two firmwares changed the picture in
three ways.

- **The legacy negotiation is a flicker, not a stream [V].** Driving `FUN_00001ffc` with the secure byte forced to 0, while the controller is in pairing
  mode, makes the MCU push **exactly one** controller IMU report (reg `0x51`: timestamp, a gyro/accel triple, temperature ≈ 35.6 °C — plaintext, readable)
  and then nothing but the beacon (reg `0xe0`). The controller's LED freezes for that instant, then resumes blinking: it engages, emits one frame, and
  drops back to advertising. The DM-data-in handler (`FUN_00011ec0`) fires **not at all** — the controller never replies to the negotiation. So the earlier
  "it streams as a controller" was over-read from a luckier run; the real behaviour is a momentary engage-and-drop. A daemon re-driving this would give a
  stuttering flicker, not a usable controller.
- **The data stream is plaintext [V].** That one IMU frame decodes to sensible floats and a temperature, so the controller→host data is *not* encrypted —
  "secure pairing" is an authentication handshake, not an encrypted link. This matters: it means the Quest 1 MCU, which has no secure-link crypto, could in
  principle relay a Touch Plus stream *if* the authentication could be completed.
- **The refusal is the HAL's, and the secure flag is host-set [V].** On normal power the Touch Plus "connects to nothing" with **no** MCU panic, because
  libsyncboss decides, from the device type, not to connect it at all: `pulsar_manager_pair.c` holds the strings `Device type 0x%x supports secure pairing
  but host does not.` and `Pulsar device type 0x%x does not support legacy or ECDH pairing.` The connect/pair command (`0xca`) is a **host→MCU** command,
  not a radio packet: the dispatcher `FUN_00005858` consumes a 16-slot SPI command ring (`0x200011a4`, `0xf8` bytes/slot), and `FUN_00001ffc` reads the
  device **handle** (`param_1` byte 1) that only the host assigns. So the "secure required" byte that trips the flash guard is written by the HAL, per the
  device type — it is not read from the controller's packet (correcting the previous entry). The guard only ever panics if the HAL is *made* to send a
  secure connect; normally it bails earlier.
- **libsyncboss has no crypto; the ECDH is in the MCU [V].** The host library contains **no** `ecdh/x25519/aes/sha/hkdf` code of any kind — it only
  orchestrates. The CryptoCell CC310 (nRF52840 hardware ECDH) is referenced repeatedly in the Quest 3 host MCU (`q3-syncboss`, addresses `0x5002f248`,
  `0x5002e9c4`) but **not** in the Quest 1 host MCU, nor in the controller's own `elk-app`/`deerfly-app` (only AES-CCM for the link and the RNG). So secure
  pairing's ECDH runs in the *host* MCU's CryptoCell, which the Quest 1's nRF52832 physically lacks. A host-driven ECDH would therefore have to do the
  curve maths in our own software (already written: `tools/headset-dev/touchpair/`) and push the handshake packets to the controller — provided the
  controller actually has an ECDH responder to answer them.

**Where that leaves the no-flash question.** The clean fix remains the 2-byte host-MCU flash patch, forbidden here. The no-flash alternatives each have a
known defect: the enabled FPB remap blocks MCU sleep; a session SWD daemon gives only the flicker above. The one no-flash route still open on paper is
**host-driven ECDH**: do the X25519/AES-CCM in software on the host and push the handshake to the controller over the DM channel. Its open premise is
whether `elk-app` has an ECDH/pairing responder at all, and on which endpoint — the pkt-id-0 application dispatch (`FUN_00028500`) ignores the ECDH
opcodes, so if a responder exists it is on another endpoint (the connection-negotiation slot `CONN_NEG_SLOT`), in code Ghidra has not yet analysed. The
absence of a Curve25519 literal in `elk-app` does not settle it: the `a24 = 121665` constant is commonly an inline `movw` immediate that a byte search
misses. Resolving that — find the controller's pairing/ECDH responder and its endpoint, or prove it absent — is the next firmware step.

**Two findings that keep host-driven ECDH architecturally viable (same step):**

- **The Quest 1 MCU has the link crypto; it only lacks the key derivation.** `q1-syncboss` references the nRF AES-CCM engine (`0x4000F000`) and keeps a
  per-device AES key in its whitelist store (the earlier "keyable AES-CCM" finding). So once a per-device key (PDK) exists, the Quest 1 can hold the
  encrypted link to a Touch Plus unaided. What it cannot do is *derive* that key: there is no ECDH in the Quest 1 MCU (no meaningful CryptoCell CC310
  reference — the hardware ECDH the Quest 3 host uses is at `0x5002f248`, referenced repeatedly in `q3-syncboss` and absent here). Deriving the key in our
  own host software (`tools/headset-dev/touchpair/`, already written and tested) and injecting it over SWD (`FUN_0000eb1c` live CCM key + the whitelist
  store) is therefore the shape of a no-flash fix — *if* the controller completes its half of the exchange.
- **The responder we need is in the pulsar transport/pairing layer, not the application layer.** `elk-app`'s wireless init `FUN_00018a54` builds a layered
  pulsar stack and registers a family of handlers — link-layer, connection-layer and transport-layer tasks (`FUN_0002578c(ctx, handler, "pulsar_ll_dev"
  / "pulsar_cl_dev" / "pulsar_tl_dev")`), plus device-level callbacks — all as raw code labels Ghidra left unanalysed. The pkt-id-0 **application** dispatch
  `FUN_00028500` (which ignores the ECDH tags) is a different layer from where a pairing request would land. So the earlier "the controller never replies to
  the pubkey request" was measured against the wrong layer: the requests were going to the application dispatch, not the transport/pairing responder. The
  remaining work is to pin which transport-layer endpoint/pkt-id carries the pairing request, which needs force-disassembly through this fn-pointer, token-
  logged stack (the same wall earlier passes hit). Whether a Touch Plus on the owner's older firmware even has that responder is still open, and is the
  deciding unknown for the whole no-flash route.

A caveat on the fingerprint test: searching `elk-app` (and `deerfly-app`) for the X25519 `a24` immediate and the scalar clamp finds nothing — but the same
search finds nothing in `q3-syncboss` either, because its X25519 runs in the CC310 hardware, so a null result does not prove the controller lacks ECDH. It
only moves the question to whether the controller's MCU has a CryptoCell, which these images do not settle.

### 2026-12-30 (cont.): the pessimism was wrong — the controller's ECDH responder was being judged by the wrong handler [V/I]

Re-reading the controller's packet dispatch overturned the "the Touch Plus ignores the ECDH pubkey" conclusion. `elk-app`'s `FUN_00028500` switches on
**payload byte 0** — the application opcode — with cases `{5,6,9,0x13,0x15,0x16,0x19,0x1a,0x20,0x28,0x34…,0x97,0x9b,0x9d,0xa0,0xa1}`. But a secure-pairing
request is not an application command: the Quest 3's request primitive (`FUN_00045eec`) builds a packet whose first 20 bytes are a header (byte 0 = 0) with the
tag at offset `0x13`. Fed to `FUN_00028500`, byte 0 = 0 falls under its "< 5 → return 0" guard, so it is ignored **whatever the tag is**. In other words
`FUN_00028500` is the application-command dispatch, not the request/reply responder; the ECDH tags (`0x12`/`0x1d`/`0x11`) are handled a layer up, by the
handler that parses the 20-byte header and reads the tag, which then calls `FUN_00028500` only for application-command tags. Since a Quest 3 does pair Touch
Plus controllers, that responder exists. The earlier "no reply to the pubkey" was the request never reaching it, not the controller lacking ECDH — so the
pessimistic "no-flash is probably infeasible" is **withdrawn**. Host-driven ECDH is back on the table.

Comparing the two request primitives at the struct level: the Quest 3 `FUN_00045eec(req_type, dev, header, data, len)` enqueues a 273-byte element
`[req_type][dev][len][20-byte header][data ≤0xfa]` into a ring and kicks a transmit worker; the reply is tracked by the tag at `header[0x13]` with a 1000 ms
timeout and sent to the connected device's **handle** (`param_2`). The Quest 1 twin `FUN_00012440` is the same shape but copies only a **19-byte** header
(`param_3[0..18]`, tag at `[0x12]`) — it drops byte `0x13` — and enqueues into its own ring with a smaller payload cap. The on-air bytes can be matched by
shifting the tag, so the packet is not the obstacle. Two things remain unverified and either could explain the controller's silence: the **device handle**
(the Quest 3 sends to the real connection handle; our sends used `dev=0`, never confirmed to be the fresh connection's handle) and **which pkt-id/handler the
responder listens on** (the request must land on the responder, not the application dispatch). Resolving these — by force-disassembling the controller's
request/reply responder, or by a live sweep of pkt-ids with the real handle and the byte-exact framing — is the continuing no-flash work. The live probe was
made safe this step: the SWD scripts now end with a `SYSRESETREQ` (`AIRCR = 0x05FA0004`) before rebinding, so the MCU always restarts clean and the
"failed to sleep" wedge no longer happens.

A complete pkt-id sweep then tested the live side: with the controller connected (device handle `0`, so `dev=0` is right), the pubkey was sent both through the
proper request primitive `FUN_00012440` (req-type 0, byte-exact) and raw on pkt-ids 0–4, and **none drew a reply** — no `reg 0x8f`/`0x90` push, no RX-handler
hit, and a 30 × 100 ms non-halting RAM watch saw no change. So blindly sweeping pkt-ids does not arm the responder; the trigger is something more specific. The
controller's architecture was also pinned while looking for where that responder lives: `elk-app` is the main nRF MCU (radio, pairing, crypto — the responder
is here, in the fn-pointer/token-logged code Ghidra leaves unanalysed), and `deerfly-app` is **not** the radio but the **input MCU, a Renesas RA2E1**
(`input_sampling.c`, `pinch.c`, `thumbstick.c`, `pcm_haptics.c`, `ra2e1_*.c`) with no crypto at all. Tracing the Quest 3's exact on-air request bytes to copy
them precisely bogs down in the RTOS message-passing layers (`FUN_0000e4e0` is a generic queue post, not the radio transmit). The honest state: host-driven
ECDH is not disproven and the responder almost certainly exists, but finding the exact request that reaches it is a deep, open reverse-engineering effort, and
blind live trial-and-error over bit-banged SWD is too slow to be the way through.

### 2026-12-30 (cont.): the Quest 3's secure pairing is a state machine, and the missing step is the connection negotiation [V/I]

Two results this step narrowed the search to one concrete, testable gap.

**The drain mode is not the gate.** `SWDRPC_MODE2` forces the Quest 1 request drain (`FUN_00012604`) onto the reply-expecting transmit
(`*0x2000a800 = 2` → `FUN_0000d130`, which sets up a reply slot and timeout) instead of fire-and-forget (`FUN_00010f44`). On the advertising
Touch Plus the pubkey (tag `0x12`, req-type 0) was accepted (`R0 = 0`) and the mode was forced, but the capture was **183 beacons (`reg 0xe0`)
and nothing else** — no controller reply. So whether the request expects a reply is not what arms the controller's responder.

**The Quest 3 secure pairing, decompiled end to end.** `q3-syncboss` drives it as a state machine over a session struct at RAM `0x2001b118`
(byte 0 = state, private key at `+1`, our public key at `+0x21`, the controller's public key at `+0x41`, device handle at `+0x98`):

1. `FUN_0004835c(dev_handle, …)` — **opens the session** when the connected device reports a version whose high byte is `≥ 0x12` (the secure
   threshold, checked in the caller `FUN_00047770`): it stores the handle, sets **state 1**, and kicks the first work item.
2. `FUN_0004800c` — generates the X25519 key pair (`FUN_0002682c`), sets **state 2**, and sends our public key as the request **tag `0x12`**
   via `FUN_00045eec(req_type 0, …)`. This is the **first on-air pairing packet**; there is no separate "begin secure" packet before it.
3. `FUN_00048404` (the RX handler, wired to the pairing opcodes through `FUN_00047610`) — in state 2, on a reply whose `pkt[0x13] == 0x12`,
   copies the controller's 32-byte public key to `+0x41` and sets **state 3**.
4. `FUN_000481d4` — computes the shared secret (`FUN_000268c8`), draws an 8-byte nonce, AEAD-encrypts a confirmation (`FUN_0001b428`), sets
   **state 4**, and sends it as **tag `0x1d`** (`FUN_00048118`); further states exchange tag `0x11` and install the key.

The crypto (`FUN_0002682c` key-gen, `FUN_000268c8` DH, `FUN_0001b428` AEAD) runs in the Quest 3's CryptoCell, which the Quest 1's nRF52832
does not have — which is exactly why the plan is **host-driven ECDH**, the Quest 1 MCU only relaying the packets.

**The missing step is the connection negotiation, not the pubkey framing.** The Quest 3 sends the pubkey first, but only on a connection the
controller has **engaged**. The Quest 1's own negotiation handler `FUN_00001ffc` sends precisely that engagement packet — **CONN_NEG, tag
`0x14`, req-type 1, a 20-byte payload** (`[word @0x2000a814][16-byte nonce @0x2000a804]`, read live from the host identity block; the two
`FUN_0001506c` calls around it are only logging) — and then does a **local** legacy whitelist add (`FUN_00012c04` → `FUN_00012f64`, no on-air
packet). This matches the live behaviour exactly: in `legacyneg` the controller engages (one plaintext `reg 0x51` IMU frame) **then drops** —
its own timeout, waiting for a secure ECDH handshake the Quest 1 legacy path never sends. Every cold pubkey send failed because there was
**no CONN_NEG first**: the controller was never engaged, so it ignored the application packet.

The `secpair` probe tests this directly, no flash: connect → `FUN_00001ffc` (secure flag forced 0, to send the real CONN_NEG and engage the
controller) → **immediately** the pubkey (tag `0x12`) on the engaged link → watch `FUN_00011ec0`/`0x11f0c` for the controller's pubkey reply.
A dummy 32-byte key is enough to prove the sequencing (the controller cannot validate a raw X25519 point and replies with its own key
regardless); a real pairing then does the X25519 on the host and injects the derived key into the whitelist. If the controller replies here,
the no-flash path is open; if it still does not, the engagement itself needs the host to declare a secure-capable version at the connection
layer (the `≥ 0x12` check), which is the next thread.

### 2026-12-30 (cont.): the connection negotiation was the missing step — the controller engages, holds, and streams, no flash [V]

The `secpair` sequence ran on a Touch Plus held in pairing (buttons kept down so it advertised through the whole
attempt), with `oculus_swd` unbound and the controller driven over SWD. The result is the first persistent engagement:

- **Connect succeeded** (`FUN_00012b50` → `R0 = 0`, `*** DM-CONNECTED ***`), then **CONN_NEG** (`FUN_00001ffc`, tag
  `0x14`, secure flag forced 0) → `R0 = 0`, then the **pubkey** (`FUN_00012440`, req-type 0, tag `0x12`) → `R0 = 0`.
- **The link held.** The connection state at `0x2000a1b0` stayed connected for the whole watch (~800 ms), alternating
  between the two live values with no drop. This is the decisive change: `legacyneg` engaged the controller and then
  **dropped after a single frame**; with the CONN_NEG engagement sent first the controller **stays connected**.
- **The controller streamed input on the engaged link** — a `reg 0x50` push (a counter word followed by
  quaternion-like floats) came up through the MCU→HAL path while connected. So once engaged, the Touch Plus behaves
  like any connected controller and sends its reports, with no ECDH completed.
- **No ECDH pubkey reply** (`reg 0x8f`/`0x90`) was seen with the dummy 32-byte key. The engagement and the stream do
  not depend on it: the controller did not reject the link for want of a valid handshake within the window observed.

This confirms the diagnosis of the previous step exactly: the wall was never the pubkey framing or the drain mode — it
was that **no CONN_NEG (tag `0x14`) was ever sent**, so the controller was never engaged and ignored everything. With
the engagement in place the controller connects, holds and streams, and **nothing was flashed** (headset partitions or
MCU alike): the MCU was driven live over SWD and reset back (`SYSRESETREQ`) at the end, the stack healthy after
(`tracking`/`hal`/`monado` all active).

Two practical notes for re-running. The advertising window is **single-shot per arming**: the successful connect
consumes it and the cleanup `SYSRESETREQ` drops the link, so an immediate second `secpair` gets `R0 = -116` (connect
could not reach the controller) until the controller is put back into pairing. And the HAL's advertising report stays
`advertising=0` throughout — expected, because the HAL filters the type `0x17` controller out of its own scan; it is
not evidence the controller is absent, so `tp_secpair2.sh` no longer gates on it and goes straight to the SWD engage.

**The wall moves to persistence.** The engaged link lives only as long as SWD drives it: the detach `SYSRESETREQ` ends
it, and the running HAL still refuses type `0x17` at its own connect decision (`pulsar_manager_pair`). So the usable
no-flash win has to come from one of two places, which is the next thread: either the running firmware **maintaining**
the link itself after a whitelist add (so the HAL reads the `reg 0x50` reports it already delivers for other
controllers), or the HAL being made to accept a device that is **already connected** rather than deciding at connect
time. The ECDH reply, if the controller does expect a valid key to keep the link past a longer timeout, is wired next
with the host-side X25519 already proven in `tools/headset-dev/touchpair/`.

### 2026-12-30 (cont.): the HAL integration (`libq1jedi`'s Touch Plus type entry) recognizes the controller — the gap left is the connect, not the type [V]

`libq1jedi` already adds a Touch Plus entry to libsyncboss's controller-type table (commit for #78; `q1touchplus.h`
`q1tp_entry`, a copy of the legacy LCON entry with the radio byte `0x17`). The headset's installed build did **not**
have it yet (its HAL logs `Quest 2 controllers known to libsyncboss`, not `… and Touch Plus`). Built the current
`libq1jedi` on the headset, backed up and deployed it to `/data/local/tmp/libq1jedi.so`, restarted Meta's stack, and
probed with the controller advertising — then restored the original build.

What the type entry changes, confirmed by reverse-engineering libsyncboss (sha1 `85a1788…`, the build `q1jedi.h`
targets): the type lookup (the function at file `0x188ec`) loads the table pointer from `*(base + 0x45FE0)` — exactly
the slot `libq1jedi` patches — and walks it matching byte 0 == 1 (a controller) and byte 1 == the radio hardware byte.
Without a `0x17` entry the lookup returns NULL and the connect path (`syncboss_internal_input_update_target_userdev`)
bails on the null; that is the "connects to nothing". With the entry it returns it, and the connect path reads the
entry's pairing-method word at `+0x98` (1 = legacy, 2 = secure; LCON's is `1`, verified in the image) — so the Touch
Plus is treated as a legacy controller and the secure-pairing refusal is never reached.

Live result with the entry deployed (controller advertising):

- the HAL loads it — `q1jedi: Quest 2 **and Touch Plus** controllers known to libsyncboss`;
- `scan` sees the controller; it is added to the HAL `paired` set and appears in `/run/q1track/controllers` as a known
  controller of device type 4 (the legacy type it is told), right side;
- **but it is not connected** — its `/run/q1track/controllers` line reads `connected = 0`, and `pair` returns result 2.
  No live link, no input.

So the type entry is necessary and works (the HAL now **knows** the controller), but it is not sufficient: the HAL's
`pair` still issues the pair command (op `0xca`), which the MCU refuses for radio type `0x17`. The only command that
establishes a link is the DM-connect (op `0xc8`) followed by the CONN_NEG — which the SWD probe does and the HAL does
not, because the HAL only issues `0xc8` for a controller already in its (flash-backed, so unwritable here) whitelist.
The remaining no-flash routes, both needing this type entry in place, are: **(A)** establish the link over SWD
(`0xc8` + CONN_NEG, proven) and hand it to the running HAL — open question: the SWD link is a DM-mode link while normal
tracking is beacon-mode, so whether the HAL enumerates and reads it after `oculus_swd` is rebound (without the
`SYSRESETREQ`, to keep the link) is untested; **(B)** hook libsyncboss in `libq1jedi` so the controller's pair takes
the connect path (`0xc8`) instead of the pair path (`0xca`) — more reverse-engineering of the pair flow, but a pure
software fix with no SWD at runtime.

A closer read of `update_target_userdev` sharpens this and points route (B) at one concrete lever. The function does
**not** choose pair-or-connect up front: it **always tries the DM-connect (op `0xc8`) first** (at file `0x18c34`), and
only falls through to the pair (op `0xca`, at `0x18d84`) when the connect's out-parameter comes back "not connected"
(`cbz w0, 18d48` after the `0xc8` call, then `ldr w7,[sp,#8]; cbz w7, <0xca>`). So the HAL *wants* to connect first;
the `result 2` from the probe means the `0xc8` connect **failed for the Touch Plus and it fell through to the pair**.

That is the opposite of the SWD probe, where the same `0xc8` (`FUN_00012b50`) returns 0 and connects. The most likely
difference: the SWD probe **enters DM mode first** (`FUN_000123f8`) and stops beacon mode (the `q1-pair-hal hold`),
whereas `FUN_00012b50` returns `-22` when the MCU is not in DM mode. The probe here issued `pair` with the MCU still in
beacon mode (serving the three connected Quest 2 controllers), so the HAL's `0xc8` could not connect and dropped to the
`0xca` pair the MCU refuses. The next test is therefore pure software, no SWD: deploy the type entry, **stop beacon
mode and enter DM** (as the pairing flow does), and see whether the HAL's own `0xc8` then connects the Touch Plus —
tracing the MCU commands (`sbtrace`) to watch the `0xc8` result directly. If it connects, the whole path is the HAL's,
no flash and no runtime SWD.

### 2026-12-30 (cont.): the controller's own firmware — no ECDH on it; the secure pairing is symmetric AES-CCM with a per-device key [I]

To settle whether host-driven ECDH could ever work, the controller firmware (`elk-app`, the Touch Plus's main nRF MCU,
base `0x14000`) was reverse-engineered rather than guessed at live. The question "does the controller reply to our
public key with its own?" reduces to "can the controller do X25519 at all?".

A reliable (recursive, Ghidra) scan of every resolved reference from `elk-app`'s code into the peripheral and FICR/UICR
ranges:

- **AES-CCM (`0x4000F000`): 34 references** — a full driver (the connection-negotiation path `FUN_00023b4c` and the
  crypt/key-stream completion handlers). The link crypto.
- **RNG (`0x4000D000`): 9 references** — a routine that reads **8 random bytes** (a nonce).
- **FICR/UICR: 25 references** — it reads `FICR.PART` (`0x10000100`, the chip id) and a **16-byte value** that it copies
  from either **UICR `0x10001080`** or a flash fallback at **`0x3c004`** (both outside the firmware image, i.e. written
  at provisioning) — a per-device key.
- **CryptoCell CC310 (`0x5002A000`-`0x5002BFFF`): zero. AES-ECB (`0x4000E000`): zero.**

The CC310 is the only nRF crypto engine that does X25519/ECDH, and the Quest 3 **headset** (`q3-syncboss`) does
reference it. `elk-app` references it nowhere, and has no software X25519 either (no Curve25519 `a24` = 121665 constant,
in data or as a `movw` immediate; checked reliably, not by the linear byte scan that earlier gave false negatives on
even the FICR reads). So the controller **cannot perform ECDH** — it has only symmetric AES-CCM, an RNG, and a
provisioned 16-byte key.

Consequences:

- **Host-driven ECDH is dead.** The controller would never answer a public-key request with an ECDH public key,
  because it has no ECDH. The `touchpair/` X25519 work does not apply to this controller.
- The controller's "secure pairing" is a **symmetric AES-CCM** exchange (8-byte RNG nonce, 16-byte key), not a
  key-agreement. This matches the live behaviour: with the connection negotiation sent, the controller engages and
  streams **plaintext** IMU, then drops when the symmetric auth the host never provides does not arrive.
- Because the controller has no ECDH, its **original pairing cannot be ECDH-based** either — it must be a simpler
  symmetric scheme, which is consistent with the owner's controller being on older firmware. That is hopeful: a scheme
  the host can drive, if the pairing accepts a host-provided key.

The open, deciding question is now **how fresh pairing (the `ENTER_PAIRING_MODE` path, HSM state 9) establishes the
16-byte key**: if it accepts a key the host sends (which the controller then stores in its own UICR — the controller's
write, not us flashing anything), the no-flash path is open (send our key, the controller keeps it, the AES-CCM link
holds); if it requires a secret provisioned by Meta that is not derivable from public data, it is not. The state-9
handler is the next target (`elk-app` in Ghidra: JDK 25 + Ghidra 12.2, project re-imported, the fn-pointer-reached
handlers force-disassembled).

### 2026-12-30 (cont.): the controller's link key is tied to its own UICR — the pairing crypto is below the image [I]

Tracing the controller's AES-CCM further (with the fn-pointer-reached code force-disassembled — 209 functions defined):

- The connection-negotiation routine `FUN_00023b4c` drives the CCM (base `0x4000F000`): it sets `MODE`, `INPTR`,
  `OUTPTR`, `SCRATCHPTR` and kicks `TASKS_KSGEN`/`TASKS_CRYPT`, and writes the per-packet counter/IV into a connection
  context at RAM **`0x20006e3c`**. It does **not** set `CNFPTR` (`0x4000F508`, the pointer to the key+counter config).
- A reliable scan of the whole image finds **`CNFPTR` is never written anywhere in `elk-app`**, and the only reads of
  the 16-byte key are from **UICR `0x10001080`** (or a flash fallback at **`0x3c004`**) — both outside the image, i.e.
  provisioned at manufacture. `elk-app` is loaded at `0x14000` (a "dAeH" header, with a bootloader/radio region below
  it that is not in this file); the `CNFPTR` setup and the key handling live there.

So the controller's link/pairing key is a **per-device value bound to the controller's own UICR**, and the code that
configures the CCM with it is in the firmware region below `0x14000`. This is consistent with a deliberate design that
cryptographically binds each controller — the host must possess (or derive) that per-device key to pair, which is
exactly what a third party does not have.

The one way left to tell whether the key is a **pure per-device secret** (→ no-flash headset-only pairing is
infeasible) or **derivable from public data** such as the controller's address (→ it reopens) is to read that
below-`0x14000` region (the bootloader/radio firmware, in the Quest 3 OTA's `ruby_prq_archive.bin` alongside
`elk-app.bin`/`deerfly-app.bin`) and find the key-derivation / `CNFPTR` setup there. Reading the controller's UICR over
SWD would also give the key, but it means opening the controller — ruled out by the owner. Until the below-`0x14000`
firmware is read, the honest status is: **strongly indicated infeasible from the headset alone, not yet proven.**

### 2026-12-30 (cont.): the headset MCU's connection negotiation does not invoke the key exchange — the lever is the plain connect, not the secure path [I]

The owner's direction: the no-flash path exists, find the *how* — so read the question from the headset MCU
(`q1-syncboss.bin`, which we hold in full) rather than the controller region we cannot read. What matters for a
permanent, no-flash solution is whether the connection the headset drives can hold **without** the symmetric key
exchange (which needs the per-device key we established is bound to the controller's UICR).

Reading the headset MCU's radio message layer in Ghidra:

- The message dispatch `FUN_00005858` processes a ring of control records and switches on a type byte. Case `0xCA`
  is the connection-negotiation emitter `FUN_00001ffc`, which sends an on-air **tag `0x14`** message through the
  generic control sender `FUN_00012440`. Its negotiation header is built from **zeroed stack fields** plus firmware
  constants (`DAT_00012ccc` / `DAT_00012cc4`): there is no live secure flag raised for a given controller type in
  this emitter — the breakthrough's "force secure 0" matches what this code already does by default.
- The key-exchange registers are emitted by **different** functions: `FUN_00011f0c` writes a 32-byte buffer to
  **pulsar reg `0x90`** (`FUN_000041d4` → `FUN_00013324(0x90, …, 0x29)`), and `FUN_00011ec0` writes to **reg `0x8f`**
  (`FUN_000041e0` → `FUN_000133d4(0x8f, …)`). These are the X25519-style pubkey exchange (reg `0x8f`/`0x90`) — the
  path that needs the per-device key. `FUN_00001ffc` (the connection negotiation) **does not call them**.

So on the headset side the connection negotiation and the key exchange are **separate paths**: the MCU can negotiate
and hold a link (tag `0x14`) without ever running the key exchange (reg `0x8f`/`0x90`). That is exactly what the live
SWD run showed — the controller connects, holds and streams pose with the negotiation alone. It means the remaining
work is not the key at all; it is to drive that same plain connection through the **normal stack**, not SWD. The
concrete lever stands: the HAL's `update_target_userdev` issues the DM-connect op (`0xc8`) first, which fails only
because the MCU is in beacon mode; put the MCU in DM mode (the pairing flow's own `hold`) and the HAL's own connect
should establish the link. Next step is that live test, headset-side, no flash.

### 2026-12-30 (cont.): the live HAL+DM test — the TP is seen in DM, but the MCU refuses the connect for hwtype 0x17 (`fw status -1`) [V]

Ran the lever on the device, no flash: deploy the Touch Plus type entry (`libq1jedi`), reload tracking (log confirms
"Quest 2 **and Touch Plus** controllers known to libsyncboss"), enter DM with the pairing flow's own `hold` (stops
beacon, stops the Quest 2 controllers for the window), then let the HAL's `pair` drive its connect. Headset not worn
(prox `uncovered`), done inside the shared lock.

Two runs told the story:

- First run, the controller was **not** armed → the HAL stopped at `pulsar_manager_pair.c(38): Failed to wait for DM
  device ad`. So the HAL's connect waits for the target's **DM advertisement** first; with no ad there is nothing to
  connect to. (Not a failure of the lever — the test was blank.)
- Second run, the controller **in pairing mode** (LED blinking) → the HAL got past the ad wait and reached
  `pulsar_manager_pair.c(129): Failed to pair with device with **fw status -1**`, with repeated
  `oculus_syncboss spi12.0: Bad magic number detected: 0xcacacaca` / `SPI transaction rejected by SyncBoss` on the
  wire. The TP stayed `connected=0` throughout. The headset stayed healthy and everything was restored.

So with everything in place — DM mode, the controller advertising, the type entry loaded — the normal stack **does**
reach the headset MCU, and the **MCU itself refuses the connect/pair for hwtype `0x17`, returning `fw status -1`**
(the `0xca` transaction is rejected at the SPI magic level). This is the same wall the SWD run had to go around by
calling the MCU's connection routine directly: the gate is **inside the headset MCU's connect/pair command handler**,
keyed on the controller type / pairing method, not in the HAL recognition, not in DM mode, not in the key exchange.

That narrows the "how" precisely: find, in `q1-syncboss.bin`, the host-command handler for connect (`0xc8`) / pair
(`0xca`) and the type/whitelist/pairing-method check that returns `-1` for `0x17`, then a **host-reachable** way to
satisfy or bypass it with no flash — e.g. a Pulsar register (`get`/`set` op `0x70`) or a whitelist entry with the
right pairing method, so the MCU's own connect runs the plain negotiation (tag `0x14`, secure 0) that already makes
the TP hold and stream. That RE is the next step.

### 2026-12-30 (cont.): the secure gate is firmware-internal — the host must take the relay, not ask the MCU [I]

Read the ground truth in `swdrpc.c` (the SWD harness that already made the TP engage and stream). The
"secure-required" check is **not** a host-settable register or a whitelist field: it is **byte `+8` of the argument
struct** that the headset MCU's pairing task (`FUN_000040d8` → `FUN_00012f64`) builds for the negotiation handler
`FUN_00001ffc`. The firmware fills that struct itself, from the device's advertised capability; for a Touch Plus
(hwtype `0x17`) it sets byte `+8` ≠ 0, so `FUN_00001ffc` hits the "Secure pairing not supported" assert and the
legacy negotiation is refused — that is the `fw status -1` the live HAL test saw. The SWD run only gets past it
because it **rebuilds that struct by hand with byte `+8` = 0** (`mem_write(p2+8, 0)`) before calling
`FUN_00001ffc`. The host, over the normal SPI command channel, never builds that struct — so no pure-SPI shim and no
Pulsar register can clear the gate. (Flashing the guard, or an FPB remap of it, is out: no flash, and the FPB remap
fights the MCU's sleep.)

So the owner's framing is the right one: **the host takes the relay and drives the connection the firmware refuses
to drive for `0x17`, in software, no flash.** The SWD harness is exactly that — it is software on the headset, not a
flash write — and it already does the whole bring-up: enter DM, `connect` (`FUN_00012b50`), `CONN_NEG` with
secure 0 (`FUN_00001ffc`), then the pubkey (`FUN_00012440`), after which the TP engages, holds and streams pose.
Crucially, `swdrpc` **detaches cleanly on exit** (`cm_detach`: resume, then `C_DEBUGEN` = 0, no `SYSRESETREQ`), which
is exactly what the SPI driver needs (a left-on `C_DEBUGEN` hangs its sleep wait). The reset that drops the link was
only in the *test script's* cleanup, not in `swdrpc` itself.

That turns "keep the connection" into one concrete, no-flash experiment: bring the TP up over SWD, **do not reset**,
detach clean, rebind the SWD platform driver, and watch whether the live link survives into the **SPI stack**
(`oculus_syncboss`) + HAL (`libq1jedi`'s Touch Plus type entry) — first with the pairing `hold` still held, then with
it released (normal mode). If the SPI stack keeps streaming the TP, the host has handed off a working controller with
no flash; if it drops when `hold` releases, that tells us the link needs the DM `hold` kept, which is the next lever.
The handover runner is written (`tp_handover.sh`); it runs at the next free headset window.

### 2026-12-30 (cont.): the connect reproduced reliably, the link holds 24 s, and the handoff wall is the pairing key [V/I]

Ran the handoff live across several attempts. Findings, in order:

- **The connect is reproducible — a regression was the cause of earlier failures.** The DM-connect timed out
  (`-116`) five times running; the diagnosis (a new `connprobe` verb that samples the connection state during connect
  attempts) showed the state never left a stuck non-connected value. Root cause: the runner's `hold` step called the
  **installed** `/usr/local/libexec/q1-pair-hal`, which has **no `hold` verb** (only scan/pair/unpair/paired/watch) —
  so beacon mode was never stopped and the radio could not DM-connect. Using the local `/userdata/swd/q1-pair-hal-test`
  (which has `hold`, stops beacon) the connect succeeds every time: `FUN_00012b50` R0=0, `DM-CONNECTED`, then
  `CONN_NEG` (secure 0) and the pubkey both R0=0.
- **The engaged link holds 24 s, no drop.** A long conn-state watch (`0x2000a1b0`) under SWD oscillated
  `0x1077d`/`0x10989` for the full 24 s — the controller maintains the engagement itself (SWD only injected the
  initial calls). So the earlier "engage-and-drop flicker" was the un-stopped-beacon case; with beacon stopped the
  link is stable. **Persistence of the engaged link is physically possible.**
- **But it is not a *validated* connection, and it cannot be handed to the normal stack.** The owner notes a real
  connection makes the controller **vibrate + run an LED animation** — which never happens here. And every handoff
  attempt leaves the Touch Plus at `connected=0` in `/run/q1track/controllers`:
  - the HAL's `pair` (to trigger its own `0xc8` adopt of the live link) fails with `getManagementClient: bad reply`
    while `hold` holds the HAL management client, and
  - releasing `hold` so `pair` can run lets **beacon mode resume**, which drops the DM link (the Quest 2 reconnects,
    the HAL's `0xc8` no longer finds the TP, falls to `0xca` → result 2). **DM mode (how the TP connects) and beacon
    mode (how the normal stack serves the Quest 2 controllers) are mutually exclusive.**
- **Both walls reduce to one:** for the TP to join normal (beacon) operation it must be **paired into the whitelist
  with a valid AES-CCM key**. The engaged DM link is a transient, unvalidated half-connection without it.

RE of the controller's pairing storage (`device_pairing_flash_storage.c`): the pairing record — host address, the
**16-byte key**, metadata — is written to a flash table at **`0x3f0b8`** (16 × `0x2c`-byte entries) by `FUN_0001f21c`,
through the NVMC flash-writer `FUN_0001eee8` (`NVMC.CONFIG` at `0x4001E504`). So when the controller pairs, **it flashes
its own key** — that is the controller writing its own flash during normal pairing, not us flashing anything, so the
no-flash rule is intact. The key arrives in the controller **via the pairing handshake** (host-provided, the way the
Quest 3 sends the PDK), then the controller persists it.

**This reopens host-driven pairing.** The "controller has no ECDH" verdict was read from `elk-app.bin` alone — but
`elk-app.bin` is loaded at `0x14000`, and the key-config / crypto (`CNFPTR`, the KEK that protects the PDK exchange)
lives in the firmware region **below `0x14000`** that is **not in that file**. So whether the TP does ECDH (→ we can
play the Quest 3's host role with our own X25519 from `tools/headset-dev/touchpair/`, read the TP's pubkey, derive the
KEK, send our chosen PDK, then inject that PDK into the Quest 1 whitelist) is **not settled** by `elk-app.bin`. The
below-`0x14000` controller firmware (the SPL/bootloader members of the Quest 3 OTA's `ruby_prq_archive.bin`, alongside
`elk-app.bin`/`deerfly-app.bin`) is being extracted to resolve it. That is the next step: no headset needed.

### 2026-12-30 (cont.): the controller's below-image firmware read — it DOES do X25519 ECDH, and the whole handshake is three packets [I]

The below-`0x14000` firmware was extracted and reversed. The earlier "no ECDH" verdict (from `elk-app.bin`
alone) is **wrong**: the Touch Plus carries a complete X25519 + AES-CCM secure-pairing responder, in the **elk
SPL** (the bootloader/radio image loaded at base `0x2100`, carved from the Quest 3 OTA's
`elk-spl-updater.bin`). The host can drive it with the X25519 + AES-128-CCM we already have in
`tools/headset-dev/touchpair/`. Mapped from the disassembly (addresses are into the SPL image, base `0x2100`):

- **Crypto is textbook Curve25519.** X25519 scalar-mult-base (keygen, `0x934c`) and scalar-mult-var (shared
  secret, `0x93c0`), the canonical RFC-7748 Montgomery ladder (`0x9890`) with the standard clamp
  (`scalar[0] &= 0xf8`, `scalar[31] = (b & 0x3f) | 0x40`), and the a24 multiply by **121666** (`0xbba0`, the
  `(A+2)/4` convention — which is why an earlier byte-scan for a literal `121665` found nothing). Output is
  convention-independent, so our KAT-tested `touchpair/` X25519 produces the identical shared secret and
  interoperates. No custom curve.
- **KEK = shared_secret[0:16], no KDF** (`0x9084` copies the first 16 bytes of the shared secret straight into
  the CCM key) — the same as the Quest 3 host role we already RE'd.
- **The handshake is three DM/SPL packets**, dispatched in `pulsar_dm_device.c` (`0x822c`). Packet framing:
  payload starts at byte 2 (byte 0 = header, byte 1 = DM sub-framing); `header = (pkt_id << 1) | class_bit`,
  bit 7 (`0x80`) masked off (ack/more). Class bit 0 = command, 1 = read-with-reply.
  1. **`get_public_key`** — pkt_id `0x12`, **header byte `0x25`** (read-with-reply). Request body = the host's
     own 32-byte X25519 public key (the controller stores it); reply = the controller's 32-byte public key
     (`0x3948`). Gate: state ≠ 0; it also generates the controller keypair on this call.
  2. **`pair_ecdh`** — pkt_id `0x11`, **header byte `0x22`** (command). Body = `[8-byte CCM nonce/IV][24-byte
     AES-CCM ciphertext]` (`0x3abc`). Gate: state ≥ 3. The controller computes the shared secret, AES-CCM
     **decrypts** the 24 bytes (20-byte plaintext + 4-byte MIC) and expects plaintext length `0x14` = 20. The
     20-byte plaintext = `[4-byte prefix/key-id][16-byte PDK]`; the **16-byte PDK (`plaintext[4:20]`) becomes
     the stored link key** (written to the flash pairing record's `+0x14` slot — the controller flashing its
     own key, as before). A no-PDK variant (`ecdh`, pkt_id `0x1d`, header `0x3a`, `0x3ac6`) instead stores
     `shared_secret[0:16]` itself as the link key.
- **State machine** (one byte at RAM `0x20000328`): `0` idle → `1` once the DM link is up ("SPL (DM) started",
  `0x2df4` → `0x3894` arms pairing) → `get_public_key` (gate ≠0, generates keypair, → `3`) → `pair_ecdh` (gate
  ≥3, → `5`). **Required order: DM up → `0x25` first → `0x22`.** Skipping `get_public_key` leaves state < 3 and
  `pair_ecdh` rejects with "wrong state".

**The host-driven sequence to implement** (over the engaged DM link): (1) bring the DM link up — already done,
the connect holds 24 s; (2) send DM header `0x25` + our 32-byte pubkey, read the controller's 32-byte pubkey;
(3) `shared = X25519(host_priv, ctrl_pub)`, `K = shared[0:16]`; (4) build the 20-byte plaintext
`[4-byte prefix][16-byte PDK we choose]`, AES-CCM-encrypt it under `K` (4-byte MIC, an 8-byte nonce we pick);
(5) send DM header `0x22` + `[nonce][ciphertext+MIC]`. The controller stores the PDK as its link key and runs
its real connection (vibrate + LED animation). We then inject the same PDK into the Quest 1 whitelist so the TP
reconnects via beacon like a Quest 2 controller. No flash by us — the controller writes its own key, exactly as
in a genuine Quest 3 pairing.

**Two open items before a live attempt**, both host-side (the controller side is fully mapped):

- **The CCM nonce/AAD format.** The controller uses the nRF52 CCM hardware peripheral in its **BLE CCM\*** mode
  (4-byte MIC, L=2, 1-byte AAD = the packet header, the 8 payload nonce bytes fill the IV via `0x904c`), **not**
  generic RFC-3610 CCM with a free 13-byte nonce. Our `touchpair/aes_ccm.c` (RFC-3610) must be adapted to the
  BT-LE CCM\* `B0`/`Ai`/AAD construction. The AES-128 core, the MIC length and the KEK are already correct; only
  the nonce framing is left to lock down (nRF52 CCM datasheet + one live capture).
- **The host→controller DM transport.** The three packets are SPL/DM-layer payloads carried over the engaged DM
  link. We need the Quest 1 headset MCU's "send a DM data payload to the connected device" path — reachable from
  the host over SPI (the Pulsar key/pubkey registers `0x8f`/`0x90`, `FUN_00011ec0`/`FUN_00011f0c`, are the likely
  endpoints) or callable over SWD. That is the next RE target on `q1-syncboss.bin`.

Addresses kept for the implementation: state `0x20000328`, controller priv `0x200002a1`, controller pub
`0x200002c1`, host pub (stored) `0x200002e1`, shared secret `0x20000301`, decrypted plaintext `0x2000028d`;
functions `get_public_key 0x3948`, `pair_ecdh 0x3abc`, `ecdh-no-pdk 0x3ac6`, keygen `0x934c`, shared `0x93c0`,
ladder `0x9890`, a24-mul `0xbba0`, CCM key-load `0x9084`, CCM decrypt `0x9198`, CCM nonce-set `0x904c`, PDK store
`0x38e8`, DM dispatch `0x822c`, arm-pairing `0x3894`.

### 2026-12-30 (cont.): the host transport is pure SPI — the whole handshake runs with no SWD and no flash [I]

Both sides of the wire are now mapped, and they agree byte-for-byte. The controller's SPL reads the DM packet as
`byte0 = (pkt_id<<1)|class`, `byte1` = sub-framing (skipped), payload from `byte2`; the Quest 1 MCU's DM packet
builder `FUN_00010bc8` writes exactly that (`ctx+0x27a = (pkt_id&0x3f)<<1 | class`, `ctx+0x279 = framing`, payload
at `ctx+0x27c`). So the Quest 1 MCU already contains the relay we need; the host only has to feed it the two SPL
packets and read one reply. Confirmed against both firmwares (`q1-syncboss.bin` in `~/q1ghidra`, the elk SPL in
`~/splghidra`).

**The relay is reachable over the ordinary SPI command channel — no SWD for the handshake.** Two host-command
dispatchers forward a DM payload to the connected controller through `FUN_00012440` → the DM TX ring → the queue
worker `FUN_00012604` → `FUN_00010f44` (class 1) / `FUN_00010fbc` (class 0) → `FUN_00010bc8`:

- SPI op **`0x8f`** via dispatcher A (`FUN_00000c6c`) calls `FUN_00012440(type 0 → class 1)` — the read-with-reply
  class, for **get_public_key** (on-air header byte `0x25`).
- SPI op **`0x8f`** via dispatcher B (`FUN_00005834`), or op **`0xe2`** (rate-guarded), calls
  `FUN_00012440(type 1 → class 0)` — the command class, for **pair_ecdh** (on-air header byte `0x22`).
- Both send paths gate on the DM link being connected (`ctx+0x278 == 0` and the link-state accessor
  `FUN_00011c70`), which the op-`0xc8` connect already satisfies for the 24 s the link holds.

**The reply comes back up as an SPI notification.** The DM-RX callbacks push received data to the host via
`FUN_00013324([op][sub][len][payload])`: the controller's 32-byte public key arrives as op **`0x90`** (41 bytes,
built by `FUN_00011f0c` → `FUN_000041d4`, length `0x29`); generic received pairing data arrives as op **`0x8f`**
(`FUN_00011ec0` → `FUN_000041e0`). So the host reads the controller pubkey off the normal `/dev/syncboss0` stream,
tagged by reg id — no SWD read needed (as earlier sessions already found for reg `0x8f`/`0x90`).

**The full host-driven loop, all over SPI:**
1. DM-connect the advertising Touch Plus (op `0xc8` / `FUN_00012b50`) — works, 24 s window.
2. Host → op `0x8f` (dispatcher A, type 0), pkt_id `0x12`, body = our 32-byte X25519 public key.
3. Controller → host op `0x90` (41 bytes); take the 32-byte controller public key.
4. Host: `shared = X25519(host_priv, ctrl_pub)`, `K = shared[0:16]`; AES-CCM-encrypt the 20-byte pairing-info
   (`[4-byte prefix][16-byte PDK]`, 4-byte MIC, an 8-byte nonce we pick).
5. Host → op `0x8f` (dispatcher B, type 1) or op `0xe2`, pkt_id `0x11`, body = `[8-byte nonce][24-byte ct+MIC]`.
   The controller decrypts, stores the PDK as its link key, and runs its real connect.
6. Inject the same PDK into the Quest 1 whitelist so the Touch Plus reconnects via beacon like a Quest 2
   controller. No flash by us — the controller writes its own key, as in a genuine Quest 3 pairing.

**The host crypto is confirmed correct against the controller's own firmware.** The CCM construction in
`tools/headset-dev/touchpair/` (nonce = `[5 zero bytes][8-byte nonce]`, 1-byte AAD `0x00`, 4-byte MIC, KEK =
`shared[0:16]` with no KDF) matches the SPL's CCM driver (`FUN_00009198` / `FUN_0000904c`) exactly — the earlier
"to confirm on hardware" note is now firmware-confirmed, and two independent images (the Quest 3 headset and the
Touch Plus SPL) give the same construction. One correction this pass: the with-PDK / no-PDK pkt_ids were swapped
in `tp_proto.h` — the SPL dispatch is unambiguous, **pkt_id `0x11` (header `0x22`) carries the per-device key**
(`FUN_000038e8(plaintext, 0)` stores `plaintext[4:20]`), pkt_id `0x1d` (header `0x3a`) is the no-PDK variant
(stores the shared secret). Fixed, with the test updated; the full `touchpair` suite passes (32/32).

**One offset left to pin, with a deterministic fallback.** The pure-SPI op-`0x8f` body is `[19-byte DM header][payload]`
and the queue worker extracts the pkt_id from that header (likely offset 16, i.e. SPI arg byte `0x11`); that single
byte offset wants a 2-minute live check (send get_public_key, watch for the op-`0x90` reply) or a little more ring
RE. If it is fiddly, the SWD harness calls `FUN_00010f44(framing, pkt_id, len, payload)` (class 1, pkt_id `0x12`)
and `FUN_00010fbc(...)` (class 0, pkt_id `0x11`) directly — they set the header bytes deterministically and
self-gate on the link, bypassing the ring. Either way the key injection and whitelist add stay as before
(`FUN_0000eb1c` live CCM key, `FUN_000040d8` whitelist). Next: assemble the SPI driver for the loop and run the
first live pairing with the Touch Plus in pairing mode.

### 2026-12-30 (cont.): live — the correct on-air header `0x25` sent, link held, still no reply: the wall is the responder's activation, not the framing [V]

With the Touch Plus held in pairing mode, over SWD (no flash): DM-connect (`FUN_00012b50`, R0=0), engage
(`FUN_00001ffc`, secure forced 0, R0=0), then — for the first time on the **correct endpoint** — `get_public_key`
sent as `FUN_00010f44(framing=0, pkt_id=0x12)`, which hardcodes class 1 and so puts the on-air header byte at
exactly `0x25`, the controller SPL's read-with-reply `get_public_key` case. The send was accepted (R0=1) and the
link **held** (conn-state oscillating `0x1077d`/`0x10989` for the whole watch, no drop). **But the controller sent
no reply** — no reg `0x8f`/`0x90`, no 32-byte public key.

This is a clean negative that **rules out the framing**: every earlier "no reply" could be blamed on the wrong
pkt_id/class (the sweeps used pkt_ids 0–7 → headers `0x01`–`0x0f`, and the `FUN_00012440` sends used req_type 0 →
header `0x01`); this one used the firmware-confirmed `0x25` and still drew silence. So the blocker is not the
packet shape — it is that **the SPL's ECDH responder is not active in the state we reach**. The leading
hypothesis: the ECDH code (`get_public_key` `0x3948`, dispatch `0x822c`) lives in the elk **SPL**
(bootloader/radio, base `0x2100`), and a controller in ordinary pairing mode is running elk-**app** (base
`0x14000`), whose DM dispatch does not serve `0x25`. Reaching the SPL responder likely needs the controller put
into its SPL/DM mode first — a "reset to DM" step (which Meta's `syncboss_input_tool` exposes as `--reset-to-dm`).
The next question, under RE now (no headset): what arms the SPL's "SPL (DM) started" / `FUN_00003894`, whether a
pairing-mode controller runs the SPL dispatch at all, whether elk-app has its own request/reply ECDH responder
distinct from the app-command dispatch `FUN_00028500`, and whether the Quest 3 host issues a device-mode change
before its pubkey. The run was clean: SWD detached, MCU `SYSRESETREQ`, tracking/HAL/monado active after, logs with
the controller address shredded.

### 2026-12-30 (cont.): the ECDH responder is SPL-only and runs only in DM-boot; the Quest 3 opens the session a different way than our connect [I]

RE across all four firmwares settled where the responder lives and how it is armed:

- **The ECDH responder exists only in the elk SPL.** elk-app (base `0x14000`) has no x25519/ecdh/public-key code at
  all (zero strings, and its app-command dispatch `FUN_00028500` switches on payload byte 0 with no `0x12`/`0x11`
  case). `get_public_key`/`pair_ecdh` exist only in the elk SPL (base `0x2100`).
- **The SPL runs its DM pairing responder only when the controller is booted into DM mode.** The SPL reset-main
  `FUN_00003060` is the controller's first stage; on a normal boot it validates and launches elk-app
  (`&DAT_00014000`) and never runs the DM loop. Only specific boot-reason values make it fall through to
  `FUN_00002df4` ("SPL (DM) started" → `FUN_00003894` sets the pairing state to 1 unconditionally, so
  `get_public_key`'s `state != 0` gate then passes). So a normally-powered controller runs elk-app with **no ECDH
  responder** — matching the live result (link held, send accepted, no reply).
- **reset-to-DM is an elk-app command.** `FUN_00028500` case `0x16` writes the retained "enter DM" reason to
  `ctx+0x88` and issues a deferred reset (msg type 7) — byte-identical to the console `reset_to_dm` handler
  (`FUN_00020d00`); case `0x15` is reset-to-main. Holding the pairing buttons is itself a reset-reason reboot into
  the SPL DM responder, so a button-held controller should already be in DM mode.
- **But the Quest 3 pairing opens the session differently than our connect did.** The Q3 pair flow
  (`FUN_00047770` → `FUN_0004835c` → `FUN_00044840` → `FUN_0000e4e0(dev, {dev,0,0,0,8}, 0,0)`) opens the session
  with a **"mode 8" message-post** (radio open/connect, msg type `0xf9`), then sends the pubkey (`FUN_0004800c`,
  tag `0x12`). It does **not** use the DM-management connect (`op 0xc8` / `FUN_00046708`, the twin of our Quest 1
  `FUN_00012b50`). Our `getpub` opened with `op 0xc8`. Since the controller *was* in button-hold pairing mode when
  it stayed silent, the likely gap is the **opener/routing**: `op 0xc8` may reach the controller without landing
  our packet in the SPL's DM dispatch (`FUN_0000822c`), whereas the Quest 3's mode-8 open does. Being pinned now:
  what the mode-8 open ultimately does, whether it converges with `op 0xc8` or targets the SPL responder, and the
  Quest 1 primitive (SWD-callable or an SPI op) that reproduces it — then one more live test with that opener and
  the new on-air transmit confirmation (`rx_capture` now counts the `0xca30` TX-trap skips).

### 2026-12-30 (cont.): the opener diverges from our connect, and the lever is reset-to-DM (elk-app command 0x16) [I]

Two findings this pass:

- **The Quest 3 pairing opener and our `op 0xc8` diverge.** `FUN_0000e4e0` ("mode 8") is not a connect — it is a
  task-kick that posts opcode `0xf9` to a dedicated pairing task that owns its own controller connection and TX.
  The Quest 3 pairing flow never calls `dmm_connect` (`FUN_00046708`, twin of our `FUN_00012b50` / `op 0xc8`),
  which is used only by non-pairing handlers (firmware/console/telemetry on a bonded device). So `op 0xc8` is a DM
  **page**, not the pairing association — our correctly-framed `0x25` went out on a link the SPL does not treat as
  a pairing session. The transmit layer itself converges (`FUN_00012440` == the Quest 3's `FUN_00045eec`); only the
  connection context differs. The exact pairing-connection primitive dissolves into the RTOS task/mailbox layer —
  the honest limit of static RE.
- **The controller is probably still running elk-app.** The owner's Touch Plus never powers off, so "pairing mode"
  is a button-hold while it is already on; whether that triggers the reset-reason reboot into the SPL DM responder
  (vs just elk-app advertising) is unproven. If it stays in elk-app there is no ECDH responder at all, which alone
  explains the silence.
- **The lever: reset-to-DM.** elk-app's app-command dispatch `FUN_00028500` case `0x16` is reset-to-DM — it writes
  the retained "enter DM" reason to `ctx+0x88` then deferred-resets (msg type 7), and reads **no arguments** (the
  on-air command is the single opcode byte `0x16`); case `0x15` is reset-to-main. The dispatch is registered as the
  device object's handler at `obj+0x2c` (wireless-init `FUN_00018a54`). So the plan: connect → send app command
  `0x16` over the DM link to reboot the controller into SPL DM (only the SPL running, no elk-app to intercept) →
  reconnect → `get_public_key` (`0x25`). A new `swdrpc resetdm` verb is prepared (opcode + pkt_id parameterized);
  the one unknown left is which DM pkt_id routes an incoming packet to `FUN_00028500` (a deep fn-ptr trace through
  the layered pulsar CL/TL stack, in progress). No flash: the controller resets itself, its own documented path.

### 2026-12-30 (cont.): the real wall is radio discovery, not crypto — the HAL filtered the controller's type; the host must do the ECDH and relay through the MCU [V/I]

A session that moved the blocker decisively and ruled several things out.

**The MCU's DM transmit path, pinned exactly.** `FUN_00010f44(framing, pkt_id, len, data)` and `FUN_00010fbc(...)`
both call `FUN_00010bc8(framing, class, pkt_id, len, data)`, which writes the on-air header byte as
`((pkt_id & 0x3f) << 1) | (class & 1)` and sets the DM-busy flag at `ctx+0x278`. `f44` hardcodes class 1 (read),
`fbc` class 0 (command). This confirms `getpub` really put header `0x25` (pkt_id `0x12`) on air and the reset-to-DM
test put `0x6c` (pkt_id `0x36`, class 0). The host never hardcodes the pkt_id: the queue worker `FUN_00012604`
reads it from the queued request, which the SPI relay (`FUN_00005834`/`FUN_00000c6c`, host command `0x8f`) fills
from the HAL's payload. So an app-command's pkt_id is chosen by the HAL, and sweeping pkt_ids blindly (the `0x36`
reset-to-DM attempt — link never dropped, controller ignored it) is the wrong way to find it.

**The actual wall was the HAL's type filter, not the radio and not the crypto.** `q1-pair-hal scan` (read-only
discovery) returned nothing for the Touch Plus even with it held in pairing mode — until the TP-aware `libq1jedi`
shim was deployed. The installed shim was the un-patched Quest-2-only build (no "Touch Plus" string); building and
deploying the shim that adds the Touch Plus to libsyncboss's controller-type table (`q1tp_entry`, in-memory only,
no flash, no on-disk Meta binary touched) logs "Quest 2 and Touch Plus controllers known to libsyncboss" and then
`scan` **returns the controller's address** while it advertises. So the Quest 1 radio *can* see the Touch Plus's
pairing advertisement; libsyncboss was discarding it as an unknown hardware type. The controller advertises on its
own identity address, not a random pairing address.

**But discovery needs a physical button-hold.** A 2.5-minute read-only scan loop with nobody holding the pairing
buttons (the controller freshly unpaired) found nothing: this Touch Plus does **not** self-advertise when
unbonded. Pairing therefore needs someone to hold the pairing buttons; it cannot be driven start-to-finish with no
one at the headset.

**The SWD directed-page connect is the wrong primitive.** `FUN_00012b50` (the blocking directed page used by the
`dmconnect`/`getpub`/`secpair` verbs) times out `-116` against a controller that is advertising for pairing, even
while the HAL's scan sees it. The precondition `*DAT_00012bd8==1` holds (radio is in DM mode), so the connect is
attempted but never completes: a directed page to the identity address does not catch an advertiser. The HAL
reaches the controller because it *scans then connects*. The connect to replicate is the scan-initiated one
(`FUN_00001f38`, host op `0xc8`, async via `FUN_00000bd0`), preceded by the MCU scan the HAL arms — not the
directed `FUN_00012b50`. Finding and driving that MCU scan primitive over SWD (or letting the HAL own the link and
relaying through it) is the open item.

**libsyncboss does not implement the ECDH — this fixes the architecture.** Its `pulsar_manager_pair.c` strings are
only capability messages: "Pulsar device type 0x%x does not support legacy or ECDH pairing", "Device type 0x%x
supports secure pairing but host does not", "Using %s pairing", "Failed to pair with device with fw status %i".
There is no X25519/Curve25519 code in libsyncboss; it delegates the pairing crypto to the MCU ("host"), and the
Quest 1 MCU's old firmware cannot do the Touch Plus's secure pairing, so a native pair returns **fw status -1**.
That is the expected and final confirmation that the host must take the relay: *we* run the X25519 + AES-CCM
(already firmware-exact, `tools/headset-dev/touchpair`), send `get_public_key`/`pair_ecdh` as raw DM packets that
the MCU only forwards, and inject the resulting per-device link key into the MCU's RAM (`FUN_0000eb1c`). The MCU
never needs to understand ECDH.

**Do not use the HAL's `pair`/`watch`.** The native pair (`FUN_00001ffc`, host op `0xCA`) calls
`FUN_00012c04 → FUN_00012f64`, which writes the flash-backed whitelist on enqueue — a flash write, forbidden here.
`q1-pair-hal watch` auto-pairs whatever it discovers and so hits the same path; only `scan` is read-only. Use
`scan` for discovery and drive the key path ourselves (RAM, no flash).

**Where it stands.** Crypto: solved and firmware-exact. Radio discovery: solved (TP-aware shim; the controller is
visible and addressable while held in pairing). Connection: the one open primitive — a scan-initiated connect, not
a directed page. Then the three-packet ECDH relay + the RAM key injection complete it, with a single physical
button-hold and no flash.

### 2026-12-30 (cont.): the connect primitive found — the HAL connects through the central task (op 0xc8), not the directed page [I]

Traced why the directed page fails and the HAL does not. The MCU has a pulsar "central" task fed by
`FUN_00000bd0` (a mailbox, opcode 5). **Both** the scan and the connect post opcode 5 to it:
`q1-pair-hal scan` → host op `0xcb` → `FUN_00002a38` posts `{5, scan-descriptor 0x2935, 0, 0}`; the HAL connect
→ host op `0xc8` → `FUN_00001f38` posts `{5, connect-descriptor 0xc01, retries, 0}` and writes the target address
into the global at `0x20000b84` (with an in-progress guard byte at `0x20000b80`). This scan-initiated central
connect is what catches an advertiser. The `swdrpc` verbs (`getpub`/`dmconnect`/`secpair`) instead used
`FUN_00012b50` → `FUN_00010e94` → radio **event 8**, a lower-level *directed page* that never catches a
controller advertising for pairing — hence the `-116`.

A new verb `swdrpc hgetpub <addr>` drives the HAL path over SWD: clear the guard at `0x20000b80`, stage the
address at the global `FUN_00001f38` reads, call `FUN_00001f38`, poll `FUN_00010f18` (connected?) while the
central task runs between halts, and on connect send `get_public_key` (header `0x25`) and watch the DM-in for the
32-byte reply. Built and smoke-tested with no controller present (connect never completes, clean cleanup); the
live run needs the controller held in pairing. If it connects and the SPL replies its public key, the remaining
steps are the host X25519 + the `pair_ecdh` send (pkt_id `0x11`, header `0x22`) + the RAM key injection
(`FUN_0000eb1c`) — all already built in `tools/headset-dev/touchpair`. `tp_hgetpub.sh` wraps the verb with the
HAL pairing-radio arm and the stack restore.

**The exact remaining recipe (one connected SWD session, no flash), for the next live run with the controller
held in pairing.** All the pieces are now pinned; do them in order without dropping the link:

1. **Connect:** `hgetpub` path above (op-0xc8 central connect, `FUN_00001f38`, guard `0x20000b80`, address global
   `0x20000b84`), poll `FUN_00010f18` until connected.
2. **`get_public_key`:** send with our *real* host X25519 public key (not the dummy): `FUN_00010f44(0, 0x12, 32,
   our_pubkey)` → on-air header `0x25`. Capture the controller's 32-byte reply from the DM-in handler
   (`FUN_00011f0c`, host op `0x90`); `tp_parse_pubkey_reply` expects the key at offset 0 of the delivered data —
   confirm the offset against the first real dump before trusting it.
3. **Derive:** `shared = X25519(our_priv, their_pub)`; `KEK = shared[0:16]` (no KDF).
4. **`pair_ecdh`:** pick a random 16-byte PDK (the link key) and an 8-byte nonce; build the 32-byte payload
   `[8-byte nonce][AES-CCM(KEK, [4-byte prefix][16-byte PDK]) + 4-byte MIC]` (`tp_build_pairinfo_payload`; the
   prefix does not affect the stored key — the SPL keeps plaintext[4:20]); send it class 0 with
   `FUN_00010fbc(0, 0x11, 32, payload)` → header `0x22`.
5. **Inject the key into the MCU (RAM, no flash):** stage the same 16-byte PDK, ensure the key-set busy guard
   `*0x200090da == 0` (clear its low byte first if set), then `FUN_0000eb1c(pdk_ptr)` — it copies the 16 bytes to
   `0x20008da0` and arms the nRF52 CCM peripheral (`0x4000f000`) so the Quest 1 link encrypts/decrypts with the
   PDK. **Caution:** `FUN_0000eb1c` *faults and does not return* if the guard is non-zero when called, and it
   rewrites live CCM registers — do it only with the link up and the guard clear, never blind. For persistence
   across sessions, re-inject per session (never the flash whitelist).
6. Detach, rebind `oculus_swd`, restart the stack.

Not yet assembled into a single auto-firing verb on purpose: steps 2 (pubkey offset) and 5 (the CCM-arm guard) want
one live confirmation each before they run unattended.

### 2026-12-30 (cont.): live — the connect is reliable but the pubkey never replies, and reset-to-DM is not pkt_id 0x16 [V/I]

The recipe above was run live with the controller held in pairing (`hgetpub`, then two new combined verbs `hresetdm` and
`hpairdm`, all over the op-0xc8 HAL connect). What the runs settle:

* **The connect is reliable.** The op-0xc8 central connect catches the pairing advertiser in ~50–100 ms and holds
  (`FUN_00010f18` → connected), where the old directed page gave `-116`. [V]
* **`get_public_key` gets no reply over that link.** Sent (header `0x25`, clean `R0`), with and without a prior legacy
  CONN_NEG; the DM-in capture stays empty. [V] This matches the firmware: the controller runs **elk-app** while advertising
  for pairing, and elk-app has no `get_public_key`/ECDH responder — that responder is **SPL-only** (DM-boot). So the link has
  to be rebooted into SPL DM first; the lever is reset-to-DM.
* **Sending pkt_id `0x16` over the HAL link does *not* reboot the controller.** Two runs (`bi3upozcy`, and `hpairdm` with an
  extended 10 s drop-watch + connect-retry loop): the send lands (`R0=0x00000001`) but the link is held 10 s, no drop, no
  reboot. [V] An earlier run's LED change (3 blinks + solid, user-observed) was **not reproduced** by the byte-identical send
  (`hresetdm` and `hpairdm` emit the exact same `FUN_00010fbc(0, 0x16, 1, [0x16])`), so it was not caused by the `0x16` packet.

**Why `0x16` does nothing here — the elk-app command handler read (Ghidra).** [V/I] `reset-to-DM` is app **opcode** `0x16`,
but `0x16` is also the *SPL-flat* pkt_id form (`FUN_0000822c`, which runs only in DM-boot). In elk-app the app-command handler
is **`FUN_00028500`**, installed by the device init `FUN_00018a54` as a callback on the **pulsar TL device** (`DAT_00018d78`,
registered `"pulsar_tl_dev"`) at **TL+0x2c** — one of five TL slots (+0x2c…+0x3c = `FUN_00028500`, `FUN_000260a0`,
`LAB_000227d0`, `FUN_000229dc`, `LAB_000227e0`). `FUN_00028500` switches on the payload's first byte (the opcode):

* **opcode `0x16` = reset-to-DM:** writes the retained "enter DM" reason to `ctx+0x88` then posts HSM **event 7**
  (`FUN_0002b9fc(*…c4, 7)`) — a deferred reset.
* **opcode `0x15` = reset-to-main:** clears `ctx+0x8c` and posts the same event 7.
* It handles opcodes 0x05,0x06,0x09,0x13,0x15,0x16,0x19,0x1a,0x20,0x28,0x34,0x43,0x47,0x49,0x4b,0x4c,0x4e,0x4f,0x50–0x53 and
  0x97,0x9b,0x9d,0xa0,0xa1 — **none** is `get_public_key` or `pair_ecdh`. This **confirms** the elk-app TL layer cannot do
  secure pairing; ECDH is SPL-only, and reset-to-DM to reboot into SPL DM is the required lever.

**The open gap (one step, well-bounded).** To fire reset-to-DM from app mode the packet must carry opcode `0x16` to the
**TL+0x2c endpoint**, i.e. the *on-air pkt_id that the TL demux routes to that slot* — which is **not** `0x16` (that is only
the SPL-flat form). The TL demux that maps an incoming header to one of the five +0x2c…+0x3c callbacks is the last unknown
(it dissolves into the pulsar LL/CL/TL layering set up in `FUN_00018a54`). `swdrpc rdsweep` was built to find it by sweeping
class-0 pkt_ids with payload `[0x16]` and watching for the reboot, but it uses the directed-page connect (`FUN_00012b50`) that
times out against a pairing advertiser; it must be ported to the op-0xc8 HAL connect (as `hgetpub`/`hpairdm` already are)
before it can sweep live. Until then the live path is blocked at reset-to-DM, not at the crypto (host X25519 + CCM key
injection remain built and KAT-proven). Verbs `hresetdm`/`hpairdm`/`hgetpub` are in `tools/headset-dev/swdrpc.c`; no flash was
written and the MCU is left detached after each run.

## 2026-12-26: a hand and a battery at the corner of SteamVR's panels (#203, #204)

The user: each time a SteamVR panel opens, a hand and a battery show at its top left. Seen in a snapshot: two hands and a row of batteries beside the
settings. They are a controller's side and charge. SteamVR's page draws them on the part `status` of the controller's render model
(`rendermodel_component_name: "status"`, 2.19.3); the Frame's and the Index's models have it, the Oculus and Windows Mixed Reality ones have not, and the
icons then stay at the page's corner.

`src/steamvr-quest1/statusmesh.py` adds that part to our models, too small to see: `mkrendermodel.py` now makes copies of SteamVR's six Touch models
(Quest 1, 2 and 3; 13 s and 32 MB on the headset), `mkwmrmodel.py` has it in ours. Snapshot of the settings after it: no icon.

**Left (#204):** the icons on the controller. On a real patch of the handle's top, as the Frame's, SteamVR drew its whole page (a slice of the
settings on each handle): it does not cut the picture to the icons there. Why is not known.

## 2026-12-26: hands have no battery (#205)

While a tracked hand is the device, `driver_quest1` says that it has no battery (`Quest1BatteryHand`): SteamVR passed the controller's to the
PC during a stream, and it showed on the hands. The controller's is back with the controller. To be checked during a stream, with the hands.
