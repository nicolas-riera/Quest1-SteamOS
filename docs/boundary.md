# Floor, playspace and boundary

## How the Steam Frame's room setup works (SteamVR 2.17)

The in-headset setup is not a separate app: it is the dashboard web UI (`vrwebhelper`, page `systemui`,
`/opt/steamvr/resources/webinterface/dashboard/*.js`) driving `vrcompositor`, which draws the floor grid,
the laser/brush and the boundary, through `IVRChaperoneSetup`.

- **Playspace menu** (bar): Recenter, Set up playspace, Adjust floor height, Clear playspace.
  Shown when the HMD property `Prop_SupportsInHMDRoomSetup_Bool` (11003) is true.
- The buttons call `ConstructStore.setRoomSetupStep(step)`. That function refuses every step but 0 and 1
  ("HMD doesnt support setRoomSetupStep") unless the HMD property
  `Prop_VRLinkClientHMDSupportsRoomSetupRequests_Bool` (11004) is true (or the dev setting
  `/settings/steamvr/inHMDRoomSetupDebug`, which is the beta/debug path: do not use it).
  `driver_quest1` sets both 11003 and 11004. With 11003 only, the menu showed but nothing happened.
- Steps: 1 recenter countdown, 2 adjust floor height, 7 full setup (touch the floor with a controller, draw
  the boundary with the controller's laser/trigger, Accept -> `CommitPlayspaceFull`), 3/4/5 older
  floor + circle / drawn variants. Accept/Back/Floor fine adjust also exist as optional input actions
  (`/actions/roomsetup`); the Touch profile has no binding for them, so the on-screen buttons are used.
- Result: `~steamos/.local/share/Steam/config/chaperone_info.vrchap` (universe, standing transform, bounds),
  `VREvent_ChaperoneRoomSetupCommitted`. "Clear playspace" calls `ClearRoomSetup`: it resets the
  boundary to a default 1x1 m square and keeps the universe.
- No depth or camera is needed: the floor comes from the controller touching it, the boundary from the
  controller's laser projected on the floor.

## What the Adreno 540 needs (compat layer, `src/vklayer-steamvr/quest1_compat.c`)

The room setup works on the Quest 1 (user-tested 2026-11-05) with these fixes:

- **Default universe.** With no `chaperone_info.vrchap` (first start) vrserver had no standing pose: no floor,
  no brush, Accept committed nothing. `steamvr-q1` writes a default universe 2 (standing = raw, no bounds) into
  the chaperone file before vrserver starts (`quest1-chaperone-default`, `device/holo-steamvr.sh`).
  It used to be `driver_quest1`'s `Prop_DriverProvidedChaperoneJson_String`, which broke saving (below).
- **Empty SDF texture.** vrcompositor sizes its "Playspace area SDF" texture from the boundary: 0x0 before
  one exists. The Adreno driver cannot allocate 0 bytes, CreateTexture failed every frame (~3 fps): empty
  images are made 1x1.
- **32-bit indices bound as 16-bit.** The setup's meshes (circle, drawn outline, drawing area) are uploaded
  with 32-bit indices (vkCmdUpdateBuffer for small ones, vkCmdCopyBuffer from a mapped staging buffer for
  big ones) and bound with `VK_INDEX_TYPE_UINT16` and the 32-bit count: every other index read as 0, a fan
  of rays from one floor point. Buffers filled with 32-bit shaped indices are bound as `UINT32`. Since 2026-12-22 a
  destroyed buffer is forgotten: the next one with its handle was still bound as `UINT32`, and the table filled up.
- **SDF texture without SAMPLED usage.** The drawing area is a grid of 64x64 blocks (`CBlockedSDFGrid`)
  whose signed distances vrcompositor writes into a 512x512 linear R8 image through a mapping and samples,
  but creates with TRANSFER usage only. The Adreno driver then samples 0 ("inside") everywhere: whole purple
  squares instead of the drawn shape. Linear R8 images get SAMPLED usage. `src/vklayer-steamvr/sdftest.c`
  reproduces it outside SteamVR (without SAMPLED 261120 of 262144 texels read wrong, with it none).
- The floor/boundary vertex shader samples bindings its pipeline layout lacks; the layer's pipeline retry
  turns those reads into 0 (once per setup start).

Debug notes: SPIR-V/pipeline logs in `/tmp/quest1-compat-vrcompositor.log`; `tools/headset-dev/sg-hide.sh`
removes one scene graph node live. Adding hooks for vkCreateImageView and vkCmdCopyImage to the layer made
vrcompositor's whole output black (not investigated): keep debug hooks off those.

## The playspace was never saved (fixed 2026-11-08)

User: playspace set up, then "View in theater mode" crashed SteamVR, and after the restart the playspace was gone.
There was no `chaperone_info.vrchap` at all: vrserver had never written it. A test client committing a playspace
through `IVRChaperoneSetup::CommitWorkingCopy(Live)` got `true` back while vrserver logged
`[CVRChaperoneServer] Failed to presiste chaperone data ... but still proceed to update VRPaths`: the playspace lived
in vrserver's memory only. In vrserver, the chaperone server sets a flag when the HMD driver provides a chaperone
(`Prop_DriverProvidedChaperonePath_String` or `Prop_DriverProvidedChaperoneJson_String` not empty), and with that
flag it never writes the file. `driver_quest1` set the JSON one (the default universe, 2026-11-04). Now the default
universe goes into the file itself (above) and the driver sets neither: the test playspace is written
("Wrote chaperone data to ...chaperone_info.vrchap") and is back after a SteamVR restart. "Clear playspace"
(`ClearRoomSetup`) rewrites the file with a default 1x1 m boundary around the standing origin and keeps the universe.

Each time vrserver writes the chaperone file (a playspace saved or cleared), `q1anchord` saves the tracking map
right away: it persists the map if none is saved yet (without waiting 45 s worn) and copies mapdb once it has been
quiet 5 s (instead of a minute), so the room the playspace was drawn in is on disk at once. "Clear playspace" no
longer forgets Meta's map (it only resets the boundary); the map is cleared from SteamVR's settings, Oculus Quest
page, "Clear" (a click, then "Confirm").

## Raw space and persistence (`chaperone_frame.cpp`)

Meta's tracking has no persistent map here (`/vision/insideout/mapdb`, `/data/misc/tracking` stay empty,
`trackinginterface_cli` has no floor or map command): its world origin is where the headset was when the
stack started, so a fixed "eye height" offset put the floor at a random height after each boot.

The driver now defines SteamVR's raw tracking space itself in 6DoF (meta) mode. At start-up, and each time
the headset is put on after at least 20 s off (panels on, `/tmp/quest1-panels-off` absent), it anchors the
raw space on the head: origin below the head, head at `QUEST1_EYE_HEIGHT` (1.65 m) above the raw floor,
raw -z = where the head looks. The floor and boundary saved in `chaperone_info.vrchap` are expressed in
that space, so they are valid after a reboot as long as the headset is put on at the same spot and facing
as when the room was set up, with the same posture (use the Playspace menu: Adjust floor height to fix
the floor, Set up to redo it). In 3DoF mode nothing is anchored (y = eye height). Disable with
`touch /tmp/quest1-no-anchor`.

Not possible without a Meta map: a boundary fixed in the real room that survives arbitrary put-on positions.

## Debugging the dashboard UI

`touch /tmp/q1-webdebug` (as steamos) before the dashboard starts makes `vrwebhelper.sh` enable CEF
remote debugging on 127.0.0.1:9333; `/root/cdp.py 'js'` evaluates JS in the systemui page
(`ConstructStore.roomSetupStep`, `VRHTML.VRChaperoneSetup.*`).

## Meta's tracking map persistence (q1anchord)

Confirmed by the user in the headset (2026-11-08 night): the playspace and the spatial anchors come back in place.

The tracker ("SuperVega") has no whole-map API (`keepMap`/`listMaps`: "API ... is not supported"), but it
persists maps through spatial anchors, like Guardian does. Binder service `TrackingEnvironment`
(`oculus.internal.ITrackingEnvironment`), transaction codes (call with `/root/svc.sh call TrackingEnvironment <code> ...`
inside the stack's property area): 1 getSharedMemory, 4 getCurrentMapUUID, 5 keepMap, 6 removeAllMaps, 7 loadMap,
8 listMaps, 9 stopMapExpansion, 10 placeAnchor, 11 registerAnchor, 13 persistAnchor, 14 locateAnchor (no-op),
16 getAnchorUuid, 20 setOrientationOnlyMode. Wire formats found by probing: AnchorHandle = int32 version + int32 index;
AnchorUuid = 16 bytes in text order; Parcelables are preceded by an int32 non-null flag (1).

- Needs Meta's real `RuntimeIpcBroker` (unit `android-runtimeipcbroker`, ovrstub started with `--skip RuntimeIpcBroker`):
  with ovrstub's stand-in the anchor server could not start.
- `placeAnchor` (code 10) returns the world-origin anchor handle (0,0) once "Gained map tracking" is logged;
  `persistAnchor` with that handle promotes the current map context to persistent ("transient -> persistent") and the
  engine writes it to `/vision/insideout/mapdb` (camera-derived data: never commit it, never copy it around).
- After a restart of the stack the engine loads that map by itself and relocalizes: the current map uuid is the saved
  one and the head pose comes back in the same world frame (measured: before/after restart, headset lying still,
  head position (-0.041, 0.032, 0.067) vs (-0.039, 0.032, 0.070), same orientation).
- `device/q1anchord.py` (unit `android-q1anchord`): after the headset has been worn 45 s with no saved map (or at once when a
  playspace is saved) it persists the
  anchor and saves the map uuid in `/data/misc/tracking/world-map.uuid`; it writes `/run/q1track/frame-state`:
  `static` (the current map is the saved one, or none is saved yet) or `anchor` (a map is saved but the current one is
  another: relocalization failed). `touch /tmp/quest1-clear-map` (the settings page's "Clear") calls `removeAllMaps` and
  forgets the uuids. The 45 s worn count starts again after a clear: the time worn before it made q1anchord persist
  the new map 3 s after the clear, holding a few views from one spot (2026-11-12).
- `chaperone_frame.cpp` uses Meta's frame as is in `static` state (raw y = world y + eye height; floor and boundary
  in `chaperone_info.vrchap` stay valid because the frame is persistent) and falls back to the head anchoring above
  in `anchor` state or when `frame-state` is missing.

- Map lost (2026-11-07): the engine's MapDB is a key-value store with CRC-checked entries (`ad_<anchor>.mapdata`,
  `nd_<node>_<n>.mapdata` in mapdb). On 2026-11-07 it logged "MapDB: Deleting 3 corrupted entrees" (most likely writes
  cut by a reboot) and mapdb was empty, while `world-map.uuid` stayed: the frame stayed `anchor` (head anchoring) for
  every later boot and no map was ever saved again. Now q1anchord copies mapdb to `/data/misc/tracking/mapdb.bak` once
  the saved map is the current one and mapdb has been unchanged for a minute, `android-q1anchord-restore.service`
  (before trackingservice) puts the copy back when mapdb is empty, and an empty mapdb with nothing to restore makes
  q1anchord forget the uuids and save a new map. Tested: mapdb emptied by hand, stack restarted: restored, and the
  engine relocalized in it (current map = saved).
- Tracking lost mid-session: the engine runs a temporary map until it relocalizes. q1anchord used to switch to `anchor`,
  so driver_quest1 re-anchored the room on the head (the room turned and moved), and switched back when the saved map
  was found (a second jump). Once the saved map has been found in a run, q1anchord now stays `static`.

- Clearing the map from SteamVR (2026-11-08): SteamVR's settings have an "Oculus Quest" page
  (`quest1_settingsschema.json`, merged into SteamVR's schema by `steamvr-q1` through `VR_SETTINGSSCHEMA_FILE`) with a
  "Clear" button for `/settings/driver_quest1/clearSpatialAnchors`. SteamVR's schema has no button control (its own
  buttons are written into its pages), and a one-option segment control showed as a long switch with an empty first
  half (user). `holo-steamvr.sh` adds a `"button"` control to the dashboard's schema renderer, drawn like the
  developer page's buttons (label, button on the right, the text below in italics); a click arms it ("Confirm"), a
  second one sets the setting through `VRHTML.VRSettings.Set`. driver_quest1 sees it go true, touches
  `/tmp/quest1-clear-map` and sets it back. Tested by clicks through CEF remote debugging (q1anchord: "all maps
  removed").
- Map events log (2026-11-08): the journal is volatile, so what happened to the map at a put-on was lost with the boot
  (user: room in the wrong place, no chaperone). q1anchord's messages and the engine's map events (fakelogd lets its
  info lines about map contexts, map tracking and relocalization through) go to `/var/log/quest1-map.log` with the
  wall-clock time (256 KB, then `.1`). The clock itself was never set before (systemd-timesyncd lacked the
  aid_inet group: firstboot.sh). Found that morning: no chaperone file at all (the playspace had not been set up again
  after the map loss of 2026-11-07), which alone explains the missing chaperone.

## Map state and the room (2026-11-16)

Analysis (Meta's Guardian, libguardian/libtrackingengines strings): Meta hides the boundary while the engine relocalizes or
has lost tracking (relocalizingEvent, lostTrackingEvent: passthrough or black with a spinner), persists on the user's
commit of a boundary and not on a timer, and keeps one map per room. We drew the saved room in whatever frame the engine
was in: in the new world frame of a fresh context (1-2 s after boot or wake, the engine's frame then jumps back at the
relocalization) and while map tracking was bad. Now:

- `fakelogd` copies more engine events to `/var/log/quest1-map.log` (1 MB then `.1`, about a week): map saver, "Rejecting
  map", "Skipping map building", evicting, promoted, relocalization, pose difference, isRelocalizing, "All submaps".
  q1anchord logs `mapdb N files, B bytes` once a minute (counts only).
- q1anchord follows those lines (from its start, plus `trackingservice`'s pid: a new engine process starts a new session)
  and writes `/run/q1track/map-state`, rewritten every 3 s: `unknown` (no current map), `relocalizing` (a saved map exists
  and is not the current one, or isRelocalizing), `lost` ("Map tracking lost ... NoTracking" until the tracker restarts
  or relocalizes), `bad` (bad-map-tracking lines of weight 3 within 10 s; "All submaps have bad map tracking" counts 3,
  throttled lines count their `Throttled count`), else `tracking`.
- `frame-state` is `static` only once the saved map was the current one in this engine session (or no map is saved);
  until then `unknown`, and `anchor` (head anchoring) only after 2 minutes worn without finding it. It was `static` from
  q1anchord's start before, with no evidence, and `anchor` at once when the temporary context was current.
- driver_quest1 (`chaperone_frame.cpp`) reads both. `unknown` and `static` use Meta's frame as is (never head anchoring).
  Unless map-state is `tracking` (or `bad` for under 4 s, or the file is missing or older than 15 s) the chaperone is hidden
  by setting `collisionBounds/CollisionBoundsColorGammaA` to 0; the user's value is kept in `driver_quest1/chaperoneAlphaSaved`
  and put back when the state returns (or at the next driver start if vrserver died while hidden). The playspace
  itself is not changed: it reappears where it was saved. Tested without wearing: writing map-state by hand and by
  synthetic engine lines (q1anchord: bad, lost, relocalizing, tracking in turn), vrserver.txt "chaperone hidden/shown", and the
  alpha in steamvr.vrsettings (0 while hidden, back after; what the compositor makes of it: "The walls faint for nothing",
  2026-12-27). Not tested: the real relocalization after a tracking restart (worn test, docs/todo.md).
- 2026-12-16 (issue #107): `bad` alone no longer hides the chaperone. Worn while streaming, it was hidden 12 times in 8
  minutes, half of the time, and the user found it gone; in those minutes q1trackd's anchors had kept the room within 8 mm,
  with 0 frame jumps absorbed. While map-state is `bad` the driver now asks q1trackd's shared memory: anchors located and the
  correction within 5 cm and 2 degrees of them keep the chaperone; it is hidden once nothing has confirmed the room for 4 s.
  `unknown`, `relocalizing` and `lost` hide it at once as before. Rule and test: `src/steamvr-quest1/chaperone_show.h`,
  `test_chaperone_show.cpp`.
  Checked on the headset lying still (2026-12-17): the old driver had hidden the chaperone 88 times in 2 h 10, 29 % of the
  time; over the next 12 minutes the old rule would have hidden it 6 times, 177 s, and the new driver did not once.
  Not checked worn yet.
- Persist policy: a map is persisted only when none is saved, and then only when map-state has been `tracking` for 20 s
  with no bad map tracking in that time, either 45 s worn or after a playspace save (waits up to 5 min for a good
  moment). Before: 45 s worn regardless, or at once at a playspace save, however tracking was doing.

Not yet verified: relocalization after a real reboot with the headset worn and moved around the room; whether the
persisted map keeps growing (mapdb rewritten) while used.

## The room after a boot (2026-11-09/10, left open then)

- The room (playspace) came back a bit off at the first put-on after a boot, then right (user, 2026-11-09). The engine
  relocalized in the saved map 20 s after boot with the headset on the table, then logged "All submaps have bad map
  tracking" for ~50 s until it relocalized again worn. The headset's rest position in the map frame matched the day
  before within 1 cm (a yaw error would not show there). The user's guess: the saved anchors cover too little of the
  room.
- 2026-11-09 evening: the saved map holds 2 submaps (~4 MB, persisted on 2026-11-08 from one spot). The engine
  relocalizes in it, logs "All submaps have bad map tracking" seconds later, evicts the context and starts over, again
  and again; while it tracks two contexts it skips map building, so the saved map never grows.
- 2026-11-10 00:53-00:54 (user: "the tracking sneezed and I flew off", the headset pushed hard; desktop mode, a stream
  and passthrough, all 8 cores busy, kswapd at 30 %): "Bad map tracking" on submap 0, "big search" relocalizations,
  both controllers "Lost position tracking, waiting for 6DoF reset".


## Tracking starved of CPU (2026-11-12/13, left open then)

The user set a new playspace, took the headset off and on: the boundary was elsewhere, and the engine kept opening
new submaps instead of finding the saved ones. `/var/log/quest1-map.log` around that put-on: the engine relocalized in
the saved map within 16 s ("Relocalization + ViT succeeded", "Switching Map Context ... to" the saved uuid), then
"All submaps have bad map tracking", evicted the temporary context and started again, three times in 25 s; while it
tracks two contexts it skips map building. Before it, while the playspace was being drawn, "Map tracking lost after
... bad frames" and "No map tracking for too long. Transition from 6DoF to 3DoF".

- "Map tracking did not run" up to once a second and "Bad map tracking" 30-50 times a minute while worn.
- trackingservice is pinned to CPUs 0-3 (the little cores) by its unit, as Android's `tracking` cpuset does, and
  needs ~3 of them (5 s of per-thread samples: IOTcam ~1.2 cores, CtrlTracking + CtrllrCam ~0.85, SBEventHandler,
  IOTmotion, the SyncBoss SPI thread and the sensors HAL ~0.7). Android keeps everything else off those cores; here
  vrserver, the vrwebhelpers, Steam, q1apps and others ran there too: CPUs 0-3 at ~400 % together, 4-7 at ~35 %
  each.
- Everything but the `android-*` units and kernel threads moved to CPUs 4-7 (`taskset -a -p f0`, live): CPUs 0-3 at
  ~215 %, then worn: 0-1 "Bad map tracking" a minute, no new context at the next put-on, the playspace in place
  (user). The CPU affinity is lost with each restarted process and with a reboot; after the next reboot the
  playspace was off again (user, 2026-11-13: not yet checked whether the split was in place by then).
- The user, 2026-11-13: the boundary shifts mostly after a reset of the tracking, e.g. when its service is
  restarted. A restart starts a new context that has to relocalize in the saved map, the step that failed above.

## The room tied to anchors, as on Meta's OS (2026-11-17, left open then)

The user put the headset on after a boot on the table: the room was rotated and moved, "quite a lot", from the
start. `/var/log/quest1-map.log` of that boot: the engine relocalized in the saved map 4 s after it started (through
submap `8ed77038`), map tracking then failed validation and did not run for ~30 s, it reset ("No tracking for too
long"), opened a new context and relocalized again in the saved map, this time through submap `f082d5eb`, then logged
"Bad map tracking" on submap 2 once or twice a second. The CPU split was in place (trackingservice ~1.3 cores on 0-3,
everything else on 4-7).

The same morning on Meta's OS (stock boot, same room, headset on the table at boot then worn; adb logcat, no root):
- The engine did the same: "Validation failed", two active contexts, "Pausing map building until validation is
  complete" (~20 s, then map building runs: new key rigs, bundle adjustment). Meta's Guardian asked the user to
  verify the space or switch (`GUARDIAN_SYSTEM_SETUP_NEEDS_VERIFY`, `SHOW_SWITCH_SPACE_DIALOG`, black pushed).
- The user's room mapping (Meta's scene: 13 anchors, planes) did not move. Home locates each anchor in the current
  tracking ("Finished Anchor Search - 13 locatable Anchors"; the anchor health monitor: 13-65 landmarks per anchor,
  ~24 covisible key frames): an anchor sticks to the landmarks around it, whichever submap the engine tracks.
- Meta's clients reach the engine's anchors over RuntimeIPC: Guardian is a client of trackingservice's
  `SlamAnchorServer` (`InternalAnchorApiServer` capability v2), and `com.facebook.spatial_persistence_service`
  (`anchor_persistence_server`, "SpatialPersistence" capability v1) saves them. Guardian's stationary boundary is
  itself a saved plane anchor ("Updated guardian plane anchor ... for stationary guardian").
- Android sets no tracking property that the stack here lacks (only `persist.ovr.foreground.cpus` 0-3 and the
  `persist.ovr.tracking.ch*` confidence values, defaults).

So the difference is not the engine but what the room is tied to: here the playspace is in the map's world frame,
whose origin follows the submap the engine relocalized through; on Meta's OS the room's content is tied to anchors
located one by one. Next: tie the playspace and the floor to persisted anchors (several around the room) located
by the engine. No "verify your space" prompt: this OS's old Guardian asks, Meta's later versions removed it, and
SteamOS has none (user: better so).

## The room across sessions and frame jumps (2026-12-01)

Measured with the headset still on a table (`framewatch.py`: the published head pose; any change is a frame change),
through Meta's tracking SLEEP and RUNNING as Steam's standby does (ovrstub SIGUSR2/SIGUSR1, 30 s):

- At each wake the engine starts a temporary map context: the head pose jumps 1.37 m and 95 degrees (the new
  context's origin is the head, yaw 0), then once or twice more within the same second, then lands back in the
  saved map. Three wakes landed within 9-15 mm and 0.4-0.7 degrees of each other: on the table the relocalization
  between sessions is repeatable. (The first wake landed 27 mm from the pose before the sleep: that one had drifted
  during 15 minutes of "Bad map tracking" in a dark room.)
- The saved map (persisted 2026-11-17) is small and has not grown since: 60 key rigs, 617 map points, two L1 nodes,
  `timeCount = 1` at every load. After each relocalization the engine tracks two contexts ("Tracking more than one
  map context ... Skipping map building operations") and its validation fails after 2 bad frames ("Validation failed
  after 0.066666 seconds of bad frames"), so the map is never extended: wherever the user stands outside the views it
  holds, the engine cannot relocalize and runs in a temporary context, whose frame is arbitrary. Not solved: it needs
  a worn session's log (below).
- `placeAnchor` returns the anchor of the key rig being tracked (here the room anchor of 2026-11-20), never a new
  one at the head: the room has as many anchors as the map has anchored key rigs (two).

What changed in q1trackd (`src/q1track/q1room.h`):

- The frames. Head poses and the anchor poses of AnchorStates are in the same frame E, the gravity-aligned root of
  the current map context: the saved map's world anchor sits at its origin pitched 23 degrees, as in the engine's own
  `T_gravityAlignedRoot_anchor` dump, and `placeAnchor` returns poses in it. The first version expressed its
  corrections in the world anchor's pitched frame and applied them in E. That did no harm while the correction stayed
  the identity, but a real one would have tilted the floor. Everything is in E now, and the world anchor is a
  reference like the room anchors. The references were taken again (new file magic). Afterwards the correction
  stayed at 0-6 mm and 0-0.7 degrees across sleeps.
- Continuity. While the room is known to be right (anchors located, or the saved map tracking) and tracking stays
  continuous, a frame jump of the engine (more than 5 cm or 4 degrees beyond what the head's own velocity explains,
  2 ms apart) is absorbed into the correction: the room stays where it was through a temporary context and the
  head goes on with the engine's odometry. When anchors or the saved map give the target again, the correction slews
  back to it (2 cm/s, 2 deg/s), or snaps when the error is large. After a gap in position tracking (standby, covered
  cameras), nothing is carried, because the head may have moved meanwhile. Without anchors, the saved map's own frame is
  the target while q1anchord's map state is `tracking`. `q1room_test.c` runs it on synthetic poses: a 1.37 m / 95
  degree jump, the return, a gap, another context.
- What moves the room now goes to `/var/log/quest1-map.log`, which outlives the boot: each absorbed jump, the target
  changes, and a line a minute. fakelogd folds the engine's repeated health-monitor lines into one line a minute
  (they were ~65 % of the file, which covered only ~6 hours) and keeps 4 MB, so the next worn session where the room
  goes wrong is still there to read.

## The room moved at each SteamVR start: Monado's per-session LOCAL space (2026-12-02)

User: the position of the space does not persist. Measured with the headset lying still on a table (`posecheck`, an
OpenVR client: the HMD's pose in the standing and raw spaces, averaged over 1 s, and the standing zero pose): across
SteamVR restarts the headset's standing pose moved 11 cm and 13 degrees, and its raw pose was then exactly
(0, 1.65, 0), yaw 0: the head at the origin. Meanwhile q1anchord had the saved map current and q1trackd had both room
anchors located with a 5-8 mm correction: the room was held all along on Meta's side.

The cause is in between. driver_quest1 rendered and located everything in OpenXR's LOCAL space, and Monado's
static-role builders (ours, `target_builder_qbridge.c`) set `per_app_local_spaces`: each OpenXR session gets its own
LOCAL, made at the head's pose (position and yaw) when it is created (`b_space_overseer.c` `create_local_space`).
So each SteamVR start with tracking running put the room on the head. When tracking was not valid yet, as at a boot,
LOCAL fell back to the root 1.6 m up: then the room came back, which is why it sometimes did.

The driver now uses STAGE (Monado's root: Meta's map frame through q1trackd) 1.6 m up, which is exactly that
fallback frame (Monado's shared LOCAL, `T_stage_local`), every session; LOCAL only when there is no STAGE. Measured:
two SteamVR restarts, the standing pose the same within 0.2 mm and 0.01 degree (11 cm and 13 degrees before); a
standby (tracking asleep 30 s) 15 mm and 0.4 degree, the relocalization's spread above; Monado 71.8 frames/s warped,
none late. The frame differs from the one the old playspace was drawn in (that one was on the head at some SteamVR
start): the playspace has to be set up once more, then it stays.

## A new map, made walking the room (2026-12-02)

User: the room comes back in place only when the headset stays where it was between boots; moved elsewhere, it lands
anywhere. The saved map then was the one persisted on 2026-11-17 from one spot: its size stayed between 50 and 64 key
rigs at every load from 2026-11-30 to 2026-12-02 (`keyrig # =` in `/var/log/quest1-map.log`), and mapdb kept the
same size for hours. Outside the few views it holds the engine cannot relocalize, and the room follows a temporary
context's arbitrary frame.

The user cleared the map (SteamVR settings, Oculus Quest, "Clear") and set the playspace up again walking the room.
q1anchord persisted the new map 48 s after the clear, and it grew while used: mapdb 3.3 -> 4.1 -> 5.1 -> 6.3 -> 6.9 MB
in 7 minutes. After a relocalization (the user covered the cameras) the engine paused map building for its 30 s
validation, then building went on (8.3 MB a minute later): the engine extends a saved map after a relocalization,
so the old map's problem was the map, not the engine. Then, all in place (user): a standby, a tracking loss, a SteamVR
restart, and a reboot (the map loaded with 68 key rigs, relocalized 2 s after the engine started, both room anchors
located). Measured with `posecheck`, headset untouched on a table across the reboot: standing position within 1.5 cm,
but its yaw 5.4 degrees off (raw yaw too: the relocalized frame itself turned). Not yet checked: a boot with the
headset moved to another part of the room, and whether that 5 degrees comes back at the next boots.

## Notes moved from the to-do list (2026-11-08): Boundary

History of measurements, fixes and open points as they were written in docs/todo.md (the to-do list until
2026-12-15; the open work is in the GitHub issues since).

- The Steam Frame's room setup works (user, 2026-11-05; the Adreno fixes are in docs/boundary.md). Left:
  - Leaving the setup, Steam showed a "something went wrong" popup (Refresh cleared it); maybe memory.
  - Frame rate in step 7: ~30 fps after a clean boot, as outside the setup (see Performance).
  - ComputeInverseDistortion returns identity while direct scanout distorts (distort_geom_* shaders place
    geometry with the inverse LUT).
  - Test in the headset: Recenter and Clear playspace, and relocalization after a reboot in the persisted
    map (`q1anchord`, docs/boundary.md).
- Pairing Quest controllers from the headset (Steam's UI). Pairing goes through SyncBoss
  (`syncboss_input_pair`): never call it without the user's explicit go.
- Controller connection state: a powered-off controller turns disconnected within 0.3 s (tested 2026-11-03); one the
  cameras have not tracked yet (start, or after the head's tracking came back) shows as searching (2026-11-07, Tracking).

## Notes moved from the to-do list (2026-12-05)

The entries of docs/todo.md for this area as they stood on 2026-12-05, kept here for their history; what was
left moved to the GitHub issues on 2026-12-15.

- The room after a new map (docs/boundary.md "A new map, made walking the room", 2026-12-02): in place across a
  standby, a tracking loss, a SteamVR restart and a reboot (user). Left: a boot with the headset moved elsewhere in the
  room; the 5.4 degrees of yaw measured across that reboot (headset untouched): does it come back, and from where.

- The room comes off (rotated and moved, "quite a lot") after a tracking loss (user, 2026-11-17, docs/boundary.md
  "The room tied to anchors, as on Meta's OS"): the room is tied to the map's world origin, which moves when the
  engine relocalizes through another submap of the same map. Meta's OS (logcat of the same morning, same room) had
  the same failed validations and two contexts, yet its room mapping (13 scene anchors) did not move: each anchor is
  located from the landmarks around it. User: 100 % Meta's behaviour, tracking never worse than on Meta's OS. Do:
  tie the playspace and floor to persisted spatial anchors located by the engine (several around the room), as
  Guardian and Home do, through the engine's anchor API (InternalAnchorApiServer v2 / SlamAnchorServer over
  RuntimeIPC, or TrackingEnvironment registerAnchor + its shared memory). No "verify your space" prompt (user: the
  old Guardian had one, Meta removed it, SteamOS has none and that is better).
  2026-11-17: written, committed as work in progress, NOT tested (src/q1track/q1room.h, q1trackd.c, q1anchord.py;
  installed on the headset that evening, q1trackd logs `room state` every 10 s): q1anchord places and persists up to
  8 anchors while worn; q1trackd locates them (map manager, 20 Hz) and moves the room by a blend of them, slewed
  (2 cm/s, 2 deg/s). To test worn: walk the room ~2 min (`journalctl -u android-q1trackd | grep room`: anchors > 0),
  restart SteamVR then Monado (the room must come back in place), cover the cameras and uncover them (no jump).
  Unverified: the world frame (assumed the world anchor's), a second persisted anchor in the same context.
  First worn use (user, 2026-11-17 night): after SteamVR restarted, the whole room had moved again, so the anchors
  don't hold the room yet. q1trackd's `room state` lines of that boot are kept locally (not in the repo, see the
  Streaming lag entry): check whether anchors were placed and located at all, then what moved the room.
  Read 2026-11-29: in the 312 `room state` lines of that night there was never more than one room anchor (1/1 from
  22:46): placeAnchor gives back the anchor nearby instead of a new one, and the user stayed in one area. From 22:59
  (the engine went from 2 submaps to 1 and back to 2) it was never located again (0/1, state 2), and the room's
  correction C stayed the identity all night: the anchors did nothing when the room moved. Next: anchors spread on
  purpose (placeAnchor at the head's position only gives one per area: look for an API that places one at a given
  pose, or place them while the user walks the room), and find why a persisted anchor is not found after a submap
  change (the engine's anchor events in /var/log/quest1-map.log).
  2026-11-30: the binder call has no pose to give. libossdk's proxy is
  `BpTrackingEnvironment::placeAnchor(ParcelAnchorPlacementData*)`, output only, so the engine chooses where (the
  head). A pose of our choosing needs the RuntimeIPC anchor server (`SlamAnchorServer`, InternalAnchorApiServer v2,
  as Guardian uses it). Otherwise: place them while the user walks the room.
  2026-12-01 (docs/boundary.md "The room across sessions and frame jumps"): the room correction was in the wrong
  frame (fixed), and the room is now carried through the engine's temporary contexts while tracking stays continuous.
  On the table, relocalization after a standby is repeatable (9-15 mm, under 0.7 degrees). Left: the saved map never
  grows (60 key rigs since 2026-11-17: the engine tracks two contexts after each relocalization and skips map
  building), so outside its views no relocalization happens. To do with the user: a worn session, then read
  `/var/log/quest1-map.log` (q1trackd's `room:` lines say what moved the room, the engine's lines whether the
  validation ever completes and map building runs). If it never does, renew the map: clear it and persist a new one
  from a worn walk around the room, carrying the room over with the head-pose jump at the clear (the same mechanism).
- Worn test of the map state (2026-11-16, docs/boundary.md "Map state and the room"): the chaperone must hide during
  relocalizing/lost/bad and come back in place; check that vrcompositor's chaperone follows the collisionBounds alpha
  setting live (not verified without the headset worn), the Meta-like UX (black/passthrough while relocalizing) if
  hiding the walls is not enough, and tune BAD_WINDOW/BAD_COUNT (q1anchord) and kBadHideS (driver).
- The playspace is not where it was drawn (user, 2026-11-12: a new boundary, the headset off and on, no longer in
  place, "the space anchors work really badly"; again on 2026-11-13 after a reboot), and the engine opens new
  submaps instead of finding the saved ones (user). The boundary shifts mostly after a reset of the tracking, e.g.
  when the tracking service is restarted (user, 2026-11-13): test the playspace across stack restarts first. Found
  2026-11-12 (docs/boundary.md "Tracking starved of CPU"):
  - Meta's tracking is pinned to CPUs 0-3 as on Android (~3 cores' worth: IOTcam ~1.2, controllers ~0.85), but
    here vrserver, the vrwebhelpers, Steam and q1apps run there too: the four little cores at 100 %, the engine
    logging "Map tracking did not run" up to once a second, "Bad map tracking" 30-50 times a minute, falling to 3DoF,
    and while it tracks two contexts it skips map building. With everything else moved to CPUs 4-7 (a live
    `taskset`, lost at each restart): 0-1 "Bad map tracking" a minute worn, no new context at a put-on, and the
    boundary was in place after that put-on. Made permanent 2026-11-16 (device/holo-cpuset.sh: a cpuset v1
    `tracking` 0-3 for the `android-*` units, `rest` 4-7 for all else, Steam's 2-6 pinning is cut to 4-6; q1trackd and
    q1anchord stay in `rest`); still to do: validate after a reboot and worn ("Bad map tracking" a minute), then test the
    playspace over several sessions and reboots.
  - The playspace drawn at 21:40 was drawn while the tracking was failing (the frame may have slid under it).

- `ComputeInverseDistortion` returns identity while direct scanout distorts.
- Pairing Quest controllers from Steam's UI (`syncboss_input_pair`: never without the user's explicit go).
  docs/controller-pairing.md; user, 2026-11-17, with q1-pairing and the driver installed: the page still shows the
  Steam Frame's controllers and no Touch controller (nothing to identify or forget), though it sees two connected;
  and it stops searching once two are connected (the user wants more than two later). Real pairing call not wired.
- SteamVR's playspace setup (user, 2026-11-12): the controllers' models are wrong there (seen before elsewhere too: a
  dark disc where the ring should be), and it runs poorly.

## The head up in the air, the room in the wrong place (2026-12-19, issue #131)

Two worn reports on the same day: "the headset flew up into the air" (seated, the floor more than a metre too low) and
"I am not at the right place; when I make it lose the tracking I am exactly at the right place in the boundary".

- **The eye height was learnt in a made-up frame.** `chaperone_frame.cpp` learnt the standing eye height at each put-on.
  When Meta's engine had not found the saved map it ran in a temporary map context whose origin is wherever tracking
  started, and the "eye height" read there was any number: the driver log showed it climbing from 1.13 m to 1.80 m over
  the put-ons, the user sitting. It is now learnt only in the saved frame (`static`, map `tracking`, the room not carried
  over), and `Settle` (`chaperone_anchor.h`) lets the frame's height follow the head for 6 s after a put-on instead.
- **Meta's frame changes under the room.** After a tracking loss the engine evicts its map context and starts a new one
  with a new origin (journal: "Evicting Map Context", 11 times in one minute while the saved map failed to validate). The
  boundary, placed in the old origin, jumped with it. `FrameWatch` sees such a jump in the raw head pose (more than
  5 cm plus what the head can move while lost, or a turn about the vertical faster than a head turns) and `CarryOver`
  keeps the head where it was in the room: the log says "the tracking changed its frame: the room stays". The heading
  is the twist about the vertical (`Heading`): the look direction on the floor plane jumped when nodding with the head
  tilted (3 false jumps in 8 s worn).
- `q1anchord.py` takes the saved map as found only when the engine names it twice in a row: while it evicts a context
  it can answer with the saved map's uuid once without having relocalized in it.

Checked on the headset: SteamVR's eye height stays 1.13 m over put-ons, and the room stays put across tracking losses
(carry-overs logged). The twist heading is installed since 2026-12-19 20:09; that it logs no false carry-over while
nodding is still to check worn. Left: the saved map itself is rarely
relocalized ("Validation failed" all day); clearing the playspace and redoing the room setup is the remedy to try.

## The room left behind after a relocalization (2026-12-21)

Worn: the user lost the tracking on purpose, walked, and got it back: "it is not at the right place at all"; the room came
back by itself half a minute later. The journal: the engine started a temporary map context at the loss and
relocalized in the saved map within a second ("Switching Map Context from 0178d093 to e93fda71"); q1trackd's anchors
confirmed the room 3 s later (1/1 anchors, correction 4 mm, 0.6 degrees). The driver's `FrameWatch` saw the head pose
jump (0.46 m, 25 degrees) and carried the room over (`CarryOver`, "the tracking changed its frame: the room stays"): a
relocalization in the saved map looks the same as a jump into a temporary context. The carry ended only at map state
`tracking`, which the engine's 30 s validation after a relocalization ("bad map tracking") held back 25 s.

Now the carry also ends as soon as q1trackd's anchors confirm the room (`chaperone::CarryEnds`, the same rule as the
chaperone's, `RoomConfirmed`: anchors located, the correction within 5 cm and 2 degrees of them), looked at 10 times a
second while a carry holds (`EndCarry` in `chaperone_frame.cpp`). `test_chaperone_anchor.cpp` replays the event's states.
Checked worn the same day (user): the room right after a loss and a walk.

## 2026-12-23: the view jumped between two places after the playspace was drawn, on a fresh install

The owner, on the first fresh install made with the app: right after the boundary was drawn the view kept going back and forth
between two places for some seconds, then again now and then. The logs of that boot:

- the tracked head never stepped by 5 cm or more in one sample (0 jumps absorbed), and the room's correction stayed within
  5 mm: neither the anchors nor SteamVR's playspace moved (one `StandingZeroPoseReset`, at the save);
- the engine had opened a second submap 12 s before the save, while the user walked the boundary, and from then on lost the map
  tracking of the first one in bursts (`map tracking failed @ Submap id = 0`, 11 to 17 lines each), at the save and three times
  later. That first submap was a map of seven key frames seen by the headset on the table.

So most likely the engine went from one submap to the other, a few centimetres apart: too little for `room_track`'s threshold.
It did not happen again that day, so this is read from the logs, not measured.

- **The map from the table.** `q1anchord` saves the map 45 s after the headset is put on, or at once when the user saves a
  playspace. It took the first writing of `chaperone_info.vrchap`, SteamVR's own default at the first start, for that. Now only
  a file that existed and changed while the headset is worn counts (`saved_by_the_user`), and "worn" looks at the proximity
  sensor's flag, not only at the panels'.
- **Steps of 1.5 cm or 1 degree are absorbed** (5 cm and 4 degrees before), plus what a head can do between two samples, and the
  room then goes back to its place at 2 cm/s. `q1room_test.c` has the case: two submaps 3 cm and 1.5 degrees apart, five changes a
  second, a moving head: 1.8 mm at most between two samples, 30 mm before.
- **The next time leaves a trace**: `/var/log/quest1-map.log` has each absorbed step (one line a second at most) and counts the
  "slides", errors of 2 cm and more spread over 32 ms, which are not absorbed.
- **The room never leans** (2026-12-23, evening). Seen worn: the headset put on, and the whole VR world tilted, until it came
  right by itself. The log has it: two jumps absorbed as the headset was put on (3 mm and 2.4 degrees, then more), a correction of
  8.7 degrees, most of it sideways, and 50 s before it was back to none, because it only moves while the map tracks. The engine's
  frame is gravity-aligned whatever map it is in, so its idea of "down" is never to be corrected. The correction's lean is now cut to
  2 degrees when a jump is absorbed and goes to none at 2 degrees a second, with or without a target, turning about the head; its
  heading and place are absorbed as before. `q1room_test.c`, case 9: 8.7 degrees for good before, 1.9 at most and none within 1.5 s
  now. Not yet seen worn.

## The floor found by the cameras (2026-12-23)

On a fresh install nobody has set up a playspace: the default universe (standing = raw) leaves the floor wherever the
raw space has it, and since 2026-12-02 that is where the tracking started (`STAGE` 1.6 m up plus 1.65 m of
`QUEST1_EYE_HEIGHT` puts the raw floor 5 cm below the tracking's origin, about head height). The user stood in the
floor through the whole first setup. `QUEST1_EYE_HEIGHT` alone can't fix it: it shifts a frame whose origin is anywhere.

Only while no playspace is saved (the owner's rule), now:

- **Saved or not** is read from `chaperone_info.vrchap` once a second (`floor_height.h` `NothingSaved`): every universe
  with both zero poses the identity and no bounds, or the 1 x 1 m square that "Clear playspace" leaves. A floor height, a
  recenter or bounds in any universe is "saved", and so is a file that can't be read. `VREvent_ChaperoneRoomSetupStarting`
  stops the feature until SteamVR restarts, so the floor can't move under a setup in progress.
- **Until the floor is seen**, the head is put at the user's last eye height (1.65 m) when first worn, following it for
  6 s (`chaperone::Settle`).
- **The floor** comes from the room view's dense stereo (`Quest1FrameFloorDepth`), so only while the room view is shown:
  the setup is mostly done in passthrough, and nothing turns the depth on for this (nor with "passthrough depth" off).
  `floorheight::Finder` takes the cells measured in that update (not carried or filled), keeps those whose surface is
  within 35 degrees of level (from their neighbours in the grid), and counts them in 3 cm levels with the 0.2 m squares of
  ground and the sides of the head they were seen on. Updates count only when the head has moved 4 cm or turned 6 degrees.
- **The floor is the lowest level with a real extent.** From 1.35 m under the head: 0.8 m2 on 3 sides. Nearer (a seated
  user's floor, but also where a standing user sees a desk or a bed): 2.4 m2 on 5 sides and 60 updates. Never under
  0.65 m or over 2.15 m, never with more than a few points under it, and the same within 5 cm for 6 updates. A lower
  floor that shows within 300 updates corrects it once; then nothing runs any more.
- **Applied** as the driver's vertical offset (`Quest1FrameApply`), never a heading or a horizontal position, and nothing
  is written to the chaperone: Steam still sees no playspace and its setup works as before. A move of 10 cm or more waits
  for the dashboard to close or the headset to come off, 20 s at most. The offset is kept in
  `driver_quest1/floorBase`: a playspace saved afterwards is measured against it, so later starts use it unchanged. A
  playspace saved before this has no `floorBase` and keeps the 1.65 m it was drawn with.
- The eye height is now learnt only above a floor that is one (saved or seen): learnt from the standing height the head
  was put at, it would only teach that height back (the 2026-12-19 mistake again).

Measured off the headset (nothing here has run on it):

- `test_floor_height.cpp` (boxes ray cast into the grid's directions, made-up noise): floor within 1 cm standing in an
  empty room, seated at a desk, at a desk or a bed looking around, with a rug and a step, with noise and wrong matches
  under the floor, on a glossy floor, with the head on its side. With a floor never or hardly measured (plain lino), a
  desk or a bed is not taken for it. A saved playspace, one saved in the middle and a room setup stop it.
- `src/camtap/floor_eval.cpp` (rendered camera pictures through the real stereo, nominal calibration): eight positions,
  all decided, **2.5 to 5.1 cm under the true floor** (about 2.5 % of the head height: the stereo reads slightly far on
  these pictures). Not corrected: the headset's own calibration may differ.
- Cost: 0.02 to 0.06 ms an update on a PC core (p99 0.12 ms), so under 1 ms on the headset; nothing once decided.

Limits, and what only the headset can tell:

- A seated user's floor needs looking around (5 of 8 sides): on a sofa, with the seat and backrest hiding it, it stays
  undecided until they stand. Waiting is meant; the head stays at the standing height until then.
- With no floor measured at all, a large surface seen on five sides and 2.4 m2, or one 1.35 m or more under a very
  tall user's head, would be taken for it; the floor showing afterwards corrects it once.
- Worn: how long it takes in the real room and what the log says ("quest1 floor:" in vrserver.txt); the floor's error
  (touch the floor with a controller); whether the jump of the view bothers; whether vrserver sends
  `RoomSetupStarting` to drivers and writes nothing of its own into the default universe (the log would say "a playspace
  is saved" on a fresh install); what a real floor gives the stereo (dark, plain or shiny).

### The first worn start: the floor too low (2026-12-23)

Reported worn, first setup in SteamVR's Aurora, no playspace saved: the floor was too low. The log showed the standing
height set in the driver's first pose, 4 s before "proximity: worn", and no "quest1 floor:" line from the finder in 3 min
40 s worn, with the dense depth running at 30 updates/s.

- **The height was taken from a headset not on the head.** `Worn()` only tests `/tmp/quest1-panels-off`, which is not
  there before the panels were ever turned off; and the 6 s of following (`Settle`) were used up by that first call,
  whose time step was the whole uptime. The height the headset had on a table became the standing height. Reproduced by
  running the previous `chaperone_frame.cpp` against a made-up SteamVR (4 s on a table 0.7 m low, then worn): the head
  ended 2.35 m above the floor instead of 1.65. Now `floorheight::StandingHeight` takes it only with the proximity
  sensor covered (`/tmp/quest1-unworn` absent) and follows until the head has been still within 5 cm for 2 s (4 s at
  least, 30 s at most). The same run ends at 1.65 m. The finder and the anchored placement without a playspace wait for
  the sensor too.
- **Why the finder took no floor is not known**: nothing said it. The "0 floor" of the depth's log line is another thing
  (the stereo's optional floor prior, off). What can be shown off the headset is that the finder broke with a noisier
  depth than it was tuned on: after many updates the tail of the noise under the floor showed 0.8 m2 wide, and was taken
  as the floor (range noise 4 % per metre: 7 cm too low; 6 %: 25 cm) or refused for good. Now the level is climbed to its
  densest height, "something under it" counts from 25 cm down, and a height must stand out from those 24 cm over and
  under it. Same scenes: -0.4 cm at 4 %, undecided at 6 %. A noisy depth with the floor hardly measured (10 % of its
  cells) stays undecided as before; without the last rule it was taken 20 cm too high.
- **Precision.** 1 % of the head height is taken back from the stereo's far reading. `test_floor_height.cpp`: usual rooms
  +1.3 to +2.7 cm (made-up depth with no bias, so the correction shows as such). `floor_eval` (rendered pictures, real
  stereo): eight positions 1.1 to 2.3 cm under the true floor (2.5 to 5.1 before). With little floor measured (30 % of its cells) and noisy depth: up to +5 cm. The headset's
  real bias is not known.
- **The room view hidden**: while the floor is looked for, on a worn head, the camera computes the grid 5 times a second
  anyway (no mesh, no eye views), 3000 updates at most, some minutes. Nothing once a floor is found or with a playspace.
- **The log** says why there is no floor, after 20 s, 1, 3 and 10 minutes worn without one, 4 lines at most: depth updates
  given and counted, the rule that refused, the best level's size, sides, depth under the head and points under it.
- **Seated, the floor never seen**: the head is put at the last eye height (1.65 m by default), so a seated user's floor
  is drawn about 0.5 m too low (the safe side). The head's lowest positions bound nothing; a controller held under the
  drawn floor would only say it is lower still. Standing up does not move it; the finder does. A user taller than the
  assumed height, never seen a floor, has it too high by the difference.

Not checked: anything on the headset.

### The second worn start: seated, the floor half a metre too low (2026-12-23)

Reported worn, again a new installation: "spawned super high". This time the log says why (the start after it, the headset on the
head): "none after 60 s worn: 343 depth updates, 58 counted: too little of it seen; best level 0.9 m2 on 4 sides, 1.15 m under the
head, 0 % as many points under it". That is the floor, under someone on a chair. The head stayed at a standing 1.65 m.

- **On a chair, less of it is enough**: from 1 m under the head, with nothing seen under it, 0.8 m2 on 4 sides and 30 updates (2.4 m2
  on 5 sides and 60 before). A desk is nearer than that to a standing head; a bed is as far, but the floor beside it then shows
  under it. The rooms of `test_floor_height.cpp` that must not decide (a desk or a bed with the floor unseen or hardly seen)
  still don't.
- **Few cells are measured in an evening's light** (119 of 3072 in an update, 418 later), and fewer have measured neighbours to tell
  which way the surface faces. The neighbours measured by earlier updates now tell it too (`StereoDense::Known`); only what the update
  measured is counted. On a chair with 5 % of the cells measured: undecided after a minute before, found after 35 updates now,
  1.3 cm off.
- **Meta's frame changes in the middle of a first start**, when the first map is saved: the driver carries the room over
  (`chaperone_frame.cpp`), then went back to a height measured in the engine's first frame, whose origin is elsewhere. Without a
  saved playspace the height of the carry is now kept (`BaseAfterCarry`). Found by reading the code, not seen in a log.

Not checked worn.

### The third worn start: found, and never used (2026-12-23)

"The horizon is straight, the floor still too low." The log: after 20 s worn, 1.8 m2 of floor 1.15 m under the head, nothing under
it, on 2 sides ("seen on too few sides"); found after 171 s (1.30 m under the head), then not applied: a big move waited up to 20 s for
the dashboard to close, which is up through the whole first setup, and 18 s later the room setup began and shut the gate.

- **A guess comes first** (`Finder::Guess`): a level that lacks only ground, sides or views to be the floor (0.8 m2 and 2 sides are
  there, 1 m to 2.15 m under the head, a peak, nothing under it, the same 6 updates in a row) is used at once, 10 cm under what is seen
  (too low is hardly felt, too high is). The search goes on, another guess comes when the level moved by 12 cm, four at most, and the decided
  floor replaces it. In the synthetic room of that report: after 17 views. A bed whose surroundings are never measured can be
  guessed to be the floor, until something shows under it.
- **The dashboard holds a move back 4 s**, not 20.
- **A saved playspace is never touched**, by a guess either: `Gate` is shut with one, from the first read of
  `chaperone_info.vrchap` on, and during a room setup (`test_floor_height.cpp`). New: the file missing for a moment, as when it is written
  again, no longer counts as "nothing saved".
- **The eye height was learnt from the table.** Checked after a restart with the owner's saved room: the chaperone file and
  `floorBase` unchanged, and worn, the floor and the boundary exactly where they were. But `eyeHeight` had gone from 1.37 to 0.77 m: the
  panels stay on for a minute after a start, which counted as worn. It places the head only in a room that is not recognized, whose
  floor would then have been too high. It is learnt with the proximity sensor covered only now (`test_chaperone_anchor.cpp`).

## The head's angular rate turned with the room (2026-12-24)

q1trackd applied the room's correction C to the head's angular rate as it does to its linear one. libossdk gives that rate in the head's
own frame (measured 2026-11-03: Monado turns it to the base frame itself), so it does not change with the room. With C turned by an
angle about the vertical, that much of a nod's rate became a roll in every prediction made from it (the warp's, SteamVR's, the PC's):
a nod of 115 degrees/s, 50 ms ahead, was 4.4 degrees off with C at 45 degrees, 8.1 at 90. C is under a degree in a room that is
recognized (0.0 to 0.6 in the owner's logs), and large once a frame jump is carried (95 degrees seen on 2026-12-01).
`room_apply_head` leaves the angular rates alone (`test_room_head.c`); the controllers' are in the tracking space and are still turned.
q1engines' fallback pose for the hands took the turn back and used the rate in the wrong frame: corrected with it. Simulated; not yet
run on the headset.

## The walls faint for nothing (2026-12-27)

"I have no chaperone any more." Two faults of ours, and a button of SteamVR's that says less than it seems to:

- **A submap tried in vain counted as a loss.** Beside the submap it tracks, the engine tries others every second or so: "Starting map
  tracking on map", then "Validation failed after 0.04 seconds of bad frames. Switching from Validating to NoTracking". `q1anchord` took any "to
  NoTracking" for a loss. That evening map-state was `lost` for as long as the headset was worn, with 2 of 2 anchors within 1 mm. The rule played
  again over the log of 2026-12-23 to 27: 923 losses before, 113 with only "from Tracking to NoTracking" as one and "from Validating to Tracking"
  as its end. Worn from 01:34:24 to 01:36:20: 113 s of 116 lost before, none now.
- **A real loss in the saved map** hid them too, whatever the anchors said: worn, 2.5 minutes, the anchors within 1 mm, no jump of the frame. It is
  `bad` now, for which the driver asks the anchors (`chaperone_show.h`). In another map it stays `lost`.
- **The bar's playspace button shows the walls from Steam's page only.** The owner looked for them with it, as it forces them wherever one stands, and
  after a visit to the VR settings it no longer did, until SteamVR was started again. In the dashboard's own code (`systemui.js`,
  `shouldForceBoundsVisible`) a request to force them counts while the page it was made for is the active one, and the button makes its own for
  `valve.steam.gamepadui.main`: with the VR settings (`system.settings`) as the active page it does nothing. That is Valve's, and it stays. Recorded
  worn (`IVRChaperone::AreBoundsVisible`): visible twice by the button, not once after the settings.

**Hidden is not invisible.** vrcompositor takes an alpha under 80 for 80: the walls "hidden" with 0 are drawn at 31 % instead of 60 %. It follows the
setting live (its colour read in its memory: 0.31 and 0.60 as the driver writes it).

To know before the next hunt: without the button the walls show within 0.7 m of an edge (`CollisionBoundsFadeDistance`), fading in, and not while
SteamVR's "bubble" holds (vrcompositor.txt, `[ChaperoneBubble]`: 40 cm of movement or 5 s end it). `AreBoundsVisible` says no with the headset on a table,
whatever the state: only worn does it mean something.

Checked worn: a second after a put-on the walls were at 60 %, and stayed so while the engine's tries failed; the owner then had no more trouble with
them. Not checked worn: a real loss with the second rule.
