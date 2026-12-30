#!/usr/bin/python3
# mkwmrmodel.py <dir> <rendermodels dir>: SteamVR render models of the three Windows Mixed Reality controllers (the
# reference design, Samsung Odyssey, HP Reverb G2; left and right), made from the immersive-web WebXR input profiles
# (@webxr-input-profiles/assets, MIT licence, Copyright 2019 Amazon): <dir> holds their <profile>-<hand>.glb and
# <profile>.profile.json (tools/build-native.sh downloads them, pinned in wmr-models.txt). Writes
# <rendermodels dir>/quest1_wmr_<kind>_<hand>/: one OBJ per part (the body and each moving part), the base colour
# texture only (SteamVR's own WMR models look matt; the glTF's metal/roughness maps are left out), and the JSON with
# SteamVR's animations ("motion"), the same ones as SteamVR's WMR models: trigger and grip rotate, the buttons move in,
# the stick tilts (joystick), the trackpad tilts where it is pressed (trackpad).
# The colour: the glTF's base colour is near black for the plastic (mean 0 of 255 on the reference model, 33 on the
# G2's); its grey comes from physically based lighting, which SteamVR's render models do not have (the user saw them
# black, 2026-12-18). SteamVR's own WMR models use a baked texture whose plastic is 32-63 of 255 (95 % of it). So the
# texture written here is max(base colour, GREY x ambient occlusion), and the emissive map (the LEDs, small white dots)
# is drawn over it.
# The profile's min/max nodes give each moving part's pivot, axis and range. All in the model's frame (/pose/raw), which
# is WebXR's grip space; the aim pose is the glTF's POINTING_POSE node (components openxr_aim and tip).
# Pure Python (Holo has no PIL nor numpy).
import json, math, os, shutil, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkrendermodel import png_read, png_write  # noqa: E402 (pure-Python PNG, next to this file)
import statusmesh  # noqa: E402

MODELS = {"reference": "microsoft-mixed-reality", "odyssey": "samsung-odyssey", "g2": "hp-mixed-reality"}
STATUS_Z = 0.035  # metres: the handle's top, between the menu button and its end (statusmesh.py)
TRACKPAD_TILT = 7.0  # degrees at the pad's edge when pressed there (SteamVR's WMR trackpads)
GREY = 52  # the plastic's baked grey (SteamVR's WMR models: 32-63 of 255), times the ambient occlusion


# --- glTF ---------------------------------------------------------------------------------------------------------

def load_glb(path):
    d = open(path, "rb").read()
    magic, version, _ = struct.unpack_from("<4sII", d, 0)
    assert magic == b"glTF" and version == 2, path
    pos, js, binary = 12, None, b""
    while pos < len(d):
        n, kind = struct.unpack_from("<I4s", d, pos)
        body = d[pos + 8:pos + 8 + n]
        if kind == b"JSON":
            js = json.loads(body)
        elif kind == b"BIN\0":
            binary = body
        pos += 8 + n
    return js, binary


COMP_FMT = {5120: "b", 5121: "B", 5122: "h", 5123: "H", 5125: "I", 5126: "f"}
TYPE_N = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}


def accessor(js, binary, i):
    a = js["accessors"][i]
    bv = js["bufferViews"][a["bufferView"]]
    fmt, n = COMP_FMT[a["componentType"]], TYPE_N[a["type"]]
    size = struct.calcsize("<" + fmt)
    stride = bv.get("byteStride") or size * n
    base = bv.get("byteOffset", 0) + a.get("byteOffset", 0)
    out = []
    for k in range(a["count"]):
        v = struct.unpack_from("<%d%s" % (n, fmt), binary, base + k * stride)
        out.append(v if n > 1 else v[0])
    return out


# 4x4 matrices as row lists; vectors as tuples
def mat_from_node(nd):
    if "matrix" in nd:
        m = nd["matrix"]  # column-major
        return [[m[c * 4 + r] for c in range(4)] for r in range(4)]
    t = nd.get("translation", [0, 0, 0])
    x, y, z, w = nd.get("rotation", [0, 0, 0, 1])
    s = nd.get("scale", [1, 1, 1])
    r = [[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
         [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
         [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]
    return [[r[i][0] * s[0], r[i][1] * s[1], r[i][2] * s[2], t[i]] for i in range(3)] + [[0, 0, 0, 1]]


def mul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(4)) for j in range(4)] for i in range(4)]


def apply(m, v, w=1.0):
    return tuple(m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2] + m[i][3] * w for i in range(3))


def norm(v):
    n = math.sqrt(sum(x * x for x in v))
    return tuple(x / n for x in v) if n > 1e-12 else (0.0, 0.0, 0.0)


def rot3(m):
    """the rotation part of a 4x4 (columns normalised: the models have no shear)"""
    cols = [norm((m[0][c], m[1][c], m[2][c])) for c in range(3)]
    return [[cols[c][r] for c in range(3)] for r in range(3)]


def axis_angle(ra, rb):
    """the rotation taking frame ra to rb (3x3, world): its axis and angle in degrees (rb = R * ra)"""
    rt = [[ra[j][i] for j in range(3)] for i in range(3)]
    r = [[sum(rb[i][k] * rt[k][j] for k in range(3)) for j in range(3)] for i in range(3)]
    c = max(-1.0, min(1.0, (r[0][0] + r[1][1] + r[2][2] - 1) / 2))
    ang = math.degrees(math.acos(c))
    axis = norm((r[2][1] - r[1][2], r[0][2] - r[2][0], r[1][0] - r[0][1]))
    return axis, ang


def euler_x(m3):
    """rotate_xyz of a rotation that turns about x only (the sticks and pads of all three models)"""
    ang = math.degrees(math.atan2(m3[2][1], m3[1][1]))
    if abs(m3[0][1]) > 0.02 or abs(m3[0][2]) > 0.02 or abs(m3[1][0]) > 0.02:
        print("mkwmrmodel: warning: a frame that is not a rotation about x, rotate_xyz approximated", file=sys.stderr)
    return [round(ang, 4), 0.0, 0.0]


class Model:
    def __init__(self, glb):
        self.js, self.bin = load_glb(glb)
        nodes = self.js["nodes"]
        self.parent = {}
        for i, nd in enumerate(nodes):
            for c in nd.get("children", []):
                self.parent[c] = i
        self.by_name = {}
        for i, nd in enumerate(nodes):
            if nd.get("name") and nd["name"] not in self.by_name:
                self.by_name[nd["name"]] = i

    def world(self, i):
        m = mat_from_node(self.js["nodes"][i])
        while i in self.parent:
            i = self.parent[i]
            m = mul(mat_from_node(self.js["nodes"][i]), m)
        return m

    def ancestors(self, i):
        out = [i]
        while i in self.parent:
            i = self.parent[i]
            out.append(i)
        return out

    def node(self, name):
        return self.by_name.get(name)


# --- the components and their motions ----------------------------------------------------------------------------

def rotate_motion(mdl, resp, path_key, path, extra):
    a, b = mdl.world(mdl.node(resp["minNodeName"])), mdl.world(mdl.node(resp["maxNodeName"]))
    axis, ang = axis_angle(rot3(a), rot3(b))
    m = {"type": "rotate"}
    m.update(extra)
    m[path_key] = path
    m["pivot"] = [round(x, 6) for x in (a[0][3], a[1][3], a[2][3])]
    m["axis"] = [round(x, 6) for x in axis]
    m["value_mapping"] = [0.0, round(ang, 4)]
    return m


def press_delta(mdl, lo, hi):
    a, b = mdl.world(mdl.node(lo)), mdl.world(mdl.node(hi))
    return (b[0][3] - a[0][3], b[1][3] - a[1][3], b[2][3] - a[2][3])


def translate_motion(delta, path, button):
    n = math.sqrt(sum(x * x for x in delta))
    return {"type": "translate", "controller_button": button, "pressed_path": path,
            "value_mapping": [0.0, round(n, 6)], "axis": [round(x, 6) for x in norm(delta)]}


def components(mdl, profile, kind, hand):
    """{component name: (root node index or None, motion or None)}"""
    layout = profile["layouts"][hand]
    out = {}
    for key, comp in layout["components"].items():
        resp = comp.get("visualResponses", {})
        root = mdl.node(comp["rootNodeName"])
        if root is None and resp:  # the G2's parts are under other names (SELECT, GRASP...): the min node's parent
            root = mdl.parent.get(mdl.node(next(iter(resp.values()))["minNodeName"]))
        if key == "xr-standard-trigger":
            r = resp["xr_standard_trigger_pressed"]
            out["trigger"] = (root, rotate_motion(mdl, r, "trigger_path", "/input/trigger",
                                                  {"controller_axis": 1, "controller_axis_component": 0}))
        elif key == "xr-standard-squeeze":
            r = resp["xr_standard_squeeze_pressed"]
            if kind == "g2":  # an analog grip
                m = rotate_motion(mdl, r, "trigger_path", "/input/grip", {"controller_axis": 2, "controller_axis_component": 0})
            else:
                m = rotate_motion(mdl, r, "pressed_path", "/input/grip/click", {"controller_button": 2})
            out["handgrip"] = (root, m)
        elif key == "xr-standard-thumbstick":
            rx, ry = resp["xr_standard_thumbstick_xaxis_pressed"], resp["xr_standard_thumbstick_yaxis_pressed"]
            ax, _ = axis_angle(rot3(mdl.world(mdl.node(rx["minNodeName"]))), rot3(mdl.world(mdl.node(rx["maxNodeName"]))))
            ay, _ = axis_angle(rot3(mdl.world(mdl.node(ry["minNodeName"]))), rot3(mdl.world(mdl.node(ry["maxNodeName"]))))
            # SteamVR turns the stick about its frame's z for x and about its x for y, from +20 deg at -1 to -20 at +1
            # (SteamVR's oculus_quest2 models: joystick_rotation_x/y [20, -20]). WebXR's x max is right, so a turn of
            # +40 deg about ax from -1 to +1: the frame's z is -ax. WebXR's y max is towards the user (+1 = back),
            # SteamVR's +1 is forward: the frame's x is ay. Its y (the stick's shaft) is z cross x.
            z, x = norm(tuple(-c for c in ax)), ay
            y = norm((z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]))
            frame = [[x[0], y[0], z[0]], [x[1], y[1], z[1]], [x[2], y[2], z[2]]]
            c = mdl.world(mdl.node(rx["minNodeName"]))
            m = {"type": "joystick", "controller_axis": 2, "component_path": "/input/joystick",
                 "center": [round(c[i][3], 6) for i in range(3)], "rotate_xyz": euler_x(frame),
                 "joystick_rotation_x": [20.0, -20.0], "joystick_rotation_y": [20.0, -20.0]}
            p = resp.get("xr_standard_thumbstick_pressed")
            if p:
                m["press_translate"] = [round(v, 6) for v in press_delta(mdl, p["minNodeName"], p["maxNodeName"])]
            out["thumbstick"] = (root, m)
        elif key == "xr-standard-touchpad":
            p = resp["xr_standard_touchpad_pressed"]
            d = press_delta(mdl, p["minNodeName"], p["maxNodeName"])
            # the pad's frame: its normal is where a press does not go (-d), turned about x only
            ny = norm(tuple(-v for v in d))
            ang = math.degrees(math.atan2(ny[2], ny[1]))  # rotate_xyz x turns (0, 1, 0) into (0, cos, sin)
            c = mdl.world(mdl.node(p["minNodeName"]))
            out["trackpad"] = (root, {"type": "trackpad", "controller_axis": 0, "component_path": "/input/trackpad",
                                      "center": [round(c[i][3], 6) for i in range(3)], "rotate_xyz": [round(ang, 4), 0.0, 0.0],
                                      "press_rotation_x": [TRACKPAD_TILT, -TRACKPAD_TILT],
                                      "press_rotation_y": [TRACKPAD_TILT, -TRACKPAD_TILT],
                                      "press_translate": [round(v, 6) for v in d]})
        elif key.endswith("-button") and len(key) == len("a-button"):
            letter = key[0]
            r = resp["%s_button_pressed" % letter]
            out["button_" + letter] = (root, translate_motion(press_delta(mdl, r["minNodeName"], r["maxNodeName"]),
                                                              "/input/%s/click" % letter, 7 if letter in "ax" else 1))
    # the Windows and menu buttons of the reference and Odyssey models (named nodes, not in the profile)
    for name, comp, path, button in (("HOME", "system_button", "/input/system/click", 0),
                                     ("MENU", "menu_button", "/input/application_menu/click", 1)):
        i = mdl.node(name)
        if i is None:
            continue
        # PRESSED / UNPRESSED, with a suffix in the G2's file (PRESSED.003)
        kids = {(mdl.js["nodes"][c].get("name") or "").split(".")[0]: c for c in mdl.js["nodes"][i].get("children", [])}
        if "PRESSED" in kids and "UNPRESSED" in kids:
            a, b = mdl.world(kids["UNPRESSED"]), mdl.world(kids["PRESSED"])
            delta = tuple(b[k][3] - a[k][3] for k in range(3))
            out[comp] = (i, translate_motion(delta, path, button))
    return out


# --- writing -------------------------------------------------------------------------------------------------------

def texture(js, binary, ref, tmpdir):
    """a material's texture (glTF texture reference) decoded: (w, h, bpp, rows), or None"""
    if not ref:
        return None
    img = js["images"][js["textures"][ref["index"]]["source"]]
    assert img.get("mimeType") == "image/png", "PNG textures"
    bv = js["bufferViews"][img["bufferView"]]
    tmp = os.path.join(tmpdir, ".texture.tmp.png")
    with open(tmp, "wb") as f:
        f.write(binary[bv.get("byteOffset", 0):bv.get("byteOffset", 0) + bv["byteLength"]])
    try:
        return png_read(tmp)
    finally:
        os.remove(tmp)


def bake(base, occl, emis):
    """RGB rows: max(base, GREY * occlusion) per channel, then max with the emissive colour (the LEDs)"""
    w, h, bpp, rows = base
    same = lambda t: t and t[0] == w and t[1] == h
    occl = occl if same(occl) else None
    emis = emis if same(emis) else None
    out = []
    for y in range(h):
        r = rows[y]
        o = occl[3][y] if occl else None
        e = emis[3][y] if emis else None
        line = bytearray(w * 3)
        for x in range(w):
            g = GREY * o[x * occl[2]] // 255 if o else GREY  # occlusion: the red channel
            for k in range(3):
                v = max(r[x * bpp + k], g)
                if e:
                    v = max(v, e[x * emis[2] + k])
                line[x * 3 + k] = v
        out.append(line)
    return out


def write_obj(path, mtl_name, prims):
    """prims: [(positions, normals, uvs, indices)] already in the model's frame"""
    lines = ["# made by mkwmrmodel.py from the immersive-web WebXR input profiles (MIT)", "mtllib " + mtl_name, "usemtl mat"]
    base = 1
    faces = []
    for pos, nrm, uv, idx in prims:
        lines += ["v %.6f %.6f %.6f" % p for p in pos]
        lines += ["vn %.5f %.5f %.5f" % n for n in nrm]
        lines += ["vt %.5f %.5f" % (t[0], 1.0 - t[1]) for t in uv]  # glTF's v grows downwards
        for k in range(0, len(idx) - 2, 3):
            a, b, c = idx[k] + base, idx[k + 1] + base, idx[k + 2] + base
            faces.append("f %d/%d/%d %d/%d/%d %d/%d/%d" % (a, a, a, b, b, b, c, c, c))
        base += len(pos)
    lines += faces
    with open(path, "w", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def convert(src, kind, hand, outroot):
    prof_name = MODELS[kind]
    mdl = Model(os.path.join(src, "%s-%s.glb" % (prof_name, hand)))
    profile = json.load(open(os.path.join(src, "%s.profile.json" % prof_name)))
    name = "quest1_wmr_%s_%s" % (kind, hand)
    out = os.path.join(outroot, name)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    js, binary = mdl.js, mdl.bin
    # the texture: the base colour lifted to SteamVR's grey where it is darker, the LEDs (emissive) over it
    mat = js["materials"][0]
    base = texture(js, binary, mat["pbrMetallicRoughness"].get("baseColorTexture"), out)
    occl = texture(js, binary, mat.get("occlusionTexture"), out)
    emis = texture(js, binary, mat.get("emissiveTexture"), out)
    png_write(os.path.join(out, "texture.png"), base[0], base[1], 3, bake(base, occl, emis))
    with open(os.path.join(out, "material.mtl"), "w", newline="\n") as f:
        f.write("newmtl mat\nKa 0 0 0\nKd 1 1 1\nKs 0 0 0\nNs 1\nillum 1\nmap_Kd texture.png\n")
    comps = components(mdl, profile, kind, hand)
    owner = {}  # component root node -> component name
    for cname, (root, _) in comps.items():
        if root is not None:
            owner[root] = cname
    # every mesh node to the component whose root is its nearest owned ancestor, else the body
    geom = {}
    for i, nd in enumerate(js["nodes"]):
        if "mesh" not in nd:
            continue
        cname = next((owner[a] for a in mdl.ancestors(i) if a in owner), "body")
        m = mdl.world(i)
        for prim in js["meshes"][nd["mesh"]]["primitives"]:
            if prim.get("mode", 4) != 4:
                continue
            at = prim["attributes"]
            pos = [apply(m, p) for p in accessor(js, binary, at["POSITION"])]
            nrm = [norm(apply(m, n, 0.0)) for n in accessor(js, binary, at["NORMAL"])]
            uv = accessor(js, binary, at["TEXCOORD_0"])
            idx = accessor(js, binary, prim["indices"]) if "indices" in prim else list(range(len(pos)))
            geom.setdefault(cname, []).append((pos, nrm, uv, idx))
    desc = {"components": {}}
    for cname in ["body"] + sorted(c for c in geom if c != "body"):
        fn = cname.upper() + ".obj"
        write_obj(os.path.join(out, fn), "material.mtl", geom[cname])
        entry = {"filename": fn}
        if cname in comps and comps[cname][1]:
            entry["motion"] = comps[cname][1]
        desc["components"][cname] = entry
    statusmesh.add(out, desc, STATUS_Z)
    # the poses SteamVR and OpenXR apps take from the model
    pp = mdl.node("POINTING_POSE")
    aim = {"origin": [0.0, 0.0, 0.0], "rotate_xyz": [0.0, 0.0, 0.0]}
    if pp is not None:
        w = mdl.world(pp)
        aim = {"origin": [round(w[i][3], 6) for i in range(3)], "rotate_xyz": euler_x(rot3(w))}
    desc["components"]["tip"] = {"component_local": aim}
    desc["components"]["openxr_aim"] = {"component_local": aim}
    desc["components"]["openxr_grip"] = {"component_local": {"origin": [0.0, 0.0, 0.0], "rotate_xyz": [0.0, 0.0, 0.0]}}
    with open(os.path.join(out, name + ".json"), "w", newline="\n") as f:
        json.dump(desc, f, indent=1)
    return name, sorted(desc["components"])


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: mkwmrmodel.py <dir with the WebXR profiles' files> <rendermodels dir>")
    for kind in MODELS:
        for hand in ("left", "right"):
            name, comps = convert(sys.argv[1], kind, hand, sys.argv[2])
            print("mkwmrmodel: %s: %s" % (name, " ".join(comps)))


if __name__ == "__main__":
    main()
