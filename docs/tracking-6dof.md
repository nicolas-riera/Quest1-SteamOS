# 6DoF head and controller tracking under native Holo: feasibility study

Offline study, 2026-10-06. The headset was not reachable, so nothing here has been run on it.
Sources:
* Quest 1 system dump in WSL `~/q1/sys` (build 49845030443200410).
* Kernel tree `~/q1/kernel`.
* Local backup `backup/20261005/sda_0-userdata.bin`. Partition sda8 (`private`) is the real `/persist`.
* Monado main at cfa6078 (the same base as our patch), Basalt for Monado, and thaytan's Monado fork, cloned in WSL `~/src/{monado,basalt,openhmd}`.

Scratch scripts are in `%TEMP%\claude\...\scratchpad\t6\`; symbol dumps are in `~/q1/re/dbg`. This study builds on
[tracking-ipc.md](tracking-ipc.md) (libossdk client API and focus gate) and [syncboss-imu.md](syncboss-imu.md).

**[V]** = verified in binaries, source or data. **[I]** = inferred, needs a live check.

---

## Update 2026-10-11: Path M bring-up on native Holo, up to the SyncBoss handover

Live on the headset, with Monado, SteamVR and Steam left running. Nothing here opened
`/dev/syncboss*`.

**What runs (verified):** `device/holo-android-tracking.sh` (installed as
`/usr/local/sbin/holo-android-tracking`) writes `android-*.service` units, none enabled at boot.
`holo-android-tracking base` starts all the parts that do not need SyncBoss (about 18 MB RSS in
total):

| Unit | What | Result |
|---|---|---|
| `android-tracking-setup` | tmpfs copy of `/persist/calibration`, `/data/{misc/tracking,oculus/*,vendor/misc/sensors}`, `/vision`, `/dev/ashmem` 0666, private property area `/run/q1track/__properties__`, dummy `powerhint.json` | OK |
| `android-ovrstub` | `src/ovrstub` (raw `/dev/binder` C, no libbinder): 16 stub services | `service list` shows all 16 with the right descriptors |
| `android-ashmemd` | `IAshmemDeviceService` | registered |
| `android-settingsserver` | `PreferencesService` | registered (needed the private property area, see below) |
| `android-vrfocus` | `vrfocus` (root) | registered ("Connection success!") once `OculusWindowManager` codes 1/3/4 return true |
| `android-iad` | `IIad/default` (HIDL) | registered |
| `android-telemetry-hal` | `IDeviceTelemetry/default` (HIDL, local, no network) | registered |
| `android-power-hal` | `IPower/default` + `IClocks/default` | registered, cannot write any frequency node |

The SyncBoss part (`android-sensors-hal`, plus `android-cameramuxmode`, `android-calibration` and
`android-trackingservice`, which `Requires=`/`PartOf=` it) has a guard: the HAL's
`ExecStartPre` refuses to start while `monado.service` is active, and it has `Restart=no`.
Verified: with Monado running, `systemctl start android-trackingservice` fails on that dependency
and nothing opens SyncBoss.

**trackingservice startup sequence observed** (each step was unblocked in turn):
1. HIDL `vendor.oculus.hardware.telemetry@1.0::IDeviceTelemetry/default` (framework manifest,
   waits forever). Fixed with `android-telemetry-hal`.
2. Binder `cameramuxmodeservice`, retried forever. The real `cameramuxmodeservice` blocks in
   HIDL `ICameraProvider/default`, which is served by the sensors HAL.
3. As a probe, a stand-in `cameramuxmodeservice` was run (`ovrstub --only cameramuxmodeservice`,
   kept optional via `--extra`). trackingservice then connected (`registerClient`, code 1),
   vrfocusserver granted `READ_FOCUS_STATE` through the `permission` stub, and trackingservice
   **itself** blocked in `getService(ICameraProvider/default)`.
   **=> The next hard dependency is the sensors HAL, so SyncBoss.** `vrpowermanager`,
   `settingsproxy`, `OVRRemoteService` and the other stubs have not been called yet.
4. Client side: `holo-android-tracking cli getheadtrackingdata json` (root, private property
   area) loads libossdk and prints `OsSdk: failed connecting to trackingservice`, as expected
   while `tracking` is not registered.

**Findings [V]:**
* **VrPowerManager states:** `PowerState` = {0 SLEEP, 1 STANDBY, 2 RUNNING} (name table at
  `.data.rel.ro` 0x299a0 in libsensorclientutils) and `StatusCallback::onStateChange(s)` maps
  `PowerState = 3 - s`. So **`onStateChange(1)` = RUNNING**, 2 = STANDBY and 3 = SLEEP. This
  corrects §1.2, which guessed 3. `BpVrPowerManagerClient::onStateChange` is oneway (flags 1).
  ovrstub sends 1 when a client registers. SIGUSR1/SIGHUP/SIGUSR2 rebroadcast
  RUNNING/STANDBY/SLEEP.
* **Controllers through `OVRRemoteService` (2026-11-09):** trackingservice takes a controller on the
  first `onStatus` "connected" it gets for it, and only if the sensors HAL already has it connected; when
  that first one fails ("ControllerTrackingGlue: Failed to get PairedControllerInfo"), it ignores every
  later one. A controller that woke up a second after the stack started never reached SteamVR (white LED,
  twice, the right one). The HAL logs "Syncboss input <id> hardware type 2, subtype 1|2, revision <rev>",
  the revision empty until the controller is connected: fakelogd writes that state in
  `/run/q1track/controllers` (third column) and ovrstub announces a controller once it is connected.
  A null status (to make the next one new) aborts trackingservice: "Received nullptr status (unpaired
  controller) but RemoteTrackedDevice is valid". fakelogd prints the HAL's and trackingservice's
  controller connection lines (`stateChangeNotifierFunc ... paired=2 connected=2`) to the journal.
* **`onStatus`'s int is a handedness (2026-11-11):** trackingservice looks the paired controller up
  by it (`getDeviceHandedness` of the HAL's `PairedControllerInfo`: 0 right, 1 left, 2 unknown) and
  asks for that controller's event fd; "Failed to get PairedControllerInfo ...; id: N" prints that
  int. ovrstub sent its own type (0 left, 1 right), so each announcement took the other controller:
  both came when they woke together, but on 2026-11-11 the left one, announced alone for 3.5 min,
  failed (the right one was off), and the right one's first announcement took the left one; the right
  one was never taken (connected, not tracked, dead in SteamVR). ovrstub now sends the handedness.
* The Android 10 interface token is `int32 strict-mode policy`, `int32 work-source uid (-1)`,
  then `String16` descriptor. servicemanager accepted it (addService works).
* **Linker namespaces:** the global property area has no `ro.vndk.version`, so the bionic linker
  falls back to the namespace-less default config. That is what gralloc, Vulkan and libhybris use
  today, but it cannot reach the runtime APEX: settingsserver failed with `libandroidicu.so not
  found`. The tracking units therefore get their own property area (bound over
  `/dev/__properties__` in their mount namespace). It adds `vendor/default.prop`
  (`ro.vndk.version=29`) and `product/build.prop`, which turns on `ld.config.29.txt`. The global
  area is unchanged apart from `persist.ovr.skipctrlfwupdate=1`, and it is now written to a new
  file and renamed, never rewritten in place.
* **Power HAL (incident):** libperfmgr does *not* wait for `vendor.powerhal.init` before
  applying `ResetOnInit`. The first unmasked start reset `/sys/class/kgsl/kgsl-3d0/devfreq/min_freq`
  from 257 MHz to 180 MHz (all the other nodes were already at their default values). The unit
  now reads a generated `powerhint.json` with one dummy file node, and all the real nodes are
  `InaccessiblePaths`. Re-verified: no node changed and there are no write retries. **The GPU
  min_freq was still 180000000 at the end of this session** (writing it back was refused to this
  agent): restore it with `echo 257000000 > /sys/class/kgsl/kgsl-3d0/devfreq/min_freq` (or reboot).
* **Display TE:** `te_timestamp` stays frozen while Monado has the panels blanked (headset not
  worn: it read 5490.149 s at uptime 5647 s). The sensors HAL needs TE to timestamp the IMU, so a
  Path M test needs the panels on (headset worn, or `QUEST1_IGNORE_PROX=1`, or fb0 unblanked
  black while Monado is stopped).
* **SyncBoss firmware safety:** the sensors HAL updates *controller* firmware only through
  `syncboss_input_update_firmware`, from `/vendor/firmware/{lcon,jedi,ruby}_archive.bin`. Only
  `lcon_archive.bin` and `lcon-downgrade.bin` exist; both are `InaccessiblePaths` for the HAL and
  trackingservice, and `persist.ovr.skipctrlfwupdate=1` is set. The libsyncboss MCU firmware
  check only compares versions; it does not flash anything.
* trackingservice does not open `/dev/syncboss*` or the cameras itself; only the sensors HAL
  does. `/dev/uinput` stays root 0600, so trackingservice's virtual keyboard cannot appear on the
  Holo desktop.

**Next step (needs SyncBoss):** with `monado.service` stopped (through the shared restart lock)
and the panels producing TE, run `holo-android-tracking trial`. It starts the sensors HAL and
trackingservice for `TRIAL_SECONDS` (60), polls `getheadtrackingdata` once per second, saves `ls`,
the controllers, `service list`, TE and the journal to `/root/q1track-trial-*`, stops the SyncBoss
units and checks that no process still holds `/dev/syncboss*`. After that, restart Monado.
Long-term sharing: the sensors HAL owns SyncBoss, and Monado's quest1 driver takes the head pose,
controllers and haptics from libossdk (a bionic root helper exporting poses over shared memory,
or `android_dlopen` in the driver). Monado would keep reading only `/dev/syncboss_powerstate0`
(a multi-reader miscfifo) and stop calling `syncboss_init`. Adding
`Conflicts=android-sensors-hal.service` to `monado.service` would make the single-owner rule
explicit.

## Update 2026-10-06 evening: Path O step 1 works on the device

`src/qcam/qcam.c` grabs frames from **all four tracking cameras natively** (Holo, no Android, no
daemon), through libsyncboss + libqcameraoculushal loaded with libhybris. Verified live, with
`monado.service` stopped for ~20 s (qcam pumps the SyncBoss stream itself, so it must be the only
libsyncboss user), then Monado and SteamVR restarted:

* `syncboss_camera_probe` → mask 0x0f; `qcamera_open(0)` (8 bpp) → 4 sensors; each sensor
  640×480 `fmt 0x70` (Y8), buffers 640×**481** (line 0 = metadata line), stride 640, ION buffers
  allocated by the library itself (`qcamera_start_sensor(..., nbufs 4, NULL fds, 1)`).
* Sequence (as the sensors HAL's `MontereyCameraProvider`): probe → set_bpp(8) → init(4) →
  get_sensor/query_sensor_info ×4 → set_frame_rate(33333 µs) → params → start_sensor ×4 →
  set_frame_tag_mode(1) → start_streaming(4) → set_exposure_gain_tag → dequeue/enqueue loop;
  then stop_streaming → stop_sensor ×4 → close → deinit(4) → release → syncboss_deinit. The kernel
  logs "Turning off cameras" at release. 0 dequeue timeouts.
* Frames alternate **HEADSET** (metadata tag 1, the requested 4 ms exposure, gain 2) and
  **CONTROLLER** (tag 0, ~38 µs exposure, gain 4) at 2 × 30 Hz, all four cameras in the same
  sequence number. ISP timestamps are CLOCK_MONOTONIC (`ts`, µs resolution, the 4 cameras within
  17 µs). SyncBoss shutter records (stream type 14, µs SyncBoss time + 4-bit sync id) are matched
  to the metadata sync id.
* Images look right (fisheye, mono, rotated 90° as the calibration predicts). With qcam index =
  calibration `Id`: Id 0/2 = bottom left/right cameras looking down-forward, Id 1/3 = top
  left/right looking sideways-up (from `DeviceFromCamera` in `/persist/calibration/
  camera_calibration_v2.json`, read only). The bottom pair saw the desk the headset was lying on,
  the top pair the room, consistent with that mapping [I: confirm with a stereo check].
* Indoor light needs more exposure than 4 ms ×2 (mean level ~10/255): use `--exp 10000 --gain 4`.
* Controller frames showed no LEDs: Monado was stopped, so controller input/LED sync was off [I].
* API corrections to §2.2 (from the RE, all [V] by disassembly): `qcamera_query_buffer_dimensions`
  takes the bit depth (8/10), not a pixel format; `qcamera_start_sensor(s, dims, fmt28, nbufs,
  fds_or_NULL, add_meta_line)`; `qcamera_dequeue` returns a frame with `tv_sec/tv_nsec` at +0/+8,
  sequence at +24, pixels at +48. The libqcamerahal function starts are `Initialize` 0x5d68,
  `EnableCamera` 0x6208, `StartCamera` 0x6488, `StreamingThread` 0x68f0 (§5 lists call sites).
  The full notes are in the header of `src/qcam/qcam.c`.

Consequences for the plan:
1. Path O's capture is solved; it took an afternoon, not days. Its remaining work is integration:
   **the capture has to live inside Monado's quest1 driver**, which already owns the libsyncboss
   handle and pumps the stream (two stream pumps cannot coexist). Next step: a `QUEST1_CAMERAS=1`
   option in `quest1_hmd.c` that runs the qcam sequence on Monado's handle and pushes HEADSET
   frames (Id 0..3, one timestamp per frameset) to an `xrt_frame_sink`, with the camera
   calibration loaded from `/persist` (rift_s parser, Fisheye62 → KB4).
2. Then SLAM: build Basalt for aarch64 (cross-build in WSL against the Holo image, or on the
   headset with SteamVR stopped, `-j1`, plus swap), rebuild Monado with `XRT_FEATURE_SLAM`, feed
   `t_slam` (2 bottom + 2 top cameras, 1 kHz IMU) as `rift_s_tracker.c` does.
3. Path M stays possible but also needs Monado to give up libsyncboss while Meta's sensors HAL
   runs, so both paths converge on "one owner of SyncBoss". Path O now has the shorter road to a
   first open 6DoF head pose; Path M remains the only road to Meta-quality controller tracking.

## 0. Recommendation (original study)

| | Path M: Meta stack, native processes plus binder stubs | Path O: open source, Monado SLAM and constellation |
|---|---|---|
| Head 6DoF quality | Meta's production SLAM | Basalt; quality and CPU load on the SD835 unknown |
| Controllers 6DoF | Yes, Meta constellation | Needs an out-of-tree port (thaytan's Rift S code) plus RE of the controller radio stream |
| Hands | Yes (in trackingservice) | No |
| Main unknowns | Do the stubs satisfy every startup path? Does the power or TE gate stop the cameras? | Camera capture API (prototypes [I]), timestamp sync, Basalt performance |
| New code | One small bionic stub daemon, rc-to-systemd units, a libossdk client in the Monado driver | Frame grabber, Monado driver for SLAM and constellation, controller input decoding |
| Effort (rough) | 1 to 2 weeks to the first head pose | Months for head plus controllers |
| Proprietary blobs at runtime | Many (the whole tracking stack) | libsyncboss and libqcamera* only (the capture path) |

**Recommendation: do Path M first.** It is the only path that gives head, controllers and hands
at Meta quality in a reasonable time. Its system_server dependencies are narrow. trackingservice
needs only five Java-hosted binder services, and each is used through one or two transactions
that a generic stub can answer. There is no need to run Android's system_server or zygote.

**Keep Path O as the long-term open option.** Do its cheap first step, a native 4-camera frame
grabber, early: it is also the best debugging tool for Path M. The offline study made Path O much
more realistic than expected:
* The factory camera and IMU calibration is plain JSON in `/persist/calibration`. It has the same
  schema as the Rift S JSON that Monado's `rift_s` driver already parses [V].
* Camera capture goes through small C APIs (`libsyncboss` `syncboss_camera_*` and
  `libqcameraoculushal` `qcamera_*`) that we can call through libhybris [V for the exports, I for
  the prototypes].

---

## 1. Path M: minimal process set

### 1.1 Who needs what (binder names from xrefs of `getService`/`BinderClient` call sites, HIDL from imports)

| Process (run as) | Hosts | Binder clients it uses (on `/dev/binder`) | HIDL (hwbinder) | Blocking behaviour if a dependency is missing |
|---|---|---|---|---|
| `vendor.oculus.hardware.sensors@1.0-service` (system) | HIDL `ISensors 2.0`, `ICameraProvider`, `IControllerProvider`, `IImu`, `IMag`, `sensors_java IPowerstate` | none [V] | registers only | Needs hwservicemanager. Opens `/dev/syncboss*` and the cameras (libcamerahal → libqcamerahal → libqcameraoculushal → libqcameradriver). Reads `/persist/calibration/*.json`. Drops IMU samples without display TE. |
| `vendor.oculus.hardware.sensors@1.0-iad` | `IIad` | — | — | Must run: `IIad` is declared in the vendor VINTF manifest, so `getService` waits forever without it [V manifest, I wait]. |
| `cameramuxmodeservice` (system) | `cameramuxmodeservice` | none [V] | `ICameraProvider` | Self-contained. Reads `/system/etc/cameramuxmode/config.json`. |
| `calibration_svr` (system) | `HMDCalibration` | `permission` (only when a caller asks for calibration) [V] | sensors | Needs `/persist/calibration{,/online,/online.tmp}` to be writable. |
| `settingsserver` (system) | `PreferencesService` | `PreferencesAppInfoInquirer` (Java, lazy `ensureConnection`) [V] | — | Needs SQLite DBs under `/data/oculus/preferences`; fresh ones get default values. |
| `vrfocusserver` (**root**) | `vrfocus` | `activity`, `package_native`, `permission`, `vrfocushelper`, `OculusWindowManager`, all lazy, logs "Couldn't get ..." [V] | — | Not fatal. Each missing service costs the libbinder `getService` ~5 s retry on every lazy init [I], so stub them. The uid 0 focus bypass does not need them [V, tracking-ipc §2.3]. |
| `trackingservice` (system) | `tracking`, `TrackingService`, `HandTrackingService`, `TrackedObjectService`, `TrackingEnvironment`, `TrackingFidelityService`, `InputSettings`, `TrackingDataInjection` | **`permission`** (asserts when a client attaches) [V]; **`vrpowermanager`** (power state) [V]; **`appops`** [V]; `settingsproxy` (`getCurrentUserId`, user-switch listener) [V]; `OVRRemoteService` (controller status push) [V]; `power` (wake locks, libwakelock) [V]; `GatekeeperService` (feature flags) [V]; `notificationProxy` (OTA toasts) [V]; `cm_wifi` (pairing validation only) [V]; `cameramuxmodeservice`; `vrfocus` (via libossdk `createVrFocusManager`) [V] | `sensors_java IPowerstate`, all sensors interfaces through libvrsensors-hidlwrapper, `android.hardware.power@1.0 IPower` (libtrackingutils) [V] | `BinderClient<T>(name, timeout)` blocks on a future until the first connect attempt succeeds or times out [V], so the waits are bounded. **`IPower` is in the VINTF manifest**: run `android.hardware.power@1.3-service-libperfmgr` or expect a hang [I]. |
| system_server (Java) | `permission`, `appops`, `vrpowermanager`, `settingsproxy`, `OVRRemoteService`, `power`, `activity`, `package_native`, `GatekeeperService`, `notificationProxy`, `PreferencesAppInfoInquirer`, `OculusWindowManager`, `vrfocushelper` | | | **Replace with stubs (§1.3).** |

Already running natively today: servicemanager, hwservicemanager, vndservicemanager, the gralloc
allocator, configstore and the property area.

### 1.2 Stubs: what each must answer

All of them can live in **one bionic daemon** (`ovrstub`). It links `/system/lib64/libbinder.so`,
registers each name with `defaultServiceManager()->addService()`, and uses one generic `BBinder`
whose reply is `writeNoException()` followed by zeros. A zero reply is already right for most calls:

| Service | Interface descriptor | Calls that matter | Zero reply OK? | Override |
|---|---|---|---|---|
| `permission` | `android.os.IPermissionController` (hand-written, libbinder) | `getPackagesForUid` (code 3), `checkPermission` (1) | yes for 3 (empty list → trackingservice falls back to `/proc/<pid>/cmdline` [V]) | `checkPermission` → 1 (only for anchor/eye APIs) |
| `appops` | `com.android.internal.app.IAppOpsService` | `startOperation`/`finishOperation` | yes (`MODE_ALLOWED` = 0; the result is ignored anyway [V]) | — |
| **`vrpowermanager`** | `oculus.internal.power.IVrPowerManager` | `registerClient(IVrPowerManagerClient)` = **code 1**, `unregisterClient` = 2, `notifyDevice{AlmostIdle,Idle,NotIdle}` = 3/4/5, `acquire/releaseMountWakeLock(IBinder)` = 6/7 [V, `BpVrPowerManager`] | no | On `registerClient`, call the client binder with **code 1 `onStateChange(int)`** (descriptor `oculus.internal.power.IVrPowerManagerClient`) and the value for RUNNING. libsensorclientutils maps `PowerState = 3 - state` for states 1..3, with PowerState {0 SLEEP, 1 STANDBY, 2 RUNNING} [V], so RUNNING is **1** [V] (corrected 2026-10-11; first guessed 3). To simulate unmount, send 3 (SLEEP). |
| `settingsproxy` | `oculus.internal.ISettingsProxy` | `getCurrentUserId` → 0, `registerUserSwitchListener` | yes | — |
| `OVRRemoteService` | `oculus.internal.remote.IRemoteService` | status/powerstate callbacks, `setOtaFailed` | yes [I] | — |
| `power` | `android.os.IPowerManager` | `acquireWakeLock`/`releaseWakeLock` | yes | — |
| `GatekeeperService`, `notificationProxy`, `activity`, `package_native`, `vrfocushelper`, `OculusWindowManager`, `PreferencesAppInfoInquirer`, `cm_wifi` | various | queries | yes [I] | Watch logcat for asserts. |

Notes:
* AIDL transaction codes are `FIRST_CALL_TRANSACTION + index`; verify each against the `Bp*`
  proxy in the client library the same way as for `vrpowermanager`.
* Interface-token checking: Android 10 `Parcel::enforceInterface` is server-side, so the stub can
  ignore it.
* There is **no standalone or debug mode** that removes these dependencies [V]. The only
  properties in trackingservice and libsensorclientutils are controller-tuning knobs
  (`persist.ovr.tracking.*`), `persist.ovr.skipctrlfwupdate`, `persist.ovr.ignorectrlcalfail`,
  `persist.trackingservice.*` SLAM feature flags (libtrackingengines) and
  `persist.vendor.ovr.camera.raw_image_mode` (sensors HAL). The only command-line flags are
  `--json`/`--pretty` for dump. vrfocus permissive mode (`ro.debuggable` +
  `debug.ovr.vrfocus.permissive`) is unnecessary for a root client.

### 1.3 Why not run the real system_server headless

* system_server needs zygote and ART boot images; WindowManager/DisplayManager wait for
  SurfaceFlinger.
* SurfaceFlinger needs the HWC HAL (`composer@2.1-service.monterey`). That HAL would take MDSS
  away from Monado's `comp_window_mdp`.
* PackageManager wants Android's FBE-encrypted `/data`, which we cannot unlock natively (no
  vold/keymaster).

That is a full Android boot in a container, which is the B2 plan, with a display conflict on top.
The stub approach avoids all of it. If a stub turns out insufficient, fall back to the LXC container
with Android's own system_server and make SurfaceFlinger use a dummy display; that is costly.

### 1.4 Other runtime requirements

| Need | How, natively |
|---|---|
| `/persist` | Mount **sda8** (GPT label `private`; Android mounts it on `/persist`). sda2, labelled `persist`, holds only `sensors/` and `speccfg/` [V backup]. calibration_svr writes `online/`. Bind a writable copy or overlay, never the raw partition rw at first. The image needs journal recovery: mount with `ro,noload`, then copy. |
| `/data/oculus/preferences`, `/data/misc/tracking`, `/data/vendor/misc/sensors/controllercal` | Fresh dirs on Holo storage, bind-mounted. The Android ones are FBE-encrypted. Preferences start at defaults (`hand_tracking_enabled` false: set it with `oculuspreferences --setc`). |
| Display TE | `te_timestamp` is updated by a GPIO IRQ (`timesync_irq_handler` in syncboss_spi.c) [V]. The panels must be producing TE, which is true while `comp_window_mdp` presents. **When the panels are blanked (prox off), the IMU is dropped and tracking stalls** [I]. That is acceptable, since that is also when nobody is looking. |
| Proximity | The sensors HAL serves `IPowerstate` from `/dev/syncboss_powerstate0`. The kernel `miscfifo` supports several readers [V], so Monado can keep reading prox. |
| `/dev/syncboss*` ownership | The kernel counts streaming clients [V], but two libsyncboss instances sending commands at once is risky [I]. **With Path M, Monado must stop using libsyncboss directly** and take the head pose (and IMU-quality data) from libossdk. |
| Firmware updates | The sensors HAL and trackingservice can flash SyncBoss and controller firmware (`/vendor/firmware/{jedi,lcon,ruby}_archive.bin`). Same image as Android, so no update is expected [I]. Still put `persist.ovr.skipctrlfwupdate=1` in the property area. |
| Properties | Add the `persist.ovr.*` and `ro.*` keys trackingservice reads to `tools/mkproparea.py` input (empty is fine). |
| Client | Monado driver → libossdk via libhybris `android_dlopen` (same pattern as libsyncboss and gralloc). Alternatively, a bionic root helper exporting poses over shm. Run as uid 0 (focus bypass). Start the binder thread pool. `createHeadTracker(8)` etc. as in tracking-ipc §2.4. Avoid libossdk entry points that call `vendor.oculus.hardware.graphics.composer@1.1::IComposer::getService` (in the manifest, so it would block without HWC) [V import, I which calls]. |

### 1.5 Process start order (systemd units mirroring the rc files)

1. **Existing services:** servicemanager, hwservicemanager, vndservicemanager, allocator, configstore.
2. **`ovrstub`:** registers all the stubs from §1.2.
3. **HALs:** `power@1.3-service-libperfmgr`, the sensors HAL, and the IAD HAL.
4. **Native daemons:** settingsserver, calibration_svr, cameramuxmodeservice, and vrfocusserver (root).
5. **trackingservice:** run as uid/gid 1000, groups system/uhid/inet, with `SYS_NICE`.
6. **Client:** Monado (or `trackinginterface_cli`) as root.

Pin trackingservice to CPUs 0-3 if jitter shows up.

---

## 2. Path O: open-source pipeline

### 2.1 Camera hardware and kernel path [V]

* **4× OV7251**: 640×480, global shutter, monochrome. From `CameraCalibration[].SensorType` in
  `/persist/calibration/camera_calibration_v2.json`.
* **Device tree**: `arch/arm64/boot/dts/oculus/vs1-camera.dtsi`.
  * Nodes `oculus,camera@0..3` under `&cci`, with MCLK0-3 at 24 MHz and PWDN on GPIO 137-140.
  * CSIPHY 0/1/2/2 and CSID 0/1/2/3. Cameras 2 and 3 share CSIPHY 2.
  * CCI masters 0/0/1/1.
* **Kernel driver**: `drivers/staging/oculus/mcu/syncboss/syncboss_camera.c` (compatible
  `oculus,camera`) does **power only**: regulators, clocks, pinctrl. The cameras power up when
  userspace sends SyncBoss message **0x28 CAMERA_PROBE** and power down on **0x29 CAMERA_RELEASE**.
  The kernel snoops these in `syncboss_snoop_write_locked`.
* **Sensor programming and sync**: the **SyncBoss MCU** handles sensor registers, exposure/gain,
  frame rate, frame tagging and the controller-LED sync. libsyncboss exports
  `syncboss_camera_{probe,release,init,start_streaming,stop_streaming,set_frame_rate,set_bpp,set_exposure_gain,set_exposure_gain_tag,set_controller_exposure_gain_tag,set_frame_tag_mode,params,register_read,register_write,serial_num,temperature,decode_metadata,testpattern}`.
  Command IDs seen: init 0x2e, start 0x2c, stop 0x2d, frame rate 0x89 (also sets the controller
  LED period through `pulsar_mgr_set_led_period_us`), bpp 0x8c, tag mode 0x8d, params 0x4a.
* **Frame receive**: plain Qualcomm `camera_v2` (CONFIG_MSMB_CAMERA). The path is CSIPHY → CSID →
  ISPIF → VFE (msm_isp), with buffers in ION/gralloc and frames dequeued from the ISP stream.
  **Not plain V4L2 capture**: `/dev/videoN` is only the msm session node.
  `libqcameradriver.so` (62 KB, a "mini-driver"; no mm-qcamera-daemon) issues
  `VIDIOC_MSM_CSIPHY_IO_CFG`, `VIDIOC_MSM_CSID_IO_CFG`, `VIDIOC_MSM_ISPIF_CFG`,
  `VIDIOC_MSM_ISP_{REQUEST_STREAM,CFG_STREAM,REQUEST_BUF,ENQUEUE_BUF,...}` and media-controller
  enumeration (`/dev/media%d`).

### 2.2 Userspace capture stack (reusable through libhybris) [V exports, I prototypes]

```
sensors HAL CameraProvider ─ libcamerahal (CameraHalC_Init/Start/Stop/Deinit, CreateCameraHal)
                               └ libqcamerahal (C++ QCamera, GraphicBuffer-backed buffers)
                                    └ libqcameraoculushal  ← small C API, deps: liblog, libqcameradriver
                                         └ libqcameradriver (CSI/ISP ioctls)
      + libsyncboss syncboss_camera_* (power, sensor config, exposure, tags)
      + syncboss stream records: camera shutter events (process_camera_shutter[_v2])
```

`libqcameraoculushal` API, from the call sites in libqcamerahal [I]:

| Function | Shape |
|---|---|
| `qcamera_open` | `hal = qcamera_open(int mode)`; mode is 0 or 1 depending on the pixel format |
| `qcamera_num_sensors` | `qcamera_num_sensors(hal)` |
| `qcamera_get_sensor` | `s = qcamera_get_sensor(hal, idx)` |
| `qcamera_query_sensor_info` | `qcamera_query_sensor_info(s, &info)` |
| `qcamera_query_buffer_dimensions` | `qcamera_query_buffer_dimensions(fmt, 1, &w, &h)` |
| `qcamera_start_sensor` | `qcamera_start_sensor(s, &a, &b, nbufs, bufs, 1)` |
| `qcamera_dequeue` | `buf = qcamera_dequeue(s, timeout_ms=33)` |
| `qcamera_enqueue` | `qcamera_enqueue(s, buf)` |

Also exported: `qcamera_start_all_sensors` ("starting all sensors with I2C broadcast", the
synchronized start), `qcamera_stop_*`, `qcamera_get_fd` (pollable), `qcamera_read_temperature`.
`libqcameraoculushal` maps buffers itself via `/dev/ion`. libqcamerahal allocates through
gralloc, which already runs natively.

**So a glibc program can grab frames** from all four cameras, the same way `src/sbimu` reads the
IMU:
1. `syncboss_init`, `syncboss_camera_probe`, `syncboss_camera_init`.
2. Set frame rate, bpp and exposure.
3. `qcamera_open`, then start all sensors.
4. `syncboss_camera_start_streaming`.
5. Dequeue loop.

Remaining RE (offline, 1 to 3 days): the `info`/buffer structs and the `qcamera_start_sensor`
arguments, from `libqcamerahal` `QCamera::Initialize/StartCamera/StreamingThread` and
`libqcameraoculushal` `get_bufs`/`extract_sensor_info`; the exact syncboss camera call order,
from the sensors HAL `CameraProvider::setupCameras/setupStreamInternal`; and the shutter-record
and frame-metadata layouts (`syncboss_camera_decode_metadata`). The unknown ~30 Hz stream record
type 14 seen by sbimu is a likely candidate for camera shutter or vsync events [I].

Frame scheduling: the cameras interleave **HEADSET** (SLAM exposure) and **CONTROLLER** (short
exposure for LEDs) frames ("default" mux mode, `config.json`) [V]. The HAND type replaces
CONTROLLER in hand mode. Frame tags select per-type exposure/gain
(`set_exposure_gain_tag` / `set_controller_exposure_gain_tag`).

### 2.3 Calibration data on the device [V]

`/persist/calibration/` (sda8):

| File | Content |
|---|---|
| `camera_calibration_v2.json` | Factory calibration for the 4 cameras. `Id`, `SensorType`, `ImageSize`, `DeviceFromCamera` (4×4 row-major), `Projection{Model:"PinholeSymmetric", Coefficients:[f,cx,cy]}`, `Distortion{Model:"Fisheye62", Coefficients:[k1..k6,p1,p2]}`. |
| `camera_calibration.json` | Same data as a legacy flat array. |
| `imu_calibration.json` | `DeviceFromImu`; `Gyroscope{RectificationMatrix, Offset{ConstantOffset}}`; `Accelerometer{RectificationMatrix, Offset{OffsetAtZeroDegC, OffsetTemperatureCoefficient}}`. |
| `mag_calibration.json` | Magnetometer calibration. |
| `online/<id>` | Online-refined camera calibration, same v2 schema, `Source:"Online"`, `AlgorithmVersion:3`, dated 2026-08. |
| `display/{left,right}` | Display calibration. |

* **This is exactly the Rift S calibration schema** that Monado's `rift_s_firmware.c` parses
  (same key names) [V]. `rift_s_util.cpp` `rift_s_get_cam_calib` already fits KB4 to Fisheye62
  for Basalt [V].
* The gyro and accel rectification matrices are ≈ `[[0,-1,0],[-1,0,0],[0,0,-1]]` [V]. That is the
  `-y,-x,-z` axis remap we found by hand for the 3DoF driver, which is a good consistency check.
* Controller LED models are not on the headset. They come from each controller via
  `syncboss_input_get_calibration_data` (cached by the HAL in
  `/data/vendor/misc/sensors/controllercal/`). libtrackingengines decodes them with
  "Constellation format" or "DCP format" and uses the keys `ledModelPoints`, `ledModelNormals`,
  `LedPositions`, `ImuPosition` [V strings]. Expect the same "TrackedObject/ModelPoints" JSON as
  the Rift S Touch, since it is the same controller generation [I]. Dump it with
  `syncboss_input_tool --get-cal`.

Do not commit these files: they contain the device serial number.

### 2.4 Monado upstream status (main cfa6078, our base) [V]

| Piece | Status |
|---|---|
| SLAM (`t_tracker_slam.cpp`) | Merged. VIT interface: it dlopens `libbasalt.so` (`VIT_SYSTEM_LIBRARY_PATH`). N cameras (≥2, max 8; Rift S feeds 5, WMR up to 4). Distortion models KB4, RT8, WMR; **Fisheye62 must be refit to KB4** (Rift S does this). Frames must be L8, cam0 first, one shared timestamp per frameset, IMU and frames on the same monotonic-ns clock. Build flag `XRT_FEATURE_SLAM`. |
| Rift S template | `rift_s_tracker.c`: `rift_s_fill_slam_imu_calibration`, `rift_s_fill_slam_cameras_calibration` (`inv(DeviceFromImu)*DeviceFromCamera`), device→monotonic offset filter, `u_autoexpgain` for exposure. **Closest model for a `quest1` SLAM driver.** |
| Basalt on ARM | Basalt for Monado has aarch64 guides (RPi 4/5, Radxa). Tuning: `optical_flow_detection_grid_size=40`, `min_threshold=20`. No SD835 numbers; 2 to 4 cameras at 30 Hz look plausible [I]. |
| Constellation (`src/xrt/tracking/constellation`) | Merged 2026-02 to 2026-09 (blobwatch, correspondence search, P3P, RANSAC; needs Ceres, `XRT_MODULE_CONSTELLATION_TRACKING`). The only user is **outside-in**: Rift CV1 sensors and the PS VR2 Sense controllers. The API allows a moving mosaic origin, which fits inside-out use [I]. |
| Inside-out controller tracking | **Not in main.** It is in thaytan's fork, branch `dev-constellation-controller-tracking` (2026-07): Rift S and WMR controllers. Rift S glue: `rift_s_fill_constellation_calibration`, `rift_s_tracker_push_controller_frameset`, `rift_s_controller_get_led_model`. It uses an older API, so porting means rebasing onto main's tracker. |
| Quest drivers | None upstream; no community Quest 1 camera/SLAM stack found. |

### 2.5 Path O work items

1. Frame grabber (`src/qcam`): libhybris + libsyncboss + libqcameraoculushal. Output PGMs and
   timestamps. **Prerequisite for everything else.**
2. Timestamps: frames and IMU both in SyncBoss time [I]. Map to CLOCK_MONOTONIC with the Rift S
   style offset filter.
3. Monado `quest1` SLAM: load the `/persist` JSON (reuse the rift_s parser and KB4 fit). Push the
   HEADSET-tagged frames from 2 to 4 cameras plus the 1 kHz IMU into `t_slam`. Build Basalt for
   aarch64 on the headset.
4. Controllers:
   * RE the controller stream (`syncboss_input_start`, record types; `syncboss_input_tool --viz`
     shows the raw fields).
   * Load the LED model from `syncboss_input_get_calibration_data`.
   * Feed CONTROLLER-tagged frames to the constellation tracker, porting thaytan's Rift S glue.
   * Haptics: `syncboss_input_set_haptic`.
5. Hands: out of scope.

---

## 3. Ordered work plan

| # | Step | Where | Exit criterion |
|---|---|---|---|
| 1 | Baseline on stock Android (Magisk). See §4 A. | live | Reference poses, logs, controller LED blob saved |
| 2 | Write `ovrstub`: generic zero-reply BBinder plus overrides for `vrpowermanager`/`permission`; link the system libbinder. Cross-build in WSL with the NDK. | offline | Builds; `service list` shows the names on stock-like test |
| 3 | systemd units for the sensors HAL, IAD HAL, power HAL, settingsserver, calibration_svr, cameramuxmodeservice, vrfocusserver, trackingservice. `/persist` copy and `/data/*` dirs. Property additions. | offline | Units written (`device/holo-android-tracking.sh`) |
| 4 | Native bring-up, in order: sensors HAL alone, then the daemons, then trackingservice. Then `trackinginterface_cli getheadtrackingdata json`. See §4 B. | live | `valid:1`, PosTracked bit set |
| 5 | Monado `quest1` driver: replace libsyncboss 3DoF with libossdk head (v8) and controllers (v6, input, haptics). Keep the 3DoF fallback when trackingservice is absent. | offline+live | 6DoF in hello_xr, controllers in SteamVR |
| 6 | Hands (`hand_tracking_enabled`, Hands v6 → XR_EXT_hand_tracking). | later | |
| 7 | Path O step 1: RE the qcamera prototypes, then the frame grabber. Use it to validate camera power and exposure even under Path M (it must not run while the sensors HAL owns the cameras). | parallel | 4 synchronized PGMs |
| 8 | Path O SLAM prototype (Basalt, 2 cameras) if Path M proves unstable or as the open alternative. | later | |

---

## 4. First live experiments when the headset is back

**A. Stock Android (Magisk boot)**: the reference run, and safe.
1. `su -c 'trackinginterface_cli getheadtrackingdata json'` and
   `getcontrollertrackingdata json`: the baseline (tracking-ipc §8).
2. `service list > svc.txt; lshal > lshal.txt; ps -AZ > ps.txt`: the exact service set on a
   working system.
3. `su -c 'setprop ctl.restart trackingservice'; logcat -b all -d | grep -iE 'tracking|BinderClient|getService|Waiting'`:
   which services trackingservice waits for, and in what order.
4. `su -c 'syncboss_consumers_ctl stop; syncboss_input_tool --get-cal; syncboss_input_tool --get-props; syncboss_consumers_ctl start'`,
   with both controllers awake. Save the LED-model blob (it decides the Path O controller
   feasibility).
5. `su -c 'cat /sys/bus/spi/devices/spi12.0/control/te_timestamp'` twice, 100 ms apart. Then
   repeat with the screen off. This tells us whether TE stops when the panel is blanked.
6. `su -c 'getprop | grep -iE "ovr|tracking|syncboss"'`: properties to copy into
   `mkproparea.py`.

**B. Native Holo**: one step at a time, and stop at the first hang.
1. While `monado.service` presents, read `te_timestamp` twice and check it advances every ~14 ms.
2. Stop monado (it frees libsyncboss). Start the sensors HAL as `system` with `/persist` (sda8
   `ro,noload`, or a copy) mounted. Check `lshal` lists the ICameraProvider/IImu/IPowerstate
   instances, and look in `dmesg` for "Turning on cameras" once a client asks for frames.
3. Start `ovrstub`, then IAD and power HALs, settingsserver, calibration_svr,
   cameramuxmodeservice, vrfocusserver, trackingservice, with fakelogd capturing into the journal.
   Grep for `assert`, `Waiting for service`, `could not connect`.
4. Run `trackinginterface_cli getheadtrackingdata json` as root, with monado restarted so TE runs.
   If `valid` stays 0, dump the vrpowermanager client state (`dumpsys tracking`) and try the other
   `onStateChange` value.
5. Only after B4 works: point Monado at libossdk.

**Safety:**
* Never write sda8 directly. Use `ro,noload` or a copy.
* Keep `persist.ovr.skipctrlfwupdate=1`.
* Never run two libsyncboss users at once (the Monado quest1 driver plus the sensors HAL).
* Blank the panels after display tests.

---

## 5. Evidence index

* Kernel:
  * `drivers/staging/oculus/mcu/syncboss/syncboss_camera.c` (power, `enable_cameras`)
  * `syncboss_spi.c:113-114,816-826` (probe/release snoop) and `:2023-2030` (TE IRQ)
  * `syncboss_sysfs.c:511` (`te_timestamp`)
  * `arch/arm64/boot/dts/oculus/vs1-camera.dtsi`
  * `drivers/media/platform/msm/camera_v2/*`
  * Config: `CONFIG_MSMB_CAMERA=y`, `CONFIG_SYNCBOSS_CAMERA_CONTROL=y`
* Camera libs (`system/vendor/lib64`): `libqcameradriver.so`, `libqcameraoculushal.so`,
  `libqcamerahal.so` (`QCamera::Initialize` 0x5eb0, `EnableCamera` 0x62ec, `StartCamera` 0x661c,
  `StreamingThread` 0x6a24, `QCameraHal::Initialize` 0x82e0), `libcamerahal.so`. libsyncboss
  camera functions are at 0x5888-0x66bc.
* Services:
  * xrefs via `scratchpad/t6/xsvc.py` (string → enclosing function → following calls).
  * `etc/selinux/plat_service_contexts`; `vendor/etc/vintf/manifest*.xml`.
  * `libsensorclientutils.so`: `BpVrPowerManager::*` codes 1-7, `StatusCallback::onStateChange` 0x1a1f4.
  * `vrfocusserver` `ConnectionManager::init*` (0xddb0-0xe5fc).
  * trackingservice: `(anonymous)::getService` 0x1208c8 (settingsproxy),
    `BinderClient<IPermissionController>` 0xe2eb0, `BinderClient<IRemoteService>` 0xb5a38.
* Calibration: `/persist/calibration/*` extracted with `debugfs` from the sda8 image
  (`~/q1/re/parts/cal/`, not in git).
* Monado: `~/src/monado` (main cfa6078; thaytan branches under `refs/remotes/thaytan/*`),
  `~/src/basalt`.


## Notes moved from the to-do list (2026-11-08): Tracking

History of measurements, fixes and open points as they were written in docs/todo.md (the to-do list until
2026-12-15; the open work is in the GitHub issues since).

- When the headset loses tracking it jumped to the floor (user, 2026-11-05). Since 2026-11-07 driver_quest1 keeps the
  last tracked position while Monado reports none (rotation from the IMU, neck model), checked with a simulated loss;
  when tracking comes back, a controller the cameras have not seen again shows as searching (connected, buttons
  working, not drawn) until its first tracked position. To confirm in the headset with a real loss (user).
- Spatial anchors work very badly (user, 2026-11-05 night): after a tracking loss the headset has a hard
  time finding where it was (relocalizing in the persisted map; q1anchord, /run/q1track/frame-state).
  2026-11-07: the saved map had been deleted by the engine (corrupted entries) and q1anchord kept "anchor" mode for
  good; a tracking loss also re-anchored the room on the head twice. Fixed (docs/boundary.md: map copy and restore,
  lost-map detection, no "anchor" once found). The playspace must be set up again once (the old map is gone). To
  confirm worn: reboot, walk around, lose tracking (cover the cameras) and see the room come back in place (user).

## 2026-11-21: Meta's tracking stops: dark blue instead of a spinning view

What the user saw: when `trackingservice` froze or crashed, the whole view spun round and round ("like a
beyblade"). Why: q1trackd asks libossdk for the head at the present time, 500 times a second; with trackingservice
stopped, libossdk keeps predicting its last sample to that time with the last angular velocity, so each pose is
turned further than the one before. A stopped q1trackd does the same through Monado's own prediction past its
newest pose.

The fix (`src/monado/quest1-monado.patch`):

- `drivers/quest1` (meta mode): the newest head sample's time (`sample_ns`) is followed. Its age is normally 4 ms
  (p99 4.8, max 5.8, measured in the shared memory); a pose predicted from a sample over 100 ms old
  (`Q1_META_STALE_MS`) is dropped, and after 100 ms without a new sample (q1trackd or trackingservice stopped) the
  head pose holds still: the last pose, no velocity, not marked tracked. It logs "Meta tracking stopped" and "is
  back after N ms".
- `compositor/main/comp_window_mdp.c`: while the head pose is not tracked, every commit to the panels is a solid
  fill of the display controller (`MDP_LAYER_SOLID_FILL`, `MDP_LOST_COLOR` dark blue; no buffer, no GPU work), for
  vrcompositor's frames (the direct path, which commits at once when the state changes, with or without a new frame)
  and Monado's own. The frames go on being acknowledged, so vrcompositor keeps running; the next frame after the
  tracking is back is shown at once.

Checked on the headset (2026-11-21, panels on, not worn): q1trackd stopped for 3 s (`SIGSTOP`), then trackingservice
stopped for 3 s: both detected in 100 ms, the panels' commit to dark blue accepted, SteamVR's head pose still within
0.06 deg during the stop (it used to spin), back at once after. After trackingservice resumed, libossdk gave one wild
pose (87 deg) for a moment while it settled, and SyncBoss logged 9 rejected SPI transactions: effects of stopping it
by hand. Left to see worn: the colour itself (Meta's own is close to it).

## Notes moved from the to-do list (2026-12-05)

The entries of docs/todo.md for this area as they stood on 2026-12-05, kept here for their history; what was
left moved to the GitHub issues on 2026-12-15.

- Tracking freezes worn (user, 2026-11-30, in Beat Saber over Steam Link VR: "the tracking service died and
  restarted", with the dark blue): trackingservice did not exit (no restart, no core). The sensors HAL's
  `SBEventHandler` (FIFO 51) takes 1-670 ms on an IMU packet ("Long processing time detected for streaming packet
  type 143"), the kernel's SyncBoss FIFO fills ("miscfifo syncboss_stream0 ... is full"), IMU samples are lost, and
  the tracker drops into a big search; two of them (456 and 672 ms) froze the head for good ("Meta tracking
  stopped" in Monado). Every 5-15 s while worn (96 from 20:30 to 20:40), none on the table, none in the worn logs of
  2026-11-17: new since. Not the starvation of normal threads on CPUs 0-3 (FIFO 47 spinners on all four for 3 s: no
  overrun, the thread waited in poll). The Wi-Fi's interrupts left CPU 0 the same evening (docs/streaming.md
  "Stalls of 1-3 s worn"): see whether these stop with it. `/root/imucatch.sh` (headset only, not kept) logs the HAL's
  and trackingservice's threads that are not asleep at each overrun, to `/userdata/q1-longrun/imu`.

- Meta's tracking in standby (user, 2026-11-29: running all the time is fine, it only has to stop in standby).
  Steam's sleep (quest1-standby, ovrstub's SLEEP) stops the cameras: trackingservice 137 % of a core -> 46 %, back to
  152 % and valid head samples after the wake (measured 2026-11-29, 20 s and 35 s standbys). What keeps running is
  the controllers: CtrlTracking 31 %, IOTmotion 19 %, and they stay connected (user). On Android the Java services
  (OVRRemoteService and co., stubbed by ovrstub) sleep them through the sensors HAL; the HAL's IControllerProvider
  has getManagementClient() (libsyncboss's syncboss_input_sleep/_wake write controller register 0x06: not pairing,
  not firmware). Next: find the management client's sleep call and make ovrstub or quest1-standby use it.
- Controllers, more tests (user, 2026-11-12): one woken up late (battery out and in while Meta's stack starts) must
  still connect (docs/tracking-6dof.md); after a real tracking loss the headset keeps its last position and the
  controllers come back.
- Sometimes, as the headset is put on, the floor's direction seems uncertain and is seen to adjust (user,
  2026-11-12; not remembered from Meta's OS). To investigate: gravity/orientation at the first poses after wake,
  and whether the room's floor comes from the relocalization above.
- Dark blue while Meta's tracking is stopped (done 2026-11-21, docs/tracking-6dof.md): to see worn, the colour
  against Meta's own, and whether a fade back to the scene is wanted (it comes back at once today).

## 2026-12-15: worn checks

The user, worn, with a Steam Link VR stream over Wi-Fi:
- A controller woken up minutes after SteamVR started connects. After a tracking loss the controller holds its last
  pose instead of jumping (issue #19 closed).
- The tracker did not stop in the session: the SyncBoss FIFO overflows of 2026-11-30 (section above) were not seen
  again since the Wi-Fi interrupts moved off CPU 0 (issue #11 closed).

## 2026-12-16: one 0.2 s freeze of the tracking (issue #106)

User, worn, a stream with the room view and a spectator session: the tracking froze once as the dashboard opened. Meta's
sensor HAL logged one packet that took 212.9 ms to process, the only one over 15 ms since boot; 207 IMU samples and 7 to
8 camera frames were lost. Cause not known. The load is suspected (user); the layer's pipeline cache was written 0.1 ms
before, but 40 such writes on a quiet headset gave no gap over 30 ms. Not seen again in 45 minutes of the same states
on the table. `tools/headset-dev/stallcatch.py` records who was blocked when it happens again.

## 2026-12-18: the cameras' mains frequency (issue #104)

**What.** Lamps on 50 Hz mains flicker at 100 Hz. The tracking cameras ran at 30 frames a second in every country,
and at that rate a 100 Hz flicker shows as a 10 Hz pulse of the picture's brightness: in the room view, and in what the
tracking sees. Measured on the table in the evening under the room's lamps (mean brightness of each frame, 12 s, numbers
only): a 10 Hz part of 1.2 for a mean level of 82 (bottom-left camera), 50 times the other frequencies (0.025). At 50 Hz
the cameras run at 25 frames a second, which is in step with a 100 Hz flicker: the 10 Hz part fell to 0.015-0.02, the
noise. The exposure (7-7.6 ms) and the gain did not change.

**How Meta's stack takes it** (read in trackingservice and libossdk, this system build). trackingservice reads the
Oculus preference `electric_grid_line_frequency`. When that is not 50 or 60, it reads
`detected_electric_grid_line_frequency`, and without either it takes 60. It reads them through libossdk's
`createSettingsManager`, which wraps `createPreferencesManager`, so the settingsserver store we already run. It listens
to both keys and passes the choice on to the sensors side. libsyncboss logs a "shutter framerate" of 50hz or 60hz. On
this headset the store held -1 and a detected 60, written by nobody we know of; on Android a Meta service sets the
detected value. The new value reaches trackingservice at once, but the cameras take it only when their stream starts:
after a restart of the stack, or a SLEEP then RUNNING from ovrstub's vrpowermanager. A 0.5 s SLEEP was enough, and
Monado saw no tracking loss. Coming back from SLEEP to STANDBY alone leaves the cameras off, the same as at the stack's
start (meta_up's replay), so the way back goes through RUNNING.

**The fix.**
- A setting on SteamVR's "Oculus Quest" page, "Mains frequency (tracking cameras)": Auto, 50 Hz or 60 Hz
  (`driver_quest1/mainsFrequency`, 0/50/60).
- The driver writes it to `/tmp/quest1-mains`. `q1-mains.path` runs `device/q1-mains.py`, which sets the two
  preferences with Meta's own `oculuspreferences`. Auto takes the time zone's country (zone.tab; the Steam setup asks
  for the time zone). It writes `detected_...` and leaves `electric_...` at -1, as Meta's split between detected and
  chosen. Japan is split between 50 and 60 and Auto picks Tokyo's 50; an unknown zone gives 60, as trackingservice does.
- When the frequency the cameras get changes, q1-mains asks ovrstub for a camera restart (SIGWINCH): SLEEP, RUNNING
  1-2 s later, then STANDBY if that is where it was. A power signal in the meantime (a standby starting) cancels the
  way back.

**Checked on the headset** (panels on at brightness 2, on the table, 2026-12-18):
- SteamVR's start wrote "auto", and q1-mains set 50 Hz from the headset's time zone (a 50 Hz country).
- The cameras ran at 25.00 frames a second with the 10 Hz part at 0.015. Back to 60 through the file: 30 frames a
  second and the pulse again (0.6-1.2, depending on the lamps).
- Head tracking stayed valid through every switch, at 5000 samples in 10 s, all position-tracked once settled.
- `tests/test_mains.py` covers the time zone mapping, the preferences written and when the cameras are restarted.

**Not checked yet.** The controllers at 25 frames a second (they slept on the table), the head tracking worn, and the
select control on the settings page.

## 2026-12-18: the telemetry HAL spun after an ovrstub restart (issue #26)

After ovrstub restarted under it, Meta's telemetry HAL (`vendor.oculus.hardware.telemetry@1.0-service`) kept its
`TelemetrySubCtx` thread running at 91 % of a core for good; every other unit of the stack stayed at 0 %. Seen
2026-11-11, and again on 2026-12-18 after two ovrstub updates. Its unit is now `PartOf=android-ovrstub.service`, as on
Android, where the HALs restart with system_server. Checked on the headset: ovrstub stopped and the stack started
again (`holo-android-tracking restart`): the HAL got a new process at 0 %, with the head tracked and the cameras
running.

## 2026-12-18: overlap tracking services at boot (#127)

The boot script waited for three batches of services. systemctl already started the names
within each batch concurrently. The remaining barriers delayed the runtime broker until after
the sensor HAL and held setup behind the entire modem core.

Submit one blocking transaction. Keep the HAL as the sole SyncBoss owner, order its clients
after it, and make trackingservice wait for adsprpcd. Queue setup after modem preparation.
Each Android service still waits for the binder managers. Propagate a failed Meta start
from the boot wrapper while continuing to skip this path outside Meta mode.

In the first RAM boot with one transaction the broker and sensor HAL started at 8.671 and
8.678 s. Setup still started at 6.222 s and tracking-boot finished at 11.090 s. With the earlier
wrapper, setup started at 5.014 s while modem core ran from 4.932 to 7.025 s. Tracking-boot
finished at 9.930 s. The wrapper's duration alone went from 4.917 to 4.981 s because it began
earlier. The sensor HAL, broker, tracking service, hand and anchor bridges ran. The pose-valid
flag was set. No motion data was recorded. This does not measure first valid pose time.

## 2026-12-19 Tracking service CPU placement during startup (#127)

On the running headset the last boot's tracking transaction ran from 5.009 to
8.832 s. Setup started at 5.919 s and finished at 6.281 s. The sensors HAL
started its main process at 7.068 s and became active at 7.410 s. The broker
took 6.828 to 7.432 s for that same interval. Each was running a global
`q1-cpuset quick` in ExecStartPost alongside the other starting services.

The generated units now pass their service name with systemd's %n. The helper
reads that unit's cgroup.procs, skips itself and applies the existing placement
policy to each process and its threads. The pose and anchor bridges stay on
CPUs 4-7. Ovrstub and q1handsd still do global passes to cover the modem,
interrupts and Steam. The timer, old units and missing cgroup paths keep the
global scan. The Meta transaction still blocks before Monado. Host tests
inject a failed start and check that it reaches the caller in Meta mode
and that IMU mode skips the transaction.

The running headset's HAL and pose bridge were active. Two checks 200 ms apart
found a valid head flag and a publication less than a second old. No service
was changed or restarted. See [performance.md](performance.md) for the
read-only comparison. First valid pose and cold-start timing need repeat boots.

## 2026-12-22: a trackingservice that starts again by itself gets its position back

trackingservice powers the cameras on only when ovrstub's vrpowermanager tells it RUNNING. At the boot it is told so, and
STANDBY a second later. One that systemd started again later was told STANDBY alone: the head kept its rotation and lost
its position (status 85 instead of 8f) until the next sleep or restart of the stack. Reproduced with
`systemctl restart android-trackingservice`.

It can happen without a crash: woken by the power button and left on the table, the headset has its panels off, so the
cameras have no frame sync and never start; trackingservice's own watchdog then ends it 16 s later ("power_state_transition
appears stuck. Going down to recover.", seen once).

ovrstub now says RUNNING, then STANDBY, to every client that comes (`src/ovrstub/ovr_power.h`, `test_ovr_power.c`). While
Monado's `/tmp/quest1-panels-off` is there RUNNING is owed instead, or the watchdog would end trackingservice again and
again: it is given within a second of the panels coming on. Checked on the headset: trackingservice restarted with the
panels off, then the panels switched on (bench mode): position tracked. Restarted with the panels on: tracked within 9 s.
No crash. Not tried: the wake by the button itself, with the headset put on more than 16 s later.

## 2026-12-24: where the tracking's CPU time goes

One state: the headset lying still in the evening, panels lit, SteamVR at 104 Hz, controllers asleep, cameras on 50 Hz mains (25 HEADSET and
25 CONTROLLER frame sets a second). The engine's map was in trouble (1510 "map tracking did not run" in a minute), so worn it may cost
less or be split differently. trackingservice took 972-975 ms of CPU a second, the sensors HAL 160, the SyncBoss SPI thread 126.

| Thread | ms a second | What (`perf`, functions named by the engine's own class names) |
| --- | --- | --- |
| IOTcam | 600 | 22.5 % the solver's matrix rotations, 9.7 % `LineSearchViper` (patches compared on the CPU), 4.5 % the pictures' gamma, 3.9 % memcpy, the rest in many small functions |
| IOTmotion | 147 | one wake per IMU sample, ~950 a second |
| CtrllrCam | 109 | about half the search for bright spots, with every controller asleep |
| ExposureControl | 42 | about half of it memcpy |
| BoltWorkerThread | 37 | the DSP's calls: 75 a second |
| Tracking1, CtrlTracking, Mapper | 17, 10, 8 | |

- **No fall back from the DSP was found.** The engine takes the DSP by default, no test of the SoC in the way, and the DSP's patch matcher
  (`PatchMatchingFused_Dsp`) is seen running. `LineSearchViper` is a NEON class; the DSP has a line search too, but no call to it was found.
- 0.38 instructions a cycle: it waits for memory. The solver and the comparisons are NEON already.
- **The allocator** gives memory back at once (bionic's jemalloc, decay 0): 429 `madvise` and ~2850 page faults a second. `mallopt(M_DECAY_TIME, 1)`
  would keep it for a second (under qemu, a made-up load: 23541 `madvise` -> 195, +5 MB; not measured on the headset). Not done: freed
  memory would come back with its old contents more often, in a program that is not ours.
- **The cameras' pictures copied only when somebody takes them** (branch perf/meta-tracking, 14e8aa9), measured on 2026-12-25 with a better map, six runs of
  30 s in turn on one boot: 21.7 sets copied a second -> 3.8, trackingservice 561 -> 547 ms of CPU a second, and the poses the same (6DoF 100 %,
  490 a second, 4.2 ms old, 0.06 mm of noise in both). Not taken: 1.4 % of a core, for a room view whose first picture would come some 7 ms later.
- Left alone, being the times at which samples arrive: the HAL's ~1160 polls a second and the SPI thread.
