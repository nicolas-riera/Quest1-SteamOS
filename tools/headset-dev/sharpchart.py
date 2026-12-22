#!/usr/bin/env python3
"""How sharp Steam Link VR's picture is on the panels, without a PC's stream (docs/streaming.md, 2026-12-22, issue #140).

    sharpchart.py make OUT.265             on a PC (Pillow, ffmpeg with NVENC): a still chart (lines 2 to 8 pixels apart, text, a
                                           star) in each of the atlas' four views, for streamsim.cpp
    sharpchart.py compare A.ppm B.ppm [X0,Y0,X1,Y1]
                                           two photographs of Monado's output (numpy, Pillow): how much detail each has there, and
                                           both side by side in compare.png

The photographs: `touch /tmp/quest1-snap-monado` on the headset during the simulated stream gives /tmp/quest1-snap-monado.ppm
(upside down: the panels are), with QUEST1_WARP_USAGE=0 in Monado's environment (linear buffers) and the panels on."""
import math
import subprocess
import sys

from PIL import Image, ImageDraw, ImageFont


def view(size=1024):
    im = Image.new("RGB", (size, size), (60, 60, 60))
    d = ImageDraw.Draw(im)
    for k, p in enumerate((2, 3, 4, 5, 6, 8)):
        x0 = 130 + k * 130
        for x in range(120):
            if x % p < p / 2:
                d.line((x0 + x, 330, x0 + x, 429), fill=(220, 220, 220))
        for y in range(100):
            if y % p < p / 2:
                d.line((x0, 450 + y, x0 + 119, 450 + y), fill=(220, 220, 220))
    for k, s in enumerate((12, 14, 16, 20, 26, 34)):
        d.text((150, 570 + k * 34), "Quest 1 SteamOS sharpness 0123456789 (%d px)" % s, font=ImageFont.load_default(s),
               fill=(235, 235, 235))
    for i in range(48):
        a, b = 2 * math.pi * i / 48, 2 * math.pi * (i + .5) / 48
        d.polygon([(512, 200)] + [(512 + 110 * math.cos(t), 200 + 110 * math.sin(t)) for t in (a, b)], fill=(230, 230, 230))
    d.rectangle((0, 0, size - 1, size - 1), outline=(255, 120, 0), width=6)
    return im


def make(out):
    atlas = Image.new("RGB", (1024, 4096))
    for i in range(4):
        atlas.paste(view(), (0, 1024 * i))
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", "1024x4096", "-framerate",
                    "72", "-i", "-", "-vf", "format=p010le", "-c:v", "hevc_nvenc", "-profile:v", "main10", "-tune", "ull", "-rc",
                    "cbr", "-b:v", "150M", "-bf", "0", "-g", "72", "-forced-idr", "1", "-color_range", "pc", "-colorspace",
                    "bt709", "-f", "hevc", out], input=atlas.tobytes() * 144, check=True)


def compare(a, b, box):
    import numpy as np
    pics = [Image.open(p).transpose(Image.ROTATE_180).crop(box) for p in (a, b)]
    for name, p in zip((a, b), pics):
        g = np.asarray(p.convert("RGB").getchannel("G"), float)
        print("%s: %.1f" % (name, np.abs(np.diff(g, axis=0)).mean() + np.abs(np.diff(g, axis=1)).mean()))
    out = Image.new("RGB", (pics[0].width * 2 + 10, pics[0].height))
    for i, p in enumerate(pics):
        out.paste(p, (i * (p.width + 10), 0))
    out.save("compare.png")


if __name__ == "__main__":
    if sys.argv[1:2] == ["make"] and len(sys.argv) == 3:
        make(sys.argv[2])
    elif sys.argv[1:2] == ["compare"] and len(sys.argv) in (4, 5):
        compare(sys.argv[2], sys.argv[3], tuple(map(int, sys.argv[4].split(","))) if len(sys.argv) == 5 else (1700, 560, 2300, 1060))
    else:
        sys.exit(__doc__)
