"""src/steamvr-quest1/mkwmrmodel.py: a WebXR input profile's glTF to a SteamVR render model (WMR controllers).

A small glTF made here stands for the immersive-web files: a body, a trigger that turns 20 degrees about -x, a
thumbstick on a shaft tilted 35 degrees forward, a pointing pose; node transforms as matrices (as in the real files).
"""
import importlib.util
import json
import math
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "src", "steamvr-quest1", "mkwmrmodel.py")


def load():
    spec = importlib.util.spec_from_file_location("mkwmrmodel", SRC)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def rot_matrix(axis, deg, t=(0, 0, 0)):
    """a glTF column-major 4x4: rotation about axis by deg, then translation t"""
    x, y, z = axis
    n = math.sqrt(x * x + y * y + z * z)
    x, y, z = x / n, y / n, z / n
    c, s = math.cos(math.radians(deg)), math.sin(math.radians(deg))
    r = [[c + x * x * (1 - c), x * y * (1 - c) - z * s, x * z * (1 - c) + y * s],
         [y * x * (1 - c) + z * s, c + y * y * (1 - c), y * z * (1 - c) - x * s],
         [z * x * (1 - c) - y * s, z * y * (1 - c) + x * s, c + z * z * (1 - c)]]
    return [r[0][0], r[1][0], r[2][0], 0, r[0][1], r[1][1], r[2][1], 0, r[0][2], r[1][2], r[2][2], 0, t[0], t[1], t[2], 1]


def png_bytes(m, tmp, rows):
    """a 2x2 RGB PNG made with mkrendermodel's writer"""
    f = os.path.join(str(tmp), "x.png")
    m.png_write(f, 2, 2, 3, [bytearray(r) for r in rows])
    d = open(f, "rb").read()
    os.remove(f)
    return d


def make_glb(path, pngs):
    """pngs: base colour, occlusion (red channel), emissive"""
    # one triangle, used by every mesh
    pos = struct.pack("<9f", 0, 0, 0, 0.01, 0, 0, 0, 0.01, 0)
    nrm = struct.pack("<9f", 0, 0, 1, 0, 0, 1, 0, 0, 1)
    uv = struct.pack("<6f", 0, 0, 1, 0, 0, 1)
    idx = struct.pack("<3H", 0, 1, 2) + b"\0\0"
    blob = pos + nrm + uv + idx
    views = [{"buffer": 0, "byteOffset": 0, "byteLength": 36}, {"buffer": 0, "byteOffset": 36, "byteLength": 36},
             {"buffer": 0, "byteOffset": 72, "byteLength": 24}, {"buffer": 0, "byteOffset": 96, "byteLength": 6}]
    for png in pngs:
        views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": len(png)})
        blob += png
    acc = [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"},
           {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"},
           {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC2"},
           {"bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR"}]
    prim = {"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3, "material": 0}
    shaft = (0, 0.819152, -0.573576)  # tilted 35 degrees forward (-z)
    ax = (0, -0.573576, -0.819152)  # the stick's x turn (as the reference controller's file)
    nodes = [
        {"name": "test_right", "children": [1, 2, 7, 13]},
        {"name": "BODY_NODE", "mesh": 0},
        {"name": "xr_standard_trigger", "children": [3, 4, 5]},
        {"name": "xr_standard_trigger_pressed_min", "matrix": rot_matrix((1, 0, 0), 0, (0, -0.015, -0.046))},
        {"name": "xr_standard_trigger_pressed_max", "matrix": rot_matrix((-1, 0, 0), 20, (0, -0.015, -0.046))},
        {"name": "xr_standard_trigger_pressed_value", "matrix": rot_matrix((1, 0, 0), 0, (0, -0.015, -0.046)),
         "children": [6]},
        {"name": "TRIGGER_MESH", "mesh": 0},
        {"name": "xr_standard_thumbstick", "children": [8, 9, 10, 11]},
        {"name": "xr_standard_thumbstick_xaxis_pressed_min", "matrix": rot_matrix(ax, -20, (-0.028, -0.004, -0.034))},
        {"name": "xr_standard_thumbstick_xaxis_pressed_max", "matrix": rot_matrix(ax, 20, (-0.028, -0.004, -0.034))},
        {"name": "xr_standard_thumbstick_yaxis_pressed_min", "matrix": rot_matrix((1, 0, 0), -20, (-0.028, -0.004, -0.034))},
        {"name": "xr_standard_thumbstick_yaxis_pressed_max", "matrix": rot_matrix((1, 0, 0), 20, (-0.028, -0.004, -0.034)),
         "children": [12]},
        {"name": "STICK_MESH", "mesh": 0},
        {"name": "POINTING_POSE", "matrix": rot_matrix((1, 0, 0), -35, (0, -0.0236, -0.0796))},
    ]
    js = {"asset": {"version": "2.0"}, "scenes": [{"nodes": [0]}], "scene": 0, "nodes": nodes,
          "meshes": [{"primitives": [prim]}], "accessors": acc, "bufferViews": views,
          "buffers": [{"byteLength": len(blob)}],
          "images": [{"bufferView": 4 + i, "mimeType": "image/png"} for i in range(len(pngs))],
          "textures": [{"source": i} for i in range(len(pngs))],
          "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "metallicRoughnessTexture": {"index": 1}},
                         "occlusionTexture": {"index": 1}, "emissiveTexture": {"index": 2}}]}
    j = json.dumps(js).encode()
    j += b" " * (-len(j) % 4)
    blob += b"\0" * (-len(blob) % 4)
    out = struct.pack("<4sII", b"glTF", 2, 12 + 8 + len(j) + 8 + len(blob))
    out += struct.pack("<I4s", len(j), b"JSON") + j + struct.pack("<I4s", len(blob), b"BIN\0") + blob
    open(path, "wb").write(out)
    assert shaft  # documents the shaft the frame below must find


def profile():
    def resp(base, prop):
        return {"componentProperty": prop, "states": ["default"], "valueNodeProperty": "transform",
                "valueNodeName": base + "_value", "minNodeName": base + "_min", "maxNodeName": base + "_max"}
    comps = {"xr-standard-trigger": {"type": "trigger", "rootNodeName": "xr_standard_trigger",
                                     "visualResponses": {"xr_standard_trigger_pressed": resp("xr_standard_trigger_pressed", "button")}},
             "xr-standard-thumbstick": {"type": "thumbstick", "rootNodeName": "xr_standard_thumbstick",
                                        "visualResponses": {
                                            "xr_standard_thumbstick_xaxis_pressed": resp("xr_standard_thumbstick_xaxis_pressed", "xAxis"),
                                            "xr_standard_thumbstick_yaxis_pressed": resp("xr_standard_thumbstick_yaxis_pressed", "yAxis")}}}
    return {"layouts": {"right": {"rootNodeName": "test_right", "components": comps}}}


def test_convert(tmp_path):
    m = load()
    # base: black plastic, one dark grey, one light pixel; occlusion: full, half, full, full; emissive: one LED
    base = png_bytes(m, tmp_path, [[0, 0, 0, 20, 20, 20], [100, 100, 100, 0, 0, 0]])
    occl = png_bytes(m, tmp_path, [[255, 120, 0, 128, 120, 0], [255, 120, 0, 255, 120, 0]])
    emis = png_bytes(m, tmp_path, [[0, 0, 0, 0, 0, 0], [0, 0, 0, 250, 250, 240]])
    src = tmp_path / "src"
    src.mkdir()
    make_glb(str(src / "microsoft-mixed-reality-right.glb"), [base, occl, emis])
    (src / "microsoft-mixed-reality.profile.json").write_text(json.dumps(profile()))
    out = tmp_path / "out"
    out.mkdir()
    placed = []
    m.statusmesh.add = lambda folder, desc, z: (placed.append(z), desc["components"].__setitem__("status", {}))
    name, comps = m.convert(str(src), "reference", "right", str(out))
    assert name == "quest1_wmr_reference_right"
    d = out / name
    desc = json.loads((d / (name + ".json")).read_text())
    c = desc["components"]
    assert "status" in c and placed == [m.STATUS_Z]
    assert set(c) >= {"body", "trigger", "thumbstick", "tip", "openxr_aim", "openxr_grip"}
    # the baked texture: max(base, 52 x occlusion), the emissive LEDs over it
    w, h, bpp, rows = m.png_read(str(d / "texture.png"))
    assert (w, h, bpp) == (2, 2, 3)
    assert list(rows[0]) == [52, 52, 52, 26, 26, 26]  # black plastic lifted to grey; half occluded: half the grey
    assert list(rows[1]) == [100, 100, 100, 250, 250, 240]  # a light pixel kept; the LED drawn
    assert "map_Kd texture.png" in (d / "material.mtl").read_text()
    # trigger: 20 degrees about -x, at its pivot
    t = c["trigger"]["motion"]
    assert t["type"] == "rotate" and t["trigger_path"] == "/input/trigger"
    assert abs(t["value_mapping"][1] - 20) < 0.01
    assert abs(t["axis"][0] + 1) < 1e-4 and abs(t["axis"][1]) < 1e-4 and abs(t["axis"][2]) < 1e-4
    assert all(abs(a - b) < 1e-6 for a, b in zip(t["pivot"], (0, -0.015, -0.046)))
    # stick: its frame is turned -35 degrees about x (the shaft leans forward), SteamVR's +-20 degrees
    s = c["thumbstick"]["motion"]
    assert s["type"] == "joystick" and s["component_path"] == "/input/joystick"
    assert abs(s["rotate_xyz"][0] + 35) < 0.05 and s["rotate_xyz"][1:] == [0.0, 0.0]
    assert s["joystick_rotation_x"] == [20.0, -20.0] and s["joystick_rotation_y"] == [20.0, -20.0]
    assert all(abs(a - b) < 1e-6 for a, b in zip(s["center"], (-0.028, -0.004, -0.034)))
    # the aim pose from POINTING_POSE
    aim = c["openxr_aim"]["component_local"]
    assert abs(aim["rotate_xyz"][0] + 35) < 0.05 and abs(aim["origin"][2] + 0.0796) < 1e-6
    # the moving parts' geometry is in their own OBJ, at rest, with glTF's v flipped
    trig = (d / "TRIGGER.obj").read_text().splitlines()
    verts = [tuple(map(float, line.split()[1:])) for line in trig if line.startswith("v ")]
    assert verts[0] == (0.0, -0.015, -0.046)
    uvs = [tuple(map(float, line.split()[1:])) for line in trig if line.startswith("vt ")]
    assert uvs[0] == (0.0, 1.0) and uvs[2] == (0.0, 0.0)
    assert any(line.startswith("f 1/1/1 2/2/2 3/3/3") for line in trig)
    body = (d / "BODY.obj").read_text()
    assert "v 0.010000 0.000000 0.000000" in body


def test_trackpad_and_buttons(tmp_path):
    """the pad's frame from its press direction (same sign as the stick's), a translate for a press"""
    m = load()
    # press 0.6 mm along the pad's -normal, the pad tilted 35 degrees forward like the stick
    d = (0, -0.6e-3 * 0.819152, 0.6e-3 * 0.573576)
    mo = m.translate_motion(d, "/input/application_menu/click", 1)
    assert mo["type"] == "translate" and abs(mo["value_mapping"][1] - 0.0006) < 1e-9
    assert abs(mo["axis"][1] + 0.819152) < 1e-5
    ny = m.norm(tuple(-v for v in d))
    assert abs(math.degrees(math.atan2(ny[2], ny[1])) + 35) < 0.01


if __name__ == "__main__":
    import tempfile, pathlib
    with tempfile.TemporaryDirectory() as t:
        test_convert(pathlib.Path(t))
    print("ok")
    sys.exit(0)
