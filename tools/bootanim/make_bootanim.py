"""The boot animation (src/q1splash/quest1-boot_450x450.webm): Horizon OS's Meta logo as its boot animation draws it
(vr_bootanimation: 1:1 panel pixels, centred on the lens axis, as q1splash draws the movie), erased along its ribbon by
a flat eraser that speeds up, the ribbon's end swelling into the ball on the movie's click, the ball bouncing while the
white square arrives out of it, then the Steam Frame's startup movie from its square-and-ball frame on, with its sound.

The ribbon is redrawn as one vector stroke fitted to the logo (centre line, width, colour along it), so that every
frame is drawn the same way; the logo's own pixels are kept as a correction while the strands under them are whole.
The sound is the movie's, in the movie's own time from its square-and-ball frame on, so that the click falls just
before the ball's peak (2026-12-21, the user: a click after the hit feels missed).

The result is in the repository (approved by the user, AGENTS.md section 3); its inputs are not. Run it where they are:
  meta_logo.png      /system/etc/meta_logo.png of the headset's Android system (/android/system/etc on SteamOS)
  the movie          Steam's steamui/movies/steamframe_startup_450x450.webm
usage: python3 make_bootanim.py meta_logo.png steamframe_startup_450x450.webm out.webm
needs numpy, scipy, Pillow and ffmpeg (libvpx-vp9, libopus); about a minute.
"""
import os
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image
from scipy import ndimage
from scipy.spatial import cKDTree

W = 450            # the movie's size; q1splash shows it 1:1 around each lens axis
SS = 3             # supersampling
FPS = 60
HOLD = 14          # the Meta logo alone (q1logo already showed it through the boot)
FEATHER = 9.0      # px along the ribbon: the eraser's soft edge
OVERSHOOT = 0.24   # the ball past its size on the click, then it bounces (user: more bounce, 2026-12-21)
BOUNCE_T = 8.5     # frames: the bounce's period
BOUNCE_DECAY = 6.0 # frames: its damping
SETTLE = 5         # movie frames after JOIN the bounce runs on (the movie's ball redrawn), then the movie as is
MORPH = 38         # the erasing, until the ball
SWELL_FROM = 0.70  # (of MORPH) when the ribbon's end starts to swell
JOIN = 31          # the movie's first frame with the closed square around the ball
CLICK_S = 0.369    # the click's onset in the movie's sound
POP = 8            # the square arriving, landing on the movie's frame JOIN. The sound runs in the movie's own time
                   # from there on, so this puts the click's onset just before the ball's peak (user: a click after
                   # the hit feels missed)


def bounce(k):
    """The ball's scale and squash k frames after its peak (the erasing's last frame): 1 + OVERSHOOT at 0, damped,
    exactly the movie's ball (1, 1) from SETTLE frames after JOIN on."""
    kt = POP + SETTLE
    env = np.exp(-k / BOUNCE_DECAY) * (1 - (min(k, kt) / kt) ** 3)
    return (1 + OVERSHOOT * env * np.cos(2 * np.pi * k / BOUNCE_T),
            1 + 0.07 * env * np.sin(2 * np.pi * k / BOUNCE_T))


def sound_lag():
    """Frames from the movie's frame n to ours: the intro's last frame is the movie's frame JOIN, and the sound is
    delayed by as much, so that from there on picture and sound are the movie's own."""
    return HOLD + MORPH + POP - 1 - JOIN


def srgb_to_lin(c):
    c = np.asarray(c, np.float64) / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def lin_to_srgb(c):
    c = np.clip(c, 0, 1)
    return 255.0 * np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)


def down(a):
    """supersampled grid -> output pixels (mean)"""
    return a.reshape(W, SS, W, SS, *a.shape[2:]).mean((1, 3))


def cover(d):
    """antialiased coverage on the fine grid from a signed distance in output pixels (negative inside)"""
    return np.clip(0.5 - d * SS, 0, 1)


def smin(a, b, k):
    h = np.clip(0.5 + 0.5 * (b - a) / k, 0, 1)
    return b * (1 - h) + a * h - k * h * (1 - h)


def movie_frame(movie, n, tmp):
    p = os.path.join(tmp, "f%d.png" % n)
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", movie, "-vf", "select='eq(n\\,%d)'" % n, "-vsync", "0",
                    "-frames:v", "1", "-pix_fmt", "rgb24", p], check=True)
    return np.asarray(Image.open(p).convert("RGB")).astype(np.float64)


def fit_ribbon(m_cov, col_ext):
    """The logo's ribbon as a path: centre line, half width and colour (linear), a figure eight from the crossing up
    into the left loop, round it, back through the crossing, round the right loop and back. Rays from each loop's hole
    find it; each point is then centred on the ribbon across its own direction; through the crossing the two strands
    are straight lines. Returns path, half, colour, and the index on the path of the other pass through the crossing."""
    mask = m_cov >= 0.5
    bg, n = ndimage.label(~mask)
    border = set(np.unique(np.r_[bg[0], bg[-1], bg[:, 0], bg[:, -1]]))
    holes = sorted((ndimage.center_of_mass(bg == l)[::-1] for l in range(1, n + 1) if l not in border))
    rr = np.arange(0, 140, 0.25)
    pts, bad = [], []
    for (cx, cy), th in ((holes[0], np.linspace(0, -2 * np.pi, 1440, endpoint=False)),
                         (holes[1], np.linspace(np.pi, 3 * np.pi, 1440, endpoint=False))):
        for a in th:
            v = ndimage.map_coordinates(m_cov, [cy + rr * np.sin(a) - 0.5, cx + rr * np.cos(a) - 0.5], order=1)
            ins = np.nonzero(v >= 0.5)[0]
            r0 = ins[0]
            r1 = r0
            while r1 + 1 < len(v) and v[r1 + 1] >= 0.5:
                r1 += 1
            pts.append((cx + (rr[r0] + rr[r1]) / 2 * np.cos(a), cy + (rr[r0] + rr[r1]) / 2 * np.sin(a)))
            bad.append(rr[r1] - rr[r0])
    path = np.array(pts)
    w = np.array(bad)
    bad = w > 1.45 * np.median(w)                       # rays that saw both strands: the crossing
    base_bad = ndimage.binary_dilation(bad, iterations=12)
    bad = base_bad.copy()
    N = len(path)
    k = np.arange(N)

    def fill(arr):
        g = k[~bad]
        return np.interp(k, np.r_[g - N, g, g + N], np.tile(arr[~bad], 3))

    def fill_path(p):
        # each run through the crossing: a cubic between the good points around it, with their directions (a straight
        # line there made the crossing sag)
        p = p.copy()
        i0 = int(np.argmax(~bad))
        rot = np.roll(np.arange(N), -i0)
        gb = bad[rot]
        i = 0
        while i < N:
            if not gb[i]:
                i += 1
                continue
            a, b = i - 1, i
            while b < N and gb[b]:
                b += 1
            ia_, ib_ = rot[a], rot[b % N]
            P0, P1 = p[ia_], p[ib_]
            L = np.hypot(*(P1 - P0))
            T0 = p[ia_] - p[(ia_ - 6) % N]
            T1 = p[(ib_ + 6) % N] - p[ib_]
            T0, T1 = T0 / np.hypot(*T0) * L, T1 / np.hypot(*T1) * L
            n = b - a
            for m in range(1, n):
                u = m / n
                p[rot[a + m]] = ((2 * u ** 3 - 3 * u ** 2 + 1) * P0 + (u ** 3 - 2 * u ** 2 + u) * T0 +
                                 (-2 * u ** 3 + 3 * u ** 2) * P1 + (u ** 3 - u ** 2) * T1)
            i = b
        return p

    def smooth_closed(arr, s):
        return ndimage.gaussian_filter1d(arr, s, mode="wrap")

    for it in range(3):  # centre each point across its own direction
        tan = np.roll(path, -4, 0) - np.roll(path, 4, 0)
        tan /= np.hypot(*tan.T)[:, None]
        nor = np.c_[-tan[:, 1], tan[:, 0]]
        ls = np.arange(-30, 30.01, 0.125)
        half = np.zeros(N)
        for i in np.nonzero(~bad)[0]:
            v = ndimage.map_coordinates(m_cov, [path[i, 1] + ls * nor[i, 1] - 0.5, path[i, 0] + ls * nor[i, 0] - 0.5],
                                        order=1)
            c0 = len(ls) // 2
            if v[c0] < 0.5:
                continue
            a = c0
            while a > 0 and v[a - 1] >= 0.5:
                a -= 1
            b = c0
            while b + 1 < len(v) and v[b + 1] >= 0.5:
                b += 1
            # sub-pixel edges where the coverage crosses 0.5
            ea = ls[a] - (v[a] - 0.5) / max(v[a] - v[a - 1], 1e-6) * 0.125 if a > 0 else ls[a]
            eb = ls[b] + (v[b] - 0.5) / max(v[b] - v[b + 1], 1e-6) * 0.125 if b + 1 < len(v) else ls[b]
            path[i] += nor[i] * (ea + eb) / 2
            half[i] = (eb - ea) / 2
        # a cross-section that met the other strand is part of the crossing too
        med = np.median(half[half > 0])
        bad = base_bad | (half == 0) | (half > 1.25 * med)
        bad = ndimage.binary_dilation(bad, iterations=3) | base_bad
        path = fill_path(path)
        path = np.c_[smooth_closed(path[:, 0], 2), smooth_closed(path[:, 1], 2)]
    half = smooth_closed(fill(half), 2)
    col = np.stack([ndimage.map_coordinates(col_ext[:, :, c], [path[:, 1] - 0.5, path[:, 0] - 0.5], order=1)
                    for c in range(3)], 1)
    col = np.stack([smooth_closed(fill(col[:, c]), 1.5) for c in range(3)], 1)
    # the crossing: where its two passes come closest (the start of the path and its middle)
    wa = np.r_[np.arange(N - 200, N), np.arange(0, 200)]
    wb = np.arange(N // 2 - 200, N // 2 + 200)
    dd = np.hypot(*(path[wa][:, None, :] - path[wb][None, :, :]).transpose(2, 0, 1))
    ka, kb = np.unravel_index(np.argmin(dd), dd.shape)
    start, mid = wa[ka], wb[kb]
    order = (start + np.arange(N)) % N                   # start on the pass that is on top in the logo
    return path[order], half[order], col[order], (mid - start) % N


def main():
    logo_path, movie, out = sys.argv[1:4]
    pictures = tempfile.TemporaryDirectory(prefix="q1intro")  # removed at the end: made from Meta's and Valve's
    tmp = pictures.name
    fj = movie_frame(movie, JOIN, tmp)

    # the Meta logo at 1:1, centred (vr_bootanimation: logoDims = texture size / surface size)
    logo = np.asarray(Image.open(logo_path).convert("RGB")).astype(np.float64)
    lh, lw = logo.shape[:2]
    meta = np.zeros((W, W, 3))
    meta[(W - lh) // 2:(W - lh) // 2 + lh, (W - lw) // 2:(W - lw) // 2 + lw] = logo
    m_cov = np.clip(meta[:, :, 2] / 235.0, 0, 1)
    m_col = np.where(m_cov[..., None] > 0.02, meta / np.maximum(m_cov[..., None], 0.02), 0)
    idx = ndimage.distance_transform_edt(m_cov < 0.9, return_distances=False, return_indices=True)
    col_ext = srgb_to_lin(m_col[idx[0], idx[1]])

    # the movie's frame JOIN: the ball and the white square
    b_cov = np.clip((fj[:, :, 2] - fj[:, :, 0]) / 211.0, 0, 1)
    w_cov = np.clip(fj.min(2) / 255.0, 0, 1) * (1 - b_cov)
    blue_lin = srgb_to_lin(fj[b_cov > 0.98].mean(0))
    g = np.mgrid[0:W, 0:W] + 0.5
    cb = np.array([(b_cov * g[1]).sum(), (b_cov * g[0]).sum()]) / b_cov.sum()
    rb = np.sqrt(b_cov.sum() / np.pi)
    cs = np.array([(w_cov * g[1]).sum(), (w_cov * g[0]).sum()]) / w_cov.sum()
    yy, xx = (np.mgrid[0:W * SS, 0:W * SS] + 0.5) / SS

    def ring(h, th):
        m = np.maximum(np.abs(xx - cs[0]), np.abs(yy - cs[1]))
        return np.maximum(m - h, (h - th) - m)

    H, TH = min(((h, th) for h in np.arange(119.5, 123.01, 0.25) for th in np.arange(20, 24.01, 0.25)),
                key=lambda p: np.abs(down(cover(ring(*p))) - w_cov).sum())

    path, half, pcol, mid = fit_ribbon(m_cov, col_ext)
    N = len(path)
    seg = np.r_[0, np.cumsum(np.hypot(*np.diff(np.r_[path, path[:1]], axis=0).T))]
    plen = seg[-1]
    sp = seg[:-1] / plen
    tan = np.roll(path, -3, 0) - np.roll(path, 3, 0)
    tan /= np.hypot(*tan.T)[:, None]
    nor = np.c_[-tan[:, 1], tan[:, 0]]
    # the two strands: B (the start and end of the path, on top at the crossing) and A (its middle, under)
    q = (sp >= 0.25) & (sp < 0.75)
    gp = np.c_[xx.ravel(), yy.ravel()]
    strands = []
    for sel in (np.nonzero(~q)[0], np.nonzero(q)[0]):    # B, A
        d, j = cKDTree(path[sel]).query(gp)
        j = sel[j]
        sv = (sp[j] + ((gp - path[j]) * tan[j]).sum(1) / plen) % 1.0
        strands.append(((d - half[j]).reshape(xx.shape), j.reshape(xx.shape), sv.reshape(xx.shape)))

    def visible(sv, e):
        """the eraser: the ribbon from 0 to e gone, cut square and sharp"""
        if e <= 0:
            return np.ones_like(sv)
        return np.clip((sv - e) * plen * SS + 0.5, 0, 1) * (sv >= e - 1.0 / (plen * SS))

    def warp(field, off, order):
        """the field seen through a displacement (fine grid, output px)"""
        return ndimage.map_coordinates(field, [(yy - off[1]) * SS - 0.5, (xx - off[0]) * SS - 0.5], order=order,
                                       mode="nearest")

    def layers(e, shift, mix, off):
        """per strand (B, A): coverage and premultiplied linear colour on the fine grid"""
        res = []
        for d, j, sv in strands:
            if off is not None:
                d, j, sv = warp(d, off, 1), warp(j, off, 0).astype(int), warp(sv, off, 0)
            a = cover(d) * visible(sv, e)
            c = (1 - mix) * pcol[(j - shift) % N] + mix * blue_lin
            res.append((a, c, sv))
        return res

    def end_blend(sB, e):
        """B's end lies on A at the crossing: its last FEATHER px take A's colour, so that its cut does not show (it
        stays where it is: a fade of its coverage moved it back, as if erased backwards)"""
        u = np.clip(1 - (1 - sB) * plen / FEATHER, 0, 1)
        return u * u * (3 - 2 * u) * min(1.0, e * plen / 2.5)  # (over the first 3 frames)

    def compose(ls, e=0.0):
        (aB, cB, sB), (aA, cA, sA) = ls
        wb = end_blend(sB, e) * aA if e > 0 else 0.0
        cB = cB + (cA - cB) * np.asarray(wb)[..., None]
        c = cB * aB[..., None] + cA * (aA * (1 - aB))[..., None]
        a = aB + aA * (1 - aB)
        return c, a, down(np.asarray(wb) * aB) if e > 0 else 0.0

    def to_img(c, a):
        cc, aa_ = down(c), down(a)
        return lin_to_srgb(cc / np.maximum(aa_, 1e-6)[..., None]) * aa_[..., None]

    # the logo itself where it is untouched: what the stroke misses, kept with each strand as long as it is whole
    l0 = layers(0, 0, 0, None)
    model0 = to_img(*compose(l0)[:2])
    resid = meta - model0
    cov0 = [down(a) for a, c, sv_ in l0]
    print("stroke vs logo: mean %.2f, 99th pct %.1f (0-255); the rest kept as a correction" %
          (np.abs(resid).mean(), np.percentile(np.abs(resid), 99)))

    frames = [meta] * HOLD
    p_end, t_end, h_end = path[-1], tan[-1], half[-1]
    n_end = np.array([-t_end[1], t_end[0]])
    for i in range(MORPH):
        t = (i + 1) / MORPH                              # 1 on the click
        ts = (i + 1) / FPS
        e = t ** 2.2                                     # the eraser speeds up: a quick moment
        shift = int(0.5 * N * e)                         # the gradient scrolls along the ribbon
        mix = float(np.clip((e - 0.45) / 0.55, 0, 1))
        mix = mix * mix * (3 - 2 * mix)
        u = float(np.clip((t - SWELL_FROM) / (1 - SWELL_FROM), 0, 1))
        # a small tremble at the very end of the logo's destruction, gone on the ball's arrival
        env = float(np.sin(np.pi * np.clip((t - 0.80) / 0.20, 0, 1)))
        sh = np.array([np.sin(2 * np.pi * ts / 0.05), 0.7 * np.sin(2 * np.pi * ts / 0.037 + 1.0)]) * 1.6 * env
        dB, jB, sB = strands[0]
        off = (np.full(xx.shape, sh[0]), np.full(xx.shape, sh[1]))
        ls = layers(e, shift, mix, off)
        c, a, blended = compose(ls, e)
        if u > 0:
            # the ribbon's end swells: a drop out of the stroke, longer than wide at first, past the ball's size on
            # the click
            grow = u ** 1.8
            b = h_end + (rb * (1 + OVERSHOOT) - h_end) * grow
            el = 1 + 0.55 * np.sin(np.pi * min(1.0, u * 1.15))
            el = 1 + (el - 1) * (1 - grow ** 3)
            al = b * el
            ctr = p_end - t_end * al * (1 - grow) + (cb - p_end) * grow + sh
            dx, dy = xx - ctr[0], yy - ctr[1]
            pu, pv = (dx * t_end[0] + dy * t_end[1]) / al, (dx * n_end[0] + dy * n_end[1]) / b
            d_drop = (np.hypot(pu, pv) - 1) * np.minimum(al, b)
            dBw = warp(dB, off, 1)
            sBw = warp(sB, off, 0)
            dB_cut = np.maximum(dBw, (e - sBw) * plen)
            k = 5.0 + 12.0 * grow
            a_drop = np.maximum(cover(d_drop), np.clip(cover(smin(dB_cut, d_drop, k)) - cover(dB_cut), 0, 1))
            endc = pcol[(N - 1 - shift) % N]
            mb = max(mix, grow)
            dc = (1 - mb) * endc + mb * blue_lin
            c = dc * a_drop[..., None] + c * (1 - a_drop[..., None])
            a = a_drop + a * (1 - a_drop)
        img = to_img(c, a)
        # the logo's own pixels where both strands there are whole (moved with the ribbon), never over the drop
        keep = np.ones((W, W)) if u <= 0 else 1 - down(a_drop)
        keep = keep * (1 - blended)
        for (al_, cl_, sl_), c0_ in zip(ls, cov0):
            r = np.clip(down(al_) / np.maximum(c0_, 1e-6), 0, 1)
            keep *= np.where(c0_ > 0.02, r, 1.0)
        offo = (down(off[0]), down(off[1]))
        rw = np.stack([ndimage.map_coordinates(resid[:, :, k_], [g[0] - offo[1] - 0.5, g[1] - offo[0] - 0.5], order=1,
                                               mode="nearest") for k_ in range(3)], 2)
        img = img + rw * keep[..., None] * (1 - mb if u > 0 else 1.0)
        frames.append(img)
    print("swell from frame %d of the erasing" % int(np.ceil(SWELL_FROM * MORPH)))

    # the click: the ball bounces from its overshoot (squashed and stretched), the square arrives out of it; the
    # bounce dies out over the movie's first frames, whose ball is redrawn
    blue = lin_to_srgb(blue_lin)
    h0, th0 = rb / np.sqrt(2) - 2, 2.0 * TH
    def ball(r, sq_):
        d = (np.hypot((xx - cb[0]) / sq_, (yy - cb[1]) * sq_) - r) * min(sq_, 1 / sq_)
        return down(cover(d))

    def reball(img, s_, sq_):
        # the movie's frame = black, its blue ball, white lines over it: take the ball out, draw it bounced
        q_ = np.clip((img[:, :, 2] - img[:, :, 0]) / (blue[2] - blue[0]), 0, 1)
        aw = np.clip((img[:, :, 0] - q_ * blue[0]) / 255.0, 0, 1)
        r_m = np.sqrt(q_.sum() / np.pi)
        # off the lines the background is black: the ball's old edge (its chroma smeared by the movie's 4:2:0) goes
        # with it, or it leaves a grey ring
        line = ndimage.binary_dilation(aw > 0.5, iterations=2)
        rest = np.where(line[..., None], img - q_[..., None] * blue, 0.0)
        return rest + ((1 - np.where(line, aw, 0)) * ball(r_m * s_, sq_))[..., None] * blue

    radii = []
    for k in range(1, POP + SETTLE + 1):
        s_, sq_ = bounce(k)
        radii.append(s_)
        if k < POP:
            u = k / POP
            ball_a = ball(rb * s_, sq_)[..., None]
            grow = 1 + 2.2 * (u - 1) ** 3 + 1.2 * (u - 1) ** 2
            thin = 1 - (1 - u) ** 2
            sqr = down(cover(ring(h0 + (H - h0) * grow, th0 + (TH - th0) * thin)))
            img = 255.0 * sqr[..., None] * (1 - ball_a) + blue * ball_a
        else:
            img = reball(fj if k == POP else movie_frame(movie, JOIN + k - POP, tmp), s_, sq_)
        frames.append(img)
    print("ball scale after the peak: " + " ".join("%.3f" % r_ for r_ in radii))

    for i, f in enumerate(frames):
        Image.fromarray(np.clip(f + 0.5, 0, 255).astype(np.uint8)).save(os.path.join(tmp, "i%04d.png" % i))
    lag = sound_lag()
    delay = int(round(lag / FPS * 1000))
    click_at = CLICK_S + lag / FPS
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-framerate", str(FPS), "-i", os.path.join(tmp, "i%04d.png"),
                    "-i", movie, "-filter_complex",
                    "[0:v]format=yuv420p,setpts=N/(%d*TB)[a];"
                    "[1:v]trim=start_frame=%d,setpts=PTS-STARTPTS,format=yuv420p[b];[a][b]concat=n=2:v=1:a=0[v];"
                    "[1:a]adelay=%d:all=1[au]" % (FPS, JOIN + 1 + SETTLE, delay),
                    "-map", "[v]", "-map", "[au]", "-c:v", "libvpx-vp9", "-crf", "18", "-b:v", "0", "-row-mt", "1",
                    "-pix_fmt", "yuv420p", "-r", str(FPS), "-c:a", "libopus", "-b:a", "128k", out], check=True)
    print("intro %d frames, click onset at %.3f s (frame %.1f), ball peak at frame %d, sound delayed %d ms -> %s" %
          (len(frames), click_at, click_at * FPS, HOLD + MORPH - 1, delay, out))


if __name__ == "__main__":
    main()
