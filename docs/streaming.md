# Streaming survey (2D Remote Play, PC VR, PC overlays)

Status 2026-11-06: feasibility survey with read-only probes. Nothing here was made to work. The "Frame" parts come from files on the headset
(`docs/steamframe-stack.md` has the long version). Tags: [H] measured or read, [M] likely, [L] guess.

## What the headset has

- Video block (probed): `/dev/video32` = `msm_vdec_8974`, `/dev/video33` = `msm_venc_8974` (downstream msm_vidc on `cc00000.qcom,vidc`, multiplanar M2M).
  [H] Decoder OUTPUT formats: H264, MVC, **HEVC**, HEVC hybrid, VP8, VP9, MPEG-2/4, H263, VC-1, DivX. CAPTURE: NV12, NV12 UBWC (Q128), TP10 UBWC.
  Frame sizes 16x16 to 5760x5760. Encoder CAPTURE: H264, HEVC, VP8.
- [H] **Hardware decode works** (2026-11-07, `src/vdectest`): 1920x1080 H.264 and HEVC decode **bit-exact** against ffmpeg's software decode
  (300/300 frames each, linear NV12 in both primary and split mode). UBWC output flat out: 127 fps H.264, 104 fps HEVC. Fed as a live
  60 fps stream: **9.2 ms (H.264) / 10.8 ms (HEVC)** from QBUF to the decoded frame, 28-31 ms for the first one. What msm_vidc wants
  (USERPTR + ION, one access unit per buffer, the reconfiguration order, the coded size on CAPTURE) is in the header of `src/vdectest/vdectest.c`.
  Two traps: a capture STREAMOFF while the firmware holds buffers kills the firmware (Err_Fatal, SYS_ERROR; the driver recovers on the
  next open), and split mode scales its linear output to the CAPTURE size (1920x1080 squeezes H.264's 1088 decoded lines).
- [H] No `/dev/video-dec0` (the Frame's `steam-video-codec-setup.service` makes it and `/dev/video-enc0` from `vrdevice_path`; it does not exist here).
  `/dev/video-enc0` is a udev link to `video33` since 2026-11-09 (section 0); before, Steam logged
  `CGameStreamVideoStageV4L2::BInitEncoder: Failed to open device: /dev/video-enc0` and encoded with x264.
- [H] ffmpeg's `h264_v4l2m2m` / `hevc_v4l2m2m` decoders work on venus through `libquest1_v4l2.so` since 2026-11-10
  (`q1-hwdec ffmpeg -c:v h264_v4l2m2m ...`, section 0, "The decoder"). Without the library they fail (`Could not find a valid
  device`): msm_vidc is not the mainline API. libavcodec probes every `/dev/video*`, including the msm camera nodes (QUERYCAP on
  them logs harmless kernel WARNINGs `Bad caps for driver`, v4l2-ioctl.c:1039). GStreamer has no `v4l2*dec` elements (only
  src/sink/convert).
- [H] Software decode is fine for flat streams: 1280x720 HEVC and H.264 each decode at about 100 fps (ffmpeg libavcodec, `-f null`).
  1080p60 H.264 should be OK; 4K or 120 fps is not.
- [H] Network: wlan0 5 GHz VHT 80 MHz NSS2, -43 dBm, link rate up to 866 Mbit/s (tx). Bandwidth is not the limit.
- [H] Steam (arm64) has `streaming_client` 2.17.10, which runs as an OpenVR overlay inside SteamVR (`vrclient type=VRApplication_Overlay`, `--openvr`).
- [H] Vulkan on the headset: streaming_client reports `VK_KHR_external_memory_fd`, `external_semaphore_fd` and `timeline_semaphore: TRUE`, but
  `vkGetPhysicalDeviceFormatProperties2 returned zero modifiers ... Supports dmabuf formats + modifiers? - No!`.

## 0. Remote Play from the headset (spectator) and the hardware encoder

2026-11-09: a Remote Play stream from the headset to the PC shows the VR view, as on the Frame (q1apps + Monado,
docs/desktop.md "Remote Play spectator"). It ran at about 5 fps: Steam encoded with libx264 (4 threads, ~1.7
cores, "encode 54-58 ms" in its "Slow framerate" log) on top of its "Desktop OpenGL NV12" capture on llvmpipe
("capture 25-30 ms"). The encoder now runs on venus.

Steam's encoder (steamui.so, read from its disassembly): `CGameStreamVideoStageV4L2` opens `/dev/video-enc0`
(the Frame's node name) and uses the mainline stateful encoder API with MMAP buffers on both queues; without the
node it falls back to x264. The downstream msm_vidc wants something else in a dozen places, so
`src/v4l2shim/quest1_v4l2.c` (libquest1_v4l2.so, preloaded by steam-q1; udev links `/dev/video-enc0` to
`video33`) translates. Its header lists each difference; the main ones:
- ION-backed USERPTR buffers, each registered with the firmware (`VIDIOC_PREPARE_BUF`) right after REQBUFS.
  Without that, the session's START killed the firmware (`Err_Fatal venus_venc_host_driver.c:1754`) whatever the
  controls. Found by running Android's own encoder (the vendor libOmxVenc, through libhybris: `omxprobe.c`) with
  the firmware log on (`fw_level` 0x3f) and comparing: its log shows the bitstream buffers' `BufferChk` before
  LOAD_RESOURCES, ours did not.
- NV12's UV plane: venus reads it at stride x height aligned to 32 (736 lines for 720), Steam writes it right
  under 720 lines. At 1280x720 that offset is a whole number of pages, so Steam's mapping of each buffer is two
  mappings of the ION buffer and its UV rows land where venus reads them (no copy).
- `bytesperline` filled in (msm_vidc leaves 0, and Steam copies rows with it), the CAPTURE format sent before
  the OUTPUT one, controls mapped (GOP, keyframe request, HEVC profile/level), the sequence headers in every IDR
  from the firmware (msm_vidc's header mode 2), H.264 picture order count type 2 (no reordering).

Measured with `src/v4l2shim/venctest.c` (Steam's exact call sequence, 1280x720 at 60 fps, 20 Mbit/s): H.264 12 ms
from QBUF to bitstream, HEVC 9 ms; both decode cleanly in ffmpeg with the right colours. In a real stream (2026-11-09) Steam logs
"Created encoder V4L2 for codec 5" and "Capture method set to Desktop OpenGL NV12 + V4L2 HEVC": encode 8 ms a
frame instead of x264's 55. It still lags (user): its "Slow framerate" lines blame the capture, ~20 ms a frame,
with Steam at ~250 % CPU (its GL capture of Xvfb and NV12 conversion run on llvmpipe).

2026-12-04, the spectator in Frame mode (docs/desktop.md): Steam's "Slow framerate" lines blamed the encoder, 17 ms a
frame. The shim now opens each encoder session as a live stream, as the decoder's low latency does: realtime
priority, an operating rate of 90 and the turbo perf level (`set_out_fmt`). `venctest` on the same boot (HEVC
1280x720, 15 Mbit/s, SteamVR running), three runs each, interleaved: 10.4 -> 9.0 ms from QBUF to bitstream on average
(10.97/9.84/10.38 against 8.76/9.35/8.79). The same session also stopped Steam's own OpenGL draws on the VR view (220 ->
41 % CPU for Steam, docs/desktop.md "Remote Play spectator").

### The capture: Steam's PipeWire path, fed by q1screencast (2026-11-10)

Steam's desktop capture (`CDesktopCaptureComposite` in steamui.so) holds three captures and tries them in this
order: PipeWire (`CDesktopCapturePipeWire`), OpenGL (`CDesktopCaptureX11GL`, "Desktop OpenGL NV12") and plain X11
(`CDesktopCaptureX11`, XShmGetImage, "Desktop X11 RGB"). The PipeWire one is only on with the `-pipewire` command
line option (also `-pipewire-dmabuf`, `-pipewire-fresh-start`, `-pipewire-record-deck-ui`). Outside gamescope
(`Plat_IsGamescope`) it asks the ScreenCast portal for persistent permission once at start ("Finished obtaining
persistent permissions, exiting PipeWire until streaming or recording"), keeps the restore token
(`DesktopCaptureRestoreToken`) and opens a portal session for each stream. Under gamescope it reads the "gamescope"
node instead. It takes NV12 or RGB, as MemFd/MemPtr or dmabuf ("Desktop PipeWire NV12", "... NV12 DMABUF",
"... RGB DMABUF"); without a DRM render node GBM is off ("Couldn't find any DRM devices"), so SHM only here.

The headset's portal (xdg-desktop-portal 1.20, gtk backend) has no ScreenCast, so before this Steam fell back to
OpenGL. `src/q1screencast` is that backend: `org.freedesktop.impl.portal.ScreenCast` as
`org.freedesktop.impl.portal.desktop.quest1` (D-Bus activated user unit `q1screencast.service`;
`/etc/xdg-desktop-portal/portals.conf` routes only ScreenCast to it, the rest stays on gtk; a `*` there woke the KDE
backend, which never ran before). Each started session gets a PipeWire video source node; no dialog; Flatpak apps
(non-empty app id) are refused. Frames:
- While the VR view is streamed: Monado makes NV12 on the GPU and q1screencast copies it as it is (2 ms a frame)
  from its double buffer `/dev/shm/quest1-spectator` ("QPS2" header), each frame once the header's `seq` says it is
  complete. No X server in the path, nothing tears. After 0.5 s without a new one (headset off, Monado renders
  nothing) it reads the X screen again, where q1apps' cover is dark blue for the whole session, as the Frame's
  stream shows then. q1apps no longer paints the VR view on the cover (36 XShmPutImage of 3.7 MB a second saved).
- Otherwise (Steam's own screen): XShmGetImage of the root, 3.7-7.5 ms a frame, when the screen changed (XDamage on
  the root) or the pointer moved. Xlib queues the events read along with a reply (XQueryPointer), so they are
  drained on every tick: waiting on the socket alone missed them and gave 1 frame a second. Steam asks cursor mode
  "hidden" and draws the X cursor itself (rpspectator hides it while spectating).
- Tried and dropped: reading Xvfb's framebuffer file (`-fbdir /run/xvfb`, the XWD image Xvfb draws into) saved the
  3.7 ms but tore in the stream (user) whenever the screen was drawn during the read.
- The X screen is converted to NV12 with NEON: 3.4 ms on a big core, 7.1 ms on a little one, at 1280x720; memory bound (a 1.4 MB
  memcpy alone takes 0.6 ms on a big core). Steam's NV12 format asks for **BT.709 full range** (`pw-cli
  enum-params <steam node> EnumFormat`: colorMatrix 3 = BT709, colorRange 1 = 0-255). BT.601 limited range looked
  washed out on the PC, and declaring BT.601 in our format made the NV12 formats not match, so Steam took BGRx
  (colours right, Steam converting, less smooth).
- At most 60 frames a second, one a second when nothing changes.

Result in a real stream: "Capture method set to Desktop PipeWire NV12 + V4L2 HEVC", capture 3-4.5 ms a frame
(was 20-80), Steam ~100 % CPU (was ~250 %). "Smoother, not smooth enough" (user). The next limits measured then:
- The VR view itself: Monado's spectator copy ran at 16-21 frames/s, 27-37 ms a copy: its host buffer was in the
  Adreno blob's HOST_CACHED|HOST_COHERENT memory type, which is write-combined in fact (CPU reads ~220 MB/s, see
  docs/performance.md). It now takes the cached non-coherent type (~4 GB/s) and invalidates before each read
  (comp_window_mdp.c, `spect_init`/`spect_thread`): 4-7 ms a copy. It then ran at 24 a second: the 1/30 s period is
  checked once a vsync, and at 72 Hz that takes three (41.7 ms); now every second vsync, 36 a second.
  `5 * U_TIME_1S_IN_NS` also overflowed an int there (the idle timeout was 0.7 s, the log every 1.4 s).
- Encode 14-16 ms a frame in the stream (8 ms measured earlier with a quieter headset).

Then (2026-11-10) the VR view's NV12 is made on the GPU: one compute pass in Monado (`quest1_spect_spv.h`: crop,
bilinear scale and BT.709 full range in one go, 4x2 pixels an invocation) into a device buffer, a buffer copy into
cached host memory (the blob offers no cached type for storage buffers: written straight, the thread's read took
10.5 ms), then the thread's 1.4 MB memcpy into the file: **1.6 ms a frame** (was 28 ms). q1screencast copies it
(2 ms, was 11 with the conversion). Measured without the PC (a q1screencast session over busctl and a PipeWire
consumer, the spectator trigger made by hand): 35.5 frames a second, the most every second vsync gives; the user
asks for 30 steady, no more, for the spectator (more is for the VR/2D streaming later).

Layers per frame now, VR view to encoder: GPU pass + buffer copy (Monado), memcpy into `/dev/shm/quest1-spectator`,
memcpy into a PipeWire buffer (q1screencast), Steam's copy into the V4L2 buffer, venus. (Since 2026-12-24 the GPU pass draws into the V4L2
buffer itself: "The spectator's picture drawn into the encoder's memory", at the end.)

### The encoder's frame rate: 60 at most (2026-11-10)

Steam feeds the encoder far more frames than the picture has: the PC asks for its monitor's rate (165 Hz) and
Steam's limiter only steps the target down, by whole divisors, when a stage is slow (126 fps on average in one
session, 55 <-> 82 fps back and forth in another). Each frame costs two 1.4 MB copies and an encode.
`quest1_v4l2` now gives the bitstreams out no closer than 1/60 s (`ENC_MIN_PERIOD_NS`): the encode stage then takes
that long and Steam feeds it at that rate, with no delay added when the frames come slower. Measured live in a
720p HEVC session with the PC (the delay set from a file, 20 s each): Steam's process 56 % of a core with no cap
(about 100-110 frames a second, from venus's interrupt count), 44 % at 60, 35 % at about 55 (every bitstream held
14 ms), 32 % at about 40 (held 20 ms). Steam logs "Slow framerate ... (encode)" once a second and does nothing else:
"V4L2: Hardware encoding is too slow, disabling" did not come in 6 minutes of it. The user found the picture on the
PC as good at 60. The encode is so not the main cost of the stream: the capture and Steam's composition are the rest.

### The PC's picture turned green: Steam gave the hardware encoder up (2026-12-22)

The user filmed through the spectator stream, with Chromium and other apps open: the PC's picture turned plain dark green,
in two sessions, after 2 to 7 minutes. Steam's log: `V4L2: Hardware encoding is too slow, disabling`, for HEVC, then for
H.264, then `Created encoder X264`. What `steamui.so` does: it times each encode (its copy, the wait and the dequeue)
against 30 ms; a late one adds 5 to a counter, one in time takes 1 off, and at 500 the encoder is dropped for the stream.
More than one late encode in six is enough. With the CPU full they took 16 to 57 ms. x264 then took 150 to 330 ms on the
same CPU, and encoded Steam's own picture, which is empty here (Monado's frames go into venus's buffers): the green.

`quest1_v4l2` now stands in front of the clock Steam reads (`Plat_RelativeTicks`): the one reading after a bitstream is at
most 25 ms after the encode's start (`quest1_encode_clock.h`, `test_encode_clock.c`). It also waits up to 3 s for a
bitstream where Steam gives up after 100 ms, which drops the encoder at once. Steam's own limiter still sees the late
frames and lowers the rate. Measured with `venctest -S` (Steam's rule on Steam's clock, the real encoder, 14 busy threads):
before, 145 encodes late of 150 and the encoder dropped at frame 104; now none late. Not seen yet: a stream to the PC under
that load.

### The decoder: FFmpeg's v4l2m2m decoders on venus (2026-11-10)

`src/v4l2shim/quest1_vdec.c`, in the same `libquest1_v4l2.so` behind the same hooks (ioctl, mmap, close), is the
mainline stateful decoder API on `/dev/video32` as libavcodec's `*_v4l2m2m` decoders use it; its header lists what
libavcodec does and what msm_vidc wants instead. `q1-hwdec <program> ...` preloads the library (Steam already has
it). In short:
- MMAP buffers are ION buffers given to the driver as USERPTR, **cached** ones (the driver cleans and invalidates
  the caches itself; frames read from uncached ION memory were what made vdectest's linear runs slow).
- The firmware's "insufficient" event at the first sequence header (it then waits) is the driver's whole
  reconfiguration, done inside the library with the client's buffers: flush, flush-done, every buffer back,
  STREAMOFF, REQBUFS 0, S_FMT, REQBUFS, QBUF, STREAMON. The client only sees a SOURCE_CHANGE that changes nothing.
  Another size than the one announced is a real SOURCE_CHANGE (flushed here, the client's STREAMOFF/REQBUFS/STREAMON
  do the rest).
- The frame is venus's own layout with no copy: G_FMT says height = scanlines (so the client puts the UV plane at
  stride * scanlines, where venus writes it) and G_SELECTION says the picture (1920x1080 in 1920x1088).
- Packet buffers: the driver wants 12 MB each whatever the stream (and libavcodec asks for 16): limited with the
  driver's BUFFER_SIZE_LIMIT control to half a raw frame (1.5 MB at 1080p). 20 frame buffers of 3 MB at 1080p.
- DECODER_CMD STOP is an empty packet with the EOS flag; the frame buffer with the EOS flag is the LAST one.

Measured (ffmpeg 8, `-c:v h264_v4l2m2m` against `-c:v h264`, the md5 of every frame as NV12): **bit-exact** for
1920x1080 H.264 (no B-frames), 1920x1080 HEVC, 1280x720 H.264 with B-frames and 854x480 H.264 (stride 896, picture
854 in 864). 300 frames of 1080p: H.264 0.9 s of CPU against 3.75 s in software, HEVC 0.8 s against 5.9 s; flat
out about 150 frames a second (2.07 s with the start), with SteamVR and the dashboard running. Stopped early,
killed (`kill -9`: the driver logs "Failed to move from state" and recovers), two decodes at once: all fine, and
the next decode is bit-exact. VLC 3 (its own libavcodec 58) decodes with `q1-hwdec vlc
--avcodec-codec=h264_v4l2m2m` (that option names one decoder: HEVC stays in software with it).

Limits: a size change in the middle of a stream hangs **ffmpeg itself** (libavcodec waits for every frame it gave
out before it frees the capture buffers, and ffmpeg's filter thread keeps one; the library has flushed and sent
SOURCE_CHANGE by then). A client that waits for SOURCE_CHANGE before it sets CAPTURE up (the mainline order) gets
nothing: the driver starts the firmware session only when both queues stream. 8-bit only (NV12). No dma-buf
export yet (Steam's stream client takes its CAPTURE buffers as dma-buf fds, section 1).

Nothing picks these decoders by itself: libavcodec's default for H.264 is its software decoder, and it has no
fallback from one decoder to another, so making the hardware one the default for every program would break
10-bit and other streams venus refuses. Chromium (Arch build) decodes with VA-API only.

VLC is the exception (user, 2026-11-10: hardware with a software fallback): its launcher is `q1-vlc`
(`/usr/local/share/applications/vlc.desktop`), which looks at the file VLC is opened with (ffprobe) and adds
`--avcodec-codec=h264_v4l2m2m` or `hevc_v4l2m2m` and the library when the video is 8-bit progressive H.264 or
HEVC up to 4096x2304, and starts plain VLC otherwise. Checked: 8-bit H.264 (a `file://` URL with spaces) and HEVC
on venus, 10-bit H.264 and VP9 in software (VP9 hung on venus until 2026-12-22, docs/desktop.md). The choice is made once, at the start: another codec opened later in
the same VLC plays in software (VLC ignores the name then), but a 10-bit stream of the same codec would not play.

VLC again (2026-12-05, user: hardware decoding in VLC "worked very badly"). Three causes, measured on the user's
files (Bad Apple, 480x360 H.264; a 300x270 H.264 clip; a 1920x1080 60 fps HEVC screen recording):
- **No picture**: VLC said "buffer deadlock prevented" and showed nothing, though venus decoded every frame. VLC's
  libavcodec is 58 (FFmpeg 4.4), whose v4l2m2m decoders carry a packet's pts through the driver converted with the
  context's `pkt_timebase` (else `time_base`). VLC sets neither (its timestamps are microseconds), so every frame came
  back at 0; and VLC's MP4 demuxer gives a video track without a composition offset table no pts at all, only a dts,
  which the v4l2m2m decoders do not carry. Every picture was dropped as one before the start. `quest1_vlcfix.c`
  (`libquest1_vlcfix.so`, preloaded by `q1-vlc` with the hardware decoder only) sets `pkt_timebase` to VLC's tick
  and gives a packet with no pts its dts, before each `avcodec_send_packet`. Found with a probe of VLC's
  `avcodec_send_packet` / `avcodec_receive_frame` (pts in and out).
- **VLC never exited** with `libquest1_v4l2.so` preloaded: VLC stops its D-Bus thread with `pthread_cancel` while it
  waits in `poll()`, and the library's `poll` (and `epoll_pwait`) went to the raw system call, which is not a
  cancellation point. The calls it passes on now go to libc's own (`ppoll`, `epoll_pwait`); its own waits stay raw.
- **Late frames in any decoding**: apps run on Steam's X display (Xvfb), where VLC's default OpenGL output is Mesa's
  llvmpipe on the CPU. `q1-vlc` now asks for VLC's plain X11 output (`xcb_x11`).
Measured, 12 s with VLC's window on `:1` (sound off): 1080p60 HEVC with the OpenGL output 250 % of a core and 507
late frames (software decoding: 558), with xcb_x11 and venus 57 % and none; Bad Apple 20 late frames, then none
(120 ticks of CPU in 12 s). Without a window (`--vout=dummy`), each file plays in its own length and exits: 10.7 s
for the 10.3 s clip, 14.4 s for the 13.8 s HEVC one, no picture late or dropped, HEVC 37 % of a core against more
than 100 % in software. The user watched Bad Apple with its sound in the headset: fine.

`omxprobe.c` can run the vendor decoder the same way as it did the encoder, to compare firmware logs.

### Keep one packet queue across decoder resets (2026-12-20)

The shim keeps ION packet buffers for vrlink's next decoder reset (see below). Keeping individual buffers
also kept whole queues of earlier sizes until process exit, even when none fit the new stream. The last
nonempty OUTPUT queue now replaces the cached one. On the next request the decoder reuses the matching
buffers, including the spare for EOS, and releases surplus or wrong-sized ones before allocating more.
CAPTURE and the number of packets the client can queue are unchanged.

Measured on the headset with the two shims preloaded in turn (A/B/B/A). In each process, open the decoder,
set H.264 and NV12, request eight MMAP packets, close and count the remaining dma-bufs by fd and size.
After 1080p both held 13680 KiB. Switching to 720p left 19764 vs 6084 KiB, then 540p left 27 buffers
(24372 KiB) vs 9 (4608 KiB). Explicitly releasing with REQBUFS(0) before close gave the same result.
The trade-off is a fresh allocation on returning to 1080p (6.72 and 11.60 ms vs 0.49 and 1.24 ms).

With two successive opens for the same 1920x1088 HEVC Main10 clip, the second packet request took
0.87 ms before and 0.89 ms after. All four opens returned the same 35 of 45 frames and the same sampled
NV12 checksum. An earlier run of the original shim returned no frames during memory reclaim. These are
decoder probes, with no live PC stream or measurement of playback frame rate.

### Decoded frames to the GPU with no copy: proven (2026-11-10)

The two halves of the path a video frame takes from venus to the compositor, each checked on the headset:
- **venus decodes straight into gralloc buffers** (`vdectest -g`): AHardwareBuffers from Android's libnativewindow
  through libhybris, format `Y8Cb8Cr8_420` (0x23) with the usages GPU_SAMPLED_IMAGE + VIDEO_ENCODE, which Qualcomm's
  gralloc lays out as NV12 "venus" (handle format 0x102, stride = width aligned to 128, scanlines = height aligned
  to 32, 3153920 bytes at 1920x1088: exactly the size and layout msm_vidc asks for on CAPTURE). Their ION fd (the
  native handle's first) goes to the driver as the USERPTR buffer, as Android's decoder does. 120 frames of
  1080p H.264: bit-exact against ffmpeg.
- **the Adreno blob samples such a buffer** (`vkahbtest`): imported with
  VK_ANDROID_external_memory_android_hardware_buffer as an external-format image (external format 0x1fa, no Vulkan
  format) with a sampler YCbCr conversion, read by a compute shader. Four flat colours written by the CPU come out
  exact over the whole 1920x1088 picture. The driver suggests BT.601 narrow range for the conversion whatever is in
  the buffer: the client sets the model and range of the stream (BT.709 for HD). Linear filtering is offered. The
  image is taken over with a barrier from VK_QUEUE_FAMILY_FOREIGN_EXT so its content is kept.

**At 72 frames a second next to the compositor** (2026-11-10, panels on with `QUEST1_IGNORE_PROX=1`, SteamVR with
the dashboard at 71.8 fps, `vdectest -g -R -r 72`: a live stream paced at 72 fps into gralloc buffers, 15-40 Mbit/s
test pattern, no B-frames):

| stream | decoded | latency QBUF to frame | vrcompositor meanwhile | Monado late |
|---|---|---|---|---|
| H.264 1920x1080 | 720/720, 72.0 fps | 11.5 ms | 71.9 fps, 13.5 ms a frame | 0 |
| HEVC 1920x1080 | 720/720, 72.0 fps | 8.6 ms | 71.7 fps | 0 |
| H.264 2880x1600 (both panels) | 360/360, 72.0 fps | 16.9 ms | 71.8 fps | 0 |
| HEVC 2880x1600 (both panels) | 360/360, 72.0 fps | 14.2 ms | 71.6 fps | 0 |

The test program took 13-15 % of a core (it copies each packet into the decoder's buffer; the frames are not
touched). So venus holds the VR stream at the panels' size and rate (user's requirement, 2026-11-10) while the
compositor keeps its rate; at that size the decode takes about one refresh period (13.9 ms), HEVC a little less.
Not measured yet: real game content at PC VR bitrates (50-100 Mbit/s), and the GPU pass that draws the frames.

So a stream client of ours (or a layer under Valve's) can show decoded frames with no CPU copy and no colour
conversion on the CPU: decode into AHBs, import each once, sample it in the pass that draws the overlay or the
layer. What is left is the consumer: Valve's `streaming_client` wants dma-buf import with modifiers in Vulkan
(the layer would have to turn that into AHB imports), or our own client on the same pieces.

## 1. 2D streaming (Steam Remote Play / Steam Link)

How the Frame does it: Steam client -> `streaming_client` (arm64) with V4L2 decode (`CV4L2Accel`, `/dev/video-dec%d`), output through DRM/EGL/Vulkan, an FFmpeg software
fallback, codecs H264/HEVC/AV1. In VR it is an SDL3 OpenVR overlay (a virtual screen); Big Picture's "Stream" button starts it.

Here today (from `/root/stream-crash-20261101`, `-20261102` and the live `streaming_log.txt` on the headset):
- Discovery, pairing, session start, audio (Opus) and input forwarding work; the PC encodes and sends (x264 main, 1280x800 capture, 1920x1080 overlay).
- Then the picture is **black** and the SteamVR tree can crash. Cause [H]: streaming_client's OpenGL path needs `GL_EXT_memory_object(_fd)` and
  `GL_EXT_semaphore(_fd)` to share the image with vrcompositor (`sharedresource_linux.cpp:208-224` ASSERTs) and libhybris GL does not expose them. The Vulkan path is off
  (`CVulkanAccel: Not using a Vulkan renderer`). V4L2 decode is not tried because `/dev/video-dec0` does not exist. Which decoder the headset client really picks was not captured.
- Blockers, in order: (a) sharing the image with the compositor (GL memory objects missing; Vulkan has opaque fd external memory but no dma-buf or modifiers);
  (b) the V4L2 decoder node and msm_vidc quirks; (c) the crash in the SteamVR tree.

### 2026-11-10: the client starts, on the GPU; sound and theater mode work; the picture is still black

Tested with a real stream from the PC (a 2D game, 1920x1080). How to look at it: the client writes its own log to
`/tmp/streaming_client.log` (the run before in `.log.last`), the PC's Steam logs what the client tells it in
`logs/streaming_log.txt` ("CLIENT:" lines), and the client can be started by hand with Steam's environment and its
command line (`/proc/<pid>/cmdline`, which holds the account's id: never in the repo) under gdb or strace: it goes
as far as its renderer and the shared texture without a session.

- **Why it closed at once**: SDL's OpenVR video driver makes a desktop OpenGL context through the system's EGL
  (libEGL.so.1 is linked into libSDL3: SDL's library hints do not apply), so Mesa's llvmpipe; vrclient then shares
  the overlay's texture with vrcompositor through `GL_EXT_memory_object_fd` and stops on an ASSERT
  (`sharedresource_linux.cpp:208`, SIGTRAP) when the functions are not there. The `MESA_EXTENSION_OVERRIDE` of
  steam.service hides them on purpose (the webhelper then copies through the CPU), and llvmpipe could not import the
  Adreno's memory anyway.
- **Fix** (`src/v4l2shim/quest1_streamclient.c`, `quest1_angle_egl.c`): Steam ships ANGLE next to the client (OpenGL
  ES on Vulkan), and on the Adreno's Vulkan it has `GL_EXT_memory_object_fd` and `GL_EXT_semaphore_fd`. The client
  starts itself again once with `/usr/local/lib/quest1-streamclient` first in its library path; the `libEGL.so.1`
  and `libGL.so.1` there hand everything to ANGLE, turn the desktop context into an OpenGL ES 3.1 one and add the
  three desktop-only things SDL's driver and vrclient use (`glCheckNamedFramebufferStatus`, an unsized depth
  renderbuffer, the extension functions asked through `glXGetProcAddress`). vrclient is loaded so that it sees its
  own libGL/libEGL first, so a preloaded library does not reach it: hence the library path. Result: "Created
  opengles2 renderer on openvr", "Created remote GL texture ... 1920 x 1080", "Created remote Vulkan image": the
  overlay's picture is shared with the compositor on the GPU, with no copy.
- The semaphore between Vulkan and OpenGL is refused ("Failed to get cross-process semaphore FD -1000072003",
  VK_ERROR_INVALID_EXTERNAL_HANDLE): vrclient falls back to `glFinish()`. To look at.
- Mesa's Zink (OpenGL on Vulkan) was tried first: it reaches the blob and fails to make its screen with no message
  (the driver has Vulkan 1.1.128, no `VK_KHR_imageless_framebuffer`, no `logicOp`). Not pursued.
- **Why the picture is black**: "WARNING: No supported video codec, will not stream video" in the client's log, and
  "Allowed Codecs:" empty on the PC (which then encodes x264 for nobody). This arm64 client has no software
  decoder. From its disassembly (read only): a codec is supported when (1) its DRM object has a device: libdrm's
  `drmGetDevices2` gives a device with a primary node, `open` works, `drmModeGetResources` gives at least one CRTC
  and the client finds a connector and mode on it (0x389900, 0x389690); `/dev/dri` is empty here (the Android
  kernel's display is not DRM); and (2) a V4L2 device among `/dev/video-dec%d` then `/dev/video%d` answers
  `VIDIOC_QUERYCAP` with `V4L2_CAP_VIDEO_M2M_MPLANE | V4L2_CAP_STREAMING` and lists H264 or HEVC in `VIDIOC_ENUM_FMT`
  on the OUTPUT queue (0x420350). The client never got to (2): no video device was opened.
- The sound of the stream stutters (user): not looked at yet; the client could not raise its threads' priority
  ("setpriority() failed").
- Remote Play's encoder side is not touched by any of this.

### 2026-11-11: the picture shows, decoded by venus

The user saw the PC's game in the headset (theater mode, sound): "it works". Performance is "ok" while nothing
else runs on the headset and drops as soon as something else does. What it took, in the order the problems came:

- **A DRM display in name only** (`src/v4l2shim/quest1_streamdrm.c`, the client's `libdrm.so.2` in
  `/usr/local/lib/quest1-streamclient`): one connected panel, one CRTC, a 1920x1080@72 mode, on `/dev/null`;
  everything that would draw on it fails. Dumb buffers are real: `DRM_IOCTL_MODE_CREATE_DUMB` allocates from ION's
  system heap and `PRIME_HANDLE_TO_FD` gives its fd, because the client makes the decoder's frame buffers there.
  `drmGetVersion` answers NULL (ANGLE asks). The client then lists H.264 to the PC and opens the decoder.
- **`/dev/video-dec0`** (udev rule in `device/holo-steam-session.sh`): without it the client asks every
  `/dev/video<n>` and each camera node logs a kernel warning.
- **CAPTURE buffers as the client's dma-bufs** (`quest1_vdec.c`): REQBUFS with `V4L2_MEMORY_DMABUF` on CAPTURE, the
  client's fds (ION) mapped and queued to the driver as they come. The client keeps a fixed table of 16 frame
  buffers: a larger count from the driver (18) runs past it (SIGSEGV in `BSubmitFrame`), so the client's count is
  kept, which venus decodes fine with.
- **The first frame**: the client waits 30 ms for it after the first packet and otherwise starts the decoder's
  queues all over, which msm_vidc does not survive ("Core is in bad state"). The firmware always asks for its
  reconfiguration at the first packet, and the shim only did it when the client called it. Now a thread of the
  shim takes the driver's events as they come (reconfiguration with the same size is done there and the client is
  told nothing: it sets CAPTURE up again at any source change), and `poll()` on the decoder waits up to a second
  after the first packet for the first frame.
- **Reading a frame**: with no `EGL_EXT_image_dma_buf_import` the client uploads each frame from the CPU, through a
  read-only **private** mapping of a `dup()` of its dma-buf, which ION refuses (EINVAL; the client then gives up on
  hardware decoding and, having no software decoder, disconnects). The shim's `mmap` retries such a refused mapping
  as a shared one (the same thing when nothing writes). `DMA_BUF_IOCTL_SYNC`, which this kernel lacks, is answered
  with success (the driver gave the frame back ready for the CPU), so the client does not log each frame.
- **The window was transparent**: ANGLE on the Adreno driver loses every draw, with no GL error, while its
  `supportsExtendedDynamicState` feature is on (the dynamic vertex-binding stride draws nothing; already known from
  `test_angle_x11.c`). Only clears worked: black before the video, then nothing. The client is started with
  `ANGLE_FEATURE_OVERRIDES_DISABLED=supportsExtendedDynamicState` (`quest1_streamclient.c`). Found with a small SDL3
  test on the client's own SDL and ANGLE: a rectangle, an RGBA texture and an NV12 texture all came out empty before,
  right after.
- The compat layer's linear tiling for CPU-written camera images (the input-attachment usage mark) now applies in
  vrcompositor only: ANGLE asks that usage for its own textures.
- vrclient asks `eglGetProcAddress("pglFramebufferRenderbuffer")` (its pointer's name): answered with
  `glFramebufferRenderbuffer`. `QUEST1_ANGLE_EGL_TRACE` also traces vrclient's copy into the shared texture (a pixel
  before and after `glBlitFramebuffer`).

Still open: when the PC's game window is minimised the stream's size changes (1920x1080 to 270x1080) and the decoder
does not survive it (the client restarts its queues by itself after the driver's event); the sound stutters; the
Vulkan/OpenGL semaphore is refused (glFinish).

### 2026-11-11: the frames reach the GPU with no copy

The user: performance "not bad" now, where it used to fall apart as soon as anything else ran. The client takes its
own zero-copy path (`CEGLFrames`): per decoder buffer, one SDL NV12 texture whose two OpenGL textures each get an EGL
image of one plane of the dma-buf (`EGL_LINUX_DMA_BUF_EXT`, `DRM_FORMAT_R8` for Y and `DRM_FORMAT_GR88` for UV, fd,
offset, pitch), with `glEGLImageTargetTexture2DOES`, and SDL's NV12 shader samples them. Pieces:
- **`EGL_EXT_image_dma_buf_import` in the client's EGL** (`quest1_angle_egl.c`): ANGLE has it only on a Vulkan with
  dma-buf and DRM modifiers, which the Adreno blob lacks. The shim adds it to `eglQueryString` and makes each plane
  itself: the dma-buf is imported with `GL_EXT_memory_object_fd` as a linear texture (`glTexStorageMemFlags2DANGLE`),
  which is the source of a real ANGLE EGL image (`EGL_GL_TEXTURE_2D_KHR`). A plane whose pitch is not the width
  times the pixel size (odd sizes such as 270x1080) is refused: the client copies by CPU then, as before.
- **The blob refuses an ION dma-buf as `OPAQUE_FD` memory** (`VK_ERROR_INVALID_EXTERNAL_HANDLE`), **and closes the
  fd anyway**. The compat layer (`quest1_dmabuf.c`) keeps a duplicate of the fd and, on that refusal, imports the
  same dma-buf as a gralloc buffer: `AHardwareBuffer_createFromHandle` on the native handle of a small BLOB buffer of
  its own with the fd and size replaced. The blob binds plain (non-external) linear images to such memory at any
  offset, so linear images made for `OPAQUE_FD` memory are created plain (an `OPAQUE_FD` image refuses AHB memory, an
  AHB image wants a dedicated import of its own format). Tried on the headset with `vkimp`/`vkblob` tests first.
- **ANGLE binds at offset 0** whatever offset it is given: the UV plane came out as Y. The shim chains a structure of
  ours (`0x51310001`, the plane's offset) to ANGLE's `VkImageCreateInfo` through `glTexStorageMemFlags2DANGLE`; the
  layer takes it out and binds the image at that offset (`vkBindImageMemory`, `vkBindImageMemory2`).
- **`glActiveTextureARB`**: the client asks for it, logs "falling back to CPU texture upload" when it is missing,
  and calls it anyway (a jump to address 0). `eglGetProcAddress` now gives the core function for an `ARB` name.
- Every Vulkan device gets `VK_ANDROID_external_memory_android_hardware_buffer` and `VK_EXT_queue_family_foreign`
  (only direct scanout had them).
- `src/v4l2shim/test_dmabuf_egl.c` checks the whole path as the client uses it: an ION buffer in venus's NV12 layout,
  both planes read back exact at 1920x1080, 1280x720 and 3840x2160, again after the buffer changed, and 270x1080
  refused.

Measured during the user's stream (1080p): the client at about half a core (decoder thread 17 %, main thread 16 %,
network 9 %). A quarter of a core went to msm_vidc's cache maintenance of the frame buffers (cached ION, cleaned and
invalidated on each QBUF), which the CPU no longer reads: `quest1_streamdrm.c` allocates them uncached since. With
that, at 60 decoded frames a second (`perf stat -e v4l2:v4l2_dqbuf`: 300 frames in 5 s), the client takes 17 % of a
core in all (decoder thread 6 %, network 4.6 %, main thread 2.4 %, mostly waiting on fences: vrclient's glFinish).
The CPU copy the client falls back to for odd sizes reads uncached memory now, slower.

### 2026-12-12: how the client decodes, and how a stall ends the stream

Traced through the shim (every decoder call of the client, BALL x PIT streamed at 1080p60; the trace build is not
committed). What `CV4L2Accel` does:
- It decodes one packet at a time: OUTPUT buffer 0 queued, the frame waited for with `poll()` (30 ms at a time), then
  buffer 0 taken back and the next packet queued. A second thread (the renderer) gives the frame buffers back.
- It never takes an event (no `DQEVENT`): the stream's size comes to it from the PC's control messages
  (`k_EStreamControlSetCaptureSize`, `VideoEncoderInfo`), not from `SOURCE_CHANGE`. So the shim's source-change
  handling does nothing for it, and a size change is its own CAPTURE set-up again.
- One `poll()` of 30 ms with no frame ("Timed out on decode") and it resets the decoder: `STREAMOFF` of both
  queues, `STREAMON`, all 16 frame buffers queued again (also the ones its renderer still holds: the renderer's own
  `QBUF` then fails, EINVAL, "Couldn't queue capture buffer"), frames marked "DroppedReset", and a keyframe asked of
  the PC. So a single frame that takes more than ~30-45 ms from packet to picture is a visible hitch. When frames do
  not come after a reset either, it resets again, every ~0.5 s.
- After enough of those, "BGetFrameDesc BAddObject failed": it turns hardware decoding off ("Unable to render hardware
  accelerated frame"), its software decoder fails at once ("Software H.264 decoding is failing, disconnecting") and the
  session ends. The stream that crashed at 17:19 (a capture-size change, below) ended the same way, and the client then
  died (SIGSEGV in vrclient.so), vrcompositor with it.

Seen so far:
- A second decoder session on venus (a test decoding as fast as it can, 2026-12-12 17:52) stalls the stream's
  frames by 370 ms: the resets went on for the whole 50 s of the test and the session ended as above. Never run a
  venus test during a stream.
- During the user's own stream (17:41, the game window left for VS Code with alt-tab), bursts of resets and
  msm_vidc "Failed to qbuf, -22" with nothing else running; the start of the burst was lost (journald dropped the
  kernel's lines). The user also sees the stream lag while using the headset's dashboard (quick settings). Not
  explained yet: the next one is to be caught with the trace (a ring of the last calls, written out at a reset).
- The capture-size change: twice in one session (17:14 and 17:19) the PC changed the stream to 270x1080
  (`k_EStreamControlSetCaptureSize`); the shim set the driver's CAPTURE to 272x1088, smaller than OUTPUT, the
  client's `STREAMON` failed (EINVAL) and the firmware stopped with a system error. Minimising the game's window
  (`ShowWindow`) or alt-tab later did not bring it back, so it is not reproduced. A shim change was tried and not committed:
  the driver's frames kept at OUTPUT's size, and the client told the layout in which the firmware writes the
  smaller picture at the start of each buffer (stride `AL(w, 128)`, `AL(h, 32)` lines; checked identical to a
  software decode). It answers a `SOURCE_CHANGE`, which this client never takes, so the fix has to follow what the
  client does at `SetCaptureSize`: to trace at the next one.
- Leaving the stream by closing the game on the PC ends the session cleanly ("Streaming session complete", no core),
  checked three times; but at 19:14 the same exit crashed: the client died in vrclient.so as it closed (SIGSEGV at
  address 0xc, ANGLE's GLES and SDL3 on its stack), and vrcompositor 4 s later (a call to address 0 from
  `vrcompositor+0x2d1b94`, in its shared-resource code, as at 17:19 and 17:45). Since `TZ` is set it died and SteamVR
  restarted; before, the same kind of crash hung it (docs/todo.md).
- The crash at a stream's end, found and avoided (2026-12-12 evening). It is vrcompositor 2.19.3's, and it comes from
  the client's `DestroyOverlay`: SDL's OpenVR video driver, which the client draws with, makes one dashboard overlay,
  shows the dashboard on it (`ShowDashboard`) and destroys it in `SDL_VideoQuit`, just before the client exits. Seen
  with gdb (vrcompositor started under it by a test launcher, never attached) and `tools/headset-dev/ovloop.cpp`:
  - the dashboard keeps, per overlay, slots (`vrcompositor+0x70400` sets one) that hold vrcompositor's own mip-mapped
    copy of the overlay's picture twice when it has more levels than the slot's limit: a "level of detail" view
    (renderer slot 27, `ImageViewLOD`) and the texture itself in a second field;
  - when the overlay goes, the per-frame release list (`0x64dcc` → `0x72420`) clears its slots; `ReleaseTexture`
    (renderer slot 31, `0x2deaa0`) nulls the field it is given only when the count reaches 0, and the overlay still
    holds the texture then (it lets it go ~0.1-3 s later), so the second field keeps the pointer;
  - the next clear or set of that slot (the next overlay given the same index) releases it again: a freed texture
    and its shared image are used, and vrcompositor jumps into freed memory (the next overlay's import, `0x11a144`)
    or glibc finds its heap corrupted ("double free or corruption", "corrupted size vs. prev_size").

  A client that exits with its dashboard overlay alive is not hit: SteamVR destroys the overlay itself ("because
  that process disconnected"), and that path does not leave the pointer. `ovloop`, one overlay per process, A/B on one
  boot: overlay left to the exit, 6 processes out of 6 without a crash; `DestroyOverlay`, the crash at the 2nd. So the
  client's `libopenvr_api.so` is now `src/v4l2shim/quest1_streamovr.c`: everything goes to Valve's library next to
  the client, except `DestroyOverlay` of an overlay made by `CreateDashboardOverlay`, which is left to the exit (the
  client quits 4 s after `SIGTERM`, the overlay goes then; `HideOverlay` can't take it away before, a dashboard
  overlay's visibility is the dashboard's). Other overlays (SDL's cursor) are destroyed as asked. The client finds it
  first in its library path, and SDL through `SDL_OPENVR_LIBRARY` in the environment (the client sets that hint to
  Valve's absolute path at normal priority; the environment comes first). With another `IVROverlay` version the table
  passes unchanged: the crash comes back, nothing else breaks (check after a SteamVR update).
  One more thing had to change: `src/rpspectator/quest1_overlayview.c` wraps `dlsym("VR_GetGenericInterface")` in
  Steam's processes and called one pointer for every library, so SDL's calls went to Valve's library past this one;
  it now keeps one per library.
  Measured on real streams (BALL x PIT, 25 s each, ended by `SIGTERM`, which SDL turns into a normal quit; panels
  off): without the library (control), vrcompositor died at the 5th exit (after 5 exits with it in the same process);
  with it, 10 exits of 10 in the vrcompositor that restarted, then one more after a Steam restart, each overlay
  destroyed by SteamVR at the disconnect, the client gone 4 s after the signal, the decoder as before (1390 frames in
  26 s, no decode timeout). A vrcompositor that already went through real destroys keeps its stale pointers: one that
  had 4 died at the next exit anyway (a later clear of a poisoned slot), so counts start after a SteamVR restart.
- Packet to frame, with the shim of 8441651 (trace build, 120 s at 1080p60, panels on): 9 ms median, 18 ms at the
  99th percentile, 40 ms at most, 6 frames over 30 ms, no reset. With the dashboard and the quick settings opened
  (the user's lag, reproduced with the driver's simulated system button and `OpenQuickAccessMenu()`), 40 s each:

  | phase | frames over 30 ms | resets | vrcompositor fps |
  | --- | --- | --- | --- |
  | stream alone | 3 | 0 | 70-72 |
  | dashboard + quick settings | 14 | 1 | 51-64 |
  | dashboard still open | 3 | 1 | 56-58 |

  vrcompositor took 17 ms a frame with the dashboard up (13.4 without): the lag the user sees with the dashboard is
  mostly the compositor's frame rate, the decoder's slow frames second. The user confirmed it: no lag while the headset
  does nothing, still some with the dashboard in use.
- Tried: the shim's low-latency settings for this client too (as vrlink has them). Frames in decode order broke the
  picture (the user saw it at once): Steam's H.264 has reordered frames, vrlink's HEVC has none. Realtime priority and
  the turbo clock with the display order kept were not measured yet.

Plan (hardware decode only: software decode is not an option, user decision 2026-11-07):
1. ~~Standalone V4L2 test on venus~~ **done 2026-11-07** (`src/vdectest`, `run-tests.sh`): bit-exact, 9-11 ms per 1080p60 frame (above).
2. **`/dev/video-dec0` for Steam** (1-3 days): the Frame's own node name (`steam-video-codec-setup.service` makes it), then see how
   `CV4L2Accel` copes. The translation exists since 2026-11-10 for libavcodec (section 0, "The decoder"); Steam's client
   also wants its CAPTURE buffers as dma-buf fds (EXPBUF of the ION buffers, to see with strace on a real stream) and may
   set CAPTURE up in another order. The node is not made yet: it changes what the stream client does, so it comes with
   a PC stream to test it.
   [H] 2026-11-07, from `steamrtarm64/streaming_client` (2.17.10, not stripped, strings and imports only): `CV4L2Accel`
   (`/data/src/streaming/client/v4l2accel.cpp`) opens `/dev/video-dec%d`, **mmaps its OUTPUT buffers** ("Couldn't memory map
   output buffer"), takes CAPTURE buffers as **dma-buf fds** ("capture planes has invalid m_fd"), expects mainline behaviour
   (`V4L2_BUF_FLAG_LAST`, "Resetting capture buffers because we had last buffer flagged"), rewrites the SPS ("Couldn't rewrite
   SPS packet": low-latency VUI), reads `STEAMLINK_V4L2_BUFFER_COUNT` / `STEAMLINK_V4L2_RESET_AFTER_LAST_BUF`, and hands the
   frames to DRM, EGL or Vulkan (`CDRMFrames`/`CEGLFrames`/`CVulkanFrames<V4L2FrameContext_t>`). It calls libc's `open`,
   `ioctl`, `mmap` and `poll`, so an LD_PRELOAD shim can sit between it and msm_vidc: MMAP -> ION-backed USERPTR,
   EXPBUF/dma-buf -> the ION fds, the msm_vidc events -> `V4L2_EVENT_SOURCE_CHANGE`, EOS flag -> `V4L2_BUF_FLAG_LAST`,
   the coded-size and reconfiguration rules of `src/vdectest`. The frame output (EGL dma-buf import or Vulkan modifiers on
   libhybris) is step 3's problem.
3. **Decoded frames to the compositor** (3-5 days): the decoder's dma-buf/ION buffers as AHBs (Monado's `comp_window_mdp.c` already
   imports gralloc AHBs), so the frames reach vrcompositor without a CPU copy; `GL_EXT_memory_object` is missing on libhybris GL,
   so the Vulkan path (streaming_client's `CVulkanAccel`) or an overlay from AHB-backed images.
4. Fallback: a Moonlight-style client on the same V4L2 decode, as an OpenVR overlay. Not Steam-integrated, so last.

## 2. PC VR streaming (Steam Link VR / vrlink)

How the Frame does it: the Steam client starts `/opt/steamvr/tools/vrlink/bin/linuxarm64/run_vrlink.sh -I <steamid> -G <app> -A <app> -C <id> -c <ip> ...` (the `-c` list is every
address of the PC, virtual adapters included). vrlink is a normal OpenVR scene app on the headset's own SteamVR: it connects over UDP (FEC, encrypted),
receives HEVC through `SVLCodecV4L2` into frame buffers it makes in Vulkan and exports (dma-buf + modifier), and hands those to vrcompositor
(`IVRIPCResourceManagerClient::ImportDmabuf`), which shows them. The PC runs `driver_vrlink`.

Here today: [H] Steam starts vrlink and it connects to vrserver (`vrlink.client`, legacy bindings loaded, `quest1_hmd`), but **it exits after about 15 s** each time
(19:15:45 to 19:16:00 and 19:16:17 to 19:16:32 on 2026-11-01; no WaitGetPoses, no layers), and the PC's SteamVR keeps waiting. The timer suggests it never finishes decoder and renderer
init, most likely because of (a) no `/dev/video-dec0` (SVLCodecV4L2 CaptureSetup/S_FMT error strings are in the binary) and (b) the Vulkan dma-buf and modifier requirement
(`SVLRendererVulkan`). Its stdout and stderr are not in the saved logs; getting them is step 0.

### 2026-11-11: vrlink connects to the PC

vrlink writes its own log, `~/.local/share/Steam/logs/vrlink.txt` (`/tmp/steamvr/logs/vrlink.txt` since 2026-12-22) (the PC's side is `Steam/logs/driver_vrlink.txt`). In order, what stopped it:
1. `SVLCodecV4L2::InitializeDevice: Failed to get video device path [38]`: it finds its decoder with `popen("vrdevice_path video_decode")`, a
   Frame tool. `device/holo-steam-session.sh` installs a `/usr/local/bin/vrdevice_path` that knows `video_decode` and `video_encode` and
   fails for the rest (`model`, `imu_sync_clk`, ... as before, when it did not exist).
2. `vkCreateDevice failed with error -7`: its device needs `VK_EXT_external_memory_dma_buf` and `VK_EXT_image_drm_format_modifier`. The
   layer has them for vrlink only (`src/vklayer-steamvr/quest1_modifier.c`): the linear modifier, the dma-buf imported as a gralloc BLOB
   buffer (`quest1_dmabuf.c`), and plane layouts that must be the blob's own linear ones. `test_modifier` (same directory): a one-plane
   image on a venus-like ION buffer reads back exact. **NV12 does not fit**: venus rows are 128-byte aligned and its UV plane follows
   the rows rounded up to 32, the blob's linear NV12 has neither; the blob samples venus NV12 only as a gralloc buffer with an Android
   external format (`src/vdectest/vkahbtest.c`: Vulkan format 0, external format 0x1fa). So for vrlink an NV12 image with the linear
   modifier is created with that external format, its dma-buf imported (dedicated) as a gralloc NV12 buffer (a handle of our own of
   the same frame with the fd replaced), and its YCbCr conversions and views take the external format. gralloc only takes a dma-buf
   whose size is exactly the one it gives the frame (venus's `VENUS_BUFFER_SIZE` with the video usage: the planes, 4096, and 16 kB or 8
   rows of metadata room), which the decoder's buffers are. `test_modifier`: NV12 at 1920x1080, 2880x1600, 1832x1920 and 1024x4096
   sampled through an NV12 conversion give BT.709's colours.
3. With both, `Init complete`: vrlink links to the PC (UDP over Wi-Fi, through the headset's own router), sends the chaperone, gets a session id; then the PC
   sends nothing and vrlink quits after 15 s ("Timed out getting information from the server"; it then crashes on its way out).
   The PC got a Valve Index: vrlink ships default bindings for Knuckles and Frame controllers only, so SteamVR gives the Touch
   controllers the Knuckles ones and shows vrlink a simulated Index (model "Index", LHR-FFFFFFF0, Knuckles). Found by attaching gdb to
   vrlink and logging its `GetStringTrackedDeviceProperty` calls (it sends props 1000-1005, 1035-1037, 7000 of devices 0-2).
   `src/v4l2shim/quest1_vrlink.c` (in libquest1_v4l2.so, which Steam preloads, active in vrlink only) answers those with the Quest 1
   identity of the patched Android app (quest1-steamlink-patcher): "Oculus Quest" VRLINKHMDQUEST1 with VRLINKQ1 Touch controllers on
   SteamVR's `{oculus}` profiles. The PC then took them, but still activated no headset: "No available client display frequencies".
   vrlink reads them from `Prop_DisplayAvailableFrameRates_Float_Array` (2080), which driver_quest1 now sets (the panels' rate).
4. Still open: controller input. vrlink forwards buttons only from controllers whose type it reads as `frame_controller` ("Unsupported
   Prop_ControllerType_String"), through the Frame's input paths (`/user/hand/right/input/thumbstick/x`, ...).
5. With the frequencies the PC started SteamVR as a Quest 1 (its controllers as Quest 1 Touch) and sent HEVC: an atlas of four
   1024x1024 views, 1024x4096 at 72 Hz. The headset stayed on its loading screen: vrlink sets OUTPUT up (saying 1536x6144, a bound),
   streams it and queues packets, and only sets CAPTURE up at the first SOURCE_CHANGE, which it waits for with epoll; the driver starts
   the firmware session only once both queues stream, so nothing came and vrlink reset the decoder every 800 ms. Found with strace on
   vrlink and the driver's debugfs (CAPTURE count 0, no packet sent to the firmware). The decoder layer (`src/v4l2shim/quest1_vdec.c`)
   now sets CAPTURE up itself when packets have waited 50 ms with none (buffers of the OUTPUT size: smaller ones make the firmware call
   the stream unsupported and die), takes the firmware's size at its first "insufficient", gives those buffers back and raises the
   client's SOURCE_CHANGE through an eventfd it adds to the client's epoll set. A size beyond 4096 on a side goes to the driver as
   1920x1088 (a 1536x6144 session fails at the STREAMON after the reconfiguration), packet buffers are 4 MB at most (vrlink asks for 16
   of 7 MB), and vrlink's DISPLAY_DELAY 0 becomes the firmware's decode order with realtime priority and a 90 fps operating rate: venus
   decodes 1024x4096 HEVC at 51 fps flat out without them, 94 with them, 9.5 ms from packet to frame when paced at 72 (`vdectest`).
   `src/v4l2shim/test_vdec_epoll.c` plays vrlink's part on an NVENC stream of that size: SOURCE_CHANGE after 163 ms, every frame decoded.
6. vrlink's frame buffers: 16 NV12 images with the QCOM_COMPRESSED modifier (UBWC, what the Frame's decoder gives; read in its code),
   dedicated memory exported as dma-bufs (`vkGetMemoryFdKHR`), queued on the decoder (V4L2 DMABUF) and handed to vrcompositor. Our
   decoder writes linear venus NV12, so in the layer both NV12 modifiers are that: the exported memory is a gralloc NV12 buffer of ours
   (ION, venus's layout, which the decoder takes), imported again on the external format in vrcompositor, which now gets the two
   extensions with modifiers for NV12 only (its clients see no other dma-buf format and keep sharing their textures as before:
   vrclient logs "Supports dmabuf formats + modifiers? - No!"). `test_modifier` covers it: exported, written as venus writes, imported
   again with that modifier and sampled, exact at all four sizes.
7. First real session with items 5-6 (2026-11-11): SOURCE_CHANGE came, vrlink set CAPTURE up and vrcompositor imported its
   frames, but 20 ms later vrlink stopped: "Could not find a free OUTPUT buffer", 12 of its 16 packet buffers queued, then
   "ExperiencedAnUnrecoverableError" (the PC side: "Connection inactive" 5 s after it started sending, 211 of 229 frames
   "NotReceived"). vrlink takes all its packet buffers being held by the decoder at once as fatal, and venus holds every packet
   until its session runs and from the first sequence header until CAPTURE is set up again. vrlink had reset its decoder at the
   first packet (its "no forward progress for 800 ms" counts from its start), then sent the P-frames that came before the
   I-frame it asked for, while the 50 ms wait and our CAPTURE set-up ran. `test_vdec_epoll` (new third argument: the first
   access unit, to start inside a GOP) showed it: 11 to 16 packets held, sometimes none decoded. Now the decoder layer sets its
   CAPTURE up as soon as an epoll client waits (before any packet), and gives such a client the packets before the stream's
   start (parameter sets / IDR) back at once, through its eventfd (EPOLLOUT); the driver's EPOLLIN for our own CAPTURE is
   hidden from the client. Result: at most 2-3 packets held, SOURCE_CHANGE 17 ms and the first frame 50 ms after the first
   packet, 11 ms from packet to frame, about two epoll wake-ups per frame. FFmpeg's H.264/HEVC decode stays bit-exact.
8. **The picture shows** (2026-11-11 afternoon: the PC's dashboard and its Quest Touch models in both eyes, vrcompositor at 71 fps).
   What it took, in the order found:
   - vrlink's `SVLCodecV4L2::CheckStuck` (read in its code): it takes the older of two times, the last packet buffer it got back
     and the last frame (also set when its CaptureSetup ends). Past 330 ms it asks the PC for an I-frame (every 100 ms), past
     800 ms it closes the decoder and opens a new one. Its first decoder is always reset this way. So a new decoder has 800 ms to
     give a frame, I-frame wait included. The decoder layer now makes that: the stream's size of the previous decoder in the
     process is kept; the next one gets it at once (OUTPUT set up at that size instead of 1920x1088 when vrlink gives its
     1536x6144 bound, CAPTURE's format and the client's SOURCE_CHANGE before any packet), its close runs in the background
     (it took 240 ms), and its packet buffers are kept for the next one (140 ms of ION allocation).
   - With OUTPUT at the stream's size and `CONTINUE_DATA_TRANSFER` set, the firmware finds its buffers sufficient at the first
     sequence and the driver sends it its "continue" itself. Before, its "insufficient" wanted CAPTURE set up again, after which
     it often held every packet and every frame buffer (14 of 15 resets in a row gave no frame).
   - The layer forgot NV12 images when they were destroyed only at device end: after a few resets vrcompositor's import table
     was full ("Unable to create VkImage") and vrlink waited for it forever. Images are now forgotten in `vkDestroyImage`.
     vrcompositor imports each frame buffer and then exports it again for itself as OPAQUE_FD: the layer hands back the
     dma-buf it imported.
   - **Packet loss was the headset's own**: `net.core.rmem_max` was the kernel's 208 KiB, vrlink could not get the socket buffer
     it asks for ("could not set socket buffer size") and ~500 datagrams/s were dropped (`/proc/net/snmp` RcvbufErrors; vrlink
     logs them as FEC "substantive retry" and resets its decoder at "too many packets were missing"). `device/holo-perf.sh`
     sets 16 MiB: none dropped since.
   - Starting a session from the headset without the user (for tests): Steam's `SharedJSContext` (CEF remote debugging on
     127.0.0.1:8080) runs `SteamClient.Apps.StreamGame(250820, "<PC client id>", -1)`, the dashboard button's call (the id is in
     `logs/remote_connections.txt`). The panels must be on. `SteamClient.RemotePlay.StopStreamingSession` now wants an
     argument and, given the PC's id, does nothing (2026-11-11): vrlink has to be killed (by PID; its main thread is
     `vrlinkrunthread`), and Steam then starts no new session until it is restarted with SteamVR.
   Still open: vrlink hangs on its way out (a thread waits in vrclient for a reply of vrcompositor, the main thread joins it),
   and while it lives Steam starts no new session: it has to be killed.
9. **The stream in the headset** (2026-11-11 evening). That "picture" was the headset's own dashboard; the stream itself
   needed:
   - vrcompositor draws vrlink's frames in its distortion pass only, through a plain view of the NV12 image and a separate
     sampler; the blob samples NV12 only through a YCbCr conversion with an immutable sampler, so nothing came out. The
     layer (`quest1_modifier.c`, shaders `nv12_copy.vert/.frag`, `build_nv12_shaders.sh`) gives each NV12 image an RGBA8
     copy, filled with BT.709 RGB right after vrcompositor's barrier on the NV12 image, and vrcompositor's views are of the
     copy (raw YCbCr shows magenta: vrcompositor shows what it samples as it is).
   - Direct scanout's scene mode drops the distortion pass, so the panels showed only the eye passes (the headset's
     dashboard over black). While vrlink frames come, the eyes render into vrcompositor's own images and its distortion
     pass (an identity here) runs into the eye's buffer, stretched from the panel's size (`quest1_scanout.c`).
   - Identity: the model starts with "Deckard" ("Deckard (Oculus Quest)", `quest1_vrlink.c`). The PC's driver_vrlink
     takes a model starting with "steam frame" or "deckard" for a Steam Frame (headset type 5), and only then is the PC's
     SteamVR in the Frame's dashboard mode (`SteamVRClientUnified`: no dashboard of its own, its panels go to the headset's
     dashboard) and uses the Frame's stream profile. The PC's overlays show in the headset's dashboard only when the PC's
     SteamVR started after vrlink: restarting vrlink alone leaves them out.
   - Realtime threads: vrlink asks SCHED_FIFO 80 for its network and decoding threads; Steam may only go to 40
     (`LimitRTPRIO=40` in steam.service, `device/holo-steam-session.sh`), so they stayed normal threads, ran late with the
     headset busy, and the PC read that as a bad link ("Bad link event", holdoff) and held its encoder back. The shim lowers
     the requests to 40, and makes vrlink's main thread (it submits each frame to vrcompositor), `EventsThread` and its
     PipeWire `data-loop.0` realtime as they come up (they waited 169, 274 and 173 ms a second for a CPU).
   - The decoder runs at the core's top clock (`VIDC_CID(26)` = 2, turbo).
   - **10 bits**: for a Frame the PC encodes HEVC Main10 by default ("Using 10bit mode: 1" in driver_vrlink.txt). The
     driver's first "insufficient" says so (bit depth 10, and colour space); the decoder layer then puts the session in
     split mode at that reconfiguration (CAPTURE without buffers): `STREAM_OUTPUT_MODE` secondary and `DPB_COLOR_FORMAT`
     TP10 UBWC, set together with S_EXT_CTRLS, as Qualcomm's own decoder does for a client that reads frames. Venus keeps
     its references in TP10 UBWC (buffers the driver makes, 9.3 MB each at 1024x4096, as many as CAPTURE had frame
     buffers) and writes each frame as 8-bit NV12 into CAPTURE: the client sees NV12 as for any stream. An NVENC Main10
     1024x4096 clip through FFmpeg: 144 of 144 frames, PSNR 55 dB (Y) and 54 dB (U) against FFmpeg's own 10-to-8-bit
     conversion of its software decode, one rounding step at most. In 8 bits split mode is slower (12.7 ms against 11.0 ms
     from packet to frame at ~140 KB a frame), so it is used for 10-bit streams only. The PC's `"10bit": false` is not
     needed any more.
   - That reconfiguration made vrlink stop decoding for good: the driver says EPOLLIN for frame buffers the layer takes
     back itself (the flush) and for empty ones, vrlink woke, its DQBUF found nothing (EAGAIN), its `MediaThread` ended
     ("Failed to dequeue capture buffer ... Resource temporarily unavailable" in vrlink.txt) and it reset the decoder every
     800 ms while the firmware held 9 decoded frames. For an epoll client EPOLLIN now passes only when a frame is there:
     the layer takes it from the driver first (`frame_ready`), so the client's DQBUF always finds it. This was also the
     8-bit stream's "insufficient that wanted CAPTURE set up again" above.
   - Measured worn, 8 bits (2026-11-11): venus takes 8 ms from packet to frame for small frames and 11 ms at ~140 KB;
     vrlink's epoll wake to its DQBUF ~2 ms; then ~22 ms until vrlink tells the PC it queried the frame and ~31 ms more
     until it is shown: ~80 ms from the PC's encode to the panel, and the PC marks ~90 % of the frames "Mispredicted"
     (predicted and actual display a few ms apart) and ~80 % "DecodeSlow". With the headset not worn vrcompositor runs at
     9 fps, the PC reads that as a bad link every ~110 ms and sends ~1 Mbit/s: measure worn, or with the panels forced on.
   - The decode is exact: 400 packets of a real session (captured at the decoder's input) decode with no error in FFmpeg,
     and venus's frame of packet 300 is bit-exact against FFmpeg's (luma MSE 0). The compression blocks the user sees
     are in what the PC encodes: ~75 Mbit/s of video for four 1024x1024 views at 72 fps (P-frames of 120-130 KB when
     the head moves, 4-10 KB still; the I-frame 73 KB), the rest of the ~108 Mbit/s on the wire is vrlink's FEC.
10. **A new picture each frame** (2026-11-12; user: "clearly smoother"). The headset showed only vrlink's buffer 0,
    as the decoder wrote over it every 9 frames: a few pictures a second, each late. vrlink itself was fine: it picks a new
    decoded frame every 1/72 s (read in its memory without stopping it: its last shown frame stays ~2 behind the newest).
    It submits each frame as a texture set (`IVRClientInternal_XXX` slot 40): the 16 frame buffers it shared, and the index
    of the one to show. vrclient gives vrcompositor the set's first texture as the eye texture, with the index and the 16
    handles (`SubmitTextureSetInfo`, frame state offset 0xcf88); vrcompositor's `UpdateCachedTextures` then copies
    texture[index] into texture[0] through a graphics device method that does nothing in its Vulkan device (vrcompositor
    0x7c9e0 calls vtable+384, a bare `ret`), and draws texture[0]. The shim (`quest1_vrlink.c`) wraps that interface in
    vrlink, as it does IVRSystem: the frame to show goes first in the set, submitted with index 0 (the same 16 buffers,
    two of them swapped). vrcompositor then reads 9 buffers in turn, a new picture 329 times out of 330, at 71 fps.
    - The "1.65 s" lead of the night before was gdb's doing: its breakpoints stop vrlink, frames pile up, and only then do
      they all fall more than 1 s in the past. Frame IDs, the PC clock offset and the timing are fine without it.
    - Each NV12 import does show its own buffer (`test_modifier` checks a second frame next to the first now).
11. **The sharp centre** (2026-11-12; user: "it's sharp"). The centre broke up into blocks as soon as a controller moved
    ("abstract art"), the edges much less. The decode was not it: 40 frames that venus decoded while the user moved a
    controller (1440 frames of a session, recorded at the decoder's input) match FFmpeg's decode of the same packets
    (PSNR ~53.5 dB in every view, the 10-to-8-bit rounding), no packet missing. vrcompositor showed only the wide views
    (a snapshot of its eye buffers), whose centre the PC codes with few bits, as the inset is to cover it.
    - vrlink submits each eye's wide view (the bounds) and, after each eye's VRTextureWithPoseAndDepth_t (offset 152), the
      inset's place over it in the atlas (left (0.4, 0.329, 0.780, 0.415), right (0.220, 0.829, 0.600, 0.915): measured
      in the frames too) and a view count of 2 (offset 168); the inset is the view just above its wide view. The Frame's
      shader for that, `distort_ps_achromatic_se2`, blends the inset into the wide view in the distortion pass; here
      vrcompositor draws with `distort_ps_layered` (its fragment shader bound twice a frame, read in the layer), which
      knows no inset, although `enableAchromaticDistortion` is true.
    - So the layer does it: the shim publishes the places as vrlink submits (`/dev/shm/quest1-vrlink-views`,
      `quest1_views.h`), and vrcompositor's copy of each frame goes on to an output 1.5 times as large (its eye buffers
      are 1500x1664 for a 1024x1024 wide view) where each wide view gets its inset blended in, read at the level of
      the copy that fits its ~1.8 times reduction, with the edge of Valve's shader (`nv12_inset.frag`). It costs ~2.5 ms
      of GPU a frame: 58-60 fps against ~69 without it, 71 without any copy (dashboard open, panels forced on).
      Timed alone (`src/vklayer-steamvr/streambench.c`, 2026-11-16, median of 200 with SteamVR running): the copy
      1.63 ms, its smaller levels 1.47, the output 2.97. The smaller levels are read for the insets only, and only
      the two the inset's level falls between (~0.96 here: levels 0 and 1): made over the insets' rows only and
      without the unread level, 0.57 ms, so ~0.9 ms of GPU less a stream frame, the same picture. A fragment pass
      per level instead of the blits, or the output as one pass per eye band: no gain.
    - 2026-12-03: the insets are blended in vrcompositor's distortion pass instead, as Valve's `se2` shader does on
      the Frame (`qcp_inset_in_distortion`; the old path stays for `enableSimplifiedShaders`). The layer's one pass
      copies the wide views only (a few rows around them, read at their edges) and makes each inset smaller, to about
      the size it is shown at (1.5 times its place in the atlas: vrcompositor's eye buffers are 1500x1664 over a
      1024x1024 wide view), into a tile in the place of its own view, which nothing reads then (`qcp_tiles`,
      `nv12_down.frag`: four bilinear taps over the ~1.8-texel footprint of each pixel, read straight from the NV12
      frame). The copy keeps the frame's size, so vrcompositor reads it with its own coordinates; no output pass, no
      smaller levels, ~45 MB less. `distort_layered_identity.frag` reads the tile with one tap inside the inset's place,
      which comes in push constants that the layer adds to vrcompositor's pipeline layouts and sets as it binds that
      shader's pipelines (`qd_push_insets`), only while the stream shows. Measured with the stream simulator
      (`tools/headset-dev/streamsim.cpp`, dashboard shown, GPU at 710 MHz as worn, each part by skipping it live in a
      test build): vrcompositor 11.7 -> 10.8 ms of GPU a frame; the layer's passes 2.6 -> 0.9 ms, the distortion pass
      4.45 -> 5.25 ms (4.6 with no inset at all). Ways that cost more, measured the same way: four taps a pixel in the
      distortion pass instead of the tile (6.2 ms for that pass, in a real stream), the copy's height checked in every pixel
      (`textureSize`: +0.5 ms), the tiles below the frame in a taller copy with vrcompositor's coordinates scaled in
      every pixel (+0.4 ms more: the main read no longer straight from the interpolated coordinates), the places read
      from texels of the copy in every pixel (+2.4 ms), the copy's texture picked per read with `?:` (the blob read all
      three of the app's textures: 19-20 ms a frame instead of 15-16). The picture: the wide views are resampled once
      instead of twice (sharper), the insets as before in place (snapshots of the simulator's atlas, whose insets have
      another hue than their wide views: the same rectangles as the old path's, no line at the wide views' edges).
    - 2026-12-03, the distortion shader itself (same simulator, each variant measured by skipping its draw live): with
      its texture reads alone it would cost 1.35 ms a frame, a constant colour 0.85, so ~3.9 of its 5.25 ms were
      computation. The chroma key's code, though never run without a key, cost 0.85 ms by its mere presence (the
      registers it takes leave fewer pixels in flight): the layer builds the shader twice (`NO_KEY`) and binds the
      pipeline without the key while vrlink's pictures are not keyed (`qd_plain_pipeline`; the same test as the room
      view's twins). Each layer's uniforms read with a constant index instead of `index`: 0.1 ms. The sRGB decoding
      and encoding (six `pow()`) cost 0.8 ms; skipping them where nothing covers the picture (an early branch) made
      it 0.55 ms slower, so they stay. Not reading the overlays' texture saved only 0.25 ms, so drawing the stream
      into the eye passes' own target first (no layer image written then read) is not worth reordering vrcompositor's
      commands. vrcompositor 10.8 -> 9.9-10.0 ms of GPU a frame (the distortion pass 5.25 -> 4.4), 11.9-12.1 before
      the day's two changes.
    - 2026-12-04, with the PC's stream (dashboard shown, panels on, GPU at 710 MHz, `gpuexcl.py`: each context's own
      GPU time, without the time Monado's warp preempts it): vrcompositor 8.4 ms a frame, Monado 2.6, the GPU busy
      78 %; moving the pointer over the dashboard adds Steam's web helper (up to 1.6 ms) and the GPU reaches 96-97 %.
      Skipped live one at a time: the distortion pass 4.1 ms (and Monado's warp 0.8 ms less: it reads a cleared
      buffer then), the layer's copy 1.05, the dashboard's curved panels (144 indices,
      two blended draws an eye; a snapshot with them skipped shows the panels gone, not a dimming sphere) 1.15, the dashboard's meshes 0.2, its quads 0.15; 1.45 left with all of them skipped.
      The distortion shader's colours in half precision (`mediump`): the pass 4.9 -> 4.0 ms (with Monado's share), the
      GPU 79 -> 71 % busy, the picture the same (snapshot; every 8-bit value comes back exactly, 1/255 at most under
      overlays). Tried and dropped: the blob's tiled rendering for vrcompositor again (RenderMode=Direct off) now that
      the layer merges its passes: 9.5-9.9 ms instead of 8.4-8.9.
    - The copies (and outputs) of one size share one memory: each frame copies only the frame vrcompositor then reads.
      vrlink shares 16 frame buffers, and 16 copies of 16 MB each were made as the session started: the headset swapped
      ~700 MB within seconds and stalled (Monado's re-projection too). ~150-250 MB now; vrcompositor's GPU memory went
      from 666 to 397 MB.
12. **The head's pose for the PC** (2026-11-12; user: "it trembles A LOT less", the PC's VR view too). The PC's
    own VR view shook far more than the head. driver_quest1 changes the HMD pose only when vrcompositor presents, with
    no velocity (so that vrcompositor renders with exactly the pose the layer gives Monado, docs/steamvr-port.md): the
    PC saw a pose that stood still, then jumped, at uneven times (10-27 ms apart during a head turn, logged on the PC
    with `GetDeviceToAbsoluteTrackingPose`), and could not predict it. Replayed on a recorded head turn, what the PC
    rendered at 72 Hz was ~6 times rougher than the head.
    - A velocity in the HMD pose does not do: vrcompositor renders with it for a time of its own, ~39 ms after the
      pose came, but ~7 ms later for seconds at a time (measured with a fake velocity, from the shift of the picture in
      snapshots), so its frames would be off by velocity x 7 ms.
    - vrlink reads the pose elsewhere: not through `WaitGetPoses` (it passes no arrays, for the timing only) nor
      `IVRSystem`, but SteamVR's raw driver pose, `IVRClientInternal_XXX` slot 12 (`vrlink.bin` 0x56044, from its
      EventsThread, ~200 times a second; found with a hardware read watchpoint on vrserver's shared memory). vrclient
      copies a CLOCK_MONOTONIC time then a `DriverPose_t`; vrlink predicts it with its velocity and sends it.
    - So the driver also writes the head's current pose with its velocities at 250 Hz (`/dev/shm/quest1-hmd-pose`,
      `quest1_hmd_pose.h`, while vrlink reads it), and the shim gives vrlink that one, with vrserver's time convention
      (the pose's time plus a lead vrserver adds, ~39 ms from the driver's call, measured as it runs). The PC's pose now
      moves at every query (~650 changes a second) instead of in steps; the headset's own frames are unchanged.
    - vrlink turns `vecAngularVelocity` by the head's orientation: it takes it in the head's frame (fitted on the PC's
      poses: cosine 0.99 that way, ~0 given in the driver's space, which made the PC predict a nod as a roll and lean
      the view as the headset was lifted). The linear velocity is in the driver's space.
    - Left (docs/todo.md): the stream still trembles, less. The frames' poses match the head ~20 ms after vrlink
      submits them, and vrcompositor shows them ~60 ms after; 40 ms more of prediction (closer, by the logs) changed
      nothing the user could see.
13. **Measuring where the stream's frames land** (2026-11-12/13; open, docs/todo.md). The user: the stream jumps
    ("jerks") at every head movement, even a tiny one, never while still; the whole picture, near or far; depth
    feels wrong while turning ("it almost feels like I'm going cross-eyed"); SteamVR's HUD overlays (IPD, volume) jump in
    exactly the same way, while the dashboard and the chaperone are steady. A Quest 3 on the same PC (same overlays)
    has none of it: the cause is on this headset.
    - Method (tools/headset-dev/README.md): the headset lies still with its panels on (`QUEST1_IGNORE_PROX=1`),
      `fake-motion.patch` gives it a known smooth head motion (4° at 2 Hz, 50°/s at most), and the layer's snapshots
      (vrcompositor's output, before Monado) are taken in a series. A world-locked overlay (`q1marker`) is measured in
      the same snapshot as a stream region: the error of when a snapshot was taken cancels. Without the marker, that
      error (one or two of vrcompositor's frames) hid everything at 72 fps, and at ~52 fps a series showed the stream
      smooth because the region was partly the dashboard: check each region's contrast, and that it stays put without
      motion (Aurora's sky moves).
    - vrcompositor's re-projection is exact: a stream frame left on screen (vrlink stopped, the last frame shown
      again) follows the marker within 0.8 px.
    - Live frames: ~75 % land within 4 ms of motion of where their pose says; ~20 % are 30-100 ms off, most ~65 ms
      (the picture newer than its pose), 1-5° at 50°/s: the jumps.
    - vrcompositor re-projects with the pose vrlink submits with each frame (`VRTextureWithPose_t` at byte 16 of each
      eye's 176-byte struct, flags 0x2018018): turning that pose turns the picture. The submit's time (`seconds`) does
      nothing.
    - Not the cause: the velocities given to vrlink (none at all: the same), the time given with the pose (±20 ms:
      the same), the decoder (each frame back in order with its own timestamp, 1:1, ~14 ms to decode), the PC (its app
      frames repeat only during rare ~1 s stalls in `vrlink_aftm_*.csv`, whose "remote" times are the headset's
      CLOCK_MONOTONIC in µs, so both sides can be lined up).
    - One cause found, in the layer: it copied vrlink's NV12 frame into its RGBA output at each of vrcompositor's frames,
      also when vrcompositor showed the same frame again, but by then vrlink may have given that buffer back to the
      decoder (9 buffers), which wrote a newer picture into it: that newer picture went out under the old pose.
      Copying each frame once (`qcp_record`): the 52-76 ms cluster is gone, but with vrcompositor at ~57 fps (not
      72) only ~31 % of frames landed right, the others spread over ±40 ms; the user still saw the stream tremble.
    - The HUD overlays' trembling was not the stream's: Monado's warp moved them with each frame's prediction error,
      stream or not. They are drawn apart now, stream or not (docs/direct-scanout.md, 2026-11-13).
    - 2026-11-13, one test for every case: the fake yaw moved into Monado's head pose, with its angular velocity
      (`fake-motion-monado.patch`), so that vrcompositor, the warp, vrlink and the PC all see it; a world-locked and a
      head-locked `q1marker` and a stream region measured in the same snapshots of Monado's own output (`mjit.py`).
      On a system that had run for hours with many sessions: the stream 16.6 px rms off the world (up to 50). After a
      reboot: 2.5-3 px (max 4-5), the head marker 0 px, in every series since.
    - Where frame and pose come apart was checked at each step, and it is nowhere on a fresh system:
      - vrlink's submits: the shim read the luma of each submitted frame (the decoder's buffer of that index, mapped
        in vrlink) and its shift against a still reference, next to the yaw of the pose submitted with it. In the
        sharp inset the picture follows its own pose within 0.56° rms (0.3° of measurement noise at rest): vrlink and
        the PC pair them right. (Measured in the wide view's centre, which the PC codes with few bits under the
        inset, it looked 2° off: the blocks, not the pose.) The pose vrlink gives the PC is clean too: the fake sine
        within 3.4 %, its angular velocity within 3.7 %.
      - vrcompositor's frames: it settles on vrlink's frame 4-9 ms before it reads it, and ~25 % of the frames it
        takes are older than vrlink's last submit. Drawing vrlink's last frame instead (each frame buffer tagged by the
        shim, read by the layer) changed nothing: 2.8 px against 2.7 px, A/B on the same run. So those frames go out
        with their own pose; not kept.
      - The shim's texture handles are `fd << 32 | vrcompositor's pid`, the fd vrcompositor got for each of vrlink's
        buffers; it duplicates and closes it, so that number names nothing later.
    - Left (docs/todo.md): what makes a long-running system bad. vrcompositor leaked a `sync_fence` fd every frame and
      slows down (64-71 -> 55 fps in 90 minutes, swap in use). The leak is fixed (PR #4, merged 2026-11-15):
      vrcompositor's vblank thread registers display events with fences it waits on at once, gets a timeout as the
      layer has not signalled them yet, and never destroys them, while each fence the layer submits holds a
      descriptor; such fences now come from a pool of 16 the layer reuses (quest1_display.c, `evnopool` in
      /tmp/quest1-layer turns it off). Tested on main: 13-16 `sync_fence` descriptors for 7 minutes with the pool,
      ~58 more a second without, the same frame rate.
    - 2026-11-13 evening (user, on a fresh system: "it still trembles"). The bench widened, all clean: both eyes
      (the same error, no disparity between them); a 4 cm sideways sine (vrcompositor re-projects the stream with
      vrlink's depth, in step with the world marker, < 0.5 px off); 190°/s (a smooth 3.4 ms lag in the wide views, the
      same with vrlink stopped: vrcompositor's own re-projection, not the stream); and the user's recorded head
      (`replay-head-monado.patch`: 85 s of Meta's poses fed to Monado's input, prediction included), stream next to
      the world marker within 5 px. Every picture was in the right place: the jumps were in when they were shown.
      Monado's log of the user's test: 53-65 frames a second on the panels, ~17 commits a second after their vsync,
      each a frame shown a period late. The warp's CPU time went to reading the HUD's meshes from write-combined
      memory whenever a head-locked overlay showed, as during every stream (docs/direct-scanout.md, 2026-11-13
      evening). Fixed: no late commit with a stream and a HUD.
    - 2026-11-13 night (user: still trembles; a fast vibration as the head turns, and at each heartbeat while still;
      more when leaning; the dashboard stays put, the PC's own VR view trembles a lot). A second marker drawn by the PC
      (`tools/headset-dev/pcmarker.py`, a world-locked overlay of the PC's SteamVR, in the stream) next to `q1marker`,
      the headset still on the table, and the pose vrlink gives the PC changed by the shim
      (`pose-knobs-vrlink.patch`):
      - A fixed turn (3°, 10°) of the pose the PC renders with: B stays at 0 px. A turn that changes, a yaw sine of 1°:
        0.5 px at 0.25 Hz, 1-1.6 px at 1 Hz, 2-5 px at 3 Hz, over 25 px at 8 Hz; random each read (±1°): 9-12 px rms.
        vrcompositor corrects the picture for its pose as far as that pose changes slowly; a change from one frame to
        the next shows as it is (about the pose's change over ~25 ms).
      - It is not the pairing: each picture follows the pose vrlink submits with it within 0.007-0.01°, in the inset
        and in the wide view (the picture's shift in the decoded frame against the submitted pose's yaw, one frame off
        gives 7 px). Nor the layer's choice of frame: drawing vrlink's last frame instead of the one vrcompositor took
        (it took an older one 20-42 % of the time): 9.8 / 9.9 / 8.5 px rms, 100 snapshots each, interleaved. Nor push
        constants or `vkCmdUpdateBuffer` (the stream's pose is in neither: mapped memory).
      - On a smooth motion the PC's prediction is right and nothing shows (the earlier benches). Worn, the PC predicts
        ~90 ms ahead (5.9° of picture for a 60°/s rate) from the angular velocity: its noise and the heartbeat's jolts
        make the pose rendered with change from frame to frame, and that shows. So the shim low-passed the angular
        velocity it gives vrlink (40 ms; user, blind A/B worn: less than none, 20 or 100 ms; removed 2026-11-17, item 15). Offline on the user's
        recorded head (Meta's poses, the PC's prediction simulated): the shake above ~10 Hz falls as the filter gets
        slower (0.34° rms raw, 0.30° at 40 ms, 0.28° at 100 ms) while the error that follows the head's turns grows
        (the stream swims): a trade-off only, an adaptive (one-euro) filter barely better.
      - Position: vrlink submits no depth (the depth flag on, the depth texture null), so vrcompositor re-projects by
        rotation only. A position 5 cm off moves B 21 px (the full parallax at ~1.8 m); the submitted pose carries
        it. Worn, the PC's 80 ms position prediction is off by 1.9 mm median (p99 7 mm, ~1-3 px at 1.8 m).
      - Where vrcompositor keeps the stream frame's pose (2026-11-14, `tools/headset-dev/vrc-trace-layer.patch`, the
        pose sent to the PC turned by a 2° 2.3 Hz sine, the submitted poses following it at 0.99 of a pure sine): in
        none of its `vkCmdUpdateBuffer` data (the 624-byte overlay uniforms, the 800/120/272/1440/9600-byte ones: no
        component at 2.3 Hz), no push constants, no descriptor writes while it runs (its sets are written once, no
        dynamic offsets). Its only `vkMapMemory` mapping is the 256 MB ring. Its uniform buffers (each with a small
        memory of its own, 192-2816 bytes) are filled by `vkCmdCopyBuffer` from host-visible staging buffers, 2800
        bytes into the 2816-byte one and 400 bytes into others at every frame; that staging is not mapped through
        `vkMapMemory` (`vkMapMemory2` presumably, hooked by the patch but not yet run). Next: read those copies'
        data under the sine; the field that follows it, and which submit's pose it holds at each frame, tells what
        vrcompositor pairs with which picture.
      - 2026-11-15, the test that shows the trembling (`tools/headset-dev/stepsnap.py`): the headset still, the pose
        sent to the PC stepped by 1.5° of pitch back and forth, each step waited for in vrlink's submits, then a
        snapshot 0-40 ms later; the horizon of the PC's scene measured. 12-22 ms after a step, 37 of 39 snapshots were
        18 px off, the whole step; none after 25 ms. So the frame shown after each change of the pose goes out with
        the picture of one submit and the pose of another (cause and fix below). With a pose that changes at every
        frame, as on a head, that is every frame: the vibration. ±1° of random
        yaw shook the scene's floor by 7.7-9.6 px rms the same way. Pitfalls met: regions on an overlay measure
        nothing (the headset's dashboard, which `quest1-frame restart` opens, and the PC's overlays stay at 0 px); a
        frame vrcompositor shows again when vrlink stops looks like a live one; vrlink's process is `vrlinkrunthread`
        in `ps` once it runs.
      - The 2800-byte uniforms (their host memory mapped by the layer itself: vrcompositor maps it in no way the layer
        sees): per eye, at floats 44 and 156, the eye's pose (vrlink's submitted head pose moved by ±IPD/2,
        column-major), the same again, then its inverse twice; the 400-byte ones hold the headset's eye poses. Their
        copy into a device buffer, at the end of each frame's commands, is not what the distortion reads: a pose
        turned by 3° written there moved nothing, while the same written into the host memory moved the stream by
        3° (36 px), even with that copy replaced.
      - The cause (2026-11-16): vrcompositor writes the stream's pose into that host memory at the start of each
        frame, before it takes vrlink's frame (1409 of 1411 frames: the same bytes there and at the end of the
        recording), and its distortion reads it there, through a uniform buffer in that memory, when the GPU runs
        the frame: one buffer for every frame, no double buffering. The GPU runs a frame well after vrcompositor
        recorded it (~12 of 14 ms busy) and vrcompositor has often written the next frame's pose by then, so the
        frame after each change of the pose went out with the next pose. vrlink's frames are right: in vrlink each
        decoded picture's horizon moves at the same submit as its pose, at every step (a test probe in the shim).
      - The fix (quest1_modifier.c "The stream frame's pose", quest1_rpmerge.c `qsp_bind`): when vrcompositor binds a
        descriptor set that reads a uniform buffer in that memory (2 a frame, one an eye), the layer binds a copy of
        the set whose descriptor reads a snapshot of it taken there, in the command buffer's own staging (the
        `ub_*` arenas, kept until the command buffer is begun again). The memory is found as the source of
        vrcompositor's 2800-byte copy. `stepsnap.py`, pitch steps of 1.5°: the frames shown 0-25 ms after a step,
        0 of 19 and 0 of 14 off with it, 16 of 17 off by the whole step without it (`nostreampose` in
        /tmp/quest1-layer); later ones 0 of 41 and 1 of 46 (a 60 px miss, the search's edge). The frame rate is the
        same either way (55-57 fps with the stream). It needs the render pass merge (quest1_rpmerge.c, on unless
        `nomerge`) for its descriptor pool. The user, blind A/B worn the same night: without it "it still
        trembles", with it "it's a thousand times better, it doesn't tremble at all any more". Things tried first that did not do it, kept in case: giving the device
        copy the picture's pose; drawing the picture whose pose the host memory held when the copy was recorded;
        recording that copy as a `vkCmdUpdateBuffer` of what the memory held then (all no change, since the device
        copy is not read). Drawing vrlink's last frame instead of the one vrcompositor took makes it worse (the
        layer's choice comes before vrcompositor's pose).
      - SteamVR 2.19.3 (2026-11-17): the trembling came back (user, worn). 2.19's vrcompositor writes that memory
        later, after it bound the sets and just before it submits the frame, with the pose of vrlink's last submit
        at that moment, while the picture is vrlink's last submit before the layer's copy, earlier in the frame. When
        vrlink submitted in between, the bind's snapshot holds the pose of the frame before: at 8 steps of the pose,
        the picture (its horizon read at the copy) went with the bind's pose 4 times and with the submit's 4 times.
        The fix: the shim publishes each submit's head pose, time and frame buffer index (`/dev/shm/quest1-vrlink-poses`,
        quest1_views.h `q1_poses`); the layer finds the picture's submit at the copy (`qsp_picture`: by the frame
        buffer, since "the last submit before the copy" was wrong ~10 % of the time) and at
        vrcompositor's submit keeps whichever snapshot has that pose (bind or submit), or, when neither has it, writes
        the eye poses made from it into the snapshot (`qsp_repose`). The layer's log gives the counts once a minute
        (`stream: ... the picture's pose was the bind's N times, the submit's N, made from them N ...; pictures found
        by their frame buffer N, as the last submit N`). `stepsnap.py`, pitch steps of 1.5°: 0 of 52 and 0 of 60
        pictures off, 4 of 40 without it; ±1° of random pitch at every pose read (`/tmp/q1-posenoise` of
        pose-knobs-vrlink.patch): 2.5 px rms instead of 7.2. User, worn: "it doesn't tremble any more, almost";
        still under load, which was the decoder's clock (next item).
      - Which frame buffer a picture is (2026-11-17, later): first learnt per NV12 image from the copies (votes for
        vrlink's last submit before each copy). Worn, half the pictures stayed unknown, more with the dashboard open
        (vrcompositor busier: the copy further from the submit), and a stream restart brought new buffers at the old
        images' handles (votes now fade). Exact instead: the shim publishes vrlink's pid and its own fd of each frame
        buffer (the dma-buf it queues to the decoder, `q1dec_client_fd`), and at each NV12 import the layer compares
        that dma-buf with them across the two processes (`kcmp(KCMP_FILE)`; same user, no pid namespace between
        them), again once a second until vrlink has queued it. The handles vrlink submits are no help: their fds
        are vrcompositor's shared memory files, not the buffers. A minute with the stream: 485 of 486 pictures found
        by their buffer. User, worn, dashboard open or not: "it nearly doesn't tremble any more". Left: a strong
        tremble for a moment when the headset is put on (9 to 72 fps), docs/todo.md.
      - The decoder's clock (2026-11-17): as the 2.19 streams started, the kernel logged "Failed to set clock rate:
        -19" once and venus's core stayed at 200 MHz of 533 for the whole session (`/sys/kernel/debug/clk/
        video_core_clk_src/rate`), turbo asked for or not: decoding took 76 ms a frame (p50, the PC's
        vrlink_aftm CSV) instead of 12-17, every frame late. The driver sets the clock again only when a control
        changes (V4L2's control framework skips a write of the same value), so the shim switches the perf level to
        nominal and back to turbo every 2 s while a low-latency client takes frames (`keep_clock` in
        quest1_vdec.c): 533 MHz again, decode p50 12.2 ms, p90 17.5.

14. **Controller buttons** (2026-11-16). vrlink forwards a controller's buttons and axes to the PC only if the
    controller's type reads `frame_controller` (vrlink.bin 0x563b0: each frame it reads Prop_ControllerType_String into
    a 1024-byte buffer, else "Unsupported Prop_ControllerType_String"). The identity it sends the PC reads the same
    property into 128 bytes. So the shim answers `frame_controller` to the 1024-byte read only. vrlink then needs the
    hand's legacy controller state (GetControllerState must succeed, nothing is sent otherwise): the driver selects a
    `vrlink.client` legacy binding of ours (`quest1_touch_vrlink_bindings.json`, the Frame's legacy layout). SteamVR
    ignores a driver's per-app default binding when the app's manifest has bindings for other controllers (vrlink's
    Knuckles one was converted instead): the driver saves the choice as the bindings UI does, in steamvr.vrsettings
    `vrlink.client/oculus_touch_250820_CurrentURL_legacy` (the key ends with the binding's category, `_legacy` for an
    app without actions; vrserver builds it at 0x230600). vrlink finds the controllers through
    `GetTrackedDeviceIndexForControllerRole`: asleep controllers give -1 and nothing is sent.

    The values themselves do not come from that state: vrlink reads each control by its Frame path through IVRPaths
    (StringToHandle once, then ReadPathBatch each frame; 0x54a18 buttons, 0x55840 axes): right a, b, x, y, menu; left
    dpad_down, dpad_right, dpad_left, dpad_up, view; both thumbstick, grip, bumper, trigger, system, thumbrest. It sends
    them in slots in that order, and the PC's driver_vrlink fills the controller games get from the same slots in the
    order of the identity's type (Windows driver_vrlink.dll: 0x180a16385 for `oculus_touch`, 0x180a16dcb for
    `frame_controller`). The two orders differ: the Frame's stick x, stick y and trigger slots are the Touch's trigger,
    stick x and stick y; its y and dpad_up slots the Touch's stick click; its x and dpad_left touch slots the Touch's
    trigger touch. Seen by the user (2026-11-16, worn): the sticks did nothing (our controllers have no `thumbstick`
    path), X and Y did nothing (no `dpad_*`), and the trigger moved the stick up on the PC's controller model (the
    Frame's trigger slot). Fixed in the shim: vrlink's `IVRPaths_002` gets a StringToHandle that answers each Frame
    path with our Touch control the PC reads from that slot (`input_paths` in quest1_vrlink.c).

    Test (no one needs to wear the headset; the controllers can sleep): `tools/headset-dev/vrlink-buttons.py`, run on
    the PC during a session, presses each Touch control through driver_quest1's simulated press
    (docs/controllers-native.md) and checks the PC's render model of the controller (the component that moves or turns
    touched/pressed: what games get). 2026-11-16: all 24 as expected (A, B, X, Y, menu, triggers and grips with
    their touches, sticks on both axes, stick clicks and touches; the right Oculus button stays on the headset). The
    model draws no touch for A, B, X and Y, so those four touches are read from the slot layout only. Again 24/24 with
    Steam in Frame mode (device type 5001, docs/frame-mode.md). While SteamVR's dashboard is open on the headset it
    keeps the controllers: vrlink's GetControllerState fails and nothing reaches the PC (as on any SteamVR headset;
    closing it with the system button gives them back). vrlink tells the PC the dashboard's state
    (`VTE_DRIVER_SYSTEM_FLAGS` 1 1 1 open, 0 0 0 closed, in its log); the test reads it there, because a new OpenVR
    client (vrdash) connecting opened the dashboard again within a second (2026-11-16).
    Checked worn by the user (2026-11-18): the controllers' buttons reach the PC's games.

15. **The PC's prediction "bounced"** (user, 2026-11-17: on a sharp turn the black edges and the user's own avatar
    head in VRChat visibly overshoot and come back; the controllers a little too). The shim's 40 ms low-pass of the
    angular velocity (item 13, 2026-11-13) was the cause: the PC predicts ~90 ms ahead, and a delayed rate keeps the
    prediction going after the head stops (and short when it starts). It was there because vrcompositor did not
    correct fast changes of the frame's pose; since 1efbd78 it corrects them exactly, so the rate goes as measured.
    - Bench, no one wearing the headset (`tools/headset-dev/pred-log-vrlink.patch` in the shim,
      `replay-head-monado.patch` in Monado, the panels on): the user's recorded head (85 s) replayed at Monado's input
      during a stream, each submitted frame's pose against the head's true pose after the submit (`predfit.py`; a
      constant rotation between the two spaces fitted out). Same 84 s of the recording each (2026-11-17):

      | angular rate | frames match the head at | error at submit+30 ms (rms / moving / p99) |
      |---|---|---|
      | as measured | submit + 20 ms | 2.53 / 3.66 / 8.8 deg |
      | low-passed 40 ms | submit + 10 ms | 3.93 / 5.73 / 13.2 deg |

      A frame is shown ~25-30 ms after its submit (vrcompositor takes it at its next frame, ~7 ms on average, and
      predicts ~21 ms to the panels): the PC's prediction now lands within ~10 ms of that. Offline on the same
      recording, the frame-to-frame shake grows by ~10 % without the low-pass; the headset corrects it.
    - Left: the rest is the latency itself (the error grows ~0.6 deg rms per 10 ms of horizon): docs/todo.md.

16. **Black flashes: logged where they would come from** (2026-11-17). Not reproduced on the table under the user's
    load (desktop mode, 500 MB more taken, load 19): no black picture, no gap, no empty submit (a test probe on every
    submit). The shim now logs, with the time of day, in the journal (`quest1_v4l2: vrlink: HH:MM:SS.mmm ...`): a gap
    of more than 100 ms between vrlink's pictures (a freeze, re-projected), empty submits passed on (no picture for
    200 ms: no stream drawn), and black pictures (every sample of the decoded atlas at most 24; video black is 16).
    The picture's luma is read on a 512-sample grid by a `writev` of those bytes into a pipe, not through the
    pointer: the decoder's thread may unmap a buffer meanwhile, and the copy then fails instead of crashing vrlink
    (which takes Steam with it); `process_vm_readv` cannot read these mappings (EFAULT). Checked on a session: Aurora
    reads means of 29-53, the start's empty submits and slow pictures are logged as one line each.
    - The VRChat loading skybox (user, 2026-11-17, photo: the world's picture only inside a rounded rectangle, the
      shape of the sharp inset, the grid around it, black between): vrlink forwards no skybox to the headset (no such
      code in either side's binaries), so the PC's compositor drew it into the inset only. Not reproduced with the
      PC's default environment (both views drawn). Open (docs/todo.md).
    - Worn the same day (VRChat): runs of 19-69 black pictures as VRChat started on the PC (its own black screens),
      single ones later. The probe also logs pictures with no chroma (green); the green stream the user saw that day
      was vrcompositor's simplified shader instead (holo-frame-mode.sh, "The distortion shader" below).
    - SteamVR 2.19 (2026-11-17): the headset dropped the stream's datagrams (UDP `RcvbufErrors`, 18,644 in 35 min)
      and the PC logged "Bad link event"s and `ClientRxLoss`, then held its encoder back; when the dashboard opened,
      a second without a picture (a black flash). 2.19's vrlink receives in threads of its own (`RXT<address>`) that
      ask for nice -10 only (RealtimeKit cannot place them), and its sockets for 1 MB of buffer (~33 ms at
      160 Mbit/s). The shim makes those threads SCHED_FIFO 40 like vrlink's other network threads and raises the
      buffers to 8 MB (`setsockopt` of vrlink's). Next session, 5 minutes: its sockets dropped none
      (`/proc/net/udp`); the system's counter still grew by ~2,000 over the 30 min and five stream restarts around
      it, not attributed (other sockets, or the sessions' starts).
    - Multilink: with the headset on the PC's USB cable (usb0, the development link) vrlink receives the whole stream on
      both links, 141 Mbit/s over USB and 145 over Wi-Fi, ~0.5 core of receive threads and USB interrupt work. Kept:
      the user wants Valve's multilink as it is.
    - 2026-12-04, worn: Monado's log had the proximity sensor bouncing while the headset sat on the user's head
      ("headset removed", then "headset worn" 0.3 s later, a few times a minute with the dashboard open), and Monado
      turned the panels off at once on each: a black flash each time, and late commits as the panels came back. Fix
      (Monado, `comp_window_mdp.c`): a removal is acted on only once the sensor has stayed uncovered for 1.5 s; a
      covered reading turns the panels back on at once as before. The shorter ones are logged ("proximity uncovered
      for N ms while worn: ignored").
    - Same session: opening Steam's pages in the headset's dashboard froze the whole headset for a moment (the
      tracking service logged frames arriving late). vrcompositor created 20+ distortion pipelines in a burst and the
      layer logged "more than 32 distortion pipelines": its tables for the twins without the chroma key and for the
      insets held 32, so the newer pipelines ran without the insets and with the key's code. The tables now hold 128
      (the room view's table too, from 48). Checked: no warning since, stream and dashboard up; Steam's pages opened worn: pending.
    - Same day, worn with passthrough on: the PC's overlays vanished for a frame now and then. A probe in the layer
      (512 luma samples of each decoded picture, test build) caught one at 13:35:56.8: a keyed picture with 3 samples
      off the key colour after one with 173, so the picture came to the headset's compositor without the overlays
      already decoded that way; the room view's pipelines and vrlink's submit flags stayed steady through it. Open:
      whether the decoder or the stream gives such pictures (docs/todo.md).

### Decoding: every frame "DecodeSlow" for the PC (2026-11-20)

The PC's `driver_vrlink.txt` put "DecodeSlow" on nearly every frame (1,060-1,075 of ~1,075 every 15 s), and its
`vrlink_aftm_*.csv` gave 19.3 ms from vrlink queuing a packet to taking the frame (p90 38, p99 119) for the 1024x4096
Main10 stream, against a frame every 13.9 ms. Venus was at its top clock (533 MHz, `video_core_clk_src`), its DDR
vote ~4.9 GB/s, the instance's operating rate 90 (the "fps: 15" of its debugfs `info` is not what the load uses).
ftrace (`msm_vidc` buffer events, `v4l2`/`vb2` dqbuf, default buffer size) split the 19 ms:
- the firmware, from the packet (ETB) to the frame (FBD): 13.2 ms (p90 13.8), little more for big frames (12.6 ms at
  68-179 kB, 13.7 at 222-274 kB);
- from the FBD to vrlink's DQBUF: 4.2 ms (p90 10.3, max 23.5). Two causes:
  - vrlink's decoder thread (`V4L2MediaThread`) is a normal thread in 2.19, on CPUs 4-7 at a load of ~16: it waited
    for a CPU. The shim makes it realtime (FIFO 39, `quest1_vrlink.c` rt_threads): 2.4 ms (p90 2.9, max 3.8).
  - the remaining ~2.1 ms were inside the DQBUF: venus's driver invalidates a cached ION frame from the CPU caches
    (`output_buffer_cache_invalidate`, 6 MB), and vrlink's frames were cached gralloc buffers (usage "CPU read
    often"). Gralloc's private uncached bit makes them uncached (`QNV_AHB_USAGE`, quest1_modifier_extfmt.c; "CPU read
    rarely" or no CPU usage still gave cached ones): 0.2 ms (p90 0.3, max 1.1).

Result, same PC, same stream, panels on with nobody wearing it: the PC's packet-to-frame 13.0 ms (p90 13.9, p99 17.7)
instead of 19.3 (38, 119); "DecodeSlow" on 48-192 frames every 15 s instead of all of them; the picture checked in a
cropped snapshot, no black or green picture in the shim's log. Left: the firmware's 13 ms itself (an 8-bit stream
skips the split mode's two outputs, ~1.5-2 ms in the 2026-11-11 measures, but it is the PC's `driver_vrlink` "10bit"
setting: the user's call), and the ~50 ms from the decoded frame to its display ("Submit Illumination").

The strong lags of 2026-11-17 (the video gone, the sound far behind, back, gone again): in that session's CSV the
network delay and vrlink's ping climbed to ~1,000 ms in three episodes of ~6 s in the first 25 s, with "ClientRxLoss",
"PingSpike", "StreamReset" and "AudioClientDrop" in the PC's log. A ceiling that flat is a queue, not the radio:
~1 s is what the 8 MB socket buffers (item 16) hold at that bitrate, so the receiving side fell that far behind,
with the decoder at the edge of its budget (DecodeSlow on every frame, the PC's frame rate rising and falling). Not
reproduced yet with the faster decoder.

### The decoder's time, measured again (2026-12-02)

Worn that day (Beat Saber, Google Earth VR, the dashboard), the PC's `vrlink_aftm` put the decode (packet queued to
frame taken) at 16 ms p50, against 12.5-13 on the table, and the PC's session totals put "DecodeSlow" on most frames.
Where the time goes, table, 10-bit stream at 1024x4096 (the PC's default, which stays: the 10-bit path has to be the
good one):
- venus itself (ftrace `msm_vidc` ETB to FBD of the same timestamp, `vidcfw.sh`-style pairing): 12.6-13.1 ms p50, p90
  13.7; ~10 ms plus ~1.5 ms per 100 kB of packet (10.9 ms at 50-100 kB, 13.0 at 200-250 kB, 14.0 at 250-300 kB);
- from the FBD to vrlink's DQBUF: 0.22 ms p50 (p99 1.8): nothing left there since 2026-11-20;
- venus at its top clock (533 MHz) for the whole session; its DDR vote at the device tree's cap
  (`venus_bus_ddr` 4,946,000 kB/s, `qcom,bus-range-kbps`), and the DDR at its top anyway (`bimc_a_clk` 1804 MHz,
  `cpubw` on `performance`); the SteamVR dashboard shown or hidden every 6 s: 12.7 ms p50 in both. No clock error in
  the worn session's kernel log; vidc's thermal level 0 (its thermal handling aborts sessions, it lowers no clock).
- `vdectest` (now `-f tp10`, `-D <DPB format>` and turbo with `-R`) on an NVENC Main10 1024x4096 clip at 160 Mbit/s
  CBR with noise (~240 kB a frame), the stream stopped: flat out 117.8-118.4 fps in split mode with linear NV12 (what
  the shim does), 118.2-118.4 with NV12 UBWC as the secondary output, 120.2-120.3 in primary mode with TP10 UBWC
  frames (no second output at all). Paced at 72 fps, 16.2-16.4 ms from packet to frame in all three.

So venus has room in throughput (one frame every 8.5 ms when they queue, against one every 13.9 ms), and the ~13 ms is
one frame's way through its pipeline (its stages overlap across frames, not within one). Taking the 10-bit frames
themselves into the layer (TP10 UBWC sampled by the GPU, no split mode) would save 2 %: not worth the change. The
16 ms worn is heavier frames (the noise clip, at the same bitrate, takes 16 ms per frame) or packets queued behind
each other after a receive stall ("Stalls of 1-3 s worn" below); the decoder's modes offer no lever.

### The head's rate brakes with the head (2026-11-21)

The PC predicts the head at the rate the shim gives (vrlink's raw pose) for its horizon, which changes from session to
session (30-97 ms in the PC's `vrlink_aftm` logs that day): as the head stopped, the frames went past it and came back
(the user: "it bounces"). The shim now gives, while the head brakes, the rate that turns it as far as a constant
deceleration takes it before it stops (`brake_rate`: the rate's slope over 20 ms along the turn, doubled; the rate at
0.9 of the measure).

- Measured in the stream without wearing the headset: the user recorded 45 s of sharp turns and stops worn (from
  q1trackd's shared memory), and a test build of the shim gave that head to vrlink in place of the real one
  (`tools/headset-dev/pred-log-vrlink.patch`); each frame's pose against the head 30 ms after its submit (when it is
  shown). Same session, the rate as measured against the braking: past the head p99 13.5-15.1 -> 2.9 deg, error rms
  5.6-5.9 -> 5.5 deg. Another session: 10.8 -> 1.8-1.9, error 8.1 -> 6.3-6.7. Ordinary motion (85 s): error 2.4 ->
  1.4 deg rms, past p99 3.1 -> 1.2-2.0 (with a 10-15 ms earlier pose time).
- On average the frames match the head at their submit, ~30 ms before they are shown. Giving the pose a time 10-15 ms
  earlier (the PC predicting further) cut the error by another 10-20 % but brought the bounce back in a session with a
  long horizon (p99 6.5-9.6 past): not kept. The rate x0.7: no bounce at all, but the frames 30 % further behind.
- Offline on the recordings, a constant-acceleration rate (extending it as well) halved the error but shook 2-3 times
  more; in the stream the braking did not add shake measurably (the bounce's back and forth went).

### Session start: the stream's size kept across sessions (2026-11-21)

Each Steam Link VR session is a new vrlink process. Its first decoder never knew the stream's size: the shim set its
own CAPTURE up at 1920x1088, then at the stream's size in split mode (10-bit), ~1.5 s with the packets held while
~250 MB were allocated, and vrlink's `CheckStuck` (no frame for 800 ms) reset the decoder: a hard reset of 1.6-7 s,
after which the second decoder took the quick path (the size known in the process). The first frame came 6.7 s
after vrlink's start on a quiet headset, 12-18 s under memory pressure.

- The shim keeps the size in `/dev/shm/quest1-vrlink-stream-size` (vrlink only; gone at reboot) and a new vrlink's
  first decoder takes the quick path. Not at once: given within 10 ms of the decoder's creation, vrlink crashed in its
  `CaptureSetup` (its Vulkan device not made yet). At the first packet it was safe but lost the PC's first I-frame
  (packets are given back until the client's CAPTURE streams), so the stream began 1.2 s later, after a reset anyway.
  So it is given at vrlink's first submit to vrcompositor, which comes before the PC's first packet.
- Measured: 6 session starts, 5 without a reset, the first frame 3.8-4.5 s after vrlink's start, Wi-Fi receive
  buffer failures 0 in most of them (thousands in some, as before). The one reset left: the 10-bit stream's first
  sequence makes the references (~127 MB), 1.1 s under memory pressure. Making them before the first packet (the bit
  depth kept too) was worse (1.5-2.4 s: the driver, whose bit depth starts at 8, made them again).
- A wrong size kept (the PC's width changed): the firmware's "insufficient" at the first sequence, the client's
  CAPTURE made again at the right size, one reset (checked with 960x3840 kept for a 1024x4096 stream).
- The layer's pool of vrlink's frame buffers: a take while the 16 made ahead are still being made waits for the next
  one (otherwise one buffer more per take, unused for the session), and pooled buffers of another size are released
  (after the size change above, the 16 of 960x3840 had stayed, 90 MB). vrlink holds 16 NV12 buffers (96 MB) after
  every start measured.

### The stream's width changed during a session (2026-12-02)

User: a stream started at 960 is fine, but moving the PC's Steam Link resolution slider during a session froze it,
then it trembled, and the next moves broke the picture. Reproduced on the table with the PC's
`driver_vrlink/streamFormatWidth` set live through `IVRSettings` (what the slider does), with snapshots:

- **A smaller stream went unnoticed.** Going up (960 -> 1024) the firmware's frame buffers are too small, its
  "insufficient" event carries the size and the client gets its SOURCE_CHANGE. Going down they suffice: with
  `CONTINUE_DATA` (set at boot, see "Session start") the driver goes on by itself and its "sufficient" event carries
  0x0; its CAPTURE format keeps the old size too. The shim took it for "nothing changed", vrlink never reallocated, and
  the 960x3840 frames were read with the 1024x4096 layout (snapshot: chroma blotches, parts of the atlas at the top
  and bottom). The shim now reads the coded size of each HEVC sequence parameter set it queues (`hevc_sps_size`, the
  first 512 bytes of a packet) and takes it at a size-less "sufficient": 1024 -> 960 and 960 -> 832 then go the same
  way as a larger stream, 0.7-0.9 s without a picture, the picture right in the snapshot.
- **The frame buffers known by their fd's number.** When vrlink makes new frame buffers, the kernel hands the new
  dma-bufs the numbers the old ones freed. The shim adopted a buffer again only when the number changed, so it could
  go on decoding into an old buffer it kept alive; it now compares the files (`kcmp`). The layer learnt each NV12
  image's buffer once, against the shim's table of vrlink's fds (`q1_poses.fd[]`), whose numbers had moved: pictures
  stayed paired with another buffer's poses, the trembling (the minute after the user's change: 3,952 pictures with
  their pose made up, 0.90 degrees away, against ~30 at 0.05 normally). The shim now counts the table's changes
  (`fd_gen`) and the layer keeps its fd of each image and learns it again when the count moves (and closes it when
  vrcompositor frees the import's memory). After 1024 -> 960 -> 832 live: no picture unknown, every picture found by
  its buffer, poses made up 0.06 degrees away (the head still). Checked worn by the user (2026-12-08).

### The PC's problem counts, and the stream's end (2026-11-30)

The PC's `driver_vrlink.txt` sums the session's frames every 15 s (`[ProblemAttribution] N frames, outcomes: ...`,
each outcome with its causes), and writes the session's totals to `vrlink_pa_<date>.json`: a quick health check of
any past session, the user's included, without the headset's logs (these go at its next boot).

- "Mispredicted" is most frames: 92 % with the panels off at 72 fps (2026-11-29 and 30), ~50 % with the panels on
  (62 fps), 25-88 % in the worn night of 2026-11-17, so not new with the 72 fps of the panels-off stream. In the
  session's `vrlink_aftm` CSV the shown time against the PC's predicted one ("Submit Illumination" - "Predicted
  Display") is within +-7 ms (p50 -0.5 ms panels on), and the share past 2-3 ms matches the count: frames shown a
  few milliseconds off the PC's guess, the phase of the 72 Hz vsync (with the panels off, Monado's 14 ms polled
  ticks). About 1 degree at 300 deg/s: not the over-prediction felt worn.
- The rest with the panels on is "NotDisplayed" (15-25 %): vrcompositor at 62 fps for the PC's 72 (GPU, see
  docs/todo.md).
- Ending the stream from the PC (its SteamVR closed): vrlink exits ~4 s later, no crash, Steam stays up, and the
  headset goes back to 9 fps with the panels off. `StopStreamingSession` wants the session's ID
  (`unStreamingSessionID`, the host's own streams to remote devices): without it, it throws and nothing stops; the
  client side (`SteamClient.Streaming`) only has `CancelStreamGame` for a launch in progress.
- vrlink ended by SIGTERM mid-session (its main thread is `vrlinkrunthread`): gone in 1 s, no crash (`q1-core`
  logged none), Steam and SteamVR up, the headset back to 9 fps, and a new session started at once without
  restarting Steam. On 2026-11-16 that killed Steam (SEGV, webhelpers SIGBUS) and Steam started no new session until
  restarted: gone with vrlink's exit fix of 2026-11-21 (it ends at exit() before its libraries' destructors).

### Stalls of 1-3 s worn: the Wi-Fi's interrupts on a tracking CPU (2026-11-30)

The user's "big lag": the stream goes, the headset falls back to its own home with vrlink waiting, the sound plays
half a second, stops half a second, and so on; by itself in VR, sometimes almost constantly. Caught in a long
Wi-Fi-only session (UDP on `usb0` dropped with iptables on the headset; Beat Saber's menu; a 5 s logger and a 0.5 s
receive probe writing to `/userdata`):

- Only while worn. On the table, 45 minutes streaming: no link stall over 1 s. Worn for ~25 minutes: the PC logged
  "Bad link event: d=1419 / 642 / 669 / 971 / 2580 / 1701 / 3010 ms" (`driver_vrlink.txt`), its frames
  `NotReceived` with `ClientRxLoss` and `PingSpike`; the headset received a sixth of the usual datagrams
  (`/proc/net/snmp` InDatagrams), with no `RcvbufErrors` (nothing dropped at the sockets: the packets never got
  there), and the shim logged up to 853 empty submits (12 s without a picture). vrlink's audio jitter buffer
  underflowed and faded in and out, the half-second sound. One stall then lasts ~12 s instead of 2: the headset asks
  for a retransmit the PC no longer has ("retransmit request for unknown message", tens of times) and resets the
  stream four times in half a second. That recovery is vrlink's own; the stalls start it.
- The cause: every device interrupt lands on CPU 0 (affinity 0-7, the GIC delivers to the first CPU), the Wi-Fi's
  copy engines too (`WLAN_CE_1`, `WLAN_CE_10`: ~500 a second in a stream), and CPU 0 is one of Meta's tracking CPUs
  (device/holo-cpuset.sh). Receive work that runs long goes from the interrupt's softirq to `ksoftirqd/0`, a normal
  thread, and tracking's realtime threads take that CPU (IOTcam FIFO 48 at ~70 % of a core on the table, more worn
  with the controllers tracked; the kernel's RT_RUNTIME_SHARE lets them borrow the other CPUs' runtime, so not even
  the 5 % left to normal threads is kept). Shown on the table: a FIFO 45 spinner on CPU 0 for 3 s cut what `wlan0`
  received from ~8,300 to 1,500-4,800 packets per 0.5 s, `ksoftirqd/0` waited 780 ms more, vrlink logged a missing
  picture and its audio underflowed. Not the headset's Wi-Fi power save (off), not scans (no scan result since the
  association), not memory (no allocation failure, the same available memory through the stalls).
- Fix: `q1-cpuset` puts the Wi-Fi's interrupts on CPU 7 (`IRQS`, at each of its passes: they exist only once the
  modem's firmware is up). The same spinner then: 7,900-8,700 packets per 0.5 s, nothing missing. Left on CPU 0 for
  now, one change at a time: the video decoder's (`msm_vidc`), the GPU's, the display's and USB's interrupts.
  To judge worn: whether the stalls still come in a long session.
- 2026-12-02, worn, Wi-Fi only (~40 minutes): stalls of 3.6-9.5 s came back, the user on the dashboard and Steam;
  the same picture on the headset (the received datagrams fell to a sixth with no socket drop, then vrlink's "too many
  packets were missing even to retransmit" and its reset loop for up to 9.5 s). `ksoftirqd/7` had waited up to
  360 ms at once (`wait_max` in `/proc/<pid>/sched`), behind vrlink's threads that the shim makes realtime (FIFO
  36-40) and PipeWire's data loops (FIFO 83-88), all allowed on CPU 7. Tried and dropped:
  - `ksoftirqd/7` SCHED_FIFO 45 (q1-cpuset): on the table 2 receive dips (wlan0 under 30 % of its running median for
    150 ms and more, sampled every 50 ms, the dashboard opened and closed every 10 s) in 95 s before, none in 220 s
    after, `wait_max` 0.4 ms; but 75 s later the Wi-Fi's firmware stopped answering ("WMA_DELETE_BSS_REQ timed out,
    triggering recovery", every scan -16 after it) and only a reboot brought it back. Not proven to be the cause;
    reverted at once all the same (a firmware hang ends every session).
  - vrlink's realtime threads kept off CPU 7 (affinity 4-6, set live): 4 runs of 95 s alternated with the stream
    running, 4-7 / 4-6 / 4-7 / 4-6: 0 / 0 / 0 / 1 dip (400 ms), `ksoftirqd/7`'s longest wait 20-60 ms in both. No
    difference.
  - `ksoftirqd/7` at nice -20 (still a normal thread, set live), alternated with nice 0: its total wait 15.8 / 17.3 s
    per 95 s at nice 0, 10.3 / 9.1 s at -20 (CPU 7's normal threads were most of its wait: 22 s per 95 s with vrlink's
    realtime threads already off CPU 7). Dips 0 / 0 / 0 / 1, and that dip (150 ms) came with `ksoftirqd/7` waiting
    14 ms in it.
  So the receive dips seen on the table are not `ksoftirqd/7`'s wait, and the FIFO 45 result was likely luck (dips
  are rare on the table: 2 runs of 6 had one). Open: what the dips are (the driver's receive ring, the radio).
- 2026-12-03, worn PCVR session (~65 min, USB plugged then Wi-Fi only): one stall at 00:59:06-00:59:15 (8.9 s),
  the same picture: vrlink's "frame 6797 was entirely dropped", then "too many packets were missing even to
  retransmit" and its reset; the headset's UDP counters had 0 RcvbufErrors and softnet 0 drops, so the packets were
  lost before the kernel's socket. Over the session the substantive FEC retries were 11 in 28 min plugged and 33 in
  37 min on Wi-Fi only, vrlink's audio underflows 14 and 36.
- The same session, unplugging the USB cable (00:40:32): Steam's connection to the PC (TCP 27036) goes through usb0
  when the cable is in (Steam's discovery runs on every interface; vrlink's multi-link uses that link), and vrlink
  rebuilt its session when it went away (~5 s felt worn). Kept as it is: the USB link is wanted (user).
- 2026-12-05, worn PCVR session, Wi-Fi only from the start (USB unplugged at 23:05:19, stream from 23:06:43 to
  ~23:36), with the long-run logger (5 s lines on `/userdata`) and the services' journal. The user felt big lags at
  23:10, 23:11, 23:13, 23:16, 23:21, 23:24, 23:28, 23:32 (twice): every one is a receive dip of the same signature.
  The headset's UDP datagrams fell from 85-110k to 12-35k per 5 s for 5-20 s, with 0 receive errors and softnet 0
  drops; the shim logged "no stream picture for 3 s" with 1-10 packets in and 0 frames out, then 30-70 packets in for
  1-9 frames out until a new start (stalls of 3-8.5 s: 23:10:38, 23:11:29, 23:13:18 and 23:13:39, 23:16:06 to
  23:16:42, 23:21:01-16, 23:24:37-55, 23:28:53, 23:32:57-23:33:17). vrcompositor's rate fell (52-66 fps) only after
  the dip had started, and Monado's late commits came with the stream's restart, so here the dips come first.
  Power saving was off for the whole stream (q1-wifipower: off 23:06:49, on 23:36:43), no scan or roam was logged,
  available memory stayed at 280-460 MB. Same open question as 2026-12-02/03: what loses the packets before the
  socket (the driver's receive ring, the radio). Next session: per-second wlan0 packets, `iw` station rx rate and
  MCS, the driver's own receive counters, sampled at 0.5 s through a dip.
  - vrlink's own log of that session (`logs/vrlink.txt`) shows each stall's mechanism: a frame partly lost (once a
    699 KB one, 295 datagrams to retry), "too many packets were missing even to retransmit. Aborting stream.", then
    every second, for 3-8 s, two consecutive frames "entirely dropped" (no datagram of theirs seen) and "Received frame
    outside of backtrack window. Resetting.". The pair lost each second is what vrlink waits for ~1 s after a reset
    (in the tests below the picture comes back ~1 s after a reset). Meanwhile the decoder got packets and gave few
    frames (44 in, 1 out). Each loop ended once vrlink found no free packet buffer ("Could not find a free OUTPUT
    buffer"), its CheckStuck asked for a new IFrame, and the picture came back 0.3-0.5 s later. Over the session: 42
    aborts, 81 resets, 21 "no free OUTPUT buffer", 7 hard resets; the audio jitter buffer underflowed 312 times.
  - Tests the same night, the stream from the headset, SteamVR's empty scene, panels off (the user did not want to
    play again before a fix): `tools/headset-dev/udpburst.py` (frames at 72 Hz, a keyframe burst each second, sent from
    the PC) lost no burst of 0.7, 1.4, 2.7 or 4.1 MB at rest, nor of 0.7 MB under the stream simulator, except the
    first one of each run, sent while power saving was still on (q1-wifipower turns it off within 2 s); kernel and
    socket drops 0. `ksoftirqd/7` (the Wi-Fi's receive work) waited at most 14.5 ms in 60 s of a real stream (58 ms at
    rest in 20 s; 472 ms since the boot, which included the Chromium benches). Receive cuts made on purpose with an
    iptables rule on wlan0 (UDP only): 100 ms -> one reset, the picture back after ~1 s; 1.5 s -> one reset, back
    ~1.2 s after the cut; five cuts of 150 ms a second apart -> 1.6 s without a picture after the first (CheckStuck
    asked for an IFrame), 0.3 s after each next one, normal right after the last. So vrlink and the decoder recover
    from losses here; what is left is why, in the game session, the frames ~1 s after each reset were lost again and
    again. Not reproduced with the empty scene: it needs the game's content (larger frames) and the worn load (panels,
    audio), so the data must be recorded in the user's sessions.
  - 2026-12-06, two changes for the next sessions:
    - **CPU 7 is the Wi-Fi's receive CPU only for realtime work**: no userspace realtime thread runs there any more
      (q1-cpuset's `keep_rt_off`, every 30 s: Monado's, PipeWire's data loops, RealtimeKit's, the compositors';
      the shim's `rt_off_wifi_cpu` for vrlink's, as it makes them realtime). `ksoftirqd/7` is a normal thread, so
      before this any realtime thread on CPU 7 ran ahead of the Wi-Fi's receive work for as long as it liked. Checked:
      after a pass no userspace realtime thread has CPU 7, and a stream's seven realtime vrlink threads have 4-6.
      Not proven to remove the stalls (they did not happen on the table): the next worn session tells.
    - **A stall recorder in every vrlink** (src/v4l2shim/quest1_vrlink.c): a ring of the decoder's events (each
      packet into venus with its size and NAL type, packet buffers back, frames out, empty ones when venus dropped
      a picture, pictures submitted) and, every 50 ms, wlan0's received packets and drops, the UDP counters and
      `ksoftirqd/7`'s run and wait time. After a second without a picture it writes the 5 s before and the stall
      to `~steamos/.local/share/quest1/stalls/stall-<time>.txt` (the journal says where; at most one every 10 s, the
      last 40 kept). Checked with receive cuts made on purpose: a file 0.5 s after the picture came back, with the
      cut visible in the counters and the decoder's frames coming back.
  - 2026-12-06 00:16-01:03, worn PCVR session on Wi-Fi with both changes: 32 stall files (1.1-20 s), the times the
    user noted among them, so CPU 7 kept free of realtime threads did not remove the stalls. What the recorder and
    three samplers taken during the session (`/proc/interrupts`, wlan0 and softnet counters every 50-100 ms) show:
    - In a stall wlan0 receives **nothing** (0 packets per 50 ms where 900-1100 came before) and the Wi-Fi's rx data
      pipe interrupt (`WLAN_CE_10`) does not fire, while CE 1 and the headset's sending (35-300 packets per 100 ms,
      no drop) go on. Every ~450-500 ms a burst of 1200-1900 packets comes (the driver's receive ring holds 2048
      buffers, `htt_rx.c`), then nothing again, for the whole stall. So the chip delivers nothing: not the host's
      receive work (softnet idle, `ksoftirqd/7` not waiting), not power saving (off since the stream started), not
      the CPU's idle states (CPU 7 never left C0's WFI).
    - Before almost every stall the PC's game ran at 36-40 fps with frames of 350-640 KB (130 KB at 72 fps with the
      same ~110 Mbit/s), the last one often the largest. With the dashboard open there were fewer stalls (user).
    - The kernel log had `wlan: NBUF alloc failed 2115B @ htt_rx_ring_buf_attach` (rate-limited) and "NBUF
      allocation timer expired Fail count" up to ~160 failures a second at the end of the session, when the whole
      headset lagged (USB too; GPU memory: Steam's webhelpers 377 + 226 MB, the dashboard's 292 MB, vrcompositor
      398 MB). The driver's receive buffers are atomic allocations without `__GFP_KSWAPD_RECLAIM` (`qdf_nbuf.c`), its
      fallback pool has 64 buffers, the skb pre-allocation is not built in. But these failures are **not** the stalls:
      some stalls had none, and on the table (below) thousands of failures came with no receive gap.
    - Table tests afterwards, the PC sending with `udpburst.py` at 36 fps x 450 datagrams (630 KB frames, ~180
      Mbit/s), Steam and SteamVR up on the headset: no receive gap over 300 ms and no loss beyond the first frame
      (power saving) in 60-70 s runs at rest; under 700 MB and 1.1 GB rewritten in a loop (2,368 allocation stalls and
      1.1 GB swapped out in a run, ~13,000 NBUF failures in another); with ten busy loops added (load 11-14); with the
      headset sending 1000 datagrams a second meanwhile; with the roam trigger raised above the signal (`wlcmd.py
      SETROAMTRIGGER -30`, signal -31 dBm, no scan seen). The driver's roam settings: trigger -76 dBm, scan channel
      list 157 only, scan home time 200 ms; the signal was -34 to -39 dBm. So neither the frames' shape, memory
      pressure, CPU load nor the uplink makes a stall here: what is left is what only the real stream has (vrlink, the
      decoder and the compositor's load, its exact traffic) or what only a worn headset has (head motion: the dashboard
      open, fewer stalls). Next: a real stream on the table with a replayed head motion (bigger frames), Wi-Fi only,
      the samplers running; and the firmware's latency level (`QCA_WLAN_VENDOR_ATTR_CONFIG_LATENCY_LEVEL`, nl80211
      vendor command 74 attribute 55, accepted by this driver: ultralow = no host scans, no roaming, no firmware
      sleep) to try against it.
    - The same night, real streams on the table, Wi-Fi only (usb0 down: with the cable in, vrlink sends the stream
      over both links), panels on at minimum brightness, the head pose vrlink sends swinging +-40 deg over 3 s
      (`tools/headset-dev/fake-stream-yaw.patch`: 18.8 MB/s, 18,000 datagrams a second, as worn):
      - 25 min: one stall, 10 s after the stream started, with the session's signature (nothing for ~450 ms, then a
        burst of 800-2000 datagrams, no NBUF failure). The frames in the bursts follow each other (420-425, then
        426-432 500 ms later): the datagrams were held in order and delivered late, until the queue overflowed (432 ->
        504), not lost one by one. Power saving had gone off 5 s before it began.
      - Eight stream starts (four at latency level 1, four at 4): one 2.7 s stall at level 1, none at 4, too few to
        tell; and that one was not the silent kind (the radio delivered 150-3300 datagrams per 50 ms, `ksoftirqd/7`
        waited up to 8 ms while the stream started).
      - The PC's SteamVR paused 40-150 ms every 2-3 s (`vrcompositor.exe`, then `vrserver.exe`, suspended from a script:
        a game's frame-rate hiccup, which the user says the stalls come with; an idle scene has none): 20 + 15 pauses,
        no stall, no vrlink reset, no frame lost.
      - `udpburst.py` with hiccups (`UB_HITCH`): power saving off, pauses of 80 and 250 ms lost at most a frame's
        few datagrams; power saving forced on, the frame after each 80 ms pause lost 147 of its 180 datagrams (the
        kind of loss vrlink aborts its stream on), but no silent gap. The DSCP of a real stream's datagrams is 0
        (`tos.py`), as udpburst's. A scan asked by the system (`iw scan trigger`) cut the receive rate for 3.7 s but
        never to nothing: not the stalls' shape.
      - The firmware answers a station query (`iw station dump`) in 5-28 ms while streaming. In the session's stalls
        those queries took 0.5-2.5 s (the 1 s sampler's turns took 1.5-3.5 s), and 2.1 s in the table's start stall:
        the Wi-Fi firmware itself looked stuck while nothing came (not seen when the stalls were reproduced, below). Not
        the host: CE 1's interrupts went on during the stalls on CPU 7, and each one runs the pending receive work, so
        delivered packets would have been processed. (On this SoC the WLAN firmware runs on the modem's Hexagon, not in
        the WCN3990.)
    - Reproduced on the table the same night with a lagging game: the next section, which also ends the "stuck
      firmware" reading.

### Stalls with a lagging game: vrlink's bad-link loop (2026-12-06)

The stalls of 1-11 s the user gets in heavy games over Wi-Fi (VRChat above all; far fewer over USB; fewer with the
headset's dashboard open) were reproduced on the table on 2026-12-06 night, and their mechanism read in the PC's
vrlink logs. What sets them off is not the radio stopping but vrlink's own reaction to a slow frame, which then feeds
itself.

The loop, step by step (PC's `driver_vrlink.txt`, `vrlink_aftm_*.csv`, the PC adapter's byte counter, the headset's
stall recorder):
1. The game slows down (~35 fps in a heavy VRChat world, with its hitches). vrlink keeps its 160 Mbit/s, so each
   frame gets bigger: 300-560 KB instead of ~250 KB at 72 fps.
2. Over this Wi-Fi a 630 KB frame takes 11.7 ms p50 from its first to its last datagram, 19.2 ms p90, 35.6 ms max
   (`udpburst.py`, 431 Mbit/s at p50). When one passes ~20 ms the PC logs `Bad link event: d=21.7 ms ... holdoff 1`.
3. It then holds frames back (`holdoff`, frames "NotEncoded"), and the headset's vrlink asks for stream resets, again
   every 100-500 ms (`Reset video stream because we had a stream reset request`), each one an NVENC restart and a
   keyframe of ~2 MB, which takes ~38 ms over the Wi-Fi: another bad link. The headset also asks again and again for
   a message from before the reset (`retransmit request for unknown message`).
4. Meanwhile the PC's adapter sends one burst of 1-2.3 MB every ~500 ms and nothing between (the headset sees the
   same: nothing for ~500 ms, then 1,200-1,900 datagrams), `d` grows (172.9 ms, then 2,513 ms with the ping at
   976 ms) and the holdoff with it (up to 7). The picture comes back after 1-11 s.

Over USB a frame takes less time, so step 2 comes rarely. What the dashboard changes is not measured.

What it is not (measured that night): the Wi-Fi firmware answered its station queries in 5-50 ms through the stalls
(the 0.5-2.5 s of the worn session were not there), no socket or driver drop (`RcvbufErrors` and the driver's drop
counter 0), power saving off, signal -25 to -43 dBm. The firmware's latency level (ultra low) was tried and dropped.

The test, to check any fix (`tools/headset-dev`, the PC's SteamVR free to use, panels on, Wi-Fi only):
- the stream bench: `stallbench.sh 1500 <driver built with fake-stream-yaw.patch>` (usb0 down, panels on at minimum
  brightness, the head pose swinging, everything undone after the limit);
- VRChat started in VR by the user, in a heavy world (the "Launch in VR" of Steam: starting it from a script was not
  allowed), its quick menu opened and closed: `menu-spam.sh 600` (`right stick-x -1` held, `right b 1 0.04` every
  0.1 s into `/tmp/quest1-ctrl-press`), one at a time (two overlap their presses: VRChat sees the button held and its
  menu sticks);
- GPU load bursts on the PC beside it: `gpuspikes.ps1 -Seconds 600` (an OpenCL `nlmeans` in ffmpeg, suspended,
  resumed 100-400 ms every 2-3 s; suspending `VRChat.exe` is refused by its anti-cheat);
- count the stall recorder's files (`~/.local/share/quest1/stalls`) and the PC's `Bad link event` lines. Result
  before any fix: 17 stalls of 1-11 s in ~25 min, 12 of them in the 6 min with the automatic presses (03:22-03:28),
  none in an hour of the same bench without the game.

Second run the same night (04:03-04:06, the stall recorder now ending each record with vrlink's own lines, commit
24978d9), 6 stalls of 1.9-6 s in 2.5 min. The order of events, frame by frame (the PC's `vrlink_aftm` CSV and log,
the headset's records):
- before: encode 15-20 ms, from the game's frame release to the encoded frame 25-45 ms, the network (vrlink's send
  end to the headset's receive) 4-15 ms, ping 2.7 ms;
- 04:03:58.15: two frames take 57 and 39 ms to encode (the GPU busy: here the load bursts, worn the game), the
  network still 7-13 ms; the PC logs `Bad link event: d=54.1 ms ... holdoff 1`, so its `d` counts the encoding too;
- right after, the PC's sender holds its own datagrams: `THROTTLE EVENT: 319400`, 329386, 310299... (~310 ms each, nine
  in a row; read as microseconds), frames take 339, 792, 905 ms from send end to receive while the ping stays at
  2.6 ms, and the PC's adapter sends a burst every ~500 ms. The network is not what holds them;
- on the headset, vrlink finds frames missing: `SVLFEC: frame 9733 was entirely dropped`, then `too many packets were
  missing even to retransmit. Aborting stream.` every 500 ms, or `Received frame outside of backtrack window.
  Resetting.`; each of its resets is a keyframe asked for, made at once by the PC but held by the same throttle, so it
  comes after vrlink has given up and reset again (9 decoder resets and 3 keyframes decoded in the 6 s stall). The
  shim gave back one packet per record (`K`): it drops no keyframe.
The same PC and game over a Quest 3 do not stall like this (user): the difference is how this client recovers from
frames that come late, not lost.

Open (docs/todo.md): why the headset's vrlink throws late frames away and resets again instead of waiting for them
(its FEC frame skip, backtrack window and 300/800 ms decoder checks, all in its log), and whether anything on the
headset's side can let it wait. The bitrate (160 Mbit/s, the PC's `driver_vrlink/targetBandwidth`) sets the frames'
size, but it is the user's PC setting: not a lever for us.

What holds the frames back, read in the code (2026-12-07; the PC's driver_vrlink of SteamVR 2.19.6 and the headset's
vrlink of 2.19.3, disassembled, read only):
- The PC's sender (`SVLFECTX`, the function at 0x180a26090) counts `dTXQ`: frames handed to the sender, minus the last
  frame the headset acknowledged (`m_iLastAcknowledgeFrameNumber`), plus the frames still queued to send. Above 5 it
  throttles, until `dTXQ` is 5 or less or 300 ms have passed, then logs `THROTTLE EVENT: <microseconds held>` and
  multiplies its sending rate by 50 ms / (held + 50 ms): x0.6 after 30 ms, x0.14 after 310 ms (floor 0.004). The rate
  climbs back by steps while `dTXQ` stays under 4. The `holdoff N` of the next `Bad link event` is the number of
  throttles in a row. The other way in (`TRR: %d` in the log) never appears in a Quest 1 session's log. So the runs
  of ~310 ms throttles feed themselves: a throttle slows the sending, the frames wait in the PC's queue (where they
  count in `dTXQ`) and are acknowledged later, `dTXQ` stays above 5 for the whole 300 ms, and the rate falls again.
- The headset's vrlink acknowledges a frame once it is **decoded**, not once it is received: `SVLCodecV4L2::
  MediaThread`, right after it dequeues a picture, calls `SVLRendererVulkan`'s `DecodeDoneHandler`, which queues the
  frame number; `SVLClient::SendPoses` sends it in a 36-byte message (type 0x0f, built at 0x45390), one queue entry
  per call. So a frame counts in the PC's `dTXQ` for the network, the FEC reassembly and the decode. vrlink's
  backtrack window is the same size: a frame completed more than 5 frames after the last one given to the decoder
  resets the stream (0x58440).
- Quest 1 against Quest 3, same PC and game (the `vrlink_aftm` CSVs): decode 15 ms p50, 54-60 p99, against 6 and 8;
  send end to decode end 19-21 ms p50 against 10.5. Venus alone (the stall records' packet-in to frame-out, 6,068 frames
  outside stalls): 12.8 ms p50 under 200 KB, 14.4 at 200-400 KB, 17.7 at 400-700 KB, 20.5 above. The Quest 3's
  throttles in its session (2026-12-06, 12:55-13:03): 5-66 ms, plus one of 310 ms at a stream start. The Quest 1's in
  the VRChat runs: ~310 ms, up to nine in a row. Each Quest 1 frame stays unacknowledged ~10 ms longer. How much that
  alone moves the first throttle from tens of ms to 300 ms is not measured.
- Ruled out, the user's idea that the stream jumps from the game's rate to 72 fps when a SteamVR element shows or
  the game freezes, and that the jump surprises the headset: in the 46 stalls of the two VRChat runs, the game gave
  18-43 new frames a second (mostly 28-40) in each of the 3 s before, as over the whole run (38.6 and 38.9). No run
  of 72 fps came before a stall.
- Not a way to measure it: a test build of the shim that interposed `pthread_mutex_lock` (to read the
  acknowledgement queue under its lock) broke vrlink's connection twice ("Timed out getting information from the
  server", the PC received nothing). The cause was not found, and the headset froze during the first try.

How each stall starts, measured on the table the same day (three VRChat runs of 4-10 min, the protocol above; tools:
`udpcap.c` on the headset's wlan0, both ways, with vrlink's clear headers; `udpq.c`, vrlink's socket queue every 2
ms; `nicrate.ps1`, the PC adapter's bytes; the headset's clock was 261 ms ahead of the PC's, measured over ssh):
- Nothing is lost on the way: over 5 min the headset received what the PC's adapter sent (2.52 GB, ratio 0.9999 with
  42 bytes of headers per datagram). The PC's USB adapter was down (no multi-link traffic). The headset's sending
  never stops, before or during a stall.
- vrlink's datagrams carry a clear header: a 16-bit sequence number (bytes 0-1), a nonce, the message type (bytes
  8-9; 05 03 video, 05 02 a frame's header, 0c 10 audio), the frame number (10-11) and the packet's place (14-15:
  data below 0x800, parity from 0x800, sent 8-interleaved). Of 22,349 frames received, 1 had a hole in its data.
- Each stall starts the same way (7 of 7 looked at): one frame comes in spread over 14-55 ms instead of 1-4 ms (the
  PC encoding it slowly, its GPU loaded, and sending it as it goes); 10-20 ms after its first datagram, while it is
  still arriving, the headset sends its first 56-byte datagrams (never seen in normal streaming, then ~200 a second
  through the stall: retransmit requests), and that frame then gets 38-40 parity packets instead of ~28. 50-100 ms
  later the PC's adapter sends nothing at all, audio included, then its throttles start (the first logged one ends
  ~60-120 ms after the adapter went quiet) and the loop above follows. The PC logs "retransmit request for unknown
  message" for packets it had not made yet.
- vrlink reads its socket in time: at the first requests its queue held 0-400 KB (mostly under 200). So the
  requests are not for datagrams waiting unread.
- Where the headset decides to ask (vrlink 0x57cf0, the frame's receive object, read only): on a packet that carries
  a count (u16 at +6 of the message), if the count is above the highest already handled it requests every packet of
  the frame it has not seen below that count (0x578b0, at most 20 at a time, "too many packets were missing" past
  512). So the request follows what the PC announces, not a timer on the headset: if the PC announces packets it has
  not sent yet, the headset asks for them. Which message carries that count is not identified yet.
- Apart from the stalls: at each stream start vrlink does not read its socket for ~15 s; the queue fills to its 16.8
  MB limit and 93,274 datagrams were dropped (the socket's drop counter) at 17:23:40-17:24:10.
  Gone on 2026-12-13: two stream starts (SteamVR Home on the PC, panels on, both links up), vrlink's two sockets
  sampled every 0.25 s from its start (`/proc/net/udp`): the queues at most 167-195 KB, 0 drops on either socket, 0
  `RcvbufErrors`; its receive threads polled from the first second. The first picture came 5.7 s and 3.6 s after vrlink
  started (the decoder's first frame 690 and 123 ms after its first packet), and vrcompositor stayed at 71.3-71.9 fps
  in every 5 s window from the first picture on (the 22-45 fps for 2-4 s at a session's start, docs/todo.md, not seen;
  one window of 64.9 in the first run, not placed in time).

Why a stall lasts seconds, measured the same evening (2026-12-07, 18:57-19:05: VRChat in a heavy world, the protocol
above, `udpcap.c` with headers on wlan0, the shim and driver as committed apart from the bench's yaw driver; 5 stalls,
40 of vrlink's 46 "frame N was entirely dropped" lines checked against the capture):
- vrlink hands frames to the decoder in order only. A frame completed more than 5 frames after the last one handed on
  ends the stream ("Received frame outside of backtrack window. Resetting.", 0x58434-0x58554): it sets its fault
  flag, asks the PC for a stream reset and waits for a keyframe.
- Inside a stall, every ~1.0 s, vrlink logs two frames "entirely dropped" and resets 1-5 ms later. **The PC never sent
  those frames**: no datagram of those message numbers (header bytes 10-11), nor of the two before them, reached the
  headset's Wi-Fi, while the next numbers came in full. The PC skips message numbers when it resets its stream (it
  drops what it had queued, `SVLFEC::ReportStreamReset()`), and the headset's vrlink 2.19.3 takes the gap for a loss:
  it asks for the missing messages (the PC: "retransmit request for unknown message"), resets on the backtrack window,
  asks for a reset, and the next reset makes the next gap. That loop, not the network, keeps the picture away for 1-11
  s. Only the first frames of a stall were sent (late and partial: 530 ms for two frames, under the throttle).
- So the first event is the PC's throttle on a slowly encoded frame (above); the length comes from the reset loop.
  The fix: hand vrlink whole frames only, numbered without gaps (below, "A gate for whole frames"); the tries
  before it are in "Closing the gaps at the PC's keyframes".
- Ruled out that evening: the Steam Frame profile (with the model "Oculus Quest" the PC took its generic profile and
  still throttled ~310 ms in a row, 18:34; the profile only changes the default render size, hand and eye tracking
  and a timing graph, `driver_vrlink` 0x1809f169a-0x1809f17a3); dropping the retransmit requests (0x0504) in the
  shim: they also come ~100 a second in normal streaming, and without them vrlink faulted every second.

Closing the gaps at the PC's keyframes (2026-12-07 night, the table test with `lagvr`, no one wearing the headset):
- The test: `tools/headset-dev/lagvr.cpp`, a SteamVR game made to lag (GPU time 25 ms a frame, GPU spikes of 60-200
  ms, CPU hitches of 100-600 ms, bursts of slow frames, 1-3 s freezes), started on the PC once `stallbench.sh` has
  the stream up. Before any fix, 12 min: 127 picture gaps of 1 s or more (the shim's "no new picture for" lines),
  397 s without a picture out of 690; the PC logged 103 throttles (76 over 250 ms), 247 stream resets and 11,917
  "retransmit request for unknown message". VRChat gave far fewer (17 stalls in 25 min): this is the harder test.
- vrlink's datagrams, read whole both ways (`udpcap.c`, SENT and RECEIVED): a u16 sequence number, 2 zero bytes, a
  32-bit check, then messages one after the other (u16 type, u16 number, u16 length, u16, then length bytes), several
  in a datagram at times. The acknowledgement (04 0f) is never first: it follows the headset's statistics (03 07) in
  the same datagram, ~290 a second. The check is a constant of the session XOR each little-endian 32-bit word of the
  datagram but itself, the last one padded with zeros: true for all 30,725 datagrams sent in 30 s and all 10,249
  received in 4 s (one constant both ways). The first gapless try (renumbering without making the check again, and
  looking for the acknowledgement at the start of the datagram only) failed for that: the picture stopped at the first
  datagram changed, as vrlink threw away every one after it.
- The acknowledgement raised to the frames received whole (+6) when the decoder is behind (+2), the check made
  again: the PC took it (at each stream reset it logs its last acknowledged frame: -1 at all 255 resets of the run
  before, real frames after), but the stalls stayed the same (129 gaps of 1 s or more, 443 s without a picture, 563
  throttles, 1,095 resets): the reset loop, not the acknowledgement, keeps them going. Not kept.
- Renumbering every frame after a gap, check made again: the headset stopped answering ssh 3 min into the test (ping
  still answered; it had not come back 30 min later). The likely cause, read in a capture afterwards: after a gap the
  PC sends 1-3 frames encoded before its reset (HEVC P slices, NAL type 1, whose reference frames it dropped), then
  the keyframe of the reset (VPS, NAL type 32), in 6 gaps of 6. Numbered without the gap, vrlink handed those P frames
  to venus without their references.
- Holding every gap until a keyframe (P frames dropped, the keyframe numbered right after the last frame vrlink had):
  the picture stopped 15 s into the test and the PC closed the session ("Connection inactive"). The PC sends a
  keyframe only when asked: after its reset, which vrlink asks for (the counter at +32 of the headset's 03 01
  message; the PC reads it at 0x180a07100 and logs it as "wgpReset:N"), and vrlink no longer asked, as it saw no gap.
  Not every gap is a reset's either.
- Closing only the gaps that follow vrlink's own reset requests (the counter read on the way out): each such gap closed
  at the PC's keyframe, 0.5-1 s after the request (the PC first sends the P frames it had queued), but the loop went
  on: 26 gaps of 1 s or more in 4 min (125 s without a picture), 300 resets, 16,133 "unknown message". vrlink's log
  (in the stall records) told why: "too many packets were missing even to retransmit. Aborting stream." on frames
  whose header (with the frame's size) had come but whose data the PC had cut short (0x578b0: past 512 missing 1 KB
  packets it ends the stream, and again for the same frame every ~0.5 s), and "frame N was entirely dropped" on gaps
  no reset explained. The PC's own history is 16 messages deep (`driver_vrlink` 0x180a7fb1a: slot = number & 15;
  "unknown message 4222 (frame number=4286)" is the slot holding a later message), so any request for a frame more
  than 16 numbers old fails.

A gate for whole frames (2026-12-08, the same table test):
- A frame's datagrams, read in the captures: its header first (05 02, packet 0, whose data holds the frame's size at
  +8), its data (05 03, packets 0..N-1 of 1 KB, N = size / 1 KB rounded up, 8-interleaved in blocks of 64), after
  each block its parity (05 03 from 0x800, 2 per 8 data packets) and a header (05 02, packet 1, 2...). The last
  header, packet ceil(N / 64), comes after all of the frame: 65,402 whole frames of 65,420 in three captures (two of
  VRChat), the others having lost that last header.
- What the shim does (`src/v4l2shim/quest1_vrlink.c`): it holds each frame until all its data came (or its last
  header: then all of it was sent, and vrlink recovers what the air lost with the parity or asks for it while the PC
  still has it), then hands it to vrlink numbered right after the last frame handed on, frames strictly in order. A
  frame cut short (nothing more of it for 30 ms once the next one started while its data is missing and its last
  header never came, or nothing more for 400 ms; numbers skipped wait the same way, as with the USB link up the PC
  sends over both links and a frame can come after the next one's first datagram) drops the frames from it on until
  a keyframe (decided on the frame's first data packet), which is numbered
  right after the last frame handed on; unless vrlink just asked for a reset, the shim asks the PC for one by adding 1
  to the counter of vrlink's next 03 01 message (the PC never sends the counter back), again every 250 ms while none
  comes. The numbers vrlink sends back (04 05 +2; 04 0f +2, +6, +16, +24) are turned back into the PC's. So vrlink
  never sees a gap, a part of a frame or a P frame without its references, and never asks for a packet the PC has
  not made yet. Replayed on the 4 s stall capture: vrlink got 15 whole frames, no gap, a keyframe after each wait.
- Measured, `lagvr 240 25 1796673006` (the same seed as the runs above), stall bench on Wi-Fi: no picture gap of 1 s
  or more (26 with the reset-gap try), and the PC logged 0 stream resets (300), 0 "unknown message" (16,133), 8
  throttles (93). The gate dropped no frame in that run: holding the frames still arriving was enough to stop the
  loop from starting.
- That run was not typical: lagvr's picture of fine noise made frames of 650-800 KB, more than the link carries at 72
  fps, so the PC cut frames short all the time (and its SteamVR once crashed under the load); a 12 min run of the
  first gate then stalled about as often as without it, and a bug showed (a frame's late datagrams renumbered with the
  offset of the moment: fixed). lagvr now draws a game-like picture (frames of 22 KB median, 218 KB at the 90th
  percentile, keyframes up to ~700 KB; VRChat's were 100-250 KB).
- A/B on the same night, alternating the original shim (A) and the gate (B), `lagvr 240-480 20-25 1796673006`, Wi-Fi
  only: A, 6 runs: 10 picture gaps of 1 s or more (31 s), the PC's "unknown message" 2,025 times; B, 6 runs: 1 gap
  (1.8 s, a keyframe vrlink did not hand on after a frame cut short: not explained yet), "unknown message" 0. How hard
  the PC was pushed varied from run to run (0-85 throttles); every A run with throttles stalled, the B run with 85
  throttles did not. With the USB link up too (the PC then sends ~4 MB/s on each link): one run each, no gap. The RX
  thread's CPU: 8.0 % of a core without the gate, 10.4 % with it.
- 2026-12-08, worn: the stream ended by itself ("Timed out getting information from the server" in vrlink's log)
  7 min 23 s after the last keyframe the gate had waited for. The gate's floor (the frames up to it are dropped: the
  ones before that keyframe, or before the stream's first frame) stayed where it was, and the 16-bit comparison took
  every frame 32768 numbers later for an older one: all video dropped ("video message N came after N-1, dropped").
  A stream with no cut at all ends the same way. The floor now follows the newest frame at 1024 behind; checked: the
  stream ran on past 8 min 38 s after the last keyframe wait, pictures coming.

### After a cut: the keyframe held by vrlink's link layer (2026-12-08)

With the gate, each network cut still froze the picture for 1-1.5 s in VRChat (user, worn, 12:00): the gate handed
the keyframe on ~30 ms after asking for it, and vrlink submitted it only after its own reset. Found with
`tools/headset-dev/vrlink-watch.patch` (vrlink's objects read in its memory every 2 ms, a cut of 150 ms injected every
20 s, `lagvr` on the PC with its hitches off), on the table:
- The keyframe never reached vrlink's receive slots: no slot took a new frame for 510-515 ms after the gate handed
  it on. Then two partial frames appeared, "entirely dropped", "Received frame outside of backtrack window.
  Resetting.", and the codec's reset thread dropped all video for its fixed 500 ms (0x35350). 1.3-2.6 s without a
  decoded frame per cut, a reset at each of the 10.
- What held it is vrlink's link layer (0x5da70, the datagrams put back in order: 2048 entries, a 10 ms wait for a
  missing one). With each datagram it reads the PC's time in the frame header (05 02 data +0, us; 0x4a9a8) and keeps
  the last one seen on each link; a datagram whose link's time is more than 0.5 s from the last header it accepted is
  thrown away, and a new reference is taken only after 0.5 s with nothing accepted. After a cut the keyframe's time
  was 0.6-0.9 s past the last frame handed on (the frames lost, the PC's throttle, the frames the gate dropped). The
  audio, accepted all along, kept the layer from taking a new reference; from the keyframe's header on, everything on
  the link, audio too, was thrown away for 0.5 s; it then started again in the middle of a frame.
- The same time feeds vrlink's link delay (0x4ac84: the PC's time made local by 0x5efd0, minus the receive time). A
  first fix that kept an offset on every later frame's time (the jump taken out once and for all) made the frames
  look 0.6 s late: vrlink decoded them and showed none for 13-17 s at a time.
- Fix (`quest1_vrlink.c`, the gate): a step of more than 400 ms in the PC's time between two frames handed on becomes
  20 ms, and the offset goes back to 0 over the next frames (each step at most 350 ms), so only a few frames carry a
  time that is not the PC's. A game's own freeze makes no jump (SteamVR on the PC goes on sending frames): `lagvr`
  with its hitches on (freezes of 1.2-1.7 s, CPU hitches of 0.1-0.6 s) for 4 min gave no jump, no reset, no stall.
- Then what was left after the stream came back was the PC: its sender throttles for up to 300 ms while more than 5
  frames wait for their acknowledgement (above), the gate held the frame after the cut while it waited for the
  missing numbers and only decided when the next frame came, after a second throttle; the PC's reset at the keyframe
  request ends its throttle (57 ms after it in the PC's log). The gate now also looks at its waiting frames with each
  datagram vrlink sends (its poses, many a second).
- Measured, cuts of 150 ms every 20 s (the PC's own silence after them makes them 150-470 ms), the time from the last
  decoded frame before the cut to the first after it: before, 1,284-2,559 ms (10 cuts, a vrlink reset each); with the
  time fix, 297-853 ms (16 cuts, no reset); with the earlier decision too, 237-552 ms (9 cuts, no reset, ~80 ms after
  the stream came back). No time without pictures submitted in either. Worn the same day (user): better.

### The gate's own asks kept the reset loop going (2026-12-13)

User, worn, VRChat over Wi-Fi, joining friends' world ~1 min after the stream started: "unusable, big lags all the
time", then vrlink quit ("Timed out getting information from the server", nothing received for 15 s). From 11:47:03
the PC logged "Reset video stream because we had a stream reset request" every ~250 ms for a minute (57 per 15 s,
its last acknowledged frame -1 at almost every one), the headset received one burst every ~500 ms and nothing
between (audio too, no kernel drop), and the gate waited up to 10 s for a keyframe. Not the Wi-Fi's power saving (off
from the stream's start), not the passthrough provider.

The cause was the gate (above, "A gate for whole frames"): while it waited for a keyframe it asked for one again every
250 ms. An ask cannot be lost (it is a counter carried by every 03 01 message, many a second), and each one the PC
sees is a reset that drops the frames it queued, the keyframe of the ask before included, and cuts short the frame it
is sending. With the PC's sender throttled, the keyframe came ~575 ms after the first ask; the resets of the two asks
after it then cut a frame short ~0.4 s later, which started a new wait and new asks (read in a table run: keyframe
3640 after 575 ms, frame 3648 cut short, keyframe 3652 "92 ms after the wait began", that is the answer to a stale
ask, and so on).

Fix (`quest1_vrlink.c`): one ask, then none for 1 s; a gap or cut within 1 s of an ask is that ask's reset (as for
vrlink's own reset requests); sooner only when 12 frames came after the ask and none was a keyframe (it was lost).
While a keyframe is awaited the frames the gate is done with (handed on or dropped) are also acknowledged to the PC,
as vrlink would once it decoded them, so that they do not count in the PC's frames not acknowledged (no effect
measured either way, kept: the PC logged real acknowledged frames at its resets instead of -1).

Measured on the table (lagvr 240 s, seed 1796673006, Wi-Fi only, panels on at minimum brightness):
- natural runs: the loop came in 1 of 3 runs of the old gate, the one started ~2 min after a Steam start (19 picture
  gaps of 0.8 s or more, up to 7 s; 169 PC resets in 4 min); 0 in the others and in 4 runs of the new one (none of
  which had a cut, so too few to compare: the trigger is rare outside worn sessions);
- a cut of 600 ms every 20 s (a test-only drop of the video datagrams in the shim): old gate, keyframe 56-130 ms after
  each cut; ask again only after 1 s, 12-52 ms but once 1,169 ms (the keyframe of the ask made during the cut was
  lost in it); the fix as kept, 16-144 ms over 10 cuts, no 1 s wait. The PC's throttles were the same in all three
  (28-36 per 4 min).
Worn the same day (VRChat, USB cable in): "a big freeze, then vrlink crashed". From 13:11:33 the gate waited 14 s:
the PC reset its encoder at each ask (one a second), the audio came without a gap (vrlink logged no underflow), and
the gate saw neither a keyframe nor 12 other frames start; vrlink, handed no frame for 15 s, quit as in the morning
(its "information from the server" is the video: both sessions died 15 s after the last frame handed on). The PC
logged its last acknowledged frame as -1 at every reset of the wait, so the acknowledgements above did not reach it
there. Why the gate saw no data is not known.

So the gate now lets go after 3 s without a keyframe (`GATE_GIVEUP_NS`): it starts again (`vnum_restart`) and
hands the frames on as they come, numbered as the PC numbers them; vrlink sees one jump, resets its stream itself
and waits for its keyframe, as before the gate. That bounds a wait to what vrlink alone did (stalls of seconds, never
the end of the session). And while it waits past 1 s it logs each second, per socket, what comes: video datagrams,
those the check refuses, frame headers, data packets, first data packets, parity, new frames, messages of frames it
is done with.

Checked on the table with the USB link up (as worn): a test build that drops only the video data packets for 5 s
every 30 s (headers, parity and audio pass: the worn case as far as it is known): the diagnostics show headers and
parity on both sockets and no data, nothing refused by the check; the gate let go at 3 s, vrlink reset ("Received
frame outside of backtrack window") and the picture came back 1-2 s after each cut, vrlink alive through all four.
Cuts of everything for 4 s: keyframe 66-127 ms after each. A natural run after a Steam start: one gap of 0.2 s.

### The PC's link pauses, and the gate that turned them into stalls (2026-12-14)

The stream froze for seconds when the game's frame rate was unstable (user: "the PC's fps not stable", worn in VRChat
over Wi-Fi). The same headset with Meta's system and the unofficial Steam Link port, and other headsets, do not (user): the
cause is on this headset's side, in how it reacts to something the PC does.

The trigger, reproduced on the table: not a slow game but abrupt swings. In the user's session of 2026-12-13 (13:50,
the PC's `vrlink_aftm` CSV) the game gave 72 fps, then by 250 ms steps 52, 20, 8, 20, 72, 72, 12, 4, 4, 4, 56...
`lagvr` steadily slow gave no stall in 5 min (0 throttles); with `fluct.sh` (tools/headset-dev: 72 fps, then 4-25 fps
for 0.25-1.5 s, or stops, or 72 <-> 12 swings) and frames as heavy as the user's (lagvr's `live 0.8`), it froze within
the first minute (user, listening to the headset and watching it: "that reproduces it").

What happens, measured in the capture (`udpcap.c` both ways, the shim's stall record with the kernel's wlan0
counters) and read in the PC's `driver_vrlink.dll` (SteamVR 2.19.7):
- After a low frame rate the PC hands several big frames to its sender at once (encodes of 150-460 ms, then 4 frames
  of ~700 KB within 250 ms).
- The PC queues each link's datagrams in a ring that its link thread sends with a non-blocking `sendto`
  (0x180a63e70). On `WSAEWOULDBLOCK` it waits for `FD_WRITE`; on any other error it keeps the datagram, counts the
  error and stops. The thread then flushes again only on `FD_WRITE` or a "kick" (0x180a63720, flag +0x2e8): queuing a
  datagram (0x180a65260) wakes the thread but does not kick it. The only kick is the link manager's tick, every 500 ms
  (0x180a6b927-0x180a6b99a), which also sends the link probes (12, 1376, 2212 or 3152 bytes) and throws away the queued
  datagrams older than 1 s. The error is most likely `WSAENOBUFS`: a Python sender on the same path (PC, Ethernet,
  access point, headset) got it 383 times in bursts of 800 KB-2 MB frames (it retried at once, so it never paused).
- So the PC goes quiet, audio included, until the next tick: the headset's kernel counted 0 datagrams between bursts
  of 1,100-1,400 every 505 ms, each burst following one probe by 30-70 ms, while the headset sent its poses, statistics
  and acknowledgements as usual. In the first stall the frame being sent stopped at 15:21:47.127 and went on at
  47.602, from where it stopped.
- The gate (above) cut a frame after 400 ms with nothing more of it (`GATE_STUCK_NS`): it dropped that frame at 47.530,
  72 ms before the rest came, and asked for a keyframe. Each ask is a reset on the PC, and a reset sets its count of
  frames not acknowledged to 0 (0x180a797b0 gives 0 while its last acknowledged frame is -1 or -2), which is what makes
  it throttle and lower its bitrate. Asked every second, the PC never throttled (0 throttles in the run), kept sending
  big frames 72 times a second into a link that moved ~1.3 MB per 500 ms, the keyframes themselves were cut by the next
  pause, and the pauses went on for up to 27 s (59 resets, 1,573 "unknown message", 12 picture gaps of 1-4.4 s in 5
  min). Before the gate, vrlink's own resets did the same (the ~500 ms bursts of 2026-12-06 above).

The fix (`quest1_vrlink.c`): a frame is cut only after 1.2 s with nothing more of it (above one pause, under the 1.5 s
after which the PC has thrown its datagrams away); after an ask the gate asks again only after 2 s (the keyframe comes
behind what the PC queued, up to ~1.5 s later), no longer after 12 frames without a keyframe (in a pause they are
frames the PC queued before its reset), and lets go after 4.5 s (3 s before).

Measured on the table (Wi-Fi only, panels at minimum brightness, `lagvr 300 25` with `live 0.8`, the gate's version
swapped between runs, same steps with the same seed):

| run | picture gaps of 0.5 s or more | of 1 s or more | longest | PC resets | "unknown message" |
| --- | --- | --- | --- | --- | --- |
| swings, old gate (15:21, unseeded) | 19 | 12 (27.8 s) | 4.4 s | 59 | 1,573 |
| swings seed 1234, old gate | 3 | 0 | 0.96 s | 6 | 0 |
| swings seed 1234, fix | 1 | 0 | 0.72 s | 5 | 0 |
| drops, old gate | 5 | 4 (6.2 s) | 1.9 s | 16 | 245 |
| drops, fix | 0 | 0 | 0.24 s | 2 | 0 |
| drops, fix, 12 min | 2 | 0 | 0.72 s | 7 | 0 |

The PC's pauses still come with the fix (8 episodes in both 5 min "drops" runs; in the 12 min run 28 episodes, 22
silences of 400-508 ms, each of which the old gate would have taken for a cut), but they end sooner (longest episode
1.5 s against 2.9 s in the 5 min runs) and the picture no longer freezes through them. The audio still
cuts for each pause (~0.5 s): that part is the PC's sending, which the headset cannot change. In the old gate's
"drops" run each of its 4 long gaps began with a frame cut while it was still coming (20-132 of its packets
missing), and in 2 of them the keyframe asked for was cut by the next pause too.

### The PC's sending paced from the headset (2026-12-14, evening)

Worn after the fix above (VRChat, Wi-Fi only), the user: "still big lags, but not really big any more", then "shorter
than yesterday, but still too present". The gate's lines and a capture of one run of freezes (16:55:30-48) showed what
was left: the PC's throttle holding its sending ~300 ms at a time, back to back (`THROTTLE EVENT` lines are in the
PC's `logs/driver_vrlink.txt`, not vrserver.txt), and its link pauses; its bitrate stays at 160 Mbit/s through them
("Bad link event ... 160.0 mbit/s -> 160.0 mbit/s, auto 0": the user's fixed bitrate). The headset's acknowledgements
were not the cause: the newest frame received minus the one acknowledged was 0-1 throughout. In each hold the PC left
the end of a frame unsent (5-381 data packets) and usually all of the next frame.

Tried and dropped the same evening, worn (the user playing, the shim swapped between stream starts):
- Handing a frame cut short to vrlink so that it asks for the rest: the PC sent it within 31-49 ms twice, but vrlink
  gave up on other frames missing only 4-28 packets ("too many packets were missing even to retransmit. Aborting
  stream.") and reset.
- The gate asking the PC for the missing packets itself (vrlink's retransmit request, 04 05: the PC's frame number, a
  length, 0, then up to 20 packet numbers; added to a datagram vrlink sends): the PC answered within 8-13 ms every
  time, but the next frame was lost whole, so a keyframe was needed all the same, and the picture had already been
  missing for the ~450 ms of the pause before anything could be asked. No better; the user also heard the microphone
  crackle with that build (it went with the build). Both removed.

So the pauses themselves had to go. The PC has a pacer for them: its multi-link send (driver_vrlink 0x180a69ba0, the
token bucket at 0x180a69c6a) sleeps the sending thread while the bytes sent run ahead of a rate, before they are
queued into each link's ring, when the shared value `gLimitMBPS` (Mbit/s; 0 or unset: no pacing) is set. Both sides
read that value; vrlink's debug pane sets it from the headset ("Change bandwidth limit.", 0x53878, through the setter
0x619d0 of the session's value store). The shim now sets it to 350 Mbit/s at each session: above the stream's 160 and
under what this Wi-Fi carries for a frame (431 Mbit/s p50), so a burst after a low frame rate is spread over a few
milliseconds instead of failing in Windows' send queue. The store is found through the setter's own lock: the shim's
`pthread_mutex_lock` notes the mutex (store + 0x180) when called from the setter's return address, which vrlink does
for its own values all along. The offsets are those of vrlink 2.19.3 and are checked (the setter's first instructions,
its lock call, the key) before anything is done.

Checked on the table (Wi-Fi only, panels at minimum brightness, `lagvr` with `live 0.8`, a test build reading the rate
from a file): unpaced the headset received 66-160 Mbit/s; at 40 it fell to 33-38 at once, at 350 back to 124-160.
Then `fluct.sh` "drops" (5 min, same seed), paced and unpaced alternated:

| run | picture gaps of 0.5 s or more | of 1 s or more | longest | frames cut / PC resets | PC throttles |
| --- | --- | --- | --- | --- | --- |
| paced 350 (18:17) | 4 | 3 (4.9 s) | 2.0 s | 0 / 0 | 17 |
| unpaced (18:26) | 7 | 5 (8.0 s) | 1.7 s | 3 / 3 | 29 |
| paced 350 (18:34) | 0 | 0 | - | 0 / 0 | 15 |
| unpaced (18:41) | 4 | 4 (7.2 s) | 2.2 s | 0 / 0 | 16 |

More runs the same evening (same test unless said; each gap read in the headset's stall record:
what arrived per 50 ms while no frame came):

| run | gaps of 1 s or more | longest | frames cut / PC resets | PC throttles | kind of the gaps |
| --- | --- | --- | --- | --- | --- |
| paced 350 (19:04) | 0 | - | 0 / 0 | 22 | |
| paced 350, 12 min (19:12) | 0 | - | 0 / 0 | 18 | |
| paced 350, `fluct.sh` swings (19:27) | 0 | - | 0 / 0 | 10 | |
| unpaced (19:35) | 0 | - | 0 / 0 | 13 | |
| unpaced (19:42) | 1 | 1.5 s | - / 1 | 18 | link pause (477 ms of silence) |
| paced 350 (19:50) | 0 | 0.23 s | 0 / 0 | 12 | |
| unpaced (19:57) | 0 | 0.61 s | 1 / 1 | 51 | link pause (299 ms of silence) |
| paced 350 (20:06) | 2 | 4.1 s | - / 1 | 20 | encoder starved (1.8 s); no video (4.1 s) |
| paced 250 (20:15) | 4 (7.7 s) | 2.5 s | 1 / 1 | 15 | no video (all four) |
| paced 250 (20:23) | 0 | 0.93 s | 0 / 0 | 14 | |
| paced 350, steady 72 fps, 10 min (20:36) | 0 | 0.10 s | 0 / 0 | 2 | |
| paced 350 (20:49) | 0 | 0.19 s | 0 / 0 | 2 | |
| paced 350 (20:57) | 0 | - | 0 / 0 | 22 | |
| paced 350 (21:05) | 0 | 0.95 s | 1 / 1 | 16 | encoder starved |

The gaps left are of three kinds:
- **Link pauses**: nothing at all arrives for 250-500 ms, then a burst (the mechanism above). Seen in every unpaced run
  that had gaps (and in all of the afternoon's), in none of the runs paced at 350.
- **Encoder starved**: the PC logs "[Perf warning] 190-530 ms - Encode Time" in `lagvr`'s heavy phases (180-250 ms
  of GPU time per frame on the same GPU as NVENC), so a frame comes every 200-500 ms. This is the test tool's load;
  in the 21:05 run three throttles (300 ms each) and a frame cut short with a keyframe asked followed it. The headset
  went on sending its acknowledgements and poses at the usual rate all through (capture: 30 acknowledgements per
  100 ms).
- **No video**: 2.2-2.7 s (once 4.9 s) with no frame at all, while the link is up (15 datagrams per 50 ms, the PC's
  other messages, no silence). The frame after it is numbered right after the one before, so the PC encoded nothing in
  between, and it logged nothing. Seen in runs of both builds: the unpaced runs at 18:26 and 18:41 and the paced run
  at 18:17 were all of this kind (so the first table above does not measure the pacing), then 20:08 and 20:16-20:17,
  and not once in the 25 minutes after 20:36 (four runs). Not explained yet; the next one is to be caught with the
  two-way capture running (what each side sent per 100 ms around the gap).

250 Mbit/s did no better than 350 (one run with four gaps of the no-video kind, one with none), so 350 stays.

Open: the worn check in VRChat over Wi-Fi; the cause of the no-video gaps.

Worn 2026-12-15, Wi-Fi only, with the paced build (user):
- VRChat: the stream looked stable, no freeze, no lag (issue #7 closed). The one exception: while the Wi-Fi
  settings page was open, its network scans made the stream lag.
- No low frame rate at the start of a session (issue #52 closed).
- SlashCo: a few short video freezes, the sound kept playing. The cause is unknown: the headset, the PC or the game
  (issue #8).
- Multi-link: with the cable in, vrlink used USB and Wi-Fi together and switched between them correctly.
- The dashboard over a PC overlay made the room view flicker (docs/passthrough.md, issue #23).
- SteamVR's keyboard for the PC game would not stay shown in VRChat. The user does not see this with other headsets
  (issue #86).

### Picture quality (2026-11-16, read in driver_vrlink and the PC's settings)

The PC alone sizes the stream: an atlas of four square views (each eye's wide view and inset), `streamFormatWidth`
1024 because the PC's `driver_vrlink/automaticStreamFormatWidth` is false (automatic would give the Frame profile's
1280: beyond what venus decodes at 72 Hz, ~1088-1152). The headset's properties only set the game's render size. The
inset covers an inner field of 45-48° plus `steamvr/preferredFoveatedAngle` (default 0, 30-90): ~21 px/deg there,
~10 px/deg in the wide view (the panels: ~15). The bitrate is `driver_vrlink/targetBandwidth` 110 (automatic off;
Valve's default 200): ~75 Mbit/s of video, ~130 KB a frame, which the encoder fills as soon as the head moves (the
blocks). The PC draws its overlays and desktop windows into those same views, so outside the inset a desktop window
gets ~10 px/deg (text needs ~29). Levers, all PC settings: the bitrate (150-180, the link carries ~200 Mbit/s), a larger
inset (`preferredFoveatedAngle` +16..22: ~15 px/deg over 64-70°, no decode cost), the PC's sharpening
(`driver_vrlink/useSharpening`, CAS before encoding). The view size has a hard cap in driver_vrlink by the PC's NVIDIA
generation (read through NvAPI, 0x1809fad80): below Pascal 832, Pascal and Volta 1024, Turing 1280, Ampere and later
1344, applied after every setting (which the driver then rewrites with the capped value). On this PC (Pascal) a
non-foveated stream (`foveationMode` 1) is two views of 1024: fewer pixels than today's four. Tried 2026-11-16 at the
user's request: 1024 whatever the keys; the bitrate raised to 160 Mbit/s.

### The distortion shader (2026-11-16, read in vrcompositor)

vrcompositor picks its distortion shader per frame in `CGraphicsDevice::DrawScene` (0x7ab08): the achromatic ones
(`distort_ps_achromatic`, `_layered` with overlays in the pass, `_se2` that blends a stream's inset, "spatial encoding
2") only if `steamvr/enableSimplifiedShaders` is on (with `enableAchromaticDistortion` also on; both read once at
start, so a live change does nothing). `enableAchromaticDistortion` alone only changes how the distortion textures are
built. With the stream and the dashboard: ~11.6 ms of GPU a frame with the setting off, 9.3 ms on; but on, the stream
looks washed out: the simplified shaders take its texture as linear and encode it again. An sRGB view of the layer's
copy gives the right colours, but the copies made mutable for it cost ~9 ms (45 fps, compression lost?). `_se2` would
also need vrcompositor to see a spatial encoding of 2 for vrlink's submits (not found) and its own YUV input (R=Cr,
G=Y, B=Cb).

2026-11-17: on. The layer's output for vrcompositor (the wide views with their insets) is now an sRGB image of its own
when `enableSimplifiedShaders` is on (read from steamvr.vrsettings once, as vrcompositor does): `nv12_inset.frag`
writes linear light (`LINEAR_OUT`, a specialization constant), the sampler decodes it, the simplified shaders see what
they expect. Not mutable (no UBWC lost). `holo-frame-mode.sh` sets the setting with `enableAchromaticDistortion`
(Monado does the lens and its chromatic aberration; vrcompositor's pass is a copy). Measured with a stream and the
dashboard open, panels on: vrcompositor 11.8 -> 11.0 ms of GPU a frame (`vrgpu.sh`, three 2 s windows each), Monado's
warp 2.8 ms either way; colours of the stream and of the dashboard the same within 0.3/255 in vrcompositor's output
(snapshots, region means). The 2.2 ms of 2026-11-16 was not found again.

Off again the same day: worn, the whole stream turned green whenever the headset drew nothing over it (no chaperone,
dashboard closed; user). With no overlay in the pass vrcompositor draws the stream with its plain achromatic shader,
which the layer does not replace (it replaces `distort_ps_layered` only), and that shader read the frame wrongly. The
snapshots above were all taken with overlays in the pass. The layer's sRGB output stays, unused while the setting is
off; to try again, replace the plain achromatic shader too and test with every overlay hidden.

### The PC's chroma key (2026-12-02)

With the room view on during a stream, the PC draws a key colour (green) everywhere but its dashboard, and the Steam
Frame shows its dashboard over the room. vrcompositor 2.19.3 keys only in its shader for YCbCr input
(`distort_ps_achromatic_se2_ck`); the layer gives it vrlink's frames as RGB, drawn by `distort_ps_layered`, so the
key went nowhere: green over everything but the dashboard. The uniforms of `distort_ps_layered` carry what the key
needs (read with a debug build, colours in a corner of the output, region means of snapshots): each layer's 4th uint
is the key colour's index (0 with the room view off, 2 = green with it on), `frame.v4` holds the noise floor and the
upper threshold (0.30 = the host's 77/255, and 0.85). So `distort_layered_identity.frag` now keys as `se2_ck` does
(in linear light, transparent from the threshold down to 1.5 times the noise floor, premultiplied, the key's share
taken out), and the layer turns blending on, (ONE, ONE_MINUS_SRC_ALPHA), for that shader's pipelines; alpha stays 1
without a key, so the picture is unchanged otherwise. Checked: green pixels in the output, passthrough on, from most of
the picture to 0-8 % (snapshots, counts only); worn (user): the cutout around the PC's dashboard is right.

Left: the room view is drawn **over** the stream, so the dashboard still disappears (user: it fades out, then full
passthrough). The dashboard's passthrough toggle is the system layer's room view for scene apps, drawn over them. On
the Frame vrlink's submits carry the app's alpha-blend flag (bit 19, which also sets the scene alpha byte +3421/+3477)
and the room view goes under the scene. `camera.forceSceneAlphaBlending` set live is not it (user: the room view then
shows through all the time, translucent, and the toggle still hides the whole stream). To find: what vrcompositor
does with `vrlink_roomview_request` and how the Frame's vrlink makes the toggled room view an underlay (vrlink's
submit flags through the shim, the `/vrlink/steamvr/remote_roomview_*` paths). Also: with no overlay in the pass
vrcompositor draws the stream with the plain achromatic shader, which is not keyed.

2026-12-03: property 2119 is the PC side's. vrcompositor reads it as "Chroma key (virtual) room view support" (the PC's
vrcompositor logs "yes" for the vrlink HMD). With it, the room view setter (0x126ab8) stops turning the room view on
and sends `vrlink_roomview_request` to the scene app's mailbox: on the PC, vrlink's driver takes it ("SVLServer mailbox
vrlink_roomview_request", "Asking client to turn room view %s"); on the headset vrlink's `svl/client` mailbox has no
handler for it, so with 2119 set in driver_quest1 the passthrough button did nothing (worn, 2026-12-03). Removed.
How the key reaches the headset's compositor (vrlink, disassembled on the headset): vrlink tells the host its room view
state ("Room view %s, telling host", from the chaperone client's shared byte); the host then marks its frames (bits
11-13 of a 16-bit word in the frame header), and vrlink submits with bit 19 (0x80000, alpha blend: the room view goes
under the stream) when those bits are set. Measured without 2119, the room view turned on through the system layer's
mailbox (`set_camera_roomview_enabled`, what the button does; `_forsceneapps` does not turn it on), the PC's dashboard
open: submit flags 0x98018; snapshots compared on the headset (counts only): the PC's dashboard region unchanged for
21 s, 8 % of the rest of the PC's picture kept (the room view in its place).

2026-12-03 afternoon: worn, the room view still replaced the whole stream, the PC's dashboard included (user: "on
the PC side it is right, the problem is the headset's"); reproduced on the table at 13:42 (snapshot cells: 100 % of
the screen the tinted room, flags 0x98018 all the same), then at 14:02 the same test kept the PC's non-green parts
(cells equal to the room view off). So it comes and goes. What decides it, from vrcompositor 2.19.3 (read-only
disassembly): one byte, `this+0x15bf` ("chroma passthrough active"), set at 0x134748 per frame:
`pid && pid == the submitting scene app's pid (frame +3416) && shared_state.u32 at +0xc41c != 0`, where `pid` is
`/vrlink/steamvr/chromakey_passthrough_client_pid` (read with IVRPaths into `this+2560` by 0x138984, with
`remote_roomview_enabled`, `remote_scene_app_showing` and property 2119). At 0x1353ec the scene is replaced when the
room view is on and the byte is 0 (the fade-out, then full passthrough, seen worn); with the byte at 1 our layer's key
and blend put the room under. vrlink writes its pid to that path when the host has the chroma key capability (bit 45)
and `camera.roomViewStyle` is not 3 (translucent) ("Chroma key passthrough allowed"); the shared word holds the pid
of the process that called vrclient's setter (0x220be8, which also broadcasts event 830), and vrserver (0xe64a4)
clears it, with the `remote_*` paths, when that process disconnects. On the headset the word held vrlink's pid
(14:02, `/dev/shm/u1000-Shm_*` of 0xef3dc bytes, offset 0xc41c). Loggers of that word and of the paths:
`tools/headset-dev/chromapid.py`, `vrlinkpaths.c` (14:17, stream on, room view under: pid = vrlink,
remote_scene_app_showing false). Suspect: with a PC game showing, the button takes the scene apps' room view path.

2026-12-03 evening, the cause and the fix. The byte above was 1 (read-only scan of vrcompositor's memory) and the
button took the "construction" room view path (setter 0x126ab8 -> 0x1269f8: `camera.enableConstructRoomView` true,
the system layer's shared byte +0x43f45 at 1), yet the room still covered the whole stream. The room view is not
drawn under the scene here: vrcompositor draws it into its **system layer** (the overlays' texture, binding 13 of the
distortion shader), first, in a pass of its own (`tracked_camera_reprojection_simplified_rgb_nv12_ps`, blend
ONE_MINUS_DST_ALPHA/ONE, target cleared to 0), then the headset's own overlays over it (bounds lines, the dashboard's
geometry, `distort_geom_*`), and the distortion pass lays that layer over the app's eye: the room, opaque, over the
whole stream. With the system layer left out of `distort_layered_identity.frag` while keyed (test build, worn): the
PC's dashboard showed, the room and the headset's overlays did not. The Steam Frame draws the system layer in the
distortion pass (`renderSystemLayerInDistortPass`, with `useFacetRenderer`): set here, vrcompositor crashed at its
first frame (SIGSEGV at 0x2dc6f4, no render target bound while drawing "Aurora Sky and Floor"; as on 2026-11-08), and
Facet runs at ~30 fps here (docs/performance.md). So the layer does it: vrlink's shim publishes the flags of each
picture's submit (`quest1_views.h`), the layer finds the room view's shaders by their SteamVR files and makes a twin
of each of their pipelines that writes no alpha, bound instead of it while vrlink's last picture (under 0.3 s old) has
bit 19 (`qd_room_pipeline`). The system layer's alpha is then the headset's overlays' alone and its colour those
overlays over the room, and the distortion shader puts the keyed picture between them: the overlays, then the stream
(premultiplied), then the room; exact where the overlays are opaque or absent, the room taken as the layer's colour at
their soft edges. Checked: a debug build painting the system layer's alpha showed 0 everywhere but the headset's
overlays with the room view on, and the stream's alpha 1 on the PC's dashboard only; snapshots (viewed downscaled,
deleted) with the PC's desktop view open and the room view on: the dashboard over the room in both eyes, the
headset's overlays over it; the layer's log switches between keyed and not as the room view goes on and off (flags
0x98018 / 0x18018). Left: a thin green line at the top of each eye with the room view on (the key's edge).

Plan:
0. ~~Capture vrlink's own output~~ done (above).
1. ~~`/dev/video-dec0` and a decode test~~ done (`vrdevice_path`, items 5 and 6).
2. ~~Vulkan dma-buf import shim~~ done (items 2 and 6).
3. ~~The picture in the headset~~ done (items 8-11), in 8 and 10 bits, a new picture each frame, a sharp centre. Next (docs/todo.md):
   the stream trembles, flashes black now and then and runs below 72 fps (item 11); vrlink's exit hang.
4. Alternative: ALVR or WiVRn (PC-side driver + headset client with V4L2 or software HEVC decode). 1-2 weeks, avoids Valve's stack but loses Steam integration.
Not worth pursuing: patching vrlink (internal interfaces `IVRMailbox`, `IVRBlockQueue`).

### The picture composited by Monado (2026-12-04)

While vrlink streams, vrcompositor's eye passes rendered its system layer (the dashboard, the pointer, the room view)
into its own images, then its distortion pass laid them over the layer's copy of the picture into Monado's buffers
(5 Mpx written with a heavy shader), and Monado's warp read that again for the lens. Now, when the frame has eye
passes, they render straight into Monado's buffers as in scene mode, the distortion pass is dropped, the picture is
copied into stream buffers of its own (`Q1D_BUFFER`, half `Q1D_STREAM_HALF`: 1024x3200 UBWC, 12.5 MB each, up to 4),
and each `Q1D_FRAME` carries what the distortion pass would have done with it (`q1d_stream`): vrcompositor's
re-projection of the picture as a 3x3 map of the frame's NDC, read on the CPU from the pass's uniforms (binding 4 the
frame's, 2 the layers' from the stream pose's snapshot, 3 the eye's from the host memory vrcompositor copies it from;
`src/vklayer-steamvr/quest1_compose.c` has the layouts), the view's place in the atlas, the insets, the PC's chroma
key, the colour scales. Monado's warp puts the picture under the frame per colour channel in the pass it runs anyway
(`quest1_compose_spv.h`, from the GLSL in its comments): the picture is resampled once instead of twice.

When it applies: every frame while the stream shows. With the dashboard closed and nothing else drawn over the
stream (a game), vrcompositor runs no eye pass and its distortion pass drew the picture alone into Monado's buffers;
such a frame is now composited too, as an `empty` one: vrcompositor's barrier before it reads the picture decides
(no eye pass came before it in the command buffer: rptrace, 2026-12-04), the copy goes into a stream buffer, the
distortion pass is dropped, and Monado's warp reads the picture alone with a variant of the shader (`EMPTY`) that does
not read the frame's buffer: its sampler's opaque black border at the buffer's edge is computed instead, as a bilinear
tap of an empty buffer gives it, in a band where blue's place (the nearest to the edge: the chromatic aberration
scales it out from the lens centre) is within 8 texels of it. Computed in every pixel the border took 1.2 ms of the
4 ms. Not composited: SteamVR other than 2.19.3, the simplified shaders (Remote Play's spectator too until 2026-12-16:
"The spectator view composited by Monado" below). After 10 s without a composited frame the stream buffers are freed
in the layer and in Monado (a `Q1D_BUFFER` of width 0), and made again at the next one.

(Until 2026-12-22, "The sharp centre lost its detail in our copy" below.) The stream buffers hold only the rows the copy writes (`qmc_pack_make`, 2026-12-04 night): in the atlas, each inset's
own view (1024 rows) holds just its tile (~530 rows), so the wide views and the tiles are packed one after the other,
1024x3200 instead of 1024x4096 (3.5 MB less a buffer, 14 MB for four). Monado reads a stream buffer only through the
coordinates sent with each frame, which the layer moves to the packed rows; the copy draws the frame shifted up into
each piece. A change of the insets' places beyond the tiles' 16 spare rows makes the frames go the old way until the
buffers are freed and made again. Up to four buffers are made: with the GPU late, Monado holds three frames (one shown,
one pending, one queued) while the next copy goes into a fourth. A test build capped at three refused a buffer ~16
times a second, and still ~3 times a second with each buffer freed at Monado's `Q1D_RELEASE` (kept since) rather than
when its swapchain image takes a new frame, three frames later; a refused frame goes the old way (~3 ms more of
vrcompositor's GPU). Frames with no app layer at all (the layers' count 0: ~1 % of the simulator's frames, in bursts
as the dashboard opens or closes) have no view: the picture shows in neither path then.

Measured (stream simulator, panels on at brightness 2, GPU at 710 MHz, `gpuexcl.py`), composited / not:
- dashboard open: Monado 4.9 / 2.6 ms, vrcompositor 6.9-7.0 / 10.0-10.4 ms a frame; the GPU is saturated either
  way and the dashboard's web view gets the time freed (1.85-2.0 / 1.2 ms of GPU a vsync);
  its inner cells too (no inset, inside the picture's view: ~60 %) drawn without those per-pixel tests: Monado 4.85 ->
  4.55-4.7 (snapshots, dashboard shown: composited / not within two snapshots' noise);
- dashboard closed (the empty frames): GPU 54 -> 30 % busy (7.5 -> 4.2 ms a vsync): vrcompositor 4.87 -> 1.24 ms a
  frame (the layer's copy alone), Monado 2.70 -> 3.0 (the picture's three taps 2.35, the inset 0.6, the border's
  branches the rest, test variants on 2026-12-04: 3.67; then the cells that need the taps alone, ~60 %, drawn with the
  shader's `INNER` variant, warp_split_inner, and the cells beyond the frame not at all: 3.0); 71.6-71.9 fps, every
  frame fresh, no frame without a picture. Monado's warp thread: its mesh 0.65 -> 1.85 ms of CPU a vsync (the
  picture's mesh, the cells' classes; per cell and corner instead of per vertex, and read back from the index
  buffer's uncached mapping, it took 6 ms and Monado missed 2-5 fresh frames a second). With a real stream from the
  PC (same evening, dashboard closed, A/B): GPU 76-77 -> 54 % busy, Monado 2.72 -> 3.05 ms, every frame fresh.
- Snapshots of Monado's output (`QUEST1_WARP_USAGE=0`), composited against not, dashboard open and closed: every
  region the same within the stream's own frame-to-frame noise (two snapshots of each, a 4x4 grid of regions per eye,
  `snapcmp.py` in `tools/headset-dev`). The empty frames' edge (the black outside the frame, in each eye's corners):
  pixels black in one snapshot only and the mean difference there as between two snapshots of one path (75 / 94 px of
  361200, 0.06-0.07 a channel).

What the composition shader costs (Monado's warp, dashboard open, ms): a pass writing a constant 0.98; reading its
texture coordinates (18 floats) 1.85; the picture's three taps 2.26; the frame's three 2.53; both 4.82; the shader
4.85. The picture is not read where opaque overlays cover it (1.1 ms less with the dashboard open). Tried and dropped:
reading the frame's buffer only in a rectangle around what the eye passes drew (and its edges, where the sampler's
opaque border shows), tested per pixel: 6.3 ms, the test cost what the taps it saved did; without the frame's taps at
all, 3.94. Flattened branches (the first version): 7.2 ms.

Found on the way: an image acquired without `qs_reserve` (no eye pass rendered into it) kept the head-locked overlays
and the picture of the image's previous frame: Monado drew them again under and over such frames. Unseen (the frame
covered them) but 1.6 ms of its GPU a frame with the dashboard closed; such an image now starts with neither.

The keyed path (the PC's chroma key with the room view on) is composited by the same shader's `KEYED` variant. Run
2026-12-05 with the simulator's keyed submit flags (its stream holds no key colour, so the picture covers the room;
what the key leaves out is not checked), the dashboard closed, the room view on, GPU at 710 MHz: 0 frames without a
picture, vrcompositor 69.4-70.8 fps, its GPU 8.6-9.1 ms a vsync and Monado's 4.5 (GPU 100 % busy). The same case
before the composite (docs/passthrough.md, 2026-12-04): vrcompositor 12-12.5 ms a frame, 48-60 fps worn. With the
room view off and keyed flags (which the PC sends only with the room view on), vrcompositor still draws its eye
passes (7.8-8.2 ms) and drops to 48-65 fps. The A/B switch of this work (`nocompose` in `/tmp/quest1-layer`) was
removed before the branch was merged (2026-12-05).
Test pitfalls: `vrdash hide` no longer closes the dashboard (it reports visible: 1 after); a system button press from
`/tmp/quest1-ctrl-press` does, but setting the simulated controllers back to disconnected opens it again (write
`right connected <s>` before the press). And the simulator's keyed runs never ran the `KEYED` variant: its stream
holds no key colour, so the layer saw no key and Monado composited it plainly; the 4.5 ms above is the plain path.

**The keyed picture's cost, with a real stream (2026-12-05).** User, worn in VRChat: with the room view on during a
stream the headset lagged hard, dashboard open or not. Real stream from the PC (SteamVR's home), panels on at 2 %, the
dashboard really closed (system press) then open, the room view through the system layer's mailbox, three 13 s
windows each:

| | vrcompositor | Monado's warp (GPU) |
| --- | --- | --- |
| room view off | 71.6-71.9 fps | 3.2-3.4 ms |
| room view on (the PC keys its picture), before | 46-52 fps | 10.4-10.5 ms |
| the key taken once a pixel | 67.6-71.6 fps | 7.2-7.3 ms |
| and one layer shown as stored | 69-71.9 fps (mostly 71.5) | 6.0-6.3 ms |

The `KEYED` variant took the key per colour channel: three RGB taps of the picture and three of its inset, each
decoded from sRGB, and the overlays decoded three times, in every pixel. Now the key is taken once, at green's place,
from the tap that gives green (all three channels of it), each channel's colour still at its own place (the lens'
chromatic aberration); the alpha of the key's edge is green's for all three channels, a fraction of a texel from
where red's and blue's were. And as in the plain path, where one layer alone shows it is the output as stored: the
picture where it is opaque and no overlay covers it, the overlays (the room view) where the key leaves nothing of
the picture; only the key's edges and the overlays' translucent parts are blended in linear light. Checked in a
downscaled snapshot (deleted): the room under the PC's picture, its menu bar over it, 8 greenish pixels of 72,000.
Worn look pending.

**Micro-freezes in a heavy game (2026-12-05).** User, worn, VRChat over Wi-Fi: small freezes of the view. The
headset's side held: vrcompositor 71-72 fps and no late commit from 13:12 on, no memory stall in the freeze capture.
The PC's counts for the session (`vrlink_pa_<date>.json`, 37,393 frames in ~8.6 min): Mispredicted 32,177 (as usual),
DegateSkipped 3,052 (8 %: the PC's pacing skipped them, with AppSlow 2,639 and RenderGpuSlow 2,697: VRChat and the
PC's GPU), NotDisplayed 1,578 (the room view's GPU cost on the headset at that time, fixed the same day: "The keyed
picture's cost"), DisplayedLate 1,282, NotEncoded 200, NotReceived 199; DecodeSlow is attached to 10,161. The PC also
sent black pictures (234 in the session, "black picture from the PC" in the shim's log) at the seconds its
vrcompositor logged "WaitForAcquire timed out (FAILED); rendering the next frame before the driver took the sync
texture": the layer shows the last picture instead (a run of 32 frames at 13:13:15, ~0.45 s), a freeze rather than
a black flash. `vrlink_aftm` (410 frames sampled): encode 7.2 ms p50, decode 10.8 ms p50, network (Send End ->
Receive) 2.0 ms p50 but 171 ms p99 (196 max), and one gap of 411 ms with 3 packets received. The Wi-Fi's power
saving goes off with a stream's traffic (q1-wifipower: seen in the streams of the next boot; that session's
journal went with the reboot), the link at -35 dBm, no scan and no driver message at the gaps (the
`__hdd_ioctl ... cmd: 35585` lines every 2 minutes are a Chromium thread's wireless-extension read, harmless). Left:
docs/todo.md.

The same afternoon the user, having worn it: at those freezes "the whole picture jumped a little, it was not
re-projected right". Measured on the table with a real stream (PC's SteamVR dashboard in the picture), Monado's
output under a fake 4°, 2 Hz yaw (`fake-motion-monado.patch`, `mjit.py` with each snapshot's time), the PC's UDP
dropped on the headset for 300 ms four times (iptables, both links), and vrlink's submits logged
(`tools/headset-dev/posewatch.c`, read-only, on the shim's `/dev/shm/quest1-vrlink-poses`):
- During a cut vrlink submits its last frame buffer again at every frame, with that picture's own pose (the same
  pose to the last digit), then often nothing at all while it recovers: a 250-300 ms cut became 290 ms to 1.02 s
  without a new picture (the shim's "no new picture for 763 ms ... 4 packets in": the packets stop coming, the
  decoder is idle; it is vrlink waiting for the PC, not the decoder).
- Held pictures stay in place: in 5 snapshots taken 345-886 ms into a hold, the stream's regions were 1-4 px from the
  world-locked marker (q1marker) while the head swung ±60 px; fresh pictures in the same run, 0-3 px. The first
  picture after a 1 s hold, 26 ms old: 1 px.
So the re-projection of a frozen picture is right for the head's rotation. What still moves at a freeze is what the
re-projection cannot know: the picture's content stops (the player's own motion with the stick, others moving) and
jumps ahead when the next picture comes, and the head's position is not re-projected (rotation only). Hiding that
needs pictures made in between (the PC's motion smoothing, or motion vectors and depth the stream does not carry);
the lever on the headset is fewer and shorter freezes (the network gaps, docs/todo.md).

### Each picture drawn with its own insets (2026-12-08)

Worn, in VRChat: the whole stream (the game, its menu, a PC overlay in it) jumped for one frame each time the
headset's dashboard opened and each time it closed, never what the headset draws itself; the same "older frame" right
after a game freeze, as the PC's SteamVR grid faded out. Measured with the dashboard opened and closed through the
driver's simulated presses (`/tmp/quest1-ctrl-press`, `left system`):
- The pictures' poses were not it: vrlink's submits (`posewatch`) were as smooth across the toggles as elsewhere.
- The PC changes the insets' places about 0.8 s after the dashboard opens or closes (`tools/headset-dev/viewwatch.c` on
  `/dev/shm/quest1-vrlink-views`: once per toggle, the left inset 0.398-0.781 wide with the dashboard closed,
  0.272-0.908 open). With them the frames switch path (the packed stream buffers no longer fit: "the picture's size
  or insets changed ... composited by vrcompositor until they go"; a per-frame trace of the composition, test build).
- The layer read the views where the shim had last published them, at three moments of a frame (the copy's inset
  tiles, the distortion pass's insets, Monado's composition at the submit), not the views of the picture it drew: at
  the change, one frame drew a picture with the other picture's insets, so the sharp centre of each eye (where a menu
  sits) showed another part of the atlas.

Now the shim publishes each submit's views with its pose (`/dev/shm/quest1-vrlink-picture-views`, a file of its own,
`quest1_views.h` `q1_picture_views`, under the pose's number), the layer takes the views of the submit whose pose it
picks for the copy (`qsp_picture`) and draws that picture with them everywhere (`qcp_views`); only the choice of path
before the copy (`qmc_want`) still reads the newest views, those of the picture it will most likely copy. The layer
logs each change of the pictures' insets with the time of day ("the pictures' insets moved"). Checked: worn, the
dashboard opened and closed several times with the head moving: no jump any more (user). The jump after a game freeze,
as the PC's grid fades out, is gone too (user, 2026-12-12: "we fixed that").

### Steam's UI during a stream: the shim's checksum pass, 3 reads of every datagram (2026-12-12)

The user: with a stream running, using Steam on the headset's dashboard lags. Measured with a real stream (headset on
USB and Wi-Fi, panels on, nobody wearing it; `realsteam.sh`: dashboard hidden, shown, a box animated on Steam's VR
page, home -> library -> back clicks): vrcompositor kept 71.0-71.9 fps and Monado showed every frame in every phase,
but Steam's UI starved: the animated page drew 5.0-8.2 fps (22-25 without a stream), a click settled in 4-10 s (2 s
without), its renderer main thread waiting 1.6-7.5 s a click for a CPU. The big cores were 87 % busy; vrlink's two
receive threads (`RXT<address>`, one a link, real-time) took 60-70 % of a core each, and `perf` put 39 % of one in
the shim: `gate_apply` 18 % and `dgram_ok` 16 %. Both read the whole datagram byte by byte to compute its check (the
XOR of its words, see above): `dgram_ok` for every datagram, `gate_apply` twice (before and after renumbering) for
every video datagram handed on.

Now the XOR reads eight bytes at a time, and `gate_apply` folds the bytes it changes into the check (`dgram_patch`)
instead of reading the datagram twice more. Checked against the old code on 2 million random datagrams and patches
(on the headset, aarch64): 0 differences. Real stream after (one session; the PC idle in SteamVR's home): each receive
thread 19-24 % of a core instead of 60-70, the shim 12 % of it; Steam's animated page 17.6 fps instead of 5-8; clicks
3.0-3.4 s; vrcompositor 71.3-71.9 fps, Monado every frame shown, no stream event (no picture gap, no frame cut short).
With the headset on Wi-Fi only there is one receive thread, so half of this.

### A night-long run: no drift on the current system (2026-12-16, issue #16)

Issue #16 came from 2026-11-13 (above): on a system that had run for hours with many sessions, the stream was 16.6 px
rms off the world in Monado's output (2.5-3 px after a reboot), and vrcompositor went from 64-71 to 55 fps in 90
minutes. Measured again over one night, nobody wearing the headset, headset on Wi-Fi only, panels at the minimum
brightness and on only in short windows (`tools/headset-dev/longrun.sh`; Monado built with the force-worn and
`fake-motion-monado.patch` test patches, `QUEST1_WARP_USAGE=0` for the snapshots, all removed after the run).

- **8 h without a stream** (SteamVR's home, Steam running; a 90 s window every 15 min): 32 windows, vrcompositor
  71.7-71.8 fps, Monado every frame warped fresh, 0 late commits, 0 missed vsyncs. The resources sampled every
  minute (memory, swap, zram, kgsl, and per process: RSS, swap, fds, threads, GPU memory) were flat, except two steps
  that came with two Monado builds run on the headset during the run (vrcompositor's fds 422 -> 463 -> 573, swap
  343 -> 636 MB); after the second, more than 4 h flat (fds 573 ± 1, 520-565 MB available).
- **2.5 h of Steam Link VR** (one session, no cut; the PC in VRChat's home world for the last 1.6 h; a 90 s window
  every 10 min): flat as well over the 1.6 h (vrcompositor's fds 709 -> 711, vrlink 37 MB and 197 fds throughout,
  swap 559 -> 574 MB, steamwebhelper's GPU memory going down). vrcompositor 70.2-70.5 fps in every window, no slowing
  down. But Monado warped only 67.6-68.3 fresh frames a second, with 750-890 late commits and 3-14 missed vsyncs per
  window, GPU busy 75 %; the window just after the stream stopped was back to 71.8 fps and 0 late. Whether this comes
  from the stream with a real game or from the test build is a separate item (issue #100).
- **Placement** (`mjit.py`, 20 snapshots under a 4° 2 Hz fake yaw, every 10 min, 9 series): the head-locked marker
  0 px in all 180 snapshots; the stream's regions (3 in the left eye, 1 in the right) against the world-locked marker:
  2.2-3.3 px rms per series (max 5 px), both eyes alike, and no growth over the 1.5 h. One series was 6.7 px: there
  the world-locked marker (0.85 m away) moved up to 21 px vertically while the stream's far content moved 1-2 px, a
  jump of the tracked position seen as parallax (vrlink submits no depth, see above), not a stream error. It came
  with the dawn (the user's reading, and the logs agree): Meta's tracking logged "All submaps have bad map tracking"
  3 times from 06:00 to 07:00, 290 times from 07:00 to 08:00, started a new submap around 07:45, and q1trackd
  absorbed position jumps at 07:03, 07:05 and 07:24, while the room went from dark to daylight.
- The remaining error followed the head's displacement, not its velocity: the stream moved 4.8 % more than the world
  (fit over the 180 snapshots; 1.7-2.2 px left per series around it). It is the measurement, not the stream (checked
  the same day, VRChat, test build as above):
  - Not the composition by Monado: with `/tmp/quest1-spectator` (the layer hands the picture back to vrcompositor's
    distortion pass; Monado's log then shows no frame "over Steam Link VR's picture"), 3 series each, alternated:
    +3.9 % composited by Monado, +3.8 % by vrcompositor.
  - Not the PC's projection: the shim logs the projection each picture was rendered with (its
    `VRTextureWithPoseAndDepth_t` depth projection, "the PC's projection" line): the PC's tangents are the HMD's own
    (`GetProjectionRaw`) to 1e-4 in both eyes.
  - The lens: the snapshots are of Monado's output after the lens distortion, where the pixels per degree change across
    the eye, and the world marker (680,330, low in the eye) was measured at another place than the stream's regions
    (nearer the centre: +4 to +8 % by region). With the two swapped (the marker at the bottom and the stream measured
    at the centre, then the marker at the centre and the stream at the bottom, same x), the two ratios give the
    stream's own gain, 0.991-0.996 (0.3 px for 60 px of motion), and the lens's, 1.075 between those two places.
    So `mjit.py` compares regions only against a marker at the same place in the eye (AGENTS.md's "compare regions
    close to each other" holds for yaw too).

So the 16.6 px and the slowing down did not come back in 10.5 h on the current system (vrcompositor's fence leak was
fixed by PR #4, and the memory work since), and the stream is placed right to 0.5 %. Not covered: many stream sessions
in a row on one boot, which is what the 2026-11-13 system had been through.

### The PC's view shook again: vrserver's lead on the head pose is now 1 s (2026-12-16)

The user: the headset still on the table, the PC's view of the stream (its VR view, the spectator) shook a little,
and in general far more than the headset's view. Measured with the headset still (`posewatch`, the poses each picture
was rendered with, 20 s): 0.029-0.037 deg rms from one picture to the next (up to 0.18), when the pose the driver
writes for vrlink (`/dev/shm/quest1-hmd-pose`, 193 a second) moved 0.004 deg rms and changed 0.010 per 1/72 s.

The shim no longer gave vrlink that pose at all (a test shim, not kept: the rate set to 0, the orientation frozen, the
pose turned 5 deg: the PC's poses did not change). Its log of why: every read left out with "no lead". vrserver's time
on the raw pose (see item 12) was 1.005 s after driver_quest1 gave it, panels on or off, where it was 35-39 ms on
2026-11-12, and the shim took only leads under 100 ms. So vrlink sent the PC vrserver's own pose again, which moves in
steps at the headset's frames and has no velocity: the 2026-11-12 shaking, and the rate braking of 2026-11-21 was not
applied either. When vrserver's lead changed is not known (2.19.3 since 2026-11-17; the braking was measured working on
2026-11-21).

Now the lead is taken whatever its size, up to 5 s (`src/v4l2shim/quest1_pose_lead.h`, `test_pose_lead.c`). Measured the
same way after: 0.0066 deg rms yaw, 0.0078 pitch from one picture to the next (max 0.036), five times less; the test
modes showed the rest is the angular velocity's noise through the PC's prediction (0.0018 with the rate at 0, exactly 0
with the pose frozen: the path to the PC adds nothing). User, worn, VRChat: good on the PC, in the headset and in the
spectator view; the headset's frame rate drops while the spectator view runs (issue #101).

### The spectator view composited by Monado (2026-12-16, issues #100, #101)

The user, worn: with a Remote Play session showing the headset's VR view on the PC (Steam's settings, Remote Play,
the headset's "Connect"; docs/desktop.md "Remote Play spectator") during a Steam Link VR stream, the headset's frame
rate dropped, and the PC's picture flashed black. Measured with nobody wearing the headset (`QUEST1_IGNORE_PROX=1`
drop-in, brightness 2, the normal Monado), the PC in VRChat's home world, 90 s windows: vrcompositor's fps (the
layer's `display:` lines), Monado's fresh frames, late commits and missed vsyncs, the GPU's busy share, and the mean
luma of the spectator's frames, read both on the headset (Monado's `/dev/shm/quest1-spectator`) and on the PC (the
Remote Play window). With the dashboard opened, scrolled, closed every ~14 s (the left menu button simulated through
the driver, the bar's popups opened over CDP):

| | vrcompositor | late commits / 90 s | GPU busy | black spectator frames |
| --- | --- | --- | --- | --- |
| stream, no spectator | 71.5-71.6 fps | 0 | 43 % | - |
| spectator, before | 69.2-69.8 (min 66.1) | 0-2 | 65-66 % | 56 of 3,621 copies: 18 runs, up to 0.6 s |
| spectator, the picture kept in Monado (1 below) | 66.1-67.0 (min 58.8) | 41-80 | 54 % | 26 of 9,159: one or two at a time |
| spectator, the three changes, 30 min | 70.9-71.3 (min 69.0) | 0-2 | 51-53 % | 0 of 64,438 |

Three causes, three changes:

1. **The picture went back to vrcompositor for the whole session.** Since 2026-12-04 Monado's warp composites the
   stream's picture ("The picture composited by Monado" above), but the spectator's copy is of vrcompositor's frame
   buffer, which has no picture then: the layer sent it back to vrcompositor's distortion pass while a session ran.
   Now Monado's copy (one compute pass, `comp_window_mdp_spect.c`) composites the picture under the frame as the warp
   does, from the same Q1D_FRAME parameters (the 3x3 map, the view, the inset, the PC's key, the colour scales; a
   uniform buffer, the push constants being full), and the layer keeps the picture in Monado's path whatever the
   spectator does. This also ended the long black runs: those came from vrcompositor's path.
2. **Remote Play's watching icon, a head-locked overlay, read over the whole panel.** Steam shows the wearer a small
   icon for the whole of a session. Head-locked overlays are drawn apart (docs/direct-scanout.md), and the composited
   warp read them, per colour channel, in every pixel of the panel: 4.35 ms of warp GPU a vsync without the icon
   (`nohud` test), 7.3 with it, and Monado late. Now the warp draws the panel without them, then again only in their
   rectangle (the scissor the frames without a stream already use): 4.45 ms with the icon.
3. **Frames without a view of the picture.** vrcompositor's frames with no app layer (one or two at a time, as the
   dashboard opens or closes and as its popups come and go) have no view of the picture: composited by Monado they
   showed black in the headset and in the spectator. The layer now keeps the last view for up to 0.5 s
   (`src/vklayer-steamvr/quest1_keep_view.h`, `test_keep_view.c`) and counts them ("N without a view: the last one
   kept"): 122 in the 30 min. Longer gaps still show none.

With the head moving (`fake-motion-monado.patch`, a 4 deg 2 Hz yaw), the session and the dashboard as above: 70.0-70.2
fps (min 66.3), no late commit, no black copy out of 7,131. Left: vrcompositor is 0.2-0.7 fps lower with a session than
without one (1.4-1.6 with the head moving), in its dips as the dashboard opens and closes. Not looked at worn yet.

**Issue #100** (Monado missing ~4 frames a second during the night of 2026-12-16 with a game streamed) was the second
cause above. The night's placement test had a head-locked marker (`q1marker`) on all along. VRChat streamed, no
session, 90 s windows:

| | warp GPU | late commits | GPU busy |
| --- | --- | --- | --- |
| Monado before, no marker | 3.74 ms | 0 | 39 % |
| Monado before, the night's two markers | 7.16 ms | 51 | 61 % |
| Monado now, the two markers, the head moving | 4.82 ms | 0 | 46 % |

The night's 750-890 late commits a window were more than the 51 here; its build also wrote linear outputs
(`QUEST1_WARP_USAGE=0`, for the snapshots) and moved the head, not measured together again. Without a head-locked
overlay the normal Monado was never late: 12 windows of 90 s that day.

### Worn again: the room view, the dashboard and two controllers at once (2026-12-16 evening, issue #101)

The user, worn, with the three changes above: much better, but small lags, black flashes, green ones in the spectator's
picture, and the room view itself lagging with the dashboard open, worse with the spectator. That session's logs: 24-28
fps with the room view, the dashboard and the spectator, 48-56 without the room view.

**Why the bench had not shown it.** It had no controllers, and the room view was off. With the dashboard open and
controllers awake, vrcompositor also draws their models, the pointer and Meta's hands; near the edge of the play area, or
with the headset lying outside it, the bounds. `tools/headset-dev/spectbench.sh` now simulates two controllers. Two more
traps, met the same evening: the simulated controllers were placed along the room's axes (out of sight in one session,
filling the view in the next; now 55 cm in front of the head), and the real controllers, awake on the desk, are drawn
whatever the bench asks for (`71 fps without controllers` was then `61` with nothing else changed).

What cost the most, each measured on its own (GPU time, SteamVR 2.19.3, an eye's render of 1500x1664):

| | before | after | how |
| --- | --- | --- | --- |
| a head-locked overlay (Remote Play's watching icon) | 2.7 ms a frame | ~0 | its pass covers its own rectangle, and the eye's pass is not stored and loaded again for it (`quest1_hud_rect.h`) |
| Monado's warp, keyed picture | 6.5 ms | 4.8-5.6 | the second picture is read only where the key shows it |
| the spectator's picture | 4.0 ms each | 1.4-2.0 | two render passes and copies instead of a compute pass; its shaders are compiled on a thread of their own (the panels had held 87 ms as a session began) |
| the play area's bounds | 2.0 ms a frame | 0.3 | each line's quad, 4 cm wide, drawn as the band of pixels its shader keeps (`quest1_bounds.c`) |
| the controllers' bodies | 2.2 ms a frame | 0.9 | their 2048x2048 texture was read with a mip bias of -3.2 and a 16x anisotropic filter; now at the detail shown (`geom_model.frag`) |

The bounds, switched live between the three ways, three rounds in one session: SteamVR's quads 52.8 fps, the bands 58.7,
no bounds 59.2. A cheaper fragment shader had been tried first and changed nothing (the area is the cost); its commit
claimed a gain that came from the bounds not being shown in the second run.

2026-12-18: the bands did not show in the headset either, and were removed (below, "The play area's bounds are
SteamVR's again"). Their 58.7 fps, next to 59.2 without bounds, was most likely the bands drawing nothing.

vrcompositor's fps at the end, VRChat streamed, a spectator session and two controllers in every case, two rounds of
20 s each:

| | worn, before | bench, after |
| --- | --- | --- |
| the stream | - | 71.2-71.9 |
| the dashboard | 48-56 | 71.5-71.9 |
| the room view | - | 70.9-71.4 |
| the room view and the dashboard | 24-28 | **59.5-61.3** |

**Green flashes in the spectator's picture.** They came from change 3 above: the kept view of the picture had lost its
chroma key, so the PC's key colour showed for a frame. The key is now kept with the view
(`test_keep_view.c`; `tools/headset-dev/spectgreen.py` counts such pictures).

**When SteamVR does not run, the spectator sees black**, without a cursor, instead of Big Picture's flat window
(docs/desktop.md).

**Twenty minutes of it** (21:33-21:54, VRChat streamed, a spectator session, two simulated controllers, the room view on
for half of the time, the dashboard opened, two of its popups used and closed, 21 times): vrcompositor 70.7 fps on
average, 44 of 252 windows of 5 s under 70, 9 under 65, 7 under 60, the least 56.1. 0 of 41,745 spectator pictures green,
0 of 41,654 black, no stall of the stream, no gap in the tracking's data (`stallcatch.py`).

All the windows under 60 were in the first two minutes, in the same state as later ones at 68-71. What differed: the
play area's bounds, which SteamVR shows or hides by itself with where the headset and the controllers are. They are seen
in the number of render passes merged a frame:

| room view + dashboard + spectator + controllers | render passes a frame | fps, mean (least), 5 s windows |
| --- | --- | --- |
| bounds shown | 108 | 62.2 (56.1), 10 |
| bounds hidden | 25 | 69.5 (67.6), 29 |

(The number of passes is the evidence; the draws themselves were not logged in this run.) In the other states the bounds
change nothing that shows: 71.1-71.7 fps with and without. So the bench's 59.5-61.3 above is the case with the bounds.

**Left: the last case, with the bounds shown (issue #105).** There the GPU is busy 86-89 % of the time and
vrcompositor's render thread takes 11.3 ms of CPU a frame (6.3 for the stream alone, 7.6 with the room view, 9.1 with the
dashboard), partly one after the other, so a frame takes ~16.4 ms. No single draw stands out any more: the room view
~2.2 ms of GPU an eye with the eye's clear, Monado's warp 5.6 ms, the spectator's picture 1.9 ms about 28 times a second.
On the CPU the Vulkan driver has 31 % of the thread, vrcompositor 28 %, vrclient 21 %, our layer 19 %. Without a spectator
session the same case held 71.5 fps (one session of that evening, the real controllers' state not noted). The
bounds' GPU time is mostly gone (table above), so what they still cost is thought to be the CPU's: ~85 more render passes
and as many descriptor set copies a frame, each through vrcompositor, our layer and the driver. Drawing them in one pass
with one set is the next thing to try.

### The gate ran out of room in a heavy world: freezes of ~200 ms (2026-12-18, issue #8)

Worn in a heavy VRChat world, over Wi-Fi with the USB cable in (the stream then comes over both links). The user said it
lagged a lot. Read live from the headset and the PC's `vrlink_aftm` CSVs, 01:27-01:36, one vrlink process:

- The headset's own rate held. vrcompositor ran at 71.0-71.8 fps, and Monado warped 71.8 frames a second with none late.
- The stream brought ~24 pictures a second. Many came 5-6 vsyncs (70-85 ms) apart. The headset decoded a picture in
  15.9 ms p50 and 20.9 ms p90.
- **The gate ran out of room 8 times** (`video message N: no room to hold it (1040 bytes), dropped`). Each time it
  dropped the frame and asked for a keyframe, which came 170-230 ms later. That is a picture freeze, though nothing was
  lost on the air. The gate held at most `GATE_HELD` 1536 datagrams. The PC's datagrams were ~1040 bytes, so that was
  ~1.5 MB, and a keyframe in that world is 1-2 MB. The frames that wait behind a keyframe need room too.
- 5 aborts by vrlink itself (`too many packets were missing even to retransmit`), 175-340 ms each without a new picture.
  Meanwhile the headset counted 0 UDP receive buffer errors and 0 wlan0 drops. Where those packets go is not known yet.
- `NBUF alloc failed` came only in the first two minutes of the stream, as on 2026-11-20 (below).

The fix: the gate now holds up to 4096 datagrams, ~4 MB, two keyframes of a heavy world (`src/v4l2shim/quest1_gate_pool.h`,
test `test_gate_pool.c`). Its slots are now handed out from the top when they were never used, instead of from a free
list built over every slot at the start. That list wrote every slot, so every page of the 6.8 MB array. Now a page costs
memory only once a burst reaches it. When the pool still runs out, the log line also says what held it: datagrams in
frames waiting for missing ones, or datagrams queued for vrlink on each socket. That tells a slow reader from a frame
that waits. Built and installed the same night. Not yet measured: the next worn run in the same world counts the
keyframe asks.

### Black bands at the view's edge on head turns with the room view on (2026-12-18, issue #112)

Worn during the same session, with the room view on. The room itself moved smoothly with the head, but on a head turn
black bands came in at the side of the view, until the PC's next picture. The warp places the PC's last picture where the
head was when the PC drew it. Between two pictures, a head turn shows the space beyond that picture's view. The keyed
path of Monado's warp made that space black, as the path without a key does (`in_view()`). Black is not the key colour,
so the key left it opaque, and it covered the room. Now nothing of the picture shows outside its view (its alpha times
the view test), and the room view shows there, as it does where the key is. The path without a key keeps its black,
because there nothing else is behind it. The shader is in `quest1_compose_spv.h` (GLSL in its comments, SPIR-V from
`glslangValidator -V`; the unchanged source regenerated the committed words exactly before the edit). Installed
2026-12-18. The check: a worn head turn with the room view on in a slow world. The stream simulator cannot test it,
because its stream holds no key colour.

Worn after it: the stream picture's edge was fixed, but on fast turns a black half circle stayed at the side of the
view. That is the warp reading past vrcompositor's render, for everything it draws (docs/direct-scanout.md, "the render's
edge stretched on fast head turns").

### An older picture for one frame? A detector (2026-12-18, issue #8)

Worn, VRChat over Steam Link VR, after the fixes above: "it looks like it shows an old picture for one frame", now and
then. Nothing in the logs said so. The layer counted frames with black holes, not pictures out of order. vrcompositor
held 71-72 fps, and Monado had no frame late. The layer now keeps a signature of the luma samples it already reads from
each new stream picture, for the last 8 pictures (`quest1_repeat.h`, test `test_repeat.c`). A picture equal to one shown
2 or more pictures before, while the last one differed, is logged with the time of day: "an older picture shown again
(N pictures back)". Decoded pictures match bit for bit only when they are the same picture, and flat pictures are left
out. Where such a picture comes from (vrlink re-submitting a buffer, the decoder's output ring, the copy into the stream
buffers) is the next step, once one is caught at a time the user felt it.

### The cause: a picture placed with another picture's pose (2026-12-18, issue #8)

The detector caught nothing when the user felt it again ("there are still jumps, there was one just now"), so it was
not a decoded picture shown twice. The layer's pose pairing was the suspect. Its minute line ("pictures found by their
buffer X, by the votes Y, as the last submit Z") counted ~270 pictures a minute paired by votes and up to 192 guessed
as the last submit. A voted or guessed pose can belong to another picture, so that picture is placed where the head was
one or more frames earlier: during a head turn it jumps back for one frame.

Only 8 of vrlink's 9 frame buffers were known by their file (kcmp of the image's dma-buf against the shim's `fd[]`).
A probe on the headset (kcmp of each of vrcompositor's dma-buf fds against vrlink's `fd[]`) showed vrcompositor did
hold buffer 0. The layer had lost its own fd of the image. When a stream session starts, vrcompositor imports a
buffer of the new set again before it frees its older import of the same file. The free closed the layer's fds for
every image of that file (`qsp_release_file`, there so that no fd of the layer's keeps a freed buffer alive), the live
new image included. This happened before the shim had published the buffer, so the image could never be learnt again.
Now the layer's fds of a file stay while another import of it lives (`quest1_import_twin.h`, test
`test_import_twin.c`): that import keeps the buffer alive anyway, and the fds go with the last one, as vrcompositor's
own fds already did.

Measured on the headset, VRChat over Steam Link VR, 5 full minutes after the stream was started again:
- the 9 buffers were all known;
- 0 pictures a minute were paired by votes (~270 before) and 0 were guessed (0-192 before);
- only the session's first minute still had some, while the buffers were being learnt.

The user still felt the whole stream picture jump now and then, mostly while turning the head. The layer now also logs
a new picture whose submit came before the last new picture's, with the time of day and how far apart their poses are
("a picture older than the one before it shown", `qsp_older_check`). It logged 0 in the next 20 minutes of play.
In those minutes, each freeze of ~220 ms (one every ~3 minutes) was vrlink ending its stream: "too many packets were
missing even to retransmit", each time on the newest frame, one the gate had handed on whole.

### vrlink's timer read the time before the packet it compared (2026-12-18, issue #8)

Why vrlink ended its stream on frames it was still receiving well. Its retransmission timer (EventsThread, 0x57b94
in 0x578b0) reads the time (0x3c850: CLOCK_MONOTONIC_RAW, microseconds, 32 bits), then the time of the frame's last
packet, which the receive thread (`RXT<address>`) stores as each packet arrives (0x57f98), and acts only when
`now - last > 3999` in unsigned 32 bits. A packet stored between those two reads is newer than "now": the difference
wraps, the timer acts as if the frame had been silent for an hour, counts every packet not in yet as missing
(`(now - first - 4000) / 104` us per packet, wrapped too), and a frame of more than 511 packets ends the stream. Only
the large frames of a heavy world are over 511 packets, which is why only those worlds had the aborts.

How it was found: the shim's diagnostics (since removed) read the frame's slot at the moment of the abort. Frame 39080:
71 of its 652 data packets in, the last one less than 1 us before; at 07:46:01 "the timer's now - last packet
-134 us"; the aborting thread was EventsThread, the receiving one RXT. A first fix raised EventsThread to the receive
thread's realtime priority (40, from 38): 3 aborts in 23 minutes of VRChat, against 3 in 19 before, so it was
dropped. The timer is also delayed by interrupts and by the threads above both (Monado, the tracking: 48 and up).

The fix (`quest1_vrlink_tick.h`, in the shim): the shim's `clock_gettime` gives that one read, the time helper called
from 0x57b94 (seen by the helper's return address and its frame record), the time 1 ms ahead. A packet stored in the
1 ms after the read can no longer be newer than the timer's "now". The helper has 91 callers; the others are left
alone, and so is every other program and vrlink build (the code words of the helper and of the timer's test are
checked first, the shim logs "the retransmission timer's clock: vrlink's timer found"). The price: the timer asks for
packets after 3 ms of silence instead of 4, and counts ~10 more of the frame's packets as due. `test_vrlink_tick.c`
replays the race of 2026-12-18 (a packet 134 us after the timer's read): the timer acts without the fix, not with it.
Installed on the headset (2026-12-18), with its unit test passing there.

Measured the same afternoon, A/B on one boot, on the table: a heavy VRChat world streamed over Wi-Fi only (usb0 down),
panels on at minimum brightness, the head pose vrlink sends swinging +-40 deg over 3 s (`fake-stream-yaw.patch`) and
the right stick held right through `/tmp/quest1-ctrl-press`, so the view turned without end (~94 Mbit/s, ~11 100
datagrams a second). vrlink's aborts counted in its `vrlink.txt`:

| Shim | Minutes | Aborts |
| --- | --- | --- |
| with the fix (14:54) | 30 | 1 |
| without it, built from the commit before (15:27) | 30 | 5 |
| with the fix, and the abort diagnostics (15:58) | 60 | 0 |

So 1 in 90 minutes against 5 in 30, about fifteen times fewer. The one left came before the diagnostics were in; it
may be the same race with the timer held up for more than 1 ms between its two reads (interrupts, threads above it),
or a real loss. The picture still stopped 5 times in the hour of the third run (190-846 ms, "no new picture"), none
with an abort: rare pauses of other causes, the PC's frame pacing or the Wi-Fi, which the user accepts on this
hardware (2026-12-18: "if only a few rare micro-freezes remain, we stop there").

### The play area's bounds are SteamVR's again (2026-12-18, issue #107)

The user, worn: no bounds at all near the edges of the play area, streamed or not, for some time. On the same boot,
the layer with its bands turned off: the bounds showed at once; with the bands back (their pipeline made with no face
culling, in case the band's corners went round the other way: SteamVR's pipeline culls none anyway), none again. So
the bands of f642f34 (`quest1_bounds.c`, `bounds_strip.vert`) drew nothing a person could see, and the bench that
measured them (58.7 fps, against 59.2 without bounds) had never looked at the picture: its commit said the look was
"still to be checked worn". Nothing in SteamVR's two shaders (read again from their SPIR-V: the same outputs, the same
uniforms) explained it on paper.

They are removed, with their test (`test_bounds_strip.c`), and the bounds are drawn as SteamVR draws them again: 2.0 ms
of GPU a frame near an edge, which the room view with the dashboard open feels. `tests/test_layer_bounds.py` fails if
the layer matches SteamVR's bounds shaders again. A new attempt has to show the bounds in a snapshot and worn, at an
edge of the play area, before anything is measured.

2026-12-24: over an app of the headset's own they go with its picture ([quest-games.md](quest-games.md), "The play area's
walls"), and the test checks what that leaves alone.

### Over a stream they go with its picture (2026-12-24)

What an app's picture has, a stream's gets now ([quest-games.md](quest-games.md), "The play area's walls", says what is drawn and where; `src/vklayer-steamvr/quest1_walls.c`,
`quest1_compose.c` `qmc_walls`). What is different:

- **When.** A stream's picture is copied in vrcompositor's own commands. The walls are drawn right after them, in a command buffer of the layer's, into the
  buffer that Monado reads: into each wide view, and into each sharp inset, larger. Only a new picture gets them. A frame that shows a picture again
  has them already, turned with it.
- **Who draws them in a frame** is settled before it is known whether it gets a new picture: they are left out of the eyes when the picture shown last has them
  and is less than 100 ms old. So the first picture with walls is one of a frame that has vrcompositor's too, for one frame. A stream that waits keeps
  an old picture, whose walls stand where the head was: vrcompositor draws them over it, where they are now.
- **The PC's prediction does not matter.** The walls' room and the pictures' are matched by the frame's own eyes (`q1w_way`), not by the picture's pose. That pose says
  where the picture was drawn from, and only places it. If the PC's is off, the game's things are, the walls are not.
- **A head that never rests.** A frame's eyes are known twice, by the walls' view matrix and by the distortion pass' pose, and vrcompositor may write the second for
  another moment: the match is then off by what the head moved in between. The first rule wanted eight frames that agree to 0.1 degree and 2 mm. A moving head
  reached that late or never, or while it turned evenly, all of them off by the same. Now each frame counts for as much as the head's own motion lets it know (two
  frames of it), eight in a row have to fit together, and the one in which it moved least is taken. In `test_walls.c`, with a head swinging at up to 110
  degrees a second and a pose two frames off either way: known within 0.6 s, exact when the two rooms are one.
- **A keyed picture** (the room view under the stream) carries them when its copy took the key out (`qmc_baked`): it is a layer with an alpha then, and the walls go over it
  with theirs, over the room view too. While its colour is still the key they stay vrcompositor's: Monado would make the lines transparent, or tint them.
- **They lie under what vrcompositor draws**: Steam's page, the laser, the controllers, also under a page that is further away than the wall. In exchange a wall no longer
  goes through Steam's page, which had SteamVR draw it whole.

## 3. PC overlays (desktop and windows in the headset)

How the Frame does it: [H] Steam Link's own desktop streaming (the same `streaming_client` overlay, "Desktop mode", `--windowed`) and, during a VR link session,
vrlink's `desktop_windows_remote` / `desktop_windows_tx` paths and `VRLink_LaserMouseOverlay` (laser-pointer mouse for PC windows). SteamVR's own VRMonitor desktop
view is not started on this platform ("Not starting VRMonitor by default on this platform"). A Linux PC needs Steam with `-pipewire` for desktop capture.

Here: it is the 2D streaming path plus the laser-mouse overlay, with no extra blockers of its own. The PC side already negotiates and encodes the desktop (see the logs).
So it is solved by plans 1-3 of section 1 (hardware decode, then the frames to the compositor). Effort: about 1 more day for the laser pointer input (controllers are Oculus Touch with the Frame's dashboard actions since 88f7fd6).

## Ranking

| # | Item | Effort | Gain |
|---|---|---|---|
| 1 | ~~venus hardware decode: standalone V4L2 test~~ done: bit-exact, 9-11 ms per 1080p60 frame | - | the base of every path |
| 2 | vrlink's stdout and exit reason, plus the `/dev/video-dec0` symlink test | 1-2 days | decides the VR path |
| 3 | `/dev/video-dec0` and `CV4L2Accel` on msm_vidc, then zero-copy frames to the compositor | 1-2 weeks | 2D games and the PC desktop in VR |
| 4 | Vulkan dma-buf import shim | 1-2 weeks | proper VR streaming and compositor sharing |
| 5 | ALVR or WiVRn alternative | 1-2 weeks | fallback if vrlink stays blocked |


## Notes moved from the to-do list (2026-11-08): Streaming

History of measurements, fixes and open points as they were written in docs/todo.md (the to-do list until
2026-12-15; the open work is in the GitHub issues since).

- Steam Link streaming from a PC fails (2026-11-01): VR streaming leaves the PC's SteamVR waiting
  for the connection and the stream app on the headset closes; a 2D game started in cinema mode,
  its audio stuttered, then the headset's SteamVR crashed. Logs saved on the headset in
  `/root/stream-crash-20261101/`.
- Again 2026-11-02 20:29 (user): a SteamVR-tree process crashed (`/tmp/dumps/crash_20261102202929_2.dmp`,
  libllvm-qgl mapped), Steam shut down and restarted, vrserver quit with it and nothing restarts
  it, so the headset stays black. The stream's `streaming_client` (GL) can't share images with the
  compositor: libhybris GL lacks GL_EXT_memory_object(_fd) and GL_EXT_semaphore(_fd) (ASSERTs in
  sharedresource_linux.cpp), so the stream shows black. Logs in `/root/stream-crash-20261102/`.
  SteamVR now restarts by itself when it quits.

## Notes moved from the to-do list (2026-11-12)

- Remote Play from the headset works well enough for what it is (user, 2026-11-12). Left as measured: the encode
  takes 13-17 ms a frame during a stream (venus at its top clock, 355 MHz) against 8-9 ms on a quiet headset; the DDR
  bandwidth vote (`venus_bus_ddr`) or a firmware low-latency mode could close the gap.
- Steam Link 2D from a PC works well (user, 2026-11-12); more performance is welcome (docs/todo.md). Points noted on
  2026-11-11 that the user has not run into since: a change of the stream's size (the PC's game window minimised:
  1920x1080 to 270x1080) killed the decoder and closed the stream; the stream's sound stuttered; the Vulkan/OpenGL
  semaphore is refused (glFinish fallback); the user's list then was 72 fps, microphone, gamepads, the PC's overlays,
  the headset's dashboard and not the PC's SteamVR one.
- Wi-Fi power saving was turned off by hand while looking for the cause of the VR stream's problems; it was not the
  cause.

## Notes moved from the to-do list (2026-12-05)

The entries of docs/todo.md for this area as they stood on 2026-12-05, kept here for their history; what was
left moved to the GitHub issues on 2026-12-15.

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
    2026-12-16: not reproduced over a 10.5 h run, see "A night-long run" above. Follow it over a long run (`mjit.py` every few minutes, with vrcompositor's fps, fds and memory) to find which of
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

- The stream layer's variant D (wide views read from the NV12 frame, only the insets copied: -0.5..1.3 ms of GPU,
  streambench) was installed 2026-11-16 and the headset stopped answering minutes later (ping only, rebooted; no
  pstore record): not committed. Retry with the hang watch on (journal kept) before keeping it.
- The PC's keyboard closing at once in VRChat over Steam Link VR (user, 2026-12-05): SteamVR's own problem on the
  PC (user, 2026-12-08), left out of the list.

## 2026-12-22: "SteamVR must be restarted" at each start and end of a stream (issue #157)

SteamVR's settings page raises that banner on `VREvent_Compositor_DisplayModeNotSupported`, among two other cases. An OpenVR
client that logged every event during a stream saw it 0.7 s before vrlink's first scene and 10 s after its end, and
vrcompositor's log says why:

```
Request to change refresh to 71.816925Hz (hmdsupport:0 graphicsdevicesupport:1)
Dynamically setting display mode is not supported.
...
Request to change refresh to 90.000000Hz (hmdsupport:0 graphicsdevicesupport:1)
```

The panels never ran at 90 Hz: it is the default of `steamvr/preferredRefreshRate`, wanted whenever no VR app runs. Steam Link
VR has a value of its own (`vrlink.client/preferredRefreshRate`, 71.82), so each start and end of a stream was a change of rate
that our display cannot make. quest1-frame-settings writes the panels' rate in both before each start of SteamVR
(`tests/test_frame_settings.py`). A stream started and stopped after that: no such event, no request in the log. The settings
page itself was not looked at.

## 2026-12-22: vrlink woken by each packet of the USB link

With the cable in, a stream comes over both links. vrlink's two receiving threads take one datagram a call; over USB each of
~5600 a second woke its thread by itself (7100 context switches a second), on the big cores that also draw the picture. Wi-Fi
hands its packets over in the kernel's own batches. The shim's `recvfrom` now lets the rest of a burst gather for 0.25 ms once
the queue is empty just after a datagram, before it waits (`quest1_recv_batch.h`, `test_recv_batch.c`); the first datagram
after a pause wakes the thread at once, as before. Switched live during one stream, alternated, 8 s each:

| | vrlink, % of a big core | USB thread | its switches a second | fps |
| --- | --- | --- | --- | --- |
| each packet | 58, 57, 57 | 22.1, 23.2, 23.4 % | 6706, 7136, 7156 | 71.7-71.8 |
| 0.25 ms | 46, 47 | 13.0, 13.4 % | 3733, 3740 | 71.7-71.8 |
| 0.4 ms (not kept) | 44 | 11.5 % | 2772 | 71.8 |

No picture late or lost and no datagram dropped in any of them. Over Wi-Fi alone nothing changes (its thread: 16.3 against
16.0 %). A packet can be handled 0.25 ms later than it could: not measured in the picture's latency.

## 2026-12-22: vrcompositor no longer crashes on what it deleted too early (issues #12, #38, #39)

"The crash at a stream's end" (above) is a family: vrcompositor 2.19.3 goes on using the textures and the shared images of a
dashboard overlay after it deleted them, when the overlay's client destroys it while the dashboard shows it. The clients of ours
and Steam's stream client avoid the call; Steam's UI makes it itself when one of its pages dies.

**A way to make it happen**: the dashboard shown, `kill -9` of Steam's largest UI renderer (`oom_score_adj` 300 or more) every
8-9 s. 5 crashes in ~26, at three places: the deferred deletions (`free(): invalid pointer`, `+0x2ccf6c <- 0x2d9928`), a virtual
call through a freed object (`+0x11a140`, three times) and once inside the GPU driver.

**What `+0x11a140` does**, from the disassembly: the table of the resources shared with the clients (key -> `CSharedResourceEntry`)
keeps an entry whose resource, a `CSharedImageLinux`, is gone, and asks it for a file descriptor: method 7, a `dup()` of the int at
+64, whose failure is logged with the name at +96 and handled by the caller.

**The remedy** (`src/texhold`, preloaded into vrcompositor, whose binary is not changed): `operator delete` is wrapped, and these
objects, destroyed and all, are kept a while before their memory goes back, their count at 0 for a texture, their descriptor at -1
and their name null for a resource. They are recognised by their class's RTTI name, the textures by the instructions around the
call; another build of vrcompositor without them gets the plain `operator delete`. 16384 of them are held, 4 MB at most.

The same test with it: 45 rounds, 0 crashes, the same process all along, and 55 lines `Failed to create a new FD for resource 0x0`
in vrcompositor.txt: the uses too many, turned into errors. A first version that kept the textures only still crashed at the 8th
round.

### 2026-12-28: two threads in the renderer's release (issue #292)

vrcompositor also died as a Quest game started while another one closed, twice in a day, at other places: a jump into the GPU driver
with nothing at 0x410, then `malloc(): smallbin double linked list corrupted`. The second dump, read on the headset: `RenderThread` was in
ReleaseTexture (`+0x2deaa0`, slot 31 of the renderer's vtable), which takes the texture out of the renderer's lists, and was moving the
rest of a vector of 392-byte elements down, from element 170 of the 170 that were left: a move of 2^64 - 392 bytes. That function takes no
lock. The stack of another thread, one of those that serve a client (`Connection - N`), still held the addresses of the same function, called at
`+0x76f7c`: it had taken an element of the same vector out an instant before. A client that goes gives its textures back that way.
So it is Valve's, and the first of the two dumps has the same circumstances; that it is the same fault is likely, not proven.

**The remedy** (`src/texhold/release_turn.h`): the renderer gets a copy of its vtable with a release of ours in slot 31, as
`q1engines_head.c` does for Meta's hand tracker; nothing of vrcompositor is changed. On another thread than `RenderThread` the texture is put in
a queue, and `RenderThread` gives it back itself: before its own next one, or between two pictures (our layer's `vkQueuePresentKHR`). The
renderer is recognised by the instructions around its `operator delete` and by that very function being in slot 31: another build of
vrcompositor keeps its own release, as it is.

`test_release_turn.c`: four clients and a render thread, 100,000 textures, each given back once and never two at a time.

On the headset: the release is taken as SteamVR starts, and the threads `Connection - N` give 3 to 15 textures back as an application goes, most
with no other reference: those now wait. 14 rounds of four of our overlays killed and started again, four Quest games one after the other, then
ten changes of game with the next started 0.3 to 2.5 s after the end of the one before was asked for, six of them while it was still there: the
same vrcompositor all along. The crash was not reproduced on purpose without it either, so what proves the cause is the dump.

2026-12-30, version a6ef3144 with its kernel (`kgsl-addr-sleep.patch`), beside Steam, panels lit at their lowest, unworn: two runs of nine minutes, in each
21 Quest games started one over another. The next one (Oculus First Contact every second time, else Phantom, Pistol Whip, Space Slurpies or Beat
Saber) was asked for while the one before ran, whose end was asked for 0 to 3 s later. The least memory available was 143 and 139 MB as read once
a second in the test, 47 MB in the log of `/proc/meminfo`. All 42 started; vrcompositor and vrserver were the same processes from the first to the last game of each run, and there was no
crash dump. Two starts took 18 s to have their engine in place of 4 to 10, both of First Contact over Space Slurpies.
That was Steam, not Encore: the test asked for them some 20 s into Space Slurpies' loading, when it takes the most (1230 MB available down to 47 in 15 s,
1 GB written to the swap), and Steam handed on the start and the end of the other game some 10 s late. Asked, the engine ended in 0.4 s.

## 2026-12-22: SteamVR no longer ends when Steam does (vrserver)

20 Steam restarts in a row with SteamVR running: at the last one vrserver died (signal 11), and vrcompositor, the dashboard and
the rest with it. The dump, read on the headset: its main thread ran code of `steamclient.so`, called by
`SteamAPI_ReleaseCurrentThreadMemory` (vrserver `+0x2cf024`, in its loop, after a look at a flag and with no lock), and that
library was not mapped any more. `SteamAPI_Shutdown`, on vrserver's thread for Steam, clears its pointers and calls `dlclose`
right away.

The remedy is `src/steamhold`, preloaded into vrserver by `steamvr-q1`: before a `dlclose` of `steamclient.so` it waits 100 ms,
in the thread that asked, so that a call that was under way returns first. Valve's binaries are not changed, every other library
is closed as before. `test_steamhold.c` plays the two threads with a library of its own: it crashes with glibc's `dlclose`.

**The objects go before the library does** (2026-12-30). vrserver still died at 3 of 15 Steam restarts, as it handed SteamVR's statistics of a session that ends to
Steam: a call through an object of Steam's (vrserver `+0x116bb8`) that `SteamAPI_Shutdown` had taken back on the other thread, which stood in the wait above. The dumps
showed another place, a jump into some library: the handler of the signal was Steam's too, and gone. `SteamAPI_Shutdown` is now held for 300 ms before it does anything.
Steam restarted 30 times in a row after that, on the headset: the same vrserver all along. The test has a thread that still uses the object as another one shuts Steam down.

**The wait has to be in the caller.** A first version returned at once and closed 3 s later from a thread. vrserver looks for the
new Steam every 0.5 s: it got the old library again, with its old state, instead of a fresh copy, and one of Steam's worker
threads crashed in it at the second restart. That crash is also what broke Steam's shared memory (docs/frame-mode.md, "What
the picture needs is never given up").

On the headset, 40 Steam restarts in a row, 25 s apart, with SteamVR running: the same vrserver and the same vrcompositor from the
first to the last, no tracking stop, 69.8-71.8 fps at the least. Before it, 20 stream starts and ends in a row on the same
vrcompositor (issues #12, #38, #39).

## 2026-12-22: what a stream takes in memory

880 MB available before a stream on a headset just started, 430 during it. In ION (`ionc.py` counts the buffers by client):

| | MB | |
| --- | ---: | --- |
| the decoder's references | 127 | 14 of 9.1 MB, TP10: the firmware's number |
| vrlink's frame buffers | 96 | 16 of 6.0 MB in its texture set; the decoder fills 9 |
| the packets | 68 | 17 of 4 MB |
| Monado's stream pictures | 50 | 4 of 12.5 MB |
| the firmware's own | 16 | |

The packets' buffers are 2 MB now for vrlink (`PACKET_MAX_VRLINK`): its pictures are 73 to 130 KB, ~300 at the highest bitrate.
34 MB less: 482 MB available in the same stream, first picture and frame rate as before. Left as they are: the seven frame
buffers nothing is decoded into (42 MB; they could share one, but which ones they are is vrlink's business, and a wrong guess
is a broken picture), and other programs' packets, whose size follows their picture's.

## 2026-12-22: Steam Link VR's latency, stage by stage (issue #45)

From the PC's `vrlink_aftm` log of a worn session over Wi-Fi. The PC writes it around an event, not all the time: this one holds
the first second and a half of the stream only, so **the latency in the game itself is not measured**. Medians, ms:

| Game | Encode | Send | Decode | Decoded to taken by vrlink | Taken to the light | From the pose to the light |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1.7 | 5.7 | 1.7 | 10.4 | 29.7 | 30.4 | 78.8 |

The PC predicted 79.2 ms, so the pictures were shown when it expected them. The wait before vrlink takes a decoded picture is the
part that varies: in two sessions of the night before (unworn) it went from 27 ms to 12-15 after 10 s of stream, and the whole from
82 ms to 63-65, then back to 29 and 82 in one of them after 20 s. Why is not known. Next: that wait during a game, over
10 minutes, and what makes it grow (issue #161's late pictures are not in these figures).

Later that day: vrcompositor ran at 74 Hz against the panels' 71.8, and the PC with it. In step now, the PC's guess of when a
picture is seen is right for 97 % of them instead of 4 % (docs/performance.md, "vrcompositor ran at 74 Hz").

Also in that session: for about a minute (13:15:10 to 13:16:10) the PC counted packets lost on the headset's side for 30 to 60 % of
its pictures, and hardly any after it. Not looked into.

## 2026-12-22: a picture waited a whole period in vrlink (issue #45)

**Wrong, found on 2026-12-23** ("Every picture waited a period more", below): `decwait.py` cannot tell a wait from the same wait
and one period more. Every "decoded to submitted" of this section but the first line of the table is 13.9 ms more than written:
the 5 ms made the pictures later, not sooner. Kept as it was written.

With the pacing right (docs/performance.md, "vrcompositor ran at 74 Hz"), `tools/headset-dev/decwait.py` can follow, all through a
stream and without the PC, how long each decoded picture waits before vrlink submits it: 14.7 ms, p10 11 and p90 17, in every
sample over minutes of Beat Saber's menu. A picture decoded 17 ms before was not taken by the submit 3 ms after it: one was always
waiting behind another.

**Why.** The PC times its frames by what vrlink reports of each one. Which of the times it goes by was found by shifting them
one at a time in a test build of our shim: when the decoding ended (message `04 0f`, +8) and when the picture will be seen (+20).
The PC aims at a decoding that ends 0.8 ms before vrlink takes the picture. Venus takes 10 to 14 ms, not always the same, so
half of the pictures came after that moment, and once one is behind, all are.

**Now** the shim says that the decoding ended 5 ms later than it did (`quest1_decode_margin.h`, `test_decode_margin.c`): the PC sends
each picture that much sooner, it is there in time, and the one shown is the newest.

| Reported later by | Decoded to submitted, ms: p10 | p50 | p90 |
| ---: | ---: | ---: | ---: |
| 0 | 11 | 14.7 | 17 |
| 2 ms | 1.0 | 3.1 | 6-20 |
| 4 ms | 2.5 | 4.7 | 7.0 |
| 5 ms | 3.5 | 5.6 | 7.9 |
| 6 ms | 4.7 | 6.6 | 8.8 |

So ~9 ms less from the head's movement to the picture. The pictures lost are as many as before (0-3 in 4 s), the PC's "NotDisplayed"
and "Mispredicted" too; it counts "DecodeSlow" on every picture, a line in its log. The bitrate was 171-183 Mbit/s with and without.
The time it will be seen is left alone: the PC's prediction is made with it.

Not a lever: `vrlink.targetPhaseInFrame`, a setting vrlink reads on the headset (the point of the period where a picture should
arrive). It moves the requests vrlink sends the PC, which the PC does not go by: at 0.1 and at 0.6, the same 14.7 ms.

What was left between the submit and the light, ~28 ms: 2 ms until vrcompositor starts its frame, 4 to render it, 2.5 of margin,
12.5 from Monado's tick to the vsync, then the panel's scan-out.

**The tick, 9.5 ms before the vsync in a game** (`quest1_tick_lead.h`, later that day). 12.5 is what the warp needs with Steam's
interface on the GPU (docs/performance.md, 2026-11-09). With the picture alone, no dashboard and nothing else over it, the GPU
has our copy and the warp to do, one after the other now. Late commits in 8 s of simulated stream, dashboard closed: none with
12.5, 10, 9, 8 and 7 ms, 188 with 6; open: none down to 9, 3 with 8. So 9.5 once the picture has been alone for a second, 12.5 again
at the first frame with anything in it. Monado tells the layer (`q1d_vsync::lead_us`), whose frames follow. Beat Saber's menu over
a real stream, 30 s: no late commit, no picture a period late, 359 decoded and 359 shown in 5 s.

In all since the morning, for a game: ~9 ms in vrlink, 3 at the tick, and the 14 ms that one picture in six took more. To be judged
worn.

## 2026-12-22: Beat Saber froze with its lights (issue #161)

Worn, Beat Saber over Steam Link VR: "a lot of micro freezes, unplayable, mostly in the middle of a song". Every counter was
good: 71.8 pictures a second to the panels, none a period late. The layer's log had it: "a run of 49 frames with black holes, held".

**Why.** The PC's compositor sometimes sends a few black pictures ("WaitForAcquire timed out; rendering the next frame before the
driver took the sync texture"), and since 2026-11-12 the layer leaves them out. By 2026-12-03 that rule held up to 72 pictures as
soon as 40 % of 512 samples were newly at the decoder's black, next to the last picture with light in half of it. A song is that:
the lights flash, the scene is dark again. A picture left out is re-projected like any other, so nothing counted it.

| That session | |
| --- | ---: |
| runs held in the 9 minutes to 22:16 | 238 (920 pictures) |
| of the second song's 24 s, in runs over 16 pictures alone | 2.9 s (7 runs) |
| the PC's own "WaitForAcquire timed out" from the start of the game | 1, not in a song |

**Now** (`quest1_blackhold.h`): only a picture black all over (98 % of the samples), after one that was not, and 4 pictures at
most, which was 717 of the 1006 runs of 2026-12-03. What it no longer hides: the PC's longer black runs, and black ones with the
dashboard drawn on them.

Checked: `test_blackhold.c` (the glitch, 30 s of flashing lights, cuts to black), and on the headset on 2026-12-23 with the stream
simulator: a dark scene with a moving lit part, bright lights for 14 pictures of every 44, and 2 all-black pictures every 180, 20 s
through each layer on the same boot. Before, each dark part was held (runs of 29 and 30 pictures, 0.4 s, one after the other); now
none, and the all-black pictures were left out. The rate was the same, 71 to 71.8 a second. Not judged worn yet.

**VRChat too.** The same evening, a crowded instance, "big lags, short, still there". Between 22:26 and 00:01 the same rule held the
picture 0.25 to 1 s at a time (23:26:11, 23:34:28, 23:47:39, 23:55:14), more than anything else in either log. What the PC's log has
for these 95 minutes, with nothing of ours running on the PC:

| | |
| --- | --- |
| pictures some 14 ms late ("Bad link event", d under 20 ms) | two a minute at first, one every two or three minutes in the last hour |
| held 110 ms or more | 3: 23:18:49 (the PC changed the size of the views, 1024 to 704), 23:38:38, 23:40:30 |

A `THROTTLE EVENT` is not the length of a freeze: 313 ms at 23:38:38 for a picture 139 ms late. The acknowledgements are not its
cause either: vrlink repeats the last one every 3.5 ms, and with the headset's datagrams left out for 60, 100 and 150 ms the PC held
14, 56 and 97 ms, then went on at once. (Cutting them with iptables gives three holds of 306 ms in a row, but `sendto` then fails, which
a radio pause does not do.)

**"Small trembling of the stream only, it comes and goes"** (23:56): the game went from 72 to 52-55 pictures a second, the PC's
"AppSlow", and the headset stayed at 71.8. A picture shown twice is turned with the head, not moved with it, so what is near steps.
Nothing in place for that: the stream has no depth.

## 2026-12-23: what is left in the latency, worn (issue #45)

The PC's log of a minute of that session, 4064 pictures, one shown late. Medians, ms:

| Game and encoding | Sending | Decoding | Decoded to taken by vrlink | Taken to the light | In all |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 9.0 | 6.5 | 12 | 19 | 27.7 | 73.3 |

- **The wait before vrlink takes a picture** follows the latest ones, not the usual one: 5 ms of margin, the rest for the 3 % whose
  encoding took 4 to 8 ms more on the PC (a loaded GPU). Simulated on this log, 3 ms of margin instead of 5 is 2 ms sooner for 22
  missed pictures a minute instead of 9. On a real stream, 2 ms: 61 instead of 64 with a light game, 67 instead of 69-70 with the
  PC's GPU at 97 %. Too little for what it costs: left at 5.
- **The sending** is our own limit, 350 Mbit/s (above, "The PC's sending paced from the headset"). The Wi-Fi carries 431 for a
  picture, so at most 1 ms to win, against the pauses it cured.
- `decwait.py` is wrong as soon as pictures come irregularly (a loaded game): use the PC's log.

## 2026-12-22: a picture that comes late made the next ones late too (issues #45, #161)

Worn that evening, with the above: "better, but not ideal yet, and a few small lags". The PC's `vrlink_aftm` log of the last minute of
that session, 4099 pictures, medians in ms:

| Game | Encode | Send | Decode (with the 5 said on top) | Decoded to taken by vrlink | Taken to the light | In all |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 5 | 8.0 | 5.8 | 18.0 | 23 (14 to 33) | 27.7 | 87.7 |

On the table the wait before vrlink takes a picture is 0.6 ms (5.6 without the 5 said on top), steady. Worn, it jumped by 7 to 14 ms
every few seconds and went back slowly.

**Why.** vrlink does not take the newest picture: each picture's header (05 02, data +0x100) holds the time the PC wants it seen,
and vrlink takes the one nearest to the time it draws for (`vrlink` 0x38968). That time less the PC's own time of the picture (+0) is
what the PC allows in all, 64 ms on the table: `tools/headset-dev/horizon.py` reads it off the network, second by second. The PC
sets it by the end of each decoding that vrlink reports (above): one that ended later than allowed is added at once, and 2.7 ms a
second are taken back. So one late picture makes all of the next ones late for seconds, and the next late one comes before that is
over. A test build that received nothing for some ms every so often (a radio pause) gave the PC's log of the worn session, line
for line (`THROTTLE EVENT: 14155`, `Bad link event: d=14.1 ms ... holdoff 1`), and what the PC allows went to 70-86 ms.

**Now** the shim says no decoding ended later than 99 % of those of the last 8 s did (`quest1_late_decode.h`). A lasting change
is said as it is within 6 pictures.

| What the PC allows, ms, Beat Saber's menu over Wi-Fi | Before | Now |
| --- | ---: | ---: |
| no pause | 64 | 64 |
| 30 ms without data every 4 s | 70-77 | 64-67 |
| the same with the usual (median) and 3 ms as the limit: 50 ms every 4 s | 84-86 | 64 |
| 25 ms every second | 71-77 | 64 |

The price: a late picture that used to find room is now shown a period late, or not at all. On the log of the worn session,
simulated, 81 ms allowed instead of 95 and 42 pictures a minute that miss their moment instead of 17; with 98 % 77 ms and 59, with
the median and 3 ms 68 and 268. To be judged worn. In that log, of the 293 pictures more than 8 ms late, the network was the reason
of 183, the PC's encoding of 89, the decoder of 20.

Tried on the way:
- the time in the header moved 14 or 28 ms earlier: vrlink shows the pictures sooner, but the PC goes on allowing as much (it
  marks them "Mispredicted"), and places the head and the hands for a moment that late;
- each picture acknowledged as decoded once received whole: no `THROTTLE EVENT` any more, but the PC allows as much more as before;
- dropping a decoded picture (vrlink does it for one with an error flag) would not help: no picture waits behind another.
- `tools/headset-dev/decwait.py` cannot tell a wait from the same wait and one period more: 13 ms there was 27.

**Issue #161, 10 minutes** of Beat Saber's menu over Wi-Fi (before this change, panels on, nobody wearing it): 71.8 pictures a
second, none a period late of ~43 000, 3 never shown; the PC counted 0 to 3 pictures late or mispredicted in each 15 s.

## 2026-12-22: the sharp centre lost its detail in our copy (issue #140)

The PC sends each eye twice: the whole view, and its centre again in a view of its own, as large (the inset). Our layer made
that inset smaller as it copied it, to 1.5 times its place in the whole view, with four taps to a pixel (2026-12-03). That was one
texel a pixel for vrcompositor's eye buffers, which it was then drawn into. Since 2026-12-04 Monado reads the copy straight for the
panels, and they show more:

| Texels per unit of tangent (at the centre) | |
| --- | ---: |
| the panels | 943 |
| the inset as the PC sends it, 48 degrees wide | 1223 |
| the same, 69 degrees wide (the PC changes between the two) | 739 |
| either one after our copy | 704, blurred |

The copy is texel for texel now (`qcp_record`, quest1_modifier_record.c), the whole atlas in one draw. The shrinking pass, the tiles
and the packing of the stream buffers around them are gone: a buffer is 4096 rows (3872 with a wide inset), and a change of the
insets' places no longer makes the frames go through vrcompositor "until the buffers go".

Photographs of Monado's output, the stream simulator showing a chart (`tools/headset-dev/sharpchart.py`): lines 2, 3 and 4 pixels
apart, a grey patch before, all there now; 12-pixel text readable; the differences between neighbouring pixels at the centre 17.5
-> 28.4 (right eye) and 16.5 -> 27.6. Placed as before, the dashboard shown or not. GPU, simulator, dashboard closed: Monado's
warp 2.9 -> 3.0 ms, vrcompositor 3.1 -> 2.9 ms from present to rendered, the GPU 35-37 % busy in both.

What is left of the difference with Virtual Desktop is outside of that centre: 470 texels there, set by the PC (1024 a view on
its GPU).

Not done: a sharper filter than the bilinear one where the picture is enlarged (twice, outside of the centre). The hardware's
(`VK_IMG_filter_cubic`) is in Meta's driver but not offered for the Adreno 540; Catmull-Rom in the warp's shader is twelve more
taps a pixel, ~1.6 ms of GPU by the cost of the three it has.

## 2026-12-23: the PC's keyboard closes at once while a game runs (issue #86)

Seen worn in VRChat and Beat Saber: SteamVR's keyboard on the PC, opened from its dashboard, is gone after 30-40 ms.

**Made again on the table**: a small program on the PC opens the keyboard for an overlay of its own (`ShowKeyboardForOverlay`)
and listens to SteamVR's events, `lagvr` being the game.

| On the PC (SteamVR 2.19.7) | The keyboard |
| --- | --- |
| our stream, no game | stays |
| our stream, a game | closed after 12 to 28 ms, every time |
| the same, the PC's add-ons ended one after the other | the same |
| SteamVR's null driver instead of our headset, a game | stays |
| the same with a copy of that PC's settings and its add-ons | stays |
| our stream, a game, `dashboard/disableUnifiedDashboard_2` true on the headset | stays |

**Why.** The two SteamVRs of a stream exchange a 64-bit list of capabilities; each keeps the numbers both have. To a client
that says it is a Steam Frame (ours does, "Deckard"), the PC gives its dashboard up: it joins the headset's
(`eVRLinkDashboardMode` `SteamVRClientUnified`). In that mode, while a game runs, the PC's vrcompositor (2.19.7) looks at
number 36: without it, it takes the input focus from every overlay at every frame, and SteamVR's library closes a keyboard
whose overlay loses the focus. The PC's list has 36 (`[Capabilities] Changed` in its `vrwebhelper_systemui.txt`), the
headset's SteamVR 2.19.3 does not. Valve's next systems for the Frame come with 2.19.7 (0.5.12, in beta on 2026-12-14).
Neither the PC nor its add-ons are at fault.

**Now** our library in vrlink adds 36 to the headset's own list as vrlink reads it to send it (`quest1_vrlink_caps.h`,
IVRClientInternal's slot 51). The dashboard stays joined. The list is left as it is when it does not look like one (another
SteamVR may have something else in that slot), and nothing changes with a SteamVR that has 36 already. The number is only
asked for there in the PC's programs, so the headset has nothing more to do for it.

Checked worn (2026-12-23, over a game): the PC's log shows 36 in the headset's list at each connection, the keyboard stays
open, and the controllers work in the game once the dashboard is closed. A toggle that kept the PC's dashboard apart, made the
same night, is gone: the joined dashboard is what the Frame is about.

## 2026-12-23: every picture waited a period more (issue #45)

**What the PC does**, read in its driver (`driver_vrlink` 2.19.7, 0x1809f2a70). vrlink reports for each picture when its decoding
ended, when it took it and when it is seen. Over the pictures of the last 3 s, the PC computes the wait of each, from the end of
its decoding to vrlink taking it, and moves the start of the next ones so that:

- all but one in 200 wait 2 ms or more;
- **the median wait is one whole period or more** (and four at most), however steady the pictures are.

It gives more time at once and takes 38 us a picture back (2.7 ms a second); 7 periods, 97.5 ms, is the most it gives in all. It
has two other settings (half a period, three periods), which nothing in it selects.

So a picture waited 13.9 ms where a steady stream needs 2 to 5. And 18.9 since 2026-12-22, when the shim began to say that each
decoding ended 5 ms later than it did.

**Checked on the logs of the worn sessions**: that rule, fed with what each picture took, gives back what the PC did.

| The PC's log (`vrlink_aftm`), start of the game's picture to the light, median, ms | Logged | Simulated |
| --- | ---: | ---: |
| 00:30, steady | 74.2 | 74.2 |
| 01:11, late pictures now and then | 77.8 | 77.6 |
| 01:56, Beat Saber | 75.0 | 74.6 |

And with it the table of 2026-12-22 is a straight line: 0, 2, 4, 5 and 6 ms said on top gave 13.9 + 0.8, 2.8, 4.8, 5.6 and 6.6.

**A shorter wait: tried, and not kept as it is.** Said to have ended *sooner* than it did, a decoding makes the PC give less time.
The rule tried (d8a906e): the usual picture waits what the latest one of the last minute needed and 1.5 ms, and the
18.9 ms of before as soon as one of that minute needed that. On the PC's logs of the worn sessions it was 6 to 7 ms sooner in the
steady ones, with no more late pictures in any. Those logs were luckier than most minutes are.

In a real stream the same night (Wi-Fi, panels on, nobody wearing it, `lagvr` at 72 fps with moving noise), one boot, one scene:

| | From the game's start to the light, median, ms | Late pictures a minute | Longest run |
| --- | ---: | ---: | ---: |
| as it was, 04:29 | 61.1 | 1.8 | 1 |
| shorter, 04:34 | 60.7 | 45 | 12 |
| as it was, 04:39 | 63.6 | 1.1 | 2 |
| shorter, 04:44 | 57.7 | 2.4 | 2 |
| as it was, 04:50 | 63.8 | 12.6 | 18 |

- It does what was meant: 50.5 ms instead of 61 for a minute at a time, while the stream is steady.
- The two bad runs had bursts from outside the shim (the PC was in use: slow app frames, a link throttle, packets lost), one on
  each side, so whole runs do not compare. Two rules have to alternate inside one stream.
- Every picture's time was recorded in two of the runs, 9 minutes in all. 99 % come within 5 to 6 ms of the usual one, and the late ones
  come in bursts, 10 to 20 ms late, a few times a minute. The PC's rule simulated on the recording of 04:44 gives the 2.4 late a minute
  that were counted. On these recordings **each millisecond less costs 0.3 to 0.5 late pictures a minute, whatever the
  shape of the rule**: a fixed margin of 3.5, 2, 1 or 0 ms, the latest of 15 s to 3 minutes, one or two given up.

| Simulated on the two recordings | Mean, ms | Late a minute |
| --- | ---: | ---: |
| as it was: 5 ms on top | 73.7, 73.6 | 1.9, 1.2 |
| 2 ms on top | 70.7, 70.6 | 3.3, 1.4 |
| nothing on top | 68.7, 68.6 | 4.5, 2.1 |
| the rule tried | 70.6, 68.7 | 3.5, 2.8 |

So the wait is a trade, not a gift, and small freezes are what made the user stop playing. The gains to look for are those that cost no
late picture. The shim says what it said before (`quest1_decode_said.h`, `test_decode_said.c`, which holds the PC's rule).

## 2026-12-23: vrlink took its pictures a period too early (issue #45)

SteamVR starts an app's frame long before it needs the app's picture: a game has to render in between. vrlink renders nothing.
It took a picture as its frame began and submitted it at once, and vrcompositor copied it **14.8 ms later**, 14.2 to 15.4 in a
real stream (each picture's submit and copy written down by a recording build of the layer). It can take it later, and so take
a newer one.

**How late a submit is still shown**, first with the stream simulator, the submit held back in steps, ~1100 pictures each: at
every step up to 6 ms, the longest tried, at most one was never shown.

**Where to wait.** As `WaitGetPoses` returns, vrlink reads the time, asks SteamVR when its frame will be seen
(`IVRClientInternal_XXX` slot 60, `vrlink` 0x38d4c), then takes the picture made for that moment. Waiting before that call, it
draws for the vsync after: 61.2 ms became 76.2. Waiting after it, nothing changed at first (62.1): vrlink tells the PC the time
before the wait as the one when it took the picture. Told the real one, the PC starts its next pictures that much later.

**In one real stream**, the two ways alternated every 40 s in random order (Wi-Fi, `lagvr` at 72 fps with moving noise, panels
on), so that what the PC and the radio do falls on both:

| | As it was | 6 ms later | 9 ms later |
| --- | ---: | ---: | ---: |
| From the game's start to the light, ms | 61.2 | 56.7 | 54.2 |
| From vrlink's submit to vrcompositor's copy, ms | 14.8 | 8.6 | 5.6 |
| Skipped submits a minute | 2.6 | 0.3 | 0.3 |

Over the 10 pairs: 5.85 ms sooner (95 % between 5.1 and 6.6), late pictures 0.2 -> 0 a minute. The last three pairs were with
the headset's dashboard open over the stream: the same. The late pictures have the room they had: they are taken later too.

**Now** the layer says how long after its submit each picture was copied (`q1_poses`), and the shim waits by what leaves 5.5 ms
of it (`quest1_late_start.h`, `test_late_start.c`), 10 ms at most, moving by 0.03 ms a picture. No wait with another vrlink (its
code is checked), nor with a layer that does not say it. The journal has "takes its pictures N ms later than it would", once
a minute.

**The build itself**, without the recording and its switch, in one SteamVR session, panels on, the dashboard open over the stream
for the second half of the first run. The wait went to 8 ms by itself in two minutes:

| | New, 4 min | The shim before it, 75 s |
| --- | ---: | ---: |
| From the game's start to the light, ms | 54.9 | 63.7 |
| Late pictures | 0 | 0 |
| Skipped submits | 1 | 14 |

To judge worn.

**Monado's tick closer to the vsync: no.** Late commits in a simulated stream, 36 to 60 s for each value, a warp of 4.45 ms of
GPU:

| ms before the vsync | 12.5 (its own then) | 8.5 | 8 | 7.5 | 7 |
| --- | ---: | ---: | ---: | ---: | ---: |
| CPUs free | 0 | 83 | 353 | 1802 | 2721 |
| ten busy loops | 0 | 22 | 213 | 791 | 1447 |

Two hours before, with a warp of 3.85 ms, none was late in 28 s down to 7.5: half a minute of a light scene proves nothing.

## 2026-12-23: Steam's 2D stream client crashed as it put its window away

A dump of `streaming_client` of 01:06. Its main thread called `SDL_SetWindowIcon` with no icon, just after
`SDL_SetWindowMouseGrab`, and SDL's OpenVR video driver (3.4.0, Steam's) reads the icon's size without looking whether there is
one: a read at address 8. None of our libraries is in that stack. The shim, preloaded into that client, now answers that one
call itself (`quest1_streamclient.c`): the overlay keeps its icon. `tests/test_stream_icon.py` plays the two with a stand-in for
SDL; not seen again in a real 2D stream yet.

## 2026-12-24: the eyes' place while the head turns

Two people, on two headsets: in a Steam Link VR stream something is off with the head, "turning my head is quite jarring from the
latency"; SteamVR's own home does not have it. Worked out from the code, simulated on a PC, then measured in a real stream with a
made-up head (below). Not judged worn yet.

**What is left as the light leaves the panels**
- *The turn: nothing.* vrcompositor's re-projection takes the picture from its own pose to the frame's, Monado's warp from there to
  the newest one, each row for its own moment, each eye with its own projection. Measured on 2026-12-16: right to 0.5 %.
- *The eyes' place: all of the PC's error.* Both steps only turn. vrlink gives no depth, so the picture is laid 0.99999 of the way
  to infinity and the eyes' positions drop out of the maps. What is far is right; what is near is seen from where the PC
  thought the eyes would be.
- *The picture's edge.* What the head turned more or less than predicted is black at the side.

**Why the PC is wrong about the place.** It carries the eyes on in a straight line at the speed they are given. But the eyes are 11 cm
from the point of the neck the head turns about, and most of their speed is that turn: they were behind the head as a turn began, and
went on past it as it ended. (The braking of 2026-11-21 held back the turn only.) No recording of a real head was left to
replay, so the heads here are made up: smooth turns about the Oculus SDK's neck, torso and sway, noise on the rates; the ordinary
ones have the acceleration measured on the owner's (p99 32 rad/s2). mm rms while the head moves, and that error as a time along the
way (below 0: behind):

| The PC looks ahead by | 50 ms | 65 ms | 80 ms |
| --- | ---: | ---: | ---: |
| sharp turns (180 to 420 degrees/s), before | 4.1, -5 ms | 6.4, -10 ms | 9.2, -17 ms |
| now | 2.4, +1 | 3.8, -1 | 5.9, -5 |
| ordinary turns (50 to 190), before | 1.7, -3 | 2.6, -6 | 3.6, -10 |
| now | 1.3, +1 | 1.8, 0 | 2.5, -3 |
| nods, before | 2.0, -5 | 3.0, -11 | 4.2, -17 |
| now | 1.7, +4 | 2.4, +2 | 3.3, -2 |

SteamVR's own home has 3.4 mm on the sharp turns: its frames are drawn ~45 ms ahead. With 1 cm at 1 m being 9.4 pixels:

| Sharp turns, 65 ms ahead, pixels rms for what is at | 0.5 m | 1 m | 2 m | 5 m | far |
| --- | ---: | ---: | ---: | ---: | ---: |
| before | 11.3 | 5.6 | 2.8 | 1.1 | 0 |
| now | 7.0 | 3.5 | 1.7 | 0.7 | 0 |
| now, and the warp moving the picture as if all of it were at 2 m | 5.5 | 2.0 | 0.4 | 0.8 | 1.5 |

(The same day, later: this shook the eyes by 0.4 mm on a real head. "One line for every pose the PC may take", below, replaces it.)

**Now** the shim gives the velocity that takes the eyes, over 65 ms, where the head's turn takes them: about the neck, with the
gyroscope's acceleration, no further than where the turn stops; the neck goes on at its own speed (`quest1_head_rate.h`,
`test_head_rate.c`). A constant 65 ms does: with the PC anywhere from 50 to 95 ms ahead it is within 15 % of the best. With
the neck a third shorter or longer than assumed the turns gain as much; the short one's nods gain nothing. It adds no shake: the
error changes from one picture to the next as much as before (2.2 mm), where an acceleration taken from the linear velocity more than
doubled that.

**Not done: moving the picture in the warp, at an assumed depth.** It would cost nothing (three numbers in the map), but it takes as
much from what is far, right today, as it gives to what is near. Over depths spread evenly by ratio from 0.4 to 50 m the best plane is at
1.95 m and leaves 77 % of the error at the very best; the largest error is smallest with one at 0.8 m, which puts 3.8 pixels on
the far scene. It is worth having with a depth (one a picture, from the two eyes' views), not with a guess.

**The black at the side** takes the picture's edge now (`q1_soa_fill`), as the frames have since 2026-12-18, up to 0.4 of
the view: the turn's own error is 9 to 13 degrees at most (p99) on sharp turns, and 11 degrees are 0.31 of it at an eye's outer side. Not for
a keyed picture, where the room shows, and a picture held through a cut still shows where it ends. No pass more: those cells were drawn
already, with the slower shader. Seen in snapshots of the panels, the PC given a head that swings by 11 degrees and the headset still: 8 % of an
eye black at the swing's ends with a limit of 0.25, 0.6 at most with 0.4. They showed two faults of the first version, too: each vertex
decided for itself, so that beyond the limit the picture ended in a staircase with blocks of one colour, and the vertices just outside the
frame were left where they were, which cut the picture a cell too soon all along the frame's border. The picture is filled all around or
not at all now, those vertices with it.

**Also found: a nod predicted partly as a roll, once the room is corrected by an angle.** q1trackd turned the head's angular rate with
the room's correction, though it is in the head's frame (docs/boundary.md, same date). The owner's correction is 0.5 degrees: not
their complaint. For another headset, look at `C ... deg` in q1trackd's lines.

**Looked at and right, or too small:** the pose and its rates are of one moment; the linear velocity is in the driver's space, as
vrlink takes it. The braking still counts on 90 ms where the PC looks 55 to 80 ahead: 0.1 degree, which the warp turns back.
**Not known without the headset:** whether libossdk's linear velocity is that of the point its pose is of, and how late. Of a point 4 cm
away, it would be 9 mm wrong in a turn of 200 degrees a second, as much as all of the above.

**Measured in a real stream** (104 Hz, Wi-Fi, the headset still, `headrec.py turns` given to the PC, the two in turn in one session,
~4,850 pictures each; the eyes of each picture against the head's at the light, 25 to 30 ms after vrlink's submit):

| | Straight on (before) | About the neck (now) |
| --- | ---: | ---: |
| mm rms while the eyes move, 25 ms / 30 ms | 5.1, 5.1 / 5.7, 5.8 | 3.7, 3.9 / 4.0, 4.2 |
| as a time, ms, 25 ms | -21.6, -21.4 | -8.2, -8.2 |
| behind, p99, mm, 25 ms | 17.4, 17.2 | 11.7, 12.4 |
| past, p99, mm, 25 ms | 5.9, 6.0 | 7.9, 8.7 |

**What the PC does, from the same data** (0.66 mm rms of the pictures' eyes left unexplained): it takes a pose 52 ms old at the submit and carries it 70 ms
on, that is to 18 ms after the submit; the light comes about 10 ms after that, a period. Given a speed that reaches the light instead (the same
model, simulated on that head), the eyes are no longer behind, but the error is no smaller, 3.3 to 3.6 mm either way: what is
gained as a turn begins is lost as it ends. The 65 ms stay. What is left is the way itself, 80 ms from the pose to the light.

**To measure** (tools/headset-dev/README.md has the tools). 2 and 3 are done, 1 and 4 want somebody to turn the headset:
1. *The velocity itself, no stream.* `headrec.py record 20 FILE` as root while somebody turns the headset about by hand, tracked, then
   `headrec.py check FILE`. Right: 0 to 4 ms late, 0.95 to 1.05 of the position's own, a point within 0.01 m. Anything else is a cause
   of its own, to correct in q1trackd before the rest.
2. *The eyes' place, the headset still.* The shim with `pred-log-vrlink.patch`; `headrec.py turns /tmp/q1hd/headrec.txt`; a
   stream, `/tmp/q1-shimreplay`. In one session, 60 s each, twice, alternating: with `/tmp/q1-eyes-straight` (before) and without
   (now), `/tmp/q1-predlog` around each. `predfit.py`, the line of the moment of the light. Expected on that head, simulated, before
   -> now: 56 ms ahead 2.7 mm and -7 ms -> 1.8 and +3; 64 ms 3.4 and -10 -> 2.3 and +2; 72 ms 4.1 and -13 -> 2.9 and 0.
   The turn's lines do not change.
3. *The black.* Monado with `fake-motion-monado.patch`, `QUEST1_WARP_USAGE=0`, a bright world on the PC: `edgeblack.py 40`, with
   the old Monado and the new one. Expected: several percent of an eye at most before, under 0.5 now. Then the warp's GPU time and
   the late commits in Monado's lines, head still and turning: no more than before.
4. Worn, last: near things (a table, the hands' surroundings) while turning the head; then a fast turn, looking at the side.

## 2026-12-24: one line for every pose the PC may take

The user, worn, at every refresh rate: near things (a controller lying still) tremble while the head moves, and the PC's own view of it
trembles a lot. Worked out from a recording of that session (90 Hz, 96 s, the head and each picture's pose; it is not kept in the
repository).

**The cause.** The PC draws each picture for a steady moment, 21 ms after vrlink submits it (sd under 1.5 ms while the stream is
steady), from ONE of the poses it was given, carried on in a straight line for h. Which pose that is changes: 51 to 65 ms old at the
submit, so h goes from 73 to 87 ms from picture to picture. The line was the head's tangent and the head goes in curves: each picture's eyes were wrong by
another amount than the last one's. The headset turns a picture right, never its place. And the line itself moved: the velocity about
the neck of the same morning (above) used the gyroscope's slope over 20 ms, and its noise, over 80 ms and 11 cm, is 0.4 mm. It had
been judged on made-up heads, which have no such noise.

Simulated: that recording replayed with its own poses' ages, mm of the eyes' place at the light (`off`: rms; `shakes`: second difference / 2, rms):

| The head goes at | under 0.02 m/s | 0.05 to 0.2 m/s | over 0.2 m/s |
| --- | ---: | ---: | ---: |
| before: off, shakes | 1.2, 0.48 | 3.8, 0.87 | 7.4, 1.37 |
| the head as measured | 1.2, 0.22 | 5.3, 0.50 | 9.8, 0.79 |
| the same, were h always 80 ms | 1.2, 0.13 | 4.9, 0.28 | 9.2, 0.54 |
| **now** | **1.2, 0.21** | **3.6, 0.37** | **6.2, 0.48** |
| before, ages 6 ms rms more spread (sd 8) | 1.2, 0.56 | 4.0, 1.22 | 7.7, 1.99 |
| now | 1.3, 0.23 | 3.8, 0.46 | 6.6, 0.62 |
| before, and one picture in ten missing | 1.3, 0.61 | 3.9, 1.31 | 7.5, 2.03 |
| now | 1.3, 0.28 | 3.7, 0.60 | 6.4, 0.80 |

The PC's own view (the turn, which only the headset corrects), simulated: off 4.2 -> 3.2 degrees rms while the head turns, second difference 0.90 -> 0.59 degrees
in slow moves and 1.17 -> 0.77 in fast ones, past the head p99 1.1 -> 1.5, behind it 10.0 -> 7.3.

**Now** (`quest1_head_line.h`, `test_head_line.c`; it replaces `quest1_head_rate.h`) the PC is not told the head's tangent but the chord of a curve:
1. *The curve*, from each pose: the turn by its rate and the rate's slope over the last 45 ms, the eyes with it about the neck, the
   neck by its own velocity and slope. Gains under 1, chosen on that one recording (the error is no larger than before on either half of it, but for 0.02 mm at 0.05
   to 0.2 m/s in the first half at 104 Hz). A turn that brakes harder than that slope says (28 ms) is held back at once, not past its stop.
2. *The promise*: the pose for a moment T is the one predicted as T came within reach, and it does not change after. The
   line given goes through the promises of the two ends of the PC's range (h from 75 to 87 ms). Whichever pose the PC takes, it draws T from the same promise.
3. *The range is measured.* The PC's horizon has been 55 to 97 ms from session to session, and a wrong one costs what the promise
   gains (57 ms taken for 80: 2.3 -> 4.3 mm off, 0.29 -> 1.03 of shake). A picture comes back with its pose, and the up direction in it does not
   depend on the turn about the vertical between the PC's space and ours: the line it was drawn on is found exactly (0.4 millionths of a radian off; the
   next best 50 to 20,000 times worse), on 80 % of the pictures of a head that moves. No clock of the PC's is needed.
   vrlink's log says it once a minute: "the PC draws 81 ms ahead of the head's pose it takes".
4. *A pose that is late keeps the line*, for 100 ms. After 50, vrserver's own pose was passed on, which has no speed: a step in the picture. For a gap of 80 ms,
   simulated, the step is 6.3 -> 2.7 mm (median), 14 -> 8.5 (p95); from about 130 ms on vrserver's pose is the nearer. In the worn recording: 2 gaps over 50 ms in 97 s, one of
   them at its start.

What else reads the pose given on the PC: the place told is not the head's now but where the line passes (a few mm from it as the head
speeds up). The controllers have their own poses and are not placed from it; `keep_picture_pose` compares a picture's poses with each other only.

**Tried and left**, simulated (0.05 to 0.2 m/s, off and shakes; each against the version of the moment):
- the tangent of the better curve at 80 ms: 3.6, 0.54. The curve is steady, what each new pose changes in it is not;
- more poses, evenly (250 a second instead of 184 with gaps of 15 to 20 ms): shakes 0.35 -> 0.36. The gaps are not the cause;
- a promise averaged over the last 3 or 5 poses: 0.36, and 0.3 to 0.6 mm further off;
- the slope over 60 ms: the same trembling, 0.3 mm further off; over 80 ms: 0.29, 0.6 mm further off;
- slopes over 20 ms beyond a threshold, both ways: 0.5 to 0.9. Braking alone, over 28 ms, is what is kept;
- the curve itself followed through a gap instead of the last line: no better up to 100 ms;
- the promise per display period: not needed, the chord does it with no clock to share.

**What it costs**, simulated: on a made-up head of sharp turns alone (180 to 400 degrees a second, `headrec.py turns`) the eyes are 7.7 -> 9.1 mm off while they go
over 0.2 m/s, 3.0 -> 3.8 at 0.05 to 0.2, and 2.6 -> 4.3 as they come to rest; they shake 1.82 -> 0.80, 1.09 -> 0.53 and 1.10 -> 0.67. Its turns go past their end by 4.1 degrees (p99), 3.8 before. What
is left of the trembling is the pictures' own time: shown a period late, or missing (0.46 mm of the recording's 0.95).

**In a real stream** (Wi-Fi, the headset still, the recorded head given to the PC with `pred-log-vrlink.patch`, 30 to 40 s a run, old and new in turn), with this rule's first
gains (slope over 60 ms, the eyes' 0.80 and 0.65). The light is taken 33 ms after the submit. mm, off and shakes, each run:

| | under 0.02 m/s | 0.05 to 0.2 m/s | over 0.2 m/s |
| --- | ---: | ---: | ---: |
| 90 Hz, before | 1.0, 0.25 / 1.0, 0.26 | 3.2, 0.67 / 3.2, 0.68 | 5.5, 1.20 / 5.4, 1.25 |
| 90 Hz, first gains | 1.0, 0.12 / 1.1, 0.12 | 3.5, 0.24 / 3.6, 0.26 | 5.6, 0.39 / 5.6, 0.43 |
| 104 Hz, before (one run) | 0.8, 0.22 | 3.1, 0.64 | 5.3, 1.51 |
| 104 Hz, first gains | 0.8, 0.08 / 0.9, 0.11 | 3.6, 0.31 / 3.9, 0.38 | 5.7, 0.48 / 6.1, 0.70 |

The eyes tremble 2 to 3 times less, and were 0.1 to 0.8 mm further off when they move. The gains above were changed for that: simulated at the two horizons of
these sessions (75 and 71 ms) the error is under the old rule's again with the same trembling. The new gains and sharp turns were measured later, below;
the line kept through a gap was not. The PC looked 74 ms ahead at 90 Hz (the shim's own measure: 75) and 68 to 74 at 104 (68 to 69).

Two traps of that bench. A gap of 74 ms in the recording made the shim pass the real headset's pose, 11 cm away, for two pictures of each run: it swamped every rms of its group (2.3 mm)
and looked like the stream's; those 0.25 s are left out above. And the replay read its file once per vrlink, so that runs meant for made-up turns had the recorded head again: the patch
reads it at each start now.

Worn (the owner, 2026-12-24, first gains): "almost fine when the headset does not lag".

**With the pictures by themselves, at 104 Hz** (the same evening; "the stream's pictures go to Monado by themselves", below). Now the time a picture is lit is known: the tick after vrlink's, its commit
latched `lead` later, half a period to the middle of the panels, 18 to 21 ms after the submit (worked out in the shim, not read back from Monado: one that misses its tick is not seen).
103.2 to 103.6 pictures a second, 30 s a run, old and new in turn, twice; mm, off and shakes:

| | under 0.02 m/s | 0.05 to 0.2 m/s | over 0.2 m/s |
| --- | ---: | ---: | ---: |
| The recorded head, before | 0.8, 0.30 / 0.8, 0.23 | 3.1, 0.94 / 2.5, 0.79 | 4.0, 1.40 / 3.3, 1.28 |
| first gains | 0.8, 0.07 / 0.8, 0.06 | 3.1, 0.29 / 3.0, 0.26 | 3.7, 0.39 / 3.6, 0.30 |
| **now** | 0.7, 0.08 / 0.7, 0.07 | 2.5, 0.28 / 2.6, 0.25 | 3.1, 0.41 / 3.2, 0.32 |
| Sharp made-up turns, before | 1.0, 0.52 / 1.0, 0.59 | 2.2, 0.66 / 2.2, 0.69 | 4.3, 1.36 / 4.2, 1.38 |
| first gains | 2.3, 0.30 / 2.4, 0.29 | 2.9, 0.34 / 3.0, 0.39 | 6.6, 0.57 / 6.5, 0.61 |
| **now** | 2.9, 0.29 / 2.7, 0.32 | 3.2, 0.29 / 3.1, 0.30 | 6.4, 0.75 / 6.3, 0.79 |

- The new gains are measured with that. The sharp turns (up to 397 degrees a second) cost about 2 mm: accepted by the maintainer's session, for the recorded head's sake.
- The other way for the pictures does not end the trembling by itself: the old rule behind vrcompositor's frames, in the same session, 0.65 and 0.67 mm at 0.05 to 0.2 m/s, 0.94 and 0.79 by
  themselves. It does cut the error over 0.2 m/s, 5.2 and 5.4 -> 4.0 and 3.3 mm (behind the frames the light is taken 33 ms after the submit).
- The PC draws for a moment 1.7 ms before the light now (11 to 13 before). Telling it 1.7 ms more brings nothing, simulated: 2.0 -> 2.1 mm, 2.9 -> 3.0, the turn 1.71 -> 1.64 degrees. Nor does the
  rule with the light's time measured in place of its 12 ms: made for the light alone, the gains under 1 leave the eyes behind.

**What is left, and why it stays** (2026-12-25, offline, issue #176). The two last runs at 104 Hz made again from the recorded head with their own pictures, poses and times: 0.265 mm of shaking at
0.05 to 0.2 m/s and 0.358 above, where the panels had 0.25 and 0.35. Taken away one after the other:

| mm, rms | 0.05 to 0.2 m/s | over 0.2 m/s |
| --- | ---: | ---: |
| as it was | 0.265 | 0.358 |
| every pose equally old | 0.262 | 0.345 |
| and 500 poses a second in place of 185 with holes | 0.217 | 0.292 |
| and lit a steady time after the moment the PC draws for (sd 1.6 ms now) | 0.185 | 0.243 |
| what is left is the prediction, 67 ms ahead | | |

- *The goal.* The head told as measured, always 67 ms old, has 0.174 and 0.265 on the same pictures: the rule is at 1.4 to 1.5 times that at 0.05 to 0.2 m/s, 1.3 above. The 0.14 of the issue was for 65 ms and pictures lit evenly.
- *The floor.* The best linear predictor from 60 to 120 ms of the head's past, fitted on one half of the recording and scored on the other, has 0.18 and 0.30 at the rule's error; the rule on the same steady stream has 0.179 and 0.248.
  Only a shorter way would lower it: 5 ms less, 8 %.
- *Fitted again* for today's timing (ten numbers, 260 tries, no class allowed to get worse): 5 % less in the mean on the recording, and on the two runs 0.265 -> 0.272 and 0.358 -> 0.347. Not taken.
- *500 poses a second for the curve, the line told as often as now*: 0.265 -> 0.245 and 0.358 -> 0.335, the error 2.55 -> 2.64 mm. A twentieth of a pixel at 40 cm, for twice the driver's calls to Monado. Not taken.
- *Moving the picture in the warp by the quick part of its error* (what is faster than 50 ms), as if everything were at one distance. Shaking in px at 0.05 to 0.2 m/s, at the middle of the view:

| A thing at | 0.4 m | 1 m | 5 m | far |
| --- | ---: | ---: | ---: | ---: |
| now | 0.62 | 0.25 | 0.05 | 0.00 |
| all taken to be at 0.6 m | 0.30 | 0.15 | 0.32 | 0.37 |
| at 1 m | 0.42 | 0.08 | 0.17 | 0.22 |
| at 2 m | 0.52 | 0.15 | 0.06 | 0.11 |

  It takes from what is near and gives to what is far, which is still today and most of the view. Only a depth for each picture would do without that.

**Single pictures with another head's pose** (`quest1_hmd_read.h`). In 5 of those pictures (14 runs, all three rules, both ways) the head was where the headset really lay, to 5 mm and 0.1 degree, not where the played one was: vrserver's own
pose, which `raw_pose` left in place when it had read none of the driver's. Worn, both are the same head at slightly other moments: 1 picture in 3,212 of a turning head, 4 mm off. `raw_pose` keeps the last pose now, for 100 ms.
Why it read none (caught half written, none there, or too old) was not logged then: vrlink's log counts them, once a minute. **To be read on the headset.**

## 2026-12-24 (evening): the stream's pictures go to Monado by themselves

**Why.** A picture was copied by vrcompositor's commands and went to Monado inside of vrcompositor's frame. With Steam's page over the room view at
104 Hz that frame and Monado's warp need 10.6 ms of GPU, for 9.64: vrcompositor made 75 frames a second, and so the stream had 75 pictures. The
copy (1.5 ms) and the warp (5.4) had time for 104. A game must not stutter because a menu is heavy, and a menu at 90 is hardly seen.

**How** (`src/vklayer-steamvr/quest1_live.c`):

1. vrlink submits a picture. The shim publishes its buffer, head pose and views, as it did for the pairing (`quest1_views.h`), and wakes a thread of the layer's.
2. The thread copies it, on a Vulkan queue of its own: the key colour taken out, the play area's walls over it.
3. It tells Monado (`Q1D_PICTURE`): the buffer, and how the world goes to the picture (`clip`: the eyes' views from the head pose, their projection).
4. vrcompositor's frames only say that a stream goes under them (`live`), and how their own buffer goes to the world (`world`). At its tick Monado puts
   the two together (`quest1_picture.h`) and warps, with the newest picture and the newest frame, whatever the age of each.

The projection, the place of each eye in the head, the key and the walls are learnt from vrcompositor's frames. So a stream begins the old way, for a
fraction of a second, and goes back to it when anything is not as expected (another size, no pose, Monado gone).

**The GPU's ring decides.** The first run was worse than before: 57 to 94 pictures a second. The second queue was on vrcompositor's ring, where a batch waits for the
ones before it: 4 to 15 ms in the mean, 78 at most. It has to be on the top one, with Monado's warp. kgsl gives that to a high priority context which
one thread asks for that it was told of (`IOCTL_KGSL_ALLOW_TID_MAXIMUM_PRIORITY`, Meta's, for the same purpose), and Vulkan has one priority for all of
a device's queues. libhybris lets its user answer for a symbol that Android's libraries are linked to (`hybris_set_hook_callback`): the layer sees the ioctls
of the driver's library, and tells kgsl of the thread for the second context alone (`quest1_ctxring.c`). The layer's log has "the second queue has the
GPU's top ring". When it does not, the pictures go with the frames as before.

**A thread that was not real-time.** glibc said that the new thread had its parent's real-time priority, the kernel had given it none (`SCHED_RESET_ON_FORK`),
and `q1_realtime` left it alone. One copy took 734 ms. Priorities of threads made by vrcompositor's or vrlink's real-time ones are now set by the
kernel's own call.

**vrlink's pace** (`src/v4l2shim/quest1_own_pace.h`). Its `WaitGetPoses` (it asks for no pose, it only waits) returned with vrcompositor's frames. While the pictures go by
themselves it returns at each of Monado's ticks, and the real one goes on in a thread, so that vrcompositor sees an app that lives.

**Ahead of its copy.** At first Monado got a picture when its copy was done, and vrlink took it so that this was 0.8 ms before the tick. With the GPU full it came as often
just after it: 10 ms from its coming to the tick that showed it, and now and then two in a period. Now Monado gets it as the copy is submitted, with
the copy's sync file, and the warp waits for that on the GPU, behind it on the same ring. vrlink takes its picture so that the copy ends about when the warp begins,
0.9 ms after the tick: 1.3 to 2.6 ms from the picture's coming to the tick, in every scene. Should two come in a period all the same, one waits, by the rule there is
for vrcompositor's frames (`quest1_frame_queue.h`).

**The controllers and their laser** go the same way since 2026-12-25, in a picture of their own over the frame, at the panels' rate:
[performance.md](performance.md), "the controllers and their laser at the panels' rate over a stream".

**When it will be seen.** SteamVR tells vrlink from vrcompositor's frames, and behind a heavy dashboard the answer jumped by 10 ms from one picture to the next. The PC
predicts the head for that moment. It is now the vsync of the tick that takes the picture (`q1_seen_own`).

**Checked**: with the head still, a marker drawn by the PC is at the same place as with vrcompositor's own way, 0 px apart in both eyes, one session, the two ways one after the
other (a test build of the layer that goes back at will).

With the head moving (the recorded one, 77 degrees a second in the mean) the same picture was placed by both ways in each of vrcompositor's frames and compared: 0.18 px apart in the
mean of 5,600 places, 26 at most in single frames (why was not looked into; it may be a frame of vrcompositor's whose uniforms were another picture's). That compares
places, not contents.

The figures by scene are in [performance.md](performance.md).

**The right picture in the right place, with the head moving (2026-12-24, 23:35).** Two markers at one place of the world, one drawn by the PC into the stream, one by
the headset (`pcmarker.py`, `q1marker.cpp`), 104 Hz, real stream, a made-up head motion, 219 snapshots of the panels, both eyes. What lies between the two,
along the turn (rms), and how late the PC's marker is:

| motion | with vrcompositor's frames | by themselves |
| --- | --- | --- |
| still | 0 px | 0 px |
| yaw, 20 deg/s at most | 0.4 px, 1.6 ms | 0.2 px, 0.7 ms |
| pitch, 20 deg/s | 0.3 px, 1.1 ms | 0.2 px, 0.6 ms |
| yaw, 60 deg/s | 1.1 px, 1.5 ms | 0.4 px, 0.4 ms |
| pitch, 60 deg/s | 0.7 px, 0.8 ms | 0.3 px, 0.4 ms |

No picture was off by more than 0.05 degrees (0.10 before): none came with another one's pose. The layer had the four fixes below.

**What a read of the whole path found (2026-12-24, 23:30)**, that benches of minutes had not shown; each is fixed and has a test off the headset:

- *"No frame shows the stream", at random.* `now - atomic_load(&asked_ns)` with the clock read first: a frame of vrcompositor's that stored its time between
  the two made the difference 2^64 less a little. The pictures went back to vrcompositor's frames for 50 ms. The same pattern was in the walls' switch, the half
  rate, the page's hold and "a stream shows"; all go by `ns_since` (quest1_compat_core.h) now, and tests/test_layer_times.py refuses the pattern.
- *A picture that could not go by itself was black for the frames already recorded.* They have Monado's last picture now, as long as Monado has one (`qmc.pictured`).
- *The PC changes the stream's size.* The last picture would have stayed until the stream's end: buffers of the old size were taken for "all in use". The pictures
  go with vrcompositor's frames until the old buffers are freed (10 s). Not tried with a real change of size.
- *A mesh of the walls freed while the copy draws it* from the list before the newest one: it is waited for too (`ql.drawn`).

## 2026-12-24: The spectator's picture drawn into the encoder's memory

The owner: the PC's view of the headset (Remote Play's spectator) "really makes the headset lag"; vrcompositor has to hold the panels' rate with it,
104 Hz over a stream and 72 in a Quest game. **Nothing below is measured on the headset yet**: what it was is read in the code and in the
sections above, what it is was checked on a PC (at the end).

**What it took from a frame**, by reading:

| Step | Thread, CPU | Cost |
| --- | --- | --- |
| Two passes (luma 1280x720, chroma 640x360) and two copies from image to buffer | recorded by the vsync thread (FIFO 98) with the warp's lock held; the GPU's **ring 0**, the warp's queue | 1.4-2.0 ms of GPU (2026-12-16), before all of vrcompositor's and a game's work, 35 times a second |
| A cache invalidate and a copy into `/dev/shm` | `Quest1 spect`, normal, CPUs 4-7 | 1.4 MB a picture |
| A copy into the encoder's (uncached) buffer | Steam's `CVRStreamThread`, for each frame Steam asks for: 60 a second | 1.4 MB a frame |
| The encode, the sending | venus, Steam | 60 a second, of 35 pictures |

And two that do not show as the spectator's own:

- **Steam's page over a stream lost what had been won the night before** (docs/performance.md: Monado reads the page's own texture, vrcompositor
  5.8 -> 2.8 ms a frame). Monado took no page while a session ran, as the spectator's picture did not know them. And the
  layer left none to it either: any head-locked overlay forbade it, and Remote Play's watching icon is one, there for the whole session.
- With 104 Hz the picture was made every third vsync by the clock, and at 80 Hz every second or third, as the thread woke.

**Now:**

1. **One pass, into the buffer the encoder reads** (`quest1_spect_gpu.h`). The NV12 frame is seen as an RGBA picture of 320 pixels a row: a pixel is four
   lumas, or two pairs of U and V. A quarter of the pixels, one target, in the one format that is known to be drawn row by row here (the
   warp's own, with `QUEST1_WARP_USAGE=0`), and no copy, by the GPU or a CPU.
2. **The buffers** (`quest1_spect_proto.h`, `quest1_spect_pool.h`, `src/v4l2shim/quest1_spect_client.h`). As Steam sets its encoder up, `quest1_v4l2` asks
   Monado for four, laid out as venus wants them, and registers them with the driver as raw frames beside Steam's own. A frame of Steam's
   is then queued as one of those. A buffer is on one side at a time, passed on by a packet: nothing is written while it is encoded, and with
   nobody taking pictures none is made.
3. **A Vulkan device and a thread of its own** (`Quest1 spect`, FIFO 1, CPUs 4-6). The vsync thread writes down what to draw and goes on. The queue is on
   ring 1, vrcompositor's, below the warp's, and the picture is drawn in four bands, between which the GPU can go to the warp.
   Not on a ring below: the pass reads vrcompositor's image, which is only given back when it is done (`direct_spect::hold`; before, ring
   0 saw to that by coming first). Of the stream's four buffers one held longer is already one too many (a build capped at three refused a frame
   3 times a second, 2026-12-04), and a refused frame costs 3 ms.
4. **In whole vsyncs, and after a frame that came in time** (`quest1_spect_pace.h`): every 2nd at 60, 72 and 80 Hz, every 3rd at 90 and 104. When vrcompositor
   missed its frame, the picture waits for the next one, two vsyncs at most.
5. **A panel left out of the frame is drawn from its texture here too** (`quest1_spect_page.h`: cells of 40 pixels, the texture's coordinates
   at their corners as the warp works them out). So Monado reads the pages during a session as at any time, and the layer lets it unless a
   head-locked overlay lies over the page, or nearer to it than a turn of the head between two frames (`quest1_page_hud.h`). Its log says so then ("a head-locked
   overlay ... lies over the panel"), and there vrcompositor draws the page as before.
6. **An encode for each picture**: a frame of Steam's waits up to 34 ms for the next one. Steam's clock is kept under its limit as before (`quest1_encode_clock.h`).

**When the old way is taken.** Another capture than Steam's own (q1screencast), a Monado that starts again during a session, buffers the
driver refuses: the picture goes to `/dev/shm/quest1-spectator` as before, by the same pass and one copy, and into the encoder by another. If the
panel's texture cannot be read by the second device, Monado takes no page while the spectator runs.

**Ruled out:** the display controller's writeback, which has the picture as the lens wants it; its rotator and scaler, which can neither turn a picture to the
head's new pose nor put the frame over the stream's; a pass at a lower size (the PC's picture would lose what it has).

**One colour changed**, to what the panels show: half transparent edges of overlays over a stream were too dark in the spectator's picture. Its shader multiplied them by their
opacity once more, as is right only for a keyed picture (found by the test below).

**Checked on a PC**: `test_spect_gpu.c` draws 24 scenes on Mesa's software Vulkan (the frame, a picture under it, keyed, dimmed, alone, a panel, head-locked overlays, each
turned and straight, laid out as the encoder's frame and as the file's) and compares luma and chroma with the same composition worked out step by step: within 3 of 255.
`test_spect_page.c`: a bent page's texture is read within 0.4 texels of where the exact ray falls, and none of it is missed. `test_spect_client.c`: both ends of the
socket, 20,000 random steps, no buffer ever on both sides; Monado gone, buffers refused, a client that lies. `test_spect_pace.c`, `test_page_hud.c`.

**To measure**: `tools/headset-dev/spectcost.py LABEL encode` takes the pictures as Steam does, without a PC (`venctest -M`), and prints the GPU's time by
context, the frame rates, the pictures and the threads; `spect-knobs.patch` switches the ring, the copies and the pages live. To look at first: whether venus takes
Monado's buffers ("and Monado's 4" in the library's log line of the raw frames), and the colours and rows of what comes out.

**Read from the panels' picture instead: measured, not taken** (branch perf/spectator-panels, 2026-12-25). With the pictures of a stream composited by Monado, the spectator's
could be made from what the warp just drew, its lens undone, instead of from every layer again. 104 Hz, room view and Steam's page: 6.9 -> 3.0 ms of GPU a picture,
and vrcompositor 65 -> 79 fps. But with the tabs changing over the room view the stream lost 3.5 pictures a second (103.1 -> 99.6, 7 -> 19 commits late in 8 s), and the
sixth of the picture at the left is softer, the lens having squeezed it. The stream comes first.

## 2026-12-25: the spectator's first picture

Started during a Steam Link VR stream, Remote Play's spectator showed Steam's blue background for 5 to 10 s and more (worn). Monado's log: "ready in 16299 ms", 15162, 21975. Its 24 pipelines were
compiled at each start, on CPUs that a stream fills. Meanwhile its thread answered nobody: the library in Steam's client waits 1.5 s for the encoder's buffers, then takes the pictures from the
file, with two more copies, until the session ends ("no buffers for the encoder", at every one of these starts).

The compiled shaders are kept in `/var/cache/quest1-monado/spectator.pcache` now (`quest1_spect_cache.h`), under a key of the shaders and the driver's own UUID, and Monado makes them a minute after its
start when they are not there, 2.3 s of one CPU, once an update.

Its picture is due at every third vsync at 104 Hz (34.7 a second) whatever vrcompositor does, when the stream's pictures go to Monado by themselves: it waited for vrcompositor's frames, which are now every
other or every third one under load.

**A black frame around Steam's page** in it, with the room view on: the cells around a panel that Monado shows read the PC's picture without its key, and nothing of the room. They are composed as the rest of the
picture now (`test_spect_gpu.c`, a panel over a keyed picture).

**The rates a stream can have** (2026-12-25). The headset offers 60, 72, 80, 90 and 104 Hz, Steam Link VR sends all five, and the PC's SteamVR lists four: its driver (`driver_vrlink.dll`) leaves out every rate
under 70 Hz as it reads the headset's list. 60 Hz is for the headset alone, whatever is done here. (90 was missing in both for a while: docs/direct-scanout.md, "90 Hz gone from the list".)

## 2026-12-25: The ping of a quiet link

SteamVR on the PC said that the Wi-Fi was poor, with a ping of 100 to 200 ms. The streams of that night had a median of 3 ms: it is the
ping of a link with little on it. Two waits add up, measured one way at a time (a packet each second, both clocks brought together by the
quickest packets):

| | PC to headset | headset to PC |
| --- | --- | --- |
| power saving on | 95 ms (median) | 101 ms |
| power saving off | 1 ms | 100 ms |

- **PC to headset: ours.** `q1-wifipower` let the chip sleep after 30 s under 128 kB/s, and woke it above 1 MB/s only: so it slept through a
  connection's first seconds, and through a stream with little to send. It now wakes above 128 kB/s and never sleeps while `vrlinkrunthread` or
  `streaming_client` runs, looked for every 30 s of quiet (one `pgrep` takes 60 ms of CPU there). With a program of that name and a quiet
  link, power saving stayed off for the 45 s it was looked at, and the ping's longest of 14 went from 215 to 101 ms. `pgrep` finds nothing at all with a
  pattern over 15 characters: the first version did not work for that reason, which only the trial on the headset showed.
- **Headset to PC: the chip's firmware**, open (issue #183). It holds a packet for 100 ms, about two times in three after a silence, whatever its
  class and with power saving off. The driver hands it over at once, and a second packet right behind waits with it.
  (Found the same day: protected management frames, next section.)

Not checked: the warning itself in SteamVR on the PC, with the new version. Test: `tests/test_wifi_power.py`.

## 2026-12-25: Wi-Fi alone: the stream was unusable, and the cable hid it

Worn, a stream without the cable gave 9.5, 42, 65, then 68 pictures a second, the sound cut over and over; the next one, 89 to 104. The second had
the USB cable in: vrlink sends over both links ("PEERED: false" in its log is the state at the start only; our shim counted the packets
of one picture on both sockets). So **a bench with the cable in says nothing about Wi-Fi**: drop UDP on usb0 with iptables, and check
that its counter stays still.

**Cause: protected management frames (PMF, 802.11w) that only the access point knew of.** The router was set to WPA2/WPA3, which offers them.
NetworkManager's default is "optional": wpa_supplicant then agrees on them with the access point (`pmf=1` in `wpa_cli status`), but tells the driver
only when they are required, and Qualcomm's driver takes anything else for none (`MFPEnabled = (req->mfp == NL80211_MFP_REQUIRED)`; its
own "Is PMF Assoc?" says 0). The firmware sends its management frames unprotected, and the access point drops those. What follows fits aggregation being
asked for three times, 100 ms each, again and again; that part is a reading, no capture of the air was made. It does not take WPA3: WPA2-PSK-SHA256 on
such an access point does it too, so the WPA3 patch (issue #178) is not the cause, though a network joined by SAE has it as well.

Same boot, a new association for each turn, SteamVR up, 1200 questions to the router (50 a second), in the order they were run:

| PMF | Answers later than 25 ms | Worst |
| --- | --- | --- |
| off | 0 | 24 ms |
| on | 268 | 1068 ms |
| off | 0 | 19 ms |
| on | 233 | 1140 ms |
| off | 0 | 6 ms |

With PMF on, the packets wait up to 3 x 101 ms every 1.31 s and, after some associations, 1.1 s every 15 s. In a stream over Wi-Fi alone (104 Hz,
SteamVR's own scene, the panels lit, nobody wearing the headset, 60 s each):

| | PMF on | PMF off | PMF off, again |
| --- | --- | --- | --- |
| pictures a second, by 2 s | 91.8 to 102.2 | 101.7 to 103.8 | 101.8 to 104.0 |
| silences over 100 ms, in the minute | 7, the longest 1180 ms | 0 | 0 |
| the sound's buffer empty | 13 | 1 | 0 |
| the router's answers: worst | 1194 ms | 38 ms | 9 ms |

One more stream with PMF on, during which the headset was picked up, got ~1100 datagrams a second and no picture, then ended: the worn one's
figures (~1200 a second, flat, in its stall record).

**PMF as such is fine: required, the driver knows of them.** The router set to WPA3 only by its owner, joined with SAE and PMF required ("Is PMF Assoc? 1"): of 1200
questions none answered later than 25 ms (worst 8.5); a stream of 60 s at 104 Hz, 102.2 to 104.1 pictures a second, no silence, the sound's buffer never empty, the
router's worst answer 41 ms. That is what speaks most for the cause above.

**Fix** (`device/holo-wifi.sh`): PMF are required or not used at all, never "optional". What the saved profile says decides:
- For WPA2 (`wpa-psk`): WPA2 without PMF. NetworkManager's default is "disable" (`20-quest1-pmf.conf`), and wpa_supplicant takes no SAE without PMF
  (`sae_check_mfp`), which NetworkManager puts beside WPA2 in every such profile.
- For WPA3 (`sae`, what Steam makes as soon as the access point has WPA3, WPA2 beside it or not): WPA3 with PMF required, as saved. It is never joined with WPA2: another
  access point of the same name could ask for that.
- Saved for WPA2 where there is only WPA3 left: `q1-wifikeys` has it joined with WPA3, and with WPA2 again once that is offered. WPA2 that requires PMF: they are
  required after the first refusal. Both are changes in NetworkManager's memory (`--temporary`); the saved profile and its password are not written.
- `q1-wifipower` tells the chip again to stay awake after a new association: the driver goes back to power saving by itself, and the kernel drops an "off"
  that it believes already said.

**What is given up**, for a profile saved for WPA2: without PMF somebody nearby can forge a disconnection, as on any WPA2 network of before. The data is encrypted as before.

`q1-wifiwatch` writes a line a minute in the journal while a stream runs (rate, width, retries, how long the router's answers take).

**Checked on the headset:**
- the profile as saved (`wpa-psk`), joined without PMF after a restart;
- the router changed to WPA3 only while connected: joined again by itself 3 s later, one attempt; joined again too when the headset was put to sleep and the
  network went off and on (the kernel refused that suspend, so it was no real sleep);
- the router changed back to WPA2/WPA3: joined with WPA2 and without PMF 2 s after it was seen, the saved file not touched, none of 1200 answers later than 25 ms.

These were earlier versions, which wrote the saved profile (the first two) and turned any WPA3 profile into WPA2 (all). The rule as it is above ran in the tests only.
`tests/test_wifi_keys.py`, `test_wifi_power.py`, `test_wifi_watch.py` for the other cases.

**Later that day, the version as it is** (a profile saved for WPA2, a WPA2/WPA3 access point, on a wall charger, nobody wearing the headset, 104 Hz, SteamVR's own scene):
- ten starts, each after a sleep of 25 s (5 of them suspended all along, in the 5 others the kernel refused some or all attempts): joined 1 to 6 s after the wake, every one without PMF; once the
  first picture was there, 88 a second and more within 4 s, ten times out of ten;
- 10 min over Wi-Fi alone: 102.7 pictures a second on average, 101.7 at the 1st percentile; no gap over 100 ms, no silence, no empty sound buffer, no loss of the network; of 3301
  answers of the router none over 9 ms.

Five of the ten first asks were lost. Four right after the wake: Steam had dropped the PC ("ping timeout"), said "StartStream failed: not authenticated", and had it back 2 to 7 s after
the ask; none of the five good ones had that. One, right after a restart of Steam, was passed on and got no reply. It is Steam's own reconnection.

**Not checked:** a profile for WPA3 on a WPA2/WPA3 access point with PMF required (measured with WPA3 alone only; the refusals below
came after an attempt of that kind); a WPA2 network that requires PMF; a profile that Steam makes; the
power saving after an association, on the headset (the fault is read in the source); another access point; a stream longer than 10 min, a game, a worn headset.

**Open:**
- **A worse state, not explained.** From 14:22 to 14:38 of that day the headset sent about once a beacon (102 ms), at 40 MHz, with a retry for every second to tenth
  packet, over three associations, **with PMF on and off**, with Steam and SteamVR stopped too. It was gone after a restart. Before it, the access point
  had refused every authentication for 13 min (it had to be seen to by its owner), beginning right after five associations forced by hand in five minutes, the last one with SAE and
  PMF required. Not provoked again: the network lost and joined around three sleeps (25 s, really suspended; 6 s twice, where the kernel never was), SteamVR, a stream, some fifteen associations. Not the kernel: Linux 4.4.205 and 4.4.302, three
  associations each from a fresh start, gave the same good figures. Not the load, Bluetooth, power saving or a scan.
- The driver could be told of optional PMF (`wlan_hdd_cfg80211_set_privacy()`, a new kernel): WPA2/WPA3 networks could then use them.
- A stream ends when its network is joined anew; a short loss should only freeze it.

## 2026-12-25: The headset's frame rate while a stream starts

Worn, over Wi-Fi: "when vrlink is launched the headset's fps drop; once the stream runs, it is smooth". From vrlink's connection to its first picture (1 to 7 s) vrcompositor's frames,
which hold the menu, the controllers and the laser, came 48 to 68 times a second at 104 Hz.

**One cause.** Monado puts a stream's picture under vrcompositor's frames in buffers of the picture's size, and until the first picture of a SteamVR's life that size was not known. Meanwhile
vrcompositor drew Steam's page and the surroundings into both eyes itself, which Monado does for it otherwise. In the journal of the day's starts the two kinds are told apart by one line ("scene mode: a
stream's or an app's frames"): 50 to 68 new frames a second in twelve first streams, 88 and 91 in the only two later ones with a 2 s report in that time. The buffers are now made in the
size expected (`quest1_picture_size.h`).

**Measured** with `tools/headset-dev/startmon.py` (panels lit, the recorded head, two moving controllers, the dashboard, room view as set), new frames a second between vrlink's connection and the first picture:

| | before the press | without the change | with it |
| --- | --- | --- | --- |
| 104 Hz, a SteamVR's real first stream | 98 | 48 (1.5 s, no picture came) | 91 (7.4 s) |
| 104 Hz, the size forgotten by a test switch | 102 without, 83 to 87 with | 63 | 62, 61, 61 |
| 90 Hz, the same | 90 | 48 | 69, 65 |
| 72 Hz, the same | 72 | 52 | 68, 66 |

**Real first streams at 104 Hz, by turns** (the same evening, SteamVR and Steam started anew before each):

| turn | before the press | vrlink's connection to the first picture | worst second | longest gap |
| --- | --- | --- | --- | --- |
| with, 1 | 103.5 | **98.5** (12.5 s) | 86 | 67 ms |
| without, 1 | 99.2 | **49.3** (5.5 s) | 33 | 183 ms |
| without, 2 | 98.7 | **52.2** (4.6 s) | 46 | 96 ms |
| with, 2 | 103.2 | **93.8** (6.9 s) | 81 | 74 ms |
| with, 3 | 100.0 | **90.0** (5.3 s) | 81 | 67 ms |
| without, 3 | 100.0 | **52.1** (4.7 s) | 47 | 87 ms |

Three against three, no overlap: the drop is mostly gone, not wholly (0.9 to 1.3 s of each start under the rate). In the first turn vrcompositor's threads hardly waited for a CPU (its render thread
ran 67 % and waited 1 %), so SteamVR's web page did not take it from them there. After the first picture the stream's pictures came 101 to 103 times a second in both, and vrcompositor's
own frames with the menu open about 35 times: another subject, the change does nothing to it. Not measured: a start at 80 Hz, which of SteamVR's pages works in that time.

**Does the first picture come later with the change? Not shown.** The first count said 5.0 to 12.3 s from the connection to the first decoded frame with it, 1.9 to 3.6 s without. Read again
with the PC's `driver_vrlink.txt` and the headset's journal of the day's other starts, that comparison does not hold:

- The 12.3 s are the PC's: its SteamVR was not running and started at vrlink's connection. In six of the day's thirteen first streams without the change the first packet came 3.3 to 6.6 s after vrlink's
  start and the frame 0.14 to 0.3 s after the packet, with no request of vrlink's to begin again: the PC's side too, as far as the headset can tell.
- Without the change the first decoded frame was not the start: the picture came to the panels 1.0 to 3.6 s after it (1.9 s decoded, then nothing until 5.5 s), with it 0.15 to 0.4 s after.
- The picture on the panels, the PC's SteamVR running: 5.3 and 6.9 s with the change, 4.6, 4.7 and 5.5 s without. (7.4 s with it in the first bench, whose PC log is gone.) The day's thirteen first streams without it: 1.3 to 12.8 s, the middle one 4.0 s.
- The change's code waits for nothing of vrlink's and nothing of vrlink's waits for it: the decoder's size, vrlink's connection and the 16 buffers made ahead are as before. It makes its three buffers
  (16 MB each) at the connection, not at the first picture, and vrcompositor draws twice the frames meanwhile: more memory and CPU at that time, which could make vrlink lose more. vrlink asked the PC to begin
  again 18 and 35 times with the change and 6 to 11 without, so this is not excluded either.

What takes the time in a first stream with the PC ready, with or without the change: the decoder's first sequence is "insufficient", its buffers took 0.9 to 1.1 s in four of the thirteen (0.14 to 0.7 s in later streams), vrlink
gives up on it and opens a second decoder. `tools/headset-dev/firstpicture.py` counts to the picture that stays, with the first packet apart.

**Three starts each way counted so** (2026-12-26, 104 Hz, by turns, SteamVR and Steam started anew before each, the PC's SteamVR already running, a first start not counted):

| | first packet | the picture that stays | new frames a second until then | vrlink's requests to begin again |
| --- | --- | --- | --- | --- |
| without | 4.5, 5.9, 5.0 s | 5.1, 7.0, 6.2 s | 51, 54, 51 | 8, 30, 31 |
| with | 1.5, 3.8, 2.8 s | 6.4, 5.1, 7.6 s | **88, 79, 90** | 13, 15, 33 |

The picture comes in the same time, 6.4 s on average for 6.1, and vrlink asks the PC to begin again no more often. From the first packet to the picture it was 4.8, 1.3 and 4.8 s with the change and 0.7, 1.2 and 1.2 s without, but
the first packet itself came 2.4 s earlier: with three starts each it cannot be told whether the change has a part in either.

About the first table:

- One start a row without the change, one to three with it: enough for 72 and 90, not for 104. There the runs with the change began with less already (vrcompositor alone had 100 % of the GPU before the press), so
  the two columns cannot be compared.
- With the change vrcompositor's part of the GPU in that time is 75 to 79 % instead of 96 to 101 (but for the real first stream: 98 %), and its frames are still fewer than the panels'. **What holds it then is not known**:
  the sampler of the processes was held up itself in those moments. SteamVR's web page (120 to 180 % of a CPU) and Steam's (75 to 185 %) are the busiest.
- A headset at 72 or 90 has the panels dark for 0.6 s about a second after the first picture: the PC asks for 104.

## 2026-12-25: Steam Link in 2D: 17 pictures a second of the PC's 60 (issue #184)

Worn at 90 Hz a 2D stream was not smooth, and worse with the room view on. Reproduced on the bench with a real stream of BALL x PIT (its title), the
dashboard with the game's screen on show, a recorded head motion, two controllers that move, Wi-Fi alone. The stream client now writes in its log every
10 s how many pictures it handed to SteamVR and how many refreshes the panels kept each (`quest1_streamovr.c`), the counts below.

| Pictures of the game a second | 90 Hz | 90 Hz, room view | 72 Hz | 72 Hz, room view |
| --- | ---: | ---: | ---: | ---: |
| As installed before | 17.5 | 17.1 | 37 | 32 to 44 |
| The client above the pages, no wait after a long turn | 24 | 22 | | |
| ... and the screen's light in parts | **58.0, 58.8** | **58.2, 56.4** | **59.2, 59.8** | **60.1, 59.4** |
| ... the light whole again, by turns in the same stream | 30.4, 26.8 | 22.0, 20.3 | | |

**Where the time went.** A picture asks 1.8 ms of GPU of the client, in four small batches (kgsl trace), and they waited 22 to 32 ms in the queue: vrcompositor's
frames took more than a refresh together with Monado's warp, two or three of them were always ahead, and the client waits for the GPU before it takes the next
picture. So a frame of vrcompositor's was timed pass by pass (`/tmp/quest1-gputime`). While a 2D stream is on its big screen SteamVR lights the
surroundings with the screen's picture: 512x512, blurred down to 4x4, then what the floor gets of it and its reflection, 24 passes and 3 ms, before the
eyes, in every frame, whether the picture changed or not. **With the room view on no surroundings are drawn, and it made the light all the same.**

**The light in parts** (`src/vklayer-steamvr/quest1_screenlight.c`, `quest1_screen_light.h`): its textures keep what they hold, so the layer leaves out the draws of
the parts whose turn it is not. A frame makes one part at most, all of it in six frames (12 times a second at 72 Hz, 15 at 90), and none with the room view.
vrcompositor's frames at 90 Hz: 82 -> 89.8 a second, and done 8 to 9 ms after their present instead of 25 to 29. "wholelight" in `/tmp/quest1-layer` turns it
off, to compare. **The picture is the same**: four snapshots of the panels, the head still, the light whole and in parts by turns, the game's title moving: two with the
whole light differ by 1.38 of 255 in the mean, one of each by 1.30 and 1.35, and the glow on the floor is there in all of them. A screen that flashes lights the floor
up to 80 ms late now. Not judged worn yet.

Before that, the same day:

- **The client on vrcompositor's ring** (`quest1_gpu_ring.h`): below it each of its batches was also taken off the GPU by every frame.
- **No wait for SteamVR's next frame after a turn longer than a refresh** (`quest1_stream_pace.h`): it added up to a whole one to a picture that was there.
- **A late frame is waited for** (`quest1_late_frame.h`), 120 ms at most: at 30 ms the client starts the decoder all over, 4 to 5 pictures lost. None in the
  streams above.

**Tried and left:** SteamVR's own switch, `dashboard.enableLTCReflections` = false. It is read as SteamVR starts, and gives other surroundings, a floor with a grid, which the
layer does not know as such: they were drawn whole in each frame, and the game had 30 to 34 pictures a second.

**Left:** the PC sends 60 a second whatever the panels' rate, so at 90 Hz a picture stays for one refresh, then two. `--framerate 90` for the client changes nothing.
The PC's log says "maximum capture: 1920x1080 -nan(ind) FPS": the client tells it no valid rate. Not looked into yet.

## 2026-12-26: Dark blocks at the picture's edge while the menu is open

Seen in snapshots of the panels with the stream simulator (2026-12-26, found while the controllers' work was checked; the build of 2026-12-25 had them too): with the
dashboard open, or closing, the picture was darker by steps of the warp's cells along its edge, around the inset and here and there, at other moments all of it, at others none.

**Cause.** SteamVR darkens the PC's picture behind its menu with the colour it clears an eye's overlays to: black with an alpha of about a half, no draw. Since
2026-12-24 (`quest1_eyerect.c`) such an eye is cleared in parts, to nothing, and whole only now and then, as SteamVR asked. So the veil stayed where nothing had been
cleared since, and Monado, told that nothing was drawn there, reads the overlays only in the cells that need it: those at the picture's edge and the inset's.

**Fix.** A frame that lies over a stream's picture is cleared to nothing in both ways (`qer_clear_to_nothing`). 16 snapshots each, the menu opened and closed and the
settings opened: 5 with blocks and 1 darker in parts before, none after (12 of them can be compared, the room view came on in the others: two presses of the bench's own
in a row). With each eye cleared whole ("wholeeye" in `/tmp/quest1-layer`) the veil is there in 12 of 16.

**Left:** SteamVR's veil itself. Cleared whole, it would cost what the change of 2026-12-24 saved, most of 3 ms of GPU a frame, just while the menu is open. Done the day after, in the
picture's copy: next section.

## 2026-12-27: SteamVR's veil behind its menu again (#193)

**What it is** [M, the alpha of each clear written down]: 1.00 before a stream's first picture and after its last, 0.71 behind the open menu, and 0 without it, in steps in between: a fade in and out. The
picture is black at the first and takes half a second to come, as SteamVR means it.

**How.** The veil goes into the picture as the layer copies it for Monado (`src/vklayer-steamvr/quest1_veil.h`): the stream's (`nv12_veil.frag`), one whose key colour is taken out
(`nv12_key.frag`) and a Quest game's (`app_copy.frag`), which had lost its veil too. Nothing changes in Monado. Its own colour factor (`q1d_stream`'s `post`) could not do it: that one is applied to the menu as well.
Monado composes in linear light, where the veil leaves `1 - alpha`. In the copy's sRGB values that is a line, `max(c * gain - off, c * least)`, to 0.6 of 255 up to an alpha of 0.7; one
multiplication alone left the dark tones 4 steps too light. An alpha that no eye has asked for in half a second is over.

**Measured** with the simulated stream, six pictures of Monado's a state, as means of 22 x 24 places: the light that is left behind the open menu, against the menu closed, in the middle place of them:

| | opened | opened again |
| --- | --- | --- |
| each eye cleared whole, as SteamVR asks (a test build) | 0.29 | 0.29 |
| in the copy | 0.29 | 0.28 |

With the menu closed the picture is the same in both. By turns at 104 Hz with the menu open, 1 s of the GPU traced three times in each of four turns: the copies take
1.59 to 1.66 ms of each 13.9 without it and 1.63 to 1.87 with it, Monado's warp 9.4 to 9.6 and 9.4 to 9.9, the stream 102 to 104 pictures a second in all. Beat Saber, its first menu under SteamVR's: 0.29 and 0.29 are left
with each eye cleared whole, 0.29 and 0.29 in the copy. Not looked at on the headset: a keyed picture (all three copies are checked on a PC's software driver, `test_key_shaders.c` and
`test_appcopy_gpu.c`). Nobody has worn it.

## 2026-12-26: a gamepad's vibration in both hands (#197)

The user, with the Touch controllers as the gamepad of a 2D stream (BALL x PIT): the left one alone vibrates. Steam's client gives a gamepad's
strong motor to the left controller and its weak one to the right (`/actions/virtualgamepad/out/haptic_left`, `haptic_right`); a game that uses the
strong one alone shakes one hand, when a real gamepad is one body that both hands hold. The client's `libopenvr_api.so` is ours already
(`quest1_streamovr.c`): it now gives both controllers the stronger of the two (`quest1_pad_rumble.h`). Tried with a stand-in for Valve's library, nothing
vibrating: both actions get each vibration, both get the stop, other actions go through. To be felt during a stream.

Worn the same day, the left one still vibrated alone: SDL's gamepad code asks for the C function table (`FnTable:IVRInput_010`), and only the C++
interface was hooked, so the journal never had "the gamepad's vibration goes to both controllers". Both are hooked now (`tests/test_stream_rumble.py`
runs the shim on a stand-in for each); not tried on the headset yet.

## 2026-12-26: the VA-API driver when its table of objects is full (read in the code)

`src/vaapi` holds 4096 objects at most. Past that, `vaCreateContext`, `vaCreateBuffer` and the others said success with an id that is none, and
what they had made was lost: for a context, with its decoder open. They now give it back and say so. A context also keeps a copy of its config:
an app may destroy the config first, which the API allows, and the decoder then read freed memory. `tests/test_vaapi.py` runs both; not tried on
a headset.

## 2026-12-27: black dots in the sky as the PC's picture comes in (issue #271)

Worn: "many small black squares in the picture" while a stream begins, and none after it. Photographs of Monado's output in a real start show them, small dark dots all over the bright sky of the PC's home for about 0.2 s; the owner recognised them there.

**Cause** [M, a test layer that writes down each draw's shader, count and tint]. SteamVR's own home fades out under the PC's picture: the tint of the sky, the floor and the stars goes from an alpha of 1.00 to 0 in half a second. The stars are 9096 small squares of the shader `distort_geom_fresnel_ps`, blended `one, one` for the colour **and for the alpha**.
At home the sky below them is opaque already. While it fades, the frame's buffer covers more where a star is than beside it, and it is composited over the stream (`stream * (1 - alpha) + colour`): the PC's picture is darkened there, and the star has no light left to put in its place.

**Fix.** While a stream runs that draw's pipeline is a twin that writes no alpha, as for the room view under a keyed stream (`src/vklayer-steamvr/quest1_twin.h`, `test_twin.c`). A star then only adds its light. At home, without a stream, it is drawn as ever.

Real starts of a stream over Wi-Fi, the headset on the table, the sky above the menu alone (1000x360 pixels of one eye), some ten pictures a second. Counted: spots of 1 to 16 pixels a fifth darker than what is around them; some 12 a picture are there without any fault, in a run's steady pictures [M].

| | dark spots in the pictures of the fade |
| --- | --- |
| before, two starts | 19, 69, 134, 143, 162; 155, 165 |
| with the twin, one start | 18 at most in any of its 167 pictures; in the middle of the fade the stars are light on the PC's sky |

Not seen worn yet.

**The same beside a game on the headset** (worn, 2026-12-29: "many small black artefacts" as the home fades back to Pistol Whip after a pause of the game). Its picture lies under the frame's buffer as the PC's does, and the twin was
only for a stream. It is drawn over any picture now (`qs_pictured`).

The first try was the shader `motes`, by its name: it is never drawn, and nothing changed.

**A gap in the network** (issue #187), in the same session: all UDP to and from the headset dropped for 5 s, then for 8 s, over Wi-Fi. The stream went on by itself both times, the same vrlink. So it is not the missing packets that end a stream when the headset joins its network again.
