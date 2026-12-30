#!/usr/bin/python3
# mkrendermodel.py <SteamVR runtime dir> <driver dir>: the Touch controllers' render models (rendermodels/quest1_controller*,
# picked by controllers.cpp when present), copies of SteamVR's with three changes.
# Each has the part "status", without which SteamVR left the controllers' icons at its panels' corner (statusmesh.py).
# The Quest 1's right one has the Oculus logo on its Oculus button. SteamVR's oculus_quest_controller_right texture has the menu button's glyph (three
# bars, as on the left controller) where the right controller's Oculus button is. This redraws
# only that glyph in the copy's texture: the bars are painted over with the button face around them, and the logo
# is taken from SteamVR's Quest 2 controller (oculus_quest2_controller_right, its Oculus button), at the same size
# relative to the button, in the bars' colour. Nothing else changes: same meshes, animations and specular map.
# Their colour textures are 1024x1024 for SteamVR's 2048x2048 (texture_small): SteamVR keeps both controllers' uncompressed, with their mip levels,
# 21.5 MB of GPU memory each that no swap takes, all the time. At 2048 the Quest 1's have 5.2 to 12.6 texels for each mm of the controller, 8.6 for the
# median of its surface (2026-12-27, from its mesh); an eye's 1500 pixels over its ~94 degrees are 2.3 to a mm at 30 cm, so the GPU reads the 1024
# level there anyway.
# Made on the headset from the installed SteamVR: none of Valve's files are in this repository.
# Pure Python (no PIL on Holo): PNG decode and encode with zlib.
import json, os, re, shutil, struct, sys, zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import statusmesh  # noqa: E402 (next to this file)

# SteamVR's model (less its _left or _right), and ours
MODELS = (("oculus_quest_controller", "quest1_controller"), ("oculus_quest2_controller", "quest1_controller2"),
          ("oculus_quest_plus_controller", "quest1_controller3"))
LOGO_NAME = "oculus_quest2_controller_right"


def png_read(path):
    d = open(path, "rb").read()
    assert d[:8] == b"\x89PNG\r\n\x1a\n", path
    pos, idat, w, plte = 8, [], None, None
    while pos < len(d):
        n, t = struct.unpack(">I4s", d[pos:pos + 8])
        body = d[pos + 8:pos + 8 + n]
        if t == b"IHDR":
            w, h, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
            assert depth == 8 and ctype in (2, 3, 6) and not interlace, "8-bit RGB(A) or palette, not interlaced"
            bpp = {2: 3, 3: 1, 6: 4}[ctype]
        elif t == b"PLTE":
            plte = body
        elif t == b"IDAT":
            idat.append(body)
        pos += 12 + n
    raw = zlib.decompress(b"".join(idat))
    stride = w * bpp
    rows, prev = [], bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]
        cur = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        if f == 1:
            for i in range(bpp, stride):
                cur[i] = (cur[i] + cur[i - bpp]) & 255
        elif f == 2:
            cur = bytearray((a + b) & 255 for a, b in zip(cur, prev))
        elif f == 3:
            for i in range(stride):
                left = cur[i - bpp] if i >= bpp else 0
                cur[i] = (cur[i] + ((left + prev[i]) >> 1)) & 255
        elif f == 4:
            for i in range(stride):
                a = cur[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                cur[i] = (cur[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(cur)
        prev = cur
    if plte:  # palette images (the logo's source) come back as RGB
        rows = [bytearray(b"".join(plte[i * 3:i * 3 + 3] for i in r)) for r in rows]
        bpp = 3
    return w, h, bpp, rows


def png_write(path, w, h, bpp, rows):
    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xffffffff)
    raw = b"".join(b"\0" + bytes(r) for r in rows)
    hdr = struct.pack(">IIBBBBB", w, h, 8, 2 if bpp == 3 else 6, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", hdr) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def _linear():
    """sRGB's 256 levels as 0..16383 of light, and back."""
    to = [int(16383 * (c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4) + 0.5) for c in (i / 255 for i in range(256))]
    back = bytes(int(255 * (12.92 * c if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055) + 0.5) for c in (i / 16383 for i in range(16384)))
    return to, back


def halve(w, h, bpp, rows):
    """Half the width and height, each pixel the mean light of four, as the GPU's own next mip level."""
    to, back = _linear()
    out = []
    for y in range(0, h - 1, 2):
        new = bytearray(w // 2 * bpp)
        for k in range(bpp):
            a, b = rows[y][k::bpp], rows[y + 1][k::bpp]
            four = zip(a[::2], a[1::2], b[::2], b[1::2])
            if k == 3:  # alpha is no colour
                new[k::bpp] = bytes((p + q + r + s + 2) >> 2 for p, q, r, s in four)
            else:
                new[k::bpp] = bytes(back[(to[p] + to[q] + to[r] + to[s] + 2) >> 2] for p, q, r, s in four)
        out.append(new)
    return w // 2, h // 2, bpp, out


def png_size(path):
    with open(path, "rb") as f:
        return struct.unpack(">II", f.read(24)[16:])


TEXTURE_MAX = 1024


def texture_small(model_dir):
    """The colour textures that the model's materials name, at most TEXTURE_MAX wide and high."""
    names = set()
    for f in os.listdir(model_dir):
        if f.endswith(".mtl"):
            with open(os.path.join(model_dir, f), encoding="latin-1") as g:
                names.update(re.findall(r"(?m)^map_Kd\s+(\S+\.png)\s*$", g.read()))
    for name in sorted(names):
        p = os.path.join(model_dir, name)
        try:  # (one that can't be read stays as it is: the model is good without this)
            if min(png_size(p)) <= TEXTURE_MAX:
                continue
            pic = png_read(p)
            while min(pic[:2]) > TEXTURE_MAX:
                pic = halve(*pic)
        except (OSError, ValueError, AssertionError, IndexError, KeyError, struct.error, zlib.error) as e:
            print("texture %s kept as it is: %s: %s" % (name, type(e).__name__, e), file=sys.stderr)
            continue
        png_write(p, *pic)


def uv_box(obj):
    us, vs = [], []
    for line in open(obj):
        if line.startswith("vt "):
            u, v = map(float, line.split()[1:3])
            us.append(u)
            vs.append(v)
    return min(us), max(us), min(vs), max(vs)


def face_width(rows, bpp, x0, x1, cx, cy):
    """The button face's width along row cy, from the centre cx: lighter than the dark ring around it."""
    lum = lambda x: sum(rows[cy][x * bpp:x * bpp + 3]) / 3
    vals = sorted(lum(x) for x in range(x0, x1))
    dark, face = vals[0], [v for v in vals if v < 100][len([v for v in vals if v < 100]) // 2]
    thr = (dark + face) / 2
    a = b = cx
    while a > x0 and lum(a - 1) > thr:
        a -= 1
    while b < x1 - 1 and lum(b + 1) > thr:
        b += 1
    return b - a + 1


def redraw_button(w, h, bpp, rows, box, logo):
    u0, u1, v0, v1 = box
    x0, x1 = int(u0 * w), int(u1 * w) + 1
    y0, y1 = int((1 - v1) * h), int((1 - v0) * h) + 1
    px = lambda x, y: rows[y][x * bpp:x * bpp + 3]
    lum = lambda c: (c[0] + c[1] + c[2]) / 3
    # the glyph: the bright pixels on the button face
    bright = [(x, y) for y in range(y0, y1) for x in range(x0, x1) if lum(px(x, y)) > 100]
    assert len(bright) > 50, "no glyph found on the button"
    gx0, gx1 = min(x for x, _ in bright), max(x for x, _ in bright)
    gy0, gy1 = min(y for _, y in bright), max(y for _, y in bright)
    ink = [sum(px(x, y)[k] for x, y in bright) // len(bright) for k in range(3)]
    # the logo, scaled by the ratio of the two button faces' widths in their textures, centred on the glyph
    lface, alpha = logo
    cxf, cyf = (gx0 + gx1 + 1) / 2, (gy0 + gy1 + 1) / 2
    scale = face_width(rows, bpp, x0, x1, int(cxf), int(cyf)) / lface
    sw, sh = len(alpha[0]), len(alpha)
    # paint the glyph over, in a box holding the glyph and the logo (2 px margin): each pixel blends the face
    # colours at the box's edges
    m = 2
    bx0 = min(gx0, int(cxf - sw * scale / 2)) - m
    bx1 = max(gx1, int(cxf + sw * scale / 2) + 1) + m
    by0 = min(gy0, int(cyf - sh * scale / 2)) - m
    by1 = max(gy1, int(cyf + sh * scale / 2) + 1) + m
    left = {y: px(bx0 - 1, y) for y in range(by0, by1 + 1)}
    right = {y: px(bx1 + 1, y) for y in range(by0, by1 + 1)}
    top = {x: px(x, by0 - 1) for x in range(bx0, bx1 + 1)}
    bottom = {x: px(x, by1 + 1) for x in range(bx0, bx1 + 1)}
    face = {}
    for y in range(by0, by1 + 1):
        ty = (y - by0 + 1) / (by1 - by0 + 2)
        for x in range(bx0, bx1 + 1):
            tx = (x - bx0 + 1) / (bx1 - bx0 + 2)
            c = [((1 - tx) * left[y][k] + tx * right[y][k] + (1 - ty) * top[x][k] + ty * bottom[x][k]) / 2
                 for k in range(3)]
            face[x, y] = c
            rows[y][x * bpp:x * bpp + 3] = bytes(int(v + 0.5) for v in c)
    # the logo
    for y in range(by0, by1 + 1):
        for x in range(bx0, bx1 + 1):
            # this pixel's centre in the logo mask (bilinear)
            fx = (x + 0.5 - cxf) / scale + sw / 2 - 0.5
            fy = (y + 0.5 - cyf) / scale + sh / 2 - 0.5
            ix, iy = int(fx // 1), int(fy // 1)
            if ix < -1 or iy < -1 or ix >= sw or iy >= sh:
                continue
            tx, ty = fx - ix, fy - iy
            at = lambda i, j: alpha[j][i] if 0 <= i < sw and 0 <= j < sh else 0.0
            a = ((1 - tx) * (1 - ty) * at(ix, iy) + tx * (1 - ty) * at(ix + 1, iy) +
                 (1 - tx) * ty * at(ix, iy + 1) + tx * ty * at(ix + 1, iy + 1))
            if a > 0:
                c = face[x, y]
                rows[y][x * bpp:x * bpp + 3] = bytes(int(c[k] + (ink[k] - c[k]) * a + 0.5) for k in range(3))


def logo_mask(runtime):
    """The Quest 2 controller's Oculus logo: its coverage (0..1) per pixel, cropped to the logo."""
    d = os.path.join(runtime, "resources", "rendermodels", LOGO_NAME)
    w, h, bpp, rows = png_read(os.path.join(d, LOGO_NAME + ".png"))
    u0, u1, v0, v1 = uv_box(os.path.join(d, LOGO_NAME + "_button_menu.obj"))
    x0, x1, y0, y1 = int(u0 * w), int(u1 * w) + 1, int((1 - v1) * h), int((1 - v0) * h) + 1
    lum = lambda x, y: sum(rows[y][x * bpp:x * bpp + 3]) / 3
    # face and logo levels around the button's centre: the median (the face, finely striped) and the brightest
    cx, cy = (x0 + x1) // 2, (y0 + y1) // 2
    r = (x1 - x0) // 4
    vals = sorted(lum(x, y) for y in range(cy - r, cy + r) for x in range(cx - r, cx + r))
    face, ink = vals[len(vals) // 2], vals[-len(vals) // 20]
    assert ink - face > 60, "no logo found on the Quest 2 button"
    cov = lambda v: 0.0 if v < 0.08 else min(v, 1.0)  # the face's stripes stay out
    a = [[cov((lum(x, y) - face) / (ink - face)) for x in range(cx - r, cx + r)]
         for y in range(cy - r, cy + r)]
    # crop to the logo, centred on its bounds
    ys = [j for j, row in enumerate(a) if max(row) > 0.05]
    xs = [i for i in range(2 * r) if max(row[i] for row in a) > 0.05]
    m = 1
    a = [row[xs[0] - m:xs[-1] + 1 + m] for row in a[ys[0] - m:ys[-1] + 1 + m]]
    return face_width(rows, bpp, x0, x1, cx, cy), a


def make(runtime, driver, src_name, name):
    src = os.path.join(runtime, "resources", "rendermodels", src_name)
    dst = os.path.join(driver, "resources", "rendermodels", name)
    tmp = dst + ".tmp"
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    for f in os.listdir(src):
        shutil.copyfile(os.path.join(src, f), os.path.join(tmp, f.replace(src_name, name)))
    for f in os.listdir(tmp):  # the files a mesh and a material name
        if f.endswith((".obj", ".mtl")):
            p = os.path.join(tmp, f)
            with open(p, encoding="latin-1", newline="") as g:
                s = g.read()
            with open(p, "w", encoding="latin-1", newline="") as g:
                g.write(re.sub(r"(?m)^(mtllib|map_\w+|bump|norm)([^\r\n]*)", lambda m: m.group(0).replace(src_name, name), s))
    with open(os.path.join(tmp, name + ".json")) as f:
        model = json.loads(f.read().replace(src_name, name))
    with open(os.path.join(tmp, model["components"]["body"]["filename"]), encoding="latin-1") as f:
        body = f.read()
    statusmesh.add(tmp, model, *(re.search(r"(?m)^%s\s+(\S+)" % k, body).group(1) for k in ("mtllib", "usemtl")))
    with open(os.path.join(tmp, name + ".json"), "w") as f:
        json.dump(model, f, indent=4)
    if name == "quest1_controller_right":
        tex = os.path.join(tmp, "right_diff.png")
        w, h, bpp, pixels = png_read(tex)
        redraw_button(w, h, bpp, pixels, uv_box(os.path.join(tmp, "button_enter.obj")), logo_mask(runtime))
        png_write(tex, w, h, bpp, pixels)
    texture_small(tmp)
    shutil.rmtree(dst, ignore_errors=True)
    os.rename(tmp, dst)
    print("render model", dst)


def main():
    failed = 0
    for src, name in MODELS:
        for hand in ("_left", "_right"):
            try:  # (one that SteamVR no longer has, or has changed: the driver then takes SteamVR's)
                make(sys.argv[1], sys.argv[2], src + hand, name + hand)
            except (OSError, ValueError, KeyError, AttributeError, AssertionError) as e:
                print("render model %s%s: %s: %s" % (name, hand, type(e).__name__, e), file=sys.stderr)
                failed += 1
    return 1 if failed == 2 * len(MODELS) else 0


if __name__ == "__main__":
    sys.exit(main())
