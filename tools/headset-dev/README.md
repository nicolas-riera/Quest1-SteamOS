# Development helpers (copied to /root on the headset)

Not part of the image. Need `/root/cdp.py` (CEF remote debugging client) and `touch /tmp/q1-webdebug` (as steamos)
before a full `quest1-frame restart` (restarting the dashboard alone loses Steam's bar).

- `lepton/`: Android games through Valve's Lepton (issue #94, docs/lepton-prep.md, which has the steps): `guard.py NAME --minutes N -- COMMAND`
  runs any risky experiment under a memory limit, a time limit and a watchdog, with a log on /userdata; `lepton-check.sh`, `setup.sh`,
  `lepton-q1`; `userns-caps.c`: the test of `kernel/fuse-userns.patch`.
- `two-cpu-kinds.patch` (test only, for a kernel built for QEMU): CPU 1 without AES and SHA2, to see what `kernel/cpuid_emul.c` tells programs then
  (docs/games-scouting.md, "2026-12-30").
- `dis.py BIN ADDR [BEFORE AFTER]`: objdump around an address, adrp+add string references resolved.
- `parity.py [--native ARCHIVE]`: what the headset has against what the repository installs, read only (docs/updates.md,
  "Parity"); run it before calling a change done.
- `snap.sh OUT.png`: snapshot of the next displayed frame, downscaled (camera image: private, never commit).
- `rsmon.sh SECONDS`: during a room setup test, logs every 2 s the setup step, Monado/driver rates, GPU load,
  vrcompositor CPU, plus 3 snapshots in step 7 (/tmp/rsmon).
- `sg-hide.sh NODE-TYPE` (+ `sg-hide.js` in /root): removes one scene graph node (e.g. `playspace-dots`) from the
  dashboard's live scene and rebuilds it (webpack module 5723 `my()`); restarting the room setup step restores it.
  Node types of step 7: playspace-center, -dots, -circle-perimeter-interaction, -floorheight-adjust,
  -floordetection-geo, -draw-interaction, -area-drawing, -outline.
- `gputrace.sh [SECONDS]` + `vrgpu.sh`: GPU time per context from the kgsl tracepoints (vrcompositor shows as
  "q1compat submi"), the SteamVR and Monado rates. Its times are spans: they include the time a higher-priority
  context (Monado's warp) preempts the batch.
- `gpuexcl.py [TRACE]`: from `gputrace.sh`'s trace, each context's own GPU time in ms per 72 Hz vsync (the time other
  contexts' batches preempt it taken out) and the GPU's busy share.
- `ktab.sh LABEL [COMMAND...]` + `ktab.py TRACE`: a kgsl trace (batches submitted and retired, preemptions) while a
  command runs, then on the PC, per context, batches a second, spans, GPU share and the time its ring was the active
  one per batch, and per ring buffer the slices of GPU time it got. Rings: Monado 1, vrcompositor and Steam's browser
  2, Steam's GPU process and vrwebhelper 3 (kgsl priority 4, 8, 12). docs/steam-gpu.md, 2026-12-15.
- `kgslwatch.py`: logs the kgsl contexts made and gone and every pause of 2 s or more of a context with work queued
  (/root/kgslwatch.log); at 10 s it saves the kgsl trace of the seconds before, with dmesg. kgsl resets the whole GPU
  when a context detached waits 30 s for its ring, and Monado loses its device then.
- `vrcompositor-one-burst.patch`: vrcompositor's frame sent to the GPU in one burst instead of three (tried
  2026-12-15, no gain measured, the header says why).
- `thr.py [SECONDS]`: CPU % per thread of every process over an interval (top 35, with the last CPU).
- `steamsize.py LABEL [restart]`: before and after a change of what Steam holds: memory of each process of Steam's and SteamVR's web UI
  (its share, its own, swapped, the GPU driver's, of that in queues, secure), the start of Steam until its bar and page are there, and the
  bar's popup (it needs `popuplat.py` beside it)
- `steamweight.py LABEL [SECONDS]`: CPU per process and thread (with wakeups), GPU busy and memory by program, Steam's and
  SteamVR's Chromium processes apart by kind.
- `spectbench.sh LABEL [SECONDS]`: the stream's heavy cases with a controller simulated in each hand, as worn: the stream
  alone, the dashboard, the room view, both, then the dashboard toggled; vrcompositor's fps, Monado's warp, the
  spectator's and each GPU context's time. Without the controllers' models, the pointer and the hands, the bench gave
  71 fps where the worn session fell to 25-55 (2026-12-16).
- `spectcost.py LABEL [off|encode|session]` (`gputrace.sh` beside it, `venctest` in /root): what the spectator's picture costs, in ~25 s: the
  GPU's time by context a frame and a second, the frame rates, the pictures and their encodes, the CPU of the threads involved. `encode` takes
  the pictures as Steam's stream does, without a PC.
- `spect-knobs.patch` (Monado): the spectator's picture on a lower GPU ring, through the file, or without Steam's page, switched live
  by `/tmp/quest1-spect-knobs` to compare on one boot.
- `spectgreen.py SECONDS`: the spectator's pictures with the PC's key colour left in (a green flash), from a grid of
  their chroma; no picture kept. Reads the file, which a session with Steam's own encoder no longer fills (docs/streaming.md, 2026-12-24):
  `copy` in `spect-knobs.patch` brings it back.
- `stallcatch.py SECONDS [OUTDIR] [MS]`: a flight recorder for the tracking's rare stalls: keeps the last seconds of who
  blocked, the memory reclaim and the storage's requests in a ftrace instance, saved when Meta's sensor HAL reports a
  packet that took MS (15) or more.
- `wmrrec.c` (built on the headset: `gcc -std=gnu11 -O2 -DWMRREC_ZSTD -o /run/wmrrec wmrrec.c -lzstd`): `wmrrec record
  OUT SECONDS` records what Meta's controller tracker is given while WMR controllers are in use (every CONTROLLER frame
  set camtap copies, lossless; q1wmrd's shared memory; q1trackd's poses), for the bench that replays it
  (docs/wmr-controllers.md, "A bench for Meta's tracker"); `wmrrec info FILE` says what a recording holds and its gaps.
  The recording shows the room and holds a head motion: it stays on /userdata and is deleted after use, never copied
  off. Its test: `test_wmrrec.c` (tests/test_native.py).
- `stillrec.cpp` (`aarch64-linux-gnu-g++ -std=c++17 -O2 -static`, run on the headset): `stillrec record SECONDS OUT.csv`
  records the controllers' turn rate and tilt (at most 120 s, read only, nothing in the session changes); `stillrec stats
  OUT.csv` says each second what "put down or in a hand" makes of them (`src/steamvr-quest1/hand_hold.h`,
  docs/hand-tracking.md, 2026-12-23). A recording is motion data: it stays out of the repository.
- `steam-restarts.sh N`, `stream-ends.sh N`: N Steam restarts, or N streams started and ended, in a row; a line after each says
  what died (vrcompositor, vrserver, Monado, new core dumps), the least frame rate and the memory left. A crash of one in 20
  is only seen this way (docs/streaming.md, 2026-12-22).
- `boot-check.sh`: after a boot, when Steam's VR page came, what restarted or failed, the cameras' timeouts, the tracking, the
  Wi-Fi, and whether a bench's panels-on setting was left behind.
- `wakerec.py DIR`, `wakean.py FILE`: the head pose for 25 s after each wake, and what trembles in it, second by second. A worn
  recording: only with the wearer's go (docs/sleep.md, 2026-12-22).
- `socsleep.py now [SECONDS]`, `socsleep.py sleep OUT [N] [MINUTES]`: who keeps the SoC's crystal on, so that a suspend never reaches
  vlow/vmin: the masters' votes the RPM shows and the bus clocks the kernel still votes for the sleep (docs/sleep.md, 2026-12-23).
- `sharpchart.py make OUT.265`, `sharpchart.py compare A.ppm B.ppm`: a chart for the stream simulator, and how much of its detail two
  photographs of Monado's output have (docs/streaming.md, 2026-12-22, issue #140).
- `horizon.py S [STEP]`: during a Steam Link VR stream, how long the PC allows from a picture's start to the moment it is to be seen
  (64 ms on the table), second by second, read off the network. It rises when pictures come late (docs/streaming.md, 2026-12-22).
- `decwait.py [S]`: during a Steam Link VR stream, how long each decoded picture waits before vrlink submits it, and the time between
  submits (docs/streaming.md, 2026-12-22).
- `ionc.py`: the video and display buffers (ION) by client, size x count: where a stream's memory goes.
- `hzrates.py [SECONDS [HZ...]]`: the panels alone, SteamVR and Monado stopped, at 72, 60, 80, 90, 104 and 72 Hz again: the vsyncs, the
  left panel's own frame signal, underruns, clocks, and a still picture to look at. 72 comes back whatever happens to it
  (docs/direct-scanout.md, "90 Hz", "104 Hz" and "60 Hz").
- **SteamVR's refresh rate from a script**: a rate written into `steamvr/preferredRefreshRate` counts as chosen only while the headset is worn
  (`src/steamvr-quest1/rate_choice.h`; docs/direct-scanout.md, "one choice, one change"), or `driver_quest1` puts the last one back within half a
  second. `QUEST1_IGNORE_PROX=1` counts as worn: Monado then keeps no `/tmp/quest1-unworn`. Written into the file with SteamVR stopped it always counts.
- `startmon.py NAME HZ[r]...`: what a stream's start costs, in steps of 0.1 s: the panels' new pictures, the longest gap, the worst second, who has the CPUs
  and the GPU, faults and swap. Needs a test build of Monado (`tick-record.patch`: what every vsync showed) and, but for `104r`, one of the layer
  (`forget-size.patch`: the next stream is a SteamVR's first one again).
  Who ran and who waited for a CPU comes from `schedrec.c` (built as `/root/b/schedrec`), every 0.1 s by the kernel's own count.
- `firstpicture.py NAME...`: how long a SteamVR's first stream takes to the picture that stays, with the PC's first packet, the first decoded frame and vrlink's requests to begin again
  apart. The first start after the PC's SteamVR was closed is the PC's time: throw it away.
- `startpages.py OUT [SECONDS]`: what each of SteamVR's web pages does as a stream starts: script, style, layout, paints, and the dashboard's functions by their time.
- `powerups.py N OUT`: N changes of the panels to 104 Hz during a stream: one power-up each, the vsyncs as they came, and the display clocks at the moment #181 strikes.
- `bench.sh LABEL [SECONDS]`: shows the dashboard, then averages vrcompositor's fps (the layer's `display:` lines),
  its render thread CPU per frame and the GPU load. Meaningful only with the panels on (worn, or Monado with
  `QUEST1_IGNORE_PROX=1` through a volatile drop-in in /run, removed after) and the GPU governor Monado sets.
- `dashcycle.py SECONDS [LOG]`: opens the dashboard, opens, scrolls and closes two popups of Steam's VR bar (CDP),
  closes it, again and again (a cycle is ~28 s). It opens and closes with the left menu button simulated through the
  driver (`/tmp/quest1-ctrl-press`): `vrdash hide` does not close the dashboard and `vrdash show` opened it only once
  (2026-12-16); each step's log line says whether it was shown.
- `spectlum.py SECONDS OUT`: the mean luma and the dark share of each spectator frame Monado makes
  (`/dev/shm/quest1-spectator`), to find black ones; no picture is kept. Needs a spectator session, or
  `/tmp/quest1-spectator` made by hand as `steamos`.
- `snapcrop.py OUT.png`: the dashboard panel only, cut from /tmp/quest1-snap.ppm (no room image around it).
- `panelsnap.py OUT.png`: the middle of what Monado gives the panels, for a Quest game or a stream: vrcompositor's own picture (`/tmp/quest1-snap`)
  holds neither, and keeps what it drew last. Monado needs `QUEST1_WARP_USAGE=0`.
- `cdp2.py "PAGE TITLE" '[[method, params], ...]'`: sends CDP commands to a Steam page (exact title first, then a
  substring); `Page.captureScreenshot` results go to /tmp/cdpshot<N>.png, ["sleep", s] waits.
- `popuplat.py X [ROUNDS] [CLOSE_X]`: clicks Steam's VR bar at CSS x=X over CDP (796 quick settings, 693 streaming,
  580 playspace, 372 launch an app; the popup must be closed first) and reports per click when the popup was drawn,
  when it reached its overlay (with the upload probe below), each window's DOM changes, and the run / run-queue wait of
  Steam's UI renderer main and compositor threads (schedstat). docs/performance.md, 2026-12-15.
- `uibench.py ROUNDS [NAME=COMMAND...] [SCENARIO...]` with `uibench-probe.patch` (a test build of src/memtrim: bind mount it over
  the installed library, restart Steam, `umount -l` it before the restart that ends the bench): what a person does in Steam's VR
  UI (the pointer to another tile, the wheel, quick settings...), and per action the time to the first and the last frame that
  shows it, the frames a second between them, and each process's CPU. The probe hashes a 32x18 grid of every frame uploaded, so
  the focused tile's pulse is not taken for an answer. Settings are compared on one boot, their order turning from round to
  round. `hover`, `scroll` and `quick` repeat well; `tab` and `page` do not yet. docs/performance.md, 2026-12-23.
- `vrsettings.py cpu|page|tour [SECONDS] [--rounds N] [--filter | --style CSS | --cmd OFF ON] [--camera] [--press]` with `vrfilter.js`: SteamVR's settings pages (Test
  Controller, camera test...): CPU and the wait for a CPU per thread of the web UI, and over its debugging port (9333,
  `touch /tmp/q1-webdebug` and a new dashboard) frames painted, OnPaint, component messages and how many values repeat,
  message-to-paint latency, script and layout time. `tour` opens the settings and goes through them (rest, pages, scroll, hover, the camera
  test, Test Controller), with `--cmd` for two settings in turn and `--also` for another bench beside; it refuses a scene in which nothing moved. `--filter` A/Bs the message filter on the live page, `--style` a style
  rule, `--cmd` two shell commands; `--camera` opens the camera test and closes it again. Copy it,
  `cdplib.py` and `vrfilter.js` into one folder on the headset. docs/performance.md, 2026-12-23.
- `panels.py keyboard|dashboard [--rounds N] [--cmd OFF ON | --style CSS]`: Steam's VR keyboard, per key: the page's script, the
  picture of the press handed to SteamVR, the letter in a text field of ours; the dashboard: its cost at rest, and closed and
  opened again with the controller's button: when it shows, until when Steam's pages paint. Both with the CPU per thread, the
  GPU's busy share and vrcompositor's rate, about half a minute for two rounds. No probe and no restart (Steam's debugging port is on
  in every installation), all undone at the end, with a time limit. Copy it, `cdplib.py` and `vrsettings.py` into one folder.
- `accept.py [SECONDS] [SCENE...]` (as root, `cdplib.py` and `vrsettings.py` beside it): a stream as somebody uses it: the menu closed, the dashboard with the PC's
  page, Steam's page used, SteamVR's settings scrolled, the room view behind each, and all again with a spectator. "ok" or "FAIL" a scene against the panels' rate: the stream's
  pictures, and with a menu open the controllers too, which it keeps moving (97 % of the rate at least; the worst 5 s are printed). What it needs running first is at its top. No worn check before it passes. docs/performance.md, 2026-12-25.
  `accept.py alone [SECONDS] [SCENE...]`: the headset by itself, no stream and no PC: the menu closed, Steam's page still and used, SteamVR's settings, the room view behind
  each, the desktop still and with a terminal that never stops.
- `soak.py MINUTES [LOG]` (as root, `accept.py` beside it): the same stream used for an hour and more, a line a minute; at the end what grew by the hour (files,
  threads, memory, GPU memory of each program).
- `cdplib.py`: Steam's pages and a small client of Chromium's debugging protocol, used by `uibench.py`, `vrsettings.py` and
  `panels.py`; copy it next to them.
- `upload-probe-memtrim.patch`: a test build of src/memtrim that logs each upload of Steam's browser process into an
  overlay texture (time, size) to /tmp/q1upl.log while /tmp/q1-upl exists (both made as steamos). Restart Steam after
  installing it, and put the committed build back after.
- `e2elat.py [N]` with `e2elat-probe.patch` (a test build of src/memtrim, same rules as above): the time from a change
  of Steam's VR page over CDP to the browser's upload of a frame that shows it (a band alternating magenta and cyan;
  the probe logs the colour of the uploaded frame's centre pixel). The real latency, where Event Timing's "input to
  next paint" (`hoverlat`) counted about twice as much. docs/steam-gpu.md, 2026-12-15 night.
- `jsprof.py X [SECONDS] [TOP]`: V8 CPU profile of Steam's UI renderer around one click on the bar (functions by self
  and total time).
- `cpu7.sh CPU SECONDS [CMD...]`: who ran on one CPU while CMD runs (sched_switch on that CPU only; the trace buffer's
  size is left alone).
- `cdptrace.py SECONDS OUT` then `cdptrace.py sum OUT [T0ms T1ms]`: a Chromium trace of all of Steam's CEF processes
  over CDP's browser target (no restart), then per thread how busy it was and its heaviest events (e.g. the browser's
  `CefRenderWidgetHostViewOSR::OnPaint`, the GPU process's `CopyOutput`). The trace holds page URLs: keep it on the
  headset.
- `streamsim.cpp` (+ `streamsim.sh`, a WSL cross-build): a stand-in for vrlink with no PC, for GPU and frame-rate
  benches of the stream's path: a recorded 1024x4096 HEVC atlas (10 bits; any content, the ffmpeg line is in the
  file) decoded by venus through libquest1_v4l2.so, its frame buffers imported into vrcompositor with
  `ImportDmabuf` and submitted as vrlink submits them (texture sets, the insets' places, its submit flags; `keyed`
  for the PC's chroma key). Named `vrlink` (the layer and the shim act for that name), run as steamos outside
  Steam's tree, no real stream running. Measured 2026-12-03 (GPU at 710 MHz, panels off): vrcompositor 11.9-12.1
  ms a frame in six windows, where a real stream gave 10.0 or 11.5 depending on the PC's frame rate. Its stream holds no
  key colour, so `keyed` does not run Monado's keyed composite: measure that with a real stream (2026-12-05).
  With `own` it goes at the panels' pace as vrlink does since 2026-12-24, at any rate they have; and a stream that holds the
  key can be made (both in the file's head, 2026-12-25).
- `latepics.py SECONDS [STEP]` (with `horizon.py`): during a stream, its latency as the PC times it and its late pictures with how
  long each lasted, together: what any change to the stream's timing is judged by (2026-12-23). `decwait.py` cannot tell a wait
  from the same wait and one period more: not to be used for that.
- `micprobe.c`, `micprobe.sh QUANTUM [SECONDS]`: how long the microphone's filters hold a voice, with clicks through copies of them
  (no speaker, no microphone; the live ones are left alone). 2026-12-23: 39.8 ms before the application, then 34.4.
- `udpburst.py`: the headset's Wi-Fi receive path under a stream's bursts without Steam: `send HOST` on the PC sends
  frames at 72 Hz (`UB_FPS`) as bursts with a keyframe each second (`UB_FRAME`, `UB_KEY` datagrams of 1400 bytes),
  with frame-rate hiccups if asked (`UB_HITCH="S:MS"`), `recv` on the headset (`chrt -f 40`, as vrlink) counts each
  frame's datagrams, reports receive gaps over 300 ms, how long whole frames and keyframes took from their first to
  their last datagram (p50, p90, max), and the kernel's UDP counters over the run.
- The stream stall test (docs/streaming.md, "Stalls with a lagging game"): `stallbench.sh LIMIT [driver.so]` on the
  headset (a real stream, Wi-Fi only, panels at minimum brightness, all undone after LIMIT s), then a lagging game in
  SteamVR on the PC. `lagvr.cpp` is one, made for this (`cl /O2 /EHsc lagvr.cpp d3d11.lib dxgi.lib d3dcompiler.lib`
  in a Visual Studio x64 prompt; `lagvr SECONDS [BASE_MS [SEED]]` once the stream is up): a detailed moving picture
  drawn for BASE_MS of GPU time a frame, GPU spikes, CPU hitches, bursts of slow frames and 1-3 s freezes, each logged
  with the time of day; the same SEED gives the same events, so two runs compare. It stalls the stream more than
  VRChat did (2026-12-07: 127 picture gaps of 1 s or more in 11.5 min). With a real game instead, started in VR by
  hand: `menu-spam.sh SECONDS` (the right stick held left and B pressed ~8 times a second through
  `/tmp/quest1-ctrl-press`: one at a time) and `gpuspikes.ps1 -Seconds N` on the PC (GPU load bursts from an OpenCL
  filter in ffmpeg, so the game misses frames). Beside it `nicrate.ps1` on the PC (what its adapter sends every 20 ms,
  read only) and `qlat.sh` on the headset (the Wi-Fi firmware's answer time). The shim's journal lines ("no new
  picture for N ms") give each picture gap; the stall recorder's files in `~/.local/share/quest1/stalls` (the last 40)
  end with vrlink's own lines about its decoder and resets.
  `udpcap.c` (`udpcap wlan0 10400 SECONDS OUT [HEADERS [SENT [RECEIVED]]]`, root) logs the stream's datagrams both ways
  on the headset, with HEADERS vrlink's clear header of each received one, with SENT and RECEIVED each datagram whole
  (RECEIVED is ~20 MB/s: seconds only); `udpq.c` (`udpq 10400 SECONDS OUT`) logs how much vrlink's socket holds unread
  every 2 ms. Both read only, built with `gcc -O2` on the headset.
- `fake-stream-yaw.patch` (not shipped, `git apply` to the driver for the test): `echo "40 3" > /tmp/q1-fake-yaw`
  swings the head pose vrlink sends (here +-40 deg over 3 s), so the PC renders a turning view with the headset on the
  table: a stream's frames as large as a moving head's.
- `ctrlpred.cpp` + `fake-ctrl-spin.patch` (not shipped, `git apply` to the driver for the test): the right controller
  turns at a steady rate about a tilted axis (`echo 300 > /tmp/q1-ctrl-spin`, deg/s; `rm` to stop) and `ctrlpred
  [SECS] [AHEAD]` compares SteamVR's pose predicted AHEAD seconds with its pose when that time comes: how right the
  driver's turn rate is (docs/controllers-native.md, "The controllers' turn rate"). Build as `posecheck.cpp`, with
  the headers in `/opt/steamvr/tools/hellovr_vulkan_linux/src/openvr/headers`; run as steamos.
- `wpa3-try.sh NAME PASSWORD_FILE [SECONDS] [shim]`: joins a WPA3 or WPA2/WPA3 Wi-Fi network as Steam does (key
  management SAE alone) for some seconds, writes what happened to `/run/q1wpa3.txt`, and goes back to the network of before
  by itself. With `shim`, on a kernel without `kernel/wifi-wpa3-version.patch` too (docs/rootfs-build.md, "Wi-Fi: WPA3").
- `wlcmd.py CMD [ARGS]`: an Android "DRIVER" command to the Wi-Fi driver (qcacld's `hdd_drv_cmds`: GETROAMTRIGGER,
  GETROAMSCANCHANNELS, SETROAMTRIGGER...), as wpa_supplicant sends them; the set ones last until the next connection.
- `vrstream.sh start|stop`: starts the Steam Link VR stream from the headset (waits for Steam's web UI, asks for the
  stream to the last PC until vrlink runs), for tests after a restart without the user; `stop` ends vrlink (SIGTERM).
- `ovloop.cpp`: makes and destroys dashboard overlays the way q1apps does (Vulkan texture, optional `SetOverlayRaw`
  thumbnail), to find what makes vrcompositor crash (issue #12); build line in the file.
- `ptwake.sh`, `recstate.py`: the passthrough's wake. `ptwake.sh` switches the room view on after a pause and gives
  the luma of snapshots from the switch (black, then the room); `recstate.py STATEFILE SECONDS` logs the room view's
  record states (free, ready, taken) every 20 ms from the shared state file that q1-ptprovider logs at its start.
  Used on 2026-12-13 (docs/passthrough.md, "The first passthrough after a restart").
- `roomview-black.py SECONDS [--snap]` (root; over ssh: `python3 -u - 60 < roomview-black.py`): each time the room view goes black while it is on,
  the late picture before it and what the provider was waiting for, from vrcompositor's own times (its memory, read only); and how old the
  picture shown is. `roomview-late.patch`: a test build of q1-ptprovider that holds pictures back, draws blocks in place of the room and writes
  down where each picture's time went. docs/passthrough.md, "Black for a late picture".
- `roomview-place.py motion FILE`, `check T0` (root): whether a picture of the room view that is kept stays with the room as the head turns, in pixels against the
  dashboard in the same snapshot: a made-up head for `headplay.c`, and blocks of gray for the cameras, so no picture of the room is made.
- `vsizes/vsizes.sh [SECONDS]`: Chromium plays hardware-decoded H264 videos of five sizes in turn (made with the
  headset's ffmpeg, served from 127.0.0.1); counts the layer's failed NV12 imports and Chromium's GPU process restarts,
  both 0 when imports work (issue #82).
- `q1apps-menus.sh`: Chromium's app menu and a submenu in its q1apps overlay, opened with the keyboard (`xkey`),
  snapshotted at each step (issue #89). The snapshots are private: look, then delete.
- `xwins.c`, `xkey.c`: q1apps tests without a person (issue #83). `xwins` maps, from one X client, two main windows,
  a dialog for the first and a menu, then unmaps the second; q1apps' log shows which overlays they make. `xkey`
  types a key combination into the focused window with XTest, e.g. `DISPLAY=:1 ./xkey Shift_L Escape` for
  Chromium's task manager.
- `ovowner.cpp`: one dashboard overlay per short-lived holder process, driven (set up, shown, textured, polled) by
  one long-lived process, as a q1apps with one helper per app would (docs/desktop.md); `OVRPID=1` gives the driver
  the textures (`SetOverlayRenderingPid`), `OVRAW=1` has the holder swap in a 1x1 raw picture before it exits.
- `vrlinkpaths.c`: prints vrlink's `/vrlink/steamvr/*` paths (chroma key client pid, PC scene app showing, room view)
  each time one changes, with the time of day; `chromapid.py` logs the shared word vrcompositor also checks. Both
  read-only, to find why the room view sometimes covers the stream (docs/streaming.md, "The PC's chroma key").
- `roomview-freeze.sh [DIR]` (root): the room view through a PC game's freezes, without a PC: the stream simulator,
  `fakeremote.cpp` (what vrlink says of the PC's SteamVR) and `roomview-states.cpp` (the room view's two states and whether
  it shows). Issue #9, docs/passthrough.md "The room view that came back at each freeze".
- `roomview-watch.sh SECONDS OUT` (root, under its own `timeout`, e.g. `timeout 135 sh roomview-watch.sh 120
  /userdata/rv.log`): one log, with the time of day, of every room view state source: vrlink's "Room view ..." lines,
  the shim's submit flags and picture gaps, the driver's chaperone and camera lines, `vrlinkpaths` (built next to it)
  and `chromapid.py`. Read-only, for #9 (the room view switching on and off at each head turn after a toggle during a
  stream freeze): freeze the stream (`lagvr` "freeze MS", or `/tmp/q1-cutinject` with `vrlink-watch.patch`), toggle
  the room view during the freeze and as the picture returns, turn the head for 60 s, then compare
  `grep -c ' vrlink .*telling host' OUT` with the number of toggles. Only filtered lines are written: vrlink's log
  holds a connection ID.
- `dprobe.cpp`: prints every second whether the dashboard is shown and whether the desktop overlay is active in it
  (build on the headset against the OpenVR headers, run as steamos with LD_LIBRARY_PATH to libopenvr_api.so).

- `posecheck.cpp`: the HMD's pose in SteamVR's standing and raw spaces (averaged over 1 s), the standing zero pose and
  the play area; with the headset lying still, compare it across SteamVR restarts and standbys (docs/boundary.md,
  "The room moved at each SteamVR start"). Build on the headset: `g++ -O1 -I<openvr headers> posecheck.cpp -o posecheck
  -L/opt/steamvr/bin/linuxarm64 -lopenvr_api -Wl,-rpath,/opt/steamvr/bin/linuxarm64`, run as steamos.
- `browser-angle.patch` (not shipped, `git apply` to try it again): Steam's browser process on ANGLE instead of
  Mesa's llvmpipe for its VR overlay textures (docs/steam-gpu.md "The browser process on ANGLE, again"): its own
  library directory, RGBA overlay textures made BGRA, vrclient's sRGB shared texture taken as RGBA8 (no double sRGB
  encoding), the vkshim's memory cache. Steam's VR page 18-20 -> 35-55 fps, but GPU page faults and vrcompositor
  crashes followed.

Stream picture placement (docs/streaming.md, "Measuring where the stream's frames land"):

- `fake-motion.patch`: test-only patch for driver_quest1 (`git apply`, never commit it applied): `/tmp/q1-fake-yaw`
  "DEG HZ [M]" (as steamos) adds a yaw sine (and a sideways x sine) to every head pose, local and the one vrlink
  sends, so a headset lying still sees a known, smooth head motion.
- `q1rings.cpp`: how far the eye sees through the lens (for a hidden area mesh): a head-locked overlay 10 m ahead with
  rings at lens radii 0.70 (red), 0.75 (orange), 0.80 (yellow), 0.85 (green), 0.90 (cyan), 0.95 (blue), 1.00 (magenta)
  and a cross on the view's axis; the wearer says, one eye at a time, the last ring seen whole ahead and at each edge.
  Built and run as q1marker (below). In Monado's output (2026-12-04): red whole in each eye, orange to green cut by the
  panel's edges, the image's barrel-shaped corners reaching past green.
- `q1marker.cpp [DOWN_M] [head]`: a world-locked overlay with a random pattern, 1.5 m ahead and DOWN_M (0.45) below the
  head: a local reference in the same snapshot as the stream's picture. Cross-build in WSL:
  `aarch64-linux-gnu-g++ -std=c++17 -O2 -I/root/openvr-sdk/headers q1marker.cpp -L/root/openvr-sdk/lib/linuxarm64
  -lopenvr_api -static-libstdc++ -static-libgcc`; run as steamos with
  `LD_LIBRARY_PATH=/opt/steamvr/bin/linuxarm64:/opt/hybris/lib LD_PRELOAD=/opt/hybris/lib/libbionictls.so`.
  With `head` it is head-locked (placed relative to the headset like SteamVR's HUD, another pattern), to run next to
  the world-locked one: a negative DOWN_M puts it above. Monado's own output (`touch /tmp/quest1-snap-monado`, with
  `QUEST1_WARP_USAGE=0` for linear outputs) shows where the panels get it; for a motion both vrcompositor and the
  warp see, apply `fake-motion-monado.patch` (test only, to the headset's Monado tree; same `/tmp/q1-fake-yaw`, plus
  an optional third number: a sideways sine of that many metres) instead of the driver's patch (docs/direct-scanout.md,
  2026-11-13).
- `replay-head-monado.patch` (test only, to the headset's Monado tree, with or without the one above):
  `/tmp/q1-replay` "S" replays a recorded head (`/tmp/q1hd/headrec.txt`, lines "t qx qy qz qw wx wy wz" of Meta's
  poses, angular rate in the head frame) at Monado's input, its motion scaled by S, so the prediction runs on real
  data. The recording is the user's: keep it local.
- `paneltone.c`: the display engine's last table held at a flat level (`flat 32`, `flat 200 0 0`), a curve or off, whatever is shown; `loop` takes
  the same words on stdin. With a camera at a lens it gave `quest1_tone.h` (docs/direct-scanout.md, "the tones at each rate"). `off` at the end, and
  Monado puts its own table back at the next change of rate.
- `black-lift-level.patch` (test only, to the headset's Monado tree): with "Reduce black smearing" on,
  `echo "on 6" > /tmp/quest1-black-lift` (as steamos) sets the level black is lifted to, of 255, live: to find worn the
  lowest one that does not smear (docs/direct-scanout.md, 2026-12-23).
- `pcmarker.py [DOWN_M] [SIDE_M]` (on the PC, `python -P`, during a Steam Link VR session): q1marker's twin on the
  PC side, a world-locked overlay of the PC's SteamVR (another pattern), 1.5 m ahead of the head as the PC sees it,
  DOWN_M (0.85) below and SIDE_M (0.5) to the right: the PC draws it into the stream, next to q1marker 0.85. Stop it
  with Stop-Process (its process is `python3.13.exe`); a running one makes the next fail (CreateOverlay 17).
- `stepsnap.py N STEP_DEG X,Y...` (as steamos on the headset, with `pose-knobs-vrlink.patch` and `shift` in
  /tmp/q1vr): the pose sent to the PC stepped back and forth (`AXIS=pitch` for pitch), a snapshot 0-40 ms after each
  step reached vrlink's submits, each region's shift against a still reference: a picture placed right stays at 0 px.
  Regions on the PC's scene only (a horizon for pitch), not on an overlay (docs/streaming.md item 13, 2026-11-15).
  The layer's fix (2026-11-16) is A/B'd with `nostreampose` in /tmp/quest1-layer.
- `vrlink-horizon-probe.patch` (test only, to the shim): per vrlink submit, the decoded picture's horizon rows next to
  the submitted pose's pitch: tells whether the PC's picture follows its own pose (it does).
- `pose-knobs-vrlink.patch` (test only, `git apply` to the shim, never commit it applied): files (as steamos) that
  change the head pose vrlink gives the PC: `/tmp/q1-posoff` "X Y Z" cm, `/tmp/q1-poseoff` "YAW PITCH" degrees,
  `/tmp/q1-posenoise` "DEG" (a random yaw at each read, or with `/tmp/q1-posesine` "HZ" a yaw sine), `/tmp/q1-angoff`
  "X Y Z" deg/s, `/tmp/q1-veloff` "X Y Z" cm/s; and `/tmp/q1-labellog`: each submit's pose to `/tmp/q1lab.txt`. With
  pcmarker next to q1marker, the headset still: a pose that is right in the headset shows the PC's marker at 0 px
  for any change of the pose the PC renders with (docs/streaming.md item 13, 2026-11-13 night).
- `mic-check.sh [SECONDS]` (as root): the microphone's health while it is recorded (the echo-cancelled source, level
  computed in memory, nothing kept): capture resyncs, the echo canceller's dropped samples and the nodes' errors, which
  made the voice crackle until 2026-11-17 (docs/audio.md). Healthy: 0 ring buffer xruns, no new errors, quantum 960.
- `stream-load.sh [SECONDS]` (as root, during a Steam Link VR session, panels on): desktop mode plus 500 MB taken, with
  the memory, load and fps every 5 s, then the shim's flash log of that time (docs/streaming.md item 16).
- `pred-log-vrlink.patch` (test only, to the shim) and `predfit.py TAG...` (on the PC): with `/tmp/q1-predlog`, each
  vrlink submit's pose and the head's pose given to vrlink are logged (`/tmp/q1pred-sub.txt`, `/tmp/q1pred-head.txt`,
  renamed `sub-TAG.txt` / `head-TAG.txt`); predfit gives how many ms after its submit each frame's pose matches the
  head, and the error at the display (~30 ms after the submit). With `/tmp/q1-shimreplay` the shim gives vrlink a
  recorded head (`/tmp/q1hd/headrec.txt`, from its start each time the flag appears) instead of the head: no one
  wears the headset, Monado is untouched, and runs compare the same motion. Compare settings within one stream session
  only (the PC's horizon changes between sessions, 30-97 ms). predfit also gives how far the pictures' eyes are from the head's
  at the light, in mm and as a time; `/tmp/q1-head-plain` gives vrlink the head as measured, to compare
  (docs/streaming.md, "The eyes' place while the head turns").
- `headrec.py record SECONDS FILE` (as root on the headset): q1trackd's head, 500 poses a second with their rates, for
  the replay above; it is the wearer's: keep it local, delete it after. `headrec.py turns FILE` makes one up (turns and nods about
  the neck), and `headrec.py check FILE` compares the linear velocity with the position: how late, what size, of which point.
- `edgeblack.py N` (as root on the headset, during a stream, with `fake-motion-monado.patch` and `QUEST1_WARP_USAGE=0`): how much
  of each eye a head turn leaves black, in N snapshots, which it deletes.
- `app-trace.patch` (test only, `git apply` to src/vklayer-steamvr, never commit it applied) with `questgames/try.sh trace APP` and
  `questgames/frames.py`: what holds a VR app's frames, submission by submission, across the app and vrcompositor.
- `questgames/inputs.py FILE`: what a Quest game receives from the controllers, from the engine's record (`VENTURE_AV_TELEMETRY=FILE` in steam.service's
  environment): the poses of each hand with a position that counts, and the buttons seen. Exits 1 without them. To be run for each game that is
  called running: a picture and a rate do not show that it has no controllers (docs/quest-games.md, "The controllers of a game").
- `walls-trace.patch` (test only, `patch -p1`, never commit it applied): the play area's walls over an app's or a stream's picture, once a second in
  vrcompositor's log, and "vrcwalls" in `/tmp/quest1-layer` for vrcompositor's own way (docs/quest-games.md, "The play area's walls").
- `vrlink-watch.patch` (test only, `git apply` to the shim, never commit it applied): why vrlink holds a keyframe the
  gate handed it after a cut (docs/streaming.md, "A gate for whole frames"). It finds vrlink 2.19.3's own objects in
  its memory by their vtables (the FEC receiver, the V4L2 codec, the datagram window; read only, through
  process_vm_readv) and records their state every 2 ms into the stall records, which it writes for freezes from 300
  ms: `W 1` the codec's reset state (+0x154; set, the FEC drops all video), `W 2` the last frame given to the decoder,
  `W 3` the FEC's fault flag, `W 4` the window's next sequence number and the PC time of the last frame header it
  accepted (it drops datagrams more than 0.5 s from it, 0x5db58), `W 5`/`W 6` the 16 frame objects (frame, size,
  buffer; packets received, metadata), `H` each frame header's PC time (us). `/tmp/q1-cutinject` "PERIOD_S
  OUTAGE_MS" (as steamos) drops the video datagrams of OUTAGE_MS every PERIOD_S ('I' in the record), and a record is
  written 1.5 s after each such cut whatever it did (the shim's stall detector only sees vrlink stop submitting: while
  a picture is frozen vrlink submits it again). The stall record's `F` lines are the decoded frames: the gap in them
  around a cut is how long the picture stayed frozen.
- `lagvr.cpp`'s control file (`lagvr.ctl` in its folder, read again each time it is written): "hitches 0" for a steady
  game, "base MS", "detail X", "live X" (that share of the width in fine noise that changes every frame: big P frames,
  as a heavy world's at a low frame rate), and one-shot "spike MS", "hitch MS", "freeze MS", "burst FRAMES FACTOR",
  "quit". `fluct.sh CTL SECONDS [LIVE [SEED [MODE]]]` (bash, on the PC) writes it to swing the frame rate abruptly
  between 72 and 4-25 fps, the user's case of 2026-12-13 ("drops": 4-5 fps for 1-2 s then 72 fps for 4-7 s); with
  `live 0.8` it reproduces the PC's link pauses and the stalls they set off (docs/streaming.md, "The PC's link
  pauses").
- `vrc-trace-layer.patch` (test only, to the layer, never commit it applied): traces of vrcompositor's descriptors,
  buffer bindings, uniform updates and buffer copies (with the copied data), and a lock-in on its mapped memory, to
  find where it keeps the stream frame's pose (its header has the trigger files).
- `shift.c`: `shift A.ppm B.ppm X Y W H R`, the (dx, dy) that best moves a region of A onto B (build on the headset:
  `gcc -O2 -o shift shift.c -lm`). With `R` 2 and A = B it prints the region's contrast (sd): pick regions with
  some, and check they stay put without motion (Steam Link's animated skies do not).
- `posewatch.c SECONDS` (as root during a stream, build line in the file): vrlink's submits as the shim publishes them,
  one line each (time, gap, frame buffer, yaw, pitch, position; a buffer submitted again is marked AGAIN), its start
  on CLOCK_MONOTONIC to match timed snapshots. Read-only. With network cuts (iptables on the PC's UDP) it shows what
  vrlink does while no picture comes (docs/streaming.md, end of "Micro-freezes", 2026-12-05).
- `viewwatch.c SECONDS` (during a stream, build line in the file): the insets' places as the shim publishes them,
  a line each time they change (the PC moves them as the headset's dashboard opens or closes: docs/streaming.md,
  "Each picture drawn with its own insets"). Read-only.
- `marker-jitter.py AMP HZ N POS X,Y...`: N timed snapshots during the fake motion, the shift of each region
  (marker first, a stream region second) against a still reference.
- `marker-fit.py HZ FILE...` (on the PC, `python -P`): the stream region against the marker, and each frame's error
  as a time offset (0 ms: the picture is where its pose says).
- `mjit.py N X,Y...` (as root on the headset, with `shift` built next to it in `/tmp/q1hd`): the one test for every
  case, on Monado's own output (`fake-motion-monado.patch` and `QUEST1_WARP_USAGE=0`): a still reference, then N
  snapshots under a 4° 2 Hz yaw, each region's shift per line. With the world marker, the head marker and a stream
  region: the head marker stays at 0 and the stream moves as the world marker (stream minus world: the error). The
  snapshots stay on the headset and are deleted. `MOTION="DEG HZ [M]"` sets the fake motion, `REPLAY=S` replays the
  recorded head instead (seconds since its start last on each line). Compare regions close to each other: under pitch
  and roll, distant ones move apart even when right, and under yaw too, since the snapshots are taken after the lens
  distortion: a region 470 px nearer the eye's centre than the marker moved 7.5 % more for the same turn (2026-12-16,
  docs/streaming.md "A night-long run"; to tell a real error from that, swap the marker and the region). Snapshots
  show where frames land, not when: a frame shown a vsync late is right in them; check Monado's `late commit` count
  for that.
- `vrlink-buttons.py [CONTROL ...]` (on the PC, `python -P`, during a Steam Link VR session, ssh to the headset):
  presses each Touch control with driver_quest1's simulated press and checks what the PC's SteamVR draws of the
  controller (its render model components); exits 1 on a mismatch (docs/streaming.md item 14).
- `hand-record.py record|flat|play` and `hand-replay.cpp` (as root): the hands q1handsd publishes, recorded worn; the same
  recording through the driver's drawing off line (how much the drawn hand trembles, how late it is, for one version of
  `hand_draw.h` or another), or back into q1handsd's memory for the installed driver. A recording is somebody's motion: it
  stays on the headset, only figures leave it, and it is deleted when its work is done (docs/hand-tracking.md, 2026-12-23).
- `camrec.py FOLDER N` (as root, `tools/q1view/headset_side.py` beside it): N frame sets of the four tracking cameras into a
  folder in RAM, for `passthrough_sim FOLDER 5` (src/camtap, built on the headset or for it): the passthrough's depth and surface on the
  real cameras, one version of the code or another on the same pictures. No truth there, so it gives how much is measured, what moves
  with the head still, and how alike two cameras' pictures are when one is taken through the surface to the other. Only figures leave the
  headset; the folder is deleted at once (docs/passthrough.md, 2026-12-23).
- `pilock.c` (`gcc -O2 -pthread`, as root): the longest time a real-time thread takes to give back a priority-inheriting
  lock that normal threads want, with the CPUs busy: 24 ms on the kernel before `kernel/futex-pi-livelock.patch` (since 2026-12-25 part of Linux 4.4.302, docs/kernel-security.md), 0.13 ms
  after (docs/performance.md, 2026-12-22). Run it after any change to the kernel's futex or rtmutex code.
- `longrun.sh [HOURS] [EVERY_MIN] [WINDOW_S]` (as root, detached: `systemd-run --unit=q1-longrun
  --property=RuntimeMaxSec=... sh longrun.sh 8`): a long unattended run for issue #16. Every minute the memory, load,
  battery and, per process of the stack, RSS, swap, fds, threads, KGSL memory and CPU (`res.log`); every EVERY_MIN
  minutes a short window with the panels on at brightness 2 (vrcompositor's frame rate, Monado's fresh frames, late
  commits and missed vsyncs, the GPU's busy share: `win.log`), in `/userdata/q1-longrun/<start>`. Its windows need
  Monado built with `monado-force-worn.patch`; it stops at 15 % battery and puts the brightness and the flag back on exit.
- `monado-force-worn.patch` (test only, to a Monado tree with the project's patch, `patch -p1`): `/run/q1-force-worn`
  shows the panels as if worn (as `QUEST1_IGNORE_PROX=1`), without a restart.
- `multimodal_try.py check|run|undo` (on the headset, as root, worn): the first try of controllers and hands at once (a camera mux
  configuration of ours bound over Meta's, numbers per step, all undone); docs/hand-tracking.md, "Multimodal: the first try".
- `swdprobe.c` (on the headset, as root; `gcc -O2 -o swdprobe swdprobe.c`): a **read-only** SWD/DAP probe of the SyncBoss nRF52832,
  bit-banged over sysfs GPIO (swdclk gpio 58, swdio gpio 59; never the reset gpio 126). Reads IDCODE, CTRL-AP APPROTECTSTATUS, FICR and
  MEM-AP memory; no halt, no reset, no target writes. Run it with `oculus_swd` unbound so the GPIOs are free, then rebind:
  `echo -n c1ba000.spi:oculusnrf@0:swd@0 > /sys/bus/platform/drivers/oculus_swd/unbind; ./swdprobe; echo -n c1ba000.spi:oculusnrf@0:swd@0 > /sys/bus/platform/drivers/oculus_swd/bind`.
  Used to prove the non-flash SWD route for Touch Plus (docs/controllers-native.md §10). GPL-2.0, a userspace port of the kernel swd.c.
- `swdrpc.c` (on the headset, as root; `gcc -O2 -o swdrpc swdrpc.c`): extends `swdprobe.c` with the ARMv7-M debug primitives the
  Touch Plus pairing harness needs — MEM-AP **write**, and halt / run / status and core-register read/write via `DHCSR`/`DCRSR`/`DCRDR`
  (verbs: `regs`, `halt [hold]`, `run`, `regw`, `mem`, `memw`). **Halting pauses the IMU/tracking**, so run it only in a bench window,
  with `oculus_swd` unbound (as above), and with the maintainer's go; it never drives reset and never writes flash. Not yet run on the
  device — brought up incrementally (halt → read registers → resume). It is the base for the SWD-driven ECDH handshake
  (docs/controllers-native.md §10, "the SWD-RPC harness"). The call-a-function and FPB-breakpoint steps are added during that bring-up.
- `sbtrace.c` (bionic `LD_PRELOAD` for the sensors HAL): hex-logs `/dev/syncboss0` and `/dev/syncboss_control0` read/write/ioctl traffic
  while `/run/q1sbtrace` exists (the high-rate stream0 is not traced), to reverse-engineer the controller pairing (DM) command protocol.
  Build bionic-linked (like `src/q1track/build.sh`): `B=/apex/com.android.runtime/lib64/bionic; gcc -std=gnu11 -O2 -shared -fPIC
  -mno-outline-atomics -nostdlib -fno-stack-protector -U_FORTIFY_SOURCE -fvisibility=hidden -Wl,-soname,libq1wmrhal.so -Wl,-z,now
  -Wl,--allow-shlib-undefined -o libsbtrace.so sbtrace.c $B/libc.so $B/libdl.so`. The bionic linker only loads preloads from `/odm/lib64`,
  so for a test it is shipped by shadowing the `libq1wmrhal.so` bind source (`/data/local/tmp/libq1wmrhal.so`) — WMR controllers are off
  while it is in place; restore the file and restart. Test-only; never left in the shipped HAL preload list. Logs hold controller
  addresses/serials — personal data; never commit a capture. Used for the Touch Plus pairing RE (docs/controllers-native.md §10).
