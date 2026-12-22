"""q1view's headset side: sent over ssh by q1view.py and run from stdin (`python3 -u - ARGS`), never installed.

It only reads what the passthrough already publishes in shared memory (src/steamvr-quest1/quest1_camera_ring.h):
  /dev/shm/quest1-depth-views     each camera's depth, from the driver (camera_views.h), the room view's own
  /dev/shm/quest1-capture-poses   the head pose at each frame set's capture, from the driver
  /dev/shm/quest1-cameras         the four tracking cameras' pictures (camtap's ring)
and writes it to stdout for the PC, at most --fps frames a second, the pictures cut to one pixel in --step each way.

The one thing it changes: the driver computes the depth only while the room view is shown (q1-ptprovider dates
/dev/shm/quest1-roomview.shown). With --wake the script dates that file too, once a second, so that the depth is there with
the room view hidden; it never creates it (a root-owned file there could not be written by q1-ptprovider any more). The
driver stops 2 s after the script does.

It ends with the PC: when the ssh connection goes, its next write fails (a status message goes every second), and
q1view.py starts it under `timeout`.

Messages on stdout: a 4-byte tag, a little-endian uint32 length, the payload.
  CAL   JSON: the four cameras' calibration (the fields of camera_calibration_v2.json that q1-ptprovider reads)
  FRM   one frame set: FRAME_HEAD, then the depth (4 x VERTS uint16, by camera id), then four pictures (w x h bytes each)
  MSG   JSON: rates and what is missing
"""

import json
import mmap
import os
import struct
import sys
import time

VIEWS = "/dev/shm/quest1-depth-views"
POSES = "/dev/shm/quest1-capture-poses"
RING = "/dev/shm/quest1-cameras"
SHOWN = "/dev/shm/quest1-roomview.shown"
CALIBS = ("/persist/calibration/camera_calibration_v2.json", "/run/q1track/calibration/camera_calibration_v2.json")

STEP, COLS, ROWS = 8, 640 // 8 + 1, 480 // 8 + 1
VERTS = COLS * ROWS
VIEWS_MAGIC, POSES_MAGIC, RING_MAGIC = 0x32433151, 0x50433151, 0x52433151
VIEWS_HEAD = 24  # magic, seq, valid, pad, capture_mono_ns
VIEWS_SIZE = VIEWS_HEAD + 4 * VERTS * 2
POSE_AT, POSE_SIZE, POSE_COUNT = 8, 64, 16
SLOT_AT, SLOT_SIZE, CAM_AT, CAM_SIZE = 32, 168, 40, 32
FRAME_HEADSET = 2

# capture_mono_ns, flags, picture width and height, the cameras present (bit per id), raw_from_head (3 x 4, row-major)
FRAME_HEAD = struct.Struct("<qIHHI12f")
DEPTH_VALID, DEPTH_SAME_CAPTURE, POSE_FOUND = 1, 2, 4


def message(tag, payload):
    return tag + struct.pack("<I", len(payload)) + payload


def pack_frame(capture_ns, flags, w, h, present, pose, depth, pictures):
    """depth: 4 * VERTS * 2 bytes; pictures: four byte strings of w * h (empty for a camera that is not there)."""
    body = [FRAME_HEAD.pack(capture_ns, flags, w, h, present, *pose), depth]
    body += [p if len(p) == w * h else bytes(w * h) for p in pictures]
    return message(b"FRM ", b"".join(body))


def calibration():
    """The four cameras' calibration, or None."""
    for path in CALIBS:
        try:
            with open(path) as f:
                root = json.load(f)
        except (OSError, ValueError):
            continue
        cams = []
        for e in root.get("CameraCalibration", []):
            try:
                cid = int(e["Id"])
                proj, dist = e["Projection"]["Coefficients"], e["Distortion"]["Coefficients"]
                m, size = e["DeviceFromCamera"], e.get("ImageSize", [640, 480])
                cams.append({"id": cid, "f": float(proj[0]), "cx": float(proj[1]), "cy": float(proj[2]),
                             "k": [float(x) for x in dist[:6]], "p": [float(x) for x in dist[6:8]],
                             "m": [float(x) for x in m[:16]], "w": int(size[0]), "h": int(size[1])})
            except (KeyError, ValueError, TypeError, IndexError):
                continue
        if cams:
            return {"cams": cams}
    return None


class Shm:
    """A read-only map of one shared memory file, opened again when the file is made anew."""

    def __init__(self, path, size):
        self.path, self.size, self.map, self.ino, self.checked = path, size, None, None, 0.0

    def get(self, now):
        if now - self.checked > 2:
            self.checked = now
            try:
                st = os.stat(self.path)
            except OSError:
                st = None
            if st is None or st.st_ino != self.ino or st.st_size < self.size:
                if self.map is not None:
                    self.map.close()
                self.map, self.ino = None, None
                if st is not None and st.st_size >= max(self.size, 1):
                    try:
                        fd = os.open(self.path, os.O_RDONLY)
                        try:
                            self.map = mmap.mmap(fd, 0, prot=mmap.PROT_READ)
                            self.ino = st.st_ino
                        finally:
                            os.close(fd)
                    except OSError:
                        self.map = None
        return self.map


def u32(m, at):
    return struct.unpack_from("<I", m, at)[0]


def read_views(m):
    """(valid, capture_ns, depth bytes), or None while the driver writes it."""
    if u32(m, 0) != VIEWS_MAGIC:
        return None
    s0 = u32(m, 4)
    if s0 & 1:
        return None
    valid, capture = u32(m, 8), struct.unpack_from("<q", m, 16)[0]
    depth = m[VIEWS_HEAD:VIEWS_SIZE]
    return (valid, capture, depth) if u32(m, 4) == s0 else None


def find_pose(m, capture):
    if m is None or u32(m, 0) != POSES_MAGIC:
        return None
    for i in range(POSE_COUNT):
        at = POSE_AT + i * POSE_SIZE
        s0 = u32(m, at)
        if s0 & 1 or struct.unpack_from("<q", m, at + 8)[0] != capture:
            continue
        pose = struct.unpack_from("<12f", m, at + 16)
        if u32(m, at) == s0:
            return pose
    return None


def ring_slots(m):
    """[(capture_ns, slot index)] of the stable HEADSET frame sets, newest first."""
    if m is None or u32(m, 0) != RING_MAGIC:
        return []
    out = []
    for i in range(min(u32(m, 12), 4)):
        at = SLOT_AT + i * SLOT_SIZE
        if u32(m, at) & 1 or u32(m, at + 4) != FRAME_HEADSET:
            continue
        out.append((struct.unpack_from("<q", m, at + 16)[0], i))
    return sorted(out, reverse=True)


def read_pictures(m, slot, step):
    """(capture_ns, present bits, w, h, four pictures) of one slot cut to every step-th pixel, or None if overwritten."""
    header_size, slot_bytes = u32(m, 8), u32(m, 16)
    at = SLOT_AT + slot * SLOT_SIZE
    s0 = u32(m, at)
    capture = struct.unpack_from("<q", m, at + 16)[0]
    w, h = 640 // step, 480 // step
    pics, present = [b"", b"", b"", b""], 0
    for k in range(min(u32(m, at + 32), 4)):
        ca = at + CAM_AT + k * CAM_SIZE
        ok, cid, cw, chh, stride, off = struct.unpack_from("<6I", m, ca)
        if not ok or cid > 3 or cw != 640 or chh != 480:
            continue
        base = header_size + slot * slot_bytes + off
        pics[cid] = b"".join(m[base + y * stride: base + y * stride + w * step: step] for y in range(0, h * step, step))
        present |= 1 << cid
    if u32(m, at) != s0 or s0 & 1:
        return None
    return capture, present, w, h, pics


def main(argv):
    step, fps, wake, max_s = 2, 15.0, False, 3600.0
    args = list(argv)
    while args:
        a = args.pop(0)
        if a == "--step":
            step = max(1, min(8, int(args.pop(0))))
        elif a == "--fps":
            fps = max(1.0, min(30.0, float(args.pop(0))))
        elif a == "--wake":
            wake = True
        elif a == "--max-seconds":
            max_s = float(args.pop(0))
    out = sys.stdout.buffer
    cal = calibration()
    out.write(message(b"CAL ", json.dumps(cal).encode()))
    out.flush()
    views, poses, ring = Shm(VIEWS, VIEWS_SIZE), Shm(POSES, POSE_AT + POSE_COUNT * POSE_SIZE), Shm(RING, SLOT_AT + 4 * SLOT_SIZE)
    start = last_sent = last_status = last_wake = time.monotonic()
    last_depth_capture = last_ring_capture = 0
    depth_at = ring_at = 0.0
    sent = depth_new = ring_new = 0
    while time.monotonic() - start < max_s:
        time.sleep(0.01)
        now = time.monotonic()
        if wake and now - last_wake >= 1:
            last_wake = now
            try:
                os.utime(SHOWN)  # an existing file's date only (never created here)
            except OSError:
                pass
        vm, pm, rm = views.get(now), poses.get(now), ring.get(now)
        v = read_views(vm) if vm is not None else None
        slots = ring_slots(rm)
        if slots and slots[0][0] != last_ring_capture:
            last_ring_capture, ring_at = slots[0][0], now
            ring_new += 1
        new_depth = v is not None and v[1] != last_depth_capture and v[1] != 0
        if new_depth:
            last_depth_capture, depth_at = v[1], now
            depth_new += 1
        depth_live = v is not None and v[0] and now - depth_at < 0.5
        if now - last_sent >= 1.0 / fps and (new_depth or (not depth_live and slots and now - ring_at < 0.2)):
            # the depth's own frame set when it is live (its pose and its pictures); else the newest pictures alone
            capture = v[1] if depth_live or not slots else slots[0][0]
            flags = DEPTH_VALID if depth_live else 0
            slot = next((i for c, i in slots if c == capture), None)
            if slot is None and slots:
                slot = slots[0][1]
            pics = read_pictures(rm, slot, step) if slot is not None else None
            if pics is None:
                pics = (0, 0, 640 // step, 480 // step, [b"", b"", b"", b""])
            elif depth_live and pics[0] == capture:
                flags |= DEPTH_SAME_CAPTURE
            pose = find_pose(pm, capture) or find_pose(pm, pics[0])
            if pose is not None:
                flags |= POSE_FOUND
            depth = v[2] if depth_live else bytes(4 * VERTS * 2)
            out.write(pack_frame(capture, flags, pics[2], pics[3], pics[1], pose or (0.0,) * 12, depth, pics[4]))
            out.flush()
            last_sent = now
            sent += 1
        if now - last_status >= 1:
            span = now - last_status
            missing = []
            if rm is None:
                missing.append("no camera ring: Meta's tracking service (camtap) is not running")
            elif now - ring_at > 1:
                missing.append("no camera pictures: the panels are off (put the headset on or cover its proximity sensor)")
            if vm is None:
                missing.append("no depth file: the SteamVR driver has not run the room view's depth yet")
            elif not depth_live and now - ring_at <= 1:
                missing.append("no depth: SteamVR not running, the room view's depth setting off" +
                               ("" if wake else ", or the room view hidden (q1view --wake)"))
            st = {"sent_fps": round(sent / span, 1), "camera_fps": round(ring_new / span, 1),
                  "depth_fps": round(depth_new / span, 1), "missing": missing, "calibrated": cal is not None}
            out.write(message(b"MSG ", json.dumps(st).encode()))
            out.flush()
            last_status, sent, depth_new, ring_new = now, 0, 0, 0


if __name__ == "__main__":
    try:
        main(sys.argv[1:])
    except (BrokenPipeError, KeyboardInterrupt):
        pass
