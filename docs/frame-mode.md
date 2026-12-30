# Steam Frame identity (Steam client)

How the arm64 Steam client decides it runs on a Steam Frame (found by static analysis of the 2026-10 client):

- `Plat_IsSteamFrame_DoNotUse()` (libtier0_s.so) is just `CommandLineParamExists("-steamframe") || CommandLineParamExists("-deckard")`.
  No DMI, os-release or file is involved (the DMI reads in steamui.so are hardware-survey telemetry; the Quest kernel has no DMI anyway).
- steamui passes it to the web UI as `ON_FRAME=true` (webhelper_js.txt, "Storing new config params"). The OOBE picks its variant with
  `ON_FRAME ? Frame : (device == Steam Machine ? Machine : generic)`, so without the flag the Machine/generic first-boot
  screen ("plug the controller into the box") appears; with it the Frame OOBE (Frame graphics, no QR code, Continue enabled once both
  controllers are connected) and the Frame UI paths are used.
- `-deckard` is equivalent for this predicate; `-steamframe` is the one we use.

## What is installed

`steam.service` drop-in `/etc/systemd/system/steam.service.d/vr.conf` runs
`steam-q1 -gamepadui -steamos3 -steamdeck -steamframe -skipinitialbootstrap` (also the default ExecStart in device/holo-steam-session.sh).
Revert: put the old args back (`/etc/systemd/system/steam.service.d/vr.conf.bak-frameid` is the pre-change copy), `systemctl daemon-reload`, restart steam.

## The user manager after a short login (2026-12-20)

Steam and SteamVR run as system services and need the steamos user manager for D-Bus and PipeWire.
`Wants=user@1000.service` starts it, but the installed Quest had `Linger=no`. After a temporary login,
logind stops it on the last logout plus `UserStopDelaySec` (10 s). Six groups of short `runuser` calls
ended 10.2–10.5 s before logind removed the corresponding manager sessions. SteamVR hit its start limit.

The boot itself opens such a login. On one boot, `holo-audio` restarted PipeWire through
`systemctl --user -M steamos@` and the login closed at 14.323 s. At 24.519 s systemd stopped
`user@1000`, taking down the audio sockets and the bus. A ThreadPoolSingl trap followed at 26.714 s
and SteamVR exited at 26.902 s. The manager started again at 29.273 s. The trap's cause is unconfirmed.

`holo-steam-session.sh` now creates the steamos linger marker when building the image offline. On the same
Quest, after creating the marker, a read-only `systemctl --user -M steamos@ is-active` query opened and
closed a login. Sixteen seconds later the manager, Steam, SteamVR, session, dashboard and four user
services kept their processes and the bus, Pulse and PipeWire sockets kept their inodes.

On the next boot the audio login closed at 14.446 s. At 94.68 s the manager had stayed up since 9.287 s,
SteamVR had zero restarts and there were no core notices. Steam itself still exited cleanly once at
31.410 s and restarted. Both boots used the installed image's older startup ordering and a silent splash.
The test in `tests/test_boot_units.py` checks the marker on an empty root and on a repeat setup.

## Steam client updates (2026-12-17, issue #108)

Steam downloads a client update while it runs and installs it at its next start, except with `-skipinitialbootstrap`,
which skips that step along with the rest of the start-up check. The flag came on 2026-11-21 for a fresh install's first
boot with no network, and from then on updates were downloaded and never installed: Steam kept asking for a restart
(`bootstrap_log.txt`: "uninstalled manifest found", no "Found pending update" after it).

`steam-q1` now leaves the flag out for a start when an update is ready: `device/q1-steam-update.sh` compares the two
manifests of `package/` and checks that every package of the new one is there with its size. With one missing and no
network Steam would stop at "Steam needs to be online to update". One try for each version and boot, so that an
installation that fails does not keep Steam from starting. Tests: `tests/test_steam_update.py`.

Checked with the update that was waiting (1794536281 -> 1797451042): installed in 25 s at the next start, then Steam's own
restart, with the flag again. 700 MB of `/` were needed during the installation, and 1.6 GB more were free after it.

What such an update broke of ours, both tied to an address in Valve's files and now found by the code around it:
- the quick menu's Performance tab (`src/gamescopeid/config_site.h`);
- the guard against steamwebhelper's double free when a streamed game closes (`src/memtrim/holder_code.h`), which had
  switched itself off.

After it: the dashboard, the bar's popups, the quick menu's five tabs and Steam's audio client were there. Not checked
yet with this client: a stream, Remote Play's spectator view, sound heard, a fresh install's first boot.

## Caveats found

- With the flag, Steam's desktop (Xvfb) window stays black (the Frame has none) and, in our test, the SteamVR dashboard showed no Steam
  panel (environment only) when checked 2.5 min after the restart; baseline without the flag showed the Steam library panel.
  The user reported Steam is recognised as a Frame; the dashboard panel state under the flag was not conclusively settled.
- `src/frameid/` is an optional LD_PRELOAD shim (libframeid.so, build.sh with aarch64-linux-gnu-gcc) that overrides the predicate per
  call site (module:offset, env FRAMEID_FALSE / FRAMEID_FILE / FRAMEID_LOG) to separate "Frame UI" from other Frame-only code paths.
  Call sites seen: 13 in steamclient.so, 10 in steamui.so, 1 in chromehtml.so (offsets are for the 2026-10-21 build). Not required by default.
- The log line "IClientVR::BServeVRGamepadUIOverlay took too long" appears only when the call is slow: not a reliable signal.
  Check the dashboard instead: `runuser -u steamos -- touch /tmp/quest1-snap` writes /tmp/quest1-snap.ppm.


## An empty power menu in the first setup (2026-12-27, issue #272)

Steam's power menu shows Sleep, Shut down and Restart when SteamVR's `dashboard.allowSystemSleep`, `allowSystemShutdown` and
`allowSystemRestart` are on, and hides "Restart SteamVR" during the first setup. The Frame has the three in its driver's settings;
here `quest1-frame-settings` writes them into the user's `steamvr.vrsettings` before each start. On a new headset SteamVR can start
before Steam made its `config` folder: the script then wrote nothing, said so in the journal only, and SteamVR ran with its own
defaults, the three off, until its next start. The script makes the folder itself now. Shown by running the script without the folder
(before: no file; after: the settings), not yet on a newly installed headset. A setup replayed on a headset that has the folder does not show it.

## Notes moved from the to-do list (2026-11-08): Power

History of measurements, fixes and open points as they were written in docs/todo.md (the to-do list until
2026-12-15; the open work is in the GitHub issues since).

- Power button and sleep work (2026-11-02: short press = Steam's sleep, panels off and Meta's
  tracking asleep with its cameras; 1 s press = Steam's power menu). Left (user, 2026-11-03):
  - the sleep animation shows inside the dashboard panel instead of full screen, and it is
    SteamOS's (deck-suspend-animation), the Frame's one if it has its own;
  - real sleep (since 2026-12-16 the default and checked, docs/sleep.md): suspend to RAM worked (opt-in) but on resume Meta's
    tracking was lost (head spinning), the sound gone, the proximity sensor kept waking the headset
    while worn (SyncBoss "wakeup received", irq 271), and the fan and power LED stayed on.
    syncboss_spi.c (Meta's kernel) eats PROX_ON until a PROX_OFF when suspended while worn.
    2026-12-15/16: each of these has a fix in docs/sleep.md (Meta's stack stopped around the suspend, sound redone,
    Monado's proximity handle closed, fan patch), not yet run on the headset.
- Steam's hardware type is the Frame's since 2026-11-16 (user: "frame mode"): `eGamingDeviceType` 5001 in
  `SteamClient.System.GetSystemInfo()`, so the library shows the Frame's compatibility ratings
  (`steam_frame_compat_category`). steamclient.so (0x1799e80) reads /proc/device-tree/compatible and model and
  gives 5001 when the first starts with "qcom" and the second with "SM8650" (a prefix test, 0x1738580: a model
  merely containing "SM8650" still gave 541, "SteamOS on other hardware", checked by calling that function in a
  test process). steam.service alone sees the model "SM8650 (Oculus Quest vs1 as a Steam Frame)" bound over the
  device tree's (`BindReadOnlyPaths`, device/holo-steam-session.sh); OS updates from Steam's settings are stubbed
  there too. 5001 also switches other Frame paths in steamclient.so (its system update and hardware ones): watch
  Steam's log for Frame hardware calls that fail here.
- Steam's own startup movie (each Steam start, also after a SteamVR restart) is SteamOS's: Steam
  picks it from its hardware type (5001 = Frame, read from /proc/device-tree: the Frame's DT says
  qcom,sm8650-deckard), not from -steamframe; to check now that the type is 5001. The boot animation (q1splash) plays the Frame's, and its last
  frame (the Steam logo) stays on the panels until SteamVR's first one (`/run/quest1-splash-hold`: Monado takes
  the panels over when vrcompositor's layer connects; q1splash blanks them itself after 60 s). Monado's own frames
  at its start (black) used to replace it. While the headset is not worn before that, Monado asks q1splash to turn
  the panels off (`/run/quest1-splash-off`) and q1splash lights them again with the logo when it is put back on.
  Monado used to take the panels over then, and they came back black until SteamVR's first frame (2026-11-11).
  GStreamer only sees the plugins the movie needs, with a registry of its own (device/holo-bootsplash.sh):
  scanning all of them opened the venus decoder, whose open waits ~60 s for its firmware, so the 30 s unit was
  killed before the registry was written and no boot showed anything (2026-11-11).
- **From the logo to SteamVR** (2026-12-26, issue #257): the owner missed the fade between the two. It had never been ours: vrcompositor fades to black and
  back at a change of refresh rate, and the panels go from 72 to 90 Hz 0.3 s after Monado takes them over; the driver told it not to on 2026-12-25 (85e3e78e,
  for the Quest games' sake). Now Monado, when SteamVR has its first picture, makes `/run/quest1-splash-fade` and waits (0.6 s at most); q1splash
  shows the logo darker at each vsync, to black in 18 of them, and unlinks the file; Monado takes the panels and lets the brightness come up over 0.4 s with
  the panels' colour gains (`quest1_splash_fade.h`, used by both). At any rate, and at the headset's start alone.
  Worn (2026-12-26): the fade is there, and the whole screen flashed white as SteamVR came. It is the change of rate again, 0.25 s after the takeover, in the
  middle of the fade (seen on 2026-12-21 too, "at the movie's 60 Hz"); vrcompositor's own fade had hidden it. The panels now stay black until they run
  at the rate SteamVR asks for, and the brightness comes up after that.
  Worn again: still white, now during the fade (2026-12-27). The takeover comes with Monado's own first picture, SteamVR's follows 0.3 to 1.3 s later (three starts), and until it
  no rate is asked for, which was read as "nothing to wait for". The dark lasts until SteamVR's first picture and its rate now, 4 s at most. What SteamVR draws is not white:
  its first pictures, photographed from Monado's output, have a mean of 11 to 31 of 255 and under 1 % near white.
  Worn a third time: still there, with the change of rate in the dark. And the owner found the rest: only the first change to 90 Hz since the start does it. The display engine counts one
  underrun on each interface, 33 ms after that request, and none at the next five changes. The kernel takes the panels over lit from the bootloader (`cont_splash_enabled`), and then leaves out
  its own timings and prefetch (`mdss_mdp_video_ctx_setup`); the first change of rate writes them all at once. So once the logo is dark Monado powers the panels down and up, still in the dark.
  With it, on the headset: no underrun at the first change to 90 Hz (one at each start before), 0.56 s more of black. Worn (2026-12-27): no flash.
- The boot logo (2026-12-05, user: the Meta logo stayed until the panels went black, then the animation came; wanted:
  the Steam Frame logo "exactly where and at the distance the boot animation starts", and no black in between). The
  first ~2 s of Meta's logo are XBL's, signed, and stay: XBL and ABL are never touched. Then the bootloader's frame
  stayed on the panels until a hand-made `holo-panel-off.service` blanked them at sysinit (against burn-in), and
  the panels were black until q1splash, which needs gralloc and PipeWire and starts late. Now
  `quest1-bootlogo.service` (`src/q1splash/q1logo.c`, no libhybris: an ION buffer) commits the animation's first frame
  (the Steam Frame logo) at sysinit, drawn exactly as q1splash draws its frames (centred on each lens axis, same
  pipes), and q1splash starts with that same frame, so the boot goes logo to logo to the animation. The frame is the
  movie's own, kept by q1splash in `/var/cache/q1splash/first.rgba` (raw RGBA, made on the headset from the user's
  Steam install: nothing of Valve's is in the repository). q1logo leaves once q1splash has committed
  (`/run/quest1-splash-lit`); with no frame cached (first boot) or no animation within 90 s it blanks the panels as
  holo-panel-off did.
  Same day, worn (user): the logo came late (7.3 s into the kernel, "when the headset showed up on the PC's USB"),
  and a short black flicker came as the animation started. Now:
  - q1logo starts from the initramfs right after the root is mounted (`initrd/init`, chrooted into the root, which
    holds the binary and the frame; the systemd unit is skipped then, `/run/quest1-bootlogo-early`);
  - the kernel's raid6 and xor speed tests (btrfs) measured for 2.7 s and 0.45 s before init; they measure for
    2 jiffies now (`kernel/boot-bench-short.patch`; the same algorithms win: neonx4, 32regs). Init starts at 3.05 s
    instead of 5.54, and the logo is on at 3.5 s instead of 7.3. What is left before init is mostly the charger's
    probe (QPNP SMB2, 1.4 s);
  - the flicker: q1splash's first commit has the same layers as q1logo's, so MDSS skips their validation, and only
    validation gives a pipe to the committing client: the pipes stayed q1logo's, and q1logo's close released them
    under q1splash, a commit with no layers (traced: `mdp_commit` at the minimum bandwidth right after the handover).
    `kernel/mdss-pipe-owner.patch` gives such pipes to the client that commits them; traced again: no commit
    without layers at the handover.
  - the animation's sound came late, its first click and its end after the picture's (user, worn): it was a second
    GStreamer pipeline, on its own clock, played its sink's latency late. Picture and sound are now one pipeline
    (`q1splash-play` in `device/holo-bootsplash.sh`).
  Checked worn after these changes (user, 2026-12-05): "the boot animation is perfect".

  Boot timeline markers: `q1splash.c` logs `q1splash: cached first frame on the panels` and
  `q1splash: first animated frame on the panels` (2026-12-18), next to q1logo's logo/handover/blank
  lines and the layer's `direct scanout: on the panels`. `tools/boot-investigate.py visual` measures
  the gap from the kernel handoff (the bootloader still shows its Meta logo before that; Linux has no
  timestamp for it) to the initramfs logo and first animated frame, and warns on black handoffs or a
  reached blanking timeout. The 90 s q1logo give-up and 60 s q1splash hold are unchanged.
- Bootloader display (2026-12-18). After shutdown on USB the user saw the Meta logo, the unlocked
  bootloader notice, then the Meta logo again. USB readback confirmed charger mode, a running
  `q1charger`, and a black test image still on `sde33`. Both BMPs used only black pixels. The active
  slot was B and both bootloader partition hashes matched the files examined offline.
  - First frame. XBL holds a gzip stream at file offset `0xb5760`. Its decoded firmware volume
    contains a 1412 × 148, 24-bit `logo1.bmp` at `0x3bc654`. Each eye has the two loops of the Meta
    logo. The original splash partition images each have a single ring per eye. In EnvDxe, the
    renderer requests `logo1.bmp` at RVA `0x3e24`. The loader checks `EnablePlatPartition` and can
    fall back to a named file in the firmware volume. The embedded bitmap is the best match for
    the observation. We have no runtime trace of which read succeeded.
  - Notice and second frame. ABL's LZMA stream at file offset `0x3078` contains the EFI application.
    The warning menu saves the existing screen before clearing it. Its timeout and resume paths for
    the unlocked warning clear the menu and copy that saved screen back. The two calls through
    EFI_GRAPHICS_OUTPUT_PROTOCOL.Blt at application RVAs `0x17394` and `0x176ac` use operations
    1 (video to buffer) and 2 (buffer to video), with the same buffer at `0x820d8`. This explains
    the repeat without a second asset load. The calls were traced statically.
  - The panel override getter and setter both call a support check that always returns false in
    this ABL. The charger kernel exposed no EFI variable interface. Both the initramfs logo and
    `q1charger` run after the warning. No supported control for these earlier frames was found.
    This investigation made no changes to firmware, partitions or boot settings.
- Can a file override the first frame? (2026-12-18, same slot B, read-only checks.)
  EnvDxe asks UEFI Config Lib for `EnablePlatPartition`. The output starts at zero. Only a successful
  lookup returning 1 selects the external file search. The embedded `uefiplat.cfg` names
  `uefiplatLA.cfg`, but the success path for that filename in this build makes no load call.
  Neither the base configuration nor the decoded volume contains an assignment to the key.
  - Even with the key set, the storage selector functions return 0 and 1 respectively, selecting
    the UFS path. It opens a file via EFI Simple File System on a handle filtered by partition
    type `543c031a-4cb6-4897-bffe-4b485768a8ad`. Compared the first 16 bytes of each GPT entry
    on all six UFS units in disk byte order. None of the 57 populated entries matched (224 slots
    checked, 128 bytes each). The same scan identified the splash control at entry 33 on sde.
    A black file in the SteamOS root or a raw bitmap on sde33 would miss this lookup.
  - The fallback passes the volume identifier at EnvDxe RVA `0xd148` to the loader. It matches
    the extended header at offset `0x68` of the decoded XBL volume containing the stereo bitmap.
    Neither the kernel log nor the available pstore record contained a matching loader event.
  - ABL selects the unlocked message with a fixed ten-second timeout. Its callback handles the
    power key for immediate resume or waits for elapsed milliseconds to reach 10,000. Both paths
    restore the saved frame. The duration is from disassembly, not a stopwatch measurement.
    No separate preference to hide the notice was found. The live kernel logged
    `q1charger: panels off` after handover.
- Can XBL leave the panels off? (2026-12-18, read-only.) DisplayDxe in the decoded slot B firmware
  volume has its own settings reader, separate from ABL's panel command. The initial display setup
  calls the override parser before hardware initialization. Both `DisplayPanelOverride` and
  `DISABLEDISPLAY` reach the same reader. The latter check is conditional on the secondary display
  being available, so its name alone says little about the headset panels.
  - The reader (DisplayDxe RVA `0xc124`) appends `.cfg` and requests `logfs`. Before opening the
    file, the volume check calls UEFI Config Lib for `EnableLogFsSyncInRetail`. For logfs the lookup
    must succeed and return 1. The embedded configuration sets it to 0. This blocks the read even
    if a matching file exists. This is a static trace, with no runtime measurement of the key.
  - On the headset, sysfs identified sde36 as logfs. Read its FAT geometry and counted root entries
    without mounting it. There was one live short entry, no long entries and no CFG files. No write
    was attempted. The absence of Linux EFI variables alone would not have ruled out this file path.
  - ABL's charger-screen flag participates in deciding whether to pass `androidboot.mode=charger`.
    Changing it could prevent the initramfs from starting q1charger. It cannot affect the earlier
    XBL draw. No independent warning visibility preference was found in the paths checked.
- **Plugged-in shutdown (2026-12-18, verified on USB).** The extra boot was avoidable. SteamOS now
  shuts down its services and hands the running kernel to `q1charger` in RAM. This skips both Meta
  frames and the unlocked warning on the way into charging. On the development headset kernel
  uptime advanced from 747.39 s before poweroff to 756.30 s with the charger running. The old root
  was detached and the framebuffer reported `panel_power_on = 0`. See
  [the charger handoff](rootfs-build.md#direct-handoff-on-plugged-in-shutdown-2026-12-18).
  Cold starts, including plugging a cable into a powered-off headset, and restarts still run XBL and ABL.
- Panels when the headset is taken off and put on (2026-12-05, user: they took "a moment" to light up, and showed
  "an old picture for one frame"). Each put-on took 290-320 ms from the proximity event to the panels lit: mdss's
  power-on sequence (FBIOBLANK unblank). Monado now keeps the panels powered and black for 5 minutes after the
  headset is taken off (`MDP_DARK_HOLD_NS`, a plain black fill on both pipes; black lights no pixel of these OLED
  panels) and powers them down after that, or at once in standby; put back on within those 5 minutes, they light
  with the next commit. The old picture was the newest frame Monado had, made while not worn (vrcompositor at 2
  frames a second): now, at put-on, Monado removes `/tmp/quest1-panels-off` at once (the layer goes back to every
  frame within 50 ms) and lights the panels with the first frame made after the put-on, or after 250 ms
  (`MDP_PUTON_WAIT_NS`). Checked: the black fill accepted ("panels dark" in Monado's log); user, worn: both fixed.
- Restart from Steam: retest. If it works, drop the sshd `pam_systemd` workaround in
  `device/holo-perf.sh`.


## Notes moved from the to-do list (2026-11-08): Steam settings

History of measurements, fixes and open points as they were written in docs/todo.md (the to-do list until
2026-12-15; the open work is in the GitHub issues since).

- The timezone dropdown (Settings, next to the 24-hour clock) is hidden: Steam shows it only when
  `IN_GAMESCOPE && IS_STEAMOS` (steamui library.js, export XM). Our Steam runs under Xvfb, not gamescope. The user
  wants it (2026-11-03); meanwhile the system timezone is set with timedatectl (Europe/Paris). Find what sets
  IN_GAMESCOPE and whether it can be set without gamescope's other paths; check IS_STEAMOS too (os-release is now
  ID=steamos, device/holo-identity.sh).
  2026-11-07: `IN_GAMESCOPE=true` is set by steamui.so itself (native), along with its gamescope controller
  (CGamescopeControllerLinux, gamescope-control Wayland protocol): not a flag to set alone.

## SteamVR's global render resolution slider (findings, 2026-11-09)

The Frame has no global resolution slider. `Prop_Hmd_RecommendedResolutionIsPerApp_Bool` (2121) hides it here too,
but games without their own setting then get vrcompositor's automatic 150 % (1496x1664); `GpuSpeed/ignoreGpuSpeed`
(back to 1224x1360) also drops vrcompositor's own scene to 1224x1360 and broke scene mode. Both reverted (commit
10eb27f).

## The render resolution fixed at the current one, as on the Frame (2026-12-03)

User: by default the resolution was "custom" and could be changed (SteamVR's video settings and the Performance tab);
the default must be the current resolution, not changeable. Custom came from our own settings
(`supersampleManualOverride: true`, `supersampleScale: 1` in holo-frame-mode.sh). Now:

- driver_quest1 sets property 2121 again (vrserver 2.19.3 reads it at 0x150e90 into the settings page's
  `systemInfo.resolution_per_app`): the global Auto/Custom control is hidden, as on the Frame.
- quest1-frame-settings (run before each SteamVR start) forces `supersampleManualOverride: false`,
  `supersampleScale: 1.0`, and pins the range to 100 %: `recommendedResolutionMultiplierMin` and `...Max` = 1.0
  (the Frame's own file has 0.45 and 2.5), `showRecommendedResolutionPercentage: false`. The pinned range is what
  keeps the 150 % automatic scale of 2026-11-09 away.

Measured after a SteamVR restart: the settings file holds those values, and vrcompositor's scene is still 1500x1664
(the size it had with Custom 100 %).

## Notes moved from the to-do list (2026-12-05)

The entries of docs/todo.md for this area as they stood on 2026-12-05, kept here for their history; what was
left moved to the GitHub issues on 2026-12-15.

- SteamVR's render resolution, done 2026-12-03 (docs/frame-mode.md): the user to check that SteamVR's video settings
  and Steam's Performance tab no longer offer a custom resolution, and that games look as sharp as before.

- VR keyboard in Steam's own pages (issue #6, fixed 2026-12-05 in q1-steamui-patch, docs/frame-features.md):
  to check worn: type in the library's search field and in another Steam text field; then answer the issue.
- Steam's first-run setup of the Frame (installer/README.md, third run): runs on the development headset with the
  factory-image file; to see on a fresh install: Steam's own update during the setup, the reboot (a flashed install
  restarts into SteamOS), then the login. (The Wi-Fi password: in Steam's Internet settings, Connect on a protected
  network opens "Enter password for ..." with the field focused and SteamVR's keyboard shown, 2026-11-29.)
- Frame mode (docs/frame-mode.md, 2026-11-16: device type 5001): the user to check that the library shows the Frame's
  compatibility ratings and that nothing else in Steam broke (its settings' System and update pages, the startup
  movie).

## Power

- The sleep animation shows inside the dashboard panel instead of full screen.
- Real sleep (suspend to RAM): the default since 2026-12-16, checked on the headset (docs/sleep.md); left there: an
  overnight drain and the low-battery power-off.
- Restart from Steam: with the OS started by `fastboot boot` it restarts into Android; test it once the OS is
  flashed (user), then drop the sshd `pam_systemd` workaround in `device/holo-perf.sh` if it works.
- Shut down from Steam (user, 2026-11-21): the headset "crashed" instead of powering off (the user then held power,
  it came back in Android). The memory log on `/userdata` stops in the middle of the shutdown with nothing wrong in
  it. To check: whether the kernel's power-off takes the modem down (Linux cannot stop it, and a stop hangs the SoC,
  docs: `device/holo-android-modem.sh`), which would leave a hang then the watchdog's reboot into Android.
  2026-11-29: the reboot path is clean. Captured to the PC to its very end (a /dev/kmsg reader spared by
  systemd-shutdown through an argv[0] starting with "@", writing each line to the USB serial console, COM6 on the PC):
  logind Reboot as Steam calls it, units stopped, SIGTERM/SIGKILL, unmounts, loops, then the restart; Android was up
  29 s after the call. A power-off differs only in the kernel's last call. Most likely explanation: the headset was
  on USB, and a Qualcomm device powered off with a charger starts again in charger mode (`androidboot.mode=charger`);
  booted with `fastboot boot`, that is Android's boot image, screen off: it looks like a crash, and holding power
  starts Android. Update 2026-12-18, plugged shutdown now enters charger mode directly (above).
  Unplugged shutdown from Steam still needs a physical check.
- Charging while off (user, 2026-11-16): plugged in while off, the headset boots into a charging-only mode (the
  bootloader starts the boot image in charger mode: `androidboot.mode=charger` on the command line, Meta's OS then
  shows its battery screen and charges). Once SteamOS is flashed, that boot would start the whole of SteamOS. The
  initramfs has to see charger mode and run something instead. The decision changed 2026-12-18: only our own
  `q1charger` (panels off, LED from the battery state, power key reboots), not Meta's own charger from the stock
  image — measured on the headset, its HIDL calls failed at every poll and its battery screen never drew
  (docs/rootfs-build.md, "Charger mode").

## Steam Frame features

- Steam's quick menu (docs/frame-features.md): the Performance tab and the time zone setting show (user, 2026-11-17).
  Left: check worn the manual GPU clock and the performance overlay's levels (`q1-perfhud`); a frame rate limiter
  (needs gamescope's atoms outside VR; in VR the Playtime profile, not set).
- Our own tab in Steam's quick menu for headset-specific settings (docs/steam-quick-menu.md, researched 2026-12-02,
  not prototyped): probe the QAM component through CDP on SharedJSContext (this Steam builds the tab list inside a plain
  function, not in the memo Decky patches), then a throwaway tab, then the injector service `q1qamd` + local HTTP
  service, and a `device/` script that creates `.cef-enable-remote-debugging` (today only a test leftover).

## 2026-12-15: real sleep

See docs/sleep.md (kernel suspend: tracking stack stopped around it, sound redone, fan and battery guard).

## 2026-12-18: start the picture first and overlap compositor initialization (#123, #125)

Only gralloc gates the movie. GStreamer decodes the two streams with one clock. The audio
branch synchronizes raw 48 kHz stereo samples before a leaky queue. A reader discards PCM
until both the Pulse socket and the audio setup marker exist, then feeds the current audio
to pacat. This avoids a second decoder and a delayed replay. If audio becomes ready after
the movie, the whole movie is silent. The 15 s decoder deadline remains in force after
systemd receives READY.

q1splash acquires the existing hold-file lock at the first successful movie frame, then
signals READY. Monado can initialize once tracking is ready. Its first takeover waits for
the same lock. At end of playback the player releases the lock and keeps handling proximity
and the last frame until Monado unlinks the file or the hold times out. No new panel writer
or second handoff file is involved.

With the earlier player alone SteamVR began starting at 11.321 s. With the new lock protocol,
the splash signalled ready at 5.189 s and finished its 270 frames at 9.994 s with zero failed
commits. Monado started at 10.773 s and SteamVR at 10.775 s. Tracking finished at 10.770 s,
so this boot did not exercise an early Monado takeover. The headset was unworn and the panels
went off. Audio was ready at 10.183 s, too late for this movie. Steam restarted once after a
shutdown at about 25 s. No kernel core was logged. The reason for that exit was not established.

A host test contends for the hold file from another descriptor, waits for the player to
release it and unlinks it in a child process. A synthetic VP9/Opus movie produced 30 RGBA
frames with missing audio and with a fake sink. The latter received 184,320 bytes of PCM.
The late-attach test drops the intro and forwards the current sample. Worn visual continuity
and perceived sound synchronization still need a human check.

With the 2026-12-18 timeline markers in a rebuilt boot image, q1splash and Vulkan layer (RAM
boot, unworn, 2026-12-18): q1logo's logo was on the panels at 2.402 s (dmesg), q1splash's cached
first frame at 10.097 s and its first animated frame at 10.654 s; 270 frames with 0 failed commits
ended at 15.170 s, the removed headset made q1splash power the panels down at 15.441 s, and
SteamVR's direct scanout reached the panels at 20.582 s. `tools/boot-investigate.py visual` reports
the 10.654->15.170 s animation and 15.170->20.582 s to SteamVR on the journal; the q1logo marker is
only in dmesg (no q1splash handover line is logged when the panels were powered off before the
takeover).

## 2026-12-18: vrcmd waits for Steam's startup (#1)

On every boot the first Steam run exited cleanly ~2 s after vrserver called
`ISteamUtils::StartVRDashboard`, and `steam.service` started it again ~10 s later (the one clean
exit per boot in docs/performance.md). The call fires ~0.3-0.5 s after vrcmd connects and
vrcompositor starts; vrcmd was started by `quest1-vrsession.service` with `ExecStartPre=/bin/sleep
8`, placing `StartVRDashboard` ~7.9 s after vrserver start, often before Steam had finished its
startup (~9-10 s after launch). Delaying vrserver by 2 s or 4 s let Steam survive, and in the
failing boot `StartVRDashboard` (21:35:01.525) arrived 0.5 s before `System startup time`; the
diagnostic preload saw no `_exit` from the main `steam` process and the unit recorded status 0.

`quest1-vrsession.service` now uses `ExecStartPre=/usr/local/sbin/quest1-wait-steam`
(`device/holo-frame-mode.sh`) instead of the fixed sleep: it waits (at most 20 s) for the current
`steam.service` run's `STARTUP gamepad main window painted` line in `console_log.txt`, adds a
2 s margin, and keeps the old 8 s minimum for vrserver's driver and Monado. Five consecutive
boots survived with `NRestarts=0` and no Steam exit; `StartVRDashboard` followed the painted line
by 2.1-2.5 s. Host tests are in `tests/test_vrsession_wait.py`.

## 2026-12-19 Steam log changes during startup

The wait helper now checks the log's inode, size and modification time before reading the
painted timestamp. A missing log stays eligible for polling. A replacement or truncation can
supply a current marker even if the file is shorter than the previous run's log. Uptime bounds
the wait independently of wall clock adjustments. The 20 s polling limit can be followed by
the 2 s safety margin.

## 2026-12-19 Let Monado initialize while the movie waits for audio

The earlier late-attach audio experiment above was superseded by the synchronized
player in [audio.md](audio.md). The producer now waits for the real sink while
q1splash commits the cached logo. A successful cached commit takes the hold lock
before READY. Without a usable cache or if that commit fails, the first successful
movie frame does the same. The player keeps the lock through playback, including
blanking on a decoder failure before frame one. The 8 s audio wait, 15 s playback
limit and 60 s final-frame hold are unchanged.

Silent host and headset tests used simulated commits and a real competing flock.
Cold boot, visible continuity and audio timing still need a live test.

## 2026-12-19 Wait for Steam startup completion

The gamepad window can paint before Steam finishes starting, and Steam can
finish without painting it. Use the current run's timestamped
`System startup time` line instead. The two-second margin for new markers,
eight-second driver minimum and twenty-second polling bound stay in place.
If Steam exits anyway, systemd waits one second before its first retry and
five seconds for subsequent retries. See [the headset comparison](performance.md#steam-completion-and-retry).

## 2026-12-19 The dashboard opens when Steam's VR page is there (ported from the fork, 2026-12-10)

`quest1-frame-dashboard.service` opened the dashboard (Steam's VR UI as the main panel) with `vrdash show` a fixed
25 s after vrdashboard started, and `vrdashboard-run` 30 s after it replaced a dashboard whose vrwebhelper had
died: the time it took on the slowest boot, paid on every boot. `vrdash show --wait S` (src/steamvr-quest1/
vrdash.cpp) now checks once a second for the overlay of Steam's main VR page (`valve.steam.gamepadui.main`, the
`SteamVR` CEF target), opens the dashboard as soon as it exists, asks again until `IsDashboardVisible()` says it
shows, retries `VR_Init` while vrserver starts, and at the latest after S seconds (40 at boot, 45 after a
dashboard restart) opens it whatever is there, as before. Ported with the fork's other changes to the same units:
`TimeoutStartSec=120` so the 60 s compositor wait, the 5 s settling and the 45 s overlay wait fit on a slow boot,
the compositor poll checks twice a second instead of every 2 s (same 60 s bound), and the watcher reads
`/proc/<pid>/comm` with the shell builtin instead of forking `cat`, escalating to `kill -9` only when vrdashboard
is still up. The tool compiles and links against OpenVR's headers and library on the PC (`tests/components.py`
checks it with `Q1_SDK_DIR`). **Not yet checked on the headset:** the time from boot to the panel (the unit's
journal prints "Steam's VR page found after N s"), the panel's content when it opens that early, and the faster
poll on a cold boot.

## 2026-12-21 Our own boot animation, at the bootloader logo's depth

The boot no longer starts on the Steam Frame logo. `src/q1splash/quest1-boot_450x450.webm` (4.98 s, 298 frames, VP9 and
Opus, 0.7 MB) starts on the logo the bootloader shows (Meta's, same size and place), which turns into the Frame's blue
ball, and then plays the end of the Frame's startup movie (the cube and the Steam logo) with its sound.
`tools/bootanim/make_bootanim.py` makes it from Meta's logo (`/system/etc/meta_logo.png` of the Quest 1's system
partition) and Steam's `steamframe_startup_450x450.webm`; the docstring gives the steps. Details asked by the user and
kept in the script:

- **Sound.** The movie's click (onset 0.369 s) falls on the ball's arrival. The whole sound is delayed by
  `HOLD+MORPH+POP-1-JOIN` = 28 frames so that the click starts one frame before the ball's peak (user, on the earlier
  version: the click came "too late, so it feels missed"), and from the joining frame on picture and sound are the
  movie's own, in its time.
- **Bounce.** The ball overshoots by 24 % and bounces (8.5-frame period, damped over 13 frames); the first 5 movie frames
  after the join get their ball redrawn (`reball`) under the cube's lines, with the old edge's VP9 chroma ring removed.
- **Install.** `device/holo-bootsplash.sh` installs it as `/usr/local/share/q1splash/boot.webm` and writes its first
  frame to `/var/cache/q1splash/first.rgba` (what q1logo shows from the initramfs); `q1splash-play` plays it, Steam's
  movie only when it is missing.
- **Depth.** q1logo and q1splash drew at the lens axes (72 px from each half's centre, the picture at infinity); the
  user saw the logo jump back when the OS replaced the bootloader's ("it recedes much further"; with the Frame logo it
  was less visible). The Oculus logo in the splash partition (`splash`, 2880x1600 BMPs) sits 132 px towards the nose;
  the Meta logo the bootloader really shows is not in any dump (xbl, abl). Set by eye first (123, one boot per value),
  then measured the same day: 125, "The bootloader's logo measured" below.

Checked on the headset (2026-12-21, several boots): "298 frames shown, 0 failed commits", the cache not rewritten by
q1splash (its first frame is the installed one), the sound played. Seen by the user: the animation sometimes lags. q1splash now logs the frames shown late (more than two movie frames
after the one before): after the full install below, 1 to 3 of 298 per boot, the longest gap 39-50 ms.
Monado started during it on that boot (first frame at 16.4 s, Monado at 17.5 s, last frame 21.6 s: 5.2 s for 4.98 s of
movie), since "Let Monado initialize while the movie waits for audio" above; once the whole repository was installed
(docs/rootfs-build.md, 2026-12-21) the movie took 4.96-5.00 s.

## 2026-12-21 The bootloader's logo measured, not guessed

With 123 px, set by eye, the user still saw the logo recede "very very slightly" when the OS took the panels over. The
bootloader's picture never needs guessing: it is still in memory while the kernel boots. The device tree reserves
`splash_region` (0x9d400000, 36 MiB), and the display controller scans it out until our first commit.

How it was read (nothing written to the headset's partitions, `fastboot boot` only): the kernel built with
`CONFIG_DEVMEM=y`, and in `initrd/init`, just before the hand-over to the root, a program that maps 2880x1600x4 bytes of
`/dev/mem` at 0x9d400000 and copies them to a file (`read()` gives EFAULT there, `mmap` works), then the pipes'
registers from debugfs (`echo "5000 100" > /sys/kernel/debug/mdp/off; cat /sys/kernel/debug/mdp/reg`, the same at 7000).

- Registers: one 2880x1600 BGRX buffer, stride 11520, two VIG pipes, no scaling. The first panel gets the buffer's right
  half and the second its left half, both flipped in x and y (`SRC_OP_MODE` 0x80006000): each half turned by 180 degrees.
- The logo on the panels, both eyes the same picture (at most 2 levels apart), against our movie's first frame:

| | bootloader | ours at 123 | ours at 125 |
| --- | --- | --- | --- |
| size | 214x142 | 214x142 | 214x142 |
| rows | 795-936 | 795-936 | 795-936 |
| columns, first panel | 738-951 | 736-949 | 738-951 |
| columns, second panel | 488-701 | 490-703 | 488-701 |

`EYE_X` is now 125 in q1logo and q1splash, the bootloader's place to the pixel; `tests/test_bootanim.py` computes it from
the movie's first frame. Worn, the user: "the Meta logo is perfect".

## 2026-12-21 Tried and dropped: the panels at the movie's 60 Hz

The movie has 60 frames a second and the panels refresh at 72 Hz, so every fifth frame stays on them for two
refreshes. Two ways to match the rates were tried the same day:

- **The movie converted to 72 frames a second** (ffmpeg's `minterpolate`): motion-compensated interpolation broke the
  cube's thin lines and left blocks around the square coming out of the ball; blending doubled the cube.
- **The panels at 60 Hz while it plays** (MDSS's `/sys/class/graphics/fb0/dynamic_fps`; `msm_fb_panel_info` gives
  `dyn_fps_en=1`, `min_fps=60`, `max_fps=72` in porch mode; 16.709 ms between vsyncs at 60, 13.923 ms at 72).
  Worn, the user saw the whole screen flash white when the rate changed, the logo move back slightly, and the movie
  still lag, with a stutter in the sound. Reverted (it was b440ac9).

Steam Frame's own movie, also 60 frames a second on these 72 Hz panels, did not look laggy to the user before; what
changed since is that Monado, Steam, SteamVR and the tracking map now start during the movie (below).

## 2026-12-21 The movie's player in real time

Monado (10.9-11.6 s), Steam (11.0-11.8 s), SteamVR (11.3-12.1 s) and the tracking map start while the movie plays
(11.8-16.8 s). The kernel's autogroups give each service an equal share of the CPUs whatever its nice value, so the
decoder, q1splash and the sound waited for a CPU. q1splash's commits don't wait for the vsync: the gap between two of
them is the decoder's pacing (16.7 ms) plus that wait, and a gap over 1.5 movie frames is a frame shown at least one
refresh late. `quest1-bootsplash.service` now runs real time, FIFO 2 (above every normal thread and q1-hangwatch's
scans at 1; below the audio, tracking at 48-49, SteamVR at 50 and Monado's display thread). Nothing in it spins:
commits wait for the display, the waits sleep, playback is bounded by `timeout 15`.

| boots (unworn, USB, 72 Hz) | longest gap between two frames | late frames (> 25 ms) | gaps in the sound |
| --- | --- | --- | --- |
| normal priority, 2 boots | 30 and 34 ms | (counted from 35 ms then: 0) | none |
| the 60 Hz attempt above, worn boot | 42 ms | 2 over 35 ms | heard by the user |
| real time, 4 boots | 19 ms each | 0 | none |

The boot's other starts are not later (Monado 10.9-11.6 s, as before). The sound's gaps are counted by GStreamer's
pulse sink (`GST_DEBUG=pulse:2` in q1splash-play, "Got underflow"); the one logged at the movie's end, 20 ms before
its last frame, is the sound running out. q1splash's "late" count now starts at 1.5 movie frames (it was two). What
only a person wearing it can judge: whether the movie now looks smooth.

## 2026-12-22 What the picture needs is never given up

20 Steam restarts in a row, played as a test, ended once with a headset that would have stayed black until a reboot. Two causes,
one after the other:

1. **Steam's shared memory left broken.** A client of Steam's (vrserver, that time) had crashed while it made one of its shared
   segments. From then on whoever mapped that segment died of SIGBUS: Steam's web UI every 10 s, 11 times, always in
   `CGamepadAPITask`, so no dashboard; vrserver as it started. The segment's file is there with a size of 0; only a new Steam
   makes it again. `q1-core`, the kernel's core dump handler (`holo-perf.sh`), sees each of these deaths: at the third one of
   Steam's or SteamVR's processes within 60 s it restarts Steam, once in 3 minutes at most.
2. **systemd gave SteamVR up**: `quest1-steamvr.service` allowed five starts in two minutes, then stayed `failed`, with a healthy
   Steam beside it. The same limit, or systemd's own (five in 10 s), was on the dashboard, on Monado and on Meta's tracking
   services. None has one any more (`StartLimitIntervalSec=0`). Each waits between two starts, the Android services longer after
   each failure (up to 20 s).

Checked on the headset: vrserver killed seven times in a row, 2 s apart, SteamVR, the dashboard and Steam's page back within the
30 s that followed; three SIGBUS sent to Steam's web UI, Steam restarted at the third by itself, its UI back.

## 2026-12-22 A settings file cut short no longer stops SteamVR

`quest1-frame-settings` runs before each start of SteamVR, and a failure there keeps SteamVR from starting. A
`steamvr.vrsettings` left incomplete by a power cut made it fail every time. Such a file is now kept as
`steamvr.vrsettings.bad`, and SteamVR starts from the defaults and our values; a log folder that cannot be prepared is
only reported. It also runs as `steamos` instead of root: all it writes is that user's, and as root it followed any link a
program of the user's put in its place. Tests: `tests/test_frame_settings.py`. On the headset
(2026-12-22) SteamVR starts with the new unit, at two boots and after two restarts, its logs in memory as before. Not tried
there: a file cut short.

## 2026-12-25: a charger too slow, Steam's "!" on the battery

Asked by the user: the Steam Frame shows a "!" on its battery when it is plugged in and does not charge fast enough; here
it never did.

**What Steam does** (read in the client's files):

- `steamclient.so` reads `/run/vpower/ac_status` and knows three words: `Disconnected`, `Connected` and `Connected slow`
  (AC states 1, 2 and 3; anything else is 0). Disassembled: the battery manager's reader of `/run/vpower`.
- The interface draws state 3 as a yellow "!" beside the bolt, and **opens a dialog** each time the state becomes 3
  (`SystemPowerStore.OnBatteryStateChanged`; "slow charger" in the quick menu's battery line too). In VR the headset's
  battery in the dashboard's bar is Steam's state, not SteamVR's properties.
- On the Frame the writer of `/run/vpower` is Valve's `deckard_charge_daemon` (package `deckard-charger`, Frame 0.5.9,
  disassembled): it says `Connected slow` when the USB-C contract's voltage times its current is under 40 W. It does not
  compare charging with discharging.

**Here**: q1-battery only ever wrote `Connected` or `Disconnected`. 40 W is the Frame's charger; the Quest 1's own is far
below it, so that rule would mark every charger. q1-battery says `Connected slow` when the battery **drains with a charger
in**: `battery/current_now`, smoothed over about a minute, over 100 mA out of the battery, at least a minute after the
charger came. `battery_status` is then `Discharging` and the time Steam shows is the time left. It ends at once when
the charger goes, and otherwise only after the battery has gained for 5 minutes (each new start is a new dialog). Never
with a full battery or with the charger's input switched off by software (`input_suspend`).

**The current's sign**, measured on the headset (2026-12-25) on a PC's USB port (USB_CDP, input limited to 775 mA):
`battery/current_now` -370 to -960 mA for 60 s while `charge_counter` fell by 11 mAh and the level from 85 to 84 %. So
negative is out of the battery there, whatever `status` says (`Charging` all along); `bms/current_now` is the same number
with the other sign. Before the change q1-battery published `Connected` and `Charging` in that state.

On the headset (2026-12-25, same port, 0.43 A out of the battery, a stream at 104 Hz): `Connected slow` and `Discharging` within two minutes of the
new script's start. Steam's "!" and its dialog have not been looked at there.

Tests: `tests/test_slow_charger.py` runs the rule on made-up currents, and the whole script once.

## 2026-12-27: a headset that goes off as it is unplugged (#269)

A tester's headset went off twice at the moment the cable was pulled, with charge left. Their report holds no crash (`pstore` is empty) and
nothing of the moment itself: the journal is in memory. So the cause is **not known**. Two things could do it: a real loss of power (a worn battery, whose
voltage falls as it takes over), or Steam, which switches the headset off when `secs_until_shutdown_request` says so. That time is UPower's estimate, made
from the current of the moment, and nothing kept a wrong one from Steam for 5 s.

- q1-battery never says less than 30 s for each percent left (the whole battery in 50 min: 4.7 A, more than the headset draws).
**The same night, a third one, and it is real**: the headset froze as the cable was pulled during a stream over it (#270), a crash of the kernel in the USB
network's driver ([kernel-security.md](kernel-security.md), "What the cable showed"). 0.1.0 has it, and the PC app uses that network: likely the tester's fault too, not proven.

- `/var/log/quest1-power.log` (64 KB, one older copy, in the report): each time the charger comes or goes, four lines over 15 s with the level, the voltage, the current and the
  time told to Steam, written through to the disk. A headset that goes off again says which of the two it was: a voltage that collapses, or a time near 0.

Test: `tests/test_battery_times.py`, `test_the_charger_goes`. Never seen on the development headset.

## 2026-12-26: SteamVR's pages that flicker, a room setup without its circle: the system's languages (#195, #196)

The user, after two hours (streams, the desktop, Steam): all that SteamVR's own page draws (the VR settings, its banners) was
invisible more often than shown, and the room setup showed its points on the floor, without the circle and the panel with its buttons.

**Cause.** The page (`systemui`, a process of `vrwebhelper`) had crashed four times in two minutes, each time one second after
"Spinning up keyboard" in `vrwebhelper_main.txt`: opening SteamVR's keyboard from the page. `std::runtime_error: locale::facet::_S_create_c_locale
name not valid`: it asks for the system's locale, `LANG` is `en_US.UTF-8`, and Holo's root has no locale but `C.utf8`. The development image had
them; a fresh installation did not. SteamVR starts the page again, and what it draws is then lost.

Seen again on a bench, the page crashed through Chromium's debugger: after one crash the dashboard's bar was missing; after four, the open settings
were in none of ten snapshots, and the room setup's circle and panel in one of two. Not the cause, each tried: the transfer ring taken
round during the setup, the graphics process lost, the end of a stream.

**Fix.** `device/holo-locale.sh` makes the locales of Steam's languages (31, 47 MB). They come in our archive (9 MB there): 80 s of four CPUs on
the headset otherwise. With them, the same keyboard opens and the page stays. They also give the desktop's programs the user's own language and dates.

**Not fixed.** A page that crashes for another reason still comes back broken. Ending `vrwebhelper` makes it whole again, and
takes vrcompositor with it (twice of twice): worse than the fault while a game or a stream runs.

## 2026-12-28: Steam without its page in VR, the dashboard over every game (#291)

Seen once on a bench: SteamVR and Monado had been started again some 40 s after the headset's own start. Steam's pages (its CEF port) were those of a desktop, the
store's window and its menus, with none titled "SteamVR". The dashboard then stays over every game: the button does not close it, and vrcompositor draws it for 6.6 ms of
each 13.9 (Beat Saber at 33 pictures a second; 72 once Steam was started again).

**Not found: how it comes.** SteamVR started again 4, 8, 12, 16 and 20 s after Steam, the same sequence after a start of the headset, Steam without `-gamepadui`, Steam started
while SteamVR was stopped: the page came each time, 12 to 15 s after SteamVR.

**So it is looked for.** `q1-steamui-patch` reads the list of Steam's pages every 5 s: the page missing for a minute with `vrdashboard` running, no game of Encore there, and it says
so in `/run/q1-steamui-patch/no-vr-page`; `quest1-steam-page.path` starts Steam again, twice an hour at most, never before somebody has signed in. Tried on the headset with the
file made by hand (Steam started again, the page back 13 s later, the third time refused), and the watching in `tests/test_steamui_patch.py`.
