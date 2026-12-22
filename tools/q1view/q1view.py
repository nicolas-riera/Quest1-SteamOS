#!/usr/bin/env python3
"""q1view: the headset's room as its passthrough sees it, in 3D on the PC, with a free camera.

The four tracking cameras' pictures, each laid on its own depth (the room view's depth engine: the driver's depth views,
docs/passthrough.md), stitched in one textured mesh in SteamVR's raw tracking space; and, frame set after frame set, a map
of the room in cells of 4 cm that stays as the head moves. A debugging and looking tool, nothing else.

    python tools/q1view/q1view.py                  # the headset on USB (root@192.168.77.1)
    python tools/q1view/q1view.py --host root@IP   # over Wi-Fi
    python tools/q1view/q1view.py --fake           # a made-up room, no headset

It opens http://127.0.0.1:8765 in the browser (WebGL 2). Python 3.8+ and the ssh of Windows (OpenSSH), nothing to
install. On the headset nothing is installed either: tools/q1view/headset_side.py goes over ssh and runs while this
program runs (under `timeout`, at most --minutes), reading the passthrough's shared memory: 4.7 % of a core (measured
2026-12-21). The depth: the driver computes it only while the room view is shown, so by default (--wake) the headset's side
marks it shown and the driver computes it all the same, at the cameras' 30 a second: vrserver went from 15 to 61 % of a
core. Both stop with this program; --no-wake leaves the depth to the room view.
Nothing is written on the PC: the pictures are private (AGENTS.md section 3), keep them off the repository.
"""

import argparse
import http.server
import json
import os
import struct
import subprocess
import sys
import threading
import time
import webbrowser

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import geometry  # noqa: E402
import headset_side  # noqa: E402

FRM = headset_side.FRAME_HEAD


def read_messages(stream):
    """(tag, payload) from a byte stream, until it ends."""
    while True:
        head = stream.read(8)
        if len(head) < 8:
            return
        n = struct.unpack("<I", head[4:])[0]
        payload = stream.read(n)
        if len(payload) < n:
            return
        yield head[:4], payload


def parse_frame(payload):
    """headset_side.pack_frame's fields: dict with depth (4 * VERTS ints) and pictures (four byte strings)."""
    v = FRM.unpack_from(payload)
    capture, flags, w, h, present, pose = v[0], v[1], v[2], v[3], v[4], v[5:17]
    at = FRM.size
    depth = struct.unpack_from("<%dH" % (4 * geometry.VERTS), payload, at)
    at += 4 * geometry.VERTS * 2
    pictures = [payload[at + k * w * h: at + (k + 1) * w * h] if present >> k & 1 else b"" for k in range(4)]
    return {"capture_ns": capture, "flags": flags, "w": w, "h": h, "present": present, "pose": pose, "depth": depth,
            "pictures": pictures}


def pad4(b):
    return b + bytes(-len(b) % 4)


class State:
    """What the browser reads: the latest frame and map, the status line."""

    def __init__(self, voxel):
        self.lock = threading.Lock()
        self.cams = None  # [(position, rays)] by camera id
        self.geom = None  # JSON for the browser: each camera's position and corner rays
        self.frame, self.seq = None, 0
        self.status = {"state": "starting"}
        self.map = geometry.VoxelMap(size=voxel)
        self.map_lock = threading.Lock()  # the source adds while the server reads
        self.map_on = True
        self.map_bytes, self.map_version = None, -1
        self.raw = False  # each camera's own depth instead of the headset's one surface
        self.surface, self.last_rot = None, None

    def set_calibration(self, cal):
        cams = sorted(cal["cams"], key=lambda c: c["id"]) if cal else []
        if [c["id"] for c in cams] != [0, 1, 2, 3]:
            self.status = {"state": "error", "missing": ["no camera calibration on the headset"]}
            return
        self.status = {"state": "computing the cameras' rays"}
        rays = [geometry.camera_rays(c) for c in cams]
        corners = [{"pos": list(pos), "corners": geometry.corner_rays(r), "centre": [c["cx"], c["cy"]]}
                   for (pos, r), c in zip(rays, cams)]
        try:
            import surface
            hs = surface.HeadSurface()
            hs.configure([[d if d is not None else (0.0, 0.0, 0.0) for d in r] for _, r in rays], [p for p, _ in rays])
        except ImportError:  # no numpy: each camera's own depth only
            hs = None
        with self.lock:
            self.cams = rays
            self.surface, self.last_rot = hs, None
            self.geom = json.dumps({"cams": corners, "cols": geometry.COLS, "rows": geometry.ROWS,
                                    "verts": geometry.VERTS}).encode()

    def add_frame(self, f):
        cams = self.cams
        if cams is None:
            return
        have = bool(f["flags"] & headset_side.DEPTH_VALID)
        pose = f["pose"] if f["flags"] & headset_side.POSE_FOUND else None
        if pose is None:
            return  # nowhere to put it
        depth, kind = f["depth"], "raw"
        if have and self.surface is not None:
            # the headset's one surface for the four (surface.py), turned with the head since the last frame set as
            # q1-ptprovider does: last^T now
            import numpy as np
            rot = np.array(pose, np.float32).reshape(3, 4)[:, :3]
            turn = None if self.last_rot is None else self.last_rot.T @ rot
            self.last_rot = rot
            v = np.array(depth, np.uint16).reshape(4, geometry.VERTS)
            self.surface.build([v[c] for c in range(4)], turn)
            if not self.raw:
                s = np.stack([self.surface.vertices(c) for c in range(4)])
                s[~self.surface.has] = 0  # beyond what any eye sees: no depth there, left out
                depth, kind = s.reshape(-1).tolist(), "surface"
        pts, dist = geometry.frame_points(cams, depth, pose, have)
        tris = geometry.triangles(dist, None if kind == "surface" else 1.3)
        idx = [i for t in tris for i in t]
        grays = geometry.vertex_grays(f["pictures"], f["w"], f["h"])
        if have and self.map_on:
            with self.map_lock:
                self.map.add(pts, dist, grays)
        meta = json.dumps({"capture_ns": f["capture_ns"], "depth": have, "kind": kind if have else "none",
                           "counts": [len(t) for t in tris],
                           "same_capture": bool(f["flags"] & headset_side.DEPTH_SAME_CAPTURE), "pose": list(pose),
                           "w": f["w"], "h": f["h"], "present": f["present"], "triangles": len(idx) // 3,
                           "map_cells": len(self.map.cells), "map_full": self.map.full}).encode()
        out = [struct.pack("<I", len(meta)), pad4(meta), struct.pack("<%df" % len(pts), *pts),
               struct.pack("<I", len(idx)), struct.pack("<%dI" % len(idx), *idx)]  # by camera, counts in meta
        out += [p if len(p) == f["w"] * f["h"] else bytes(f["w"] * f["h"]) for p in f["pictures"]]
        with self.lock:
            self.frame = b"".join(out)
            self.seq += 1

    def map_payload(self):
        with self.lock:
            if self.map_bytes is not None and self.map_version == self.map.version:
                return self.map_bytes
        with self.map_lock:
            version = self.map.version
            xyz, grays = self.map.points()
        b = struct.pack("<I", len(grays)) + struct.pack("<%df" % len(xyz), *xyz) + grays
        with self.lock:
            self.map_bytes, self.map_version = b, version
        return b


def run_headset(args, state):
    """ssh to the headset with headset_side.py on stdin; its messages into state, until it ends."""
    with open(os.path.join(HERE, "headset_side.py"), "rb") as f:
        script = f.read()
    remote = "timeout %d python3 -u - --step %d --fps %g --max-seconds %d%s" % (
        args.minutes * 60 + 30, args.step, args.fps, args.minutes * 60, " --wake" if args.wake else "")
    cmd = ["ssh", "-o", "ConnectTimeout=8", "-o", "BatchMode=yes", "-o", "ServerAliveInterval=5", args.host, remote]
    state.status = {"state": "connecting to " + args.host}
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    state.proc = p
    p.stdin.write(script)
    p.stdin.close()
    for tag, payload in read_messages(p.stdout):
        if tag == b"CAL ":
            state.set_calibration(json.loads(payload.decode() or "null"))
        elif tag == b"MSG ":
            st = json.loads(payload.decode())
            st["state"] = "connected"
            if state.status.get("state") != "error":
                state.status = st
        elif tag == b"FRM ":
            state.add_frame(parse_frame(payload))
    err = p.stderr.read().decode(errors="replace").strip().splitlines()
    p.wait()
    state.status = {"state": "disconnected", "missing": err[-3:] or ["the headset's side ended"]}


def run_fake(args, state):
    import fake
    state.status = {"state": "fake headset: computing the cameras' rays"}
    hs = fake.FakeHeadset()
    state.set_calibration(hs.cal)
    t0 = time.monotonic()
    while True:
        t = time.monotonic() - t0
        pose, depth, pictures, w, h = hs.frame(t)
        state.add_frame({"capture_ns": int(t * 1e9), "flags": headset_side.DEPTH_VALID | headset_side.POSE_FOUND |
                         headset_side.DEPTH_SAME_CAPTURE, "w": w, "h": h, "present": 15, "pose": pose,
                         "depth": depth, "pictures": pictures})
        state.status = {"state": "fake headset", "missing": []}
        time.sleep(0.05)


def handler(state):
    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def send(self, code, body, kind="application/octet-stream"):
            self.send_response(code)
            self.send_header("Content-Type", kind)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            # the room's camera pictures: not for a web page whose own name was made to point here (DNS rebinding)
            if self.headers.get("Host", "").rpartition(":")[0] not in ("127.0.0.1", "localhost"):
                return self.send(403, b"")
            path, _, query = self.path.partition("?")
            q = dict(kv.split("=", 1) for kv in query.split("&") if "=" in kv)
            if path == "/":
                with open(os.path.join(HERE, "viewer.html"), "rb") as f:
                    self.send(200, f.read(), "text/html; charset=utf-8")
            elif path == "/status":
                self.send(200, json.dumps(state.status).encode(), "application/json")
            elif path == "/geom":
                self.send(200, state.geom, "application/json") if state.geom else self.send(204, b"")
            elif path == "/frame":
                after = int(q.get("after", "-1"))
                end = time.monotonic() + 1.0
                while state.seq <= after and time.monotonic() < end:
                    time.sleep(0.005)
                with state.lock:
                    seq, frame = state.seq, state.frame
                if frame is None or seq <= after:
                    self.send(204, b"")
                else:
                    self.send(200, struct.pack("<I", seq) + frame)
            elif path == "/map":
                self.send(200, state.map_payload())
            elif path == "/map/clear":
                with state.map_lock:
                    state.map.clear()
                self.send(200, b"{}", "application/json")
            elif path == "/raw":
                state.raw = q.get("v", "0") == "1"
                self.send(200, b"{}", "application/json")
            elif path == "/map/on":
                state.map_on = q.get("v", "1") == "1"
                self.send(200, b"{}", "application/json")
            else:
                self.send(404, b"")

    return H


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--host", default="root@192.168.77.1", help="the headset over ssh (default: USB)")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--step", type=int, default=2, help="pictures: one pixel in STEP each way (2: 320 x 240)")
    ap.add_argument("--fps", type=float, default=10, help="frame sets a second at most")
    ap.add_argument("--minutes", type=int, default=60, help="the headset's side stops after this")
    ap.add_argument("--no-wake", dest="wake", action="store_false",
                    help="leave the depth to the room view (computed only while it is shown)")
    ap.add_argument("--voxel", type=float, default=0.04, help="the map's cell, in metres")
    ap.add_argument("--fake", action="store_true", help="a made-up room, no headset")
    ap.add_argument("--no-browser", action="store_true")
    args = ap.parse_args()
    state = State(args.voxel)
    state.proc = None
    server = http.server.ThreadingHTTPServer(("127.0.0.1", args.port), handler(state))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = "http://127.0.0.1:%d/" % args.port
    print("q1view: %s (Ctrl+C to stop)" % url)
    if not args.no_browser:
        webbrowser.open(url)
    try:
        if args.fake:
            run_fake(args, state)
        else:
            run_headset(args, state)
            print("q1view: %s" % "; ".join(state.status.get("missing", [])))
            while True:  # the page stays readable after the headset goes
                time.sleep(1)
    except KeyboardInterrupt:
        pass
    finally:
        if state.proc and state.proc.poll() is None:
            state.proc.terminate()
        server.shutdown()


if __name__ == "__main__":
    main()
