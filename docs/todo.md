# To do

Only what is left to do, roughly by priority. Done work leaves this list: it is described in the other docs
(`docs/*.md`) and in the commit log.

Priority (user, 2026-11-18): Steam Link VR first (it is what this headset can do really well, and it is
unusable as it is), then the tracking, then the stability; the rest after.

## Steam Link VR and streaming (first)

- Steam Link VR black flashes, 2026-12-03 afternoon: still seen worn, and the user reproduces them on the headset
  alone: the headset's dashboard open on the Steam page over the stream, the cursor moved over the games. In that
  test no black frame came from the PC (the layer logs each run with the time of day; none), but vrcompositor fed
  Monado 52-65 frames a second instead of 72 while the panels were on (Monado's "frames received"). So the flashes
  are the headset's GPU running out with the Steam page repainting; goal (user): a constant 72 fps while streaming.
  The PC's own black runs are held up to 1 s now (runs over 16 frames showed their end before).
  2026-12-04: the proximity sensor bouncing worn turned the panels off for a moment (a black flash each time):
  Monado now waits 1.5 s before acting on a removal (docs/streaming.md item 16). Worn check pending.
- Steam Link VR's picture composited by Monado (2026-12-04, branch `perf-stream-compose`, docs/streaming.md "The
  picture composited by Monado"): with the dashboard open, vrcompositor 10.2 -> 7.0 ms a frame and Monado 2.6 -> 4.9;
  dashboard closed, GPU 54 -> 30 % busy (vrcompositor 4.9 -> 1.2, Monado 2.7 -> 3.0). Before it goes to main: a worn
  look in a game (dashboard closed) and with the dashboard open, the keyed path (PC chroma key with the room view on) checked, a worn look at the picture with
  the dashboard open, the `nocompose` switch removed.
- Hidden area mesh (2026-12-04, user: "it renders the whole picture, including the part you can't see"): the driver
  declares none. Worn test first: rings at lens radii 0.7-1.0 shown on the panels, which is the last seen whole, looking
  ahead and to the sides; then a mesh for what lies beyond (vrcompositor's eye passes, Monado's warp). vrlink does not
  pass it to the PC (tested, below): the PC's games keep rendering the whole rectangle. docs/performance.md, 2026-12-04
  (evening).
- Steam Link VR with passthrough on (2026-12-04, worn): vrcompositor at 48-60 fps (the room view, the keyed
  distortion and Monado's warp over the frame's budget; docs/passthrough.md "The GPU cost under a keyed stream"), the
  PC's overlays trembling; and now and then a picture that reaches the compositor without the PC's overlays (a frame
  of the room alone; docs/streaming.md item 16): find whether the decoder or the stream gives it.
- Steam Link VR: still black flashes (fewer), and sometimes a flash brings a trembling that goes away once the
  headset's load drops (seen with desktop mode and Dolphin open). Not reproduced on the table (2026-11-17, panels on,
  stream running, desktop mode plus 500 MB taken, load 19, MemAvailable down to 126 MB): no black picture from the PC,
  no gap over 100 ms after the start, no empty submit, Monado receiving 69-72 frames a second with none left unshown.
  The shim now logs each such event with the time of day (`journalctl -b | grep "quest1_v4l2: vrlink: [0-9]"`, the
  journal is lost at reboot): after a flash seen worn, read it before rebooting, and note the time.
- The Wi-Fi driver runs out of receive buffers as a stream starts (2026-11-20): `wlan: NBUF alloc failed 2115B @
  htt_rx_ring_buf_attach` and "NBUF allocation timer expired Fail count", 9,415 failures and 2,771 allocation stalls
  in the first 45 s of one stream start (MemFree down to 65 MB; the PC saw PingSpike, HostRxLoss, ClientRxLoss then),
  none in steady streaming. The Normal zone's watermarks are 6 MB apart (min 24.7, low 31, high 37 MB), so bursts
  fall to direct reclaim and the driver's atomic allocations fail. Tried `vm.extra_free_kbytes=65536` (live, not kept):
  the next Steam + SteamVR restart and stream start left the headset unreachable (ping yes, SSH no) for 15 min and
  more: maybe a coincidence (that restart pair froze it before), but not to retry blindly. Next: a smaller step
  (`min_free_kbytes` 49152 -> 65536, or extra_free 16 MB) with the freeze capture running, and stream starts that
  allocate less at once.
  2026-12-03: not seen any more. Four stream starts (vrlink ended by SIGTERM, a new session asked from Steam's UI,
  each to its first frame), `vm.extra_free_kbytes` 0 / 16384 / 0 / 16384, meminfo every 2 s: no `NBUF alloc failed`,
  no allocation stall or failure, MemFree never under 91 MB (110-130 MB with 16 MB extra, 91-117 MB without). The
  setting is not kept; the item stays open only as "watch for it" (the 00:59 stall of 2026-12-03 was mid-session).
- Microphone latency in Steam Link VR (~500 ms felt, user 2026-11-17, still there at the end of the night): the headset's capture holds ~20-40 ms; measure
  vrlink's path (its audio jitter buffer is 50 ms on the headset; the PC's side unknown).
  2026-11-30, in a stream: the graph runs at 960 (20 ms) from the microphone through the echo canceller to vrlink
  (`Valve VRLink Microphone Input`, mono s16). vrlink's `CAudioJitterBuffer` is made with a 50 ms target and a 24000
  sample (500 ms) maximum: if the PC's receiving side has the same and the headset's clock runs faster than the PC's,
  it would fill to that maximum, the ~500 ms felt. To measure end to end (a known signal linked into vrlink's input
  with `pw-link`, recorded from the PC's "Steam Link Microphone"), but that day the PC's Steam Streaming audio
  endpoints were not present ("Unknown" in Windows, vrlink: "Failed to find Steam Streaming Audio Devices" twice a
  second; on 2026-11-17 it found them): the user to check the PC's sound devices first.
  Measured 2026-11-30 (devices back): vrlink opens the microphone only while something on the PC records "Steam Link
  Microphone" (its `vrlink:input_FL/FR` ports appear then). Round trip PC -> headset -> PC, with the headset's
  `vrlink:output` linked straight into `vrlink:input` (no speakers, no echo canceller) and chirps played on "Steam
  Link Speakers" and found in the microphone by correlation (WASAPI, PortAudio's timestamps; DirectSound gives
  ~300 ms more, its own 60 + 240 ms buffers that its timestamps leave out): 107-167 ms, so ~55-85 ms each way, plus
  the echo canceller's 20-40 ms on the headset. A 1.5 s receive cut (UDP on wlan0 dropped) left no lasting delay
  (115-150 ms right after). Over 10 minutes, chirps every 30 s: 117-167 ms, the last five ~20 ms above the first
  five. Not ~500 ms in a fresh session: left to check whether it creeps up over hours (a clock drift would fill the
  500 ms buffer slowly), with the same test in a long session.
  2026-12-03: no clock drift on the headset's side: the echo-cancelled source read through the PulseAudio API (as
  vrlink reads it) gives 48000.8 samples/s against CLOCK_MONOTONIC over 3 minutes (+17 ppm, least squares; the
  hardware pointers of the card's playback and capture -27 and -11 ppm). pw-record reads ~1550 ppm short, its own
  artefact (no node error), not the microphone's. So a buffer filling over hours would be the PC's clock, not this one.
- Microphone crackle in Steam Link VR (user, 2026-12-02, worn, ~40 minutes of games: "the mic crackles a lot", they
  switched to a PC headset). Not reproduced on the table that day: the speakers playing a 12 s chord sequence at 60 %
  and 95 %, the headset recording `quest1-mic` and `quest1-mic-aec` and the PC "Steam Link Microphone" through a
  stream: no zero run or click beyond the recordings' starts, PipeWire's error count up by one per recording start
  only; the echo canceller took the tone from 0.11 to 0.001 rms in ~1 s, once it did not cancel it for 10 s (0.05 rms
  reached the PC). The user, speaking into it on the table: fine. Earlier (2026-12-02) a tone linked straight into
  vrlink's input reached the PC clean with CPUs 4-7 saturated. Left: catch it worn (record "Steam Link Microphone" on
  the PC during a game, with PipeWire's `pw-top` errors on the headset), and A/B the echo canceller then.
- The PC's chroma key with the passthrough button: the room view now goes under the keyed stream (docs/streaming.md
  "The PC's chroma key", 2026-12-03 evening; snapshots right). To check worn: the passthrough button during a stream
  with the PC's dashboard open, the headset's own dashboard over it; a thin green line at the top of each eye is left.
- Steam Link VR (docs/streaming.md, section 2): a new picture each frame, a sharp centre (user, 2026-11-12: "it's
  sharp"), and on SteamVR 2.19.3 "it nearly doesn't tremble any more" (user, 2026-11-17, item 13), but it flashes black
  when the headset is loaded (the dashboard open) and its latency is still a bit high (user, 2026-11-16). On the table
  (2026-11-16, after the CPU split, device/holo-cpuset.sh) it runs at ~71 fps with the dashboard open or not: check worn.
  - Putting the headset on: a strong tremble for a moment before the stream settles (user, 2026-11-17): the change
    from 9 fps (panels off) to 72, the PC's rate control and prediction catching up. 2026-11-29 (e17c0f1): while a
    stream runs the headset keeps 72 fps with the panels off, and goes back to 9 fps ~4 s after vrlink has exited
    (checked 2026-11-30). To judge worn: put-on during a stream.
  - Encode sizes other than 1024 a view: a width lowered during a session broke the picture and a change made it
    tremble (user, 2026-12-02); fixed the same day (docs/streaming.md "The stream's width changed during a session",
    1024 -> 960 -> 832 live right in snapshots): to check worn with the slider. Larger: venus takes up to 5760x5760 (ENUM_FRAMESIZES) and
    2,563,200 macroblocks/s; 1024x4096 takes ~13 ms from packet to frame but venus gives one every 8.5 ms when they
    queue (2026-12-02, 10-bit at 160 Mbit/s, `vdectest` on an NVENC clip with noise). 1280x5120 on the same kind of
    clip: 77-83 fps flat out; paced at 72, 21 ms p50 but 45 ms p90 from packet to frame (frames queue now and
    then): at the edge, more latency for a sharper picture; to judge worn if wanted. Newer PCs choose 1280-1344 in their automatic mode; the PC caps with its own `maxStreamFormatWidth`, and
    nothing found yet lets the headset ask for less (vrlink only gives the decoder a 1536x6144 bound).
  - The edges look painted ("oil painting", user, 2026-11-17): it was the PC lowering the quality while the decoder
    was slow (fixed, item 13); to judge again, then 2.19's new `sharpening` settings.
  - The controllers' battery levels don't reach the PC through vrlink (user, 2026-11-17). 2026-11-29: vrlink reads
    1026, 1010, 1011, 1027, 1053 and 1012 (`ProvidesBatteryStatus`, `IsWireless`, `IsCharging`, `CanPowerOff`,
    `IgnoreMotionForStandby`, `BatteryPercentage`) for the HMD and the left and right controller roles, at the start,
    at each role change and on a timer, and in a stream the PC's SteamVR had them (an OpenVR probe on the PC:
    provides=1, 100 % on both controllers, 97 % and charging on the HMD). So the levels do reach it now: ask the user
    where they looked (the PC's dashboard, its status window?). `IsWireless` is unknown on our controllers (the
    Touch controllers are wireless): a candidate if a PC view shows batteries for wireless devices only.
  - Picture quality (user, 2026-11-16: "a bit pixelated/blurry", the PC's desktop view unreadable): the PC alone sizes
    the stream (docs/streaming.md "Picture quality"), and caps each view by its GPU's generation (this PC's Pascal:
    1024; Turing 1280, Ampere and later 1344; no setting lifts it). The bitrate is now 160 (`driver_vrlink/
    targetBandwidth`, was 110; no cost on the headset). Left for the user to judge worn: a larger sharp centre
    (`steamvr/preferredFoveatedAngle`, see the frame rate below) and the PC's sharpening (`driver_vrlink/useSharpening`).
  - Latency: measure it (the head's pose to the picture's pose on screen) and find where it goes: the PC's ~90 ms
    prediction says how far ahead it must guess.
  - The head is still over-predicted (user, 2026-11-17 end of night), although the PC's prediction no longer
    overshoots from a delayed rate (the low-pass is gone, docs/streaming.md item 15): the black edges and the avatar's
    head still overshoot. Measure what the PC predicts against the head's real motion (`vrlink_aftm_*.csv`, stepsnap).
    Read 2026-11-20 from the PC's CSVs and the code (not worn): the PC predicts 83 ms ahead (97 ms on the worn night
    of 11-17) and that matches when the frame is shown (Submit Illumination - Predicted Display: +0.7 ms mean, +-6 ms),
    so it is not a wrong latency figure: it is a constant-velocity guess over ~90 ms (~27 deg at 300 deg/s). Of the
    83 ms: encode 7, network 4-5, decode 13, then ~26 ms between the decoded frame and vrlink taking it (7 ms with the panels on, 2026-11-29: see the latency entry), and 29 ms from
    vrlink's submit to the photons.
    2026-11-21: the shim gives vrlink a braking rate while the head slows down (`brake_rate`, docs/streaming.md
    "The head's rate brakes"): in the stream, on the user's recorded sharp turns, the frames past the head p99
    13.5-15.1 -> 2.9 deg. To judge worn: fast turns and stops. Left: the frames still match the head ~30 ms before
    they are shown on average (moving the pose's time earlier helped the error but brought the bounce back). Levers: shorten that hold (vrlink's own queue; the PC's
    `driver_vrlink/maxVideoQueueLatencyUs` is the user's call), a deceleration-aware rate in the shim (`raw_pose`,
    to simulate on a recorded head first). Controllers: driver_quest1 gives SteamVR Monado's world-frame angular rate
    (controllers.cpp, ~line 1125) where the HMD's is device-local: check with a constant rate on a yawed controller.
    The panel runs at 71.82 Hz and vrlink answers the PC "72.00" every second (a +-6 ms beat, small).
  - Strong lag at random moments (user, 2026-11-17): the stream stalls hard for a moment, then recovers. Match the
    times with the shim's log, the PC's `driver_vrlink.txt` (ProblemAttribution) and `vrlink_aftm_*.csv`, and the
    headset's load and memory then.
    What it looks like (user, 2026-11-17): the video is gone (the headset falls back to its own Aurora home), the
    audio lags very strongly, then it comes back, goes again, comes back, and so on. Only lead so far: it happens
    when the PC's frame rate varies a lot.
    2026-11-20 (docs/streaming.md "Decoding: every frame DecodeSlow"): in those logs the delay hits a flat ~1 s
    (a full receive queue) in episodes of ~6 s, with the decoder late on every frame; the decoder's path is now
    ~6 ms shorter and steady (13.0 ms, p90 13.9). To judge worn: whether the lags still come.
    2026-11-30 (docs/streaming.md "Stalls of 1-3 s worn"): caught worn in a Wi-Fi-only session: the Wi-Fi's
    interrupts were on CPU 0, where tracking's realtime threads starve its receive work; moved to CPU 7. To judge
    worn: a long session (Beat Saber's menu, 30+ min), stalls counted with the PC's "Bad link event: d=" over 300 ms.
    2026-12-02 worn: stalls of 3.6-9.5 s again (dashboard and Steam in use), `ksoftirqd/7` waiting up to 360 ms
    behind realtime threads on CPU 7. `ksoftirqd/7` FIFO 45 removed the dips on the table but the Wi-Fi's firmware
    hung 75 s later (reverted); vrlink's realtime threads off CPU 7 and `ksoftirqd/7` at nice -20 changed nothing
    measurable, and a dip came with `ksoftirqd/7` waiting 14 ms in it (docs/streaming.md, same section): its wait
    is not the cause. Open: what the dips are; catch one worn with the driver's own counters.
    Also worn that day: the PC's SteamVR aborted on its watchdog 4 times, each 15-35 s after the PC's Steam hung on
    a library on an unreachable network drive (the user removed that library; nothing on the headset).
    Logs of the night 2026-11-17 saved outside the repo (they hold connection IDs): `../vrlink-logs-2026-11-17/`
    (`pc/`: driver_vrlink, vrserver, vrcompositor, vrmonitor and 10 `vrlink_aftm_*.csv`; `headset/vlk/`: shim
    journal, vrlink, vrclient_vrlink, vrserver, vrcompositor, layer logs, meminfo; `headset/vlk2/`: Steam's
    `*.previous.txt`, q1trackd, monado, warnings, coredump list).
  - Stopping the stream crashed all of Steam and SteamVR on the headset (user, 2026-11-17 night; no coredump kept).
    2026-11-21: vrlink crashed (SIGSEGV) on its way out after most sessions: a vrclient.so thread raced the
    libraries' destructors (core dump). Fixed in the shim (vrlink ends at exit() before them, 4 of 4 sessions clean
    after, 2 of 3 crashed before). Whether that was what took Steam and SteamVR down at the stream's stop: to see
    worn (stop a stream from the headset).
    Read 2026-11-30 in the logs above: two processes crashed at 23:28:49 and 23:28:51, right after the session's end,
    and their dumps were lost (systemd-coredump never worked on this kernel; `q1-core` keeps them now, in
    `/var/lib/q1-cores`, with a `q1-core:` line in the kernel log), then a steamwebhelper GPU page fault at 23:29:10.
    Two stream ends from the PC on 2026-11-30 were clean. At the next crash: `dmesg | grep q1-core`, then gdb on the
    headset.
  - Position: vrlink submits no depth, so a position error of the PC's prediction is not corrected at all.
  - On a system that had run for hours, the stream was 16.6 px rms off the world in Monado's output (2.5-3 px fresh).
    Follow it over a long run (`mjit.py` every few minutes, with vrcompositor's fps, fds and memory) to find which of
    these takes it there (vrcompositor's `sync_fence` leak is fixed: PR #4, display-event fences from a pool):
    - The headset slowing down over time: 64-71 fps at the start, 55 fps 90 minutes later, ~380 MB available, swap
      in use, load ~14.
  - Black flashes (user, 2026-11-12, still on 2026-11-17): one worn was a second without a picture as the dashboard
    opened, with datagrams dropped (now fewer: vrlink's receive threads realtime, 8 MB buffers, docs/streaming.md
    item 16); match the next ones with the shim's log (`journalctl -b | grep "quest1_v4l2: vrlink: [0-9]"`).
  - GPU (user, 2026-11-16: a stable 72 fps with margin, for PCs that send views above 1024): vrcompositor takes
    8-15 ms of GPU a frame with the stream depending on the session, ~12 typically (kgsl trace: one batch a frame), so
    there is no margin. 2026-11-29 (panels on, stream, no dashboard): vrcompositor 91 % of the GPU, 14.3 ms a frame,
    Monado's warp 2.7 ms: 63 fps. Per pass (`/tmp/quest1-gputime`, 15.4 ms in 44 passes, Monado's preemption lands
    ~3 ms in one of them): per eye ~2.4 ms of layers into vrcompositor's 1500x1664 images (a 9792-vertex pass 1.1 ms
    then 0.34, two 3456-vertex ones, a 144-vertex one 0.5 ms), then the distortion pass ~2 ms, which draws the stream
    and those layers into Monado's buffer (scene mode can't drop it while streaming: quest1_scanout.c). Drawing the
    stream first into Monado's buffer and the layers over it would only save the layers' read back (~0.8 ms an eye). Not the layer's inset blend (off: the same), not memory fragmentation (compaction before a
    restart: the same), not Steam's webhelper (idle then). 2026-11-30, same bench (62 fps): the per-eye scene passes
    are the headset's own controller model (9792 vertices, 1.5-1.9 ms for the eye it lies in front of on the table)
    and the dashboard the PC shows at each session start (InitialOverlayToAutoShow), then the distortion pass 1.9-2.0
    ms an eye: on the table the bench measures the controller and the dashboard more than the stream; measure worn,
    dashboard closed, before cutting anything. Sessions with the PC's inset widened
    (`preferredFoveatedAngle` +16) ran at 55-57 fps, +8 at 62-66, 0 at 66-72: unexplained. Next: a per-pass GPU profile
    during a stream (`/tmp/quest1-gputime` is not used while streaming: the user's call). `enableSimplifiedShaders` (off; the
    shader choice needs it, docs/streaming.md "The distortion shader") saves 2.2 ms, but the stream's colours come out
    washed (the simplified shaders take its texture as linear): an sRGB view of the copy fixes the colours but, made
    mutable, costs ~9 ms (45 fps). Next: copies in an sRGB format of their own, the copy shaders writing linear.
    2026-12-03, with the stream simulator (tools/headset-dev/streamsim.cpp: same path, no PC; GPU at 710 MHz as worn,
    each part measured by skipping it live in a test build): vrcompositor 11.9 -> 9.9 ms a frame with the dashboard
    shown (the insets blended in the distortion pass, that shader without the chroma key while unkeyed:
    docs/streaming.md item 11). Left of the 9.9: the distortion pass 4.4 ms (its sRGB pow() 0.8, the insets 0.65),
    the layer's copy 0.9, the eye passes ~4.6 (the dashboard still; the controllers add ~2 ms when awake), and
    Monado's warp ~2.5 ms a vsync on top. Not worth it, measured: drawing the stream into the eye passes first (the
    overlays' read is 0.25 ms), skipping the sRGB conversions where nothing covers the picture (slower), the
    distortion pass without its clear of Monado's buffer (its draw covers it all: the same, A/B live in one session),
    vrcompositor's ~230 buffer barriers a frame around its uniform updates batched into ~4 (the same: they do not
    drain the GPU here). With every draw and the layer's copy skipped, ~4.4 ms of vrcompositor's frame were left:
    mostly Monado's warp, which preempts it and which `vrgpu.sh` counts in its batches; `gpuexcl.py` (each context's
    own time) leaves 1.45 ms (2026-12-04, PC stream). Careful when comparing builds: a session's level can move by
    ~2 ms (after a Steam restart, or with Steam's web helper faulting on the GPU); compare live in one session (the
    skip tool) or interleave restarts. 2026-12-04 with the PC's stream: the distortion shader in half precision
    (79 -> 71 % GPU busy, docs/streaming.md item 11); the GPU still reaches ~90 % with the pointer moving over the
    dashboard (Steam's web helper), and worn the controllers add ~2 ms. Next: the dashboard's curved panels
    (1.15 ms: two blended draws an eye), the controllers' cost worn, the sRGB conversions by the hardware
    (sRGB views: the copy and Monado's buffer).
  - Start of a session: vrcompositor at 22-45 fps for 2-4 s (Monado's re-projection holds the head steady: 0 late),
    ~250 MB swapped (2026-11-16): vrcompositor +232 MB (ION +174, KGSL +58), vrlink's frame buffers, the decoder's
    references, and vrlink's first decoder always reset (two rounds of 16 imports). Freeing memory as vrlink starts did
    not help. 2026-11-21: the first decoder's reset is avoided in 5 starts of 6 (the shim keeps the stream's size
    across sessions, docs/streaming.md "Session start"); left: the 10-bit references made at the first sequence
    (~127 MB, up to 1.1 s under memory pressure, then vrlink resets), and what else allocates.
    Timeline of a start (2026-11-16, vrlink.txt): the session at 0 s, the PC's first packet 11.8 s later (the PC's
    side), then ~3.5 s of decoder resets: one at once at the first SOURCE_CHANGE (CheckStuck's "last progress" is
    from the decoder made 11 s before), two "Received frame outside of backtrack window" (the first frames arrive
    later than vrlink's pose history), one more CheckStuck; stable after that. With the orphaned /dev/shm segments
    gone (q1-shmclean), one 5 s window at 49 fps, then 70-72.
  Also: the PC's overlays show only when the PC's SteamVR started after
  vrlink; stopping a session from the headset: Steam's client has no call for it (`StopStreamingSession` is the
  host's), vrlink's own exit ends it, cleanly now (docs/streaming.md "The PC's problem counts").
  With the USB cable in, vrlink and the PC send the stream over the USB network too (each datagram on each link: about
  a core on the headset, 2026-11-12). Hiding usb0 from vrlink (getifaddrs, and dropping what it sends there) made it
  never connect ("Timed out getting information from the server"): the PC reached it over USB first.
- Steam Link VR latency (docs/streaming.md item 15; PC logs `vrlink_aftm_*.csv`). Measured again 2026-11-29 with the
  panels on (IGNORE_PROX, nobody wearing it; the PC's log pairs each "Decode Query" with the newest "Decode End"
  before it): decode 12.3 ms, from the decoded frame to vrlink taking it 7.2 ms (1-14: the phase of a 72 Hz frame,
  as expected), from there to the light 30.9 ms (p10-p90 28.4-31.8); the PC predicted 79 ms ahead. The ~26-34 ms
  wait noted before came from sessions with the panels off (vrcompositor at 9 fps). The 30.9 ms is nearly all
  fixed: ~11.5 ms for vrlink's submit and vrcompositor's frame before Monado's tick (vrcompositor at 12.7 ms of GPU
  plus Monado's warp, see the GPU entry), then ~19.5 ms to the middle of the panel (latched at the next vsync, 13.75
  ms of scan-out). Levers left: vrcompositor's GPU time, the PC side. The decode has none in venus's modes (2026-12-02,
  docs/streaming.md "The decoder's time, measured again": ~13 ms is one frame's way through venus, which decodes 118
  fps when frames queue); the 10-bit stream is the PC's default and stays (user, 2026-12-02). The PC's
  `driver_vrlink/maxVideoQueueLatencyUs` is a PC setting: ask the user before trying it.
- Steam Link from a PC, 2D (docs/streaming.md, section 1): it works well (user, 2026-11-12); more performance is
  welcome: the kernel emulates atomic instructions for Steam's programs (`emulate_atomic` in the profiles), the
  Vulkan/OpenGL semaphore is refused (glFinish fallback).
- Steam Link from a PC, 2D: a controller (gamepad) connected to the headset itself is untested (user,
  2026-11-18): connect one and check that it reaches the PC's game during a 2D stream.
- Hardware video decoding for the whole system (user, 2026-11-09: "hardware video decoding system wide, Chromium
  included"). FFmpeg's `*_v4l2m2m` decoders and VLC use venus (`q1-hwdec`, docs/streaming.md "The decoder"). Left:
  GStreamer's v4l2 decoders (they fall back by themselves, but set CAPTURE up after SOURCE_CHANGE: the library must
  start the firmware session itself first); Chromium decodes with VA-API only (Arch's build has no V4L2 decoder): a
  VA-API driver on top, or another build. The user's target (2026-11-10): the stream at 72 fps next to the dashboard
  and overlays, so everything on the hardware path and no CPU copy of the frames.

## Then: tracking, stability and the rest found by the user (2026-11-16 evening)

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

- Storage (development headset): the development leftovers are deleted (user's go, 2026-11-17: `.debug`, the old
  monado-service and library copies, `tmp`, `stream-crash-*`, old audio logs, the package cache): 5.8 GB free of the
  24 GB image, was 2.2. Left: check what grows over a day of use (`du` before/after); the full install wipes the
  headset anyway (user).
- A whole-system freeze (SSH too; ping fine): desktop mode open with Discover searching, headset on the forehead, then
  put on: SteamVR froze first (Monado still ran), then everything. Same symptom at 18:43 right after a stack restart
  and a stream start. Not reproduced since; a capture to the PC (dmesg -w and a 10 s snapshot of memory, load, top
  and D-state tasks over the USB link) catches the next one: keep one running during tests. The capture of
  19:13-19:25 (desktop mode, Discover, Dolphin, no freeze): available memory down to 256 MB, swap-out up to 2165
  pages/s, load 17-20, Discover and Dolphin each in D >5 s waiting on pages: memory pressure is the first suspect.
  Measured 2026-11-16 22:42 (stream running, nobody wearing it): the desktop alone takes ~0.75 GB (MemAvailable 0.48
  -> 0.29 GB, +0.4 GB in zram) and the load goes 11 -> 18 while it starts; Baloo, Discover's notifier, ibus and
  kaccess are now off (holo-desktop.sh, ~0.1 GB). Next if it freezes again: what else to trim (plasmashell 0.3 GB, the
  Steam webhelpers 0.65 GB), or stop the desktop's apps first under pressure (no PSI on 4.4: a MemAvailable watch).
  2026-11-17 (night, autonomous): under the user's load (stream-load.sh: desktop mode plus 500 MB) MemAvailable fell to
  ~140 MB, vrcompositor to 56 fps for a few seconds and vrlink's pictures came with gaps of ~100 ms (the shim's flash
  log): a stutter the user may see as a flash and a tremble. No freeze. At 02:07 the headset powered itself off
  cleanly with nothing special running (673 MB available, 71 fps): logind "The system will power off now!", no power
  key event (logind ignores it), after ~4.5 h of panels, stream and benches with only the PC's USB port charging. Most
  likely the battery's critical level (UPower powers off at 2 %): check the battery's level when it comes back
  (`/run/vpower`, Steam's battery icon), and charge it before long benches. The journal lives in RAM but goes to the
  kernel log, which pstore keeps across a reboot: at the next boot read `/sys/fs/pstore/console-ramoops*` for what
  asked for the power-off (UPower, Steam or other).

- Performance (docs/performance.md): GPU-bound, ~12.4 of 13.9 ms a frame. Levers left, all visible, so the user
  decides: achromatic distortion (vrcompositor's distortion pass is ~2 ms per eye), a lighter environment than Aurora
  (~4 ms; passthrough itself is cheaper), simpler controller models (~2 ms), the 4x MSAA of the dashboard layer.
  Also: the LSE atomics Valve's binaries trap on (~100,000 a second idle: 0.22 of a core with 2026-11-30's single
  window and 0.08 without software PAN, docs/performance.md): what is left is the exception itself;
  Meta's tracking threads starving when worn (Android pins syncboss to CPUs 0-3); memory (~500 MB available after
  boot; kswapd and loop0 busy while Steam is used).
- Passthrough depth (on by default since 2026-11-17, docs/passthrough.md "Dense stereo depth"): much better since
  2026-12-01 (user; object edges left, Passthrough below), and it costs CPU while the roomview shows (~25 % of a core; no longer when hidden,
  2026-11-20); Meta's route (disparity from the Venus encoder's motion vectors) next.
- Audio: a click at each Steam start (user, 2026-11-12: still there; the crackle is gone). The output no longer
  closes between sounds (docs/audio.md), so find what Steam does at its start: a sound of its own, or a stream it
  opens and closes.
- The room after a new map (docs/boundary.md "A new map, made walking the room", 2026-12-02): in place across a
  standby, a tracking loss, a SteamVR restart and a reboot (user). Left: a boot with the headset moved elsewhere in the
  room; the 5.4 degrees of yaw measured across that reboot (headset untouched): does it come back, and from where.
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

## Display

- SteamVR's own trembling or over-prediction (user, 2026-11-17): in the spectator view the black edges tremble a lot,
  which is suspect. Measure the head pose vrcompositor renders with against the pose at display (Monado's), without
  a stream, and whether the re-projection then corrects it on the panels only.
- 90 Hz mode, selectable from the refresh rate setting (low priority). Base: github.com/TheCez/quest1-90hz-orangefox,
  and a Reddit write-up (r/OculusQuest "I got a Quest 1 running at a real 90 Hz", Juspertinry's boot image and module):
  only the device tree changes on Meta's kernel (`qcom,mdss-dsi-panel-framerate`, `max-refresh-rate` and the timing
  bytes scaled ~1.67x); the check that it really runs at 90 is the panel clock against the DSI bit clock
  (`pclk0_clk_src` rate = `dynamic_bitclk` / 6, 133.0056 MHz at 90), after a short blank to resync it. **Not every
  panel takes it**: Samsung's (`qcom,mdss_dsi_sdc_lightman_video` in `mdss_mdp.panel` on the command line, the dev
  headset's) does, AUO's stays at 72. So the setting shows 90 only on a panel known to work, and only once the kernel
  reports the rate, with a fall back to 72 if not.
- The headset lags when passthrough turns on for the first time (user, 2026-12-01). The compile stall behind it is
  gone (2026-12-01, docs/passthrough.md "First activation: the pipeline cache"): check it worn with the dashboard's
  button, after a SteamVR start (the first start after installing the layer fills the cache).
- Steam's VR UI frame rate (user, 2026-11-12: SteamVR itself is very fluid, Steam is "usable" but needs more
  performance): ~10 fps while a page animates, any damage size. The GPU is the limit now (100 % busy):
  ~24 ms of GPU per Steam frame in the gaps vrcompositor leaves, for the full composite of the 1920x1080 page, its
  capture and readback. Find what costs that much (backdrop-filter blurs? the capture copy? ANGLE on this blob), or
  avoid the readback: frames from the GPU process to vrcompositor without the CPU (CEF OSR has no shared texture
  path in Steam on Linux: only CChromePainterSharedBuffer). A lower device scale is visible (user's call). UBWC images and a memory cache in
  the Vulkan shim took a page animation from 11.5 to 20 fps (docs/steam-gpu.md), but both are off again (corrupted
  UI worn): find which images ANGLE needs mutable and keep the rest compressed. Not
  RenderMode=Direct for Steam: it froze the headset (2026-11-08). Must leave room for streaming later (user).
- Steam's VR page, the CPU side of each frame (2026-12-04, measured with the page animated: the browser's main thread
  41 % in memcpy, 35 % in the kernel, 15 % in Mesa llvmpipe; the page 22-24 fps). The ring's faults went with runs of
  256 pages (2026-12-05, docs/performance.md). Lead left:
  - Skip the copy of each frame into the llvmpipe texture (22 % of OnPaint) by answering vrclient's readback of it
    straight from Chromium's frame, if that readback comes within the same OnPaint. Steam's glTexSubImage2D is
    reachable (SDL_GL_GetProcAddress, src/memtrim); vrclient's read is not: a test build of memtrim that wrapped
    glXGetProcAddress and exported glGetTexImage saw no call from it (vrclient.so imports glXGetProcAddress and
    names glGetTexImage). Find how it binds them first.
- Steam's VR overlay copy runs on llvmpipe (user, 2026-11-10: the CPU at ~100 % when the pointer moves over a Steam
  page): the pages render on the Adreno (webhelper GPU process, ANGLE Vulkan), but Steam's browser process copies
  each frame for the VR overlay with GLX on Mesa llvmpipe (`webhelper_vr.txt` "Loaded GL 4.5", docs/steam-gpu.md
  "Known issues"). Move that copy to the GPU. Tried 2026-11-16 (docs/steam-gpu.md "The browser process on ANGLE"):
  it works and pays (browser 20 -> 8-13 % of a core, vrcompositor 72 instead of 61-66 fps while a page animates),
  but vrcompositor hung the GPU 5 minutes in (the only GPU hang of that boot): find why before shipping it.
  Again 2026-12-02 (`tools/headset-dev/browser-angle.patch`, docs/steam-gpu.md "The browser process on ANGLE,
  again"): the page 18-20 -> 35-55 fps, colours right; but hover latency 30 -> 160-280 ms (the GPU has ~2 ms a frame
  left for Steam, so every stage queues) and GPU page faults at one fixed address in several processes' contexts,
  then vrcompositor crashes in the Adreno driver. Needs: the faults' cause, and GPU freed for Steam (below).
- User's goal (2026-12-02): Steam's UI twice as fast and as instant as possible, no visual concession (MSAA may go),
  everything at ~72 fps. The GPU is the limit: dashboard shown and still, vrcompositor 7.35 ms a frame, Monado 2.6
  ms a vsync, ~28 % left for Steam's pages (docs/performance.md, 2026-12-03: what each draw costs; not storing the
  eyes' depth gained nothing, and 2.19 does not draw more than 2.17 did). Only 12-15 page frames a second reach
  the overlay (docs/performance.md, 2026-12-03 morning: a Chromium trace over CDP): each frame waits for the GPU
  process's readback, then for the browser's OnPaint (44-46 ms since its swizzle is gone); a page change reaches
  vrclient's upload ~125 ms later (median). Leads, measured there: vrclient's writes into its lazy upload
  ring in the browser (~21 % of OnPaint in kgsl-lazy faults: IOMMU remap and zap per 64 KiB); the 1920x1080 RGBA8
  pass of each page frame in the GPU process (~10 % of its pixels, its image read by nothing in the next frames'
  GPU work: find its consumer); the top bar's blur(100px) backdrop (2.1 of the 14-16 ms a page frame takes alone on
  the GPU; no MSAA there to drop).
- After a real Steam Link VR stream: count `No GPU timing Vulkan device` in
  `~/.local/share/Steam/logs/vrclient_vrlink.txt` (count only: that log holds the connection ID). The simulator makes
  3 errors per submit there, ~20 % of its vrlink's CPU (docs/performance.md, "the stream's vrlink process"). If the
  real vrlink does too, find what vrclient wants for its GPU timing.
- Clicks in Steam's VR UI (user, 2026-12-04: changing tabs or opening the quick menu is too slow; docs/performance.md,
  2026-12-05): the renderer's main thread spends 1.5-2.3 s of CPU a navigation, mostly Valve's JS. Leads left:
  - Valve's 70 `:root:has(...)` accent rules cost ~30 % of the style time of a click. Rewriting them in the page works
    but copies sp.css's 21.5k rules per window (+5-9 MB each). Rewrite sp.css once where Steam's browser reads it
    (the preload Steam already loads, src/memtrim), and keep the `data-q1hN` attributes from SharedJSContext, which
    opens every Steam window (set them before a new window first paints, or its accent colours show wrong).
  - Steam's own "Low Performance Mode" and "Reduce motion" settings cut work but change the look: the user's call.
- SteamVR's render resolution, done 2026-12-03 (docs/frame-mode.md): the user to check that SteamVR's video settings
  and Steam's Performance tab no longer offer a custom resolution, and that games look as sharp as before.

## Passthrough

- Turning the room view on (2026-11-17, with the layer's pipeline memo: no freeze any more): a first fade, then a
  black flash and a second fade, then fine (user). Find what restarts it (vrcompositor's roomview log, q1-ptprovider).
- Passthrough sometimes goes black and comes back with its fade-in, as if turned off and on at once (user,
  2026-11-10, with desktop mode and a stream open: the CPU was saturated). q1-ptprovider logged no disable and
  vrcompositor no roomview restart then: catch it with `PT_DUMP=1` (record states once a second) while it happens.
- Depth artifacts left at object edges (user, worn, 2026-12-01, after the confirmed measurements): the grid is
  64 x 48 (~2.2 degrees a cell) and the mesh 3.75 degrees, so an edge is a ramp a few degrees wide; a finer mesh
  showed more noise. Edges need their own handling (snap the mesh across a depth step instead of blending it).
- The top cameras' part of each eye's picture is still mapped at 3 m (near objects up there a few degrees off,
  doubled in the bottom/top blend band): the nose side's lattice through the depth would fix it.
- q1-ptprovider takes 32-33 % of a core while passthrough shows (2026-12-01, with the nose side; 20-21 % before):
  the composite is ~2 ms an eye a camera frame plus ~1.5 ms for the nose side.
- The camera test in SteamVR's camera settings works (the four cameras, docs/passthrough.md "The camera test") but
  the whole dashboard panel lags while it runs (user, 2026-11-17), with no CPU saturation: the dashboard redraws the
  panel for each test picture (ten a second); find what makes that redraw slow here.
- Camera power-up race at some boots (trackingservice "Timeout: (power: SLEEP) => (power: STANDBY)", 3DoF
  only), and udev helpers hanging ~3 min at the same boots (2026-11-08: `libinput-device-group` on event0 and
  `scsi_id` on sdd/sde, killed after 2 min 59 s): q1-hangwatch starts at sysinit now and logs D-state threads with
  their kernel stacks to the kernel log (pstore); read it at the next such boot.

## Boundary and room setup

- `ComputeInverseDistortion` returns identity while direct scanout distorts.
- Pairing Quest controllers from Steam's UI (`syncboss_input_pair`: never without the user's explicit go).
  docs/controller-pairing.md; user, 2026-11-17, with q1-pairing and the driver installed: the page still shows the
  Steam Frame's controllers and no Touch controller (nothing to identify or forget), though it sees two connected;
  and it stops searching once two are connected (the user wants more than two later). Real pairing call not wired.
- SteamVR's playspace setup (user, 2026-11-12): the controllers' models are wrong there (seen before elsewhere too: a
  dark disc where the ring should be), and it runs poorly.

## Steam settings and Steam

- VR keyboard in Steam's own pages (issue #6, fixed 2026-12-05 in q1-steamui-patch, docs/frame-features.md):
  to check worn: type in the library's search field and in another Steam text field; then answer the issue.
- Steam's first-run setup of the Frame (installer/README.md, third run): runs on the development headset with the
  factory-image file; to see on a fresh install: Steam's own update during the setup, the reboot (a flashed install
  restarts into SteamOS), then the login. (The Wi-Fi password: in Steam's Internet settings, Connect on a protected
  network opens "Enter password for ..." with the field focused and SteamVR's keyboard shown, 2026-11-29.)
- Frame mode (docs/frame-mode.md, 2026-11-16: device type 5001): the user to check that the library shows the Frame's
  compatibility ratings and that nothing else in Steam broke (its settings' System and update pages, the startup
  movie).
- The stream layer's variant D (wide views read from the NV12 frame, only the insets copied: -0.5..1.3 ms of GPU,
  streambench) was installed 2026-11-16 and the headset stopped answering minutes later (ping only, rebooted; no
  pstore record): not committed. Retry with the hang watch on (journal kept) before keeping it.

## Power

- The sleep animation shows inside the dashboard panel instead of full screen.
- Real sleep (suspend to RAM, `/etc/quest1-sleep` deep, opt-in): on resume Meta's tracking is lost, no sound,
  the proximity sensor wakes the headset while worn, the fan and power LED stay on.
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
  starts Android. To check with the user there (it stays off or in charger mode): Steam's shut down unplugged (should
  power off), then plugged (charger mode); see "Charging while off".
- Charging while off (user, 2026-11-16): plugged in while off, the headset boots into a charging-only mode (the
  bootloader starts the boot image in charger mode: `androidboot.mode=charger` on the command line, Meta's OS then
  shows its battery screen and charges). Once SteamOS is flashed, that boot would start the whole of SteamOS. The
  initramfs has to see charger mode and do what Meta's OS does instead, ideally with Meta's own charger from the
  stock image (its charger binary / healthd, screen off or the battery animation, power button to boot), rather than
  our own.

## System

- Memory, what is left after 2026-12-01 (docs/performance.md, the 2026-12-01 sections): vrclient's 256 MB upload ring
  in Steam's browser process keeps ~59 MB resident since 2026-12-05 (was ~112). Steam's UI renderer holds ~100 MB of
  live JavaScript heap (a forced GC gave 13-20 MB back): not garbage.
- A GPU page fault in a Steam process at each SteamVR stop (`GPU PAGE FAULT: addr = 5CF978A00 ... steamwebhelper`, read
  translation fault, 3-8 lines ~4 s after `quest1-frame stop`). It happened on both kernels of 2026-12-05. The address is
  in no live buffer by then: a read of something freed in the teardown (vrclient's import of a vrcompositor texture?).
  It caused no visible harm.
  (The warp's output sets went from 4 to 3 on 2026-12-04, docs/performance.md.)
- Updates (user, 2026-11-17): Steam's client updates itself (kept on); SteamOS and SteamVR are never updated by the
  headset, only by this project when the user asks (a manual update of ours). The app's own update system must never
  delete the user's data on the headset. SteamOS and SteamVR updates must keep working without undoing our changes.
- Code layout (user, 2026-11-17): split the long sources into small modules that are easy to read and work in.
  Done (2026-11-17, the same binary byte for byte: `tools/same-binary.sh`, the layer being one translation unit):
  `quest1_scanout.c` (2088 lines), `quest1_compat.c` (3272), `quest1_modifier.c` (1939) and `quest1_display.c`
  (1803), each now a short file and parts of 50-600 lines named after it. Next: `quest1_wsi_x11.c` (1357, a unit of
  its own), the driver (`driver_quest1.cpp`, `controllers.cpp`) and Monado's `comp_window_mdp.c`: separate units or
  C++, so check those with a build and a run in the headset instead.
- Slim the install: drop what this headset never uses (other controllers' render models, etc.).
- The telemetry HAL's loop (docs/performance.md, 2026-11-11 heat): once an event cannot go to ovrstub's
  TelemetryService it retries with no pause (a core at 100 %, ~50000 log lines/s, fakelogd at 90 %). Stopping the HAL
  froze the tracking: make the stand-in accept the events, or find what it fails on.
  Status 2026-11-16: not looping now (HAL at 0 % since boot); ovrstub already accepts the oneway code 1 (528 bytes) it
  gets and frees the buffer, so the failing send is not a refusal. Suspect: ovrstub down or restarted while the HAL
  holds its TelemetryService handle (dead object, never fetched again). Next: restart ovrstub on a test boot and
  watch the HAL; if it loops, make the HAL unit `PartOf=android-ovrstub.service` (restart together, tracking waits).
- Storage hang: twice on 2026-11-12 (and earlier) the headset stopped answering (ping fine, sshd's banner timing out,
  a build or a test running); only a reboot helped, and the journal is not kept. Keep the journal (or pstore), then
  read q1-hangwatch's D-state stacks.
- A GPU page fault in a steamwebhelper (2026-11-12 20:28, during a stream) took vrcompositor's device with it
  (`vkQueueSubmit` -4): SteamVR restarted by itself. Again at 21:48, same fault address: the layer's "q1 display
  done" thread spun at 93 % in its fence wait for 5 s, then VK_ERROR_DEVICE_LOST and vrcompositor aborted.

## Hardware

- Heat after hours of use: read the thermal zones after a long session (stream, games) and check whether the
  kernel's thermal mitigation throttles the CPU/GPU meanwhile (the fan and the CPU clocks follow the temperature now,
  docs/performance.md).
- Bluetooth works (user, 2026-11-12): more tests and polish: keyboard/mouse, audio (A2DP), Steam's and Plasma's
  Bluetooth settings, what Plasma's toggle does to the chip's power, a faster patch download (~11 s), the UART's
  power cost (in-band sleep).
- Power LED colour controlled by the user (low priority).
- USB OTG: keyboards, storage and other devices on the headset's port (low priority).

## Steam Frame features

- Steam's quick menu (docs/frame-features.md): the Performance tab and the time zone setting show (user, 2026-11-17).
  Left: check worn the manual GPU clock and the performance overlay's levels (`q1-perfhud`); a frame rate limiter
  (needs gamescope's atoms outside VR; in VR the Playtime profile, not set).
- Our own tab in Steam's quick menu for headset-specific settings (docs/steam-quick-menu.md, researched 2026-12-02,
  not prototyped): probe the QAM component through CDP on SharedJSContext (this Steam builds the tab list inside a plain
  function, not in the memo Decky patches), then a throwaway tab, then the injector service `q1qamd` + local HTTP
  service, and a `device/` script that creates `.cef-enable-remote-debugging` (today only a test leftover).

## Later

- Light overclocks within what other MSM8998 devices run stable (GPU, CPU), watching temperatures.
- x86 games (FEX, Proton): very low priority. Ruby / RPG Maker games (mkxp, OneShot) close at once on ARM64 Proton
  (the Steam Frame too): github.com/URFAVF3MBOY/quest2-steamos (code reuse allowed, credit it) puts the 17 bytes of
  x86 `_isatty` code Ruby looks for back into Proton's `ucrtbase.dll` on a game's first start (its docs/PROTON.md).
- Other controllers: Windows Mixed Reality, Quest 2 (github.com/Juspertinry/q2ctrl-module).
- Quest 3 controllers (Touch Plus): github.com/Noculus-VR/TouchPlus-on-Quest-1 (user, 2026-11-13) pairs them with the
  Quest 1 by patching `libsyncboss.so` (no MCU or firmware change). Not finished: wait until it is, then see what our
  stack (q1trackd, libossdk) needs.
- The installer app (app/, installer/); later a Linux version that builds the image on the PC.
  - 2026-11-21, first full install by someone else, following AGENTS.md section 5: every build step and the flash
    went through, SteamOS booted, but `holo-android-blobs` failed (no `/system` mount point), so Monado and SteamVR
    never started. Fixed with the other things only the development headset had (`/vendor`, Meta's tracking by
    default, `libxcomposite` in the build deps). A second run got Monado, SteamVR and Steam up; then q1trackd
    (libm), q1handsd (VrDriver.apk) and Steam offline (`-skipinitialbootstrap`) were fixed: installer/README.md,
    "To check on the headset". To see on a fresh install: tracking, controllers, the Frame setup connecting the
    Wi-Fi with no network at first (the factory-image file, 2026-11-29), Steam's login, quest1-vrsession's "HMD not found". (`-skipinitialbootstrap` on the development headset,
    2026-11-29: Steam starts as before and its background loop still checks Valve's CDN for client updates.)
  - The `prebuilt` branch the installer downloads our binaries from (installer/sources.json): built and committed
    locally on 2026-11-29 (tools/publish-prebuilt.sh), to be pushed by the user (`git push --force <remote>
    prebuilt`); until then the installer's default path fails. Then: a whole install from the defaults.
- While the headset's install system (the small Linux that builds the image on the headset) is building, the
  power LED blinks white <-> purple.
- Dual boot with a boot selector in the headset (very low priority).
- Valve's Steam Frame kernel (7.2) instead of Meta's 4.4, once the port is stable (user, 2026-11-18). Context:
  github.com/nicolas-riera/Quest1-SteamOS/issues/5, the overpressure organization (SteamOS on the PICO 4,
  github.com/overpressure) invites the Quest 1 as `overpressure/monterey` once it is stable. Their kernel tree
  (overpressure/linux, one branch per layer and headset) is the base; the first and biggest piece is Qualcomm's KGSL
  (GPL, in Meta's Quest kernel source, newer versions still carry the 5xx code) as a module, so the Quest's own
  Vulkan driver keeps running through libhybris (Turnip has no 5xx support). Needs GPU clock and bandwidth voting,
  buffer sharing with the display and preemption right. Their repositories (phoenix, packages, headset-template) may
  be reused for Steam Frame mode, room view, Steam Link, FEX/Proton/Lepton.

## Hand tracking (docs/hand-tracking.md)
Resumed on 2026-12-04 (section 13). Open:
- **Worn checks of section 13** (nobody wore it): the little finger bends (q1handsd's `bends` lines in
  `journalctl -u android-q1handsd`: the pinky number must move with the finger); a game's controller or held object
  sits in the hand, for both hands; the laser starts at the hand and points where the hand aims (it was placed
  through the Touch model's tip before: if it now points too high, the shoulder pivot of section 11 goes back up);
  rotation lag of the wrist; the quick menu's "Hand tracking" button with the automatic switch off.
- **Worn checks of section 14**: the hand stays put while the head turns (and the driver's "link ... spread" lines
  stay near 0); dark hands; hands only in SteamVR's dashboard and home, the button alone in apps; a double pinch on
  Menu/Oculus (send the "system pinch" lines of vrserver.txt if it fails); the manual switch.
- **Hands to the PC over Steam Link VR**: the arm64 vrlink client has no hand path (section 14); the PC's
  `SVLHandTrackingDriver` is fed by a message of Valve's Android client: reverse it (driver_vrlink.dll, the Android
  Steam Link APK) and send it from src/v4l2shim/quest1_vrlink.c.
- Skeletal Input read back by an application: `tools/headset-dev/skelcheck.cpp` got no active action while
  vrlink.client was the scene app; run it with no scene app (or find what SteamVR wants from an overlay app).
- **The switch** (section 12, checked only with the controllers on the desk): worn, no back and forth with a
  controller held still; back to the controllers on a press, a touch or a pick-up (q1handsd logs a sleeping
  controller's bits and motion in hands mode: do presses and motion show at all?); the hands taken once both
  controllers are down; no retry after a failed try until a controller moves.
- **To check worn** (section 11, never seen by the user since): the hands' frame rate with the GPU drawing, the
  floating button's height, the Oculus mark's shape, a double pinch on Menu/Oculus, no vibration.
- q1-handviz's remaining cost is per picture, on SteamVR's side (vrclient's copy and messages to vrcompositor, the
  layer's timeline threads): ~2 ms of CPU a picture (2026-12-02). Real hands give ~30 samples a second each; a still
  hand is not redrawn.
- Lower latency still: trackingservice's "future" hand poses (section 13) or a higher hand tracking frequency
  (`com.oculus.handtracking.frequency`, "sethandtrackingfrequency" in Meta's runtime): layout and control unknown.
- Test Controller (SteamVR settings) with hands: opening the controller drop-down crashed vrcompositor (2026-12-01,
  "Fatal: VkResult UNKNOWN_ERROR", vulkanrenderer.cpp:3719, right after CHmdWindowVulkanWSI::CreateHMDWindow with
  eHMDWindow=1: a second HMD window; the failing call builds a pipeline). Reproduce it, then find what the layer does
  with that second window.
- Optional (user): "multimodal" toggle (Quest 1's cameras cannot track both: docs/hand-tracking.md section 2), the
  Quest 2's hand tracking model; the vrlink hand path (controller inputs only today).
