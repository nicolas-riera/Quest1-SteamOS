# Pairing Touch controllers from Steam's "Add controllers" page

Status 2026-12-18: the real pairing step exists (`q1-pair-hal`, src/q1pairing/q1pairhal.c, issue #58): it lists, pairs and
unpairs through the sensors HAL over hwbinder. Listing is checked on the headset; the pairing call itself waits for a test with
the user holding a controller in pairing mode. The real backend still needs `/etc/quest1/pairing-real`.
[V] = verified on the headset or in disassembly, [I] = inferred.

## How Steam's page works on a Steam Frame [V]
* Settings > Controller > "Add a new controller" opens the Frame variant of the page when the client has the Frame identity
  (`ON_FRAME`, docs/frame-mode.md): searching text, two controller SVGs, and at the bottom the string
  `Settings_Controller_Frame_Pairing_Desc` ("Press and hold the System and Menu buttons until the LED flashes white..."),
  plus Identify / Forget / Forget All / Disconnect All.
* The page sends `start_pairing {timeout_seconds: 30}` when it opens and `stop_pairing` when it closes. The transport is
  neither BlueZ nor steamos-manager: steamui's JS talks to vrserver's web socket (protobuf `CSteamVR_ControllerPairing_Request`,
  state in `CSteamVR_ControllerPairing_State_Message`).
* vrserver forwards each request as JSON `{"type": ...}` to the driver mailbox `frame_controller_pairing`. Types:
  `update_pairing_state`, `start_pairing` (+`timeout_seconds`), `stop_pairing`, `identify_controller`, `disconnect_controller`
  (+`serial_number`), `disconnect_all_controllers`, `unpair_controller` (+`serial_number`), `unpair_all_controllers`,
  `unpair_disconnected_controllers`.
* The driver answers in vrserver's mailbox `web_steam_mailbox`:
  `{"type":"pairing_state","num_controller_slots":2,"is_pairing":b,"connected_controllers":[{"serial_number","role":"left"|"right"}],"paired_controllers":[{"serial_number"}]}`.
* On a Frame, Valve's frame_controller driver serves this; here that driver has no binary, so nobody did. Other controller types
  (BlueZ pads) use the generic Bluetooth page and already work.

## Our backend: src/q1pairing/q1pairing.cpp
A small arm64 program using vrclient's `IVRMailbox_001` (same as src/camtap/vrmailbox). It registers `frame_controller_pairing`,
answers state requests, and keeps the pairing action behind `class Backend` (the only code that can change pairing).
New controller types: add a Backend (or extend the `scan` / `pair` / `unpair` helper protocol) and their entries to the state.
* Default backend is dry run: it only logs "would ...". `QUEST1_PAIR_SIM=1` fakes a controller 4 s after start_pairing.
* The real backend is used only if `/etc/quest1/pairing-real` exists (and `QUEST1_PAIR_DRYRUN` is not 1). It runs
  `/usr/local/libexec/q1-pair-hal scan | pair <hex id> | unpair <hex id>` (QUEST1_PAIR_CMD overrides), see "q1-pair-hal" below.
* It never loads libsyncboss. Controller list comes from `/run/q1track/controllers` (read only). Serials are the driver's
  `QUEST1-Touch-Left/Right`.
* Must run as the `steamos` user: as root, VR_Init fails with Init_Internal (124) on SteamVR 2.19.3 [V].
* Build: `src/q1pairing/build.sh` (WSL). Not yet started by any unit: for now run by hand (see tests).

## How Meta pairs [V from symbols and strings, call order I]
* Android: `OVRRemoteService::scanAndPairDevice/Secure/ById/Filtered(type, timeout, ...)`, `unpairDevice`, `getPairedDeviceStatus`,
  `verifyControllersConnectable` (permission com.oculus.permission.MODIFY_CONTROLLER_STATUS). `pairing_ctl start [-l id] [-r id] [-t s] [-a]`
  and `unpair` use it (default timeout 5 s per controller, `-a` pairs any controller, message "Timed Out (please check controller is in pairing mode)").
* The sensors HAL (`vendor.oculus.hardware.sensors@1.0-service`) implements `IControllerManagementClient`:
  `getAdvertisingControllers()` -> `syncboss_input_enumerate_advertising_devices`, `pairController(addr)` -> `syncboss_input_pair(h, id)`
  (HAL code 0x5c120: stops nothing itself, logs "Failed to pair device, ret: %d", ret -110 = timeout), `unpairController`. Secure pairing
  is "not supported" in the HAL. `syncboss_input_pair` is refused while input is started (beacon mode), so a real implementation has to
  stop input first (the HAL stops it itself in its own flow [I]).
* Controller button combo (Meta's public docs, not from the binaries): right controller hold Oculus + B, left hold Menu + Y until the LED blinks.
  Quest 1 Touch controllers are not the Frame's: this differs from the Frame's "System + Menu" text.
* Real path to implement (next step): drive IControllerManagementClient through the already running sensors HAL via hwbinder
  from a bionic helper (like q1trackd), so libsyncboss is not opened a second time. Do this only with the user present.

## Hint text and pictograms (no supported hook found)
* The Frame text is `Settings_Controller_Frame_Pairing_Desc` in steamui's string table and the controller drawings are inline SVG in
  `sp.js` (both Valve files, checked by Steam's file verification).
* `config/uioverrides` (the folder steam-q1 uses for the startup movies) only takes `webm;jpg;jpeg` (steamui.so [V]): not text or SVG.
* SteamVR's `/opt/steamvr/drivers/frame_controller/resources/icons/` (svg/png/gif) belong to SteamVR's own UI, not this page.
* Remaining options, none done: (a) patch `steamui_english-json.js` at install time (Steam may revert it when it verifies);
  (b) a CDP injector on Steam's CEF port that rewrites the string and the SVG at run time (touches no file; needs the debug port
  enabled, today a test-only `.cef-enable-remote-debugging`). The Touch text to show: right controller hold Oculus + B, left hold Menu + Y.

## Install (2026-11-17)
`device/holo-pairing.sh install` (wired into device/install-image.sh; tools/build-native.sh builds `/usr/local/bin/q1-pairing`):
`q1-pairing.service` as steamos after SteamVR (that fixes VR_Init 124), `/run/q1pairing` for Identify requests, `/usr/local/libexec/q1-pair-hal`
(built by tools/build-native.sh; a stub that exited 3 until 2026-12-18). Identify: q1-pairing writes `left`/`right` into `/run/q1pairing/identify`; `Quest1Controllers::PollRequests`
(driver, called from RunFrame) buzzes that controller 0.4 s. Compiles; not deployed (needs a driver install + SteamVR restart).
Disconnect is logged only (needs the sensors HAL).

## q1-pair-hal: the pairing step (2026-12-18, issue #58)
`src/q1pairing/q1pairhal.c`, plain C on glibc: it opens `/dev/hwbinder` itself (in the host's namespace, mode 666, no SELinux), so
it needs no libhwbinder, no bionic and never opens libsyncboss. The parcels are in `q1hidl.h` (unit test `test_q1hidl.c`).
* Calls [V, transaction codes from the `BpHw*` proxies in `/system/lib64/vendor.oculus.hardware.sensors@1.0.so`]:
  hwservicemanager `get("vendor.oculus.hardware.sensors@1.0::IControllerProvider", "default")` (code 1), then on the provider
  `getPairedControllers` (1) and `getManagementClient` (7), and on `IControllerManagementClient` `getAdvertisingControllers` (2),
  `pairController(ControllerAddr)` (5) and `unpairController` (6), both returning a uint32 (0 = done). `enterDMM` (3) / `exitDMM` (4) /
  `updateFirmware` (7) are for the controller's firmware: never called. Pairing does not need them: the HAL's own pairing path only
  stops and restarts input around `syncboss_input_pair`.
* Element sizes [V]: `ControllerAddr` 8 bytes (one u64), `AdvertisingControllerInfo` 48, `PairedControllerInfo` 448. The address is
  at offset 8 in both: checked for the paired records against `/run/q1track/controllers`; for the advertising ones from the service
  code that fills them (`syncboss_input_enumerate_advertising_devices`: +0 type, +8 address, +16 name, +40 valid-field mask), to check
  with `scan --raw` once a controller is in pairing mode.
* An empty vector comes back as its header alone, with no elements buffer (a scan with nothing in pairing mode) [V].
* Checked on the headset (2026-12-18, SteamVR 2.19.3): `paired` lists the two Touch controllers with the ids q1trackd has, `scan`
  answers an empty list in ~0.3 s, both controllers stay connected. Through Steam's flow: q1pairing in real mode with `pair`/`unpair`
  replaced by a logging wrapper (test only) and `start_pairing` sent to its mailbox: a scan every 2 s through the real HAL, stopped at
  the timeout; `unpair_controller` reached the wrapper with the id of the right controller.
* Not yet checked, needs the user: `pairController` on a controller held in pairing mode (right: Oculus + B, left: Menu + Y), first by
  hand (`scan --raw`, then `pair <id>`), then from Steam's page; then the real backend can become the default.

## Dry-run tests done (2026-11-17, SteamVR 2.19.3)
`QUEST1_PAIR_DRYRUN=1 QUEST1_PAIR_SIM=1 q1pairing` as steamos + `vrmailbox frame_controller_pairing '{"type":...}'`: start_pairing/stop_pairing/
unpair_all/identify handled, state messages sent to `web_steam_mailbox` with no "malformed mailbox" in vrserver.txt, DRY RUN lines only.
Not tested: Steam's page itself (needs the user's Steam UI).

## Live test, main session with the user
1. Copy `q1pairing` to the headset, run as steamos with `QUEST1_PAIR_DRYRUN=1 QUEST1_PAIR_SIM=1`, open Steam Settings > Controllers >
   Add a new controller (SteamVR must be running, Frame identity): expect "Searching..." and the simulated controller after 4 s.
2. Check /tmp log shows `request: start_pairing` on page open and `stop_pairing` on leaving. Only then consider the real helper.
