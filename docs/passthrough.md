# Passthrough (camera view) on the Quest 1

## Pipeline
- `src/camtap/camtap.c` (LD_PRELOAD in Meta's `android-trackingservice`, drop-in
  `/run/systemd/system/android-trackingservice.service.d/camtap.conf`: `Environment=LD_PRELOAD=/data/local/tmp/libq1camtap.so`)
  copies the 4 tracking cameras (640x480 gray, 30 Hz) into `/dev/shm/quest1-cameras` (ring, see
  `src/steamvr-quest1/quest1_camera_ring.h`) only while a reader touches `/dev/shm/quest1-cameras.want` (<3 s old). Frames
  flow only while the panels' TE runs (headset worn).
- With camtap loaded, head and both controllers stay valid (~490 poses/s, trackingservice ~93 % CPU worn, no rise).
- The driver (`camera.cpp`) offers an `IVRCameraComponent` (cameras 0 and 2, stacked, rotated upright, 480x1280 RGBX).

## Route (b): head-locked overlay (taken out on 2026-12-29)
The room view (below) has long replaced it, and its program still ran on every headset, for nobody. What was learnt with it:

`src/camtap/camoverlay.cpp` (build: `build_overlay.sh` -> `/usr/local/bin/q1-camoverlay`; installed with
`device/holo-passthrough.sh install`, which also writes the persistent camtap drop-in, `q1-camoverlay.service` wanted by
`quest1-steamvr.service`, and `/usr/local/bin/q1-passthrough on|off|toggle`). A SteamVR overlay that follows the HMD, 1.6 m
wide at 1 m, cameras 0 and 2 side by side (not eye-aligned, no depth correction), shown while `/tmp/quest1-passthrough` exists.
- Frame upload: `SetOverlayRaw` does not work here (vrclient's memory blocks are never released: "201 blocks already
  outstanding", frozen after ~200 frames, fd leak). The overlay writes a TGA to `/dev/shm` and calls `SetOverlayFromFile`
  (8 Hz default, `PT_HZ`; fds stable, no timeouts at 6 Hz; 15 Hz made the compositor time out). A Vulkan `SetOverlayTexture` was
  not tried (needs external-memory fd export on the Adreno blob).
- **SteamVR 2.19.3 keeps each picture given by file or as raw memory** (2026-12-29, issue #280): 40 of 256x128 left 9 MB in vrcompositor, by
  `SetOverlayFromFile` or `SetOverlayRaw`, with `ClearOverlayTexture` before each, on two overlays by turns, and after the overlays were
  destroyed. Counted in our Vulkan layer: 87 images made, none destroyed; without our `texhold` it is the same, so it is SteamVR's [M]. What
  changes all the time therefore goes through one Vulkan image (`src/q1desktop/q1gfx.h`), which it gives back. The performance overlay did not:
  its small picture, twice a second, was 0.5 MB a second (56 to 152 buffers in 20 s). Now 116 of them and 323 MB, the same for 28 s on end.
  What it takes for itself while shown is 22 MB, its graphics driver, given back as it is switched off.
- The overlay connects as a Background app after vrserver and vrcompositor run: an Overlay-type connection starts vrserver and
  the dashboard inside the service's cgroup (stopping the unit would kill them).

## Route (a), SteamVR's own camera path: findings
- `AcquireVideoStreamingService` is answered by **vrcompositor** (CTrackedCamera), not vrserver. It needs
  1. the "camera enabled" byte of the shared state `VR_CameraPassthroughState` (25088-byte `/dev/shm/u<uid>-Shm_*` file, byte 24):
     nothing in vrserver sets it for a non-Frame HMD (the Frame driver does);
  2. the block queues `/xrservice/roomview3d/meshData` and `/meshLayout` (the Frame's depth-mesh producer).
- `camera.cpp` now does both from the HMD's Activate (`CompositorGate`): maps the state file and sets byte 24, creates the queues
  with `IVRBlockQueue_004` (vrserver has no `_005`; asking for an unknown version crashes; Create needs header size >= 16; called
  through the vtable by hand because the compiler turns calls on an abstract class into `__cxa_pure_virtual`).
  Result: Acquire returns OK ("Depth mesh block queues connection successful").
- Still missing: nothing sends the `TrackedCamera_Enable` message (id 430) to vrserver, so the driver's component is never called
  and the client's frame buffers (`VR_TrackedCameraStream_<n>`) never exist (`GetVideoStreamFrameBuffer` -> InvalidHandle).
  The compositor's roomview probably sends it, but we found no trigger (`vrcmd --compositorcmd set_camera_roomview_*` has no
  handler). Unknowns: the depth-mesh block format, and whether the compositor can import the camera frame texture here.
- Test client: `src/camtap/trackedcam_test` (`PT_ROOMVIEW=1` toggles `camera.roomView`).

## Route (a), further static findings (2026-11-02)
- No public client and no SteamVR UI code sends `TrackedCamera_Enable` (msg 430, vrserver handler registered at 0xd9788). The dashboard
  JS only has `StartCameraTest/GetCameraTestFrame/SetCameraCompatibilityMode`; `AcquireVideoStreamingService` only talks to
  vrcompositor (flag byte, returns a handle) and then queries frame bounds (3 msgs).
- vrcompositor decides roomview per frame (0x15fcc0): settings snapshot byte +830 vs running state +837. Inputs: camera.enableCamera,
  camera.roomView (>0; >1 = 3D needs HMD prop 2079), chaperone "force roomview" (prop 2500), the ToggleRoomView action.
  The compositor mailbox has no handler for set_camera_roomview_*.
- The Steam Frame path is IVRCameraPassthroughInternal_001 + `VR_CameraPassthroughState` (25088 bytes, two per-camera-type blocks at
  +0x14 and +0x20e8, 0x1040-byte records): a provider writes camera frame dma-bufs and a spline distortion texture there; the
  compositor imports them (CompositorImportDmaBuf). That provider (Frame driver) is not on this device.
- Next: live gdb session (vrserver 0x119bf8, 0x118780; vrcompositor 0x15f9e0, 0x15fcc0) while triggering roomview, to see whether
  the legacy IVRCameraComponent path is ever used.

## Route (a) design: act as the Frame's camera provider (phase 1, offline reverse engineering, not built)
SteamVR 2.17's roomview/passthrough has no use for IVRCameraComponent. vrcompositor (CTrackedCamera) is a *consumer* of
`VR_CameraPassthroughState`; the Steam Frame's driver (not shipped here) is the *provider*, through
`IVRCameraPassthroughInternal_001` (vrserver hands it to drivers from its internal-interface list at 0x29832c; a driver also has
`IVRIPCResourceManagerClient_003`, in `openvr_driver.h`, with `ImportDmabuf`, `NewSharedVulkanImage`, `RefResource`, ...).
The gate hack (`QUEST1_CAMERA_GATE`, byte 24 + block queues) only made the compositor start roomview with no frames: its watchdog
aborted it repeatedly. It is now OFF by default.

### State layout (25088 = 0x6200 bytes; offsets from vrclient `CVRCameraPassthroughInternal` and vrcompositor 0x15f310/0x15f048)
- Two camera-type blocks (0x20d4 bytes) at +0x14 and +0x20e8. In a block (b = block start):
  - b+0: u32 generation/camera-set id (compositor resets its per-set state when it changes); b+4: u8 "type enabled" (abs 24 / 8428);
    b+5: u8; b+8: u32 record count N (<= 16 per camera); b+64: u8 "ready" (abs 0x54 / 0x2128).
  - b+0x30..: pose/timestamp data the compositor copies each frame (double at abs 0x41bc, 0x30 bytes at abs 0x41c4).
  - Pool of shared handles (u64 each) imported once at start (vt[296] of the compositor's texture manager, kinds 1 = frame images,
    2 = the two spline-distortion images, count up to 0x300 bytes): the provider registers its dma-buf images up front.
  - Records, camera c (0..1 within the block), index k: at b + c*0x1040 + k*0x104 + 0x44: `{u32 state; u8 desc[248]; u64 sharedHandle}`
    (260 bytes). state: 0 free, 1 = frame ready (provider), 2 = taken by the compositor, which frees older records back to 0.
    desc (248 bytes, memcpy'd by the compositor; written by `SetRecordDescriptor`, vrclient 0x1a4f30): three HmdMatrix34_t (poses /
    camera-to-head) plus floats (quaternion at +32..+44, flags at +224) and timestamps: exact field map still to do (live gdb or the
    Frame's descriptor from a dump).
- Provider API (vtable of CVRCameraPassthroughInternal, vrclient 0x60cc90): ImportFrame(rec, bool*, DmabufAttributes_t*) (0x1a4808:
  `ImportDmabuf` + `RefResource`, handle stored at rec+252), ReleaseFrame (0x1a4900: `UnrefResource`, clears the record),
  MarkRecord(type, cam, k) (0x1a4df8: sets state 1 and clears other pending ones), SetRecordDescriptor (0x1a4f30), GetRecordStates
  (0x1a4cd0), GetEnabled (0x1a4a78), Get/SetParams (0x1a49d8, 0x1a4bf8), GetCameraInfo (0x1a44b0).

### Who writes what
Provider (our driver, on the camtap ring at 30 Hz): once, pick DRM format + modifier (`GetDmabufFormats/Modifiers`), import N frame
images + 2 spline images, fill the handle pool, set block enabled/ready, then per frame: write pixels (gray -> RGBA, rectified or not),
write desc (head pose at capture, camera calibration, exposure), `MarkRecord`. The compositor does the rest (roomview shader,
depth-less projection, stencil, `camera.roomView`/`roomViewStyle` settings, ToggleRoomView action, chaperone auto-on, the
`m_bRoomViewStreaming` UI state). roomview is switched on by `camera.enableCamera` + `camera.roomView` > 0 (settings snapshot byte
vrcompositor+830 vs running +837) and the HMD props 2079 (depth projection), 2105 and 2122 (camera settings model, Frame = 1).
Spline distortion texture: a small float image (2 of them, one per camera type) sampled by the roomview shader; format not yet known
(read 0x15f048/0x15ec20 render setup, resource kind 2).

### dma-buf source
camtap (bionic, in trackingservice) already holds the frame; the driver maps the ring. The dma-buf must come from a heap the Adreno
stack can import: ION (`/dev/ion`, kernel 4.4, system/cma heap) or the gralloc HAL used for AHB swapchains (the Monado direct-scanout
path allocates them). The driver writes the pixels with the CPU (mmap) and imports the fd with `ImportDmabuf`.

### Risks
1. vrcompositor's `ImportDmabuf` needs `VK_EXT_external_memory_dma_buf` (+ modifiers) on the Adreno 540 blob: not available natively;
   the compat layer (libVkLayer_quest1_steamvr_compat) emulates external memory with AHB, so dma-buf import has to be added there.
   This is the main unknown.
2. Descriptor layout and spline texture format are not fully known; wrong values give a garbled view, not a crash, but the
   compositor watchdog aborted when roomview waited without frames, so a half-working provider must not leave it enabled.
3. The gate/roomview must stay off by default; the provider should only enable the type blocks while frames flow.
4. IVRCameraPassthroughInternal_001 may be refused to a non-Frame driver (the IVRBlockQueue lookup refused unknown versions).
5. Not eye-aligned (tracking cameras sit below/besides the eyes) and mono-per-camera: the shader assumes the Frame's geometry.

### Effort
Static map is about 70 % done. Remaining: descriptor/spline details (0.5 day, live gdb), driver provider + ION/gralloc dma-buf
(1 day), layer dma-buf import (1 to 2 days, the risk). About 3 days, with a real chance that vrcompositor's import path needs a
different approach (e.g. a shared AHB image via NewSharedVulkanImage + mappable).

## Route (a): feasibility results and the provider (2026-11-02, evening)
Tested live with `src/camtap/ptres_test.cpp` (read-only client, `build_probe.sh`; needs `PT_OVERLAY=1`: a Background client has no
compositor connection and every allocation fails):
- `IVRCameraPassthroughInternal_001` and `IVRIPCResourceManagerClient_003` are obtainable by a plain Overlay-type client: the provider
  does not have to be driver code.
- `GetDmabufFormats` returns false (no `VK_EXT_external_memory_dma_buf` on the blob): dma-buf import is dead, as expected.
- `NewSharedVulkanImage` (non-mappable, with or without renderable) and `NewSharedVulkanBuffer` work. `RefResource` +
  `ReceiveSharedFd` returns an fd whose target is `anon_inode:dmabuf`, and `mmap(RW)` of w*h*4 bytes works: the blob's opaque fd is a
  real dma-buf, so a provider can write pixels with the CPU. `mappable = true` returns true but a null handle (do not use).
  Still unknown: the memory layout (optimal tiling on the A540). If tiled, upload through a small Vulkan copy instead.
- Layout completed (vrcompositor 0x15f048): per block, spline handles at b+0x20c4 + 8*camera, frame handles at record+0xfc (record
  = {u32 state, desc[248], u64 handle}), 16 records per camera, 2 cameras per block, block 1 is used while roomview runs.
- `src/camtap/ptprovider.cpp` (built by `build_probe.sh`): the provider. Allocates N shared images per camera, publishes the pool,
  writes frames from the camtap ring (or `PT_PATTERN=1` synthetic gradient), fills a guessed descriptor, flips record states, enables
  the block byte only while frames flow and clears it on exit/stall. Not run yet (user was testing): first live run must use
  `PT_PATTERN=1 PT_DUMP=1` and watch `vrcompositor.txt` for "Failed to import the shared camera frame texture".
- Unknowns to settle live: image layout/format the compositor expects, the descriptor fields, the spline texture format, whether the
  state mutex must be taken, and which of the two blocks roomview reads.

## Roomview trigger and mesh (2026-11-02, late)
- Trigger: vrcompositor arms roomview only when the HMD reports `Prop_HasCamera_Bool` (the driver's `/etc/quest1-camera` = `props`
  sets HasCamera/AllowCameraToggle/NumCameras and creates the empty mesh queues; no camera component) and `camera.enableCamera` +
  `camera.roomView` are set; changing `camera.roomView` from a client (false then true, see `trackedcam_test` `PT_ROOMVIEW=1`) starts
  it. With `ptprovider` running the compositor then logs "Depth mesh block queues connection successful" and "Late initialization
  successful", takes and frees the provider's records (no import error), but draws nothing yet.
- Why nothing is drawn: the compositor builds the roomview geometry from the depth mesh and waits for it. It reads, through
  property containers on the block-queue headers, `/meshLayout/layoutId`, `/meshLayout/vertexCount`, `/meshLayout/indexCount`
  (queue `/xrservice/roomview3d/meshLayout`) and `/meshData/meshId`, `/meshData/layoutId`, `/meshData/meshIsUpToDate`
  (queue `.../meshData`), then calls its geometry builder (vrcompositor 0x15e300: vertex count x float3, index count x u32).
  So the driver (the only place that may write the server-only block queues) must publish a mesh: layout block once, data block
  with vertices (a plane or dome in head space) and indices, then set the header properties (IVRProperties on the block's header
  container). Block data layout and property types to confirm live.
- Forcing it in a gdb session (`$x27 = 1` at vrcompositor 0x9ee6c) is no longer needed.

## Roomview 3D mode and the mesh reads (2026-11-02, night)
- vrcompositor draws the roomview geometry only in the 3D mode: `camera.roomView = 2` AND HMD prop 2079
  (`Prop_SupportsRoomViewDepthProjection_Bool`); the driver's `props` mode now sets 2079 and 2500
  (`Prop_Hmd_ForceRoomViewOutsideChaperone_Bool`, `QUEST1_CAMERA_FORCE=0` to skip; it did not trigger roomview by itself without a
  playspace). A client toggles it with `trackedcam_test` `PT_ROOMVIEW=2` (SetInt32 0 then 2). Result with `ptprovider` running:
  "Depth mesh block queues connection successful", "Late initialization successful", records consumed.
- The mesh reads (vrcompositor 0x15fe98 and 0x160130) go through the block-queue interface object (vtable slot 0, queue handle in x1)
  with a std::string key per property ("/meshLayout/layoutId" ...): the header "properties" are block-queue header fields, not
  device properties. The key/value encoding still has to be read from vrserver's implementation (CVRBlockQueue_004 thunks at
  vrserver 0x77ec8.., manager vtable at 0x25d208..) to know what the driver must write.
- Without a mesh the roomview draws nothing. Next: read the manager's header-property write API, publish layout + data blocks
  (flat quad), verify with a synthetic pattern.

## Depth mesh protocol and the "show" params (2026-11-03)
Reversed from vrcompositor 0x15fcc0 (per-frame roomview update), 0x15e300 (geometry build) and vrclient CVRCameraPassthroughInternal.
- Block queue header "properties" are IVRPaths_001 values (`ReadPathBatch/WritePathBatch/StringToHandle/HandleToString`, vtable slots
  0..3; a driver gets it with `GetGenericInterface("IVRPaths_001")`; PathWrite_t/PathRead_t as in openvr_capi.h, the driver SDK header
  lacks them). Root = the queue handle (queue-wide) or the handle of an acquired block (per block), the key is a path string.
- Layout queue `/xrservice/roomview3d/meshLayout`, one block: buffer = `indexCount` 32-bit words (the compositor swaps the 2nd/3rd
  word of each triple), but drawn as `indexCount` **16-bit** indices: see "The 3D roomview works" below; block props `/meshLayout/layoutId` (u64, tag 3), `/meshLayout/vertexCount` (i32, tag 2),
  `/meshLayout/indexCount` (i32). The compositor rebuilds its GPU buffers only when layoutId changes.
- Data queue `/xrservice/roomview3d/meshData`: buffer = `vertexCount` x float3 vertices; block props `/meshData/meshId` (u64, must
  change for the compositor to re-read), `/meshData/layoutId` (u64, must equal the layout's), `/meshData/elementCount` (i32 = 3 x
  vertexCount), `/meshData/rawFromMeshPose` (HmdMatrix34_t, tag 20), `/meshData/posePredictionBaseTime` (double, tag 7);
  queue-wide (root = the queue handle) `/meshData/meshIsUpToDate` (bool, tag 4, must be 1).
- Write sequence in the driver (`camera.cpp` `CompositorGate::PublishMesh`, props mode): AcquireWriteOnlyBlock (IVRBlockQueue vtable
  slot 3), WritePathBatch per key on the block handle, ReleaseWriteOnlyBlock (slot 4); queues created with header size 1024. Every write
  returns no error. The mesh is a static 3 m sphere (inside view, `QUEST1_CAMERA_MESH_RADIUS`) for now.
- The "params" of IVRCameraPassthroughInternal (GetParams/SetParams) are 5 bytes at state+2 of the shared state. The compositor shows
  the roomview only while `state[2]` != 0 (GetParams(nullptr), checked each frame at vrcompositor 0x9ee6c: this is the "w27" that used
  to be forced in gdb) and reads `state[4]` into its snapshot byte +830 (compared with the running state +837). The Frame driver sets
  them; `ptprovider` now sets both while frames flow (`SetShow`). Also: a client has to hold `AcquireVideoStreamingService`
  (`trackedcam_test` with `PT_ROOMVIEW=2 PT_HOLD=<s>`) for the compositor to keep the depth mesh queues connected, and the provider must
  have been enabled for ~15 s before that (otherwise "Failed to start RoomView since there's no camera enabled").
- Layer snapshots taken before the params were set showed only SteamVR's default orange background (the mesh was not read:
  vrcompositor 0x15fdd4, the read section, needs byte +835 which needs state[2]). Drawing with the params set: see todo.
- `ptprovider` `PT_PATTERN=2` draws a 32 px checkerboard (corner marked) to check the shared image memory layout; `PT_PATTERN=1` the gradient.
- More gates found (2026-11-03 pm): per frame the compositor (0x9ee6c..0x9ee8c) needs byte +3421 of its frame state, copied from the 8th
  argument of 0x63920, = `camera.forceSceneAlphaBlending` or app flag bit 19; with the setting true it still read 0 here. Forcing it in
  gdb (`$x27 = 1` at 0x9ee6c) made the compositor build and upload the sphere (1225 vertices, 6912 indices) but a layer snapshot with the
  pattern provider still showed only SteamVR's default scene: the draw has further conditions not found yet (candidates: roomViewStyle,
  stencil/chaperone bounds, byte +833/+864 in 0x15fcc0). `trackedcam_test` has `PT_BLEND=1` to set the setting.

## Switching the roomview on: the system layer mailbox (2026-11-03, evening)
- vrcompositor's system layer (CSystemLayer::RegisterMailboxHandlers) listens on the mailbox `vrcompositor_systemlayer` for JSON
  messages `{"type": ..., ...}`: `set_camera_roomview_enabled`, `set_camera_roomview_enabled_forsceneapps`,
  `toggle_camera_roomview_forsceneapps`, the playspace commands (`set_playspace_mode`, `commit_playspace_bounds_drawing`, ...),
  `set_scene_alpha_target`, `fade_to_color`... SteamVR's web UI sends them through vrserver's web socket (127.0.0.1:27062,
  "mailbox_send <target> <json>"), which answers 401 without its token; a native client uses vrclient's `IVRMailbox_001`
  (RegisterMailbox, UndoRegisterMailbox, SendMessage, ReadMessage): `src/camtap/vrmailbox`.
- The draw gate (vrcompositor 0x9ee5c..0x9ee8c, byte +835 = b1581 && w27): w27 = show (state[2], from the provider) && either
  - scene alpha (+3421, from `camera.forceSceneAlphaBlending` or the app's alpha-blend flag), only while a scene app submits
    frames (an app that only calls WaitGetPoses does not count: `src/camtap/vrscene_idle`); or
  - system layer byte +1580, copied each frame from the shared byte 2889 while camera.enableCamera && camera.roomView > 0
    (byte this+0x1572). With no playspace set up (construction mode, shared float +636 > 0), 1580 follows
    `camera.enableConstructRoomView`, which `set_camera_roomview_enabled` sets (and saves): the boundary-drawing passthrough.
    Otherwise `..._forsceneapps` stores the roomview state in 2889.
- With the props driver, ptprovider (pattern), `trackedcam_test PT_ROOMVIEW=2 PT_HOLD=` and `set_camera_roomview_enabled`, the
  compositor logs "Augmented passthrough geometry updated" and reaches the "Cam: Room View" draw (0x161ec4), then crashes: the
  roomview pipeline failed to build on the Adreno blob (vkCreateGraphicsPipelines -13 in the compat layer's log) and
  0x2bdcb4 calls vkCmdBindPipeline with a null pipeline. Next: dump its two modules (`/etc/quest1-spirv-dump`, compat layer)
  and make the blob accept them.
- `camera.enableConstructRoomView` stays saved: until the pipeline works it crash-loops vrcompositor at every start. Undo the
  test settings with `/root/pt-undo.sh` (stops SteamVR, removes `/etc/quest1-camera`, drops enableConstructRoomView and
  forceSceneAlphaBlending, roomView 0, starts SteamVR).

## The roomview pipeline on the Adreno 540 (2026-11-03, night)
- vrcompositor's roomview vertex shader samples image 11 + sampler 27 (a screen-space warp, `_m12 == 1`) and image 10 + sampler 26
  (the spline distortion, `_m7 == 2`), but its pipeline layout has no 11/27 and gives 25/26 to the fragment stage only. The blob
  refuses the pipeline (-13), vrcompositor binds VK_NULL_HANDLE and crashes in vkCmdBindPipeline (vrcompositor 0x2bdcb4).
- The compat layer now records set and pipeline layouts and module code; a refused graphics pipeline is logged in detail and retried
  with its modules rewritten: image/sampler variables the layout lacks for that stage are removed and their sample/fetch/query
  results become OpConstantNull (`null_missing_descriptors`). Checked offline with `src/vklayer-steamvr/pipetest`
  (`PT_VRC_LAYOUT=1` reproduces vrcompositor's layout; `QUEST1_VKSHIM_LAYER` picks a test build of the layer).
- Live: 4 roomview pipelines retried and built, no crash, and the roomview replaces SteamVR's environment (green: the shader reads
  the camera image as YUV, G = Y, B = Cb, R = Cr, minus 0.5019 on chroma; black outside the camera's bounds).
- Next: frames as YUV (gray -> R = B = 128), real camera frames, then the record descriptor fields the vertex shader's uniforms
  come from (`_m3` world-to-camera, `_m4` focal/centre, `_m5` fisheye coefficients with `_m7` = 1, `_m15/_m16` bounds), and
  whether the 2D mode (roomView 1) draws without the depth mesh.

## It draws: SteamVR's own camera view with the real cameras (2026-11-03, late)
What the provider (`ptprovider`) must give vrcompositor's roomview, found step by step with layer snapshots and gdb dumps of the
roomview uniforms (they live at camera state + 192, 528 bytes; written per frame at vrcompositor 0x161b00..0x161cf8):
- Frame images: RGBA8 holding Y'CbCr (R = Cr, G = Y, B = Cb, chroma centred on 0.5019), written by the CPU. The Adreno blob
  compresses optimal RGBA8 images (UBWC), so raw bytes came out as blocks of colour: ptprovider marks its images with an unused
  usage bit (input attachment, via NewSharedVulkanImage's extra usage flags) and the compat layer creates those linear (row pitch
  2560, logged as "CPU-written image").
- Block header +12/+16: image width and height (u32): the shader divides the projected pixel by them (`_m6`).
- Record descriptor: +16..+28 fx, fy, cx, cy in pixels; +32..+44 Kannala-Brandt k1..k4 (all zero = pinhole); +224 spline flag
  (0: fisheye only); +204..+216 the valid image area in texture coordinates (u0, v0, u1, v1; zero = everything black); +48 the
  camera pose as a 3x4 matrix with OpenCV camera axes, inverted by vrcompositor into `_m3`. Meta's DeviceFromCamera
  (camera_calibration_v2.json, Fisheye62: the first four radial coefficients are used) is in the OpenVR head frame (x right,
  y up, -z forward) and is what works.
- `camera.roomView = 1` (2D) draws the full view correctly with no depth mesh. The 3D mode (2): see the next section.
- Switching it on: props driver mode, ptprovider, a client holding AcquireVideoStreamingService, `set_camera_roomview_enabled`
  on the system layer mailbox. Test scripts: `src/camtap/roomview-test/` (pt-live.sh: ROOMVIEW=1|2, PATTERN=0 real cameras,
  KEEP=1 leaves it on; pt-undo.sh restores the default settings).

## The 3D roomview works (2026-11-03, night)
SteamVR's dashboard offers "Room View: On" = the 3D mode for this HMD (it declares SupportsInHMDRoomSetup like the Frame; the
options are [Off, On = 3D], or [Off, 2D, 3D] / [Off, On = 2D] on other HMDs), and its eye button (dashboard right section) shows
while `camera.enableCamera` and `camera.roomView` > 0. So the 3D mode is the one to make work. What it needed:
- **Mesh publish race**: the compositor drops a data block whose layoutId differs from the layout it has read so far, and it may read
  the data queue first: the driver publishes both blocks every second (`CompositorGate::Run`).
- **16-bit indices**: vrcompositor 0x15e300 allocates and uploads `indexCount` 32-bit words (swapping the 2nd and 3rd word of each
  triple, its winding flip), but the draw binds them as 16-bit indices (`indexCount` of them). With u32 indices every other index read
  as 0: triangle fans to vertex 0 (vertical streaks, half the view black, a plain quad drew nothing). The driver packs the indices in
  pairs and swaps the words of each triple beforehand, so at most 65536 vertices.
- **Culling**: triangles must face the head; the other winding is culled.
- **Mesh frame**: the vertices go to the GPU as they are; in the vertex shader `p = _m0 * v` with `_m0` identity (rawFromMeshPose
  identity, posePredictionBaseTime 0), `gl_Position = _m2 * _m1 * p` (`_m1` head -> eye), and the camera projection
  `c = _m3 * p`, `_m3` = the record's +48 inverted, times a matrix from the head pose (identity while the head is still: the
  6DoF correction between capture and display). So for now the mesh is in head space: a 3 m sphere around the head.
  Checked with a test pose: `_m0` is exactly `rawFromMeshPose` (whether posePredictionBaseTime is 0 or the current monotonic
  time in seconds), and the head's tracking pose (raw y = 1.65) appears in no uniform: `_m1` is head -> eye times a tiny
  rotation (a head-motion delta, presumably between the mesh's time and the display's). So "raw" here behaves as the head
  frame at the mesh's time; to be confirmed with the headset moving before building a floor plane / tracking-space mesh.
- **One camera per eye**: vrcompositor 0x160a80 picks, per eye, the camera whose pose is nearest to the eye. It reads the poses from
  the records' **+96** (mapped with marked matrices: +48 of record 0/1 -> its inverses at camera state +0x410/+0x450, +96 -> +0x83c/
  +0x86c) and the eye from `head -> eye`, so +96 = DeviceFromCamera in the head frame. It also needs params byte 1 (`state[3]`,
  snapshot +829): otherwise both eyes take eye 0's camera. ptprovider now sets both; gdb shows camera 0 for the left eye, 1 for the
  right. +144 is presumably the head pose at capture (ptprovider gives it the raw head pose).
- **Above the cameras' view**: the fragment shader draws black where u is outside the record's bounds (+204..+216) and clamps
  the uv to them; with bounds of +-100 the sampler's clamp to edge stretches the image's edge instead, as Meta's passthrough
  does (Meta's comes from its depth mesh extrapolating past the stereo area).
- **Brightness**: the shader decodes Y' as full-range BT.601 then sRGB; the OV7251 values are linear, so ptprovider encodes them
  with the sRGB curve (they were shown about as L^2.2: too dark). The `_m9` tint 0.7 is vrcompositor's own fade (0x121604:
  0.7 under a condition, likely while the dashboard is open, as on the Frame), not a setting.
- Test scripts on the headset: `pt-live.sh` (KEEP=1 PATTERN=0 ROOMVIEW=2), `pt-state.py` (prints/sets the shared state's bytes).

- **Eye button**: the dashboard shows/enables it from `VRHTML.VROverlayInternal.HasCameraRoomViewCapability()`, which
  returns a byte of the compositor's shared state (vrclient 0x21bad8: +0x40000+2899) that vrcompositor fills from the HMD's
  `Prop_Hmd_SupportsRoomViewDirect_Bool` (2105, 0x124da8); the props driver now sets it. The bar button also needs
  `camera.enableCamera` and `camera.roomView` > 0 (RoomViewStore.showRoomViewButton).
- **Shaking**: the record's +144 must be the head pose at the frame's capture (vrcompositor reprojects from it to the display
  pose: the tiny rotation in `_m1`). The frames arrive 25-35 ms after mid-exposure; ptprovider gave the pose at write time.
  SteamVR's HMD pose is no help: driver_quest1 hands SteamVR poses already predicted to the display time, without
  velocities, so a negative prediction changes nothing. driver_quest1 now asks Monado (xrLocateSpace) for the head pose
  at each frame set's capture time and publishes it in `/dev/shm/quest1-capture-poses` (quest1_camera_ring.h,
  `q1cam_poses`); ptprovider wakes on the ring's futex and uses it.
- Record +8 (capture time) is CLOCK_MONOTONIC seconds, the compositor's clock. The block's +0x41bc (double) / +0x41c4 (3x4)
  are a "motion backout" pose applied to frames captured before that time (camera state +1168/+0x498; unused here, NaN).
- **Scale**: everything looks smaller than reality (user, 2026-11-03): the bottom cameras are ~11 cm apart, the eyes ~6.5 cm,
  and with a fixed-depth mesh the disparity is too large in front of it (hyperstereo: a "dollhouse" world). Meta has no zoom
  setting; its per-frame stereo depth mesh puts every point at its true depth, and each eye's view is synthesised from it.

- **Jumps for one frame**: some frames went out with the predicted pose because the capture pose was missing: the driver
  and ptprovider only looked at the newest ring slot, and a controller-exposure frame set often follows a headset one
  closely. Both now walk every new slot; ptprovider waits up to 15 ms for the pose and drops a frame without it.
- **Jumps back in time under load** (user, 2026-11-03: "as soon as the CPU is a bit busy"): a 1 kHz watch of the records
  (`/root/recmon.py`) saw vrcompositor take a frame older than the one it showed before 336 times in a minute, up to 1.7 s
  older: ptprovider only wrote into free records and left older ready ones around, and the compositor takes any ready
  record. Now at most one record per camera is ready, the newest; the previous one is freed when a new frame is ready
  (a CAS, so one it took meanwhile stays). While nothing is taken for 1 s (roomview hidden) the ready frame is only
  replaced twice a second.
- **Tint slider**: vrcompositor applies `camera.monochromeTintHue` (HSV hue, 0.7, 1 at 0x122de0) only when the HMD's
  Int32 property 1059 (`Prop_Reserved_1059`, read at 0x121294) is 2; otherwise its plain 0.7 grey. The props driver sets it.
- **One eye lower than the other** (user: the left one): the shader's fisheye model is Kannala-Brandt with four terms and
  ptprovider passed Fisheye62's first four of six: 16 px off at 60 deg from the axis on camera 0 (82 px at 70 deg), 5 px
  on camera 2, and the cameras look 40 deg down, so the view ahead and above sits there. ptprovider now fits the four
  terms to the full model (under 0.4 px).
- **Dashboard camera settings like the Frame's**: `Hmd_CameraSettingsModel_Int32` (2122) = 1 (SteamFrame) drops the
  Edge A/B room view styles; prop 1062 (vrwebhelper's bRoomViewMonochrome, unnamed in the SDK) shows the tint slider
  (`camera.monochromeTintHue`, read by vrcompositor 0x115810).

### How Meta's OS does it (MrServiceMonterey / libmrservice.so, libmrengine.so, mrsystemservice)
- The bottom camera pair (0 and 2), one per eye; a stereo depth mesh computed per frame (libmrengine "PassthroughMesh",
  `position = vec3(bearing.xy, sqrt(1 - |b|^2)) / invDepth`), drawn with `viewProj * model(capture pose)`: 6DoF reprojection from
  the capture pose. Texture coordinates per vertex through a precomputed distortion-delta texture.
- Where the stereo is not valid (top middle) the mesh is extrapolated (favor_foreground, temporal fg/bg filtering): the stretch.
- Brightness: frames arrive gamma-encoded and the shader undoes it (pow 1.4 after the grayscale gamma): about linear light out, no
  extra brightness or contrast stage. Exposure is the tracking's (shared histogram auto exposure), no separate passthrough exposure.
- The pieces (read on the headset, 2026-11-06): `/system/bin/mrsystemservice` (init: `class late_start`, user system, group
  camera, cpuset `mrsystem` = CPU 4) takes the camera framesets from the sensors HAL's camera stream service (the HAL our
  tracking already runs), copies them into AHardwareBuffers and drives `/system/lib64/libmrengine.so` through a small C ABI:
  `MrEngine_start`, `MrEngine_setAHardwareBuffers`, `MrEngine_onFramesetBegin/End`, `MrEngine_setGammaCoefficients`,
  `MrEngine_powerState`, `capabilityRegistryCreate`. libmrengine needs only liblog, libdl, libandroid, libm and libc; inside,
  "BoltDepth" (a stereo/motion-vector depth pipeline, `/dev/ion`) builds the PassthroughMesh, which the Java app
  MrServiceMonterey (libmrservice) draws; the mesh leaves through a capability registry and shared memory
  (`ASharedMemory_create`, "DepthRuntimeIpcClient").
- Plan for depth like Meta (the Frame's roomview takes a depth mesh in its block queues, `/xrservice/roomview3d/meshData`):
  run mrsystemservice from the user's own system partition like trackingservice (nothing of Meta's in the repo), read the
  PassthroughMesh it publishes, and feed it to vrcompositor instead of ptprovider's fixed sphere. First: what it needs to
  start (binder services, gatekeeper, cameramuxmodemonitor), then the capability registry's IPC to get the mesh out.
- How a client drives it (strings of libmrengine/mrsystemservice, 2026-11-06): `initGraphicBuffers` and the frame callbacks
  only run inside mrsystemservice (it streams the cameras into MrEngine itself). Clients talk to the engine's RuntimeIPC
  server `MrSystemServiceIPCServer` (Meta's RuntimeIPC, the protocol of the RuntimeIpcBroker we already run for
  trackingservice's anchors). RPCs: `MrPassthroughPowerMode` (bool), `PassthroughMode` (`None`, `ImagesAndMesh`...),
  `IsMrCapabilitySupported`, `ChangeMrCapabilityStatus`/`Fidelity`, `MrGetGatekeeperValue`, a `MrSharedMemoryResponse`
  (the outputs' shared memory) and `getCapabilityOutputBuffer` (depthservice); also the guardian's playspace scan
  (`MrGuardianData`, `MrGuardianStatus`). Meta's own client is MrServiceMonterey's `libmrservice.so` (an OpenXR app,
  `libopenxr_loader.so` in its APK, that draws the passthrough layer). Started from the shell like trackingservice
  (`mrsystemservice`, uid 1000, cpuset CPU 4) it registers `MrSystemService` (ovrstub had a stand-in) and waits for a client.
  Next: the RuntimeIPC wire format (from the broker and a client library), power it on, read the mesh.
- RuntimeIPC, as found on 2026-11-06 (a test client on the headset):
  - Client side: `/system/lib64/libripcclient.oculus.so`, a plain C API (`ipc_Initialize`, `ipc_ConnectToServer`,
    `ipc_CallServerRPC`/`2`, `ipc_PollClientEvent`, `ipc_GetServerState*`), usable from a small bionic program run
    like q1trackd, with a binder thread pool (`ABinderProcess_startThreadPool`). The broker (`RuntimeIpcBroker`) is a
    binder service; once connected, RPCs go over pipes, and shared memory (ashmem) is handed out through binder.
  - `ipc_ConnectToServer("native_process.system", "/system/bin/mrsystemservice", "MrSystemServiceIPCServer")` connects
    (a wrong tuple blocks 10 s and fails). The server stops a client's capabilities when it disconnects.
  - Request: `u16 version (2) | u32 rpc hash | u8 flags | arguments`, little endian; on the pipe an 8-byte length
    first. Hash V1 = djb2 of the RPC name, V2 = a second hash per name (read from the server). Response:
    `u16 2 | u32 0xf8e376d1 | u32 status (1 handled, 0 unknown) | payload`. A request too short for its arguments
    gets no answer at all.
  - Blockers: mrsystemservice reads its killswitches from the binder `GatekeeperService` (ovrstub answers false):
    `oculus_mr_capability_passthrough` must be true for the passthrough capability to exist. That capability then
    connects to a second RuntimeIPC server, `com.oculus.systemdriver:com.oculus.vrruntimeservice`
    (RuntimeServiceServer), looked up through a `runtimeipchelper` binder service we don't have (not fatal).
  - Left: the `PassthroughMode` / `ChangeMrCapabilityStatus` argument layouts, and how the mesh's shared memory is
    handed to the client.
- The shake/tilt of our roomview (user, 2026-11-05/06; "only the camera, the panels are steady"), what it is not: the kernel
  and initramfs (same on the pre-memory-work image #7), the KGSL lazy rings, the capture poses (each frame has its pose; image
  motion and pose motion line up within 4 ms, r = 0.87), the record order (the compositor takes the newest frames, 29 ms old,
  never an older one), the cameras' extrinsics (camera 0's image motion axes match DeviceFromCamera within a few degrees), the
  head being off the sphere's centre (0.02 m). A 50 m sphere instead of 3 m only lessened it slightly. Left: how vrcompositor
  reprojects our fixed head-space mesh; replaced by a real per-frame depth mesh (above) rather than tuned.
- Next for us: a depth mesh (at least a floor plane + a far sphere in tracking space, then stereo depth like Meta), so near objects
  line up; ptprovider as a service; the roomview following the dashboard switch instead of being forced on.

## The shake: how vrcompositor uses the capture pose (2026-11-07, measured with the head still)

Test: ptprovider wrote its record's capture pose (+144) as the true pose times a known head-frame rotation, and the
roomview's uniform buffer was read from vrcompositor (a few short debugger attaches) next to layer snapshots.

- With the true pose, the extra transform X is the identity (1e-5 rad) and `_m3` (the inverse of +48) is unchanged.
- A rotation shows up in `_m1` (head to eye, = eye * X), not in `_m3`: X's rotation is R_G^T * R_P (G our +144, P the
  compositor's current pose): +20 degrees of pitch gave Rx(-20 degrees).
- X's translation is p - X_rot * p, with p the head's absolute raw position (~(0, 1.65, 0)): the rotation pivots
  about the raw origin (the floor), not about the head; 20 degrees of pitch moved it 0.56 m. With 6DoF anchoring p
  grows as the user walks, so any capture-to-display rotation shifts the view by |theta x p| on the 3 m sphere. That
  fits the shake coming back after the 2026-11-05 room setup (6DoF anchor), and the tilts (pitch and roll act even
  at p = (0, 1.65, 0)).
- Sign: settled 2026-11-07 (below), the compositor's rotation is right. The "+10 degrees of yaw in +144 moved the image
  right" reading was wrong: that is what a capture pose further left must do.

### Measured and fixed (2026-11-07, head still on a table)

Test rig: a temporary knob in driver_quest1 turned the HMD pose SteamVR gets (not Monado's, not the capture poses) by a
head-frame yaw or pitch, as if the head had turned between capture and display; the dashboard (world-locked) is the
reference; shifts from layer snapshots by profile correlation, a band of the dashboard and a band of camera image only.
- Yaw +10 degrees: dashboard -164 px, camera image -152 px. Same direction: the compositor's correction has the right sign
  (the 7 % less is the lens: the camera band sits lower, where there are fewer pixels per degree).
- Pitch +-10 degrees: dashboard -162/+163 px, camera image -134/+114 px. The asymmetry is the pivot above (a pitch about
  the floor also translates the view).
- `rawFromMeshPose` (the mesh's own pose, given as the head's raw position) changes nothing. +144 with its translation
  zeroed: the static image is unchanged and pitch gives -157/+150 against -168/+157 (yaw as before): the pivot is
  +144's position.
- Fix (replaced 2026-11-08, below): ptprovider writes +144 as the capture **rotation only** (translation 0). Pitch +-10 after: camera -156/+150,
  dashboard -156/+169. The compositor so corrects rotation only between capture and display (like Monado's warp); a
  head translation in those ~60 ms (a few cm walking) is not corrected, below a degree on the 3 m sphere.
- Checked worn (user, 2026-11-12): no shake or tilt any more. Depth (a real mesh) is next (docs/todo.md).

### The view 35 degrees too low (2026-11-08)

User: "the passthrough view is far too low", the real controllers far from the virtual ones, in both the composite and
the bottom-camera-only modes. A test pattern (`PT_PATTERN=5`: each pixel drawn at its direction under the camera model
the record declares, lines every 10 degrees, the horizon in red) showed the red horizon ~35 degrees above the virtual
world's, with either camera model: vrcompositor, not the cameras. Its uniforms (read with gdb, which AGENTS.md has since
forbidden on vrcompositor) gave `_m1` a
translation of -1.65 m: the head's height. Since the raw space has its origin on the floor (the anchored frame), the
rotation-only +144 above makes X = G * P^-1 hold -t_P: the mesh sphere dropped by the head's height. And a pose with its
true position gave, for a 10 degree pitch, 0.28 m (1.65 sin 10): the pivot about the floor measured on 2026-11-07.
First fix (replaced below): +144 kept the capture rotation R_G and got the position R_G R_E^T t_E, E the newest head pose (SteamVR's, already
predicted to the display): X is then the rotation alone plus the head's motion between now and the display. Checked
in the uniforms: 10 degrees of pitch give the rotation and a translation of only the half IPD (the eye offset); the
pattern's horizon sits on the virtual one.


### The mesh in tracking space (2026-11-08)

The fix above made the view level, but the user saw it shake "enormously", and the head motion still looked wrong.
20 frames of vrcompositor's uniforms, worn: 1 to 6 degrees of capture-to-display rotation per frame, and translations of
2 to 12 cm on some. Its correction is X = G * P^-1 (G = record +144, P = the head pose it renders with), in raw space:
- for a mesh in the head frame its rotation is in the wrong frame: 10 degrees of pitch with the head at 14 degrees of
  yaw came out about an axis 14 degrees off (with the head turned 90 degrees, a pitch becomes a roll);
- its translation pivots about the raw origin: any rotation between the pose we write and P becomes 1.65 m times the
  angle. Writing G for the head pose of "now" (E^-1 G E) is only exact when P = E, and the compositor keeps a camera frame
  for several of its frames (it took 23.5 records a second, not 72, so refreshing the records at the display rate is
  no way out).

X = G * P^-1 is the form for a mesh in raw tracking space, the way the Frame (and Meta's passthrough, "viewProj *
model(capture pose)") draws it. So:
- driver_quest1 publishes the mesh with `rawFromMeshPose` = the head's raw position (the sphere centred on the head, 30
  times a second); a depth mesh will carry the head's full pose at its frame set's capture;
- ptprovider writes +144 = identity, so X = P^-1 exactly whatever the display pose, and +48 = the camera's raw pose at
  the capture (head pose at capture * DeviceFromCamera), which becomes the shader's `_m3` (camera projection of the
  raw-space mesh). +96 stays DeviceFromCamera (head frame): the per-eye camera choice compares it with the eyes.
Checked in the uniforms: `_m0` = the head's position (0, 1.65, 0), `_m1` = head -> eye * P^-1, `_m3` = the camera's raw
pose. Checked worn (user, 2026-11-12): no shake with the head still, the room steady as the head turns.

## The top cameras: one composite image per eye (2026-11-08)

The roomview takes one camera image per eye, and ptprovider gave it the bottom camera of that side. Those look ~40 degrees
down, so above their field of view (about the upper half of the view when looking ahead) the shader clamped and stretched
their image's edge (user, 2026-11-08: "the whole top half stretched", a photo through the lens). Meta fills that part with
the top cameras. ptprovider now hands vrcompositor a virtual camera per eye: at the bottom camera's centre, looking straight
ahead, equidistant fisheye (f = 266 px on 640 x 480, ~140 x 104 degrees; the KB terms are 1e-6, 0, 0, 0, since all four at
zero select the pinhole path). Its image is filled through a table built once at start: each pixel's ray meets the roomview's
3 m sphere, and that point is looked up in the bottom and the top camera of the side (full Fisheye62 model, bilinear), blended
over the ~30,000 pixels where both see it (40 px feather from each image's edge). The top camera's gain follows the bottom
one's over that band. The bottom camera's part is independent of the depth (the virtual camera sits at its centre); the top
one's carries its ~6 cm parallax. `PT_COMPOSITE=0` gives the bottom cameras alone.

Cost of the composite (2026-11-16; `composite_bench`, pinned to a big core, real camera frames, the headset busy with a
stream). The first tables (one entry per pixel, a branch each) cost 8.6 ms an eye; three lists (bottom only, top only,
both) and a copy into the shared image: 2.7 ms of CPU an eye (6.2 M cycles, 4.05 M instructions; 1.9 ms when the machine
is quiet). Now 2.0 ms (4.6 M cycles, 2.4 M instructions; 1.5 ms quiet), about 25 % less, with the same output: the tables
are runs of the raster (a run is a stretch of pixels of one kind: bottom, top, both, none) and taps in separate arrays
(4 bytes of offset, 3 of weights; the output index is implicit), so the image is written in order, directly into the shared
image (no 1.2 MB copy; a sequential write is what that mapping is good at), eight samples at a time with NEON (the 2x2's
two rows come in as 16-bit loads into vector lanes, the weights in 16-bit arithmetic, the sRGB table as `tbl`/`tbx`,
one `st4` per eight pixels) and software prefetches of the tables and of the camera pixels, because the loop is DRAM
bound (IPC 0.4-0.5; the camera frame was just written, the tables are 1.2 MB and the output 1.2 MB). What did not help:
a scalar gather through the stack, one long chain of lane loads (four short ones are slightly better), prefetching the
output, skipping the black pixels (the half of the image no camera sees). Output check: bit-identical to the previous
version on real and random frames, with the top camera, without it, and with a gain of 300, except one pixel of one eye
(379, 412 of the right eye): its bilinear weights were exactly 256 on one pixel, which a byte wrapped to 0, so that
pixel was black; it now shows the sample. Live, the whole service with passthrough on (A/B of the two binaries, 20 s
each, twice): 23-24 % of a core before, 20-21 % after; the rest of its time is not the composite.

## Depth from our own stereo (2026-11-08)

Meta's engine (mrsystemservice) is not used after all: its RuntimeIPC server only grants its passthrough and depth
calls to the clients it registers itself (Meta's own apps), and getting past that permission check is not a route
this project takes. The depth now comes from the bottom camera pair (cameras 0 and 2, ~11 cm apart), computed in
driver_quest1:

- `src/steamvr-quest1/stereo_depth.{h,cpp}`: a plane sweep over a grid of view directions in the device frame
  (32 x 24 cells, azimuth -50..50 degrees, elevation -50..35), 48 hypotheses uniform in inverse depth from 0.3 to
  6 m, 5x5 ZNCC on 2x-downsampled images, sub-step refinement, a texture and uniqueness test, a 3x3 median, holes
  filled from the neighbours, temporal smoothing. The projections of every cell at every depth are precomputed from
  the factory calibration (Fisheye62, `DeviceFromCamera`).
- `camera.cpp` (`CompositorGate`): the roomview mesh is a finer sphere (48 x 96); each vertex inside the grid takes the
  measured depth along its direction (bilinear), fading to 3 m over the grid's last 10 degrees. A new mesh (data block,
  same layout) is published for each camera frame set while frames flow; the driver reads the ring passively (it never
  asks for frames: q1-ptprovider does while the roomview is shown). Off by default (`QUEST1_CAMERA_DEPTH=1` turns it on).
- First results (2026-11-08, headset on a desk): 4-7 ms per frame pair at 30 Hz, but only ~10 % of the cells pass the
  confidence test (mean best ZNCC 0.64) and the nearest surfaces (the desk under the cameras, < 0.3 m) are outside the
  sweep. Unknown cells first took the 3 m default next to measured 0.4 m cells: jumps of metres between neighbours,
  stretched triangles, smears (user: "clearly a big problem"). They are now interpolated (membrane in inverse depth),
  which removed the smears, but the view still warped against the fixed sphere: the depths are not trustworthy yet.
  Next: a ground truth to tune against (a known target at a measured distance), the top cameras (the overlap of all
  four), and a check of the matching on rectified patches instead of axis-aligned ones.
- `src/camtap/depth_test.cpp`: the same module on the live ring, printing only numbers (timing, a coarse depth map).

## Dense stereo depth (2026-11-17)

Only while the roomview shows (2026-11-20): q1-ptprovider marks `/dev/shm/quest1-roomview.shown` while vrcompositor takes
its frames, and the driver computes the depth only then (it had run on every frame set, ~25 % of a core, roomview
shown or not; docs/performance.md).

How Meta's OS does it on the Quest 1 (libmrengine, read for the method only): a "MotionVectorDisparityPipeline". The
left/right pair is composed into one picture and run through the Venus H.264 hardware encoder; the macroblock motion
vectors read back from its bitstream are the disparity (640x480 input). Then fixed-point rectification warps,
left-right, epipolar and filter checks, refine passes, and a temporal fusion in world space on the head pose with
separate foreground and background histories; the mesh is tuned by favor_foreground, neighbour and solver keys. Almost
no CPU or GPU: the encoder does the matching.

(2026-12-17: the matcher, the rates and the mesh below were replaced, see "Semi-global matching"; the composite and the nose side, see
"Each eye's own picture": `composite_bench`, `ptfill_test` and `/dev/shm/quest1-depth-grid` below are gone.)

Ours (`src/steamvr-quest1/stereo_dense.{h,cpp}`, `QUEST1_CAMERA_DEPTH=2`; 1 is the older plane sweep, 0 the fixed
sphere, the default): rectified census block matching on the bottom pair (0/2) and the top pair (1/3), near and far
disparity ranges, left-right, uniqueness and speckle checks, then a 64x48 grid of view directions taking
foreground-biased depths, a Kalman fusion on the head's tracking pose, an optional floor prior (`QUEST1_CAMERA_FLOOR=1`)
and mesh vertices taking the nearer cell at depth edges. Geometry at `QUEST1_CAMERA_DEPTH_HZ` (15 by default).
Offline, on synthetic scenes rendered through the real calibration (`src/camtap/dense_eval.cpp`): 62 % of the cells
measured, 95 % of them within 10 % (median error 1.5 %), against 42 %, 57 % and 7.4 % for the plane sweep; in low
light 87 % good against 35 %. Untextured walls are still filled in, not measured.

Worn (user, 2026-11-17): "works surprisingly well", but far too much rippling, and once a second the view flickers as
if the depth turned off and on. Still off by default (docs/todo.md). The Venus encoder route, Meta's, would cost no CPU.

Later the same day: the flicker came from a 1 Hz reset (gone, user-confirmed); temporal filters cut the vertex depth
change per update from 6.2 % to 4.15 % on average (an hour of a still head, 53k updates; over 5 %: 28 -> 16 % of the
updates). Measured on the headset, one update cost 41.6 ms of matching and 5.6 ms of grid at 14.5 updates a second,
~70 % of a big core: now the two pairs alternate (one pair per update, `QUEST1_CAMERA_DEPTH_ALTERNATE=0` for both)
at 10 updates a second (`QUEST1_CAMERA_DEPTH_HZ`), with no loss offline (`dense_eval still`: mean change 0.42 -> 0.40 %,
same accuracy). The log gives the cost ("dense depth per update: match/grid/mesh ms, thread cpu"). **On by default**
(`QUEST1_CAMERA_DEPTH` 2), with a toggle on SteamVR's "Oculus Quest" page (`driver_quest1/passthroughDepth`, read
once a second; off: the fixed sphere). User, worn: it works, with artifacts still too visible, "good enough" for now.

## First activation: the pipeline cache (2026-12-01)

User: the headset lags when passthrough turns on for the first time. Measured on the table (panels on, brightness at
the minimum, the roomview switched by `/tmp/vrmailbox vrcompositor_systemlayer
'{"type":"set_camera_roomview_enabled_forsceneapps","enabled":true}'`, as the dashboard does; with a playspace set
up, `set_camera_roomview_enabled` does nothing, and a mailbox tool under /root can't be run as steamos). The first
activation after a SteamVR start cost vrcompositor about 9 frames: 62.8 fps for that second. CTrackedCamera's "Late
initialization" took 0.5 s, and perf on vrcompositor during the first 4 s put 21 % of its samples in the Adreno's
shader compiler (`libllvm-qgl.so`) on the RenderThread. Those are the roomview's pipelines, one of them refused (-13)
and built a second time rewritten by the layer. The second activation cost nothing: vrcompositor keeps its
VkPipelineCache in memory only.

The layer now creates every pipeline through one cache per device, loaded from
`~/.cache/quest1-vklayer/<program>.pcache` and written back 3 s after the last new pipeline. The driver checks its
own header and ignores data from another driver build. The layer also remembers the refused modules
(`<program>.refused`) across starts. With the cache filled (215 KB for vrcompositor), the first activation after a
SteamVR start runs at 71.5-71.9 fps. The compiler no longer shows in the profile (21 % before, 4.7 % on the run that
filled the cache), and no pipeline is refused. Everything vrcompositor builds at its own start comes from the cache
too. `QUEST1_NO_PIPELINE_CACHE=1` turns it off.

## The nose side, and the ease (2026-12-01)

User, worn: turning the head sideways shows black in one eye (the left eye when turning right, the right eye when
turning left), and the depth changes come all at once: "a bit of ease" wanted, as on Meta's engine.

**The black.** A coverage map from the factory calibration (each direction on a sphere, which cameras see it):
a side's two cameras see nothing beyond ~47 degrees towards the other eye at eye level (42 degrees at the top, 60
at -30 degrees), and the other side's two cameras see all of it. The panels show 42 degrees on the nose side, so a
head turn between capture and display (up to ~80 ms) brings that edge into view. Each eye's composite now fills its
nose side (25 to 64 degrees from straight ahead) from the other side's cameras:

- Those are ~11 cm away, so where they see a point depends on its depth: at 0.8 m the fixed 3 m mapping is off by
  ~5 degrees. driver_quest1 publishes the depth grid it meshes (`/dev/shm/quest1-depth-grid`,
  `q1cam_depth_grid` in quest1_camera_ring.h, with the head pose of its capture); the provider finds, for a lattice
  of the eye's image every 8 pixels, where the pixel's ray meets that mesh (a few fixed-point steps along the ray,
  with the grid's own head pose against the frame set's), then where the other side's two cameras see that point.
  The pixels between lattice points step along each cell row. Both eyes then show the same point for the same
  mesh vertex. `q1cam_depth_at` (the bilinear depth that slides to the nearer side across an edge) is shared by the
  mesh and the provider, so both put a point at the same depth.
- The seam: where the own cameras' weight (rising over 40 px from their image's edge) is under a half, the other
  side's view is blended in as 1 - 2 x that weight. Its brightness follows the own cameras over that band.
- Where the own cameras do not see at all (Run::Far), only while the head turns, the picture is made at half
  resolution (every other pixel of every other row).
- Check, `src/camtap/ptfill_test.cpp` (synthetic, numbers only: a textured sphere around the head rendered into the
  four cameras through the real calibration, the composite compared with what each virtual camera should see):
  sphere at 0.8 m, nose side mean error 33.6 (gray levels) with the fixed 3 m mapping, 3.5-3.7 with the depth
  (2.8 where only the other side sees); at 2 m, 7.2 against 1.6. The own pixels' error (7.2 at 0.8 m) is the top
  cameras' part, still mapped at 3 m (below).
- Cost, live, roomview shown, A/B of the two binaries (`/root/ptcpu.sh`): q1-ptprovider 19-21 % of a core before,
  32-33 % after. First version 41-46 %: every pixel interpolated alone, and 20 bytes of table per pixel (540 KB an
  eye a frame); now eight pixels per cell row at once (NEON), tables only for the seam, the far part at half
  resolution, the lattice in float.
- User, worn, after: "the black zone is fixed".

Still at 3 m: the top cameras' part of each eye's own composite (the upper part of the view, and its blend with
the bottom camera), ~6 cm of parallax: near objects up there are a few degrees off, and doubled in the blend band.
The same lattice through the depth would fix it.

**The ease.** The depth comes 10 times a second, and each new grid replaced the mesh at once: every change was a
step. The mesh is now published with every camera frame set (30 a second) and each vertex moves a share
1 - exp(-dt / 45 ms) of the way to the newest grid's depth: 52 % after one frame set, 90 % after 100 ms (one depth
update), 99 % after 200 ms. A hand coming in still lands at once to the eye, nothing jumps. Live, head still on the
desk: the grid's output moves 1.2 % per update on average (p90 1.9 %).

The radii are in the head frame of the newest grid. The first version gave up easing from 20 degrees a second of
head turn (easing from a vertex's old radius drags the old depth along the view), so turning brought the steps
back, and the user saw "a slight lag, mostly when turning the head". Now, when a grid comes with the head turned
(over ~0.6 degrees), the published radii are first carried into the new head frame: each vertex takes the radius
the old mesh had in the same room direction (bilinear on the sphere), and the easing goes on from there. Only above
150 degrees a second do the vertices take their target at once. A finer mesh (1.9 degrees, 96 x 192) was tried for
sharper object edges and looked worse worn (user): it shows more of the grid's own noise; back to 3.75 degrees.

**Artifacts in the grid itself** (user, worn: parts of the picture distort, come back, distort again, sometimes
flicker; everywhere, mostly within a metre). The cause: a single wrong match (a repeated texture, a reflection) was
fused into its cell at once, and the fill and the output smoothing spread it around before the next update took it
back. Now a measurement that disagrees with the cell's fused (or filled) depth by more than the fusion gate is held,
and only taken when the next one (within three updates) agrees with it, as their mean: a real change costs one
update (100 ms, eased), a lone outlier never shows. The held values and the previous output are carried with the
head motion (the same reprojection as the fused state), so the confirmation and the output's settle also work
while the head moves (they had been reset by any motion: the user saw the artifacts come back when moving). User,
worn, after both: "still it's much better", moving "much better, some left at object edges".

Also in this change, the grid's own output: two passes of a 3x3 bilateral average (neighbours within 6 % in inverse
depth: flat areas smoothed, edges kept), and with the head still, a cell change under 4 % (noise) is taken a quarter
per update while one from 8 % (something moved) goes through.

## The view vanished with a still head (2026-12-02)

User, worn: with the passthrough on and the headset still (and little moving in view), the passthrough vanished
(back to the SteamVR home) while the dashboard still showed it on, until the head or something in view moved.
Reproduced on the desk with the panels forced on: q1-ptprovider kept sending frames, but vrcompositor stopped taking
them ("Depth mesh block queues disconnected", often 10 s after "connection") and so the depth stopped too. SteamVR
logged "Invalid input type ... (/user/head/proximity)": the HMD had no proximity input, so SteamVR judged the user's
presence by the head's motion alone (a still head = idle), and a moving object came back through the tracking pose's
noise. Fix: Monado keeps `/tmp/quest1-unworn` while the proximity sensor is uncovered (the sensor alone:
`/tmp/quest1-panels-off` also means "nothing presented for 1 s", which would have kept SteamVR in standby once it
stopped presenting) and driver_quest1 reports it as the HMD's `/proximity` boolean, as SteamVR's own HMDs do. Checked
on the desk, panels forced on (sensor ignored = worn): 100 s still, no disconnection, the room view's "shown" mark at
most 0.3 s old (before: dropped every 10-30 s). With the sensor back and nobody wearing it, SteamVR gets "not worn".

## Turning on: an old frame, then black (2026-12-05)

User, worn: when the passthrough turned on it showed an old picture, then black (longer since the night before), then
the room; sometimes, while on, a sudden black and a fade back. While the room view is hidden, q1-ptprovider keeps one
frame ready and replaces it every 1.5 s (0.5 s until that night, docs/performance.md). vrcompositor takes that frame at
once, but the provider only noticed it was taken at its next write, up to 1.5 s later: meanwhile vrcompositor had
nothing newer and dropped the old frame (black), and the depth, computed only once the room view is marked shown,
started that late too. The same while on after a pause of the camera frames over 1 s (frames dropped for want of a
capture pose while the tracking stalls): back to the idle cadence, a cut and a fade. The provider now checks the ready
record's state at every round (30 a second) and goes to every frame set as soon as it is taken. Recorded at 20 Hz
during an activation worn: fresh frames (under 0.1 s old) taken within 100 ms. User: "almost no black any more".

The same test found a second fault: the provider wrote generation 1 in its block at every start, and vrcompositor
imports a set's images once, starting over only when the generation changes. A provider restarted while SteamVR ran
had its frames shown through the previous one's images: the room view froze on that one's last frame (here, a view
of the table where the headset lay). Each start now takes the next generation. Checked: restarted with SteamVR up
(generation 1 -> 2), the user saw a live room view.

## The first passthrough after a restart (2026-12-13)

User: turning the passthrough on shows black for about a second (what the room view replaces is gone, the
dashboard stays), then the room fades in; off and on again at once is instant. Reproduced on the table only for
the first activation after a Monado + SteamVR restart (`tools/headset-dev/ptwake.sh`: snapshots from the switch,
the luma of the sky of SteamVR's home). Warm, after 3, 5, 60 or 90 s off, the room showed 0.4-0.65 s after the
mailbox call, in the stream simulator's scene too. First after a restart: black (luma 0.0) from ~0.4 s to ~1.6 s,
twice. vrcompositor logged "Late initialization successful" 1.5 s after the switch (0.5 s on 2026-12-01, when the
provider's idle frame came every 0.5 s instead of 1.5).

The record states logged every 20 ms (`recstate.py`) showed why. At its room view's start, vrcompositor freed the
provider's ready record (1 -> 0) without taking it. The provider watched only for "taken" (2), so it saw nothing
read and wrote its next frame at the idle round, 1.5 s after the previous one. vrcompositor took that frame 20 ms
later and the room showed. The provider sets its own ready record to 0 only within one round, when it reclaims it,
so a 0 there at the start of a round is the compositor's: the provider now takes it as "reading" (frames at every
camera frame set, the room view marked shown so that the depth starts) and logs it ("the compositor freed the ready
frame: reading"). That log came only at first activations.

Checked: the first activation after a restart, twice, the room rising at 0.36 s and steady at 0.65 s, with no black
snapshot, as a warm activation. Warm activations were unchanged. The provider's CPU with the room view off was 9.8 and
11.0 ms a second for the old build, 10.3 and 9.4 for the new (schedstat over 60 s, alternated, ~1 % of a core): the
check is one load of a record the loop already read. Not checked worn: a pause of ~1 min without a restart, which the
user also saw once, did not show black on the table.

Worn 2026-12-15 (user): no black second, neither at the first activation nor after ~1 min off without a restart
(issue #48 closed).

Seen in the same session: with the dashboard open over a PC overlay during a Steam Link VR stream, the room view
flickers. For one frame the VR scene shows instead of the room, mostly while the head turns, and the user thinks
mostly while the PC shows SteamVR's grid. This may be the same as issue #23 (a picture without the PC's overlays,
2026-12-04).

## The GPU cost under a keyed stream (2026-12-04)

User, worn: with passthrough on during a Steam Link VR stream, the PC's overlays trembled and black flashes came back;
vrcompositor ran at 48-60 fps (52-66 in an earlier session), against 71-72 with passthrough off. Measured on the table
with the stream simulator (`tools/headset-dev/streamsim.cpp`, keyed submit flags), the room view turned on through the
system layer's mailbox (`set_camera_roomview_enabled`), the GPU at 710 MHz, each draw skipped live in a test build
(alternating with unskipped windows): vrcompositor ~12-12.5 ms of GPU a frame, of which the keyed distortion pass
~5 ms, the room view draw (`tracked_camera_reprojection_simplified_rgb_nv12_ps`, a 27648-index mesh over each
1500x1664 system layer, `i27648`) ~2 ms, the headset's overlays drawn as geometry in the system layer
(`distort_geom_ps` and `distort_geom_reflect_ps`, 144 and 6 indices) ~1 ms each; SteamVR's bounds lines with the room
view (45 draws of 60-72 indices an eye, one render pass each, merged by the layer) cost nothing measurable (2026-12-16: near or outside the play area's edge they
did, 2 ms a frame; docs/streaming.md, "Worn again: the room view, the dashboard and two controllers at once"). Worn,
Monado's warp adds ~2.8 ms a frame. Not levers: the distortion pipelines' blending (their output alpha is always 1
now; an A/B over four SteamVR sessions showed no difference).

The layer now replaces the room view's shader with `room_view_gray.frag` (`quest1_compat_modules.c`): the cameras are
gray (q1-ptprovider writes neutral chroma), so a pixel decodes its luma from sRGB once, in half precision. Same
inputs, uniforms and output as SteamVR's 2.19.3 shader; another version of SteamVR's file no longer matches by its
hash and is left as it is. A/B over four SteamVR sessions: the room view draw 2.15 -> 1.9 ms; snapshots of the two
alike (8x8 cell means within 0.4-0.7, as two snapshots of the same shader). The rest of the draw's cost is not
arithmetic: the frame is a linear image written by the CPU, and the layer 2 x 2.5 MP.

Also measured that day, not levers (no image change allowed, user: the experience must not suffer):
- The distortion shader's six sRGB `pow()` a pixel (decode of the stream, encode of the output): a test build without
  them (wrong colours) cost the same within ~0.3 ms (A/B over four SteamVR sessions), so hardware sRGB conversions
  (sRGB copies and targets) would not pay either.
- Unseen pixels: Monado's lens warp reads 99.9 % of vrcompositor's 1500x1664 eye images (the panel's corners reach
  past the eye's tangent extent, l -1.28 r 0.90 u 1.07 d -1.33), so no area of the eye passes can be left out.
- Comparing totals: the gpuexcl "ms a vsync" figure is per 1/72 s; when the frame rate drops, a frame's own GPU time is
  that times 72 / fps (55-65 fps at 12-12.5 ms a vsync is ~14-15 ms a frame, over the 13.9 ms budget).

2026-12-05: with a real stream (the PC's key in its picture) the room view cost Monado's warp 7 ms a frame, not
vrcompositor's passes: its `KEYED` composite took the key per colour channel. Fixed in the shader (docs/streaming.md,
"The keyed picture's cost, with a real stream"): vrcompositor 46-52 -> 69-72 fps with the room view on during a stream.

## The room view that came back at each freeze (2026-12-17, issue #9)

Worn on 2026-12-16: the room view turned on before connecting to the PC came back by itself each time the PC's game
froze. An earlier report: toggled during a freeze, it was undone by the next ones.

Cause (vrcompositor 2.19.3, read-only disassembly, then reproduced): the button drives two states. With a scene app
shown it is a byte of the system layer (setter 0x1267a0, events RoomViewShown / RoomViewHidden, off at each app's start).
With a grid shown it is `camera.enableConstructRoomView` (setter 0x1269f8), and a grid means the headset's **or the
PC's**: on a stream with the chroma key, `/vrlink/steamvr/remote_scene_app_showing` false counts as a grid (0x125e78).
A PC game that freezes gives that at once; a local app frozen for 6 s does not (its last picture stays).

Fix, with nothing of Valve's changed: `q1-ptprovider` follows both states and sends vrcompositor's own mailbox messages
(it reads the setting only at its start, so writing the setting does nothing). The rule is in
`src/camtap/roomview_sync.h`, tested by `test_roomview_sync.cpp`: a grid that comes back over an app shows what the app
showed; a toggle made in it goes with the app when it returns, unless the grid has been there for 30 s (a game left, not a
freeze); the grid gets its own setting back when the app ends. If SteamVR stops in the middle of a stream that setting
stays as the stream had it.

Checked with `tools/headset-dev/roomview-freeze.sh` (the stream simulator, and `fakeremote` for what vrlink says of the
PC), panels on. Before: visible at all 4 freezes, and the button in the app changed nothing for the next one. After:
hidden, except where the button turned it on during the freeze, and then it stayed on once the app was back; the grid had
it on again at the end. At the first freeze vrcompositor took the cameras' frames for about one poll (20 ms) before the
order arrived. Cost: 0.8 % of a core while an app runs (20 polls a second). Not checked yet: a real stream, worn.

## Semi-global matching (2026-12-17, issues #49 and #42)

User: the passthrough should use less CPU, and its depth should be faster ("when an object moves, the adjustment takes its
time") and much cleaner (artifacts; Meta's is far cleaner).

**What was wrong.** `dense_eval live` plays the driver's loop on rendered scenes: 30 camera frames a second, a hand (a 9 cm
ball and an arm) that comes in at 45 cm and 0.9 m/s, stops, and leaves, with the sensors' measured noise (3.3 gray levels).
It scores what the eye gets: a point is drawn for an eye ~6 cm from the camera that took it, so a wrong depth puts it
0.06 |1/d - 1/truth| rad off its place. The old depth had 84-99 % of the hand's cells over half a degree off, and:

- each pixel chose its disparity alone, so weakly textured surfaces matched nowhere. On the real cameras (headset on a
  table, room lit) 9 % of the bottom pair's pixels and 27 % of the top pair's had a depth; the grid filled in the rest;
- any change waited for a second measurement to agree, with the pairs taking turns at 10 Hz: 200-400 ms, by when a
  moving hand had left the cell;
- beside a near object, the strip that only one camera sees matches nothing, and the grid filled it with a ramp from the hand
  to the wall, 7-11 degrees wide: the room bent around the hand;
- every mesh vertex near a depth edge took the near side, another cell of rim.

**Now.**

- `stereo_sgm.h`: semi-global matching, five paths in one pass from top to bottom (eight paths were 1 % better for twice the
  work and a 1.2 MB cost volume). Census 5x5 with a margin of one gray level, so flat noise gives no bits; costs summed
  over 3x3; the price of a jump falls at picture edges. 160 x 60 pictures, 32 disparities: 320 x 240 was not better for the
  grid once the input was right (half-size raw pictures), and rows twice as tall lose nothing against 3 degree cells.
- The grid takes a change at once when three of the eight neighbours measure the same surface; a lone one still waits for a
  second (the fix of 2026-12-01 for lone wrong matches).
- Gaps along a row, in the left and in the right picture, take the farther of their two ends: what is hidden is behind.
- The mesh: 2.25 degrees in front, coarse behind the head (`roomview_mesh.h`, 55 KB); a vertex takes the near side of an
  edge from 30 % of its weight; 30 ms ease.
- 15 depths a second, the top pair every other time; 30 a second gave 10-20 % less error on the hand for twice the CPU
  time. 5 a second while no camera picture changes (`scene_change.h`).

| Simulated, as drawn (degrees off, mean) | Before | Now |
| --- | --- | --- |
| The hand, strong / weak / very weak texture | 4.2 / 5.8 / 5.1 | 0.8 / 1.2 / 1.7 |
| The whole view, same order | 0.36 / 0.41 / 0.73 | 0.31 / 0.43 / 0.55 |
| At depth edges | 1.3 - 1.5 | 1.4 |

The edges' mean did not move: the hand is now right, and what is left is a rim of background of about a cell. A perfect
grid through the same mesh gives 1.0.

On the headset: 1521 + 118 cells measured or carried out of 3072 (850 before), pixels with a depth 37 % on the bottom pair and 55 %
on the top one. On a quiet big core the bottom pair went from 15.9 to 3.5 ms, the top one from 8.8 to 2.2, the grid from
13.2 to 2.8. Live, an update costs 14 ms of CPU instead of 29 (the cores run at ~1 GHz then, so compare cycles, not the
share of a core): 2.2e8 cycles a second while something moves, for 15 updates instead of 10. 72 fps, panels on.

**The provider** (q1-ptprovider): 3.9e8 -> 3.2e8 cycles a second. The pixels beyond what the panels show with a still head (40 % of
those it makes) are at half resolution, the tables are smaller, the black surround is written once. What is left is
two 640 x 480 pictures, 30 times a second, gathered pixel by pixel from memory; only the GPU would do that for much less.

**Meta's route, tried and dropped.** The Venus encoder's motion vectors, through our V4L2 shim: on shifted pictures they are exact
(16 x 16 blocks, ~14 ms), but on rectified stereo pairs only 30-45 % of the blocks have one, a third of those more than 3
pixels off, against 1 % for the census matching. The kernel offers the encoder's own block data
(`MSM_VIDC_EXTRADATA_METADATA_MBI`), in a format nobody documents.

(Since then: "Each eye's own picture" below replaced the mesh's easing, the provider's CPU composite and the published grid.)

## Each eye's own picture (2026-12-17, issues #49 and #42)

User, worn, on the version above: much faster, a bit better, "but still too messy, above all when I move my arm".

**What was wrong.** `src/camtap/passthrough_sim.cpp` plays the whole chain on a rendered room and compares what an eye gets with
what it should see. Even with a perfect depth grid and no delay, a third of the pixels within 6 degrees of a raised hand showed
the wrong surface: each eye's picture was made as seen from its bottom camera, 8 cm from the eye, so beside the hand, where the
eye sees the wall, the camera still saw the hand, and it was drawn twice.

**Now** the picture is made as seen from the eye. Each camera's picture is a mesh, a vertex every 8 raw pixels with a distance and
a trust (`camera_views.h`, in the driver), and the GPU draws the four from the eye, its own two first (`roomview_gpu.h`, in
q1-ptprovider), from the same frame set as the depth.

- The distance is the smooth grid's everywhere. Where the bottom pair measures, its own disparity picture (finer, in the very
  picture the outline is cut from) is laid over it, and the difference fades out over the next vertices.
- A measurement counts when its neighbours agree and the picture before had it too, within two vertices; it is kept three
  pictures without one.
- The top cameras get the near points of the bottom camera of their side, and nothing of them spreads to the room behind.
- Beside something nearer the trust falls, and the other cameras take over little by little.
- False matches: connected pieces of disparity are dropped when the two pictures do not fit there, by their size (`stereo_dense.cpp`,
  DropSpeckles). 95 % of the good pixels are in pieces of 200 and more; of those in smaller ones 85 % are false.
- 30 depths a second while something moves, 5 otherwise; the grid and the mesh 10.

**The blocks, and a first version that had to be taken back.** On the headset the first one was in blocks of 8 pixels, each eye
drawn by the other side's cameras, though the simulator and the GPU test were fine. Found by giving each camera its own gray
(`test_roomview_gpu.cpp`, "each camera's share": 100 % of the pixels wrong on the Adreno, 0.3 % on Mesa's software driver).
The meshes are drawn with a depth pass each, each camera in a nearer slice of the depth range; the result says that the Adreno 540
tests against a coarse depth of the whole render pass, so the cameras drawn first were dropped as hidden. Without the
depth test the shares were right, and so they are with a `discard` in the depth pass's fragment shader that never happens.
It was neither the blending into a linear image nor the depth, the two first guesses.

The simulator was also too kind: noise of 3.3 gray levels, where the cameras differ by 3.3 to 4.4 on average from their own mean.
It runs at 5 now, and has a "table" scene (the headset on a desk, nearer than the disparities reach).

| Simulated, weak texture, noise 5 | Before | Now |
| --- | --- | --- |
| A raised hand, off by (mean, degrees) | 1.5 | 0.5 |
| Within 6 degrees of it: the wrong surface | 23 % | 8 % |
| Within 6 degrees of it: off by | 3.8 | 3.8 |
| The rest of the view: off by | 2.0 | 0.5 |

On the headset, on a table, someone moving in the room: 71.8 fps with the room view and the dashboard; q1-ptprovider 7 % of a core
(34 % before); the depth thread 44 % of a core at 1.1 GHz (4.9e8 cycles a second, 2.2e8 before, for twice the depths). No GPU page
fault. Vertices that jump from one picture to the next: 3 to 6 %.

Tests: `test_camera_views.cpp`, `test_roomview_gpu.cpp` (any Vulkan device; run it on the headset too), and the cases added to
`test_stereo_dense.cpp` and `test_stereo_sgm.cpp`.

Worn: much cleaner, but a mess in places, the edges of a desk above all, and an arm's. Next section.

## The edges of things, and bare walls (2026-12-17, issues #49 and #42)

User, worn, on the version above: "much cleaner in many cases, but in others far messier, above all when I look at the edge of my
desk; the same for edges, my arm's: still too messy". Their picture had the far edge of a white desk torn into teeth, 2 degrees each.
Two causes, one in the drawing and one in the depth.

**The edges are cut by the cameras' pictures** (`src/camtap/camera_layers.h`, `roomview_warp_side.glsl`). A vertex is 8 raw pixels,
and one mesh that goes from the desk to the wall behind it within a cell has teeth of that size and drags the picture across the
gap. The cells around an edge are now drawn twice, with the near surface's distance and with the far one's, each carried on past the
edge (the far one five vertices, under what hides it; the near one two). Which pixel belongs to which is decided in the
fragment shader: the 36 vertices around vote for the surface they are on, the more the closer they are and the more their gray is
like the pixel's. With the depth wrong by a vertex along a whole outline, 0.1 % of the pixels within 2.5 degrees of it are on the
wrong side (`test_roomview_gpu.cpp`).

- What a near thing hides from a camera is a hole for the other cameras; if none has it, it gets the gray of the far surface.
- Only where the camera's picture has a line too: on a bare wall a stretched picture does not show and the holes of a wrong cut do.
- This replaces the trust per vertex.
- Each camera fades before its lens's dark rim: it lights 310 to 330 pixels around its centre, the calibration's model goes on to
  380, and the rim was drawn as dark smudges on the wall.
- The cameras are drawn front to back and what one covers wholly is skipped for the rest: 8 ms a frame on the Adreno, as before,
  instead of 12 over it.

**Bare walls and white desks have nothing to match**, and what the depth did there was the other half:

- The matcher found a distance where the two sensors' noises happened to fit, and as a part of the noise stays the same from picture
  to picture, so did these pieces: spots "20 cm away" on the wall. Pieces whose two pictures do not vary together (correlation under
  0.6; the false ones had 0.43 to 0.59, the others 0.67 to 0.97) are dropped, and what is measured nearer than 20 cm or farther than
  12 m, the ends of the range, where whatever lies past them ends up too.
- What is not measured was filled from all around: a raised hand pulled the wall beside and above it to its own distance. The fill
  (`membrane.h`) is now torn where the camera's picture changes, in the grid and in each camera's view; a measurement right at a
  line counts little, as the matcher's window reaches over it; and a wall with no measurement at all is taken to be 2.5 m away.
- The near side of a measurement is no longer made a pixel wider: the vote does it better.

| Simulated, noise 5, 2.2 s | Before | Now |
| --- | --- | --- |
| At a white desk, looking about: the depth, off by (bottom, top cameras; the degrees that 8 cm make of it) | 1.7, 1.7 | 1.2, 1.0 |
| The same with an arm over it | 2.5, 3.2 | 2.0, 2.3 |
| An arm at eye level | 1.1, 1.8 | 0.7, 1.3 |
| Gray levels off within 6 degrees of the arm, over the desk | 9.7 | 8.7 |
| The same at eye level | 8.7 | 7.2 |

On the headset, lying on a desk: vertices that jump from a picture to the next 4.6 % before, 1 to 2 % now; 71.3 to 71.9 fps with the room
view and the dashboard; q1-ptprovider 19 % of a core (7 % before, 34 % the day before), the depth thread 22 % at 18 depths a second;
no GPU page fault. One of the causes was only to be seen there, with the cameras' own pictures through the same code, as the rendered
walls had too much texture: `synth_scene.h` has a "desk" and a "sleeve" scene now, with bare walls and a blown-out desk.

Tests: `test_camera_layers.cpp`, `test_membrane.cpp`, the outline in `test_roomview_gpu.cpp`, the ends of the range and the bare wall in
`test_stereo_dense.cpp` (3105 of 9600 pixels "measured" on it before, none now).

Open: where three surfaces meet (a hand over a desk's edge with the wall behind) the desk's edge still breaks within a few degrees of
the hand; a worn check.

## Near things in one piece (2026-12-17, issues #49 and #42)

Worn verdict on the edges above: better, but things a bit near were still a mess, and the background mixed with them. With an
arm stretched over the desk the fingers were doubled, the sleeve had holes that showed the desk, and pieces of sleeve lay on
the desk. The simulator's scene `stretch` shows the same. The causes, and what was done for each:

- **A finger is thinner than the depth's grid** (2 degrees against a vertex every 8 pixels), so each camera drew it on the
  background, at another place. Two small GPU passes (320x240 a camera, `roomview_side_match.frag` and
  `roomview_side_vote.frag`) now decide pixel by pixel, in the cells with two surfaces: the other three cameras' pictures are
  looked up where the near and the far surface would put the pixel, and what fits best votes beside the depth.
- **The same thing drawn by several cameras.** A later camera now draws only what the eye's first two could not see (it
  compares its point with their depth, `Seen()`).
- **Ghost outlines**: the lens mixes both sides at an edge, so the far surface stops 2.5 pixels before the near one's outline.
- **A forearm was too near to be measured**: the matching goes to 12 cm (48 disparities) instead of 25-32 cm. A piece that is
  nearer than 22 cm as a whole is dropped (`aloneM`): an arm goes on to the hand, a false match at a white desk's edge does not.
- **A hand got the curtain's distance**, because a gap in a row was filled from its two ends. It is now filled only if the
  picture inside looks like its ends.

**The vote harms beyond reach.** The simulator did not show it, the real cameras did: the first version, seen by the user while
it was being measured, had artifacts everywhere. Comparing versions one after the other misled twice (someone moved, the
exposure changed). Feeding the same 40 recorded pictures to each version (kept in the headset's RAM, then deleted) settled it:
the vote put pieces of a lamp, of the wall and of a laptop on another thing's distance, and without it the picture was the
cleanest of all. It now counts only for a near surface within reach (full at 0.57 m, none from 0.73 m) and when one surface fits
well and the other clearly does not. On those pictures it is as clean as without.

| Simulation (runs of about a second), gray levels off within 6 degrees of the arm | before | now |
| --- | --- | --- |
| `stretch` (arm over the desk) | 17.5 | 12.2 |
| `sleeve` | 8.8 | 7.1 |
| `high` | 4.7 | 4.7 |

`test_roomview_gpu.cpp`: a finger that the depth does not know is 100 % where it is (22-32 % before), and a meter away the depth
alone decides. On the headset, lying on the desk with the room view and the dashboard: 71.8-71.9 fps, provider 17-21 % of a core,
depth thread 11.5-14.5 ms of CPU an update, no new GPU page fault. The GPU test takes 30.6 ms with a plate against 31.1 for the
version before (beside the compositor; alone, the first version took 16 ms against 17).

Left: in `stretch` a hand in front of a striped curtain is still damaged at times, and faint short lines remain on a bare white
desk. Not yet checked worn.

## One soft surface (2026-12-17, issues #49 and #42)

Worn verdict on the version above: still too messy, too many artifacts, the fingers still wrong. The simulator said a finger was
100 % there, so it did not show what the user sees, and tuning it any further was pointless.

**A recording of the real cameras.** With the user's consent, 52 s of the four cameras with the head pose of each frame set (hands
spread and moving, arms over the desk, controllers held up, typing, looking at the desk's edge) were written to the headset's
`/userdata`, 1485 frame sets at 28 a second. A replay program runs them through the repository's depth and drawing code on the
headset and writes each eye's picture: every version sees the same pictures and the same head motion. The pictures stay on the
headset (crops viewed once on the PC, then deleted) and the recording is deleted when this work ends. It showed at once what the
simulator never had: controllers drawn in slices, holes in fingers, pieces of hands on the desk and in the air.

**The cause.** The depth is 2 degrees a vertex and often a vertex or two off at the edge of things, and fingers are thinner than
that. Every way of cutting a camera's picture along such a depth (by vertex, by the picture's lines, by the other cameras'
pictures) turns each of its errors into a hole or a stray piece.

**Nothing is cut now** (`src/camtap/camera_surface.h`). Each camera's mesh is one surface:

1. Wrong matches thinner than 3 vertices are dropped (an opening).
2. Near things are widened by 5 vertices (a dilation), then the surface is averaged over 4 each way. A hand then lies whole on its
   own distance, and around it the surface goes over to the room behind within about 10 vertices. A camera 8 cm from the eye sees
   a hand 30 cm away 9 degrees off the wall behind it, and a steeper surface folds over itself.
3. The distance follows the depth at 0.7 of a change a picture when something comes nearer and 0.25 when it goes. A moving hand
   keeps its own distance, and the depth's noise is not seen.

A wrong depth now bends the room a little beside a hand instead of breaking the hand: as far as one can tell from outside, Meta's own
passthrough behaves the same way. Each camera's picture also fades over 20 pixels, from 8 pixels inside its edge, instead of 40.
In the wider band a hand at the side was see-through, being placed a bit apart by two cameras.

Gone: the cut into two surfaces (`camera_layers.h`), the two GPU passes that chose a surface pixel by pixel (`roomview_side*`,
`roomview_lens.glsl`), and the rule that a later camera draws only what the first two could not see.

| On the recording, eye pictures | The cut surfaces | One soft surface |
| --- | --- | --- |
| Hands, fingers, controllers | holes, slices, pieces on the desk | whole |
| A vertex's move from a picture to the next, worst 1 % (prototype) | 5.4 degrees | 1.5 |

On the headset, lying on the desk, room view and dashboard: 71.8 fps; q1-ptprovider 8 % of a core (17-21 % before); the GPU test 10.1
to 10.4 ms a frame with a plate, against 15.6 to 15.9; no new GPU page fault. Tests: `test_camera_surface.cpp`, which fails without
the widening and without the opening, and the finger of `test_roomview_gpu.cpp`, 100 % there.

The lesson: for picture quality, the real cameras through the real code, replayed, before any simulation. Not yet checked worn.

## Seams, and one surface for the four cameras (2026-12-17, issues #49 and #42)

Worn verdict on the soft surfaces: much better, nearly there; but as the head turns from side to side the view is "jelly", the middle
of it "strange", and the same at the top where the top cameras take over.

**Each eye's picture is made of the four cameras**, and two of their seams cross its middle. On the recording, the left bottom camera
ends just right of the left eye's centre, the right one takes over there, and the top cameras draw the upper part. Two cameras never
put a thing at quite the same place (the depth is never exact), so the picture jumps where one takes over from the other.

**Measured on the recording's head turns:** each eye picture was turned back by the head's own turn and compared with the one before,
block by block, and mapped. The seams moved more than the rest of the picture with a 20-pixel blend (6.0 and 5.7 against 5.4), and as
much as the rest with 40 pixels starting 4 inside the picture's edge (5.1 and 5.0 against 5.3). Hands at the side do not become
see-through with it, which was why it had been narrowed. The user's own guess, a depth late as the head turns, was right in principle:
the driver makes 18 depths a second for 28 pictures, and a late one is now turned into the new pictures' head frame. On the recording,
though, that changed the wobble little.

**One surface for the four** (`HeadSurface` in `camera_surface.h`), so that a point has one distance whichever camera draws it:

1. Each camera's depth goes into one map around the head, 96 x 96 cells of 2 degrees. The bottom cameras' depth goes in first: it is
   the pair's, pixel by pixel, where the top ones' is the coarse grid's.
2. The map is softened as before. The widened surface is taken only where it is at least 40 % nearer than the depth, that is beside
   near things: taken everywhere, it brought a desk seen aslant nearer by its slope.
3. The map follows the depth in time and turns with the head between pictures.
4. Each camera's vertices take their distance where their ray meets the map.

**Cost.** First 32 % of a core for q1-ptprovider; then a third of that:

- a quarter of the camera points projected exactly, the rest interpolated;
- the top cameras' points at quarter density;
- nothing done beyond 83 degrees;
- separable fills;
- an unchanged depth not put into the map again.

The surface takes 1.75 ms a picture on a big core, and q1-ptprovider 15-16 % of a core, panels on, 71.8 fps. The same pictures as
before the optimization on the recording.

The depth's own part (driver_quest1, `camera_views.h`): the grid's distance is found exactly every other vertex each way and
interpolated between, and a top camera into which nothing near is carried skips its membrane (it would give the grid back). On the
recording, 18.4 ms of CPU a frame set instead of 20.4 on a big core (the same pictures for both). Live the depth thread took 12.8-15.2 ms
an update; how many updates a second depends on how much of the picture changes (18 to 30 a second on the same desk).

Measuring tools (not in the repository): the recording, a replay program built on `passthrough_sim.cpp`'s driver part and
`roomview_gpu.h`, a camera-share map (each camera filled with its own gray), and the turned-back difference map. User, worn, after the
wider seams and the shared surface: "much better".

## The depth measured in degrees: sharper, sooner, lighter (2026-12-23)

The maintainer: the depth is "ok"; can it be lighter, more reactive, smoother, more accurate, with fewer imperfections? This was worked
on with the simulator first, then on the headset (below).

**The bench.** `passthrough_sim all 4` runs the driver's depth and the provider's surface on the rendered scenes and measures, for points
of the room and of the arm, how many degrees off its place each eye is shown them (and how much that changes from a picture to the
next, how far apart two cameras put a point where they meet, what is torn, how many pictures until an arm that appears is there and one
that goes is gone). No Vulkan, and without a calibration file it takes nominal cameras fitted to the coverage given on this page. With
the true depth put in after each stage, it says which stage costs what:

| Weak texture, noise 5, all scenes: degrees off | The arm | Beside it | The rest | Seams |
| --- | --- | --- | --- | --- |
| As it was | 1.89 | 2.14 | 1.08 | 2.07 |
| With true disparities | 0.68 | 3.07 | 0.83 | 1.65 |
| With true views (only the surface's own error left) | 0.41 | 3.49 | 0.87 | 1.65 |

So the matcher was the arm's limit, and the surface everything else's: made 10 degrees wider around anything near and smoothed over 8, it
put the room off by nearly a degree even with a perfect depth.

**The simulator alone chose wrong.** A version tuned on it (a 3 x 3 census, low prices for a change of distance, quicker timing) had the arm
0.87 degree off instead of 1.89. On the headset's own cameras it measured less than the version it was to replace, and the picture of a
still room moved more. `passthrough_sim FOLDER 5` was written then: frame sets recorded into the headset's RAM (`tools/headset-dev/camrec.py`,
deleted at once), one version of the code or another on the same pictures, and as there is no truth, how alike two cameras' pictures are
when one is taken through the surface to the other. What is kept is what holds on both.

**What changed.**

- The matcher (`stereo_sgm.h`): two gray levels of margin in the census instead of one (noise made bits on bare skin, and an arm's pieces
  were dropped for not fitting), and lower prices (10 and 20 instead of 14 and 30). On bare walls with a shading, 0.10 to 0.15 % of the
  pixels are falsely measured, 0.14 to 0.95 % before.
- The matcher works on each row only where a left pixel has a partner on the right: elsewhere the cost is the same for every distance. A
  third less time, the same bits as the direct implementation of the test.
- The cameras' views (`camera_views.h`): what a hand hid is believed at once when the hand goes (it was "not there in the picture before",
  and the hand's distance was held for three pictures). A measurement keeps its value better in the membrane.
- The surface (`camera_surface.h`): a cell of margin around near things, two more within 50 cm, and from there as steep as it can be
  without folding (0.4 / m a cell). The opening against wrong matches took fingers too; what is joined to a hand grows back. Large changes
  go through at 0.85 (coming) and 0.5 (going) a picture instead of 0.7 and 0.25, changes of up to a tenth (noise) at 0.12.
- Tables instead of the lens's model for each point, and the arithmetic four at a time.
- The census was done one pixel at a time by the headset's own compiler, which builds the releases (perf: 31 % of the depth's time), and
  sixteen at a time by the PC's. Measure a native build, on the headset.

| Simulated, degrees off, all scenes | Weak texture: before | now | Normal texture: before | now |
| --- | --- | --- | --- | --- |
| The arm | 1.89 | 1.03 | 1.26 | 1.13 |
| Its fingers | 2.83 | 1.60 | 1.72 | **1.88** |
| Beside it (within 6 degrees) | 2.14 | **2.74** | 2.78 | 2.58 |
| The rest of the room | 1.08 | 0.99 | 1.12 | 0.89 |
| Seams between cameras | 2.07 | 2.00 | 2.06 | 1.92 |
| Swim a picture: the arm, the room | 0.27, 0.078 | 0.19, 0.081 | 0.23, 0.088 | 0.21, 0.076 |
| Pictures until an arm that appears is there | 13 | 1 | 2 | 1 |
| and until the room is back once it goes | 4 | 1 | 5 | 1 |

In bold what is worse. Fingers with a normal texture: mostly the arm stretched over the desk, whose hand is at 50 cm, where the margin
begins (0.24 -> 0.96). Beside the arm with a weak one: the arm is found now, and the room bends beside it.

| On the headset | Before | Now |
| --- | --- | --- |
| Its own cameras, a still room, three recordings: the surface moves, degrees a picture | 0.069 | 0.049 |
| Alike through the surface: the bottom pair; a bottom and a top camera | 0.353; 0.352 | 0.367; 0.385 |
| Pixels measured: the bottom pair; the top one | 12.8 %; 31.9 % | 11.9 %; 29.3 % |
| Live, panels on: CPU a depth | 14.0 ms | 12.1 ms |
| Live: from the start of a depth to its end | 15.2 ms | 13.3 ms |
| Live: q1-ptprovider, of a core; vrcompositor | 24 %; 71.8 fps | 23 %; 71.8 fps |
| Alone on a big core at 2.3 GHz: a depth; the surface | 9.7; 2.5 ms | 7.2; 2.3 ms |

Live the gain is half of what it is alone: the thread waits for memory there. Not checked: worn, a real hand (nothing was in front of the
cameras in the recordings), and the GPU's time.

**Tried and dropped.** The 3 x 3 census (above). The gray levels' difference in the matching cost (the lenses' shading makes the cameras
differ by a factor: arm right 30 % of the pixels -> 16 to 28 %). Smoothing the pictures before the matching (more pixels matched, most of
them wrong). A looser misfit limit (two unrelated pictures matched on 288 pixels, 0 now). A piece accepted in the last picture needing
less proof in this one (no difference). The top pair for the top cameras at every picture while something near is there (the matching costs
40 to 65 % more, the arm 0.04 degree better). Closing small gaps between near things, the mean of a cell's points instead of the nearest
(no difference, or worse). Moving the surface that is kept from the last picture with the head, and not only turning it (a still arm 0.13
degree off instead of 0.19, nothing else changed, the surface 15 % dearer). No margin at all within reach: the best on the real room, but
the depth misses fingers that move, and only the margin covers them.

## Half the triangles for the same picture (2026-12-25)

Over a 104 Hz stream the room view was the scene that did not hold (98.6 and 100.5 of 104 with Steam's page or SteamVR's settings in use,
93.5 with a spectator): the provider's picture is 8 ms of GPU, 30 times a second. Where they go, `test_roomview_gpu 60` on the headset at
710 MHz with parts left out (mean of a bare room and one with a plate):

| | ms a picture, both eyes |
|---|---|
| all of it | 8.1 to 8.9 |
| the same triangles, nothing but a corner of 8 x 8 pixels drawn | 5.2 to 5.6 |
| the cameras' pictures not copied | 7.2 |
| no depth pass | 7.7 |

So the triangles cost more than the pixels: 7256 a camera, each drawn 16 times (four passes an eye), in rows of 80, so that the GPU no
longer had the vertices of the row above and computed each one twice. Now a camera's triangles are sorted once by what it gives there (all, all
in places, some, nothing), known from their corners, and each pass has only those that can change the picture: the second time round none that
was covered wholly the first time (5932 of 7256), in the depth pass none that can't cover, and the first camera's middle in one pass
instead of two. In strips of 8. Each triangle is drawn 8 times instead of 16.

Every pixel of the test's ten pictures is the same as before (Mesa's software driver). On the headset, four rounds by turns: **6.4 ms a picture
instead of 8.1**, and each camera's share, which the Adreno's coarse depth once spoilt, is right there too.

## The camera test (2026-11-17)

SteamVR's dashboard (Settings > Camera > camera test) calls only the public `IVRTrackedCamera_006` from vrwebhelper:
`AcquireVideoStreamingService`, then every 100 ms `GetCameraFrameSize` and `GetVideoStreamFrameBuffer` (frame type 2).
In SteamVR 2.17 (and 2.19.3, same code) vrclient reads those frames from a `VR_TrackedCameraExternalService` shared
segment that it only ever opens (never creates), and that no shipped binary fills: the handle it checks there is the
compositor's client-context pointer, so nothing outside vrcompositor could fill it either. The call returned
InvalidHandle and the test stayed empty.

`src/camtap/q1_trackedcam_shim.cpp` (`libq1trackedcam.so`, preloaded into vrwebhelper by `device/holo-steamvr.sh`
when installed) interposes `VR_GetGenericInterface` and answers those three calls itself from the camera ring
(`/dev/shm/quest1-cameras`, refreshed through its `.want` heartbeat); every other call goes to the real interface.
The picture is the four cameras in their raw orientation, 2x2 (0 1 / 2 3), each averaged 5x5 down to 128x96: 256x192,
with an auto gain and a gamma. 256 columns because vrwebhelper PNG-encodes a frame of up to 256 columns as is and a
wider one by keeping every (width / 256)-th column of its first 256 x step only: the first version (two cameras
upright, 480x1280) showed one camera cropped and stretched (user, 2026-11-17). Works (user, 2026-11-17); the panel
lags while the test runs (docs/todo.md).

## GPU page faults at the driver's coarse depth, and dark room frames (2026-12-24; the provider's faults gone 2026-12-25)

Seen with the room view on: about one look at the panels in sixteen with the room black or much darker, and the kernel logging GPU page faults of
`q1-ptprovider`. Two things were looked for. The provider's faults are gone since 2026-12-25 (below); what darkened the frames is not proven.

**What the faults are.** Each program has one address, the same in all its processes: `878000` in q1-ptprovider, `39E3000` and `39F8000` in vrcompositor,
`5CA000` in Encore's engine; always the first 256 bytes of a page, read and written. With the upper half that every buffer of theirs has (`0x5` above
the 32 bits), the first two lie in a small image buffer that the driver made for itself (kgsl's table of the process):

| Program, its depth image | The driver's buffer | The fault, in it | 16 bits for each 8 x 8 pixels |
| --- | --- | --- | --- |
| q1-ptprovider, 640 x 480 | 0x4000 bytes at 0x500875000 | 0x3000, its last page | 9600 bytes, rounded up to 0x3000 |
| vrcompositor, 1500 x 1664, one for each eye | 0x15000 bytes at 0x5039CF000 and 0x5039E4000 | 0x14000, its last page | about 78200 bytes, rounded up to 0x14000 |

That is the shape of the coarse depth (LRZ) with the marks of its fast clear behind it: the GPU goes there with the upper half of the address 0. The
Vulkan driver knows both words ("Falling back from LRZ fast clear to fill"). Which register it is, and who leaves it at 0, is not proven.

**When.** Not at a bad start of the provider: in the log of 18:15 to 21:07, 39 of its 45 starts never faulted, and the other six ran for 17 s to 5 min
before the first fault. It comes over several programs within a minute or so, stays (the kernel hid up to 13600 lines a minute), and most often ended
as Monado and SteamVR were restarted. Not needed for it: a stream (over 50 minutes of it without a fault, the worst minutes without one), a change of the refresh rate.
Not brought about by: the dashboard and the room view opened and closed, a GPU trace, a second program that fills any of the rings or starts and
ends on all of them (170 s), one with the coarse depth given up, two restarts of SteamVR, one of Steam. The provider's drawing code alone, interrupted from
vrcompositor's ring, did not fault in 1540 frames, with tiles, without (`RenderMode=Direct`), or with any of kgsl's three preemption styles.
`5CF978A00` in Steam's web helpers is another matter (docs/steam-gpu.md).

**The dark frames.** One minute with the room view on, no stream and no fault: 1434 frame sets of the headset's exposure, none of another one or of another
brightness, nothing dark in what the provider published, and one of 149 looks at the panels black, 1.6 s after the first. The cameras had stood still until then (Monado
and SteamVR had just been restarted): their first new frame set came 14 ms after that look. The provider's numbers for the minute have one frame that was 33 s
old when it was published, and no gap over 334 ms between two frames, so that old one went out right about then. vrcompositor drops a frame that old
and shows black ("Turning on: an old frame, then black", above): likely the cause of this one, not proven. So the controllers' short
exposure was not what darkened it there, and whether the faults do is open: no fault came while the panels were looked at.

**2026-12-25, a session where they began.** A stream at 104 Hz with the room view and SteamVR's settings page open, a test version of the layer in place:
they began 88 minutes after the start of the headset and went on without a pause, in the same image buffer (`876880` to `8780C0`, read and
written). Counted for 7 s each (the kernel hides most of the lines, so the counts only tell "some" from "none"):

| | Lines in 7 s |
| --- | --- |
| the provider before and after its mesh was halved, each started afresh | 4 to 5, 5 |
| the usual layer, the test one, the usual one again, the provider started afresh each time | 4, 5, 4 |
| the stream ended and the panels back at 72 Hz, SteamVR as it was (6 s) | 0 |
| SteamVR restarted after that (6 s, twice) | 0, 0 |

So a new process of the provider faults at once in such a session: what is wrong is not in the process that draws, and not in its version. It went
away with the stream's end or the change of rate, which came together. Not looked at: whether the room was drawn in those last three counts.

**Gone from the provider, the same day.** In another such session (a stream at 104 Hz, the scenes of `accept.py` in turn, Linux 4.4.302), three builds in turn, each
started afresh, the kernel's lines counted for 8 s with the room shown:

| The depth image is | Lines in 8 s |
| --- | --- |
| cleared by the render pass, as until then | 10, 13, 17 |
| the same, and 32 pixels larger each way than what is drawn | 0 (6 s only), 19 |
| cleared by a command inside the pass (`vkCmdClearAttachments`) | 0, 0, 0 |

So it is the fast clear of the coarse depth, and it takes the pass's own clear to have it. The room's picture is the same (test_roomview_gpu.cpp). It stayed at none for the
45 minutes that were left of that session, and costs 0.3 ms a frame of the room, both eyes: 5.97 ms for 5.65 (the drawing alone, SteamVR stopped, four runs of each by turns), about
1.5 % of the GPU at the cameras' 50 frames a second. vrcompositor's and
Encore's engine's faults of the same kind are few (3 of vrcompositor's in that session) and are not changed by this: the passes are theirs.
Why the address loses its upper half, and only from some moment of some sessions on, is not known.

## Black for a late picture (2026-12-25)

User, worn: while the passthrough is on it goes off and on again by itself, a black flash and then the fade; "when the headset lags, the
passthrough lags; when the passthrough lags, black flash". Right in every part.

**The rule, in vrcompositor** (2.19.3, read in its disassembly). At each of its frames it takes the picture marked ready, if there is one, and
notes when it did. As it draws the room view it compares: more than **0.2 s** since the last picture taken (0x1777a8, the constant at 0x46f8f0) and
it forgets when the room view appeared (0x1777b0), and with that forgotten it draws nothing (0x176808): black, since what the room replaces is
not drawn either. The next picture sets the time anew, and the fade of an opening runs again, 0.25 s (0x176830). So neither the provider nor
vrcompositor logs anything, as noted on 2026-11-10. It counts from when it took a picture, not from the picture's capture.

**Seen as it happened**, on the installed version, worn, at 90 Hz as Steam Link's window opened (`tools/headset-dev/roomview-black.py`, which reads
vrcompositor's two times): the pictures came every 44 ms in the median, then

```
16:09:33.166 BLACK nothing drawn: the last picture is 220 ms old; records 0102 0102
16:09:33.184 late  the next picture 222 ms after the last one
16:09:33.185 back  after 20 ms of black, its fade begins
```

22 ms past the limit, for 20 ms of black and 250 ms of fade.

**The fix.** `q1-ptprovider` marks the newest picture's record ready again once it has been vrcompositor's for 60 ms (`roomview_keep.h`), from a
thread of its own that waits for nothing else. vrcompositor takes the same picture once more, with the same capture pose, and places it for the
head's pose of the frame it draws, as it does with any picture. Nothing is copied or drawn, and nothing happens while the pictures come in time.
When the cameras stop for good (2 s without a picture) the room view's data is paused ("Black after a sleep", below).
`test_roomview_keep.cpp` plays vrcompositor's part, at 3 to 104 frames a second, with pictures 90 ms to 1.5 s late: never dark, no record drawn
over while it is shown; without this, black at 230 ms already.

**Two pictures late for one.** The provider looked whether the ring's slot had been written anew only after the wait for the GPU. The ring has 4
slots: a picture that waited longer than that was drawn, then thrown away, and the next one waited as long. It now looks right after its copy,
before anything that waits.

**Kept with the room, not with the head.** Read in the same function, 0x176640, which runs for each eye of each of vrcompositor's frames, whether a
picture was taken for it or not:

- the way from the room to the eye (`_m1`) is made there from the head's pose of that frame, whole, its place with its turn (0x1768a8: inverted, times
  the record's +144, which q1-ptprovider leaves at the identity);
- the way from the room to the picture (`_m3`) is the inverse of the record's +48, the camera's pose at the capture (0x1775e0), worked out once as the
  picture was taken, from the record alone (0x174fcc to 0x17530c);
- between the two is the depth's mesh, in the room. Taking the same record again writes the same numbers again and sets the time it was taken;
  the fade's start is only set when there is none (0x175058). Nothing in there is smoothed from one picture to the next.

So the picture is drawn onto the room where it was taken, and seen from where the head is now. When the next one comes, only what moved in the room jumps, and what
the head's own move uncovers behind near things.

**What it lacks after a turn.** The picture of an eye reaches 96 degrees to each side and 72 up and down, and vrcompositor stretches its edge beyond. An eye's view of
94 x 100 degrees, turned since the capture (nominal calibration, computed):

| Turned by | Sideways | Up | Down |
| --- | --- | --- | --- |
| 16 degrees (0.2 s at 80 degrees a second) | all there | 1.7 % black, at the top | all there |
| 24 (0.3 s) | all there | 4.9 % black, 0.3 % stretched | 0.3 % stretched |
| 30 | all there | 5.4 % black, 3.1 % stretched | 3.1 % stretched |

Within 30 degrees of the middle of the view nothing is missing but 0.4 % at 30 degrees up.

**What makes them late.** The cameras give 25 pictures a second on 50 Hz mains (30 on 60 Hz: docs/tracking-6dof.md), so one every 40 ms is all there is, and 44 ms
at 90 Hz is every one of them. The provider made one at a time: it waited for the head's pose (15 ms at most), then the depth (25 ms), did its own work, then
waited for the GPU, where its job queues behind vrcompositor's on the same ring (quest1_gpu_ring.h). Whenever that came to more than 40 ms the cameras' next
picture was missed, and the one after came as late.

- **Two on their way.** The next picture is made while the GPU has the one before, and a thread gives them to vrcompositor in turn (`RoomviewGpu::Submit`, `Wait`). Six
  records an eye in place of four, 5 MB more.
- **Nothing is waited for past the next frame set's time**, 26 ms after this one's arrival. A depth that is not there by then is the last one, turned to this picture's
  head, as it was already when it came late.
- **A picture without its pose was dropped without a word** since each eye has its own (2026-12-17): the count behind "camera frames dropped: no capture pose" could no longer
  move. So that line's absence from older logs says nothing. It is counted again.

When pictures were late the journal says why, one line in 10 s at most: `ptprovider: late pictures in 10 s: ... the longest without a new one ... ms, whose picture
waited ... for the GPU`.

**On the headset, 2026-12-25, 20:01 to 20:17**, both by turns on the same boot, nobody wearing it, a replayed head, two controllers, 104 Hz. "Before" is main's source;
both have the test hooks of `roomview-late.patch`. 25 s a scene in SteamVR's home, 30 over a stream; the ages are the picture's since its capture.

| Scene | | Blacks | Dark, of the time | New pictures a second | Age: median / 95 % / worst, ms | Longest between two taken, ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Home, one picture in 40 held back 260 ms (12 s) | before | 6 | 5.2 % | 22 | 75 / 256 / 357 | 319 |
| | now | 0 | 0 | 23 | 74 / 275 / 348 | 68 |
| Home, dashboard closed | before | 0 | 0 | 25 | 73 / 92 / 104 | 58 |
| | now | 0 | 0 | 25 | 72 / 91 / 113 | 68 |
| Home, dashboard open | before | 6 | 0.5 % | 13 | 161 / 243 / 369 | 240 |
| | now | 0 | 0 | 18 | 191 / 273 / 338 | 77 |
| Stream, dashboard closed | before | 18 | 7.6 % | 16 | 130 / 363 / 646 | 462 |
| | now | 0 | 0 | 22 | 112 / 390 / 615 | 116 |
| Stream, dashboard open, Steam in use | before, twice | 33, 29 | 25, 48 % | 6, 4 | 248 / 1008 / 1854, 363 / 1468 / 2140 | 1736, 1938 |
| | now, twice | 0, 0 | 0, 0 | 15, 15 | 270 / 389 / 530, 297 / 685 / 1071 | 116, 173 |

("Longest between two taken" counts a picture taken again. The lateness made by hand is the same before and now: one picture 260 ms late, black before, not now.)

What it cost the rest, before and now: the stream's pictures 100.8 and 101.6 a second with the dashboard closed, 98.6 and 95.4 against 98.2 and 96.6 with it open;
vrcompositor's frames, which hold the controllers, 33.3 and 34.0, then 29.3 and 25.9 against 28.0 and 26.4; in the home with the dashboard 103.5 and 103.0
(worst 6 s: 103.2 and 102.0). Nothing beyond what two runs of the same differ by, but for that last one.

**The kept picture's place**, head turned while it was kept (blocks for the cameras, against the dashboard in the same snapshot): turned by 7 degrees it moved 92 px and
the dashboard 88, region by region -2 to +6 px apart; tilted by 7, the same to the pixel in the two regions that can be compared; 3 cm aside, 14 px and 19, which depends on how far
each is. Fastened to the head it would not have moved: that is what a new picture of the blocks does, 0 px. While the head swings the test was wrong
(it compared with a picture taken at another angle); corrected in the tool, not run again.

**Dead end: the provider's threads real-time** (SCHED_RR 1), same scene, one run: 5 blacks, 125 ms in all, the stream at 93.3 pictures a second and vrcompositor at 21.8. Not kept.

**What is left is the GPU.** In the last scene a picture waits 160 to 170 ms for it in the median (its pose 16, the depth none, our own work 6), for a job that takes 6 ms alone. Before, one at a time, it was
115 ms, and then many were thrown away. So the room is 0.3 s behind what moves in it there, though not behind the head. Only a smaller job, or less beside it, shortens that.

## Notes moved from the to-do list (2026-11-08): Passthrough

History of measurements, fixes and open points as they were written in docs/todo.md (the to-do list until
2026-12-15; the open work is in the GitHub issues since).

- 2026-11-07 (user: view frozen, camera LEDs off): Meta's tracking stopped at 09:58:39, ~3 min after boot
  (q1trackd 0 valid samples, status 85 -> 0), right after "ProcessMaybeDead vrguardianservice/vrruntimeservice" and
  "MapDB: Deleting 3 corrupted entrees". Restarting the stack failed at first: sb-free's per-descriptor readlink
  loop outlasted the sensors HAL's start timeout (fixed: one find). `holo-android-tracking meta-on` (Monado after
  the stack, as at boot) brought it back. Same boot: udev helpers hung ~3 min and were killed (v4l_id on
  /dev/video1 = msm_jpegdma, scsi_id on sdb/sdd, libinput-device-group on the power key's event0), so event0 kept
  root 0600 and quest1-powerbutton/volkeys crash-looped (fixed by hand: udevadm trigger --action=add). Find what
  blocks them at boot and whether it is linked to the tracking loss (first boot of the devpts kernel).
  That boot the cameras never powered up either (trackingservice: "Timeout: (power: SLEEP) => (power: STANDBY)"
  every second from 09:56:20, so 3DoF only; restarting the stack did not help). The next boot, same kernel, was
  clean (6DoF, no udev stall): a boot race in the camera drivers, to catch again with its logs.
- Shake/tilt (user, 2026-11-06: only the camera image, "almost nauseating"): vrcompositor turned the capture-to-display
  rotation about the capture pose's position (the head 1.65 m above the floor), so every pitch or roll also moved the image.
  Fixed 2026-11-07 (ptprovider gives +144 as a rotation only; measured, docs/passthrough.md); checked worn 2026-11-12. Then
  Meta's depth engine through MrSystemServiceIPCServer instead of our fixed mesh (user's call).
- Regression (user, 2026-11-05 night): passthrough shakes a lot and tends to tilt when the head moves.
  Broken by that night's memory work; suspects, in order: the KGSL lazy rings (first-touch page faults in
  vrcompositor's 256 MB ring, kernel/kgsl-lazy.patch and the compat layer's hint), zram zstd (slower
  readback of swapped pages), loop0 direct I/O, the fakelogd filter (something reading Meta's logs?).
  Bisect by booting without each (an image without kgsl-lazy first).
- Goal (user, 2026-11-03): the cameras seen by SteamVR as a real camera, like on the Steam Frame:
  its settings adjustable in SteamVR, usable as normal passthrough and as the passthrough used to
  draw the boundary.
- 2026-11-03 night: SteamVR's 3D roomview works (docs/passthrough.md, "The 3D roomview works"): one
  bottom camera per eye, the image's edge stretched above the cameras' view, linear light (sRGB-encoded
  frames). Installed by `device/holo-passthrough.sh`: driver_quest1 in "props" mode
  (`/etc/quest1-camera`) and `q1-ptprovider.service` (with SteamVR; 7.5% of a core while shown,
  0.7% while hidden). Switched by vrcompositor itself: the dashboard's Room View (On = 3D) and eye
  button, the room setup (with no playspace it follows `camera.enableConstructRoomView`, set by
  `set_camera_roomview_enabled`). Test scripts in `src/camtap/roomview-test/` (`pt-undo.sh`
  restores the defaults; `pt-flow.sh`-style tests need no `trackedcam_test`).
- 2026-11-03 late, user feedback and fixes: eye button OK (Prop 2105); scale OK; shaking reduced (capture
  poses from Monado, frames without one dropped) - to recheck; left eye lower: fixed by the fisheye fit
  (to recheck); double click Menu/Oculus = toggle room view (vrcompositor bindings); Edge styles hidden and
  tint slider shown (props 2122 and 1062); the slider changes the colour (user, 2026-11-12).
- Later: depth from the bottom stereo pair (a per-frame depth mesh, like Meta's libmrengine) so near
  objects sit at their true depth (the fixed 3 m sphere and the 11 cm camera baseline make them wrong).

2026-11-12 (user): the cameras show as SteamVR's camera; double click toggles passthrough. SteamVR's camera test
still does not work (docs/todo.md).

## Notes moved from the to-do list (2026-12-05)

The entries of docs/todo.md for this area as they stood on 2026-12-05, kept here for their history; what was
left moved to the GitHub issues on 2026-12-15.

- Passthrough depth (on by default since 2026-11-17, docs/passthrough.md "Dense stereo depth"): much better since
  2026-12-01 (user; object edges left, Passthrough below), and it costs CPU while the roomview shows (~25 % of a core; no longer when hidden,
  2026-11-20); Meta's route (disparity from the Venus encoder's motion vectors) next.

- The headset lags when passthrough turns on for the first time (user, 2026-12-01). The compile stall behind it is
  gone (2026-12-01, docs/passthrough.md "First activation: the pipeline cache"): check it worn with the dashboard's
  button, after a SteamVR start (the first start after installing the layer fills the cache).

- Turning the room view on (2026-11-17, with the layer's pipeline memo: no freeze any more): a first fade, then a
  black flash and a second fade, then fine (user). Find what restarts it (vrcompositor's roomview log, q1-ptprovider).
- Passthrough sometimes goes black and comes back with its fade-in, as if turned off and on at once (user,
  2026-11-10, with desktop mode and a stream open: the CPU was saturated). q1-ptprovider logged no disable and
  vrcompositor no roomview restart then: catch it with `PT_DUMP=1` (record states once a second) while it happens. (Found 2026-12-25: "Black
  for a late picture", above.)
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

## 2026-12-18: one camera frame set in four dropped after a restart of Meta's stack

User, worn, after the mains frequency setting was changed a few times: "it is not 25 frames a second at all". Every
reader of the camera ring (the driver's depth, q1-ptprovider, test tools) dropped one frame set in four: the slot it read
was marked "being written" (odd sequence) while it was stable. A trackingservice stopped in the middle of a write (the
stack is stopped for each sleep and for a restart) had left one slot odd, and libq1camtap's `seq++` at the start and
the end of each write then flipped that slot the wrong way for good. Measured on the table with the room view on, at
30 frames a second from the cameras: the compositor took 22.4 frames a second, with gaps up to 97 ms (109 ms at 25).
camtap now sets the sequence (odd: `seq | 1`, then that plus one) instead of incrementing it. After the fix: 150 of 150
frame sets read, the compositor took 30.0 frames a second at 60 Hz (gaps up to 57 ms) and 25.0 at 50 Hz.

## The room in 3D on the PC: q1view (2026-12-21)

The user asked for a way to look at what the passthrough sees from anywhere, on the PC: the four cameras stitched on their
depth, in 3D, with a free camera. `tools/q1view` ([its README](../tools/q1view/README.md)) does it with what the headset
already publishes (the depth views, the capture poses, the camera ring) and the provider's own rays (the same model and
half pixel as `PixelRay`). Nothing runs on the headset unless it runs: a Python script goes over ssh at each start and ends
with the connection.

The first version drew the driver's depth views as they are, each camera's mesh whole: "it looks badly broken" (user).
Two cameras put a thing at two distances (the room view never draws that depth: it makes one surface of the four first),
and drawn whole over each other they made a speckle of both. It now does both steps as the headset: the surface
(`tools/q1view/surface.py`, `camera_surface.h` ported to numpy and checked against the header itself: at most 0.05 %
apart) and the stitching of `roomview_gpu.h` (the eye's order, a depth slice per camera, the 40-pixel fades, two rounds).

Two facts learnt on the way:
- The camera ring had pictures at 26-30 a second with the headset lying on a desk, nobody wearing it, panels off. The
  pipeline section's "frames flow only while the panels' TE runs" was true when it was written; it no longer is.
- The depth at the cameras' 30 a second (the room view marked shown, nothing else) took vrserver from 15 to 61 % of a
  core. That is the depth's cost while the room view is shown.

## The room view left on with the headset put down (2026-12-21)

A CPU census of the headset on the table, room view left on, panels off (not worn): vrserver had a thread at 59 % of a
core and q1-ptprovider took 14 %, for pictures nobody could see. vrcompositor still takes the provider's frames then, at
the 2 frames a second the compat layer holds it to (`quest1_display_present.c`), so the provider counted as read: it
marked `/dev/shm/quest1-roomview.shown` (the driver computed the depth 30 times a second) and drew every camera frame.

The provider now asks `roomview::Seen` ([roomview_seen.h](../src/camtap/roomview_seen.h)) four times a second: the room
view counts as seen while the panels are lit (no `/tmp/quest1-panels-off`) or while Steam Link VR streams
(`/tmp/quest1-streaming` fresh). Unseen, it leaves the file alone and draws at its idle pace, a frame every 1.5 s, as when
the room view is closed. Measured on the table, same boot: vrserver's depth thread gone (59 % to under 0.5 %), the
provider from 14 % to under 0.5 %. At the put-on, the driver's mesh still holds its last depth (camera.cpp keeps it while
hidden) and the depth comes back within half a second; the first frames the compositor shows may be up to 1.5 s old,
placed in the room by their capture pose. q1view's depth wake touches the file itself and is not affected.
`src/camtap/test_roomview_seen.cpp` checks the flag files' cases.

## 2026-12-22: camera slots read while they are written

The camera ring and the pose ring are read without a lock: the slot's sequence number is read before and after the copy. On
arm64 the second read may be done before the copy's own reads, unless a fence stands between them; it was missing in
`q1-ptprovider`, `camoverlay`, the tracked camera shim and the driver's camera and optical threads, and a writer lacked the
one after the odd number. A picture half of one frame and half of the next would have passed as whole (never seen as such).
`tests/test_seqlocks.py` lists every reader and writer. In `q1-ptprovider`, a GPU failure also left the process alive with
its picture stopped: it now ends and systemd starts it again.

## The dark view (2026-12-27)

A toggle, "Dark passthrough" (`driver_quest1/passthroughDark`, off by default), draws the room view from the CONTROLLER
frame sets, the ~40 us exposure Meta's tracking takes for the controllers' LEDs: the room is dark and the LEDs shine.
Tried on the headset the same day, worn, with a Touch and a Windows Mixed Reality controller: 25 new pictures a second, no error,
and the owner found nothing wrong. The return to the usual picture with the hands is only checked by the unit test
(`src/camtap/test_roomview_dark.cpp`).

- **Rings.** The driver writes the setting to `/tmp/quest1-passthrough-dark`. While it says `on`, `q1-ptprovider` wants
  the controllers' ring (`/dev/shm/quest1-ctlcams`) besides the head tracking's, and draws from it. It asks for it
  whether the room view shows or not, as for the other one, so camtap copies both while the setting is on.
- **Fallback.** These frame sets only come while Meta's tracking follows controllers. With none for 0.5 s (hands in use,
  no controller awake) the head tracking's pictures are drawn again, and the dark ones once they are back
  (`src/camtap/roomview_dark.h`).
- **Head pose.** The driver publishes the capture pose of each ring's frame sets, one thread per ring, into the same
  page: its 16 entries then span about half the time they did.
- **Depth.** It is still made from the head tracking's pictures: a dark picture takes the last one there is, without
  waiting, turned by the head's motion since.
- **Brightness.** No matching between the cameras (each gain is 1): there is little to compare in the dark pictures.

## Over a game of the headset's own (2026-12-29)

Worn: "in a game the room view and its depth lag too". Gorilla Tag, panels lit, nobody wearing it [M]:

- **The provider waited for a CPU.** It needs 9 % of one and had to wait for it 16 to 19 % of the time, once for 120 ms: a game's main and render threads are realtime (docs/quest-games.md, "A frame's time"), and it
  was an ordinary program. Its three threads that a picture waits for are `SCHED_FIFO` 2 now, with its unit's `LimitRTPRIO=2`. By turns in one run, its own work on the picture that took longest: 22 and 23 ms before, 2 to 4 now.
  The pictures were 25 a second before as after (the cameras' own rate in this room); the longest time without a new one 60 to 77 ms, 83 to 160 before.
- **The game under it was copied and mixed in all the same**, though the room hides all of it. `qs_room_over` (`quest1_scanout.c`) notes the room's draw: the game's picture is no longer copied then, and Monado puts the frame alone on the
  panels. 63 % of the GPU for 66 to 68. The play area's walls, which go with a game's picture, were under the room with it; vrcompositor draws them over the room now.

| Gorilla Tag, pictures a second | without the room view | with it |
| --- | --- | --- |
| before | 66 to 70 | 50 to 57 |
| now | 62 to 63 | 61 to 63 |

Each from one run, and the game's rate moves by 5 from one run to the next. **Tried and left out**: the room at half its size in a picture of its own, in the place of the game's, as behind a keyed stream: 54 for 67, as Monado's warp then took 27 % of the GPU for 16. What the room costs is its own draw (16 % of the GPU).

The depth is still waited for, 12 to 25 ms for the slowest picture: its thread, in vrserver, is an ordinary one (8 to 12 ms of CPU, 13 times a second). Tried: that thread at `SCHED_FIFO` 1, by turns in one run. It waited for a CPU 18 to 30 % of the time as an ordinary one, 0 and 26 % as a realtime one, the slowest picture waited 5 to 12 ms
for it either way and the game kept its rate (52 and 54): left as it is. Not checked worn, nor the walls over the room.

## Black after a sleep (2026-12-27)

A tester (0.1.0), then the development headset: put to sleep with the room view shown, the headset woke up with a black one. Tracking, dashboard and
controllers were fine, turning the room view off and on again changed nothing, and it lasted until SteamVR restarted. The cameras' pictures were
good all along, in the ring and in `q1-ptprovider`, and vrcompositor took them.

**The cause.** With no camera picture for 2 s, `q1-ptprovider` cleared the three bytes that tell vrcompositor to show the room view, and set them
again with the next picture. One of them, `state[4]`, is not "show": it says which kind of cameras to use. vrcompositor (2.19.3, 0x175718) compares it
with the one in use at each frame of a shown room view, and when they differ it frees all the records, lets go of the 14 images it imported and
imports the same ones again: a second "[CTrackedCamera] Late initialization successful" in its log, at the wake. From then on it draws black. What it still
reads by then is not known; at both sleeps looked into, the kernel logged GPU page faults of vrcompositor in that very second, at one address, but
none came in the bench below. With the room view hidden at the time of the pause nothing is compared, so nothing happened.

**The fix.** A pause clears `state[2]` ("show") alone (`src/camtap/roomview_show.h`). `test_roomview_show.cpp` plays vrcompositor's part.

**Measured** on the headset, not worn, panels at their lowest, room view on: the mean brightness of the left / right eye's picture, and how many times
vrcompositor's log says that it imported the images.

| | shown | cameras off 4 s | on again, 8 s | imports |
| --- | --- | --- | --- | --- |
| before | 122 / 140 | 2 / 2 | 19 / 18 | 2 |
| after | 123 / 140 | 24 / 19 | 123 / 140 | 1 |
| after, a second time | | | 124 / 141 | 1 |
| after, a real sleep of 7 s | 123 / 141 | | 146 / 164 | 1 |

Restarting `q1-ptprovider` with the room view shown is no such case: it brings pictures of its own, vrcompositor imports those, and the room is back
(122 / 140) as soon as the provider is, within 14 s. In the "before" case, once black, the room was still black 5 s after such a restart; it was
not looked at for longer.

Worn, the owner found it fixed the same night.
