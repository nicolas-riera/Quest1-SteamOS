#!/usr/bin/python3
# mkicon.py <SteamVR runtime dir> <out.png> [<mkrendermodel.py>]: the icon of our quick menu tab, a white Oculus logo on
# a transparent background, 64 px wide. Made on the headset from the user's own SteamVR files (the Oculus logo of the
# Quest 2 controller's texture, cut out by mkrendermodel.logo_mask, the same code that paints the logo on the Quest 1
# controller's render model): the texture is Meta/Valve artwork, so neither it nor any image derived from it is in this
# repository. If the texture is missing or unreadable, a plain logo-like shape drawn here is used instead.
# Pure Python (no PIL on Holo).
import importlib.util, os, sys

W = 64


def load_render_model_tools(path):
    spec = importlib.util.spec_from_file_location("mkrendermodel", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def resample(a, width):
    """Area-average a coverage mask (rows of 0..1 floats) down (or up) to `width` px wide, same aspect."""
    sh, sw = len(a), len(a[0])
    s = sw / width
    height = max(1, round(sh / s))
    out = []
    for y in range(height):
        row = []
        for x in range(width):
            x0, x1 = int(x * s), max(int(x * s) + 1, int((x + 1) * s + 0.999))
            y0, y1 = int(y * s), max(int(y * s) + 1, int((y + 1) * s + 0.999))
            v = n = 0
            for j in range(y0, min(y1, sh)):
                for i in range(x0, min(x1, sw)):
                    v += a[j][i]
                    n += 1
            row.append(v / n if n else 0.0)
        out.append(row)
    return out


def drawn_logo():
    """The fallback: a rounded rectangle ring with a notch in its bottom edge, as the Oculus logo is, 4x4 supersampled."""
    h, r, ring = 36, 16.0, 5.0
    n = 4

    def inside(px, py, x0, y0, x1, y1, rad):
        cx = min(max(px, x0 + rad), x1 - rad)
        cy = min(max(py, y0 + rad), y1 - rad)
        return (px - cx) ** 2 + (py - cy) ** 2 <= rad * rad

    out = []
    for y in range(h):
        row = []
        for x in range(W):
            hit = 0
            for sy in range(n):
                for sx in range(n):
                    px, py = x + (sx + 0.5) / n, y + (sy + 0.5) / n
                    on = (inside(px, py, 0, 0, W, h, r) and
                          not inside(px, py, ring, ring, W - ring, h - ring, r - ring))
                    if on and abs(px - W / 2) < 7 and py > h - ring - 7:  # the notch
                        on = False
                    hit += on
            row.append(hit / (n * n))
        out.append(row)
    return out


def main():
    runtime, out = sys.argv[1], sys.argv[2]
    tools = sys.argv[3] if len(sys.argv) > 3 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "steamvr-quest1", "mkrendermodel.py")
    try:
        rm = load_render_model_tools(tools)
        _, mask = rm.logo_mask(runtime)
        a, src = resample(mask, W), "the Quest 2 controller texture"
        assert max(max(r) for r in a) > 0.3
    except Exception as e:  # missing file, other Steam version, ...: still give the menu an icon
        print("mkicon: texture not usable (%s: %s), drawing the plain logo" % (type(e).__name__, e), file=sys.stderr)
        a, src = drawn_logo(), "drawn"
    # trim the empty margins, so the logo is centred in whatever box the menu gives the icon
    ys = [j for j, r in enumerate(a) if max(r) > 0.04]
    xs = [i for i in range(len(a[0])) if max(r[i] for r in a) > 0.04]
    a = [r[xs[0]:xs[-1] + 1] for r in a[ys[0]:ys[-1] + 1]]
    rows = []
    for r in a:
        b = bytearray()
        for v in r:
            b += bytes((255, 255, 255, int(min(1.0, max(0.0, v)) * 255 + 0.5)))
        rows.append(b)
    tmp = out + ".tmp"
    png_write(tmp, len(rows[0]) // 4, len(rows), rows)
    os.replace(tmp, out)
    drawn = out + ".drawn"  # marks the plain fallback, so q1-qam.service makes the real one once the textures exist
    if src == "drawn":
        open(drawn, "w").close()
    elif os.path.exists(drawn):
        os.remove(drawn)
    print("icon", out, "(%s, %dx%d)" % (src, len(rows[0]) // 4, len(rows)))


def png_write(path, w, h, rows):
    import struct, zlib

    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xffffffff)
    raw = b"".join(b"\0" + bytes(r) for r in rows)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


if __name__ == "__main__":
    main()
