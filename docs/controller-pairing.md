# Pairing Touch controllers from Steam's "Add controllers" page

Status 2026-12-18 (issue #58, done): Steam's page pairs Touch controllers. `q1-pair-hal` (src/q1pairing/q1pairhal.c) pairs through
the sensors HAL over hwbinder, and q1pairing calls it in short bursts (src/q1pairing/q1pair_trigger.h). Checked with the user:
a controller held in pairing mode is paired from the page (below, "Bursts"). The real backend is the default.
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
* The backend is the real one (since 2026-12-18; until then a file `/etc/quest1/pairing-real` turned it on). It runs
  `/usr/local/libexec/q1-pair-hal watch <s>` for a burst and `unpair <hex id>` (QUEST1_PAIR_CMD overrides), see below.
* `QUEST1_PAIR_DRYRUN=1` gives the dry run: it only logs "would ...". `QUEST1_PAIR_SIM=1` then fakes a controller 4 s after
  start_pairing.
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
* `pairController` by hand, with the user holding the right controller's Oculus + B [V 2026-12-18]: `scan --raw` showed it (address at
  offset 8 equal to its paired id: the advertising layout above holds), `pair <id>` answered 0, and the controller was back 2 s later.

## Bursts: holding the HAL's management client stops the controllers (2026-12-18)
While a management client is held, the HAL stops both controllers' input (its log: "MANAGEMENT_FORCE_STREAMING: Not enabled"), and
reports it only when the client goes. Disposing of the client (`IDisposable::dispose`, code 1, with IDisposable's descriptor) gives
input back in ~1 s; a client released without it is logged as "leak of disposable HIDL object" [V]. Measured with a test build:
`getPairedControllers` alone changes nothing; a held client with 4 scans 2 s apart shows no state change until it goes, then a drop
and a reconnection in ~1 s. `MANAGEMENT_FORCE_STREAMING` is one of the HAL's internal resources a client could enable to keep input
during management; how to enable it was not found.
What was tried with Steam's page, which stays open as long as the user likes and starts a new 30 s window each time one ends:
1. a new helper per scan, every 2 s: both controllers vanished and came back every 2 s;
2. one helper holding the client for the whole window: both controllers off as long as the page was open (no way to leave it);
3. now: short bursts (`q1-pair-hal watch 12`: look every 0.5 s, pair the first controller found, dispose; at most 12 s), started
   by `PairTrigger` (q1pair_trigger.h, unit test test_pair_trigger.cpp) when (a) the user opens the page (not Steam's own new
   windows) while a controller is missing (a paired one disconnected, or a free slot), or (b) a paired controller drops in the last
   60 s while the page is open (holding its pairing buttons makes it leave the headset), even if the drop came between two windows.
   The drops a burst causes itself start nothing (none during it, nor for 5 s after). During a burst the page is told that no
   controller is connected, which is the real state.
Checked with the user (2026-12-18): from the page, the left controller held in pairing mode (Menu + Y) was paired 0.5 s after its
drop in one test, and in another 9.6 s after it (when it started to advertise), both controllers back ~2.5 s later; leaving the
page and coming back starts a burst when a controller is missing. A controller that is already disconnected when its buttons are
held makes no drop: hold them, then open (or leave and reopen) the page. The page's "Searching..." stays on while it is open: Steam
starts a new window as soon as one ends, so it cannot show the bursts.

## Dry-run tests done (2026-11-17, SteamVR 2.19.3)
`QUEST1_PAIR_DRYRUN=1 QUEST1_PAIR_SIM=1 q1pairing` as steamos + `vrmailbox frame_controller_pairing '{"type":...}'`: start_pairing/stop_pairing/
unpair_all/identify handled, state messages sent to `web_steam_mailbox` with no "malformed mailbox" in vrserver.txt, DRY RUN lines only.
Not tested: Steam's page itself (needs the user's Steam UI).

## Live test, main session with the user
1. Copy `q1pairing` to the headset, run as steamos with `QUEST1_PAIR_DRYRUN=1 QUEST1_PAIR_SIM=1`, open Steam Settings > Controllers >
   Add a new controller (SteamVR must be running, Frame identity): expect "Searching..." and the simulated controller after 4 s.
2. Check /tmp log shows `request: start_pairing` on page open and `stop_pairing` on leaving. Only then consider the real helper.

## The controllers in Steam's settings (2026-12-23, issue #167)
Why no Touch controller was ever listed under Settings > Controller, read from Steam's UI bundles and `steamclient.so`
/ `vrclient.so` (copies on the PC, deleted afterwards; nothing patched) [V = read in the code, not run]:
* The page lists **Steam Input's** gamepads, not the pairing state of `frame_controller_pairing`. Nothing our pairing
  service answers can add an entry [V].
* On a Steam Frame the entry is one virtual gamepad for both controllers, "Steam Frame Controllers"
  (`controller_steamframe_pair`, type 21), made by the client (`hiddevicesteamvr.cpp`) only when the controller of a
  hand has `Prop_ControllerType_String` `roy`, `roy_k2v3` or `frame_controller` [V]. Ours say `oculus_touch`.
* With that pad the page's own left and right Identify and Forget would use our `pairing_state` and serials [V].
* The pad's input does not need Valve's missing driver: `vrclient.so` fills it (`IVRSteamPrivate_032`) from the
  device's input paths. It reads X and Y on the **right** controller only, as the Frame has them: a Touch pad would
  have no left X / Y, and no d-pad, view or bumpers [V].

Not done, and why:
* Saying `frame_controller` in the driver: the controller type is what games' bindings are chosen by, so every Touch
  binding would be lost.
* Saying it to the Steam client alone (a preloaded shim over its SteamVR interfaces): not tried. It would give Steam a
  new gamepad in games, without left X / Y. That is a choice for the maintainer, not a side effect of a settings list.

What Steam's "Add a new controller" page does allow: Identify and Forget for each **connected** controller, "Forget
all" and "Disconnect all" (the last does nothing here, see "Install"). It never shows a paired controller that is
off, and never asks to forget only the disconnected ones.

So the list is ours. It was in our quick menu tab for some hours; the owner wanted it in the VR settings (next section).

Two faults found on the way, fixed in q1pairing:
* Both controllers of a hand have the same serial for Steam, so its Forget unpaired both. Now only the connected one
  (both only if neither is).
* `/run/q1track/controllers` keeps a forgotten controller (fakelogd only adds what the HAL logs), so it stayed listed.
  Now what `q1-pair-hal paired` no longer names is left out, in Steam's page and in ours.

Checked: unit tests (test_pair_list.cpp). **Not checked on the headset**: the buzz, a real Forget, and the HAL's `paired`
answer after one.

## The controllers on the "Oculus Quest" page (2026-12-23, issue #167)
The owner: in the VR settings, "Oculus Quest", not in the quick menu; each Touch by itself, its serial number, and little
else than unpairing it. So SteamVR's "Oculus Quest" page starts with one row for each paired controller: its hand
("Quest 1" / "Quest 2" too when a hand has two), connected or not, the charge of a connected one, its serial number, and
**Forget**, which a second press confirms like the page's "Clear". The quick menu's block and q1qamd's `/controllers` are gone.

**The page.** SteamVR's schema has no control for a live list, so `holo-steamvr.sh` adds one, `"touch_controllers"`, to
the dashboard's settings renderer, as it does for `"button"` (docs/boundary.md). The code is
`src/steamvr-quest1/touch_controllers.js`. With a SteamVR update:
* the place in the renderer is found by the shape of its "label" case, whose minified names are read there. A renderer of
  another shape stops the script before anything is written;
* a renderer without our case (its file replaced by an update) draws an unknown control as an empty div [V]: the page
  only lacks the rows. An error in our component takes the rows away, not the page (an error boundary);
* the script can run again: the control stands between two marks and the present one replaces an older one;
* the file keeps its URL, and `vrwebhelper` has a cache on disk. The entry has an ETag made of the file's time and size and no
  lifetime [V], so an edited file is read at the next SteamVR start.

**The way to q1-pairing.** SteamVR's mailboxes, on the web socket its own pages use (`ws://127.0.0.1:27062`): the page opens
a mailbox and sends `touch_controllers {returnAddress}` to `frame_controller_pairing` every 2 s, only while it is open and
visible, or `forget_touch_controller {returnAddress, key}`. No driver change, no HTTP service, nothing in the settings file.
A key is a number after a random word made at each start of q1-pairing: the ids stay in it, and a page left open over a
restart can't forget another controller.

**The serial number** [V, masked reads of the three controllers paired here, two Quest 1 and one Quest 2]:
* The HAL's `getPairedControllers` record (448 bytes) has it at +0x18, 14 characters, libsyncboss's `assembly_sn`; empty
  while the controller is off. `q1-pair-hal paired --serial` prints it.
* The calibration file (`/data/vendor/misc/sensors/controllercal/<id>`) of the Quest 2 controller has it in
  `TrackedObject.SerialNumber`; those of the Quest 1 ones have none.
* So q1-pairing keeps what the HAL gave in `~/.local/state/q1pairing/serials` (0600), for paired controllers only: a
  forgotten one's goes away. A Quest 1 controller not connected since then has no serial number on the page yet.
* Not compared with the label printed in a controller's battery compartment.
* It is personal data. It is in the answer to the page and in that file only, never in a log. The web socket listens on
  127.0.0.1, and refuses the pages of other sites (a connection with another `Origin`, or none, is closed) [V].

**The page's groups.** The owner: too many settings there, separate them. Five titles: Controllers and hands, Sound, Picture,
Tracking, System. The schema can't ask for a title either (`group` only filters the camera page), so `"heading"` is a third
control, drawn as SteamVR's own pages do: `hr`, then `div.SettingsItem > div.Label.Title`. No setting's key, default or text changed.

Checked:
* On the headset, unworn, a build of q1-pairing run from `/tmp` with its own mailbox names, made-up controllers and a made-up
  `QUEST1_PAIR_CMD`: list in 0.1 s; Forget unpaired the one named and no other; an unknown key did nothing; a serial number
  stayed when its controller went off; none in SteamVR's logs, Steam's or the journal. The real `paired --serial`, masked.
* On the PC, SteamVR 2.19.3's own settings page with these edits, in a browser against a made-up vrserver: the groups, the rows,
  Confirm, a Forget, and the mailbox closed when the page is left.
* Unit tests: test_pair_list.cpp, test_touch_controllers.js and tests/test_settings_page.py (every setting in one group).

**Not checked**: the page in the headset, the laser on its buttons, and a real Forget.

### A controller with an old firmware says so (2026-12-28, issue #267)

Meta's library takes no data from a controller whose firmware is not the version it was built for (docs/controllers-native.md): it connects, and nothing of
it moves. Such a pair, last used under Horizon OS v12 to v32, did that on a tester's headset without a word. The library names it in its log at each
connection (`Controller <8 hex>xxxxxxxx firmware version mismatch.  Expected: 1.17.2, Actual: 1.14.2`); `fakelogd` now keeps those that are older in
`/run/q1track/ctlfirmware`, `q1-pairing` gives the page their version (`oldFirmware`), and the row says "Firmware 1.14.2 is too old: this controller works
once Horizon OS has updated it" in place of its charge, in the headset's language. **Since 2026-12-30** libq1jedi reads such a controller's data
(docs/controllers-native.md, section 11) and the row is as any other's; the words stay for one whose data still does not come.
SteamOS still writes no controller's firmware.

**Every controller's version** is on its row too ("Connected, 80 % · Firmware 1.17.2 · Serial number ..."), as the owner asked. The HAL's
`getPairedControllers` record has it: +0x11 is 1 when the firmware is not the one asked for, +0x28 the version, +0xe8 the one asked for (read in the HAL, which
copies them from libsyncboss's `syncboss_input_device_info`; both are 1.17.2 for the two Quest 1 controllers here). It is empty for a controller that is off, so
the row keeps the last one known. A version that comes before the one asked for gives the words above, without the log's line.

Checked on the headset with that line sent to `fakelogd` by hand for one of its controllers: listed within 0.6 s, and gone again after "version mismatch
ignored". The page by its test only. **Not checked**: with such a controller, there is none here. The PC app says it too, on the headset's page and in `q1steamos status`: `quest1-pc state` has the
hand and the version of each such controller that is connected (`old_pads`).

## SteamVR ends with the page open (2026-12-26, read in the code)

`q1pairing` outlives SteamVR, and the window that Steam's page had opened outlived it too: with a place free, the backend went on looking
for controllers in bursts, and each burst stops the input of the one that is connected (`q1pair_trigger.h`), until the page was
opened and left again. The end of SteamVR now closes the window as leaving the page does (`Pairing::Ended`). `tests/test_pairing_session.py`
runs it on `PairTrigger`: before, a burst started 10 s after the end of the last one. Not tried on a headset.
