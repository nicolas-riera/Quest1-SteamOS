# Steam Frame performance features in Steam's quick menu

What the Frame's Performance tab offers and how each item reaches this headset. Static analysis of the Frame image
0.5.9 (`/usr/share/steamos-manager/devices/steam-frame.toml`, steamos-manager 26.4.1), Steam's `sp.js`, `steamui.so`
and `steamclient.so` (arm64 client of 2026-11), and SteamVR's dashboard script. Tags: [H] shown by a file or string,
[I] inferred.

State on the headset (user, 2026-11-17): the Performance tab shows in the quick menu (it needs the gamescope spoof
below); the profile slider is hidden on purpose (the Quest 1 stays in its performance profile). Not yet checked worn:
the manual GPU clock, the overlay. Motion smoothing is not ported: its switch is hidden (2026-12-22, below).

On the Frame (`ON_FRAME`) the tab shows a "System profile" slider and a Basic/Advanced view toggle. Everything below
is in the **Advanced view**, in three groups:

| Group | Items |
| --- | --- |
| Common | Manual GPU Clock (toggle + slider) |
| Non-VR | Performance Overlay Level (0-4), Frame Limit, Disable Frame Limit, scaling filter, FSR |
| VR | Show Perf Overlay in VR, Record VR Performance, Record Tracking, Refresh Rate, supersample, motion smoothing |

## Manual GPU clock (steamos-manager)

- [H] Steam talks to `com.steampowered.SteamOSManager1` (gdbus object manager client in `steamui.so`). The toggle
  shows when `is_manual_gpu_clock_available` is true, the slider's range is `manual_gpu_clock_min/max` in MHz; it sets
  `GpuPerformanceLevel` ("manual") and `ManualGpuClock` on `GpuPerformanceLevel1`. With no daemon Steam logs
  `SteamOSManager: daemon not present` (it did here).
- [H] On the Frame the daemon is Valve's steamos-manager, configured per device by a toml: a `devfreq` GPU
  (`sysfs_path` of the GPU's devfreq directory, `min_freq = 500`) and three custom performance profiles (cpufreq
  `max` per policy, `gpufreq_limit`), no TDP and no fan entries.
- Here: `device/q1-steamos-manager.py` (installed by `device/holo-frame-perf.sh`) serves the same interfaces on Steam's
  session bus and writes KGSL's `devfreq/min_freq` and `max_freq` (manual = both at the chosen clock, snapped to
  `available_frequencies`; auto = 257 MHz to the top; `low` and `high` pin the ends) and the CPU clusters'
  `scaling_max_freq`. `PerformanceProfile1` is not exported: without it the quick menu shows no profile slider
  (user, 2026-11-17: on the Quest 1 the headset is best left in its performance profile). The daemon tells systemd it
  is ready once its name is on the bus (Type=notify) and steam.service is ordered after it.

## The Performance tab itself: a gamescope spoof

- [H] In VR the quick menu shows its Performance tab only when the web UI's `IN_GAMESCOPE` is true (steamui.js:
  `(!IsAnyVRWindow || IN_GAMESCOPE)`), and steamui.so computes it from one `Plat_IsGamescope()` call (libtier0_s.so:
  `getenv("GAMESCOPE_WAYLAND_DISPLAY")` not empty). Setting that variable for the whole client sends its other ~17
  callers down gamescope paths (Remote Play's capture, Wayland, X atoms).
- `src/gamescopeid` (`libquest1_gamescopeid.so`, preloaded into Steam by `steam.service.d/q1-perfhud.conf`) answers
  yes to that one call site only (`GAMESCOPEID_TRUE` overrides, `GAMESCOPEID_LOG` lists every caller with its answer)
  and forwards every other call. It was an offset (`steamui.so:1009604`) that the client of 2026-12-16 moved to 10656d4,
  and the tab was gone: since 2026-12-17 the site is found by the question asked just before it
  (`config_site.h`: `Plat_ShouldUseSteamDeckClientBranch`, unique among the 57 callers in both clients). If
  the tab disappears after an update all the same, read the callers from the log. Checked (2026-11-17): only that site
  answers 1; the tab shows, and so does the time zone setting (another `IN_GAMESCOPE` item).
- 2026-12-03: `IN_GAMESCOPE` also turns on the OverlayStore's "VR on SteamOS" path in the web UI (sp.js,
  `get isVROnSteamOS(){return this.m_bVRMode && IN_GAMESCOPE}`): one OpenVR dashboard overlay browser per running app
  (`vroverlay_uid<appid>`), which the Frame's gamescope composites and which here went to vrcompositor; closing a
  streamed game crashed steamwebhelper through them. `q1-steamui-patch` (device/q1-steamui-patch.py, a unit of
  holo-frame-perf.sh) keeps that path off: through Steam's CEF remote debugging (127.0.0.1:8080, enabled by the
  `.cef-enable-remote-debugging` file its unit creates), it shadows the OverlayStore's `OnVRModeChanged` with one that
  always passes false, in the SharedJSContext, re-applied whenever the context reloads. Checked: `IN_GAMESCOPE` true
  (the tab shows), `isVROnSteamOS` false, no per-app overlay browser created when a game starts. vrcompositor's own
  abort on stream start/close still comes (docs/todo.md): it is not this path.
- 2026-12-05 (issue #6: the VR keyboard typed nothing in Steam's own fields, e.g. the library's search; the desktop
  and the other overlays were fine): also `IN_GAMESCOPE`. sp.js sends each key with `I(key)`: when the keyboard
  dispatches to SteamVR, `SteamClient.OpenVR.Keyboard.SendText`, except when `IN_GAMESCOPE` is set and the keyboard
  is open for one of Steam's own windows (`D()`: `bDispatchEventsToSteamVR && !(IN_GAMESCOPE && <a Steam popup's
  overlay key>)`); then `SteamClient.Input.ControllerKeyboardSendText`, which steamui.so types with XTest into the X
  window that has the focus (gamescope gives it to Steam's window on the Frame). Steam's display here is an Xvfb with
  no window manager, its VR pages are off-screen browsers and the X focus is None: the keys went nowhere (a test
  window that took the focus got them; giving it to any of Steam's own X windows did not reach the page).
  `q1-steamui-patch` now also wraps `ControllerKeyboardSendText` in the SharedJSContext: while the VR keyboard is
  open and dispatches to SteamVR (status from `OpenVR.Keyboard.RegisterForStatus`, which takes several listeners),
  the key goes to `OpenVR.Keyboard.SendText`, with Enter, Backspace and the arrows mapped as `I()` maps them without
  `IN_GAMESCOPE`; otherwise to the original (XTest). Checked over CDP after a Steam restart: search field focused,
  keyboard opened by Steam's own `Keyboard.Show()`, a click on the keyboard page's `t` key typed `t`, Backspace
  erased it, the keyboard closed and opened again; with it closed the call still goes to XTest. Desktop mode and
  apps' overlays never take that path (their overlay key is not a Steam popup's). Checked worn 2026-12-15 (user):
  typing works in Steam's search field and in a Wi-Fi password.
- 2026-12-26 (the owner, then a tester at the Wi-Fi password: the keyboard types nothing until it is closed and opened again): the patch above went by
  the last status it was told, and Steam tells it only when the keyboard opens or closes. Of a keyboard that was open already as the patch ran (Steam's page
  is loaded again now and then, above all in the first setup) it knew nothing, and sent the keys to XTest. Made again on the headset by
  putting that status back to "closed" with the password dialog open: no key arrives, and all do once the keyboard is opened again. A key now goes to
  SteamVR unless the page was told that this keyboard types elsewhere. That it is what the two saw is likely, not proven: neither has a log of the moment.
- 2026-12-21: Wi-Fi from Steam's UI and its first-run setup could not connect to a protected network. In Frame mode
  the UI gives a new profile `band_filter` "no6" ("Limit Connection to Lower Bands"), which the image's
  NetworkManager 1.54.2 rejects (`802-11-wireless.band: 'no6' is not a valid band`), so no profile was saved
  (docs/rootfs-build.md). `q1-steamui-patch` now also drops that protobuf field from
  `SteamClient.System.Network.Device.Connect` and `SetOptions`; the Quest 1 has no 6 GHz radio. Checked: the hook in
  node on both message shapes (`tests/test_steamui_patch.py`), and on the headset that NetworkManager takes the
  profile without the field; Steam's Connect was not clicked again after the patch.
  2026-12-22: `SetOptions` takes the device's id first and the message second, so the "Limit Connection to Lower
  Bands" switch still sent "no6"; the hook now looks at the right argument, and copies the fields it keeps instead of
  encoding them again. Checked in the live client with recorders under the hook: the switch's own `SetBandFilter('no6')`
  gives `(int, message)`, "no6" gone from it and from a `Connect`; a network joined through the UI was not tried.
- 2026-12-22 (issue #137): the USB link to the PC was a network for Steam. "Wired connection 1", connected, was in the
  list, and with the Wi-Fi off Steam still said it was connected: the first-run setup went past its network step, then
  could not sign in. NetworkManager is not the cause: usb0 is unmanaged (our `unmanaged-devices`, and udev's rule for USB
  gadgets), there is no wired profile, and Steam lists it all the same. `no-auto-default=*`, usb0 unmanaged by name and
  our file sorted last (PR #159), tried on the headset with the cable in, changed nothing in the list. With the cable out
  the entry may not show, so test with it in. Steam's store ignores the devices whose `isLoopback` is true, in the list
  and in "connected": `q1-steamui-patch` makes it true for 192.168.77.1 too. Checked on the headset, cable in: the entry
  is gone; Wi-Fi off, "connected" is false (true before); Wi-Fi back, true. Not checked: the first-run setup itself.
- 2026-12-22 (issue #59): the quick menu's "Motion Smoothing" switch did nothing, SteamVR's motion smoothing not being ported
  to this headset. The tab draws it when `motion_smoothing_value` is in SteamVR's `hmd_settings` message, which SteamVR
  always fills. `q1-steamui-patch` takes that field out as Steam reads the message; the other settings are as before.

## Performance overlay

- [H] The Non-VR overlay level makes Steam (`systemperfmanager_linux.cpp`) write `<Steam>/config/mangohud.conf`
  (`preset=<level>` when `STEAM_MANGOAPP_PRESETS_SUPPORTED` is set) and run `mangohudctl`; mangoapp is a gamescope
  client (`--mangoapp` in the Frame's `gamescope-session`). It only works when the client's environment has
  `STEAM_USE_MANGOAPP`.
- Here: gamescope cannot run (needs Vulkan 1.3). `src/q1perfhud` (`q1-perfhud.service`) reads the same file and
  draws a head-locked SteamVR overlay: 1 = FPS, 2 = + frame times and reprojection, 3 = + GPU/CPU load, clocks and
  temperatures, 4 = + RAM, battery, dropped frames. `steam.service.d/q1-perfhud.conf` sets the environment.
  2026-12-15: its GPU load (and q1-led's `load` effect) read `gpu_busy_percentage`, which is 0 % whenever the panels
  are on (devfreq's polling stops under the performance governor Monado sets) and a random 0 or ~50 % when they are
  off. Both now take the busy time from `gpu_clock_stats` over the wall time, as src/ksysgpu does (docs/desktop.md).
  Sampled every 2 s over a 90 s panels-on window: 54-58 % from `gpu_clock_stats`, 0 % from `gpu_busy_percentage`;
  `gpubusy_accum` stayed frozen for the whole window and took the 90 s in at the panels' end.
  2026-12-27: its GPU time a frame is the kernel's busy time (`src/q1perfhud/frame_gpu.h`, issue #259). SteamVR's own figures miss most of the work here. On the dashboard they said 9.3 ms of 11.1 with the GPU 41 % busy; in Beat Saber
  0.3 ms for the game and 0.1 for SteamVR with the GPU 70 % busy: a Quest game's drawing is on another queue than the one SteamVR times, and Monado puts the picture together.
  Beside the kernel's counter over the same 7 s: on the dashboard 38 % and `GPU 4.2` to `4.4 MS` of 11.1, in Beat Saber 63 % and `8.4` to `9.0 MS` of 13.9. The line `REPROJ` is still SteamVR's count: 30 to 57 % in that game while the
  layer counted 1 to 19 repeated pictures in 5 s, so it says little for a Quest game.
- **2026-12-29: the Frame's own mangoapp** ("couldn't you just make the MangoHud that Steam includes work?"). gamescope does not run here, but mangoapp needs little of it: a System V message for each frame, and somebody
  who puts its window over the game. `q1-perfhud` does both (`src/q1perfhud/mangoapp.h`): it starts mangoapp on a display of its own (Xvfb) with Steam's `mangohud.conf`, tells it of SteamVR's frames four times a second in one go, and its window,
  see-through as it is, is the overlay's texture. So the four levels look as on a Frame; what q1-perfhud drew stays for a headset that does not have mangoapp yet, or where it does not start.
  - The program and eleven libraries it was made with (its C library too, Holo's is older) come from the Frame's image, 7.5 MB, some 10 MB of its chunks (`installer/sources.json`, `frame_hud`; `installer/parts.py`, `frame_hud()`), into
    `/usr/lib/quest1/mangoapp`. An install goes on without them, and the headset gets them later by itself.
  - The chip: MangoHud knows this GPU's driver (kgsl) but reads its temperature as 0, since it only looks at files with an underscore in their name, and `temp` has none. It is shown an AMD chip instead: `q1-mangoapp-sys` makes a copy of
    `/sys/class` in `/run/q1-mangoapp` with such a chip, one processor sensor and the battery, the unit binds it over the real one for these processes alone, and `q1-perfhud` writes the values: the busy time of above, the real clock and temperatures, kgsl's memory.
  - Its frame times are the panels' periods that each picture was on show. SteamVR counts a game's frame that is a little late twice for the one before and never for itself; our layer shows it in its own time, so each gets its period
    (`MangoFrames`). In Beat Saber the graph was all spikes without that, with 71 different pictures a second.
  - What it sets by itself on a Frame (it knows one by its display's name) is added to its file: no fan, no power, no list of network interfaces, FEX's numbers at level 4.
  - Measured in Beat Saber's menu [M], nobody wearing it: 71.8 pictures a second with the overlay hidden, at levels 3 and 4 and hidden again, 71.4 at level 1; level 3 said 72 FPS, GPU 61 % at 710 MHz and 54 C. All of it costs 7 % of one CPU at level 1, 14 at 2, 16 at 3
    and 24 at 4 (mangoapp draws on the CPU: 19 to 65 % at its first size, 1280 x 800 ten times a second, so its window is only as large as each level needs), and 130 MB while it is shown, nothing when it is hidden. Not worn yet: its place and size in the view.
- [H] "Show Perf Overlay in VR" is SteamVR's own graph (`perfcheck/perfGraphInHMD`, `DrawPerfGraph` in
  vrcompositor).
- **2026-12-30: on the window of a flat game, and in VR only when asked** (the owner, worn, in Terraria: the overlay came whatever the switch for VR said, was not on the game and
  did not tell of its performance). On the Frame gamescope draws it over a flat game. Here it always hung before the eyes, with SteamVR's own frames. Now:
  - over a window that q1apps shows, it lies at the window's top left corner, a pixel for a pixel, and tells of that application: q1apps notes when each of its pictures comes (`src/q1desktop/app_frames.h`,
    a file in the user's runtime folder), q1-perfhud tells mangoapp of them. Terraria's menu: 24 FPS and 40.9 ms on it, 25.2 pictures a second counted beside it;
  - anywhere else it is before the eyes, and only with the switch on. SteamVR's own graph comes with that switch too.
  - q1-perfhud hands its picture on (`AppHudPage`) and q1apps draws it into the window's own picture (`src/q1desktop/hud_over.h`), on the CPU for what comes from X, on the GPU for a window whose frames come directly.
    Where the window is seen, the overlay is. While it is on, such a window's image is copied once more before SteamVR gets it; without it, it goes to SteamVR as it is, as before.
  - Two other ways failed, and SteamVR called both "visible". An overlay 1 cm before the window: SteamVR draws its menu's windows after all others, so it was behind the window for the owner. A subview of the window: worn, nothing
    was there, over Terraria and over Geometry Dash. A subview with its width and mouse scale given did show on a small test window with plain pictures, not on these.
  - **What did not prove anything**: white pixels counted in the panels' picture with the overlay and without it (327 and 336 in the eyes, none without). The game's own picture and the surroundings change between two
    pictures. What does: the game stopped (`SIGSTOP`), and a magenta picture in the overlay's place. As a subview, 13 to 16 such pixels, as many as without it. Now a full rectangle at the window's top left corner, gone with it. (The panels' picture is upside down: that
    corner is at the lower right of it.) Then the real overlay at level 3 from Steam's own file, over Geometry Dash, there too. Levels 1 (28 x 33 pixels), 2 and 4 were handed on, and not looked for on the panels.
  - Costs, in Geometry Dash's menu with nobody wearing it: q1apps 16 -> 23 % of one CPU at level 3, the X server 7 -> 12 %, over 5 s each, once.
  - Beside the first try (the overlay of another process, moved between the window and the eyes) vrcompositor's GPU context had 40 page faults in 20 s, while it was worn. Their cause is not known. None since.

## 2026-12-21 A game that fails to start no longer stays in the dashboard

User: Open Brush did not start (Steam showed Play again), "but it still shows in the dashboard as if it was running and
can't be closed". Its launch had ended after 3 s (Lepton needs podman, issue #94). What SteamVR kept, read with a small
OpenVR client: scene state "Starting" and the launch wrapper's pid, dead. vrserver forgets an application's pid only
when a process that had connected to it disconnects; this one never connected, so any game that dies early (a missing
library, Proton or Lepton failing) stays until SteamVR restarts. `CancelApplicationLaunch` ends "Starting" and leaves the
dead pid: the application still counts as running.

`q1-perfhud` now ends such launches (`src/q1perfhud/launch_watch.h`), as it is always connected to SteamVR: on
`VREvent_SceneApplicationStateChanged` it takes the starting application, checks its pid twice a second, and once that
process has been gone for two looks it runs itself as `--end-launch KEY PID`, which cancels the launch, declares itself
to be the application (`IdentifyApplication`) and leaves: vrserver sees that process go and clears the application.
No call to SteamVR while a game runs or when nothing was launched.

Checked on the headset, Open Brush launched again through Steam: "Starting" at 4.0 s, cleared at 7.0 s (state None, pid
0), where it stayed stuck before. Not checked: a game that runs normally (none does on the headset yet); the unit test
covers it.

## 2026-12-27 A closed game leaves the dashboard (issue #225)

Worn, 2026-12-26: "its panel stays in the dashboard, it goes in the end, but that can take very long". It is no panel of SteamVR's (`vrcmd --overlays` has the same list before and after) but Steam's own page, which goes on with "Resume" and "Exit game" for the game that has ended.

**Cause** [M, read in the page of client 1798075442]. `SteamUIStore.ScopeRunningApps` keeps an application among the running ones while its state is running or launching, "or because it has a focusable window". The Steam client tells the page of the windows of each application, and for one in VR that is `[0]`: no window. The page counts the entries of that list.
Nothing takes the 0 back when the game ends, so the game stays, though its state is "ready to play" by then. A restart of SteamVR did not take it away, one of Steam did. On the Steam Frame gamescope tells of the windows; whether it happens there is not known.

**Fix.** `q1-steamui-patch` has a ninth part: `BHasAppWindow` counts the windows that have a number. A game that has a real one is kept as before.

Beat Saber (Encore), started and closed from Steam, one start of Steam, panels lit, nobody wearing it [M]; its processes were gone 2 to 3 s after the closing each time:

| | as Steam is | with the part |
| --- | ---: | ---: |
| still a running game for the page | after 20 s; in another run after 40 s, and after a restart of SteamVR | gone at the look after 3 s |

## Frame limit

- [H] The Non-VR "Frame Limit" belongs to Steam's gamescope controller (X atoms such as `GAMESCOPE_FPS_LIMIT`,
  `is_app_refresh_rate_supported`): not available without gamescope.
- [H] In VR the Frame's equivalent is the Playtime profile: vrserver, vrcompositor and the driver read
  `steamvr/performanceSteamOSManagerCustomProfile`, `powersaveSteamOSManagerCustomProfile` and
  `powersaveResolution`, `powersaveFovScale`, `powersaveFramesToThrottle`, `powersaveRefreshRate`; the dashboard's
  "System profile" slider appears when both names are set. Not set here (no profile slider, see above).
- The "Refresh Rate" slider needs several rates from the driver (`Prop_DisplayAvailableFrameRates_Float_Array`): Samsung's
  panels give 60, 72, 80, 90 and 104 Hz, AUO's 60 and 72 (docs/direct-scanout.md, "90 Hz", "104 Hz", "60 Hz").
