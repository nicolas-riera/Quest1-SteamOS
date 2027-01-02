# Desktop mode

## How the Steam Frame does it

- Steam's "+" menu lists the `.desktop` entries Steam can launch. `deckard-nested-desktop.desktop` (package
  `steamdeck-kde-presets`) is the "Desktop" entry: `X-Steam-Special=Desktop`, `Exec=steamos-nested-desktop`.
  The same package ships `NoDisplay=true` copies of developer tools' entries (Qt Designer, Linguist, Assistant,
  qv4l2, qvidcap, qdbusviewer, htop, xterm...) in `/usr/local/share/applications`, which keeps them out of the menu:
  the menu shows Desktop and the apps the user installs (Flatpaks from Discover, `Apps.ListFlatpakApps`).
- `steamos-nested-desktop` makes a nested `XDG_RUNTIME_DIR`, shares PipeWire/Pulse with the main session, shadows
  `kwin_wayland_wrapper` to add `--width 1280 --height 800 --no-lockscreen`, and runs
  `dbus-run-session startplasma-wayland`: kwin_wayland nested inside the gamescope Steam runs in.
- gamescope's OpenVR backend shows each window of an app Steam runs as the SteamVR overlay
  `valve.steam.desktopgame.<appid>` (`--vr-app-overlay-key`), which the dashboard ties to the running app
  (`strGameOverlayKey`). Its overlay options: physical width 2.67 m, control bar with keyboard, click
  stabilization. `valve.plasma.desktopmode` is the overlay of the Frame's other desktop path, a whole Plasma
  session (`plasma-session.target`, `steamvr-nested-desktop.service`), for which the dashboard's
  `bareSessionMode` becomes "desktop".
- Look: `steamos-set-plasma-theme` sets the look-and-feel `com.valve.vapor.deck.desktop` (Vapor colours, Breeze
  Dark icons, the "Steam Deck Logo Default" wallpaper, the Steam Deck logo on the launcher, set by its plasmoid
  setup scripts when Plasma creates a user's desktop).

## On the Quest 1

Everything above is the same, except gamescope:

- gamescope 3.16 needs Vulkan 1.3 with DRM format modifiers, dma-buf import and `VK_EXT_physical_device_drm`; the
  Adreno 540 blob is Vulkan 1.1 without them ("failed to find physical device"). Emulating those would be far more
  code than what gamescope does here.
- So `steamos-nested-desktop` (`device/steamos-nested-desktop`, the Frame's script with "Quest 1" parts) starts an
  Xvfb of kwin's size, kwin_wayland draws its window into it (X11 backend), and `q1desktop` (`src/q1desktop`) plays
  gamescope's part: it creates the overlay with gamescope's key and options, copies the rows XDamage reports as
  changed from Xvfb's framebuffer file into a Vulkan image (only while the overlay is visible), and turns the
  overlay's mouse, scroll and keyboard events into XTest input. Closing the overlay from its control bar ends the
  session.
- One desktop at a time: Plasma takes a while to come up here and the headset reacts slowly meanwhile, so the
  "Desktop" entry gets clicked again and again. A second run of the script used to clean up the first one's
  `XDG_RUNTIME_DIR` (kwin: "Could not create wayland socket", a black overlay); a lock now makes it signal
  `q1desktop` (SIGUSR1: show the dashboard on the desktop's overlay) and exit. Only the script holds the lock
  (its children get `9>&-`), and closing the desktop ends every process of the nested session, found by its
  `XDG_RUNTIME_DIR`: `kcminit` leaves Plasma's process group, outlived the desktop (stuck once kwin is gone)
  and kept the lock, so every later launch showed nothing (user, 2026-11-05).
  `q1desktop` starts with SIGUSR1 ignored (its handler comes after SteamVR's init, seconds later): a click in
  that window used to end it, and the desktop with it. A launch that finds the lock taken but no `q1desktop`
  (the last desktop was just closed and is still ending) waits for the lock (20 s) and opens a new one
  instead of being lost. Plasma's own menu lists "Desktop" too: launched from inside the desktop
  (`XDG_RUNTIME_DIR` ends in `nested_plasma`) the script exits at once; it used to start a second desktop inside
  the first (its overlay refused, `VROverlayError_KeyInUse`), which upset the running one (user, 2026-11-07).
- A click in the "+" menu's first ~3 s after it opens was lost (user, 2026-11-07: still several clicks): Steam
  answered `Apps.LaunchNonSteamApp` in 1.9 ms without launching anything while it was loading the entries' icons.
  Each icon load runs a glycin loader in a bubblewrap sandbox, and every one failed ("Can't mount devpts on
  /newroot/dev/pts": the kernel lacked `CONFIG_DEVPTS_MULTIPLE_INSTANCES`, kernel/steamos.config), so the menu
  also had no icons. Timeline of one launch (2026-11-06, Steam's `LaunchNonSteamApp` called directly):
  the overlay is shown, black, after 3 s, KDE's splash spinner is on it at ~5 s, Plasma's desktop at ~14 s.
- Steam passes its own environment on: our Vulkan shim first in `LD_LIBRARY_PATH` and Steam's runtime after it.
  Every Qt program probes Vulkan, and the shim without libhybris' TLS preload crashed them (ksplash, kded6, the
  portals; plasmashell never came up, a black desktop). The script starts Plasma with the system's environment
  (`q1desktop` keeps the Adreno's). Plasma's shell is then up ~10 s after the click.
- The Frame's `steamdeck-kde-presets` is not in Holo's repositories: the installer copies its files out of the Frame
  image (`installer/parts.py`, frame step, by the package's own file list), except the Frame's
  `steamos-nested-desktop` (ours is in `/usr/local/bin`, first in `PATH`). `device/holo-desktop.sh` sets the
  look-and-feel like `steamos-set-plasma-theme`.

## Known limits

- q1apps waits for vrdashboard before it connects (2026-12-12), at most 60 s. If the dashboard is still missing
  then, q1apps starts it inside its own cgroup, and the next exit of q1apps takes the dashboard bar down until
  SteamVR restarts. Not seen since the wait. Since 2026-12-19 the wait is skipped when both SteamVR dashboard
  switches are explicitly false and quest1-frame-dashboard.service is inactive or failed (nothing would open the
  dashboard); an unreadable, partial or true setting, or a unit that is still up, keeps it (device/holo-desktop.sh,
  `q1-wait-dashboard`). Not yet measured on the headset.
- Memory: Plasma with an app or two holds next to Steam and SteamVR since 2026-12-22 (end of this page). A stream as well
  was not tried: 4 GB are short for it.
- The desktop's OpenGL is on the Adreno through Mesa's Freedreno since 2026-12-30 ([freedreno-kgsl.md](freedreno-kgsl.md)); until then, and in the
  measurements of this page, llvmpipe drew everything but the Flatpak Chromium, which draws through Vulkan ("Chromium: the GPU and hardware
  video" below).
- The keyboard types through the X keymap: characters missing from kwin's layout can't be typed.
- Discover installs Flatpaks system-wide, through flatpak's system helper and polkit. SteamOS's rule allows it to wheel
  members in an active local session; here steamos has no seat session and is not in wheel, so our polkit rule
  (device/holo-frame-mode.sh) grants it Flatpak's actions (except overriding parental controls).
- CPU priority (2026-11-09): the desktop, everything started from it, and Discover's installs (flatpak's system
  helper and PackageKit, drop-ins from device/holo-desktop.sh) run at nice 10, and kwin without its real-time main
  thread (`setpriv --no-new-privs` cancels its `cap_sys_nice` file capability). Before, Discover installing a flatpak
  with the system monitor open (load ~18) took vrcompositor down to 50-55 fps, an image jump at each missing frame;
  after, 70-71.8 fps at load 21. The desktop itself may lag instead.
- Flatpak apps and kernel 4.4 (2026-11-09: Chromium installed by Steam's "Install Chromium" did not start, from
  the desktop or from Steam's "+" menu):
  - flatpak gives every app's bwrap `--disable-userns`, which writes `/proc/sys/user/max_user_namespaces` (Linux
    4.9+): "bwrap: cannot open /proc/sys/user/max_user_namespaces". `device/quest1-bwrap` (FLATPAK_BWRAP, set for
    system services, user units and shells by device/holo-desktop.sh) drops that option and its
    `--assert-userns-disabled`, also from the arguments flatpak passes in a file (`--args FD`). Apps may then
    create nested user namespaces, as with older flatpak releases. Steam needs a restart to get the variable.
  - Chromium's own sandbox (zypak, `flatpak-spawn --sandbox`) runs a bwrap inside the app's user namespace, which
    maps only the user: 4.4's devpts refused to create `ptmx` without a root in the namespace ("Can't mount devpts
    on /newroot/dev/pts: Invalid argument"). kernel/devpts-ptmx-owner.patch gives `ptmx` to the mounter then, as
    upstream does.
- System Monitor (and anything else using libksysguard's process list) aborted at start: its GPU plugin sizes a
  vector with `drmGetDevices2()`'s result, an error when `/dev/dri` is missing (no DRM here). device/holo-desktop.sh
  creates an empty `/dev/dri` at boot (tmpfiles.d). Its sensors (CPU, memory...) were all missing: ksystemstats
  read `/proc/cpuinfo` block by block up to an empty line and spun forever on the last one, Qualcomm's "Hardware"
  line with no empty line after it; kernel/cpuinfo-blank-line.patch adds one.
  Its GPU tile stayed empty: ksystemstats' GPU plugin only finds DRM GPUs of AMD, Intel or NVIDIA. src/ksysgpu is a
  plugin with the same id and the same sensor names (`gpu/all/usage`, `gpu/gpu0/usage`, `coreFrequency`,
  `temperature`, `usedVram`) read from kgsl's sysfs (busy %, clock, temperature, `page_alloc` as used memory, the
  RAM as total since it is shared). It lives in `/usr/local/lib/qt6/plugins` and ksystemstats gets that path first
  (`QT_PLUGIN_PATH`: a drop-in of `plasma-ksystemstats.service`, and steamos-nested-desktop for the desktop's own
  bus); KDE loads the first plugin of an id, so KDE's files stay as they are.
  2026-12-05: the usage showed 0 % all the time with the headset worn. kgsl's `gpu_busy_percentage` is only
  refreshed by devfreq's polling, and the `performance` governor that Monado sets while the panels are on never
  polls (the file is also zeroed when read while the GPU sleeps). The usage is now the busy time from
  `gpu_clock_stats` (reading it reads the GPU's busy counters, whatever the governor) over the wall time between two
  updates. Checked on the headset with kstatsviewer: 4-6 % with the panels off, under either governor.
- USB drives (2026-12-05, user: an exFAT key "cannot be mounted"). Two causes. Linux 4.4 has no exFAT driver (5.7)
  nor NTFS (ntfs3, 5.15): tools/build-native.sh builds the FUSE ones from their release tarballs (hash-checked),
  fuse-exfat 1.4.0 (against fuse3, which flatpak brings) and ntfs-3g 2022.10.3 (its own FUSE, one static binary),
  and device/holo-desktop.sh links them as `mount.exfat`, `mount.ntfs` and `mount.ntfs-3g`, the helpers
  `mount -t <type>` runs, which is how udisks mounts. And udisks refused every drive whatever its file system:
  the desktop and Steam run without a logind seat session, so polkit never sees steamos as an active local user. A
  polkit rule (`50-quest1-removable.rules`) lets steamos mount, unmount, eject and power off removable drives, not
  the headset's own storage (`filesystem-mount-system`: its partitions are HintSystem). Checked on the headset: the
  user's exFAT key mounted from Dolphin, files owned by steamos; an NTFS image (mkntfs, on a loop device) mounted by
  udisks, a file written and read back, unmounted.
- fastfetch, for the terminal (2026-12-24): Holo's repositories have no package, so tools/build-native.sh puts the
  project's own arm64 release (2.73.1, MIT, hash-checked) in our archive. Its detection named the SoC's board as the
  host, "mtp" as the CPU and llvmpipe as the GPU (no DRM here), so device/holo-desktop.sh writes
  `/etc/fastfetch/config.jsonc` with the three spelled out; a user's `~/.config/fastfetch` comes first. Checked on the
  headset (installed by hand, over ssh): the three lines right, 0.07 s.
- Apps from Steam's "+" menu start on Steam's own X display (`:1`, Xvfb), which nobody sees: Steam launches them
  as they are, and on the Frame gamescope shows each one as an overlay. That display is also what Remote Play
  streams from the headset; on the Frame it shows the VR view. Steam also had no session bus
  (`DBUS_SESSION_BUS_ADDRESS`), so Flatpak apps it launched failed ("Failed to get portal proxy"): steam.service now
  sets it (device/holo-steam-session.sh), and user units get `DISPLAY=:1` (environment.d) for the portals.

## Apps from Steam's "+": q1apps

`q1apps` (src/q1desktop/q1apps.cpp, quest1-apps.service, started with SteamVR) does for `:1` what gamescope does on
the Frame: every app gets its own SteamVR dashboard overlay (tab with the app's name and icon), side by side in the
dashboard like on the Frame.

- A black, override-redirect cover window sits on top of `:1` with an empty input shape and the X cursor hidden: the
  streamed screen shows no app windows and no Linux cursor, and clicks still reach the windows under it.
- **A window with nothing to show gets no panel** (2026-12-30, `src/q1desktop/nameless.h`). Beside Terraria stood a second window, black and without an icon (the owner, worn): Wine keeps one of 1 x 1 pixel,
  see-through and without a name, for as long as a game runs, and it was shown as large as the game. It gets none now until it grows. Steam and Proton also open windows without a name for some 2 s as they start:
  a window without a name waits until it has one, 3 s at most.
- Windows are grouped by main window (2026-12-15, below; before, by X client: one app = one overlay). Each window is
  redirected on its own
  (`XCompositeRedirectWindow`); the root's subwindows are not, because that changed the pixmaps of Steam's own
  windows and Steam's VR UI lost the dashboard bar. Steam's windows (WM_CLASS steam/steamwebhelper, or the PID's
  name) are never touched.
- XDamage marks what changed; the app's windows are composed into a screen-sized canvas (XShm) and uploaded to the
  overlay texture (Vulkan, shared code with q1desktop in src/q1desktop/q1overlay.h), only while the overlay is
  shown and at most at `Q1A_HZ` (default 72, the panels' rate). Main windows fill the screen, dialogs are centred.
  Changes that come too soon after an upload wait exactly the time left, not for the next X event (2026-12-05,
  "Chromium: the GPU and hardware video" below).
- Laser input goes through XTest: pointing at an overlay raises its group (then the cover again) and gives it the
  focus. Closing the tab sends `WM_DELETE_WINDOW` to its group's windows; for the app's last group, the client is
  killed 5 s later.
  2026-12-12: an app whose overlay is visible took the focus at every loop, so two visible overlays (Chromium and
  System Monitor) took it from each other: Chromium's fields kept losing it, worst while typing (user). The X focus,
  polled on :1, changed ~27 times a second. Now an overlay that becomes visible takes the focus once; after that only
  pointing or typing at an app does. Measured again: 5 changes in 120 s, and the user found Chromium fixed.
- A closed app's overlay is not destroyed: it is parked (`VROverlayFlags_NoDashboardTab`, empty name, hidden) and
  the next app gets it, with its own name and icon (2026-12-03). vrcompositor 2.19.3 dies during the 3rd textured
  dashboard overlay shown after others were destroyed, every time (docs/todo.md, `tools/headset-dev/ovloop.cpp`);
  overlays never destroyed never set it off. Measured: Chromium opened and closed 12 times through Steam's display,
  vrcompositor up all along (before: dead at the 3rd or 4th app of each instance).
  2026-12-12: parked overlays stay only while other apps are open. 5 s after the last app closed (a quick reopen keeps
  the process), q1apps exits and systemd starts it again (`Restart=always`); SteamVR destroys its overlays itself at the
  disconnect, the path that does not set off vrcompositor's double free (docs/streaming.md, "The crash at a stream's
  end"), and nothing is left listed. The new process takes the windows already mapped. Checked on the headset with
  `glxgears` on :1: 4 apps one at a time (q1apps gone 5 s after each close, back by systemd), then two at once (the
  first close parked, no exit; the second, exit with 2 parked): vrcompositor the same process all along, its 6
  overlays destroyed by SteamVR.
  That evening, after closing their last app, the user found SteamVR's dashboard bar gone: an overlay client that
  connects while no vrdashboard runs starts one itself, inside its own cgroup (docs/passthrough.md). After a SteamVR
  restart q1apps came up before quest1-frame-dashboard's vrdashboard, so it held the dashboard and took it down at each
  exit. The unit now waits for vrdashboard first (device/holo-desktop.sh). Checked: after a SteamVR restart vrdashboard
  is in quest1-frame-dashboard's cgroup, and when the user closed their last two apps, q1apps exited and came back
  while vrdashboard, its vrwebhelper and vrcompositor stayed the same processes, with no core.
- **One overlay per main window** (2026-12-15, issue #83). Worn, Chromium's task manager opened in Chromium's
  overlay and hid the browser, with no way back; closing the overlay closed both (user). An app had one overlay
  for all its windows, and its main windows covered each other. Now each main window has its own overlay and tab:
  - its dialogs (WM_TRANSIENT_FOR, followed up a chain) go with it, centred;
  - the app's menus and tooltips (override-redirect) go with its front group;
  - direct frames go to the group of their top-level window.

  Closing a tab closes that window only (`WM_DELETE_WINDOW`, or `XDestroyWindow` for a window without it). The app's
  last tab ends the app as before. A window without a name of its own now takes its `WM_NAME` before its class.

  Checked on the headset, on the same boot:
  - With `tools/headset-dev/xwins.c` (one client: main A, main B, a dialog for A, a menu, then B unmapped), the old
    q1apps made one overlay. The new one made two, "xwins main A" and "xwins main B"; the dialog and the menu made
    none, and B's overlay went with B.
  - Chromium started on :1 with an empty page, then Shift+Escape (`tools/headset-dev/xkey.c`): "Task Manager -
    Chromium" got its own overlay next to the browser's, each with its own direct frames. Both went when Chromium
    ended, and vrcompositor stayed the same process.

  Not checked: closing one tab from the dashboard's control bar (only a click in the headset sends that event).
  The user then checked it worn: several windows, switched and closed one by one.
- **Menus over direct frames** (2026-12-15, issue #89). Worn, Chromium's menus (the three dots) showed only
  sometimes, flickered, or a submenu showed without its menu (user). Chromium's menus are override-redirect windows
  with direct frames of their own. Two faults in the copies over the overlay's image:
  - direct frames were copied whole whenever they touched the region being redrawn. Opening a submenu redrew its rows,
    and the browser below was copied whole, over the open menu above it, which r did not reach: the menu vanished;
  - a window drawn from X above a direct window was copied over by it. A submenu draws one frame, through X just
    before its direct frames are accepted, and never again: the browser covered it for good.

  Now the direct copies are clipped to the region being redrawn. That region covers the whole rows `upload()`
  rewrites, which it sends full width. Each copy also leaves out the X-drawn windows above it. The region is redrawn
  whole, bottom to top, and nothing outside it is touched.

  Checked on the headset with `tools/headset-dev/q1apps-menus.sh` (Chromium's menu, then a submenu, opened with the
  keyboard, a snapshot of the dashboard panel at each step). Before: the menu showed, then vanished with the submenu,
  which never showed. After, two runs: the menu in every step, the menu and its submenu together, nothing left
  after closing. A debug log of q1apps followed the windows, their groups and each copy (`Q1A_DEBUG=1` now also logs
  windows mapped and gone).
- A window made floating stayed in the room after its app closed, as an empty frame (user, 2026-12-05, twice). SteamVR's
  dashboard (`dashboard/chunk~8012d0c89.js`, 2.19.3) makes a frame, the window around a dashboard overlay with its
  buttons, resize handle and dock state, for each dashboard overlay that has `VROverlayFlags_VisibleInDashboard`, and
  ends it when that flag goes, as when the overlay is destroyed. A parked overlay kept it. q1apps now clears it when
  it parks an overlay and sets it again when it gives the overlay to the next app; the dashboard makes the new frame a
  moment later, so q1apps asks `ShowDashboard` again (every 0.5 s, 3 s at most) until the overlay is the active one (a
  request sent before found no frame: "Resolve ... -> undefined" in `vrwebhelper_systemui.txt`). Checked on the
  headset with the panels on: VLC through q1apps, floated with `vrcmd --dock-overlay world <key>` (SteamVR's own tool),
  the dashboard closed, VLC closed: an empty black frame stayed before, nothing after; the next VLC opened in the
  dashboard on the reused overlay; 4 cycles of open, float and close, vrcompositor the same process all along.
- The crash that parking avoids, followed further the same day (test-only tracing: a preloaded `close`/`recvmsg`/
  `sendmsg` tracer and fd checks in the layer, with `ovloop`). It is not an import the driver refuses on its own:
  vrcompositor imports, as an overlay image's memory, an fd that is one of the layer's emulated timeline semaphores
  (`/memfd:quest1-timeline`), and dies in that import's error path. vrcompositor gets image fds across processes by
  sending a kept fd through a socket pair and importing the copy it receives; the kept number was the driver's own fd
  of an exported image memory, which the driver closes at `vkFreeMemory` (checked: still its own file then), after
  which the number is free and the layer's next `memfd_create` takes it. Why vrcompositor keeps that number is not
  found (`vkGetMemoryFdKHR` returns a new fd each time, never one already open). Also seen: the driver closes the fd
  of an import that fails, which the caller then closes again (EBADF).
- The crash's cause, found on 2026-12-12 (docs/streaming.md, "The crash at a stream's end"): vrcompositor's dashboard
  keeps a pointer to a texture it has released when a dashboard overlay it drew is destroyed, and releases it again at
  the next use of that slot; the stale fds above were what the freed shared images left behind, not the cause. What
  was ruled out on the way, with `ovloop` (`ovloop 4 8`, the crash at the 3rd overlay, 3 runs of 3): the driver
  closing an fd it gave (`src/vklayer-steamvr/test_exportfd.c`: the fds of vkGetMemoryFdKHR, of exports and of imports
  stay the caller's after vkFreeMemory, straight and through the layer); an import losing its pages when the export is
  freed (`test_importlife.c`: kept, under 64 MB + 64 MB of pressure); fd numbers reused for exports (every export given
  a new number from 2048 up: still the 3rd overlay); fds received by socket; Mesa's ownership of imported fds in the
  layer; the layer's ring trim thread; dma-buf modifiers for every format; the overlay taken out of the dashboard
  (flags, hidden) 1 s before `DestroyOverlay` (still the 3rd). What avoids it: no `ShowDashboard`, or no
  `DestroyOverlay` (the overlay parked, or left to the client's exit: `ovloop ... hide noshutdown`, one overlay per
  process, 6 of 6). The stream client now leaves its overlay to its exit (`src/v4l2shim/quest1_streamovr.c`); q1apps
  parks while other apps are open and exits once none is left (above).
- One helper process per app, owning its overlay and leaving with the app (the user's idea, 2026-12-12, so that
  SteamVR does not keep closed apps' overlays): tried on 2026-12-13 with `tools/headset-dev/ovowner.cpp` (a holder
  process makes the dashboard overlay and exits without `DestroyOverlay`; one long-lived process finds it by key, sets
  it up, shows the dashboard on it, uploads a texture at 30 Hz and polls its events; 6 s per cycle). Another process
  may set the overlay's flags, name, width, mouse scale and `ShowDashboard`, and polls events on it; its textures
  (`SetOverlayTexture`, and `SetOverlayRaw` on the thumbnail) are refused (`PermissionDenied`) unless the holder makes
  it the overlay's rendering process (`SetOverlayRenderingPid`). The crash does not care who destroys the overlay but
  whose texture it held:
  - textures refused (nothing drawn): 6 cycles of 6, vrcompositor the same process;
  - the driver's textures (rendering pid): vrcompositor crashed at the 3rd holder's exit, a disconnect as clean as the
    stream client's (vrcompositor's log: "because that process disconnected");
  - the same, with the holder replacing the picture by a 1x1 raw one 1.5 s before it exits: crashed at the 2nd.

  So the disconnect is safe only for a process that leaves with its own textures: a helper would have to import each
  app's image and call `SetOverlayTexture` itself, i.e. a Vulkan device per app. A minimal OpenVR + Vulkan process
  here is ~27 MB resident and ~12 MB of GPU memory (`ovowner` itself, with a 1280x720 staging buffer), against the
  memory the headset lacks; q1apps keeps parking for now (docs/todo.md).
- The apps themselves draw with llvmpipe (no GPU in X), so they are slow (the Flatpak Chromium excepted, below); SteamVR keeps its frame rate (q1apps runs
  at Nice 5 and only uploads changed rows).
- Theater mode (2026-12-05, user: moving any window into theater mode, Steam's own included, killed vrcompositor,
  three times in a row and then SteamVR for good). vrcompositor aborted on "ASSERT: Vulkan transfer ring buffer
  overflow; transfer size 2315040!": the same assert, same size, as in Valve's tracker for SteamVR 2.18.3 on a Linux
  desktop (still open): Valve's bug. Read in vrcompositor 2.19.3: its renderer uploads through one 256 MB ring; the
  texture upload goes round it (queue idle, offset 0, "Ring Buffer Wrapped!"), the buffer upload over 64 KB only adds
  to the offset and asserts past 256 MB, and while a window moves in theater mode a 2.3 MB vertex buffer is uploaded
  every frame (~110 frames). The layer does for buffer uploads what the texture path does
  (`src/vklayer-steamvr/quest1_ringwrap.c`): past 192 MB, at the next submission after which no recorded command buffer
  still copies from the ring, it waits for the queue and sets the renderer's offset back to 0. The renderer object is
  found once by the ring's mapped pointer, VkBuffer and VkDeviceMemory side by side, checked before each write, and
  only for the vrcompositor build listed in that file (by build id): a SteamVR with Valve's fix, or another layout,
  leaves it off and the layer's log says so; retiring it is removing that file and its `qrw_*` calls. Checked: the
  renderer found at the first upload; worn, Redout 2 streamed in theater mode, the window moved, the ring taken round
  5 times, no abort (user: "the theater mode patch works").

### Windows that come back (2026-12-22)

From the review of the whole repository, found by reading. An overlay's key was made from the window's id, and a parked
overlay keeps its key: when its first window came back while another used the overlay, the new one could not be made (key
in use) and the app was not shown. The keys are now numbers that are never used twice. The X server also gives the ids of a
client that left to a later one: q1apps still took such an app for one of Steam's own windows and ignored it. A Steam client
is now forgotten with its last window. Not checked on the headset yet: `tools/headset-dev/q1apps-menus.sh`, and Steam
restarted with an app opened after it.

### Remote Play spectator (the VR view in the stream)

On the Frame, a Remote Play stream from the headset shows what the wearer sees. Here the streamed screen is `:1`;
during a session the stream shows the VR view instead (Steam's PipeWire capture, fed by q1screencast,
docs/streaming.md "The capture"):

- Session detection: Steam's stream threads (`CGameStreamVide...`) exist only while a session runs; q1apps looks for
  them once a second. Nothing else runs outside a session (user's rule: active only when used, no cost in the
  headset).
- (Since 2026-12-24 the picture is drawn straight into the encoder's memory, on a thread and a GPU queue of its own: docs/streaming.md, "The
  spectator's picture drawn into the encoder's memory". The copies below are the fallback.)
- While a session runs q1apps creates `/tmp/quest1-spectator`; Monado's warp (comp_window_mdp.c, `spect_tick`)
  then turns the left eye's undistorted image (scene mode), cropped to 16:9 around the view axis, into a 1280x720
  NV12 frame on the GPU every second vsync (36 a second; "30 a second" checked once a vsync gave 24), and a thread of
  its own writes it to `/dev/shm/quest1-spectator` (two frames + a header with a sequence number), 1.6 ms a frame.
  Monado frees all of it 5 s after the file goes away. The copy time is logged every 10 s ("spectator: ...
  frames/s, copy ... ms each").
- The frame is re-projected with the warp's rotation of that vsync, as the panels show it, and the head-locked
  overlays (docs/direct-scanout.md, 2026-11-13) are blended over it. During a Steam Link VR stream the same pass puts
  the stream's picture under the frame, as Monado's warp does (2026-12-16, docs/streaming.md "The spectator view
  composited by Monado"): before, the layer sent the picture back to vrcompositor for the whole session. The eye render as it was trembled with each
  frame's prediction error while the headset's view was steady (user, 2026-11-13). Checked with a fixed 3 deg warp
  rotation (`yaw=3` in `/tmp/quest1-reproj`): the spectator moves 32 px with it.
- q1screencast streams those frames. q1apps only turns its cover dark blue (#1b2838) for the session: q1screencast
  shows the X screen again after 0.5 s without a VR frame (the headset taken off and asleep: Monado renders
  nothing), as the Frame's stream turns dark blue. Since 2026-12-16 it sends black instead of the X screen in Frame
  mode, without the cursor: Steam streams the VR view itself there (below) and comes to q1screencast only while SteamVR
  does not run, and the PC then saw Big Picture's flat window or its error page (user). (Until 2026-11-10 q1apps painted every VR frame on the cover with
  MIT-SHM and the stream captured X.)
- The cover's cursor and the root's are an empty pixmap cursor: Remote Play draws the X cursor into the stream
  (XFixes' cursor image, hidden or not). The cover takes the pointer 1 s after the last laser input on an app.
- Xvfb runs at 1280x720, the Frame's gamescope size (it was 1280x800).
- The sound is the headset's output (Steam records its monitor), but the Steam that watches starts muted for a Steam Frame, until its
  viewer unmutes it in the stream's window (2026-12-25, docs/audio.md).
- The PC only watches (user, 2026-11-09: its mouse moved and clicked the apps under the laser, its keyboard typed in
  them, and the apps' black cursor showed on the PC). `src/rpspectator` is preloaded into the Steam client
  (steam-q1) and, while `/tmp/quest1-spectator` exists:
  - drops Steam's injection of the PC's mouse and keyboard (`XTestFake{Key,Button,Motion,RelativeMotion}Event`,
    imported by steamui.so and steamclient.so); releases still pass, so nothing stays held;
  - returns the cursor image (`XFixesGetCursorImage`) fully transparent, session or not (since 2026-12-16: the one Steam
    read at the start, before the trigger existed, stayed over the PC's view);
  - keeps the PC's gamepads (the stream forwards them, "Remote Device Found" in logs/controller.txt) from getting a
    virtual gamepad on the headset, and only them (user: gamepads plugged into the headset must keep working).
    Steam Input makes one uinput device per controller it drives; a gamepad of the headset's is an input device
    with BTN_GAMEPAD before Steam wraps it, the PC's are not. So `/dev/uinput` opens only while the headset has
    more gamepads of its own (Steam's 28de:11ff ones left out) than Steam holds uinput devices; each decision is
    logged ("quest1_rpspectator: Remote Play session: ..."). The PC's controllers come with the session's start, up
    to a second before q1apps makes the trigger, so here a session also counts from the moment Steam's
    `CGameStreamVide...` thread exists. Steam has no setting to stop the forwarding itself.

  The "Microsoft X-Box 360 pad" (045e:028e) once seen on the headset was xscreen's (steam-screen.service, the
  pre-Frame flat Steam screen: the Touch controllers as a gamepad), with its Steam Input wrapper "Microsoft X-Box 360
  pad 0" (28de:11ff), made when Steam starts, not by the stream. Steam listed it as a connected "controller" (user,
  2026-11-10); Frame mode now turns steam-screen off (device/holo-frame-mode.sh).
- SteamVR's own headset view (`system.HeadsetView`, `IVRHeadsetView`) was tried first: vrcompositor renders it in
  two 256x256 passes, ignores `SetHeadsetViewSize` and the image is black here.
- **Steam's own VR capture** (`CVRStreamThread`, ">>> Starting VR stream", "Capture method set to VR OpenGL NV12 +
  V4L2 HEVC") runs on the Frame's hardware type, so in Frame mode (`-steamframe`, 2026-11-16) a spectator session
  takes it instead of the X screen and q1screencast. Every frame it calls `IVROverlayView::AcquireOverlayView` on
  SteamVR's spectator overlay with no native device (an OpenGL view). vrclient serves that by importing the
  overlay's Vulkan image into OpenGL with `GL_EXT_memory_object_fd`, which steam.service hides from llvmpipe, and
  calls the missing `glCreateMemoryObjectsEXT` anyway: Steam crashed (SIGSEGV at 0) and took vrcompositor with it
  (SteamVR 2.17 and 2.19 alike). A Vulkan view crashes too (vrclient never loaded its Vulkan entry points in Steam's
  process), and `GetOverlayImageData` only reads raw/file overlays (`VROverlayError_InvalidTexture`).
  `src/rpspectator/quest1_overlayview.c` (same preload) wraps Steam's `dlsym("VR_GetGenericInterface")` and hands
  out a proxy `IVROverlayView_003` whose OpenGL views are what q1screencast streamed: Monado's spectator frames
  (made on the first request: the proxy creates `/tmp/quest1-spectator`, removed 3 s after the last request),
  NV12 BT.709 full range converted to RGBA and uploaded into a texture of Steam's context; dark blue `#1b2838`
  after 0.5 s without a new frame. Steam then encodes it with the hardware encoder as before (V4L2 HEVC through
  `quest1_v4l2`). Vulkan/D3D11 views pass through. User-checked 2026-11-17: the PC shows the VR view.
- 2026-12-04: the PC loaded forever and Steam crashed at each session's end. memtrim's `SDL_GL_GetProcAddress`
  wrapper (preloaded into the whole client for the browser's uploads) found no SDL in the client, where libSDL3 is
  steamui.so's dlopened dependency outside the global scope, and returned NULL for every GL function: Steam's VR
  capture had no OpenGL at all (the proxy's texture 0, no encoder ever made). Fixed with a `RTLD_NOLOAD` lookup.
  Working again, it lagged: Steam drew the constant texture and converted it to NV12 on llvmpipe at every frame (220 %
  CPU, perf), for a picture the shim replaces. That wrapper now hands Steam's GL functions to rpspectator, whose draws,
  blits and dispatches do nothing from `CVRStreamThread` while the spectator view is served: Steam at 41 %. User: "the
  perf is better".
- 2026-12-17: Steam crashed again in the same place (SIGSEGV at 0, `CVRStreamThread`, dump of 2026-12-16 20:53, after
  many SteamVR restarts for the spectator work). The return address was in vrclient's GL import (the null slot is
  `glCreateMemoryObjectsEXT`, filled only when `GL_EXT_memory_object` is listed), called from slot 0 of a 4-method
  vtable (`IVROverlayView::AcquireOverlayView`), with no frame of the proxy on the stack. In the dump, the proxy's
  counter was at 8, its limit: Steam asks for `IVROverlayView_003` at each spectator session, and after a SteamVR
  restart the object is sometimes a new one, and the 9th went out unwrapped. Proxies and C tables are now in lists with no limit
  (`src/rpspectator/wrap_list.h`, `test_wrap_list.c`: 100 interfaces, each wrapped). Issue #37. Checked the same
  day: 10 cycles of a SteamVR restart then a spectator session from the PC, one Steam process: 11 sessions served,
  none refused, Steam never crashed; but only 3 new objects in those 10 restarts, so the 9th was not reached live.


## Chromium: the GPU and hardware video

2026-12-05. The goal (user): YouTube at 1080p60, smooth, in the Chromium that Steam's "Install Chromium" installs
(Flathub's `org.chromium.Chromium`, 157), shown in the dashboard through q1apps. People will try it first. Test
videos: a 1080p60 one (H.264 `avc1.64002A`), and a 4K60 one for later. Holo's own `chromium` package (142) has
no hardware decoder at all. The Flatpak's Chromium has only VA-API. Drops were read from the page
(`getVideoPlaybackQuality()`, `requestVideoFrameCallback`) through Chromium's DevTools port, with Steam, SteamVR,
the tracking and the dashboard running.

| Setup | 1080p60 dropped |
| --- | --- |
| As installed: llvmpipe, software decode | 65-69 % |
| The Adreno for drawing, software decode (VP9/AV1 picked by YouTube) | 34 %; AV1 54 % |
| The Adreno, H.264 on venus through VA-API, YouTube kept on H.264 | 3-9 %, 3 min soak ~3 % |
| Same, after the q1apps fixes below, memory not short | 0.8 % over 8 s |
| Same, with swap active (230 MB available, swap-in up to 84 MB/s) | 8 % |

**These figures were taken with the panels off** (nobody wearing the headset): Monado then stops presenting and
vrcompositor's GPU work mostly goes away. The user looked at it worn the same evening: "maybe fine when you do
nothing, but the second you interact with the page it falls apart, and even the video isn't very smooth". With the
panels on (`QUEST1_IGNORE_PROX` drop-in, brightness at the minimum), dashboard showing Chromium's overlay, the same
setup dropped **65 % idle, 68 % with the pointer moving over the player**. The section "With the panels on" below
has what was found and changed since.

`device/holo-flatpak-gpu.sh` sets it all up (a `flatpak override --system` per app id, `QUEST1_FLATPAK_GPU_APPS`,
default `org.chromium.Chromium`, and a block of flags in Chromium's `chromium-flags.conf`). The pieces:

- **The Adreno in the sandbox.** The setup is the one `steam-webhelper-gpu` uses for Steam's webhelper
  (docs/steam-gpu.md): ANGLE on Vulkan, our Vulkan shim in place of the app's `libvulkan.so.1` (vkredirect), and
  the same ANGLE features and GPU memory flags. The sandbox sees `/opt/hybris`, `/system`, `/vendor` and `/apex`
  read-only (libhybris loads Android's linker namespaces from them; without `/apex`: "library libc.so not found").
  It also gets `host-os`, so our libraries are at `/run/host/usr/local`, always the installed ones.
  `--gpu-launcher` does nothing under zypak, so `LD_PRELOAD` is set for the app. Three things stopped it:
  - **The property area.** In the app's user namespace `/dev/__properties__` belongs to uid 65534, and bionic
    refuses a property area that root does not own. Android's Vulkan loader then waited forever for
    `hwservicemanager.ready` (the GPU process at 100 %, no frame). `src/bionictls/bionicprops.c` serves the
    `__system_property_*` functions from its own reader of the area, through libhybris's hook callback. It is set
    up before the shim loads the Vulkan wrapper, which resolves its symbols at `dlopen`. It does nothing where
    root owns the file.
  - **The two device extensions ANGLE requires.** Chromium 157's ANGLE refuses a device without
    `VK_KHR_image_format_list`. Without `VK_EXT_provoking_vertex` it caps itself at ES 2.0, and Chromium wants
    ES 3.0. The Adreno 540 driver has neither. The shim emulates both (`QUEST1_VKSHIM_EMULATE=1`,
    `src/vklayer-steamvr/quest1_vkshim.c`): it lists them, takes their structures out of the chains before the driver
    sees them, and reports `provokingVertexLast`. Pipelines then keep the driver's own provoking vertex, which
    matters only for flat-shaded values; pages drew right in the checks, nothing finer was tested.
  - **Our layer's VR paths in a browser.** Two of the layer's vrcompositor and vrlink helpers ran in every process.
    The NV12 export pool's prewarm allocated ~100 MB in Chromium. The foreign-fd guard `dup3`ed `/dev/null` over
    fds that Chromium owned, which broke its IPC. Both now run only in their own process
    (`quest1_modifier_export.c`, `quest1_modifier_extfmt.c`).
- **H.264 on venus: a VA-API driver** (`src/vaapi/quest1_drv_video.c`, libva's driver `quest1`). VA-API hands the
  driver parsed parameters (SPS/PPS fields, slice headers). venus is a stateful V4L2 decoder that wants a byte
  stream. So the driver writes the SPS and PPS back from VA's picture parameters: the PPS id comes from the slice
  header, scaling lists go from raster to zigzag order, and a VUI with `bitstream_restriction` is added so venus
  outputs in decode order (`DISPLAY_DELAY_ENABLE`). It prepends them when they change and queues the slices as
  given, through `libquest1_v4l2.so` like Steam's clients. Decoded frames are matched to surfaces by timestamp and
  copied once into ION surfaces. Chromium imports those as dma-bufs (`ExportSurfaceHandle`, linear NV12) and draws
  them without another copy. Checked against FFmpeg's software decoder, frame by frame: Bad Apple (300 frames)
  and a 1080p60 High-profile clip with B-frames (180 frames) bit-identical. On a third clip the last 2 frames of
  307 differ, not followed further. Profiles: Constrained Baseline, Main and High; POC type 1 is refused.
- **What Chromium wants before it uses VA-API on X11** (`src/vaapi/quest1_gbm.c`, `libquest1_gbm.so`, preloaded):
  - **A render node.** It gets `/dev/null` (`--render-node-override=/dev/null`) and answers `DRM_IOCTL_VERSION` on
    it. Chromium links libdrm statically, so the `ioctl` is answered rather than `drmGetVersion`.
  - **DRI3 from the X server**, which Xvfb doesn't have. Only in the GPU process, the preload answers Chromium's
    `QueryExtension("DRI3")`, `Open` and the modifier queries itself. The GPU process is recognised by its command
    line, read again in each forked process, because Chromium rewrites it.
  - **A GBM device.** It allocates linear buffers on ION.
  - Feature flags: `VaapiVideoDecoder`, `AcceleratedVideoDecoder`, `AcceleratedVideoDecodeLinuxGL`,
    `AcceleratedVideoDecodeLinuxZeroCopyGL` and `VaapiIgnoreDriverChecks`.
- **YouTube's codec choice** (`src/chromium-hwvideo`, an extension loaded with `--load-extension`). YouTube takes AV1
  or VP9 whenever the browser calls them smooth, which Chromium does for its software decoders. On YouTube's pages
  the extension reports a codec the browser decodes in software as unsupported, so YouTube serves H.264. "In
  software" means not `powerEfficient` in the browser's own Media Capabilities answer, so a codec that gets a
  hardware decoder later is offered again. 1080p60 still has to be picked in YouTube's quality menu, since "Auto"
  chose 720p60 at the dashboard's window size.
- **q1apps lost a quarter of the frames** (ftrace of both processes). Chromium presented 58-59 frames a second to
  `:1`, but only 43 reached the overlay. Three causes in q1apps:
  - Uploads were spaced by at least 1/60 s, and changes that came sooner waited for the next X event. A video frame
    that came a little under 1/60 s after the last upload therefore waited for the next frame. It now waits exactly
    the time left (`ppoll`).
  - Each upload cost ~14 ms: vrclient copies the overlay's image into its own texture at every `SetOverlayTexture`
    (`vkCmdCopyImage`). Our image was compressed (UBWC), so the blob allocated, zeroed and cache-flushed a 3.7 MB
    staging buffer each time, ~30 % of q1apps' CPU, the same blob behaviour as the readbacks in
    `quest1_vkshim.c`. The overlay image is now made `MUTABLE_FORMAT`, which the blob does not compress
    (`src/q1desktop/q1overlay.h`, for every overlay of ours).
  - The canvas was cleared under a main window that covers it (a 3.7 MB `memset` a frame).

  With the cap raised to the panels' 72 Hz: 58.45 uploads a second for 58.8 presented, q1apps 56 % -> 34 % of a core.
  The overlay's picture was checked in a snapshot of the panels.
- Limits:
  - Above 1080p YouTube has only VP9 and AV1. VP9 is on venus since 2026-12-22 (below); there is no AV1 decoder.
  - **Memory**: with Steam, SteamVR, the dashboard and Chromium (~400 MB) the headset is short of memory, and once
    it swaps YouTube's page stalls (the 8 % row above). This is the open memory item of docs/todo.md.
  - Only the Flatpak Chromium has been run this way. The VA-API driver serves any VA-API client, but none other has
    been tried.
  - The video passes through two CPU copies on its way to the overlay: the presentation into Xvfb
    (`quest1_wsi_x11.c`), then q1apps' capture. (Gone with the direct frames below.)

### VP9 on venus (2026-12-22, issue #54)

YouTube has nothing above 1080p in H.264, and other sites serve VP9 only. The VA-API driver now takes VP9 profile 0.
VA-API gives the frames whole, so nothing is written back, but two things stood in the way:

- **The firmware never gave a packet back.** Its VPx decoder calls the first key frame a sequence change with
  "sufficient" resources. The kernel driver reports that as "insufficient" unless `CONTINUE_DATA_TRANSFER` is set, then
  our shim set CAPTURE up again, the driver took the scratch buffers back, and the firmware waited for buffers for ever
  (its own log, `msm_vidc/fw_level`: "VPx Decoder:Waiting for buffers to be set"). `libquest1_v4l2.so` now sets the
  control for VP8 and VP9, and the client's CAPTURE is there before the first packet.
- **Hidden frames** (`show_frame` 0, the encoder's future references). venus decodes them and gives nothing back,
  while a VA-API program wants each in the surface it named: it shows that surface itself later, without asking. The
  driver queues, right after a hidden frame, a one-byte `show_existing_frame` for a slot that the frame has just been
  stored in (`src/vaapi/quest1_vp9.h`, `test_vp9.c`).

Checked against FFmpeg's software decoder, every frame of eleven clips bit-identical: with no hidden frame, with 9 and 12
of them, with 55 hidden and 55 shown again, 240p to 3840x2160, one that changes size twice, and H.264 as before.
Decoding alone, with the copy to the surfaces: 1080p at ~220 frames a second, 1440p at ~150, 2160p at ~73, for 3 to 4
times less CPU than libavcodec's software decoder.

In Chromium, Media Capabilities now calls VP9 power efficient. YouTube, panels off, 8 s each: 720p60 2.7 % dropped,
1440p60 1.5 %, 2160p60 5.1 %. 2160p takes memory: 240 MB were available at the lowest, against ~530 at 1440p, and the
panels cannot show more than 1440 lines.

**With the panels on, YouTube is worse in VP9 than in H.264**, so the extension keeps hiding VP9 from YouTube's pages
(other sites get it). The same video at 1080p60, a browser of its own for each run, alternated, 40 s after the start
(`ytbench.py measure 15`, two idle and two hover each):

| | idle | hover | vrcompositor |
| --- | --- | --- | --- |
| H.264, 2 browsers | 2.0, 2.0, 2.6, 3.0 % | 6.2, 5.2, 7.2, 4.5 % | 71.8 fps |
| VP9, 2 browsers | 19.3, 14.3, 19.0, 14.8 % | 14.0, 14.5, 15.7, 14.2 % | 70.9 fps |

(A first comparison said 25-50 % against 12-39 %: taken in the seconds after a change of codec, when both drop far more.)
It is not the decoder: Chromium sends it six or seven packets at once, then nothing for ~80 ms, in both codecs, and the
last frame of such a burst is out after 42 ms (90th percentile) in VP9, 35 in H.264; the copy into the surface takes 2 ms
in both; ~40 % of the big cores are idle. A bare page that plays a local 1080p60 clip drops 1-3 % in VP9 and 0-1 % in
H.264. What Chromium does with the frames after that was not traced.

### The driver's memory (2026-12-22)

From the review of the whole repository:

- **A video could write past the decoder's structure.** The PPS written back for venus was kept in 64 bytes, and
  up to 199 were copied there: with scaling lists, which High profile web videos may have, the rest went over what follows,
  in Chromium's GPU process. Longer ones were cut. The buffers now hold the worst case the format allows;
  `tests/test_vaapi.py` builds it.
- A surface destroyed while the decoder still had its picture to come was written to later. `DestroySurfaces` now takes it
  out of the decoders first.
- What a failed start had opened (device, mapped buffers) is closed in every case, a failed `CreateSurfaces` gives back
  what it had made, and the decoder's thread no longer spins while its queue has no buffers yet (`POLLERR`).
- `gbm_bo_set_user_data`'s destroy callback is called, as Mesa does; whoever counted on it leaked.

The PPS is checked by the unit test. On the headset (2026-12-22, panels on), three made-up 1080p60 clips in Chromium, 9 s
each, all decoded by venus: H.264 High with scaling lists 3 pictures dropped of 549, VP9 12 of 546, H.264 Baseline 9 of 547;
picture 120 of the first two is the right one, whole. Eight tabs opened and closed over a playing one: no picture lost, no
crash, every decoder closed.

### With the panels on (2026-12-05 evening)

Measured with `tools/headset-dev/ytbench.py` (DevTools: dropped/total over 12-20 s, idle or with the pointer sweeping
the player at 60 Hz), panels on, the dashboard showing Chromium's overlay. Same video. Run-to-run noise is large
(the same setup gave 27 % and 49 % idle a few minutes apart), so only A/Bs alternated in one session count.

- **Where the headset is**: the GPU is 80 % busy from the dashboard alone (vrcompositor ~8 ms a vsync, Monado's
  warp 2.4-2.6), 90 % with the video (Chromium ~1.1 ms a vsync). The big cores (4-7, everything but the tracking,
  device/holo-cpuset.sh) are at ~85 %; the little ones at ~50 % with nobody wearing the headset. Chromium's threads
  waited for a CPU twice as long as they ran (schedstat: 264 % waiting, 127 % running).
- **Direct frames** (`src/q1desktop/q1frames.h`): the WSI hands its swapchain images to q1apps, which gives them to
  SteamVR as the overlay's texture; no CPU copy is left (there were about nine). Dropped idle / hover 65 / 68 % ->
  35 / 53 %, later 27-32 / 41-45 %; q1apps 56 -> 6 % of a core. Installed by `device/holo-flatpak-gpu.sh`
  (`QUEST1_WSI_DIRECT=1`): as installed, idle 20-31 %, hover 31-50 % (two runs each); Steam starts with the shim.
- **What bounds it now: Chromium's GPU-process main thread.** A Chromium trace (DevTools `Tracing`, categories viz,
  gpu, cc, media) over 5 s: Viz drew and swapped only ~24 frames a second, the GPU main thread busy 81 % of the
  time, `SkiaOutputSurfaceImplOnGpu::FinishPaintCurrentFrame` 9.3 ms and `SwapBuffers` 7.0 ms a frame. perf of that
  thread: 55 % in Chromium itself (ANGLE turning GL into Vulkan, Skia), 17 % in the blob, 4 % in our layer; stack
  samples: mostly running, 1 in 6 in `vkWaitForFences`.
- **Chromium compositing in Vulkan** (`--use-vulkan --enable-features=Vulkan,VulkanFromANGLE,DefaultANGLEVulkan`,
  Skia `GaneshVulkan`; the decoder's NV12 dma-bufs come in through our layer's modifier import, `QUEST1_VK_DMABUF`):
  GPU main thread 814 -> 283 ms a second, `FinishPaintCurrentFrame` 9.3 -> 1.95 ms, `SwapBuffers` 7.0 -> 2.5 ms,
  Viz ~24 -> ~41 frames a second. Dropped 20-27 % idle and ~35 % hover, against 28-49 % / 41-55 % with ANGLE that
  session. The picture was right in a snapshot. The headset froze (ssh dead, ping alive) a few minutes into the
  next A/B with it. **Adopted** (`device/holo-flatpak-gpu.sh`, `--use-vulkan` and the features above) once that
  was explained:
  - the freeze was our test tool's: `ytbench.py stop` stopped its systemd unit, but Flatpak moves the app into a
    scope of its own, so every test Chromium kept running, and a new launch reached the old one's DevTools port.
    It happened again at 22:13 with a memory log on `/userdata`: 44-49 `chrome` processes, six GPU processes,
    ~300 MB available and the swap busy, load 36; the headset came back by itself once they were killed. The tool
    now ends its Chromium for real. With one instance, Chromium in Vulkan held still over 5 minutes: its GPU
    process at ~67 MB of GPU memory and 73 MB of ION, 314 MB available at the lowest, nothing growing;
  - alternated A/B with the direct frames, panels on, 4 x 15 s each way: dropped idle / hover with ANGLE 41-44 /
    55-58 %, with Vulkan 27-37 / 33-42 %. As installed: 17-44 % idle, 30-39 % hover;
  - a snapshot during the pile-up showed the player solid green (a picture never written); 20 snapshots 3 s
    apart with one instance, in Vulkan and then in ANGLE: none (`greenfrac`, the share of NV12-zero green).
- Tried, no gain:
  - kgsl's dispatcher (`/sys/class/kgsl/kgsl-3d0/dispatch`: inflight 15 -> 4, context_burst_count 5 -> 2):
    alternated A B A B: 27 / 29 % idle as is, 36 / 33 % changed; hover ~42 % both. A first run that looked like
    30 -> 8 % had been taken while the safety timer had turned the panels off.
  - Steam's webhelper at nice 19: no change. Stopping it (SIGSTOP, test only) for the measure: ~30 -> 19-24 %;
    with SteamVR's vrwebhelper also stopped: 15-18 %. Not a fix, but Steam's hidden UI costs ~10 points.
  - Two more swapchain images when direct (q1apps holds two): no better in the one clean run (42 / 43-50 %).
  - Chromium cannot get a higher GPU priority than vrcompositor: the blob gives HIGH only to root (see
    quest1_compat_device.c).
- **YouTube's quality changes lost the decoder's start** (about 4 in 10 with the panels on, 3 in 10 without load in
  the test below), and the video then stayed paused. Each change opens a new decoder; the VA driver queues the
  first packets (IDR with SPS/PPS) and waits with `poll()` for SOURCE_CHANGE. libquest1_v4l2.so's own thread takes
  the driver's events as they come (it learns the stream's size and sets CAPTURE up), so the device's POLLPRI was
  often gone before the VA driver's `poll()` looked: the size known to the library ("the stream is 1280x720: CAPTURE
  is the client's now"), the client asleep until its 1 s timeout ("no packet buffer free"). Fix in
  `q1dec_poll` (src/v4l2shim/quest1_vdec.c): a client that waits for POLLPRI also waits on the library's eventfd,
  readable while a SOURCE_CHANGE waits for it (as epoll clients such as vrlink already did). Test:
  `src/v4l2shim/test_vdec_poll.c` (the VA driver's order of calls; "late" looks at the decoder only after the
  handover): installed library 7/10 and 0/10 started, fixed 10/10 and 10/10. In Chromium with the panels on, every
  decoder of a quality-switch run then started (event ~20 ms after the handover). An earlier guess (venus slow to
  start, the 1 s wait raised to 5 s) was wrong and dropped. The pauses left after a switch or two, with every
  decoder running, were YouTube's cookie dialog: the test profile is empty, and YouTube shows it again ~20 s after
  it was refused. With it refused before each switch (`qsw.py`), 10 switches in a row played without a pause.
- Chromium's probing of `/dev/video*` makes the kernel print "Bad caps for driver" warnings (`v4l_querycap`) for
  one of Meta's camera drivers: noise only.

### Memory (2026-12-12)

Test (`tabsmem.sh`, not kept): Chromium with five YouTube watch tabs at 1080p, muted, over Steam and SteamVR at rest,
the panels off; anonymous memory plus swap of every Chromium process from smaps, 20 s apart.

- **Media buffers**: YouTube fills what a media source may hold ahead, 150 MB a tab by Chromium's default. Before:
  Chromium 1330 MB (660 resident + 670 swapped), the biggest tab 368 MB and growing, MemAvailable 206-264 MB.
  With `--mse-video-buffer-size-limit-mb=40` (device/holo-flatpak-gpu.sh): 870 MB, the biggest tab 236 MB,
  MemAvailable 405-497 MB. 40 MB is still 50 s and more of 1080p60 (YouTube serves H.264 at 4-6 Mbit/s here); the
  buffer measured 28 s ahead 30 s into a video. Compressed video does not compress in zram either.
- **Memory Saver** at "maximum" savings, as a recommended policy (the Flatpak's `org.chromium.Chromium.Policy`
  extension point, written by the same script): tabs left alone are discarded and load again when shown. It works
  on time, not on memory: in a 4-minute run no tab was discarded. It is for long sessions with many tabs.
- **What is left**: five tabs still need more than the headset has. Opening them keeps MemAvailable at 100-200 MB
  for about two minutes with 300-1000 program pages a second read back from storage; q1-memguard ends one tab
  (2 kills a run with its 3 s window; with a 15 s window as a test, 1 kill after two minutes of this). Four tabs
  then run at ~440 MB available. The memory cgroup of the apps (`app.slice`, MemoryHigh 768M, cgroup v2 on this
  kernel) was hit 85,000 times over the day's tests: it pushes Chromium's own pages out first, as intended.
- **Steam's minidumps**: Steam writes one for each of its asserts the first time it is hit (at every Steam start:
  CEF crash reporting, the VR overlay of the main menu, `Plat_IsGamescope()`...) and one per crash, into
  `/tmp/dumps`, in memory, and never sends them (the upload fails). 68 asserts and 4 crashes, 57 MB, after 3.5 hours
  of tests with many Steam restarts. `q1-dumps-trim.timer` (device/holo-perf.sh) drops the asserts after 30 minutes
  and the crashes after a day, every 15 minutes: 57 MB to 6.4 MB at its first run, the crashes kept.

## Worn 2026-12-15: Chromium during a stream

The user opened Reddit in Chromium during a Steam Link VR stream. The stream held and the room view did not lag
more. No freeze of the system.

- **White page, three times**: each time Chromium restarted its GPU process ("Context was lost"). Two of the three
  followed a hardware-decoded video frame that the layer could not import: NV12 480x600 and 640x360, where
  `qnv_model` made no gralloc model buffer (sizes -1 and -1), then `vkAllocateMemory` gave
  `VK_ERROR_INVALID_EXTERNAL_HANDLE`. The 720x720, 1280x720 and 1920x1080 frames of the same session were
  imported. The third restart had no import error before it (issue #82).
  Cause, found the same day: the layer kept its gralloc model buffers (one per size and usage, two usages tried per
  size) in 4 places that it never gave back, so from the third size on no model was made. The least recently used
  model is now released for a new size, and the caller holds the lock while it uses one. Reproduced on the table with
  `tools/headset-dev/vsizes/vsizes.sh` (five sizes in turn for 60 s, 19 decoder sessions): before, 3 failed 480x600
  imports and 3 GPU process restarts; after, 0 and 0. vrcompositor, which imports the stream's frames the same way,
  ran with the new layer after a SteamVR restart. The third restart's cause is still unknown.
- **Two windows of one app** (fixed the same day: one overlay per main window, below): Chromium's task manager opened in Chromium's overlay. It hid the browser window, with
  no way back to it, and closing the overlay closed both. q1apps shows all of a client's windows on one canvas,
  main windows full size (above) (issue #83).

## Notes moved from the to-do list (2026-11-08): Steam and desktop

History of measurements, fixes and open points as they were written in docs/todo.md (the to-do list until
2026-12-15; the open work is in the GitHub issues since).

- The "+" menu's Desktop entry took several clicks (user, 2026-11-06). Found: a click during the first seconds of a
  launch signalled `q1desktop` before it had its SIGUSR1 handler and ended the desktop; a click while the last desktop
  was ending was dropped. Both fixed (docs/desktop.md); a click on the entry (DOM events) launches it once, and four
  launches 1 s apart give one desktop. Left: confirm with the laser in the headset (user).
- 2026-11-07, still several clicks with the laser (user): a click in the menu's first ~3 s was dropped by Steam while
  its icon loaders (bubblewrap) failed one after the other; the kernel now has multi-instance devpts. To confirm in
  the headset (icons in the "+" menu, one click). "Desktop" from Plasma's own menu no longer starts a nested desktop.
- Discover showed no apps and asked for flatpak (user, 2026-11-06): polkit refused Flatpak's system actions to steamos
  (SteamOS's rule wants wheel and an active seat session), so the Flathub catalogue was never deployed ("DeployAppstream
  not allowed"). Fixed in holo-frame-mode.sh's polkit rule; Discover lists Flathub's apps (checked on the desktop's
  screen). Left: install an app from it in the headset (user).
- Desktop mode launcher (user, 2026-11-05 night: failed to start again): kcminit outlived the desktop and held
  the launcher's lock; fixed 2026-11-06 (docs/desktop.md), 9 launch/close cycles and a double launch OK from a
  shell with Steam's environment. Left: confirm from Steam's "+" menu in the headset; once, the first launch
  after killing old leftovers hung 48 s (plasma_session up, kwin silent) and closed fine.
- Desktop mode (docs/desktop.md): the nested Plasma runs and shows in the dashboard (user, 2026-11-05: Dolphin
  started, the headset struggling). Open:
  - lag, and the whole dashboard freezing while the desktop is used (memory: ~2 GB swapped with Plasma and
    an app; llvmpipe threads competing with vrcompositor and the tracking);
  - start it from Steam's "+" menu (the Frame's entry is installed) and check the overlay key the dashboard
    ties to the running app (`valve.steam.desktopgame.<appid>`), the control bar's keyboard and close;
  - check the Vapor look (wallpaper, dark theme, Steam Deck logo) on a fresh user, and that the "+" menu shows
    only Desktop and user-installed apps;
  - mouse orientation, scroll and keyboard typing in the headset;
  - snapshots (/root/snap.sh) show q1desktop's overlay turned by 180 degrees while it is right in the headset
    (user, 2026-11-05; Steam's overlays are right in both): don't trust snapshots for that overlay's
    orientation, find why they differ.
- 2026-11-12 (user): desktop mode works, with Steam's virtual keyboard and the laser pointer (no physical keyboard or
  mouse tried yet); the snapshots no longer show q1desktop's overlay turned.
- Steam crashed while the desktop was used (user, 2026-11-05 ~18:07) and its VR UI did not come back:
  vrdashboard asserts "stalled cross-thread pipe (pipe is disconnected)" (/tmp/dumps), the headset deep in swap.
  The dashboard's vrwebhelper (started by vrdashboard) died with it and vrdashboard never restarted it. The
  next OpenVR client to start (here q1desktop) started a new one in its own cgroup, so stopping that client
  killed the dashboard again. Fixed 2026-11-07: quest1-frame-dashboard runs a watcher that ends a vrdashboard left
  without vrwebhelper; vrserver starts a new one (tested: all vrwebhelpers killed, the dashboard back in ~35 s).

## Notes moved from the to-do list (2026-12-05)

The entries of docs/todo.md for this area as they stood on 2026-12-05, kept here for their history; what was
left moved to the GitHub issues on 2026-12-15.

- vrcompositor crashes after a few apps opened and closed through q1apps (found 2026-12-01). Chromium (flatpak)
  opened for 20 s and closed, 12 times in a row (`chromloop.sh`, headset only): vrcompositor died 3 times in 12, each
  instance at its 3rd or 4th app overlay, about 1 s after q1apps made it; SteamVR restarts by itself, and Steam's
  webhelper sometimes dies with it. The core: SIGSEGV in vrcompositor's `RenderThread`, a virtual call (vtable slot 7)
  through a freed object, reached from a `std::map` lookup (key -> shared_ptr) in a function whose caller logs
  "Failed to create new shared semaphore" (vrcompositor 2.19.3 +0x11ac00 -> +0x11a118, call at +0x11a140). The same
  rate with: the 11-29 kernel (before the LSE rewrite, kpti=0, SW PAN off), the ION pools uncapped, the layer from
  before 2026-12-01, overlay keys made unique, surfaces reused instead of destroyed, timeline semaphores destroyed 64
  destroys later, the texture cleared and the overlay hidden before `DestroyOverlay`. With quest1-apps stopped, 0 in
  12: it takes q1apps' dashboard overlays being made and destroyed. Next: an app's overlay reused for the next app
  rather than destroyed (does a hidden dashboard overlay keep its tab?), or one test client that only creates and
  destroys a dashboard overlay with `SetOverlayRaw` thumbnails, to see whether any client does it. The thumbnail
  cannot be destroyed on its own (error 21). The user's "whole stack crashed, blue screen" of 2026-12-01 came as
  Chromium was opened during a stream.
  2026-12-03, reproduced without q1apps: `tools/headset-dev/ovloop.cpp` makes a dashboard overlay, shows the dashboard on
  it (`ShowDashboard`), uploads a 1280x720 Vulkan texture at 30 Hz, destroys it, and again. vrcompositor dies during
  the 3rd overlay, every time (15 runs of 15; SIGBUS/SIGSEGV in the deferred-release path of the 2026-12-03 abort,
  0x2cce48 <- 0x2ccf6c <- 0x2d9928 ... 0x2e18a0, so the same bug as the 2D stream abort). Its log just before:
  "Failed to import cross-process image memory" / "ImportTextureFromSharedHandle - Failed to import shared image", and
  the layer's "vkAllocateMemory 4921676 bytes, memory type 0: -3" (the blob refusing an OPAQUE_FD import of an
  overlay image's memory). What changes nothing: a thumbnail (`SetOverlayRaw`) or not, the client's image kept,
  shared by all overlays or new each time, `ClearOverlayTexture` 1 s before `DestroyOverlay`, 15 s between
  overlays, a different texture size per overlay, a new client process per overlay (the 3rd process's overlay
  crashes it: vrcompositor's own state). What avoids it: overlays never destroyed (4 of 4 alive, no crash), no
  `ShowDashboard` (probably never drawn, so never imported), no texture at all. A memory trace (test-only layer
  build): vrcompositor makes three exportable 4921676-byte images for the first overlay and the client imports them;
  the next overlays make none (vrclient reuses them), and the third makes a 3.4 MB one just before the crash.
  q1apps now parks a closed app's overlay (no tab) for the next app instead of destroying it (docs/desktop.md):
  Chromium opened and closed 12 times, vrcompositor up all along; `ovloop ... park` 10 of 10. Left: the user to
  check worn that a closed app's tab goes and the next app's comes with its own name and icon; Steam's own 2D stream
  overlay (same abort) is Valve's client: find what vrcompositor imports at that moment (the fd it gets from
  0x2cd2d0 and why the blob refuses it).

- vrcompositor aborts ("double free or corruption") when a 2D game streamed from the PC starts or closes: once in
  three (2026-12-02/03). The cores agree: vrcompositor writes a shared semaphore's name into a resource state that was
  already freed (0x2cce64/0x2ccf6c from 0x2d9928, 0x2e18a0; SteamVR 2.19.3), which restarts SteamVR. First blamed on
  the per-app VR overlay browsers that IN_GAMESCOPE opens in Steam's web UI (Frame mode, src/gamescopeid); those are
  now kept away (q1-steamui-patch, docs/frame-features.md) and the abort still came, at the 2nd stream start of
  2026-12-03 00:07:27, same stack. So it is vrcompositor's overlay create/destroy path, likely the same bug as the
  q1apps item (apps opened and closed, "Failed to create new shared semaphore"), not Frame mode. steamwebhelper's
  own double free on close is guarded (docs/steam-gpu.md, 2026-12-02).
  Core of 2026-12-03 00:07 read further (gdb on the headset): the abort is in vrcompositor's deferred-release queue
  (0x2d9af0 walks a per-frame list of {type, object}, 0x2d98d0 calls the object's deleting destructor), destroying a
  `CSharedImageLinux` (type 12; RTTI), whose own tree erase (0x2ccf6c/0x2cce64) hits the corrupted heap. That list had
  19 entries, no object twice; the heap held one more pointer to the image, next to a `CSharedResourceBaseLinux`. So a
  shared image is released while something still refers to it, and the next shared semaphore opened writes into it.
  Valve's lifetime bug, triggered by clients that create and drop overlay textures (Steam's 2D stream, q1apps):
  look for the client call sequence that leads to it (overlay texture set then destroyed within a frame?) to avoid it
  in our clients.

## 2026-12-21: Chromium's GPU process below vrcompositor (WebGL held the whole view at 41 fps)

Test page: a BlueMap map (WebGL 2 on ANGLE/Vulkan, the Adreno: not software), dragged around with the mouse at 60 Hz
over CDP (frames a second from `requestAnimationFrame`, test tool `glbench.py`, not kept), panels on, the dashboard
showing Chromium. At the default priority Chromium's GPU process shared vrcompositor's kgsl ring: 7 ms batches 40 times
a second, vrcompositor at 62 fps with the page left alone and 41-44 fps while dragging, Monado warping only as many
fresh frames: the whole view juddered while the page ran. The GPU is full either way (vrcompositor ~65 %, Monado ~10 %,
the page ~30 %).

The layer now gives Chromium's GPU process (`chrome`) the low global priority, as Steam's and SteamVR's web helpers
(`quest1_gpu_ring.h`, `test_gpu_ring.c`). Alternated A/B on one boot (`QUEST1_COMPAT_KEEP_PRIORITY=1` for A):

| | vrcompositor, page left alone | vrcompositor, dragging | page, dragging |
| --- | --- | --- | --- |
| default ring (before) | 62.4 fps | 42.9-43.7 fps | 38.8-40.0 fps |
| low ring | 71.8 fps | 71.6-71.9 fps | 21.2-21.6 fps |

YouTube 1080p60 (ytbench, 15 s each, alternated): dropped idle / hover 7.8 / 8.7 % and 2.9 / 10.3 % before, 3.4 / 7.7 %
and 2.3 / 10.0 % after, vrcompositor 71.6-71.9 either way. No kgsl fault or reset in dmesg. The trade: the view stays
at the panels' rate, and a heavy WebGL page gets the GPU vrcompositor leaves (half its frame rate). A faster page
needs vrcompositor's own GPU time lower (docs/performance.md, 2026-12-03: the dashboard's environment and its
dim/reflection passes, all visible).

## 2026-12-22: heavy loads held without an app ended (issue #17)

With Steam, SteamVR and the dashboard running, panels on:

- **Five YouTube tabs playing in Chromium**, 6 minutes, the tab shown changed all along: 331 MB available at the lowest,
  no process ended by q1-memguard. Chromium's budget (`app.slice`, 768 MB before its pages are reclaimed) does it.
- **Desktop mode**: its start takes MemAvailable from 973 to 492 MB with one picture in 72 missed now and then (70.8-71.8
  fps), 73 MB pushed to zram, none held over 16 ms. With Dolphin and Konsole open in it: 71.8 fps, 614 MB at the lowest,
  nothing swapped in 40 s.

## 2026-12-22: no VNC server any more

Since the first Steam session (October 2026) x11vnc showed Steam's 2D screen to a PC, a development tool that ran on every
headset and listened on every network, with a password that is the same everywhere and written in this repository: anyone on
the same Wi-Fi could see and drive Steam, signed in to its owner's account. Nothing used it any more, so it is gone: its
service, its password file, x11vnc and LibVNCServer from the build. An update removes them from an installed headset by
itself, as anything our scripts made before and no longer make (`installer/parts.py`, `ours`).

To look from a PC: `tools/headset-dev/snap.sh` (what the panels show), or over ssh a capture of the X display `:1`.

## 2026-12-22: a laser that lies still sent 48 mouse moves a second

The user, worn: YouTube at 720p60 was unusable in Chromium shown as an app. On the bench (panels on), the YouTube page lost
5 to 6 % of the pictures, 12 % with the spectator view and the encoder running, where the same kind of clip on a bare page
loses 0.4 % (3 % with them), with the GPU at 38 %. Neither the app's autogroup at nice -8 nor its GPU process at nice -8
changed anything (12 % in all three, alternated). A trace of the page's main thread: 59 hit tests and 40 mouse moves a
second. SteamVR sends a `VREvent_MouseMove` at each frame while the laser is on the overlay, moved or not, and q1apps and
q1desktop made an X motion event of each: with nothing moving, the page got 48 `mousemove` a second, all on one pixel.

`src/q1desktop/pointer_still.h`: a move goes out when it leaves the 2 pixels around the last one sent; a click goes to the
laser's exact place first, and with a button held every new pixel counts. Alternated with the program before it, same video,
7 s each: Chromium 125 and 134 % of a core before, 88 and 82 % now; pictures dropped 21 and 24 of 425 before, 11 and 15 now.
YouTube's ambient light costs about 15 % of a core more; it is the page's own setting, left as it is. Not checked worn: small
moves (sliders, text selection).

## 2026-12-23: what a page of YouTube waits for (issues #43, #47)

The user: YouTube is still too slow. Chromium 157, 1080p60 playing, the dashboard shown, panels on. The video itself: 0.5 to 4.8 % of
the frames dropped over 6 to 12 s. The page is what stops: opening another video freezes it for 0.5 to 2.6 s at a time,
scrolling down into new content for 0.3 to 0.8 s (the video and the scrolling go on, they have threads of their own).

In those freezes the page's main thread runs 84 to 98 % of the time on a big core at 2.3 GHz: not memory, not the GPU, not a wait
for a CPU. A trace of 8 s after a click: ~4.5 s in YouTube's script, 0.45 in styles, 0.2 in layout, 0.25 in garbage collection.

V8's flags do not help, a click on another video, medians of 4, one start of the browser each:

| | Long tasks | Longest freeze | Heap |
| --- | ---: | ---: | ---: |
| as installed | 2.8 s | 1.2 s | 174 MB |
| `--always-sparkplug` | 3.5 s | 1.5 s | 215 MB |
| `--no-lazy-feedback-allocation` | 3.4 s | 1.4 s | 188 MB |

So what is left there is YouTube's own code on this processor. The holes that `act.py` and `hidetr.py` count in vrcompositor's frames
are not all real: they look for the wake-up of a thread that may be awake already. Monado's `frames received` is the count to
trust (1 to 4 pictures of 144 lost as the dashboard closes, not 0.4 s of holes).

## 2026-12-23: real mice and keyboards

A Bluetooth mouse connected and did nothing, in the desktop mode either (the owner). The kernel had it (`/dev/input/event5`); nobody
read it: q1desktop and q1apps turned only the laser and SteamVR's keyboard into X input.

On the Steam Frame it is gamescope's work (3.16.17, `--vr-session-manager`, src/LibInputHandler.cpp and src/Backends/OpenVRBackend.cpp): it opens the
seat with libinput, without logind, gives the moves, buttons, wheel and keys to the window the laser was on last, and has SteamVR draw
the cursor there (`SetOverlayCursorPositionOverride`). A move of the mouse takes the pointer from the laser; the laser gets it back by
coming onto the overlay again or by a press, which is then no click.

`src/q1desktop/phys_input.h` does the same for both programs. Between the two, the one whose overlay had the laser last, or was shown
last, owns the devices (`$XDG_RUNTIME_DIR/q1-mouse-owner`), and gives them up when nothing of it is visible; what was held then goes up.
The headset's power and volume keys and its controllers are left out.

Checked on the headset with a made-up mouse and keyboard (uinput) on an X display of their own: moves, left and right buttons, wheel, a
letter; a volume key gave nothing; a Shift still held went up when the overlay was hidden. The owner then used the Bluetooth mouse worn:
it works. Left: a real keyboard, and its layout (US on the apps' display; Plasma has its own setting).

Steam's own menus and the dashboard take the laser only. The Frame's software reads the same way: only gamescope opens the mice, for
its own windows; neither vrserver nor vrcompositor (2.19.3) has any code for them, and the menus are overlays of Steam's, not windows of
gamescope's. Read, not seen on a Frame.

## 2026-12-25: hardware decoding for the rest of the system (issue #54, read in sources, nothing run)

[R] read in source (ours, the kernel at `KCOMMIT`, GStreamer 1.26, libva 2.22, FFmpeg 8.0, mpv and VLC 3.0.x), [M] measured
or written by others, [G] guessed. Nothing below was run.

### The limit is the display, not the decoder

Every program of the desktop but the Flatpak Chromium draws with llvmpipe (above). A hardware decoder saves the decoding;
the frame is still read back, scaled and painted on the CPU. A zero-copy path needs the program's renderer on the Adreno:

- GL: there is none for desktop programs.
- Vulkan through our shim: mpv's `gpu-next` and everything else on libplacebo asks for Vulkan 1.2 (`PL_VK_MIN_VERSION`)
  [R]; the Adreno 540 driver is 1.1. mpv's older `gpu` output has a Vulkan mode built on libplacebo too [G].

So what is left to gain is CPU spent on decoding, with a copy back to system memory.

### Who would gain

| Program (aarch64) | How it decodes | On the Quest 1 |
| --- | --- | --- |
| VLC (in the image) | libavcodec; VA-API plugins `libvaapi_plugin`, `libvaapi_drm_plugin` in `vlc-plugin-ffmpeg` [M] | done: `q1-vlc`, V4L2. Its VA-API wants a DRM node or a GL interop [R, G] |
| mpv, Haruna (libmpv) | off by default [M]; `v4l2m2m-copy` (FFmpeg's wrapper) [R] or `vaapi-copy` | the one real candidate, under `q1-hwdec` |
| ffmpeg | `h264/hevc/vp9_v4l2m2m`, or `-hwaccel vaapi` | V4L2 done; VA-API only with `-hwaccel_device :1` (below) |
| Chromium-family and Electron Flatpaks | VA-API | the Chromium setup, per app (`QUEST1_FLATPAK_GPU_APPS`); the flags file is Chromium's only |
| Firefox | VA-API or V4L2, both only with hardware WebRender [M: its source] | no: llvmpipe |
| Dragon Player | Qt Multimedia's FFmpeg backend [G] | no VA-API without a DRM node [G] |
| Kodi | VA-API or V4L2 into GL | llvmpipe: unlikely to be usable at all [G] |
| Showtime, Clapper (GNOME Flatpaks) | GStreamer: `va` or `v4l2` | `va` never; `v4l2` needs our library in the sandbox |
| OBS Studio | | no aarch64 Flatpak [M: Flathub] |

### A VA-API driver found by default would not reach most of them

- There is no `/dev/dri/renderD*`. FFmpeg with no device named tries only DRM and gives up (`vaGetDisplayDRM(-1)`), without
  going on to X11 [R]; `-hwaccel_device :1` reaches X11. GStreamer's `va` plugin lists devices from udev's `drm` subsystem
  and registers nothing [R]. VLC's DRM plugin opens render nodes [R]. `libquest1_gbm.so` makes one up for Chromium's
  calls only; a real node would take a DRM render driver in the kernel.
- mpv's `vaapi-copy` tries DRM, then X11 [R]: it should work with `LIBVA_DRIVER_NAME=quest1` and
  `LIBVA_DRIVERS_PATH=/usr/local/lib/dri` (the variable is taken although libva finds no DRI3 name first [R]).
- So do not set the two variables system-wide: the gain is mpv's second route, and Steam's own programs would start to see a
  VA driver they were never run with [G].

### What our VA driver lacks for them

- **Reading a frame back is probably slow.** Its surfaces are uncached ION (`ion_alloc`, flags 0) [R], and `vaGetImage`
  and a derived image read them with the CPU. Every copy-back client goes through that. The V4L2 path hands out cached
  buffers. Proposed, if measured slow (test 2): `ION_FLAG_CACHED` for the surfaces and
  `DMA_BUF_IOCTL_SYNC` (`END | WRITE`) after `copy_frame` and `PutImage`, as `quest1_vdec.c` does for its buffers; then
  check Chromium's picture again, since it imports those surfaces.
- HEVC: no, and likely never through VA-API. VA gives the count of the SPS's short-term reference picture sets and the
  size of the slice's own (`num_short_term_ref_pic_sets`, `st_rps_bits`), not the sets [R: `va_dec_hevc.h`]; a slice
  may name one by index, so the SPS cannot be written back. FFmpeg's `hevc_v4l2m2m` does HEVC already.
- 10 bit, images other than NV12, `vaPutSurface`: missing; no client above needs them for 8-bit video.
- Surfaces export as linear NV12 (modifier 0), which only our Vulkan layer imports here.
- It exports `__vaDriverInit_1_22` alone: a Flatpak runtime with an older libva would not load it [R: `va.c`].

### Flatpaks

As for Chromium: `flatpak override --system APP` with `--filesystem=host-os:ro`, `--device=all` (`/dev/video32`,
`/dev/ion`), and either `LD_PRELOAD=/run/host/usr/local/lib/libquest1_v4l2.so` (V4L2) or the two `LIBVA_*` variables
(driver path `/run/host/usr/local/lib/dri`). Per app, not global: it opens the host's files to the sandbox. Our libraries
are built against Holo's glibc and may not load in an old runtime [G].

### Memory and the stream

- A VA decoder holds venus's frame buffers, its packet buffers and the program's surfaces: of the order of 100 MB at
  1080p, several times that at 4K [G].
- msm_vidc does not refuse a session when the decoder is over its rated load: `msm_vidc_load_supported` logs "H/W is
  overloaded" and returns 0 [R]. The rating is 2 563 200 macroblocks a second (`qcom,max-hw-load`) [R]; the stream's
  decoder at 90 fps (~1.47 M) and a 1080p60 film (~0.49 M) fit [G].
- "The stream goes first" is only venus's priority: vrlink's session asks for real time and turbo (`set_low_latency`),
  the others stay non-real-time, the driver's default [R]. Nothing reserves time or memory for it. Not measured with two.

### GStreamer

The issue says its V4L2 decoders want CAPTURE set up after `SOURCE_CHANGE`. GStreamer 1.26 waits for that event only when
the OUTPUT format carries `V4L2_FMT_FLAG_DYN_RESOLUTION` (`gstv4l2videodec.c`) [R]. msm_vdec sets
`V4L2_FMT_FLAG_COMPRESSED` alone and our library passes that list through [R], so GStreamer should set CAPTURE up right
after the first packet, as libavcodec does, which works. What could still go wrong:

- its waits are `ppoll` (`GstPoll`), which our library does not hook [R]: `q1dec_poll` is bypassed;
- the "nothing changed" `SOURCE_CHANGE` made for libavcodec after a reconfiguration: GStreamer takes it for a new size
  and drains [R: `gstv4l2object.c`], with no last buffer to end that. It only sees it if its wait wins the driver's event
  against the library's thread [G];
- H.264 from an MP4 needs `h264parse` (`gst-plugins-bad`, not in the image). VP9 from a WebM needs no parser, so it can
  be tried with what is installed.

Not worth work ahead of a run: nothing installed plays video through GStreamer.

### Test, one headset slot (about 30 minutes)

Restarts and panels as AGENTS.md says (panels on, brightness at the minimum, the prox drop-in removed afterwards). Clips
in `/userdata/q1hwt/`: `h264.mp4` (1080p60 High with B-frames, 20 s), `hevc.mp4`, `vp9.webm` (1080p30), `small.webm`
(480p VP9, 120 frames). Every command under `timeout 60`, as `steamos`, `DISPLAY=:1`. Delete the folder and `pacman -Rns
mpv` afterwards. `VA='env LIBVA_DRIVER_NAME=quest1 LIBVA_DRIVERS_PATH=/usr/local/lib/dri'`.

1. Picture, for each clip: `ffmpeg -i CLIP -frames:v 120 -pix_fmt nv12 -f framemd5 -` in software;
   `q1-hwdec ffmpeg -c:v h264_v4l2m2m -i ...`; `$VA ffmpeg -hwaccel vaapi -hwaccel_device :1 -i ...` (not HEVC).
   The three lists must be the same.
2. Read-back cost, `h264.mp4`: `ffmpeg -benchmark ... -f null -` in software, V4L2, VA-API, and VA-API with
   `-hwaccel_output_format vaapi` (frames left in the surfaces). The last two differ by the copy back. Note fps, utime,
   stime, maxrss.
3. mpv (`pacman -S mpv`):
   `mpv --no-config --ao=null --vo=x11 --hwdec=H --term-status-msg='${decoder-frame-drop-count} ${frame-drop-count}' CLIP`
   for `H` = `no`, `v4l2m2m-copy` (under `q1-hwdec`), `vaapi-copy` (with `$VA`). Note that the decoder named in its log is
   the hardware one, dropped pictures at the end, CPU of the process over 15 s, MemAvailable at the lowest, vrcompositor's
   fps. Then `--vo=gpu` for the best `H`.
4. GStreamer: `q1-hwdec gst-inspect-1.0 | grep v4l2`, then
   `q1-hwdec gst-launch-1.0 -q filesrc location=small.webm ! matroskademux ! v4l2vp9dec ! videoconvert !
   video/x-raw,format=NV12 ! fdsink fd=1 | md5sum`, and the same with `vp9dec`. Same sum, and it ends by itself. If it
   hangs: again with `GST_DEBUG=v4l2*:6` into a file.

Keep hardware decoding for mpv only if it drops no more than software and takes clearly less CPU.

### Advice

**Close #54 as it is.** VP9 is in the driver (YouTube is kept on H.264 by choice), FFmpeg and VLC use venus, and the two
items left would serve no program of the image: GStreamer has no user here, and other VA-API programs stop at the missing
DRM node or at llvmpipe. If someone asks for mpv, test 3 alone settles it, and `v4l2m2m-copy` needs no new code.

## 2026-12-26: what is typed on SteamVR's keyboard, whatever the layouts (#199, #201)

The user, after a new installation: Steam's keyboard in AZERTY, KDE's layout French, and the desktop typed `q` for `a`. `fastfetch` was "not
found" for the same reason: the terminal got `fqstfetch`.

**Cause.** `q1desktop` sent each character as the key that makes it on the desktop's X display, which is always a US one. The nested kwin
takes that key and reads it with a layout of its own (`~/.config/kxkbrc`). Valve's `plasma-sync-steam-language.sh` sets that one from Steam's
language at the first start of the desktop, so everyone whose Steam is not in English had it.

**Fix.** kwin 6.5 takes characters themselves (`org_kde_kwin_fake_input` version 6, `keyboard_keysym`) and finds the key, Shift and AltGr
included. `src/q1desktop/kwin_keys.h` gives it those of SteamVR's keyboard; `quest1-desktop-input.desktop` is what lets it. kwin finds only what the
layout in use has, though: no `é` on a US one, no Latin letter at all on a Russian one. So `device/quest1-xkb.py` writes an XKB
option for every layout (`/etc/xkb`, on in `/etc/xdg/kxkbrc`): spare keys above 255, which no keyboard has, with the 925 characters that the
layouts of Steam's languages may need. The layout's own keys come first. X knows no key above 255: an X11 program in the desktop
gets the characters of the layout alone. Chinese and Korean are not there.

Checked on the headset, desktop restarted with each layout, a line typed into Konsole through the installed program's path:
`azertyAZ12;éèàçùñßä@#{€Жщґα` arrives whole with KDE in French, US, German and Russian. Real keyboards still go by KDE's layout.

Also since then: no "Return to Gaming Mode" on the desktop (#200: the Deck's; the installer leaves it out, and the desktop's start takes it away where
it is), and System Monitor is installed (#202).

## 2026-12-26: an app's icon, and the windows it leaves (read in the code)

- The sizes in `_NET_WM_ICON` are the app's word. `q1apps` multiplied them as they came: a width of 2 and a height of 0xffffffff made a step of
  zero, and the loop never ended, with every app's window in the dashboard frozen. They are checked against what is left of the property
  first, and a property that is not of 32 bits is not read (`best_icon`, `tests/test_app_icon.py`).
- An app that maps a new main window had the entries of its old ones dropped without `XDamageDestroy` and `XFreePixmap`: the X server kept
  the pictures of these windows until `q1apps` ended. Both ways out now go through `win_free`.

Not tried on a headset.
