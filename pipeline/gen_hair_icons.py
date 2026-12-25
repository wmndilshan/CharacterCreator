#!/usr/bin/env python3
"""Line-art icons for the hairstyle cards and the hair / beard / brow part tiles.

A thin outline of a head with the hair (or beard) as a shaded shape: original drawings, no photo, scan or model input.
-> assets/ui/hair_icons/<name>.png (128 px RGBA) and, with --sheet FILE, a contact sheet.
Coordinates are on a 100 x 100 canvas, y down. Profiles face left."""
import argparse
import math
import os

import cv2
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "assets/ui/hair_icons")
SIZE, SS = 128, 5
K = SIZE * SS / 100.0
LINE, FILL, STRAND, SOFT, HEAD = (206, 212, 219), (122, 131, 141), (74, 82, 91), (78, 86, 95), (150, 158, 167)


def curve(pts, closed=False, n=14):
    """Catmull-Rom through the points; a point written (x, y, 1) is a sharp corner."""
    p = [np.array(q[:2], float) for q in pts]
    corner = [len(q) > 2 for q in pts]
    N, out = len(p), []
    for i in range(N if closed else N - 1):
        a, b = p[i], p[(i + 1) % N]
        p0 = p[(i - 1) % N] if (closed or i > 0) and not corner[i] else a
        p3 = p[(i + 2) % N] if (closed or i + 2 < N) and not corner[(i + 1) % N] else b
        L = np.linalg.norm(b - a) + 1e-9
        m0, m1 = b - p0, p3 - a
        m0 = m0 * (L / (np.linalg.norm(m0) + 1e-9)); m1 = m1 * (L / (np.linalg.norm(m1) + 1e-9))
        t = np.linspace(0, 1, n, endpoint=False)[:, None]
        out.append((2 * t**3 - 3 * t**2 + 1) * a + (t**3 - 2 * t**2 + t) * m0 + (3 * t**2 - 2 * t**3) * b + (t**3 - t**2) * m1)
    if not closed:
        out.append(p[-1][None])
    return np.concatenate(out)


def resample(c, n):
    s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(c, axis=0), axis=1))]
    u = np.linspace(0, s[-1], n)
    return np.c_[np.interp(u, s, c[:, 0]), np.interp(u, s, c[:, 1])]


def normals(c):
    t = np.gradient(c, axis=0)
    t /= np.linalg.norm(t, axis=1, keepdims=True) + 1e-9
    return np.c_[t[:, 1], -t[:, 0]]


def offset(c, d):
    """Move a curve outward (left of travel for the skull curves) by d, a number or key values along the curve."""
    d = np.interp(np.linspace(0, 1, len(c)), np.linspace(0, 1, np.size(d)), np.atleast_1d(d))
    return c + normals(c) * d[:, None]


def wavy(c, amp, waves, phase=0.0, ease=0.25):
    u = np.linspace(0, 1, len(c))
    return c + normals(c) * (amp * np.minimum(1, u / max(ease, 1e-6)) * np.sin(2 * math.pi * waves * u + phase))[:, None]


def scallop(c, amp, bumps):
    """Rounded lobes along a curve (curly outlines)."""
    return c + normals(c) * (amp * np.abs(np.sin(math.pi * bumps * np.linspace(0, 1, len(c)))))[:, None]


def between(a, b, n, lo=0.12, hi=0.88, wave=0.0, waves=2.5):
    """n strand lines running along two rails, evenly spread between them."""
    a, b = resample(a, 60), resample(b, 60)
    out = []
    for i, v in enumerate(np.linspace(lo, hi, n)):
        c = a + (b - a) * v
        out.append(wavy(c, wave, waves, i * 0.5) if wave else c)
    return out


class Icon:
    def __init__(self):
        self.rgb = np.zeros((SIZE * SS, SIZE * SS, 3), np.float32)
        self.a = np.zeros((SIZE * SS, SIZE * SS), np.float32)

    def _px(self, c):
        return np.round(np.asarray(c) * K * 16).astype(np.int32)

    def _over(self, m, col, alpha=1.0):
        x, y, w, h = cv2.boundingRect(m)
        if not w:
            return
        r = np.s_[y:y + h, x:x + w]
        m = m[r].astype(np.float32) / 255.0 * alpha
        a, rgb = self.a[r], self.rgb[r]
        out = m + a * (1 - m)
        self.rgb[r] = (np.asarray(col, np.float32) * m[..., None] + rgb * (a * (1 - m))[..., None]) / np.maximum(out, 1e-6)[..., None]
        self.a[r] = out

    def mask(self, *shapes):
        m = np.zeros(self.a.shape, np.uint8)
        for c in shapes:
            cv2.fillPoly(m, [self._px(c)], 255, cv2.LINE_AA, 4)
        return m

    def stroke(self, c, w, closed=False, taper=False, m=None):
        m = np.zeros(self.a.shape, np.uint8) if m is None else m
        p = self._px(c)
        if taper:
            u = np.linspace(0, 1, len(p) - 1)
            for i in range(len(p) - 1):
                cv2.line(m, p[i], p[i + 1], 255, max(1, int(w * K * (0.25 + 0.75 * math.sin(math.pi * min(1, 0.12 + 0.88 * u[i])) ** 0.6))), cv2.LINE_AA, 4)
        else:
            cv2.polylines(m, [p], closed, 255, max(1, int(round(w * K))), cv2.LINE_AA, 4)
        return m

    def line(self, c, w=1.5, col=LINE, closed=False, alpha=1.0):
        self._over(self.stroke(c, w, closed), col, alpha)

    def hair(self, shape, strands=(), fill=FILL, edge=LINE, w=1.35, sw=0.95, strand=STRAND):
        m = self.mask(shape)
        self._over(m, fill)
        lines = np.zeros_like(m)
        for s in strands:
            self.stroke(s, sw, taper=True, m=lines)
        self._over(np.minimum(m, lines), strand)
        if edge:
            self.line(shape, w, edge, True)

    def erase(self, shape):
        self.a[self.mask(shape) > 127] = 0

    def union(self, parts, w=1.35):
        """Several overlapping hair shapes as one, with a single outline round all of them."""
        m = self.mask(parts[0][0])
        for shape, _ in parts[1:]:
            m = np.maximum(m, self.mask(shape))
        self._over(m, FILL)
        lines = np.zeros_like(m)
        for shape, strands in parts:
            own = np.zeros_like(m)
            for s in strands:
                self.stroke(s, 0.95, taper=True, m=own)
            lines = np.maximum(lines, np.minimum(own, self.mask(shape)))
        self._over(lines, STRAND)
        edge = np.zeros_like(m)
        cs, _ = cv2.findContours((m > 127).astype(np.uint8), cv2.RETR_CCOMP, cv2.CHAIN_APPROX_NONE)
        cv2.drawContours(edge, cs, -1, 255, int(round(w * K)), cv2.LINE_AA)
        self._over(edge, LINE)

    def save(self, path):
        pm = np.dstack([self.rgb * self.a[..., None], self.a * 255.0])
        pm = pm.reshape(SIZE, SS, SIZE, SS, 4).mean((1, 3))
        a = pm[..., 3:] / 255.0
        rgb = np.where(a > 1e-3, pm[..., :3] / np.maximum(a, 1e-3), 206)
        img = np.dstack([rgb[..., ::-1], pm[..., 3:]]).clip(0, 255).round().astype(np.uint8)
        cv2.imwrite(path, img, [cv2.IMWRITE_PNG_COMPRESSION, 9])
        return img


# ---------------------------------------------------------------- profile head (facing left)
FACE_P = curve([(45, 95), (44.2, 84), (40, 78.6), (33, 78.2), (27.4, 75.6), (26.4, 71.2), (28.2, 68), (25.4, 65.4), (27, 63.2), (24.6, 60.8),
                (26, 57.4), (24, 56.4), (19.4, 54.6), (20.4, 52), (24.6, 44.6), (26.4, 39.6), (25, 35.4), (25.8, 28), (29.4, 21)])
SKULL_P = curve([(29.4, 21), (36, 15.4), (46, 12.4), (57, 12), (68.5, 15.8), (77.5, 24), (81.4, 35), (80.4, 47), (75.6, 57), (71.4, 64)], n=24)
NAPE_P = curve([(71.4, 64), (69.4, 71), (69.6, 82), (73, 95)])
EAR_P = [curve([(53, 45.5), (55.4, 42.4), (59.6, 42.8), (60.8, 47), (59, 51.6), (56.8, 55.4), (54.4, 55), (53.4, 51)], True),
         curve([(55.4, 46.2), (57.4, 44.8), (58.8, 46.6), (57.4, 50), (56, 52)])]
# hairline: forehead, temple, sideburn, over the ear, down behind it to the nape
HAIRLINE = [(29.4, 21), (35.5, 23.6), (39.6, 29.5), (41, 36.6), (46.4, 39.6), (47.6, 50, 1), (51.2, 50, 1), (52, 43.4), (56.8, 39.8), (62.4, 42.6), (63.6, 51), (66, 59), (71.4, 64)]


def head_p(ic, ear=True):
    for c in (FACE_P, SKULL_P, NAPE_P):
        ic.line(c, col=HEAD)
    if ear:
        ears_p(ic)


def ears_p(ic):
    ic.line(EAR_P[0], 1.3, HEAD, True)
    ic.line(EAR_P[1], 0.9, HEAD)


def cap_p(ic, off, n=5, bumps=0, amp=0.0, wave=0.0, hairline=HAIRLINE, outer=None, strands=None, fill=FILL):
    """Short or combed-back hair following the skull; off = height over the skull from forehead to nape."""
    sk = SKULL_P
    out = offset(sk, off) if outer is None else outer
    if bumps:
        out = scallop(resample(out, 260), amp, bumps)
    inn = curve(hairline)
    if strands is None:
        lower = curve([(33, 24.5), (41, 30), (50, 35.5), (60, 38), (66, 46), (69.5, 60)])
        strands = between(out, lower, n, 0.16, 0.95, wave, 5)
    ic.hair(np.concatenate([out, inn[::-1]]), strands, fill)
    return out


def fade_p(ic, split):
    """Clipped sides: hatched, lighter than the hair on top."""
    inn = curve(HAIRLINE)
    shape = np.concatenate([SKULL_P, inn[::-1]])
    hatch = [np.array([(x, 10), (x - 5, 70)], float) for x in np.arange(32, 92, 3.1)]
    ic.hair(shape, hatch, fill=SOFT, edge=HEAD, w=1.0, sw=0.8, strand=(106, 115, 124))


def tail(root, mid, tip, w0, w1=1.0, bow=0.0):
    """Tapered lock from root to tip: (outline, left rail, right rail)."""
    c = resample(curve([root, mid, tip]), 60)
    u = np.linspace(0, 1, 60)
    w = 0.5 * (w0 * (0.62 + 0.9 * np.sin(math.pi * np.clip(0.16 + 0.62 * u, 0, 1)) ** 1.2) * (1 - u**3) + w1 * u**3)
    n = normals(c)
    a, b = c + n * w[:, None], c - n * w[:, None]
    return np.concatenate([a, b[::-1]]), a, b


def draw_tail(ic, root, mid, tip, w0, n=3, wave=0.0, tie=True):
    s, a, b = tail(root, mid, tip, w0)
    if wave:
        a, b = wavy(a, wave, 3), wavy(b, -wave, 3, 0.6)
        s = np.concatenate([a, b[::-1]])
    ic.hair(s, between(a, b, n, 0.25, 0.75, wave, 3))
    if tie:
        c = resample(curve([root, mid, tip]), 60)
        nn = normals(c)[3]
        ic.line(np.array([c[3] - nn * w0 * 0.42, c[3] + nn * w0 * 0.42]), 2.6)


def braid(ic, pts, w0, w1, n):
    """Plait: overlapping lobes alternating left and right, with a tie and a tuft."""
    c = resample(curve(pts), 200)
    nn = normals(c)
    t = np.gradient(c, axis=0); t /= np.linalg.norm(t, axis=1, keepdims=True) + 1e-9
    s, a, b = tail(tuple(c[186]), tuple((c[186] + c[199]) / 2 + t[199] * 2), tuple(c[199] + t[199] * 5), w1 * 1.1)
    ic.hair(s, between(a, b, 2, 0.35, 0.65))
    for i in range(n - 1, -1, -1):
        for sg in (1, -1) if i % 2 else (-1, 1):
            j = int((i + (0.5 if sg > 0 else 0.0) + 0.5) / (n + 0.5) * 186)
            w = w0 + (w1 - w0) * j / 186.0
            L = 186.0 / n * np.linalg.norm(c[1] - c[0]) * 0.86
            th = np.linspace(0, 2 * math.pi, 40, endpoint=False)
            ang = math.atan2(t[j][1], t[j][0]) + sg * 0.62
            e = np.c_[np.cos(th) * L, np.sin(th) * w * 0.31]
            R = np.array([[math.cos(ang), -math.sin(ang)], [math.sin(ang), math.cos(ang)]])
            ic.hair(e @ R.T + c[j] + nn[j] * sg * w * 0.2, w=1.0)
    ic.line(np.array([c[186] - nn[186] * w1 * 0.4, c[186] + nn[186] * w1 * 0.4]), 2.2)


def bun(ic, c, r, squash=0.92):
    th = np.linspace(0, 2 * math.pi, 80, endpoint=False)
    c = np.array(c, float)
    circ = lambda k, a0=0.0, a1=2 * math.pi: c + np.c_[np.cos(np.linspace(a0, a1, 50)), np.sin(np.linspace(a0, a1, 50)) * squash] * r * k
    sp = np.linspace(0.6, 9.5, 120)
    spiral = c + np.c_[np.cos(sp), np.sin(sp) * squash] * (r * 0.09 * sp)[:, None]
    ic.hair(c + np.c_[np.cos(th), np.sin(th) * squash] * r, [spiral, circ(0.8, 3.4, 5.6)], sw=1.0)


# combed towards a gather at the point q
def gathered_p(ic, q, off=(1.0, 2.4, 2.6, 2.2, 1.4), nape_y=64):
    q = np.array(q, float)
    starts = [(31, 21.5), (37, 26), (41, 33), (47, 40), (55, 40.5), (62, 43), (65, 54), (70, 62)]
    st = []
    for s in starts:
        s = np.array(s, float); m = (s + q) / 2 + np.array([-(q - s)[1], (q - s)[0]]) * -0.13
        st.append(curve([tuple(s), tuple(m), tuple(q)]))
    cap_p(ic, off, strands=st)


def long_p(ic, y, front_x=48, back=5.0, wave=0.0, off=(2.0, 4.4, 5.0, 4.6, 4.6), n=6, tip=0.0, waves=2.5, cover_ear=True, bumps=0):
    """Loose hair to height y in profile, falling over (or tucked behind) the ear."""
    out = offset(SKULL_P[:int(len(SKULL_P) * 0.80)], off)
    ybk = np.array([out[-1], (out[-1][0] + back * 0.4, (out[-1][1] + y) / 2), (out[-1][0] + back * 0.1 - tip, y)])
    outer = np.concatenate([out[:-1], resample(curve([tuple(q) for q in ybk]), 60)])
    if cover_ear:
        inner = curve([(29.4, 21), (36, 25), (41, 33), (front_x - 3.2, 46), (front_x - 1.5, (46 + y) / 2), (front_x, y)])
    else:
        inner = curve([(29.4, 21), (35.5, 23.6), (40, 30), (46, 37), (53, 40.6), (60, 41.6), (63.4, 50), (62.5, (50 + y) / 2), (62, y)])
    if wave:
        k = int(len(outer) * 0.62)
        outer = np.concatenate([outer[:k], wavy(resample(outer[k:], 80), wave, waves)])
        inner = np.concatenate([resample(inner, 100)[:35], wavy(resample(inner, 100)[35:], -wave, waves)])
    if bumps:
        outer = scallop(resample(outer, 300), 1.7, bumps); inner = resample(inner, 100)
    hem = curve([tuple(outer[-1]) + (1,), ((outer[-1][0] * 2 + inner[-1][0]) / 3, y + 1.6), ((outer[-1][0] + 2 * inner[-1][0]) / 3, y + 1.4), tuple(inner[-1]) + (1,)])
    whorl = np.array([60.0, 11.0])
    st = []
    for i, v in enumerate(np.linspace(0.14, 0.88, n)):
        e = hem[int(v * (len(hem) - 1))]
        x = 78 + (front_x - 42) * 0 - v * (78 - (front_x - 1.5) if cover_ear else 17)
        c = resample(curve([tuple(whorl + (13 - 30 * v, 5.5 + 3 * v - 8 * v * (1 - v))), (x + 3.4 - 6.5 * v, 30), (x, 52), tuple(e)]), 80)
        st.append(wavy(c, wave * 1.0 or 0.0, waves, i * 0.4) if wave else c)
    ic.hair(np.concatenate([outer, hem, inner[::-1]]), st)


# ---------------------------------------------------------------- front head
FACE_F = curve([(50, 14), (60.5, 16.2), (68.4, 23.6), (71.4, 34), (71, 46), (68.8, 57), (63.8, 67.4), (56.6, 75.4), (50, 77.8),
                (43.4, 75.4), (36.2, 67.4), (31.2, 57), (29, 46), (28.6, 34), (31.6, 23.6), (39.5, 16.2)], True)
EAR_F = curve([(71.4, 42.4), (74.4, 40.4), (76.6, 43), (75.8, 49), (73, 55), (70.2, 54.4)])
NECK_F = curve([(61.6, 70.5), (61.8, 82), (64, 88), (72, 92.5)])
flip = lambda c: np.c_[100 - np.asarray(c)[:, 0], np.asarray(c)[:, 1]]
SKULL_F = curve([(29, 44), (28.6, 34), (31.6, 23.6), (39.5, 16.2), (50, 14), (60.5, 16.2), (68.4, 23.6), (71.4, 34), (71, 44)], n=24)
HAIRLINE_F = [(29, 44), (31.2, 40), (32.4, 33), (37, 27.4), (50, 25.4), (63, 27.4), (67.6, 33), (68.8, 40), (71, 44)]


def head_f(ic, neck=True):
    for s in (lambda c: c, flip):
        if neck:
            ic.line(s(NECK_F), col=HEAD)
        ic.line(s(EAR_F), 1.3, HEAD)
    ic.erase(FACE_F)
    ic.line(FACE_F, col=HEAD, closed=True)


def fan_f(part=50.0, n=5, y0=11.5, drop=42.0, spread=1.0, wave=0.0, waves=2.0):
    """Strands falling left and right from a parting at x = part."""
    st = []
    for sg, edge in ((-1, 29.5), (1, 70.5)):
        for i in range(n):
            v = (i + 0.6) / n
            x1 = part + (edge - part) * (0.25 + 0.75 * v) * spread
            c = resample(curve([(part + sg * 0.8, y0 + 13 * (1 - v)), (part + (x1 - part) * 0.6, y0 + 5 + 12 * (1 - v)), (x1, drop - 16 * (1 - v))]), 60)
            st.append(wavy(c, wave, waves, i) if wave else c)
    return st


def cap_f(ic, off, hairline=HAIRLINE_F, strands=(), bumps=0, amp=1.4, part=None, outer=None, sides=()):
    out = offset(SKULL_F, off) if outer is None else outer
    if bumps:
        out = scallop(resample(out, 260), amp, bumps)
    ic.union(list(sides) + [(np.concatenate([out, curve(hairline)[::-1]]), strands)])
    if part is not None:
        k = int(np.argmin(np.abs(out[len(out) // 5:-len(out) // 5, 0] - part))) + len(out) // 5
        ic.line(np.array([out[k], (part, 26.0)]), 1.7, LINE)
    return out


def curtains_f(y, xo=9.0, xi=33.0, wave=0.0, waves=2.0, n=3, sides=(-1, 1), top=24, flip_in=0.0):
    """Side lengths hanging beside the face to height y (behind the face outline's edge)."""
    parts = []
    for sg in sides:
        m = (lambda c: c) if sg < 0 else flip
        a = resample(curve([(31.5, top), (29 - xo * 0.75, 40), (29 - xo, (40 + y) / 2), (29 - xo + 1.5 + flip_in, y)]), 90)
        b = resample(curve([(36, top + 4), (xi, 40), (xi - 0.5, (40 + y) / 2), (xi - 1.5 + flip_in, y)]), 90)
        if wave:
            a, b = wavy(a, wave, waves, 0.3), wavy(b, wave, waves, 0.3)
        hem = curve([tuple(a[-1]) + (1,), tuple((a[-1] + b[-1]) / 2 + (0, 1.8)), tuple(b[-1]) + (1,)])
        parts.append((m(np.concatenate([a, hem, b[::-1]])), [m(s) for s in between(a, b, n, 0.25, 0.78, wave, waves)]))
    return parts


def back_f(ic, y, w=30.0, wave=0.0):
    """Hair seen behind the neck and shoulders."""
    a = resample(curve([(50 - w * 0.86, 30), (50 - w, 50), (50 - w * 0.97, y)]), 80)
    if wave:
        a = wavy(a, wave, 2.2)
    b = flip(a)
    hem = curve([tuple(a[-1]) + (1,), (50, y + 2.2), tuple(b[-1]) + (1,)])
    ic.hair(np.concatenate([a, hem, b[::-1]]), [], fill=SOFT, edge=HEAD, w=1.1)


# ---------------------------------------------------------------- the icons
ICONS = {}


def icon(*names):
    def deco(f):
        for n in names:
            ICONS[n] = f
        return f
    return deco


@icon("buzz_cut", "base_buzz")
def _(ic):
    head_p(ic)
    dots = []
    inn = curve(HAIRLINE)
    shape = np.concatenate([offset(SKULL_P, 0.9), inn[::-1]])
    r = np.random.default_rng(3)
    for y in np.arange(12, 66, 3.4):
        for x in np.arange(30, 84, 3.4):
            x0, y0 = x + r.uniform(-.8, .8), y + r.uniform(-.8, .8)
            dots.append(np.array([(x0, y0), (x0 + 0.9, y0 + 1.3)]))
    ic.hair(shape, dots, sw=0.9)


@icon("crew_cut", "base_crew")
def _(ic):
    head_p(ic); fade_p(ic, 0)
    top = np.concatenate([offset(SKULL_P[:int(len(SKULL_P) * .62)], (3.4, 4.0, 3.2, 1.6, 0.4)), curve([(80.6, 34), (68, 27), (52, 26), (39, 28.5), (33, 24), (28.6, 21.5)])])
    ic.hair(top, [curve([(x, 27 - abs(x - 55) * .12), (x - 1.8, 19), (x - .6, 9)]) for x in np.arange(34, 80, 5.2)])


@icon("textured_crop", "base_crop")
def _(ic):
    head_p(ic); fade_p(ic, 0)
    out = offset(SKULL_P[:int(len(SKULL_P) * .62)], (2.2, 4.8, 4.6, 2.4, 0.4))
    zig = [(80.6, 34), (70, 28), (58, 27.5), (46, 29), (40, 31.5, 1), (38.4, 27.4, 1), (35, 31, 1), (33.6, 26.8, 1), (29.6, 30, 1), (28.8, 25.6, 1), (25, 27.6, 1), (26.8, 21)]
    ic.hair(np.concatenate([out, curve(zig)]), [curve([(x + 9, 10), (x + 2, 17), (x - 1.5, 27)]) for x in np.arange(31, 74, 6.2)])


@icon("side_part", "base_sidepart")
def _(ic):
    head_f(ic)
    out = offset(SKULL_F, (0.6, 1.0, 2.2, 5.2, 6.8, 6.0, 3.4, 1.0, 0.6))
    hl = [(29, 44), (31, 39), (32.6, 31), (38, 24.5), (50, 27.4), (60, 30.4), (67, 32.6), (68.8, 38), (71, 44)]
    st = [curve([(39, 20 - i * .7), (50 + i, 13 + (4 - i) * 2.6), (62 + i * 1.6, 17.5 + (4 - i) * 2.6), (69, 30 + (4 - i))]) for i in range(5)] + [curve([(37, 14 + i * 3), (33 - i, 20 + i * 4), (30.4, 32 + i * 3)]) for i in range(2)]
    cap_f(ic, 0, hl, st, outer=out, part=38.5)


@icon("slick_back", "base_slickback")
def _(ic):
    head_p(ic)
    cap_p(ic, (1.6, 4.6, 4.8, 3.8, 3.0, 2.0), n=7)


@icon("undercut")
def _(ic):
    head_p(ic); fade_p(ic, 0)
    out = offset(SKULL_P[:int(len(SKULL_P) * .66)], (3.4, 7.2, 6.6, 4.6, 3.0, 0.6))
    low = curve([(81.6, 37), (74, 33), (60, 28.5), (45, 27.4), (36, 26.6), (28.8, 22)])
    ic.hair(np.concatenate([out, low]), between(out, low[::-1], 6, 0.12, 0.86))


def curls(ic, cx, cy, r):
    th = np.linspace(-0.4, 4.9, 40)
    ic._over(ic.stroke(np.c_[cx + np.cos(th) * r, cy + np.sin(th) * r], 0.95, taper=True), STRAND)


@icon("curly_top", "curly_fade")
def _(ic):
    head_p(ic); fade_p(ic, 0)
    out = offset(SKULL_P[:int(len(SKULL_P) * .64)], (3.0, 6.6, 7.0, 5.0, 2.0, 0.4))
    low = curve([(81.4, 36), (72, 32), (60, 30), (46, 31), (37, 31), (27.6, 25)])
    ic.hair(np.concatenate([scallop(resample(out, 240), 1.9, 9), scallop(resample(low, 200), 1.2, 8)]))
    for x, y in ((31, 19), (38, 24), (39, 13.5), (47, 20), (49, 10.5), (55, 25), (58, 15.5), (65, 22), (69, 14.5), (73, 27)):
        curls(ic, x, y, 2.5)


@icon("afro_taper")
def _(ic):
    head_p(ic); fade_p(ic, 0)
    out = offset(SKULL_P[:int(len(SKULL_P) * .66)], (3.0, 8.0, 9.0, 7.0, 2.6, 0.4))
    low = curve([(81.4, 37), (72, 32), (60, 29), (46, 29), (37, 29), (27.6, 24)])
    ic.hair(np.concatenate([scallop(resample(out, 240), 1.1, 22), scallop(resample(low, 200), 0.7, 16)]))
    for x, y in ((31, 17), (37, 23), (38, 11.5), (46, 18), (48, 8.5), (54, 24), (57, 13.5), (64, 20), (68, 12.5), (73, 26)):
        curls(ic, x, y, 1.5)


@icon("medium_flow", "base_layered")
def _(ic):
    head_p(ic, False)
    long_p(ic, 71, front_x=50, back=2.5, wave=0.7, waves=1.6, n=6, tip=-2.5, off=(2.6, 6.0, 6.0, 4.8, 4.2))


@icon("man_bun")
def _(ic):
    bun(ic, (80, 19), 8.0); head_p(ic); gathered_p(ic, (75.5, 23))


@icon("bob_bangs")
def _(ic):
    head_f(ic)
    sides = curtains_f(66, xo=7.5, xi=35.5, n=3, flip_in=2.4)
    cap_f(ic, (5.2, 4.4, 4.2, 4.6, 4.8, 4.6, 4.2, 4.4, 5.2), sides=sides, hairline=[(29, 44), (33.5, 38), (35.5, 38.6), (50, 39.8), (64.5, 38.6), (66.5, 38), (71, 44)],
          strands=[curve([(50 + (x - 50) * .25, 11), (50 + (x - 50) * .8, 20), (x, 40)]) for x in np.arange(35.5, 66, 4.8)] + fan_f(50, 2, 10, 44, 1.02)[1::2])


@icon("ponytail_low", "top_lowpony")
def _(ic):
    draw_tail(ic, (75, 60), (84, 74), (79, 95), 8.5); head_p(ic); gathered_p(ic, (76, 58))


@icon("ponytail_high", "top_highpony")
def _(ic):
    draw_tail(ic, (76, 20), (90, 38), (85.5, 72), 9.5, 4); head_p(ic); gathered_p(ic, (76, 21))


@icon("top_pony")
def _(ic):
    draw_tail(ic, (80.5, 38), (90, 55), (85, 84), 9, 4); head_p(ic); gathered_p(ic, (81, 38))


@icon("wavy_shoulder")
def _(ic):
    back_f(ic, 74, 27, 1.0); head_f(ic)
    sides = curtains_f(77, xo=8.5, xi=34, wave=1.35, waves=2.1)
    cap_f(ic, (5.4, 4.6, 5.0, 5.6, 5.0, 5.6, 5.0, 4.6, 5.4), sides=sides, hairline=[(29, 44), (33, 38), (37, 31), (50, 20), (63, 31), (67, 38), (71, 44)], strands=fan_f(50, 4, 9, 44, 1.0, 0.5), part=50)


@icon("long_curly")
def _(ic):
    head_f(ic)
    sides = []
    for sg in (0, 1):
        m = flip if sg else (lambda c: c)
        a = scallop(resample(curve([(33, 20), (20, 36), (15.5, 60), (19, 88)]), 220)[::-1], 2.2, 8)[::-1]
        b = scallop(resample(curve([(38, 26), (33.5, 40), (35, 62), (33, 88)]), 220), 1.2, 8)
        sides.append((m(np.concatenate([a, curve([tuple(a[-1]) + (1,), (26, 91.5), tuple(b[-1]) + (1,)]), b[::-1]])),
                [m(wavy(resample(curve([(x + 4, 34), (x, 60), (x + 1, 88)]), 90), 1.7, 5.5, x)) for x in (20.5, 25.5, 30)]))
    cap_f(ic, (6, 6, 6.4, 6.4, 5.4, 6.4, 6.4, 6, 6), [(29, 44), (33, 38), (37, 31), (50, 21), (63, 31), (67, 38), (71, 44)], fan_f(50, 4, 8.5, 44, 1.0, 1.3, 3), bumps=9, amp=1.6, part=50, sides=sides)


@icon("long_straight_layered", "base_centrelong")
def _(ic):
    back_f(ic, 90, 26); head_f(ic)
    sides = curtains_f(93, xo=7, xi=35, n=4)
    cap_f(ic, (5.2, 4.2, 4.0, 3.8, 3.2, 3.8, 4.0, 4.2, 5.2), sides=sides, hairline=[(29, 44), (34, 38), (38, 31), (50, 19), (62, 31), (66, 38), (71, 44)], strands=fan_f(50, 5, 10, 46), part=50)


@icon("half_up_waves")
def _(ic):
    head_p(ic, False)
    long_p(ic, 88, front_x=52, back=4, wave=1.3, waves=2.6, n=6, off=(1.0, 2.6, 2.8, 2.6, 3.0))
    draw_tail(ic, (77.5, 27), (85.5, 42), (83, 66), 7, 2, 0.6)


@icon("chignon_bun", "top_lowbun")
def _(ic):
    bun(ic, (81.5, 57.5), 9.4); head_p(ic); gathered_p(ic, (76, 56))


@icon("french_braid", "top_frenchbraid")
def _(ic):
    head_p(ic)
    cap_p(ic, (1.2, 2.2, 2.4, 2.0, 1.4), strands=[curve([(x0, y0), ((x0 + x1) / 2 + 2, (y0 + y1) / 2 - 2), (x1, y1)]) for x0, y0, x1, y1 in
          ((31, 21.5, 50, 12), (37, 26, 60, 12), (41, 33, 70, 16), (47, 40, 77, 23), (56, 40, 81, 33), (63, 45, 81, 44), (66, 56, 78, 53))])
    braid(ic, [(45, 11), (60, 10), (74, 18), (82.5, 33), (81, 49), (76, 62), (78, 76), (81, 88)], 8.6, 5, 11)


def twin(ic, f, back=False):
    head_f(ic)
    for m in (lambda c: c, flip):
        f(m)
    st = []
    for m in (lambda c: c, flip):
        st += [m(curve([(49, 12 + i * 4), (38 - i * .4, 17 + i * 4.4), (29.4, 36 + i * 2.6)])) for i in range(4)]
    cap_f(ic, (1.2, 1.8, 2.4, 2.6, 2.0, 2.6, 2.4, 1.8, 1.2), HAIRLINE_F, st, part=50)


class Mirror:
    """Draws through a left/right mirror so one side's code makes both."""
    def __init__(self, ic, m): self.ic, self.m = ic, m
    def hair(self, s, st=(), **k): self.ic.hair(self.m(s), [self.m(c) for c in st], **k)
    def line(self, c, *a, **k): self.ic.line(self.m(c), *a, **k)


@icon("double_dutch_braids", "top_dutchbraids")
def _(ic):
    twin(ic, lambda m: braid(Mirror(ic, m), [(27, 50), (23, 62), (22.5, 78), (24, 90)], 8, 5, 8))
    for m in (lambda c: c, flip):
        braid2 = Mirror(ic, m)
        c = resample(curve([(41, 25), (38.5, 15), (31, 21), (27.4, 34), (27.4, 48)]), 90)
        for i in range(7, -1, -1):
            j = int(8 + i * 10.5); th = np.linspace(0, 2 * math.pi, 30, endpoint=False)
            t = c[min(j + 1, 89)] - c[j - 1]; a = math.atan2(t[1], t[0]) + (0.55 if i % 2 else -0.55)
            e = np.c_[np.cos(th) * 3.9, np.sin(th) * 2.3]
            braid2.hair(e @ np.array([[math.cos(a), math.sin(a)], [-math.sin(a), math.cos(a)]]) + c[j], w=1.0)


@icon("top_twobraids")
def _(ic):
    twin(ic, lambda m: braid(Mirror(ic, m), [(27.5, 47), (22.5, 60), (22, 76), (24, 90)], 8.5, 5, 8))


@icon("twin_pigtails", "top_pigtails")
def _(ic):
    twin(ic, lambda m: draw_tail(Mirror(ic, m), (26.6, 42), (14.5, 56), (20, 84), 10, 3))


@icon("top_spacebuns")
def _(ic):
    twin(ic, lambda m: bun(Mirror(ic, m), (28, 16), 8.4))


@icon("top_lowbuns")
def _(ic):
    twin(ic, lambda m: bun(Mirror(ic, m), (23.5, 57), 7.4))


@icon("pixie_short")
def _(ic):
    head_p(ic)
    hl = [(26.6, 32), (30, 34.5), (37, 32), (41.5, 38), (46, 43), (46.6, 53, 1), (50.4, 50, 1), (52, 43.6), (56.8, 40), (62.4, 42.6), (64, 51), (66.6, 62), (71.4, 67)]
    out = offset(SKULL_P, (2.4, 5.0, 5.4, 4.6, 3.4, 1.0))
    st = [curve([(63, 12), (52 - i * 1.5, 13 + i * 3.4), (39 - i, 20 + i * 4), (30 + i * 3.4, 32 + i * 2.6)]) for i in range(4)] + [curve([(64, 12), (71 - i * 3, 22 + i * 2), (77 - i * 4.4, 40), (73 - i * 2.8, 60 - i * 5)]) for i in range(3)]
    cap_p(ic, 0, hairline=hl, outer=out, strands=st)


@icon("short_afro")
def _(ic):
    head_f(ic)
    out = offset(SKULL_F, (6, 10, 12.5, 12, 11, 12, 12.5, 10, 6)); out[:, 1] = np.maximum(out[:, 1], 2.5)
    cap_f(ic, 0, [(29, 47), (31.4, 41), (32.6, 34), (38, 29), (50, 27.4), (62, 29), (67.4, 34), (68.6, 41), (71, 47)], outer=out, bumps=19, amp=1.3)
    for x, y in ((23, 38), (24, 29), (28.5, 21), (32, 28), (35, 14), (40, 22), (45, 10), (50, 18.5), (56, 10.5), (60, 21.5), (65.5, 14), (68, 27), (72, 21), (76, 30), (77, 38.5)):
        curls(ic, x, y, 2.0)


# ---- base parts
@icon("base_spiky")
def _(ic):
    head_p(ic); fade_p(ic, 0)
    k = resample(SKULL_P[:int(len(SKULL_P) * .62)], 17); n = normals(k)
    z = [tuple(k[i] + n[i] * (1.0 if i % 2 == 0 else (10.2 - abs(i - 6) * .55)) + ((-1.4, 0) if i % 2 else (0, 0))) + (1,) for i in range(17)]
    ic.hair(np.concatenate([curve(z), curve([(80.4, 34), (68, 28), (52, 27.4), (39, 29), (29.4, 22)])]),
            [np.array([k[i] - n[i] * 8, k[i] + n[i] * 5]) for i in range(1, 16, 2)])


@icon("base_bob")
def _(ic):
    head_f(ic)
    sides = curtains_f(68, xo=8, xi=34, n=3, flip_in=2.0)
    cap_f(ic, (5.6, 4.6, 4.6, 5, 5, 5, 4.6, 4.6, 5.6), sides=sides, hairline=[(29, 44), (33.6, 38), (37, 29), (50, 25), (63, 29), (66.4, 38), (71, 44)], strands=fan_f(50, 4, 9, 45))


def swept_long(y, wave=0.0):
    def f(ic):
        if y > 80: back_f(ic, y - 3, 26, wave)
        head_f(ic)
        sides = curtains_f(y, xo=7, xi=34, n=4, wave=wave)
        st = [curve([(38.5, 22 - i * 2.6), (52, 15.5 + (3 - i) * 1.9 - i), (64, 22 + (3 - i) * 2.4 - i * 1.6), (72 + i * .7, 42)]) for i in range(4)] + [curve([(37, 12 + i * 3), (31 - i, 20 + i * 4), (26, 42)]) for i in range(3)]
        cap_f(ic, (5, 4.2, 4, 4.4, 5, 5.6, 5, 4.4, 5), sides=sides, hairline=[(29, 44), (33.4, 36), (38.6, 22.5), (52, 27), (62, 32.6), (66.4, 39), (71, 44)], strands=st, part=38.5)
    return f


ICONS["base_sidemedium"] = swept_long(70)
ICONS["base_sweptlong"] = swept_long(93, 0.8)


@icon("base_backlong")
def _(ic):
    head_p(ic)
    long_p(ic, 91, cover_ear=False, back=3.5, off=(1.8, 4.0, 4.2, 4.0, 4.0), n=6)


# ---- bangs: hair kept quiet behind, the fringe shaded
def quiet_f(ic):
    head_f(ic)
    out = offset(SKULL_F, (2, 3, 4, 4.4, 4.2, 4.4, 4, 3, 2))
    inn = curve(HAIRLINE_F)
    ic.line(np.concatenate([out, inn[::-1]]), 1.2, HEAD, True)


def fringe(ic, low, strands, top=((33, 24), (40, 17.5), (50, 15.5), (60, 17.5), (67, 24))):
    ic.hair(np.concatenate([curve([q + (1,) if i in (0, len(top) - 1) else q for i, q in enumerate(top)]), curve(low)]), strands)


def falls(x0, x1, y, step=4.2, sweep=0.0, y0=17):
    return [curve([(50 + (x - 50) * .62 - sweep * 10, y0 + abs(x - 50) * .12), (50 + (x - 50) * .9 - sweep * 4, (y0 + y) / 2), (x, y + 2)]) for x in np.arange(x0, x1 + .1, step)]


@icon("bangs_none")
def _(ic):
    quiet_f(ic)


def side_bangs(ic, right_edge=True):
    m = (lambda c: c) if right_edge else flip
    quiet_f(ic)
    shape = np.concatenate([curve([(38, 18), (48, 14.5), (60, 16.5), (69, 25), (72, 40, 1)]), curve([(72, 40, 1), (64, 38.5), (54, 33), (44, 27), (38, 18)])])
    ic.hair(m(shape), [m(curve([(41 + i * 2, 19 - i * .6), (52 + i * 2.4, 23 - i * 1.7), (63 + i * 1.6, 31 - i * 2), (71, 39.5)])) for i in range(4)])


ICONS["bangs_sidel"] = lambda ic: side_bangs(ic, True)     # the character's left is the viewer's right
ICONS["bangs_sider"] = lambda ic: side_bangs(ic, False)


@icon("bangs_long")
def _(ic):
    quiet_f(ic)
    for m in (lambda c: c, flip):
        shape = np.concatenate([curve([(50, 14.5, 1), (39, 17), (31, 28), (27.6, 42), (29, 57, 1)]), curve([(29, 57, 1), (33.4, 46), (38, 33), (50, 18.5, 1)])])
        ic.hair(m(shape), [m(curve([(48 - i, 16 + i * .6), (39.5 - i * 1.5, 23 + i * .3), (33.6 - i * 1.4, 37), (29.8, 54)])) for i in range(3)])


@icon("bangs_baby")
def _(ic):
    quiet_f(ic); fringe(ic, [(67, 25, 1), (64, 27.6, 1), (50, 28.6), (36, 27.6, 1), (33, 24, 1)], falls(37, 63, 28, 3.8))


@icon("bangs_full")
def _(ic):
    quiet_f(ic); fringe(ic, [(67.4, 27, 1), (67.6, 38, 1), (50, 40), (32.4, 38, 1), (33, 24, 1)], falls(35, 65, 39, 4.0))


@icon("bangs_air")
def _(ic):
    quiet_f(ic)
    for x in np.arange(36, 66, 4.6):
        t = 50 + (x - 50) * .72
        ic.hair(np.concatenate([curve([(t - 1.7, 16.6 + abs(x - 50) * .13, 1), (x - 2, 27), (x + .4, 38.4, 1)]), curve([(x + .4, 38.4, 1), (x + 1.2, 27), (t + 1.7, 16.6 + abs(x - 50) * .13, 1)])]), w=1.0)


@icon("bangs_wispy")
def _(ic):
    quiet_f(ic)
    xs = np.linspace(67, 33, 13)
    low = [(x, (31 + (i % 4)) if i % 2 else 25.6, 1) for i, x in enumerate(xs)]
    fringe(ic, low, falls(37, 63, 29, 5.2))


# ---- rear: quiet top, the back shaded
def rear(y=None, kind="short"):
    def f(ic):
        head_p(ic, ear=True)
        out = offset(SKULL_P, (1.8, 4.0, 4.2, 3.4, 2.6, 1.0))
        if kind == "fade":
            fade_p(ic, 0)
            top = np.concatenate([offset(SKULL_P[:int(len(SKULL_P) * .60)], (2.2, 5, 5, 3, .4)), curve([(80, 32), (68, 28), (50, 27), (37, 27), (28.8, 22)])])
            ic.hair(top, between(top[:100], curve([(33, 25), (55, 25), (76, 29)]), 4))
            return
        ic.line(np.concatenate([out, curve(HAIRLINE)[::-1]]), 1.2, HEAD, True)
        s = int(len(SKULL_P) * .50)
        o = offset(SKULL_P[s:], (3.4, 3.2, 2.6, 1.0) if kind == "taper" else (3.4, 3.6, 3.4, 3.2))
        inn = [(62, 41.6), (63.6, 51), (66, 59)]
        if kind == "taper":
            shape = np.concatenate([o, curve([(71.4, 64, 1), (66, 59), (63.6, 51), (61.6, 41), (64, 28), tuple(o[0]) + (1,)])])
            ic.hair(shape, between(o, curve([(64, 26), (64, 42), (69, 61)]), 4))
            return
        a = np.concatenate([o[:int(len(o) * (.62 if y > 70 else .85))], ])
        e = a[-1]
        a = np.concatenate([a[:-1], resample(curve([tuple(e), (e[0] + (1.4 if y > 74 else -.6), (e[1] + y) / 2), (e[0] - (0 if y > 74 else 3), y)]), 40)])
        inn = curve([tuple(a[-1]) + (1,), ((a[-1][0] + 62) / 2, y + 1.8), (61.5 if y > 70 else 66.4, y - .4, 1), (62.4, min(62, (y + 48) / 2)), (62.8, 46), (62, 38), (65, 26), tuple(o[0]) + (1,)])
        ic.hair(np.concatenate([a, inn]), between(a, curve([(66, 24), (64, 40), (64, (y + 40) / 2), (63.4, y)]), 5, .16, .84))
    return f


for k_, a_ in (("rear_fade", (None, "fade")), ("rear_taper", (None, "taper")), ("rear_short", (66,)), ("rear_collar", (74,)), ("rear_shoulder", (83,)), ("rear_long", (91,)), ("rear_verylong", (97,))):
    ICONS[k_] = rear(*a_)


# ---- top
@icon("top_loose")
def _(ic):
    head_p(ic, False); long_p(ic, 86, front_x=50, back=4, n=6)


def side_tail(m):
    def f(ic):
        head_f(ic)
        d = Mirror(ic, m)
        draw_tail(d, (28, 56), (20, 70), (25, 92), 10, 3)
        cap_f(ic, (1.2, 2, 3, 3.4, 3.4, 3.4, 3, 2, 1.2), HAIRLINE_F, [m(curve([(68 - i * 5.5, 27 - i * 1.6), (56 - i * 4, 18 + i), (40 - i * 2, 19 + i * 2), (29.4, 40)])) for i in range(5)])
    return f


ICONS["top_sidetailr"] = side_tail(lambda c: c)
ICONS["top_sidetaill"] = side_tail(flip)


@icon("top_halfbun")
def _(ic):
    bun(ic, (76, 13.5), 7.2); head_p(ic, False)
    long_p(ic, 84, front_x=51, back=3.5, n=6, off=(1, 2.4, 2.4, 2.4, 3))


@icon("top_topknot")
def _(ic):
    bun(ic, (61.5, 6.8), 6.0); head_p(ic); gathered_p(ic, (61, 12))


@icon("top_highbun")
def _(ic):
    bun(ic, (80, 17), 10.0); head_p(ic); gathered_p(ic, (74, 21))


@icon("top_braid")
def _(ic):
    braid(ic, [(79, 48), (84, 60), (83, 76), (82, 90)], 9, 5, 8); head_p(ic); gathered_p(ic, (79, 48))


# ---------------------------------------------------------------- facial hair: the lower face
JAW = curve([(23, 22), (24, 38), (28, 54), (37, 69), (50, 76), (63, 69), (72, 54), (76, 38), (77, 22)])


def face_low(ic, nose=True):
    ic.line(JAW, 1.6, HEAD)
    ic.line(curve([(45, 38.5), (43.8, 41), (46.4, 42.6), (50, 43.8), (53.6, 42.6), (56.2, 41), (55, 38.5)]), 1.2, HEAD)
    ic.line(curve([(41, 53.6), (46, 52), (50, 52.8), (54, 52), (59, 53.6)]), 1.2, HEAD)
    ic.line(curve([(45, 58.2), (50, 59.2), (55, 58.2)]), 1.0, HEAD)


MOUST = curve([(50, 46.6), (55, 45.6), (60, 48), (64.6, 53, 1), (59, 52.6), (54.6, 50.6), (50, 51.2), (45.4, 50.6), (41, 52.6), (35.4, 53, 1), (40, 48), (45, 45.6)], True)
MOUST_ST = [curve([(50 + s * 1.5, 47.6 + i * 1.2), (50 + s * 6, 47.4 + i * 1.2), (50 + s * 12.5, 51.8)]) for s in (-1, 1) for i in range(2)]


def full_beard(ic, drop=0.0, strands=True, fill=FILL, edge=LINE, dots=False, neck=False):
    y = 76 + drop
    out = [(23.4, 25, 1), (24, 38), (28 - drop * .12, 54), (36 - drop * .14, 69 + drop * .5), (43, y - 1.6 + drop * .1), (50, y + .8)]
    out += [(100 - q[0],) + q[1:] for q in out[-2::-1]]
    inn = [(73, 25, 1), (72.4, 36), (68, 46), (62.6, 48.4), (57, 45.8), (50, 46.8), (43, 45.8), (37.4, 48.4), (32, 46), (27.6, 36), (27, 25, 1)]
    shape = np.concatenate([curve(out), curve(inn)])
    st = []
    if dots:
        r = np.random.default_rng(5)
        st = [np.array([(x, y_), (x + .5, y_ + 1.2)]) for y_ in np.arange(26, 80, 3) for x in np.arange(23, 78, 3) + r.uniform(-.9, .9, 19)[:len(np.arange(23, 78, 3))]]
    elif strands:
        for s in (-1, 1):
            st += [curve([(50 + s * (24.6 - i * 1.0), 32 + i * 6), (50 + s * (20.4 - i * 2.4), 50 + i * 4.2), (50 + s * (10.5 - i * 2.8), 68 + drop * .7 + i * 1.6)]) for i in range(4)]
        st += [curve([(50 + s * 1.8, 64), (50 + s * 1.4, y - 4)]) for s in (-1, 1)] + MOUST_ST
    ic.hair(shape, st, fill=fill, edge=edge)
    lips = curve([(39.6, 53.8), (45, 51.6), (50, 52.4), (55, 51.6), (60.4, 53.8), (55, 58.6), (50, 59.6), (45, 58.6)], True)
    ic.hair(lips, [curve([(40.5, 54.2), (50, 55), (59.5, 54.2)])], fill=(38, 43, 50), edge=edge or HEAD, w=1.1, strand=LINE)


ICONS["beard_clean"] = lambda ic: face_low(ic)
ICONS["beard_light_stubble"] = lambda ic: (face_low(ic), full_beard(ic, 0, fill=(56, 63, 71), edge=None, dots=True), ic.line(JAW, 1.6, HEAD))
ICONS["beard_heavy_stubble"] = lambda ic: (face_low(ic), full_beard(ic, 0, fill=SOFT, edge=HEAD, dots=True))
ICONS["beard_short_beard"] = lambda ic: (face_low(ic), full_beard(ic, 2))
ICONS["beard_full_beard"] = lambda ic: (face_low(ic), full_beard(ic, 15))
ICONS["beard_photo"] = lambda ic: (face_low(ic), full_beard(ic, 0), [ic.line(np.array([(50 + s * 42, y + t * 9), (50 + s * 42, y), (50 + s * 33, y)], float), 1.8)
                                                                      for s in (-1, 1) for y, t in ((18, 1), (90, -1))])
ICONS["beard_moustache"] = lambda ic: (face_low(ic), ic.hair(MOUST, MOUST_ST))


@icon("beard_goatee")
def _(ic):
    face_low(ic)
    ic.hair(curve([(42, 62.4), (46, 61.6), (50, 63), (54, 61.6), (58, 62.4), (60.4, 69), (56, 79), (50, 84), (44, 79), (39.6, 69)], True),
            [curve([(50 + s * (6.4 - i * 2.6), 64.5), (50 + s * (6 - i * 2.4), 72), (50 + s * (2.4 - i), 80)]) for s in (-1, 1) for i in range(2)])
    ic.hair(MOUST, MOUST_ST)


@icon("beard_circle_beard")
def _(ic):
    face_low(ic)
    out = curve([(50, 45.8), (58, 46.2), (64, 51.6), (65, 60), (61.4, 71), (50, 77.6), (38.6, 71), (35, 60), (36, 51.6), (42, 46.2)], True)
    ic.hair(out, [curve([(50 + s * 12.4, 53), (50 + s * 11.8, 62), (50 + s * 4, 73)]) for s in (-1, 1)] + [curve([(50 + s * 8.4, 63), (50 + s * 6, 68), (50 + s * 1.5, 71.5)]) for s in (-1, 1)] + MOUST_ST)
    ic.hair(curve([(39.6, 54), (45, 51.6), (50, 52.4), (55, 51.6), (60.4, 54), (56, 60.4), (50, 62), (44, 60.4)], True), [curve([(40.5, 54.2), (50, 55), (59.5, 54.2)])], fill=(38, 43, 50), w=1.1, strand=LINE)


@icon("beard_chin_strap")
def _(ic):
    face_low(ic)
    o = resample(JAW, 120)[6:-6]; i_ = o + np.c_[np.zeros(len(o)), np.zeros(len(o))] + normals(o) * 5.0
    ic.hair(np.concatenate([o, i_[::-1]]), between(o, i_, 1, .5, .5))


@icon("beard_boxed_beard")
def _(ic):
    face_low(ic)
    full_beard(ic, 1, edge=(255, 255, 255))


@icon("beard_faded_beard")
def _(ic):
    face_low(ic)
    full_beard(ic, 0, fill=(56, 63, 71), edge=None, dots=True)
    ic.line(JAW, 1.6, HEAD)
    ic.hair(curve([(33, 52, 1), (41, 47), (50, 46.6), (59, 47), (67, 52, 1), (66, 68), (58, 82), (50, 86), (42, 82), (34, 68)], True),
            [curve([(50 + s * (14 - i * 5), 60), (50 + s * (12 - i * 4.6), 70), (50 + s * (6 - i * 2.4), 80)]) for s in (-1, 1) for i in range(3)])
    ic.hair(curve([(39.6, 53.8), (45, 51.6), (50, 52.4), (55, 51.6), (60.4, 53.8), (55, 58.6), (50, 59.6), (45, 58.6)], True), [], fill=(38, 43, 50), w=1.1)


@icon("beard_ducktail")
def _(ic):
    face_low(ic)
    ic.hair(curve([(32, 62, 1), (38, 64), (50, 66), (62, 64), (68, 62, 1), (62, 80), (50, 97, 1), (38, 80)], True),
            [curve([(50 + s * (12 - i * 5), 70), (50 + s * (8 - i * 3.4), 82), (50 + s * 1.2, 93 - i * 2)]) for s in (-1, 1) for i in range(3)])
    full_beard(ic, 1)


@icon("beard_long_beard")
def _(ic):
    face_low(ic)
    ic.hair(curve([(25, 46, 1), (30, 66), (35, 88), (50, 97), (65, 88), (70, 66), (75, 46, 1)], True),
            [curve([(50 + s * (20 - i * 5), 60), (50 + s * (17 - i * 4.6), 76), (50 + s * (9 - i * 2.6), 92)]) for s in (-1, 1) for i in range(4)])
    full_beard(ic, 6)


@icon("beard_mutton_chops")
def _(ic):
    face_low(ic)
    for m in (lambda c: c, flip):
        s = np.concatenate([curve([(23.2, 25, 1), (24, 38), (28, 54), (35.4, 67, 1)]), curve([(35.4, 67, 1), (39.6, 60), (38.4, 51), (33, 45), (28.8, 36), (28.4, 25, 1)])])
        ic.hair(m(s), [m(curve([(25.4 + i * 1.6, 32 + i * 4), (28.6 + i * 2, 46 + i * 2), (34 + i * 1.4, 61 - i * 2)])) for i in range(3)])


# ---------------------------------------------------------------- eyebrows
def brow(th, arch, tilt=0.0, n=17, soft=False):
    """th = thickness, arch = height of the peak; hairs lean outwards from the body of the brow."""
    def f(ic):
        up = curve([(12, 57 - tilt), (30, 47 - arch * .7), (56, 41 - arch), (72, 43 - arch * .6), (90, 55 + tilt)])
        c = resample(up, 100); u = np.linspace(0, 1, 100)
        w = th * np.interp(u, [0, .12, .55, 1], [.62, 1, .82, .06])
        lo = c + np.c_[np.zeros(100), w]
        st = []
        for i in range(n):
            k = 4 + int(i * 88 / n); j = min(99, k + 8)
            st.append(np.array([lo[k] - (0, w[k] * .1), c[j] + (0, w[j] * .16)]))
        ic.hair(np.concatenate([curve([tuple(lo[0]), (10.6, lo[0][1] - w[0] * .5), tuple(c[0])]), c, lo[::-1]]), st, w=1.5 if not soft else 1.0, edge=LINE if not soft else HEAD, sw=1.1)
    return f


# ---------------------------------------------------------------- texture, parting, direction, gather kinds
def locks(amp, waves, curl=False):
    def f(ic):
        for x in (27, 50, 73):
            c = resample(curve([(x, 10), (x, 90)]), 200)
            if curl:
                u = np.linspace(0, 1, 200); ph = 2 * math.pi * waves * u
                c = c + np.c_[np.sin(ph) * amp, np.cos(ph) * amp * .9]
            else:
                c = wavy(c, amp, waves, 0, .01)
            ic.line(c, 5.6, FILL); ic.line(c + (1.0, 0), 1.6, LINE)
    return f


ICONS.update(curl_1=locks(0, 1), curl_2=locks(4.6, 1.6), curl_3=locks(5.0, 4.0, True), curl_4=locks(4.6, 7.5, True))
TOP_HEAD = curve([(50, 14), (67, 20), (76, 38), (77, 58), (68, 80), (50, 88), (32, 80), (23, 58), (24, 38), (33, 20)], True)


def top_view(part):
    def f(ic):
        ic.line(curve([(45, 14.6), (50, 7), (55, 14.6)]), 1.5, HEAD)
        for m in (lambda c: c, flip):
            ic.line(m(curve([(76.6, 46), (81.6, 47), (81, 57), (77, 58)])), 1.3, HEAD)
        st = []
        px = {None: 50, "c": 50, "s": 36}[part]
        for y in np.arange(22, 60, 8.5):
            for sg in (-1, 1):
                e = 25 if sg < 0 else 75
                st.append(curve([(px, y), (px + (e - px) * .55, y + 4), (px + (e - px) * .98, y + 17)]) if part else curve([(50 + sg * (y - 20) * .12, 66 - (y - 22) * .3), (50 + sg * (y - 8) * .32, 50 - (y - 22) * .2), (50 + sg * (y - 12) * .52, 18 + (y - 22) * 1.1)]))
        ic.hair(TOP_HEAD, st)
        if part:
            ic.line(np.array([(px, 19.5 if part == "s" else 14.5), (px, 60)], float), 2.2)
    return f


ICONS.update(part_none=top_view(None), part_centre=top_view("c"), part_side=top_view("s"))
ICONS["flow_fall"] = lambda ic: (head_p(ic, False), long_p(ic, 66, front_x=50, back=1, tip=2, n=6))
ICONS["flow_back"] = ICONS["slick_back"]
ICONS["flow_radial"] = ICONS["base_spiky"]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", default=OUT)
    ap.add_argument("--sheet", help="also write a contact sheet here")
    ap.add_argument("--only", help="comma separated name prefixes")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    tiles = []
    for name, fn in ICONS.items():
        if a.only and not name.startswith(tuple(a.only.split(","))):
            continue
        ic = Icon(); fn(ic)
        im = ic.save(os.path.join(a.out, name + ".png")).astype(np.float32)
        al = im[..., 3:] / 255
        t = np.full((SIZE + 18, SIZE + 6, 3), (36, 30, 26), np.uint8)
        t[:SIZE, 3:-3] = im[..., :3] * al + np.array((32, 27, 24)) * (1 - al)
        cv2.putText(t, name, (3, SIZE + 12), cv2.FONT_HERSHEY_SIMPLEX, 0.36, (220, 220, 220), 1, cv2.LINE_AA)
        tiles.append(t)
    print(len(tiles), "icons ->", a.out)
    if a.sheet:
        c = 11
        while len(tiles) % c:
            tiles.append(np.zeros_like(tiles[0]))
        cv2.imwrite(a.sheet, np.vstack([np.hstack(tiles[i:i + c]) for i in range(0, len(tiles), c)]))


for i_, b_ in enumerate(((13, 2), (11, 9), (13, -7), (18, 3), (10, 3))):
    ICONS[f"brow_{i_}"] = brow(*b_)

if __name__ == "__main__":
    main()
