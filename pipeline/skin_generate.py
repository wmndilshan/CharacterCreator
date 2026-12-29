#!/usr/bin/env python3
"""Generate a head's skin. The photograph is measured here; skin_clean.py then lays its cleaned skin over the result.

photo_skin.py projects the photos on the head. That picture carries the light of the room, the beard, the brows, the lashes
and the misfit of every fold; as a colour map it makes the head look like a mask. Here it is only the thing to measure:
  tone     one colour for the person (robust median of the plain skin, kept inside the range of human skin)
  regions  blood and melanin by anatomy: cheeks, nose, ears, lids, under the eyes, lips; the strength of the redness of cheeks
           and nose and the lip colour are measured, their shape is not taken from the photo
  detail   pigment at several scales, pores by region, lip creases: generated at full resolution, the same everywhere
  marks    moles, pimples, freckles and spots: small round differences from the skin around them, found on plain skin that a
           photo really saw, and copied one by one as an offset. Lines, folds, hairs and shadows are not round and stay out
Hair is never in the skin: the beard has beard_coverage.png, the brows get brow_map.png (r coverage, g/b hair direction as
cos/sin of the doubled angle, a confidence), and both grow as strands.

writes skin.png (with marks), skin_base.png (without), brow_map.png; the photographed atlas is kept as skin_photo.png and
every run starts from it.

    python pipeline/skin_generate.py <build folder>        # a build made before this existed"""
import json
import os
import shutil
import sys
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
from photo_beard import LUM, MOUTH, W, beard_mask, beyond_lips, blur, membrane, opening, region_masks    # noqa: E402
import skin_clean    # noqa: E402
import skin_regions    # noqa: E402
from photo_skin import release_memory, to_linear, to_srgb    # noqa: E402
from face_detail import install_normal_map, mesh_texel_size_mm    # noqa: E402
from skin_measure import folds, read_skin, regional, relief_normal, uv_normals    # noqa: E402

MODE = os.environ.get("CC_SKIN_SOURCE", "clean").strip().lower()       # clean (skin_clean.py) | generated | photo (the raw projection)
SIZE = 2048
MM_TEXEL = 0.18                                      # size of a texel on the face
BLOOD, MELANIN = np.float32([0.10, -1.0, -0.72]), np.float32([-0.55, -1.0, -1.45])     # log colour change per unit
Y_KNEE, Y_TOP = 0.34, 0.45                            # luminance of light and of the lightest human skin (share of the light it returns)
RG, BG = (1.45, 2.00), (0.52, 0.80)                  # red/green and blue/green of human skin in daylight (linear sRGB)
# middle of a brow in the shared UV layout, from the nose outwards (distance from the centre line, image row), and the
# distance searched above and below it: the inner corner of the eye socket is as dark as a brow and close to it
SPINE = np.float32([(0.028, 0.305), (0.050, 0.300), (0.085, 0.296), (0.120, 0.302), (0.160, 0.319), (0.195, 0.345), (0.222, 0.366), (0.255, 0.392)])
REACH = np.float32([0.026, 0.026, 0.028, 0.028, 0.027, 0.026, 0.026, 0.024])
CENTRE = 0.4985
LIT = 0.6                                            # weight of the lit skin's hue
LIP = np.float32([-0.38, -1.30, -1.05])              # lips against the cheek in portraits (log), and what the renderer's
LIP_LIFT = np.float32([0.19, 0.36, 0.32])            # shine and scatter take from it
MARK_GAIN = 1.35                                     # what the blur of the photo and of the atlas took from a small spot
FOLD_MM = 2.6                                        # depth of a fold per unit of log darkness
EYES = ((0.392, 0.402), (0.606, 0.402))              # middles of the lid openings; no skin there


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def brow_zone(size, side):
    """(along 0..1, across -1..1, inside) of every texel of one brow's search band; side -1: image left"""
    y, x = np.mgrid[0:size, 0:size].astype(np.float32)
    d = ((x + 0.5) / size - CENTRE) * side
    v = (y + 0.5) / size
    mid, r = np.interp(d, SPINE[:, 0], SPINE[:, 1]), np.interp(d, SPINE[:, 0], REACH)
    t = (d - SPINE[0, 0]) / (SPINE[-1, 0] - SPINE[0, 0])
    a = (v - mid) / r
    return t, a, (t >= 0) & (t <= 1) & (np.abs(a) <= 1)


def trace_brow(lum, side, bins=36):
    """follow the dark ridge along the band: rows of (t, centre, half thickness, contrast) in band units, or None. A row
    counts only between lighter skin on both sides, and only with neighbours that agree, so a shadow is not a brow"""
    t, a, inside = brow_zone(lum.shape[0], side)
    grid = np.linspace(-1, 1, 49)
    prof = np.full((bins, len(grid)), np.nan)
    row, col = np.clip((t[inside] * bins).astype(int), 0, bins - 1), np.clip(np.round((a[inside] + 1) * 24).astype(int), 0, 48)
    s, n = np.zeros_like(prof), np.zeros_like(prof)
    np.add.at(s, (row, col), lum[inside]); np.add.at(n, (row, col), 1)
    prof = np.where(n > 0, s / np.maximum(n, 1), np.nan)
    rows = []
    for i in range(bins):
        p = prof[i]
        if np.isnan(p).mean() > 0.3:
            continue
        p = np.interp(np.arange(49), np.nonzero(~np.isnan(p))[0], p[~np.isnan(p)])
        rows.append((i, np.convolve(np.pad(p, 2, mode="edge"), np.ones(5) / 5, "valid")))
    if not rows:
        return None
    # a brow is one connected line: the best path along the band. The darkest place row by row jumped to the fold of the lid and back
    step = 3.0 * (grid[6:43, None] - grid[None, 6:43]) ** 2
    best, back = 0.10 * np.abs(grid[6:43]), []
    for _, p in rows:
        total = best[None] + step
        back.append(total.argmin(1))
        best = total.min(1) + p[6:43] / p.max() + 0.05 * np.abs(grid[6:43])
    path = [int(best.argmin())]
    for b in back[:0:-1]:
        path.append(int(b[path[-1]]))
    out = []
    for (i, p), k in zip(rows, path[::-1]):
        k += 6
        top, low = p[:k].max(), p[k + 1:].max()
        level = min(top, low)
        c = 1 - p[k] / level
        if c < 0.10:
            continue
        edge = p[k] + 0.55 * (level - p[k])
        lo = k - int(np.argmax(p[:k + 1][::-1] > edge)); hi = k + int(np.argmax(p[k:] > edge))
        out.append(((i + 0.5) / bins, (grid[lo] + grid[hi]) / 2, max((grid[hi] - grid[lo]) / 2, 0.08), c))
    if len(out) < bins // 3:
        return None
    o = np.array(out)
    ok = np.array([(np.abs(o[:, 0] - q[0]) < 3.2 / bins).sum() >= 4 and
                   np.abs(q[1] - np.median(o[np.abs(o[:, 0] - q[0]) < 3.2 / bins, 1])) < 0.25 for q in o])
    o = o[ok]
    return o if len(o) >= bins // 3 else None


def direction(lin, w):
    """hair direction from the image gradients: (cos 2a, sin 2a, confidence), a from the image's x axis, y up"""
    g = blur(np.log(np.maximum(lin @ LUM, 2e-3)), 0.8)
    gx, gy = cv2.Sobel(g, cv2.CV_32F, 1, 0, ksize=3), -cv2.Sobel(g, cv2.CV_32F, 0, 1, ksize=3)
    # the outline of the brow is the strongest edge, and says nothing about its hairs: use what varies inside it
    n = np.hypot(gx, gy)
    k = w / np.maximum(n, 0.05)
    a, b, c = blur(gx * gx * k, 4.0), blur(gy * gy * k, 4.0), blur(gx * gy * k, 4.0)
    s = np.maximum(a + b, 1e-5)
    return (b - a) / s, -2 * c / s, np.clip(np.hypot(a - b, 2 * c) / s * 1.6 - 0.25, 0, 1) * smooth(0.004, 0.03, s)


def brows(lin, skin_ok):
    """(coverage, map rgba, report): what is hair in the brow bands"""
    lum = blur(lin @ LUM, 1.2)
    cov = np.zeros_like(lum)
    report = {}
    for side, name in ((-1, "right"), (1, "left")):                   # the person's right is on the image's left
        t, a, inside = brow_zone(lum.shape[0], side)
        o = trace_brow(blur(lin @ LUM, 2.5), side)
        if o is None:
            report[name] = 0.0
            continue
        mid, half = np.interp(t, o[:, 0], o[:, 1]), np.interp(t, o[:, 0], np.convolve(np.pad(o[:, 2], 2, mode="edge"), np.ones(5) / 5, "valid"))
        q = np.abs(a - mid) / half
        shape = inside * (1 - smooth(1.15, 2.1, q)) * smooth(o[0, 0] - 0.09, o[0, 0], t) * (1 - smooth(o[-1, 0] + 0.05, o[-1, 0] + 0.24, t))
        # the skin the hairs stand on: continued across the brow from both sides
        clear = (inside | (np.abs(a) < 1.5) & (t > -0.2) & (t < 1.2)) * (q > 1.7) * skin_ok
        above = clear * (a < mid)                                     # below the brow the socket's shade begins
        ref = np.maximum(membrane(np.repeat(lum[..., None], 3, 2), np.maximum(above, 0.5 * clear).astype(np.float32))[..., 0], 1e-3)
        c = np.clip((1 - lum / ref - 0.10) / 0.55, 0, 1) * shape
        cov = np.maximum(cov, c)
        report[name] = round(float(o[-1, 0] - o[0, 0]), 3)
    cs, sn, conf = direction(lin, (cov > 0.05).astype(np.float32))
    img = np.stack([cov, 0.5 + 0.5 * np.clip(cs, -1, 1), 0.5 + 0.5 * np.clip(sn, -1, 1), conf * smooth(0.05, 0.2, blur(cov, 1.5))], -1)
    return cov, img, report


def value_noise(size, cell, seed):
    rng = np.random.default_rng(seed)
    n = max(4, int(size / cell))
    a = cv2.resize(rng.standard_normal((n, n)).astype(np.float32), (size, size), interpolation=cv2.INTER_CUBIC)
    return a / a.std()



class Surface:
    """patterns laid on the head from its three sides, in millimetres. Drawn straight into the texture they came out as streaks
    where the layout is stretched: on the ears and the sides of the face"""

    def __init__(self, mesh, size=SIZE):
        from scipy.interpolate import LinearNDInterpolator
        v, vt, fv, ft = mesh
        fn = np.cross(v[fv[:, 1]] - v[fv[:, 0]], v[fv[:, 2]] - v[fv[:, 0]])
        n = np.zeros_like(v)
        for k in range(3):
            np.add.at(n, fv[:, k], fn)
        n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
        at = np.full(len(vt), -1)
        at[ft.ravel()] = fv.ravel()
        used = np.flatnonzero(at >= 0)
        c = (np.arange(size // 4, dtype=np.float32) + 0.5) / (size // 4)
        u, w = np.meshgrid(c, 1 - c)
        q = LinearNDInterpolator(vt[used], np.concatenate([(v - v[fv.ravel()].mean(0)) * 1000.0 / MM_TEXEL, n], 1)[at[used]].astype(np.float32), fill_value=0.0)(u, w)
        q = cv2.resize(q.astype(np.float32), (size, size), interpolation=cv2.INTER_LINEAR)
        side = np.abs(q[..., 3:]) ** 5 + 1e-6
        side /= side.sum(-1, keepdims=True)
        self.side = [side[..., k] for k in range(3)]
        self.even = 1 / np.sqrt((side ** 2).sum(-1))                  # mixing independent patterns would flatten them
        p = q[..., :3] + size / 2
        self.maps = [(p[..., a], p[..., b]) for a, b in ((2, 1), (0, 2), (0, 1))]

    def lay(self, field, signed=True):
        out = sum(w * cv2.remap(field, a, b, cv2.INTER_LINEAR, borderMode=cv2.BORDER_REFLECT_101) for w, (a, b) in zip(self.side, self.maps))
        return out * self.even if signed else out


def ellipse(x, y, cx, cy, rx, ry, soft=0.45):
    d = np.sqrt(((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2)
    return 1 - smooth(1 - soft, 1 + soft, d)


def person_tone(lin, plain, face):
    """the colour of this person's skin: median of the plain face skin, red and blue held inside the range of human skin"""
    px = lin[(plain * face) > 0.5]
    lum = px @ LUM
    lo, hi = np.percentile(lum, (35, 80))                # neither shade nor glare
    r, g, b = np.median(px[(lum > lo) & (lum < hi)], 0)
    y = float(np.dot((r, g, b), LUM))
    if y > Y_KNEE:                                       # an overexposed photo: no skin is that light, and its colour is washed out
        y = Y_KNEE + (Y_TOP - Y_KNEE) * float(np.tanh((y - Y_KNEE) / (Y_TOP - Y_KNEE)))
        clear = px[(px.max(1) < 0.72) & (lum > np.percentile(lum, 5))]
        if len(clear) > 0.05 * len(px):
            r, g, b = np.median(clear, 0)
    # where the lamp falls on it, skin is paler than in its half shade. The renderer lights nearly all of the face: a tone taken from
    # the middle alone looked orange there
    lit = px[(lum > np.percentile(lum, 75)) & (lum < np.percentile(lum, 95)) & (px.max(1) < 0.97)]
    if len(lit) > 0.03 * len(px):
        a = np.median(lit, 0)
        r, b = (np.float32([r / g, b / g]) ** (1 - LIT)) * (np.float32([a[0] / a[1], a[2] / a[1]]) ** LIT)
        g = 1.0
    t = np.float32([np.clip(r / g, *RG), 1.0, np.clip(b / g, *BG)])
    return t * y / float(t @ LUM)


def stated_colour(name):
    """a colour the person's own sheet states (#RRGGBB in the environment variable), linear; None without one"""
    v = os.environ.get(name, "").strip().lstrip("#")
    if len(v) != 6 or any(c not in "0123456789abcdefABCDEF" for c in v):
        return None
    return to_linear(np.float32([int(v[k:k + 2], 16) for k in (0, 2, 4)]) / 255.0).astype(np.float32)


def agreed_tone(stated, seen, share=0.35):
    """a sheet's colour swatch is as light as the person's skin, but often yellower than the photographs beside it: its
    brightness, and mostly the photographs' hue. share: how much of the swatch's hue is kept"""
    stated, seen = np.maximum(np.float32(stated), 1e-4), np.maximum(np.float32(seen), 1e-4)
    t = (stated / stated[1]) ** share * (seen / seen[1]) ** (1 - share)
    return (t * float(stated @ LUM) / float(t @ LUM)).astype(np.float32)


def resting_folds(psi):
    """share of the photo's creases that a resting face keeps: a smile folds the lids, cheeks and mouth corners, and the rig
    makes those folds again when the character smiles. psi: the fitted expression in standard deviations"""
    if psi is None or not len(psi):
        return 1.0
    r = float(np.sqrt(np.mean(np.square(np.asarray(psi, np.float64)[:10]))))
    return float(np.clip(1.0 - (r - 0.4) / 0.8, 0.2, 1.0))


def redness(lin, plain, tone, cx, cy, rx, ry):
    """how much redder than the person's tone a region is (blood units)"""
    y, x = (np.mgrid[0:W, 0:W].astype(np.float32) + 0.5) / W
    m = (plain > 0.5) & (((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2 < 1)
    if m.sum() < 200:
        return None
    px = lin[m]
    return float(np.log(np.median(px[:, 0] / np.maximum(px[:, 1], 1e-3)) / (tone[0] / tone[1])))


def find_marks(lin, ok, limit=160):
    """[(x, y, sigma, strength)] in texels of the working size: round spots darker or redder than the skin around them"""
    g = np.log(np.maximum(lin, 2e-3))
    # how a spot shows: darker, or redder (green and blue lose more than red)
    sig = np.stack([-(g @ LUM), 0.8 * (g[..., 0] - g[..., 1])], -1)
    rough = np.sqrt(blur((sig[..., 0] - blur(sig[..., 0], 3.0)) ** 2, 14.0))
    found = []
    for s in (1.4, 2.0, 2.9, 4.2):
        safe = cv2.erode(ok, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (int(4 * s) | 1,) * 2))
        for c in (0, 1):
            d = blur(sig[..., c], s) - blur(sig[..., c], 1.6 * s)
            peak = (d == cv2.dilate(d, np.ones((3, 3), np.uint8))) & (safe > 0.5)
            need = np.maximum((0.020 if c == 0 else 0.026) * max(1.0, s / 2.2) ** 2, 1.1 * rough)     # a large faint spot is shade
            dxx, dyy = cv2.Sobel(d, cv2.CV_32F, 2, 0, ksize=3), cv2.Sobel(d, cv2.CV_32F, 0, 2, ksize=3)
            dxy = cv2.Sobel(d, cv2.CV_32F, 1, 1, ksize=3)
            tr, det = dxx + dyy, dxx * dyy - dxy * dxy
            round_ = (det > 0) & (tr * tr < 5.2 * np.maximum(det, 1e-12))           # 4 is a circle; a line goes to infinity
            for y, x in zip(*np.nonzero(peak & round_ & (d > need))):
                found.append((float(d[y, x]), int(x), int(y), s))
    # a large faint spot with a twin on the other side of the face is the fold or the hollow beside the eye, not a mark
    n = lin.shape[1]
    big = [q for q in found if q[3] >= 2.0]
    # (a mole is sharp: it answers as strongly at a small size, a fold does not)
    sharp = lambda q: any(o[3] <= 2.0 and o[0] > 0.8 * q[0] and abs(o[1] - q[1]) <= 3 and abs(o[2] - q[2]) <= 3 for o in found)    # noqa: E731
    folds = [q for q in found if q[3] >= 2.9 and q[0] < 0.16 and not sharp(q) and
             any(abs(q[1] + o[1] - 2 * CENTRE * n) < 0.040 * n and abs(q[2] - o[2]) < 0.025 * n and abs(q[1] - o[1]) > 0.06 * n for o in big)]
    found = [q for q in found if all((q[1] - o[1]) ** 2 + (q[2] - o[2]) ** 2 > (3.0 * o[3]) ** 2 for o in folds)]
    found.sort(reverse=True)
    out = []
    for v, x, y, s in found:
        if all((x - q[0]) ** 2 + (y - q[1]) ** 2 > (2.2 * max(s, q[2])) ** 2 for q in out):
            out.append((x, y, s, v))
        if len(out) >= limit:
            break
    return out


def marks_layer(lin, marks):
    """log offset of the marks at full size: each spot's difference from the ring around it, inside a soft round patch"""
    g = np.log(np.maximum(lin, 2e-3)).astype(np.float32)
    out = np.zeros((SIZE, SIZE, 3), np.float32)
    k = SIZE / W
    for x, y, s, _ in marks:
        r = int(np.ceil(4.0 * s)) + 1
        if min(x, y) < r + 1 or max(x, y) > W - r - 2:
            continue
        p = g[y - r:y + r + 1, x - r:x + r + 1]
        n = int(round((2 * r + 1) * k))
        p = cv2.resize(p, (n, n), interpolation=cv2.INTER_CUBIC)
        v, u = np.mgrid[0:n, 0:n].astype(np.float32)
        d = np.hypot((u + 0.5) / k - r - 0.5, (v + 0.5) / k - r - 0.5) / s
        ring = np.median(p[(d > 2.6) & (d < 3.8)], 0)
        w = 1 - smooth(1.5, 2.6, d)
        off = np.clip(p - ring, -1.2, 0.25) * w[..., None]
        off = np.where(off @ LUM < 0.02, 1, 0)[..., None] * off * MARK_GAIN   # the photo's own blur flattened it
        X, Y = int(round((x - r) * k)), int(round((y - r) * k))
        q = out[Y:Y + n, X:X + n]
        out[Y:Y + n, X:X + n] = np.where(np.abs(off) > np.abs(q), off, q)
    return out


def deepen_lips(skin, photo, lips, plain):
    """bring the lips to the depth they have in the photograph. The projected red never covers the head's lips quite, and shine
    lightens them again: they came out half as deep as in every photo. Changes skin (linear, full size) in place"""
    red = (lips > 0) & (opening(W) < 0.5)
    y, x = np.mgrid[0:W, 0:W].astype(np.float32) / W
    small = cv2.resize(skin, (W, W), interpolation=cv2.INTER_AREA)
    if red.sum() < 200 or (plain > 0.5).sum() < 200:
        return None
    lg = lambda q: np.log(np.maximum(q, 2e-3))                        # noqa: E731
    past = beyond_lips(W)
    clear = red & (past < -0.05) & (past > -0.30) & (y > MOUTH[1] + 0.8 * MOUTH[3])      # the lower lip, away from the gap of the mouth
    px = lg(photo[clear]) - lg(np.median(photo[plain > 0.5], 0))
    want = np.clip(0.85 * np.median(px, 0) + 0.15 * LIP, LIP - 0.40, LIP + 0.80)
    base = lg(np.median(small[plain > 0.5], 0))
    m = 1 - smooth(-0.05, 0.09, past)
    off = np.zeros((W, W, 3), np.float32)
    for part, extra in ((y < MOUTH[1], -0.10), (y >= MOUTH[1], 0.05)):
        now = np.median(lg(small[red & part]), 0) - base
        off[part] = np.clip(want + extra * np.float32([0.6, 1, 1]) - LIP_LIFT - now, -1.0, 0.15)
        # the gap of the mouth and the corners' shadow lie on the lips wherever photo and head differ by a hair: a lip has one colour,
        # and only little light and shade
        d = lg(small[part]) - base - now
        dy = d @ LUM
        off[part] += skin_clean.press(dy, 0.15, 0.20)[:, None] - dy[:, None] - 0.7 * (d - dy[:, None])
    off = np.dstack([blur(off[..., c], 2.0) for c in range(3)]) * m[..., None]
    for c in range(3):
        skin[..., c] *= np.exp(cv2.resize(off[..., c], (SIZE, SIZE), interpolation=cv2.INTER_LINEAR))
    return [round(float(v), 2) for v in want]


def unevenness(lin, ok):
    """(fine, patches): how uneven this person's plain skin is at about 1 mm and at 2-5 mm, relative to the least a real
    skin shows. Robust, so that marks and glare do not count; the light on the pores is in the photo too, hence the shares"""
    g = np.log(np.maximum(lin @ LUM, 2e-3)).astype(np.float32)
    inner = cv2.erode(ok, np.ones((25, 25), np.uint8)) > 0.5
    if inner.sum() < 4000:
        return 1.5, 1.7
    spread = lambda a, b: 1.48 * float(np.median(np.abs((blur(g, a) - blur(g, b))[inner])))    # noqa: E731
    return float(np.clip(spread(1.2, 4.0) * 0.95 / 0.011, 1.2, 2.2)), float(np.clip(spread(4.0, 14.0) * 0.75 / 0.014, 1.3, 2.4))


def blemishes(seed, level):
    """log offset of the small spots every face has and a photo is too soft to show: faint freckles, clogged pores on the
    nose, a few pink spots. level 0..1: how many marks the photos showed. Never strong: what is distinct comes from the photo"""
    rng = np.random.default_rng(seed + 40)
    out = np.zeros((SIZE, SIZE, 3), np.float32)

    def spots(n, areas, mm, strength, pigment):
        for _ in range(int(n)):
            cx, cy, rx, ry = areas[rng.integers(len(areas))]
            a, q = rng.uniform(0, 2 * np.pi), np.sqrt(rng.random())
            x, y = (CENTRE + cx * rng.choice((-1, 1)) + rx * q * np.cos(a)) * SIZE, (cy + ry * q * np.sin(a)) * SIZE
            s = rng.uniform(*mm) / MM_TEXEL
            k = int(np.ceil(3.2 * s)) + 1
            X, Y = int(x), int(y)
            v, u = np.mgrid[-k:k + 1, -k:k + 1].astype(np.float32)
            u, v = u - (x - X), v - (y - Y)
            t, e = rng.uniform(0, np.pi), rng.uniform(0.75, 1.3)       # none is a perfect disc
            u, v = (u * np.cos(t) + v * np.sin(t)) * e, (v * np.cos(t) - u * np.sin(t)) / e
            w = np.exp(-0.5 * (np.hypot(u, v) / s) ** 2) * rng.uniform(*strength)
            out[Y - k:Y + k + 1, X - k:X + k + 1] += w[..., None] * pigment
    cheeks, front, nose, chin = (0.150, 0.500, 0.095, 0.085), (0.0, 0.225, 0.190, 0.070), (0.0, 0.430, 0.045, 0.060), (0.0, 0.690, 0.090, 0.035)
    spots(70 + 90 * level, (cheeks, cheeks, front, chin, nose), (0.18, 0.45), (0.05, 0.20), MELANIN)
    spots(90, (nose,), (0.10, 0.17), (0.10, 0.28), MELANIN)
    spots(14 + 26 * level, (cheeks, front, chin), (0.35, 1.1), (0.06, 0.18), BLOOD)
    return out


def marks_relief(marks, lin):
    """height in millimetres of the marks: a red one is a pimple and stands up, a dark one hardly"""
    h = np.zeros((W, W), np.float32)
    g = np.log(np.maximum(lin, 2e-3))
    red = blur(g[..., 0] - g[..., 1], 1.0)
    for x, y, s, v in marks:
        r = int(np.ceil(4 * s)) + 1
        if v < 0.05 or min(x, y) < r or max(x, y) > W - r - 1:
            continue
        ring = np.median(red[y - r:y + r + 1, x - r:x + r + 1])
        up = 0.05 + 0.22 * float(np.clip((red[y, x] - ring) / 0.20, 0, 1))
        b, a = np.mgrid[-r:r + 1, -r:r + 1].astype(np.float32)
        q = h[y - r:y + r + 1, x - r:x + r + 1]
        np.maximum(q, up * np.exp(-0.5 * (a * a + b * b) / (1.3 * s) ** 2), out=q)
    return h


def generate(tone, lip, cheek=0.09, nose=0.12, seed=1, regional=None, uneven=(1.5, 1.7), surface=None):
    """the skin without marks, linear, SIZE x SIZE x 3; tone and lip: linear colours, cheek and nose: redness; regional: the
    person's own slow colour changes (skin_measure.regional), which take the place of most of the typical ones; uneven: unevenness(); surface: Surface of the head, or None
    for patterns laid in the texture itself"""
    y, x = (np.mgrid[0:SIZE, 0:SIZE].astype(np.float32) + 0.5) / SIZE
    d = np.abs(x - CENTRE)
    blood = cheek * ellipse(d, y, 0.140, 0.480, 0.085, 0.075, 0.9)
    blood += nose * ellipse(d, y, 0.0, 0.445, 0.050, 0.048, 0.8)
    blood += 0.10 * ellipse(d, y, 0.350, 0.515, 0.050, 0.130, 0.4)              # ears
    blood += 0.035 * ellipse(d, y, 0.0, 0.690, 0.060, 0.045, 0.9)               # chin
    lids = ellipse(d, y, 0.107, 0.398, 0.078, 0.058, 0.5)
    under = ellipse(d, y, 0.100, 0.440, 0.058, 0.024, 0.8)
    blood += 0.045 * lids + 0.030 * under
    melanin = 0.045 * lids + 0.050 * under + 0.025 * ellipse(d, y, 0.0, 0.225, 0.190, 0.080, 0.8)
    melanin += 0.030 * ellipse(d, y, 0.075, 0.540, 0.022, 0.050, 0.9)           # beside the nose and mouth
    if regional is not None:
        blood *= 0.45; melanin *= 0.35
    # uneven the way skin is: broad fields, patches, and fine grain, each with its own pattern for the two pigments
    lay = surface.lay if surface is not None else (lambda f, signed=True: f)
    n = lambda cell, k: lay(value_noise(SIZE, cell, seed * 101 + k))    # noqa: E731
    fine, patch = uneven
    blood += 0.010 * n(260, 1) + 0.012 * n(95, 2) + patch * 0.011 * n(38, 3) + fine * 0.013 * n(15, 4)
    melanin += 0.010 * n(300, 5) + 0.011 * n(110, 6) + patch * 0.010 * n(30, 7) + fine * (0.015 * n(10, 8) + 0.017 * n(4.2, 9))
    # blood shows through in separate small patches rather than as an even veil
    blood += 0.013 * patch * (np.maximum(n(48, 10) - 0.7, 0) - 0.14) * (0.4 + np.clip(ellipse(d, y, 0.140, 0.500, 0.110, 0.100, 0.9), 0, 1))
    # pores: small dark dots, larger and denser on nose and inner cheeks; absent on lids and lips
    rng = np.random.default_rng(seed)
    zone = np.clip(ellipse(d, y, 0.0, 0.420, 0.062, 0.080, 0.5) + 0.8 * ellipse(d, y, 0.105, 0.480, 0.075, 0.060, 0.8)
                   + 0.45 * ellipse(d, y, 0.0, 0.260, 0.180, 0.090, 0.6) + 0.35 * ellipse(d, y, 0.0, 0.690, 0.110, 0.060, 0.6) + 0.18, 0, 1)
    dots = np.zeros((SIZE, SIZE), np.float32)
    cell = 4.6
    k = int(SIZE / cell)
    jx, jy = np.meshgrid(np.arange(k), np.arange(k))
    px = np.clip(((jx + rng.uniform(0.05, 0.95, jx.shape)) * cell).astype(int), 0, SIZE - 1)
    py = np.clip(((jy + rng.uniform(0.05, 0.95, jx.shape)) * cell).astype(int), 0, SIZE - 1)
    dots[py, px] = rng.uniform(0.2, 1.0, jx.shape) ** 2
    pore = lay(blur(dots, 0.9) * 5.5 + blur(dots * (rng.random(dots.shape) < 0.25), 1.5) * 9.0, False) * zone * (1 - 0.8 * lids)
    melanin += 0.110 * fine * (pore - float(pore.mean()))
    blood += 0.020 * pore
    out = np.empty((SIZE, SIZE, 3), np.float32)
    for c in range(3):
        out[..., c] = tone[c] * np.exp(BLOOD[c] * blood + MELANIN[c] * melanin)
    del dots, pore, zone, blood, melanin
    if regional is not None:
        out *= np.exp(cv2.resize(regional, (SIZE, SIZE), interpolation=cv2.INTER_LINEAR))
    # lips: creases that run across the lip, a soft border
    cx, cy, rx, ry = MOUTH
    m = 0.90 * (1 - smooth(-0.06, 0.10, beyond_lips(SIZE)))      # the red of the lip fades into the skin, it has no drawn outline
    ang = np.arctan2((y - cy) / ry, (x - cx) / rx)
    crease = np.interp(ang.ravel(), np.linspace(-np.pi, np.pi, 721), np.convolve(np.random.default_rng(seed + 5).standard_normal(721), [0.25, 0.5, 0.25], "same")).reshape(ang.shape).astype(np.float32)
    inner = 1 - smooth(1.0, 1.35, np.sqrt(((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2))
    shade = np.where(y < cy, -0.10, 0.03) + 0.085 * crease - 0.20 * inner + 0.05 * n(34, 11) + 0.03 * n(9, 12)
    for c in range(3):
        col = lip[c] * np.exp(shade * (1.0, 1.15, 1.10)[c])
        out[..., c] = out[..., c] * (1 - m) + col * m
    # wet pink rim of the lids, seen as a thin line where the eyeball starts
    for ex, ey in EYES:
        rim = ellipse(x, y, ex, ey, 0.047, 0.036, 0.12)
        for c in range(3):
            out[..., c] *= np.exp(rim * (0.01, -0.07, -0.04)[c])
    return out


def write(path, lin):
    img = np.stack([np.clip(to_srgb(np.clip(lin[..., c], 0, 1)) * 255, 0, 255).round().astype(np.uint8) for c in (2, 1, 0)], -1)
    cv2.imwrite(str(path), img)


def build(out_dir, fresh=False, log=print, psi=None, hairy=True, stated=None):
    """replace skin.png by the generated skin; returns the entries for character_meta.json. fresh: skin.png was just projected
    (a new photo build), otherwise an existing skin_photo.png is the photograph; hairy False: the photos were found to show no
    beard, so a shadow under the lip is not taken for one; stated: the colour a character sheet gave (linear), if the
    environment does not name one"""
    release_memory()
    d = Path(out_dir)
    if fresh or not (d / "skin_photo.png").exists():
        shutil.copy2(d / "skin.png", d / "skin_photo.png")
    src = cv2.imread(str(d / "skin_photo.png"))
    lin = to_linear(cv2.resize(src, (W, W), interpolation=cv2.INTER_AREA)[..., ::-1].astype(np.float32) / 255.0).astype(np.float32)
    zone, donors, lips = region_masks(d / "head.obj", W)
    y, x = (np.mgrid[0:W, 0:W].astype(np.float32) + 0.5) / W
    hole = opening(W)
    for cx, cy in EYES:                                               # lids, lashes and their folds are not plain skin
        hole = np.maximum(hole, (((x - cx) / 0.085) ** 2 + ((y - cy) / 0.062) ** 2 < 1).astype(np.float32))
    beard = beard_mask(lin, zone, donors, lips)[0] if hairy else np.zeros((W, W), np.float32)
    open_ = ((1 - cv2.dilate(np.maximum(lips, hole), np.ones((9, 9), np.uint8))) * (beard < 0.02)).astype(np.float32)
    cov, bmap, rep = brows(lin, open_)
    brow = cv2.dilate((cov > 0.04).astype(np.uint8), cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (25, 25))).astype(np.float32)
    prov = cv2.imread(str(d / "skin_provenance.png"))
    seen = (cv2.resize(prov, (W, W), interpolation=cv2.INTER_AREA)[..., 2] > 215).astype(np.float32) if prov is not None else np.ones((W, W), np.float32)
    plain = open_ * (1 - brow) * seen
    face = np.maximum(donors, 0) * (y < 0.60)
    seen_tone = person_tone(lin, plain, face)
    ck = [redness(lin, plain, seen_tone, CENTRE + q * 0.135, 0.480, 0.055, 0.045) for q in (-1, 1)]
    ck = [q for q in ck if q is not None]
    nz = redness(lin, plain, seen_tone, CENTRE, 0.440, 0.035, 0.030)
    cheek = float(np.clip(0.045 + 0.5 * (np.mean(ck) if ck else 0.09), 0.03, 0.17))
    nose = float(np.clip(0.060 + 0.5 * (nz if nz is not None else 0.12), 0.05, 0.20))
    # the lip that shows below any moustache; only its hue and depth relative to the skin, inside what lips look like
    ring = (lips > 0) & (opening(W) < 0.5) & (y > MOUTH[1] + 0.6 * MOUTH[3]) & (seen > 0.5)
    own = np.log(np.maximum(np.median(lin[ring], 0), 2e-3) / seen_tone) if ring.sum() > 50 else np.float32([-0.25, -0.62, -0.45])
    named = stated_colour("CC_SKIN_TONE")
    stated = named if named is not None else None if stated is None else np.float32(stated)       # a character sheet may state the colour itself
    tone = seen_tone if stated is None else agreed_tone(stated, seen_tone)
    typical = np.float32([-0.22, -0.62, -0.45])
    lip = tone * np.exp(0.3 * typical + 0.7 * np.clip(own, typical - 0.35, typical + 0.25))
    if stated_colour("CC_LIP_TONE") is not None:                       # a palette names the lit colour of the lip, gloss included
        lip = np.sqrt(lip * stated_colour("CC_LIP_TONE"))
    # skin up to the lid edge and between the hair: what the slow colours and the folds are measured on
    eye = np.zeros((W, W), np.float32)
    for cx, cy in EYES:
        eye = np.maximum(eye, (((x - cx) / 0.056) ** 2 + ((y - cy) / 0.045) ** 2 < 1).astype(np.float32))
    nostrils = ellipse(x, y, CENTRE, 0.505, 0.075, 0.042, 0.05) > 0.5
    bare = ((1 - cv2.dilate(np.maximum(np.maximum(lips, opening(W)), eye), np.ones((5, 5), np.uint8))) * (beard < 0.02) * (1 - brow) * seen * ~nostrils
            * (y < 0.80) * (y > 0.10) * (np.abs(x - CENTRE) < 0.30)).astype(np.float32)
    bare = cv2.erode(bare, np.ones((5, 5), np.uint8))
    mesh = read_skin(d / "head.obj")
    off = regional(lin, uv_normals(mesh, W), bare, seen_tone)
    uneven = unevenness(lin, plain * (donors > 0))
    surface = Surface(mesh)
    skin = generate(tone, lip, cheek, nose, regional=off, uneven=uneven, surface=surface)
    rest = resting_folds(psi)
    # marks: on the forehead, cheeks, nose and temples; the underside of the nose shows the edge of what the photo saw
    # lashes painted over the upper lids and the shade at the wings of the nose and the corners of the mouth are no marks
    shade = np.maximum(ellipse(x, y, CENTRE, 0.518, 0.085, 0.028, 0.1), ellipse(x, y, MOUTH[0], MOUTH[1], MOUTH[2] + 0.030, MOUTH[3] + 0.012, 0.1))
    for cx, cy in EYES:
        shade = np.maximum(shade, ellipse(x, y, cx, cy - 0.032, 0.090, 0.066, 0.1))
    ok = cv2.erode((plain * (shade < 0.5) * (y < 0.72) * (y > 0.12) * (np.abs(x - CENTRE) < 0.27) * (1 - ellipse(x, y, CENTRE, 0.496, 0.07, 0.04, 0.1))).astype(np.float32), np.ones((5, 5), np.uint8))
    marks = find_marks(lin, ok)
    # the lower lip shades the hollow under it in every photo; the head has that hollow already
    h = folds(lin, bare * (ellipse(x, y, CENTRE, 0.668, 0.095, 0.036, 0.1) < 0.5).astype(np.float32)) * rest + marks_relief(marks, lin) / FOLD_MM
    # each area of the face has its own structure, as strong as the photos show it there
    zones = skin_regions.zones(W)
    lum_log = np.log(np.maximum(lin @ LUM, 2e-3)).astype(np.float32)
    strong = skin_regions.strengths(lum_log, bare, zones)
    fine, pit = skin_regions.relief(SIZE, zones, strong, surface.lay, skin_regions.seen_structure(lum_log, bare))
    fine += cv2.resize(h.astype(np.float32) * FOLD_MM, (SIZE, SIZE), interpolation=cv2.INTER_LINEAR)
    texel = mesh_texel_size_mm(mesh[0], mesh[2], mesh[1], mesh[3], (SIZE, SIZE))
    cv2.imwrite(str(d / "skin_folds.png"), skin_regions.encode(relief_normal(fine, texel, 1.0), zones)[..., [2, 1, 0, 3]])
    # and pigment; what sits in a pore is darker and browner. (Half precision: it waits here while the photo is cleaned)
    no_lip = 1 - cv2.resize(blur(lips, 2.0), (SIZE, SIZE), interpolation=cv2.INTER_LINEAR)[..., None]
    pigment = skin_regions.tint(SIZE, zones, lay=surface.lay, share=0.6 if MODE == "clean" else 1.0)
    pigment *= no_lip
    pigment -= 0.30 * pit[..., None] * np.float32([0.6, 0.9, 1.0])
    bright = lum_log[(plain * face) > 0.5]
    shade, sunk = skin_regions.sockets(SIZE, lum_log, seen * (1 - brow), float(np.median(bright))) if len(bright) else skin_regions.sockets(SIZE)
    pigment += shade
    del shade
    pigment = pigment.astype(np.float16)
    del fine, pit, surface, no_lip
    release_memory()
    install_normal_map(d / "head.mtl", "skin_folds.png")
    layer = marks_layer(lin, marks)
    if MODE == "clean":                                               # the marks are in it; the plain skin is what is left without
        px = lin[(plain * face) > 0.5]
        gain = np.clip(tone / np.maximum(np.median(px, 0), 1e-3), 0.4, 2.0)
        skin = skin_clean.clean(to_linear(src[..., ::-1].astype(np.float32) / 255.0).astype(np.float32), skin, cov, beard, lips, seen, gain, tone)
        skin *= np.exp(-layer / MARK_GAIN)
    lip_depth = deepen_lips(skin, lin, lips, plain * face)
    for c in range(3):
        skin[..., c] *= np.exp(pigment[..., c].astype(np.float32))
    write(d / "skin_base.png", skin)                                  # without marks, and otherwise the same skin
    layer = layer + blemishes(1, min(len(marks) / 60.0, 1.0))
    for c in range(3):
        skin[..., c] *= np.exp(layer[..., c])
    write(d / "skin.png", skin)
    meta = {"skin_photo_png": str((d / "skin_photo.png").resolve()), "skin_base_png": str((d / "skin_base.png").resolve()),
            "skin_png": str((d / "skin.png").resolve()), "skin_generated": {
                "source": MODE,                 "tone_linear": [round(float(v), 4) for v in tone], "lip_linear": [round(float(v), 4) for v in lip],
                "tone_stated": stated is not None, "stated_linear": None if stated is None else [round(float(v), 4) for v in stated], "fold_share": round(rest, 3), "areas": {k: round(v, 2) for k, v in strong.items()}, "eye_shade": sunk, "lip_depth": lip_depth, "uneven": [round(v, 2) for v in uneven], "cheek": round(cheek, 3), "nose": round(nose, 3), "brows": rep,
                "marks": [[round(m[0] / W, 4), round(m[1] / W, 4), round(m[2] / W, 5), round(m[3], 3)] for m in marks]}}
    if min(rep.values()) > 0.4:                                       # both brows were followed
        cv2.imwrite(str(d / "brow_map.png"), np.clip(bmap[..., [2, 1, 0, 3]] * 255, 0, 255).round().astype(np.uint8))
        meta["brow_map_png"] = str((d / "brow_map.png").resolve())
    log(f"skin: generated, tone {np.round(tone, 3).tolist()}, cheeks {cheek:.2f}, nose {nose:.2f}, uneven {uneven[0]:.2f}/{uneven[1]:.2f}, {len(marks)} marks from the photos, brows {rep}")
    return meta


def bearded(facial_hair):
    """False only when the photos were searched and no beard, not even stubble, was found (or the person has none)"""
    q = facial_hair or {}
    return bool(q.get("detected", True) or q.get("peak_region_coverage", 0.0) > 0.08)


def register(out_dir):
    """give an existing build the generated skin"""
    d = Path(out_dir).resolve()
    if d.name == "studio_photo":
        raise SystemExit("studio_photo is a protected reference build")
    p = d / "character_meta.json"
    meta = json.loads(p.read_text())
    if (d / "skin_photo.png").exists():
        shutil.copy2(d / "skin_photo.png", d / "skin.png")
    if (meta.get("facial_hair") or {}).get("detected") and ((d / "skin_shaven.png").exists() or meta.get("skin_shaven_png")):
        import photo_beard                                            # the coverage of the beard comes from the photograph
        photo_beard.build(d)
    was = meta.get("skin_generated") or {}
    meta.update(build(d, fresh=True, psi=meta.get("expression_psi"), hairy=bearded(meta.get("facial_hair")),
                      stated=(was.get("stated_linear") or was.get("tone_linear")) if was.get("tone_stated") else None))
    if "hair_eumelanin" in meta:
        from hair_analysis import black_hair
        meta["hair_eumelanin"] = black_hair(meta["hair_eumelanin"], meta.get("hair_pheomelanin", 0.4), meta.get("brow_eumelanin"),
                                            ((meta.get("hair_photo") or {}).get("front") or {}).get("hair_lum"))
    meta.pop("skin_shaven_png", None)                                 # no beard is in this skin
    p.write_text(json.dumps(meta, indent=1))
    return meta


if __name__ == "__main__":
    for folder in sys.argv[1:]:
        register(folder)
