"""The person's own hair, measured on the photographs, as a map over the scalp that the groom generator follows.

Every photo with a known camera sees a part of the hair. For each direction from the head centre this module measures
  hairline   signed distance inside the hair-bearing skin (parsed hair against parsed skin on the scalp surface): receding
             corners, a bald crown, sideburns
  height     how far the outer hair surface stands off the scalp, from the hair outlines against the background
  flow       combing direction, from the strand orientation in the photo carried onto the head surface
  length     relative to the style's own length field; short hair only (longer hair hides its roots)
  density    how much skin shows between the hairs (clipped sides, thinning hair); short hair only. 0 = no hair comes here:
             below the hem of loose hair the side and back photos see the neck
  colour     relative to the style's pigment: grey temples, sun-bleached lengths
each with a confidence. What no photo shows stays with the parametric style (hair_analysis.hair_init), so one photo gives a
partial map. Fringe, bun and sideburn findings become ordinary style fields. The map is stored as text inside the
style (core/include/fbhair/PhotoHair.hpp holds the same layout) and stays editable: the sliders scale and shift it."""
from __future__ import annotations

import base64
import os

import cv2
import numpy as np

from photo_stereo import raster, vertex_normals

MODE = os.environ.get("CC_PHOTO_HAIR", "on").strip().lower()       # on | off
AZ, EL, STEP = 90, 46, 4.0
FINE = 3                              # sub-cells per map cell while measuring
HAIR, SKIN, EARS, NECK = 17, 1, (7, 8), 14
FACE = (1, 2, 3, 4, 5, 10, 11, 12, 13)
MAX_H = 0.100


HAIRLINE_MM = -4.0      # the roots start this much below the seen edge


def smoothstep(a, b, x):
    t = np.clip((np.asarray(x, np.float64) - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


# ---------------------------------------------------------------- the head as a function of direction
class Head:
    """scalp surface of the FLAME head sampled along directions from the centre; ears left out"""

    def __init__(self, V, F, ear_ids, centre):
        self.V, self.F, self.C = np.asarray(V, np.float64), np.asarray(F, np.int64), np.asarray(centre, np.float64)
        self.N = vertex_normals(self.V, self.F)
        self.ears = [np.array([i for i in ear_ids if (self.V[i, 0] > self.C[0]) == s]) for s in (True, False)]       # +x, -x
        naz, nel = AZ * FINE, (EL - 1) * FINE + 1
        self.az = np.arange(naz) * STEP / FINE - 180.0
        self.el = np.arange(nel) * STEP / FINE - 90.0
        A, E = np.meshgrid(np.radians(self.az), np.radians(self.el))
        self.D = np.stack([np.sin(A) * np.cos(E), np.sin(E), np.cos(A) * np.cos(E)], -1)
        self.shape = self.D.shape[:2]
        ear = np.zeros(len(self.V), bool)
        ear[np.asarray(ear_ids, int)] = True
        r = self._radius(self.F[~ear[self.F].any(1)])
        ok = np.isfinite(r)
        r = fill(np.where(ok, r, 0), ok.astype(float), 200)
        self.P = self.C + self.D * r[..., None]
        du, dv = np.roll(self.P, -1, 1) - np.roll(self.P, 1, 1), np.gradient(self.P, axis=0)
        n = np.cross(dv, du)
        n[0], n[-1] = -np.eye(3)[1], np.eye(3)[1]
        n /= np.linalg.norm(n, axis=2, keepdims=True) + 1e-12
        n *= np.sign((n * self.D).sum(2, keepdims=True))
        self.n = smooth(n, 2.0)
        self.n /= np.linalg.norm(self.n, axis=2, keepdims=True)
        self.az2, self.el2 = np.meshgrid(self.az, self.el)
        self.anat = self._hairline()
        ce = np.cos(np.radians(self.el2))[..., None]
        self.east = np.stack([np.cos(np.radians(self.az2)), 0 * self.az2, -np.sin(np.radians(self.az2))], -1)
        self.north = np.cross(self.D, self.east)
        self.area = np.maximum(ce[..., 0], 0.02)

    def _radius(self, F):
        """distance to the outermost surface along each direction: triangles drawn in the direction map"""
        X = self.V - self.C
        d = X / np.linalg.norm(X, axis=1, keepdims=True)
        az, el = np.degrees(np.arctan2(d[:, 0], d[:, 2])), np.degrees(np.arcsin(np.clip(d[:, 1], -1, 1)))
        out = np.full(self.shape, -np.inf)
        a, e1, e2 = X[F[:, 0]], X[F[:, 1]] - X[F[:, 0]], X[F[:, 2]] - X[F[:, 0]]
        naz, nel = self.shape[1], self.shape[0]
        k = FINE / STEP
        for t in range(len(F)):
            aa = az[F[t]]
            if aa.max() - aa.min() > 180:
                aa = np.where(aa < 0, aa + 360, aa)
            x0, x1 = int(np.floor((aa.min() + 180) * k)), int(np.ceil((aa.max() + 180) * k))
            y0, y1 = max(0, int(np.floor((el[F[t]].min() + 90) * k)) - 1), min(nel - 1, int(np.ceil((el[F[t]].max() + 90) * k)) + 1)
            if el[F[t]].max() > 80 or el[F[t]].min() < -80:
                x0, x1 = 0, naz - 1
            xs = np.arange(x0, x1 + 1) % naz
            q = self.D[y0:y1 + 1][:, xs].reshape(-1, 3)
            h = np.cross(q, e2[t])
            det = h @ e1[t]
            with np.errstate(divide="ignore", invalid="ignore"):
                s = -a[t]
                u = (h @ s) / det
                w = np.cross(s, e1[t])
                v = (q @ w) / det
                r = (w @ e2[t]) / det
            hit = (u >= -1e-6) & (v >= -1e-6) & (u + v <= 1 + 1e-6) & (r > 0) & np.isfinite(r)
            if hit.any():
                yy, xx = np.repeat(np.arange(y0, y1 + 1), len(xs)), np.tile(xs, y1 - y0 + 1)
                np.maximum.at(out, (yy[hit], xx[hit]), r[hit])
        return np.where(np.isfinite(out), out, np.nan)

    def _hairline(self):
        """the editor's anatomical hairline (HairProductionEngine.hpp, hairlineSignedDist without its fine noise), metres"""
        P, C = self.P, self.C
        x, y, z = P[..., 0] - C[0], P[..., 1] - C[1], P[..., 2] - C[2]
        ax = np.abs(x)
        skull = np.abs(self.P[(self.el2 > 5) & (self.el2 < 40)][:, 0] - C[0]).max()
        nx = ax / max(0.045, skull)
        lo = np.stack([self.V[e].min(0) for e in self.ears])
        hi = np.stack([self.V[e].max(0) for e in self.ears])
        k = (x < 0).astype(int)
        mny, mxy, mnz, mxz = lo[k][..., 1], hi[k][..., 1], lo[k][..., 2], hi[k][..., 2]
        front_y = C[1] + 0.041 - 0.0026 * np.exp(-(nx / 0.17) ** 2) + 0.004 * np.exp(-((nx - 0.58) / 0.22) ** 2) - 0.026 * smoothstep(0.32, 0.94, nx)
        behind = 1 - smoothstep(0, 1, (P[..., 2] - (mnz - 0.010)) / 0.014)
        d1 = P[..., 1] - front_y + (1 - smoothstep(0.018, 0.052, z)) * (0.075 + 0.175 * behind)
        tz = mxz + 0.018 + 0.048 * smoothstep(0, 1, (P[..., 1] - (mxy - 0.008)) / np.maximum(C[1] + 0.030 - mxy + 0.008, 1e-3))
        tm = smoothstep(skull * 0.48, skull * 0.64, ax) * (1 - smoothstep(0.018, 0.048, y))
        d2 = (1 - tm) * 0.06 + tm * (tz - P[..., 2])
        ant = smoothstep(0, 1, (P[..., 2] - ((mnz + mxz) / 2 - 0.002)) / np.maximum((mxz - mnz) / 2 + 0.010, 1e-3))
        d3 = np.where(P[..., 2] > mnz + 0.004, P[..., 1] - ((mny + mxy) / 2 - 0.008) + (1 - ant) * 0.075, 0.06)
        d4 = P[..., 1] - (mny - 0.022)
        return np.minimum(np.minimum(d1, d2), np.minimum(d3, d4))


def head_centre(V, eyeballs, ears):
    """close to the editor's own centre (HeadAnatomy::C): on the midline, a little above the ears, between ears and temples"""
    top = np.mean([V[e][:, 1].max() for e in ears])
    z = np.mean([V[e][:, 2].mean() for e in ears])
    return np.array([V[:, 0].mean() * 0 + 0.5 * (V[eyeballs[0], 0].mean() + V[eyeballs[1], 0].mean()), top + 0.010, z + 0.008])


# ---------------------------------------------------------------- maths on the direction map (wraps in azimuth)
def _wrap(a, p):
    return np.pad(a, ((0, 0), (p, p)) + ((0, 0),) * (a.ndim - 2), mode="wrap")


def smooth(a, s):
    s = min(s, 40.0)
    p = int(3 * s) + 2
    return cv2.GaussianBlur(_wrap(np.asarray(a, np.float32), p), (0, 0), s)[:, p:-p].astype(np.float64)


def fill(a, w, reach=60):
    """continues a (weights w) smoothly into the cells without weight: normalised blur at growing scales"""
    a, w = np.asarray(a, np.float64), np.asarray(w, np.float64)
    m = a.ndim == 3
    num, den, s = a * (w[..., None] if m else w), w.copy(), 1.0
    out, have = (num / np.maximum(den, 1e-9)[..., None] if m else num / np.maximum(den, 1e-9)), np.clip(w, 0, 1)
    while s < reach:
        s *= 2.0
        n, d = smooth(num, s), smooth(den, s)
        c = n / np.maximum(d, 1e-9)[..., None] if m else n / np.maximum(d, 1e-9)
        k = np.clip(d / 0.04, 0, 1) * (1 - have)
        out = out + (c - out) * (np.where(have > 0, 1 - have, 1.0) * (d > 1e-9))[..., None] if m else out + (c - out) * np.where(have > 0, 1 - have, 1.0) * (d > 1e-9)
        have = np.clip(have + k, 0, 1)
    return out


def sample(im, q, fill_value=0):
    i = np.round(q - 0.5).astype(int)
    ok = (i[..., 0] >= 0) & (i[..., 1] >= 0) & (i[..., 0] < im.shape[1]) & (i[..., 1] < im.shape[0])
    out = np.full(q.shape[:-1] + im.shape[2:], fill_value, im.dtype)
    out[ok] = im[i[ok][:, 1], i[ok][:, 0]]
    return out


# ---------------------------------------------------------------- one photo
def observe(head, view, loose=False):
    """measurements of one photo on the direction map. view: bgr, parse (labels; 255 outside the parsed box), project(X) -> px, depth, eye"""
    lab, bgr = view["parse"], view["bgr"]
    H, W = lab.shape
    P, n = head.P, head.n
    px, z = view["project"](P.reshape(-1, 3))
    px = px.reshape(P.shape[:2] + (2,))
    d = view["eye"] - P
    cosv = (d * n).sum(2) / np.linalg.norm(d, axis=2)
    k = min(1.0, 500.0 / max(H, W))
    pv, zv = view["project"](head.V)
    tri, bar = raster(pv * k, zv, head.F, int(W * k), int(H * k))
    zb = np.where(tri >= 0, (zv[head.F[np.maximum(tri, 0)]] * bar).sum(2), np.inf).astype(np.float32)
    zb = cv2.erode(zb, np.ones((3, 3), np.uint8))
    zs = sample(zb, px * k, np.float32(np.inf))
    vis = (z.reshape(zs.shape) < zs + 0.008) & (cosv > 0.12)
    m_px = float(np.median(np.linalg.norm(np.diff(px[:, ::4], axis=0), axis=2) / np.maximum(np.linalg.norm(np.diff(P[:, ::4], axis=0), axis=2), 1e-6)))     # px per metre
    hair = cv2.morphologyEx((lab == HAIR).astype(np.uint8), cv2.MORPH_OPEN, np.ones((5, 5), np.uint8))
    L = np.where(hair > 0, HAIR, np.where(lab == HAIR, SKIN, lab)).astype(np.uint8)
    at = sample(L, px, 255)
    w = vis * np.clip((cosv - 0.12) / 0.35, 0, 1)
    # hair (+1) or bare skin (-1) on the scalp surface
    cls = np.where(at == HAIR, 1.0, np.where(np.isin(at, (SKIN, NECK)), -1.0, 0.0))
    # ---- outer surface: walk along the scalp normal in the photo until the hair ends against the background
    step = 0.0015
    ks = np.arange(0, int(MAX_H / step) + 1) * step
    q, _ = view["project"]((P[None] + n[None] * ks[:, None, None, None]).reshape(-1, 3))
    q = q.reshape((len(ks),) + P.shape[:2] + (2,))
    walk = sample(L, q, 255)
    ishair, bg = walk == HAIR, walk == 0
    first = np.argmax(ishair, 0)
    has = ishair.any(0) & (ks[first] < (np.where(head.el2 < -10, 0.08, np.where(head.el2 < 10, 0.05, 0.022)) if loose else 0.022))       # loose hair hangs clear of the neck
    after = np.arange(len(ks))[:, None, None] > first
    end = np.argmax(after & ~ishair, 0)
    ended = has & (after & ~ishair).any(0)
    exit_bg = ended & np.take_along_axis(bg, np.minimum(end + 1, len(ks) - 1)[None], 0)[0]
    h = np.where(exit_bg, ks[end], np.nan)
    # the outline: the camera looks along the surface there
    rim = np.clip(1 - np.abs(cosv - 0.05) / 0.22, 0, 1) * exit_bg
    # hair up to the photo's edge: it stands at least that high there
    cropped = ended & np.take_along_axis(walk == 255, np.minimum(end, len(ks) - 1)[None], 0)[0]
    low = np.where(cropped, ks[end], 0.0)
    # bare or closely cropped outline: the background starts at the skull
    bare = (~has) & (np.isin(walk[0], (0, SKIN, NECK) if loose else (0, SKIN))) & (np.abs(cosv - 0.05) < 0.15) & np.isin(walk[5], (0,))
    h = np.where(bare, 0.0, h)
    rim = np.where(bare, 0.5, rim)
    # ---- strand orientation
    g = cv2.cvtColor(bgr, cv2.COLOR_BGR2GRAY).astype(np.float32)
    s = max(1.0, 0.0006 * m_px)
    gs = cv2.GaussianBlur(np.log(g + 6.0), (0, 0), s) - cv2.GaussianBlur(np.log(g + 6.0), (0, 0), 6 * s)
    er = cv2.erode(hair, np.ones((int(3 * s) | 1,) * 2, np.uint8)).astype(np.float32)
    gx, gy = cv2.Sobel(gs, cv2.CV_32F, 1, 0) * er, cv2.Sobel(gs, cv2.CV_32F, 0, 1) * er
    S = 0.005 * m_px
    jxx, jyy, jxy, e = (cv2.GaussianBlur(a, (0, 0), S) for a in (gx * gx, gy * gy, gx * gy, er))
    coh = np.sqrt((jxx - jyy) ** 2 + 4 * jxy ** 2) / (jxx + jyy + 1e-6) * np.clip(2 * e - 1, 0, 1)
    ang = 0.5 * np.arctan2(2 * jxy, jxx - jyy) + np.pi / 2                                  # along the strands
    lum = cv2.GaussianBlur((bgr.astype(np.float32) / 255) @ np.float32([0.0722, 0.7152, 0.2126]), (0, 0), max(1.0, 0.0035 * m_px))
    return dict(px=px, cosv=cosv, vis=vis, w=w, cls=cls, h=h, rim=rim, exit=np.where(exit_bg, ks[end], np.inf), coh=coh, ang=ang, lum=lum,
                L=L, hair=hair, m_px=m_px, at=at, low=low)


def tangent_orientation(head, view, o, height):
    """tensor (east, north) of the strand orientation at the outer hair surface, and its confidence"""
    Q = head.P + head.n * height[..., None]
    q0, _ = view["project"](Q.reshape(-1, 3))
    qe, _ = view["project"]((Q + 1e-3 * head.east).reshape(-1, 3))
    qn, _ = view["project"]((Q + 1e-3 * head.north).reshape(-1, 3))
    q0, je, jn = q0.reshape(Q.shape[:2] + (2,)), None, None
    je, jn = qe.reshape(q0.shape) - q0, qn.reshape(q0.shape) - q0
    a, c = sample(o["ang"], q0), sample(o["coh"], q0)
    u = np.stack([np.cos(a), np.sin(a)], -1)
    det = je[..., 0] * jn[..., 1] - je[..., 1] * jn[..., 0]
    safe = np.where(np.abs(det) < 1e-6, 1e-6, det)
    t = np.stack([(u[..., 0] * jn[..., 1] - u[..., 1] * jn[..., 0]) / safe, (je[..., 0] * u[..., 1] - je[..., 1] * u[..., 0]) / safe], -1)
    t /= np.linalg.norm(t, axis=2, keepdims=True) + 1e-12
    w = o["vis"] * np.clip((o["cosv"] - 0.25) / 0.3, 0, 1) * np.clip((c - 0.15) / 0.5, 0, 1) * (sample(o["hair"], q0) > 0)
    return t, w


# ---------------------------------------------------------------- direction of growth from unoriented strands
def orient(head, T, w, forward):
    """T: strand axis per coarse cell (east, north), sign free. Signs grow from cells where the direction is certain
    (sides fall down or run back) over the most coherent neighbours, so a parting appears where two sides meet."""
    import heapq
    s = FINE
    ax, wt = T[::s, ::s].copy(), w[::s, ::s]
    az, el = head.az2[::s, ::s], head.el2[::s, ::s]
    ny, nx = wt.shape
    # reference direction and how sure it is
    e, n = np.zeros((ny, nx)), np.zeros((ny, nx))
    back = np.sign(np.sin(np.radians(az)))                         # on the sides, east (+) at az>0 points to the back
    side = np.clip(np.abs(np.sin(np.radians(az))), 0, 1)
    e, n = 0.6 * back * side, np.where(el < 35, -1.0, -0.35)
    top = el >= 35
    if not forward:                                                # combed back: away from the forehead
        fr = top & (np.abs(az) < 70)
        n = np.where(fr, np.cos(np.radians(az)), n)
        e = np.where(fr, 0.5 * np.sin(np.radians(az)), e)
    dot = ax[..., 0] * e + ax[..., 1] * n
    sure = np.abs(dot) / np.sqrt(e * e + n * n) * np.where(el < 35, 1.0, 0.35)
    ref3 = head.D[::s, ::s]
    E3, N3 = head.east[::s, ::s], head.north[::s, ::s]
    seed = (wt > 0.15) & (sure > 0.6)
    sign = np.zeros((ny, nx), np.int8)
    heap = []
    ax3 = E3 * ax[..., :1] + N3 * ax[..., 1:]
    for y, x in zip(*np.nonzero(seed)):
        sign[y, x] = 1 if dot[y, x] >= 0 else -1
    # seeds vote among themselves once: an isolated wrong one flips
    def push(y, x):
        v = ax3[y, x] * sign[y, x]
        for dy, dx in ((0, 1), (0, -1), (1, 0), (-1, 0)):
            yy, xx = y + dy, (x + dx) % nx
            if 0 <= yy < ny and wt[yy, xx] > 0.05 and sign[yy, xx] == 0:
                c = float(ax3[yy, xx] @ v)
                heapq.heappush(heap, (-abs(c) * wt[yy, xx], yy, xx, 1 if c >= 0 else -1))
    for y, x in zip(*np.nonzero(sign)):
        push(y, x)
    while heap:
        _, y, x, sg = heapq.heappop(heap)
        if sign[y, x]:
            continue
        sign[y, x] = sg
        push(y, x)
    out = np.where((sign != 0)[..., None], ax * sign[..., None], 0)
    return out, np.where(sign != 0, wt, 0)


def length_field(f, az, el):
    """StyleSpec's length field (Groom.hpp lengthField) in cm"""
    a = np.abs(az)
    front, back = 1 - smoothstep(30, 100, a), smoothstep(100, 165, a)
    side = np.maximum(0, 1 - front - back)
    top = smoothstep(25, 65, el)
    L = f["lengthSideCm"] * (side + front) + f["lengthBackCm"] * back
    return L + (f["lengthTopCm"] - L) * 0.7 * top


# ---------------------------------------------------------------- all photos
def find_ponytail(head, T, w):
    """where the hair is tied: on hair combed into a tail the strands of the back and the sides all point to one place on the back
    of the head; loose hair falls down instead. T: strand axes per cell (east, north), w: how sure. Returns (azimuth, elevation,
    scores) or None. The limits stand between two tied and four loose or half-loose heads (docs/photo-pipeline.md)"""
    el, az = head.el2, np.abs(head.az2)
    back, side = (el > -15) & (az > 100) & (w > 0.15), (el > -15) & (np.abs(az - 90) < 35) & (w > 0.15)
    if back.sum() < 200 or side.sum() < 200:
        return None

    def agree(a, e, m):
        a, e = np.radians(a), np.radians(e)
        g = np.array([np.sin(a) * np.cos(e), np.sin(e), np.cos(a) * np.cos(e)])
        D = head.D[m]
        t = g - (D @ g)[:, None] * D
        x = np.stack([(t * head.east[m]).sum(1), (t * head.north[m]).sum(1)], -1)
        n = np.linalg.norm(x, axis=1)
        c = (x * T[m]).sum(1) / np.maximum(n, 1e-9)
        k = (w * head.area)[m] * np.clip(n / 0.3, 0, 1)                             # next to the tie every direction points to it
        return float((k * (2 * c * c - 1)).sum() / max(k.sum(), 1e-12))
    best, a, e = max((agree(a, e, back), a, e) for a in range(150, 211, 6) for e in range(-54, 55, 6))
    down, sides = agree(180, -85, back), max(agree(a, q, side) for q in range(e - 18, e + 19, 6))
    if best < 0.85 or best - down < 0.6 or sides < 0.55 or not -36 <= e <= 48:
        return None
    return float(a if a <= 180 else a - 360), float(e), (round(best, 2), round(down, 2), round(sides, 2))


def tail_of(pony, low_cm, cut):
    """the style's tie for a found ponytail; low_cm: where the hair ends below the head centre, cut: the picture ends there first"""
    length = float(np.clip(low_cm + (10.0 if cut else 0.0) + 14.0 * np.sin(np.radians(pony[1])) + 3.0, 12, 60))
    return {"kind": "ponytail", "region": "all", "azimuthDeg": pony[0], "elevationDeg": pony[1], "tailLengthCm": round(length, 1), "tailSpread": 0.58}


def hair_low(head, views, obs, wide=0.03):
    """[(how far below the head centre a view shows hair at least this wide, metres, cut off by the picture)] of the side and back photos"""
    out = []
    for v, o in zip(views, obs):
        ys = np.nonzero((o["hair"] > 0).sum(1) > wide * o["m_px"])[0] if v.get("around") else []
        if len(ys):
            p, _ = v["project"](np.stack([head.C, head.C - [0, 0.1, 0]]))
            out.append((float((ys[-1] - p[0, 1]) / (p[1, 1] - p[0, 1]) * 0.1), bool(ys[-1] >= o["hair"].shape[0] - 3)))
    return out


def find_low_bun(head, views, obs):
    """tied hair of which nothing hangs down is wound up at the back. Its height and size come from how it stands off the back of
    the head in the side photos"""
    low = hair_low(head, views, obs)
    if len(low) < 3 or any(cut for _, cut in low) or max(a for a, _ in low) > 0.135:
        return None
    at, tall = [], []
    ids = (head.P + head.n * 0.018)[head.el2 > -10]
    for v, o in zip(views, obs):
        if not v.get("around") or v["name"] == "back":
            continue
        q, _ = v["project"](ids.reshape(-1, 3))
        m = np.zeros(o["hair"].shape, np.uint8)
        cv2.fillConvexPoly(m, cv2.convexHull(np.round(q).astype(np.int32)), 1)
        k = max(3, int(0.012 * o["m_px"])) | 1
        blob = cv2.morphologyEx(((o["hair"] > 0) & (m == 0)).astype(np.uint8), cv2.MORPH_OPEN, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (k, k)))
        p, _ = v["project"](np.stack([head.C, head.C - [0, 0.1, 0], head.C - [0, 0, 0.1]]))
        behind = np.sign(p[2, 0] - p[0, 0])
        x = np.arange(m.shape[1])
        blob[:, (x - p[0, 0]) * behind < 0.05 * o["m_px"]] = 0
        blob[int(np.clip(p[0, 1] + 0.75 * (p[1, 1] - p[0, 1]), 0, len(blob))):] = 0                  # the hair of the nape
        n, _, st, cen = cv2.connectedComponentsWithStats(blob)
        if n < 2:
            continue
        i = 1 + int(np.argmax(st[1:, cv2.CC_STAT_AREA]))
        at.append(-(cen[i][1] - p[0, 1]) / (p[1, 1] - p[0, 1]) * 0.1)
        tall.append(st[i, cv2.CC_STAT_HEIGHT] / o["m_px"])
    y = float(np.median(at)) if at else -0.02
    radius = float(np.clip(0.5 * np.median(tall), 0.030, 0.050)) if tall else 0.038
    return {"kind": "bun", "region": "all", "azimuthDeg": 180.0, "elevationDeg": round(float(np.degrees(np.arcsin(np.clip(y / 0.11, -0.45, 0.6)))), 1),
            "liftMm": 8.0, "tailLengthCm": 0.0, "bunRadiusCm": round(100 * radius, 1)}


def measure(V, F, ear_ids, eyeballs, views, init, log=print, tail=None):
    """V, F: the head (FLAME vertices, metres); views: [{"name", "bgr", "parse", "project", "eye"}]; init: hair_analysis.hair_init
    result (class, base_style, fields) or None. Returns {"fields": style fields incl. photoHair, "report"} or None."""
    views = [v for v in views if v.get("parse") is not None]
    if not views or MODE == "off":
        return None
    ear_l = [i for i in ear_ids if V[i, 0] > 0]
    ear_r = [i for i in ear_ids if V[i, 0] <= 0]
    head = Head(V, F, ear_ids, head_centre(V, eyeballs, (ear_l, ear_r)))
    cls_name = (init or {}).get("class", "short")
    around = [v["name"] for v in views if v.get("around")]          # side and back photos: they also see the lengths and the hem
    obs = [observe(head, v, bool(around) and cls_name in ("medium", "long")) for v in views]
    az, el, anat = head.az2, head.el2, head.anat
    base = (init or {}).get("base_style", "side_part")
    if cls_name == "tied" and not (init or {}).get("evidence", {}).get("certain", True) and _stands_up(head, obs):
        cls_name, base = "short", "side_part"                       # hair standing well off the forehead is not combed into a tie
    rep = {"photos": [v["name"] for v in views]}
    loose = bool(around) and cls_name in ("medium", "long")
    # ---- hair or skin on the scalp
    num, den = sum(o["cls"] * o["w"] for o in obs), sum(np.abs(o["cls"]) * o["w"] for o in obs)
    c = num / np.maximum(den, 1e-6)
    seen = np.clip(den / 0.35, 0, 1)
    # a fringe hangs over the forehead: hair far below any hairline, with no roots there
    front = np.abs(az) < 60
    hang = (c > 0.2) & (seen > 0.4) & (anat < -0.016) & front & (head.P[..., 2] > head.C[2] + 0.03)
    cols = (hang * head.area).sum(0) / head.area[:, 0].max()
    fringe_cols = np.zeros(head.shape[1], bool)
    rows = hang.sum(0)
    fringe_cols = rows >= 3
    fringe = {}
    fr_share = float(fringe_cols[np.abs(head.az) < 45].mean())
    use = seen.copy()
    loose_fringe = bool((init or {}).get("evidence", {}).get("fringe"))
    if fr_share <= 0.25 and loose_fringe:                           # a short or side-swept fringe: the forehead's upper third
        hang = (c > 0.2) & (seen > 0.4) & (anat < -0.006) & front & (head.P[..., 2] > head.C[2] + 0.03)
        fringe_cols = hang.sum(0) >= 2
        fr_share = float(fringe_cols[np.abs(head.az) < 45].mean())
    if fr_share > 0.25:
        low = np.where(hang, head.P[..., 1], np.inf).min(0)
        fringe = {"share": round(fr_share, 2), "lowest_y": float(np.median(low[fringe_cols & (np.abs(head.az) < 45)]))}
        use[:, cv2.dilate(fringe_cols.astype(np.uint8)[None], np.ones((1, 9)))[0] > 0] = 0
        if fringe["lowest_y"] < head.C[1] - 0.05:                   # down past the cheeks: long hair falling beside the face
            fringe = {}
    # loose hair in front of the ears or on the neck is no hairline either
    use = np.where((anat < -0.020) & (c > 0), 0, use)
    use = np.where(anat < -0.045, np.minimum(use, 1.0), use)
    # ---- bald or thin crown
    scalp = (anat > 0.012) & (el > 20)
    s_seen = float((use * scalp * head.area).sum())
    bare_top = float(((c < 0) * use * scalp * head.area).sum()) / max(s_seen, 1e-6)
    rep["bare_scalp_share"] = round(bare_top, 3)
    crown_bald = bare_top > 0.30
    # ---- signed distance to the seen boundary
    prior = np.clip(anat / 0.01, -1, 1)
    if crown_bald:                                                  # the horseshoe: hair stays around the sides and the back
        ring = np.clip((38 - el) / 6, -1, 1)
        prior = np.where(anat > 0, np.minimum(prior, ring), prior)
        cc = fill(c, use + 0.015 * np.abs(prior) * 0 + 1e-6, 40)
        lab = np.where(use > 0.15, c, np.where((np.abs(az) > 110) | (el < 15), prior, np.minimum(np.where(el > 40, -1, cc), prior)))
        conf = np.where(anat > -0.02, 1.0, use)
    else:
        lab = np.where(use > 0.15, c, prior)
        conf = cv2.GaussianBlur((use > 0.15).astype(np.float32), (0, 0), 1.0).astype(np.float64)
    lab = smooth(lab, 1.2)
    sgn = lab > 0
    edge = (sgn != np.roll(sgn, 1, 1)) | (sgn != np.roll(sgn, 1, 0)) & (np.arange(head.shape[0])[:, None] > 0)
    edge &= (el > -60)
    if edge.sum() > 10:
        from scipy.spatial import cKDTree
        dist = cKDTree(head.P[edge]).query(head.P.reshape(-1, 3))[0].reshape(head.shape)
    else:
        dist = np.full(head.shape, 0.06)
    sd = np.where(sgn, dist, -dist)
    # near the seen boundary only; a cell deep inside hair that agrees with the anatomy needs no correction
    ew = np.zeros(head.shape)
    ew[edge] = conf[edge]
    near = fill(ew, edge.astype(float), 24)
    hw = np.clip(conf * np.clip(near * 1.4, 0, 1), 0, 1)
    if crown_bald:
        hw = np.maximum(hw, (anat > -0.02) * 1.0)
    hw = smooth(hw, 1.5)
    k = (hw > 0.5) & (np.abs(sd) < 0.012) & front
    if k.any():
        rep["hairline_shift_mm"] = round(float(np.median((sd - anat)[k])) * 1000, 1)
    # ---- outer surface
    up = el > (-25 if cls_name == "short" else -70 if loose else 8)
    hn, hd = sum(np.nan_to_num(o["h"]) * o["rim"] for o in obs) * up, sum(o["rim"] for o in obs) * up
    hm = hn / np.maximum(hd, 1e-6)
    bun = None
    if cls_name != "short" and not loose:                           # seen from all sides, hanging hair is no bun
        bun = find_bun(head, views, obs, rep) or (None if tail else find_low_bun(head, views, obs))
    if cls_name != "short" and not loose or bun:                                  # gathered hair above the head is no layer on the scalp
        hd = np.where(hm > 0.038, 0, hd)
    hull = np.minimum.reduce([o["exit"] for o in obs])
    typical = {"short": 0.012, "tied": 0.007, "medium": 0.016, "long": 0.016}[cls_name if cls_name in ("short", "tied", "medium", "long") else "short"]
    h = fill(np.where(hd > 0, hm, typical), np.clip(hd, 0, 1) + 0.004, 60)
    atleast = np.where(anat > 0, np.max([np.where(np.abs(o["cosv"]) < 0.5, o["low"], 0) for o in obs], 0), 0)
    if cls_name == "short":
        h = np.maximum(h, smooth(atleast, 2.0))
    h = np.minimum(h, np.where(np.isfinite(hull), hull, MAX_H))
    h = smooth(h, 2.0)
    if cls_name == "tied" or bun:                               # hair pulled to a tie is taut: no bumps, wisps are not its surface
        h = np.minimum(smooth(np.minimum(h, 0.016), 6.0), 0.014)
    h = np.clip(h, 0.0008, MAX_H)
    reach = fill(np.where(hd > 0, 1.0, 0.0), np.clip(hd, 0, 1) + 0.03, 40)
    hc = np.clip(reach * 1.6, 0, 1) * smoothstep(-0.03, -0.01, anat) * (1 if cls_name == "short" else smoothstep(2, 14, el))
    if loose:
        reach = np.maximum(reach, 0.5)                          # seen from all sides: the surface between two outlines is known well enough
        hc = np.clip(reach * 1.6, 0, 1) * smoothstep(-72, -60, el) * np.maximum(smoothstep(-0.03, -0.01, anat), np.maximum(smoothstep(60, 80, np.abs(az)), smoothstep(-22, -32, el) * smoothstep(25, 40, np.abs(az))))
        if fringe:                                              # the fringe stands off the forehead as the side photos show it
            hc = np.maximum(hc, np.clip(reach * 1.6, 0, 1) * smooth((hang & fringe_cols[None]).astype(float), 1.5))
    # ---- strand direction
    M = np.zeros(head.shape + (3,))
    wsum = np.zeros(head.shape)
    for v, o in zip(views, obs):
        t, w = tangent_orientation(head, v, o, h)
        M += w[..., None] * np.stack([t[..., 0] ** 2, t[..., 1] ** 2, t[..., 0] * t[..., 1]], -1)
        wsum += w
    M, ws = smooth(M, 2.5), smooth(wsum, 2.5)
    dif, off = M[..., 0] - M[..., 1], 2 * M[..., 2]
    phi = 0.5 * np.arctan2(off, dif)
    coh = np.sqrt(dif ** 2 + off ** 2) / np.maximum(ws, 1e-6)
    T = np.stack([np.cos(phi), np.sin(phi)], -1)
    tw = np.clip(ws / 0.12, 0, 1) * np.clip((coh - 0.25) / 0.4, 0, 1)
    fshift = rep.get("hairline_shift_mm", 0.0)
    forward = bool(fringe) or fshift > 9.0
    flow, fw = orient(head, T, tw, forward)
    rep["flow_seen_share"] = round(float((fw > 0.2)[(anat[::FINE, ::FINE] > 0)].mean()), 3)
    E3, N3 = head.east[::FINE, ::FINE], head.north[::FINE, ::FINE]
    f3 = smooth((E3 * flow[..., :1] + N3 * flow[..., 1:]) * fw[..., None], 1.0)
    fn = smooth(fw, 1.0)
    f3 = f3 / np.maximum(fn, 0.15)[..., None]
    flow = np.stack([(f3 * E3).sum(2), (f3 * N3).sum(2)], -1)
    mag = np.linalg.norm(flow, axis=2)
    flow *= (np.minimum(mag, 1) / np.maximum(mag, 1e-6))[..., None]
    if cls_name in ("medium", "long") and not loose:
        flow *= smoothstep(0, 25, el[::FINE, ::FINE])[..., None]                  # loose hair falls by itself below the crown
    # ---- density and length of short hair
    fields = {}
    dens = np.ones(head.shape)
    ratio = np.ones(head.shape)
    if cls_name == "short":
        dn, dd = np.zeros(head.shape), np.zeros(head.shape)
        for o in obs:
            hp = o["lum"][cv2.erode(o["hair"], np.ones((9, 9), np.uint8)) > 0]
            sk = o["lum"][o["L"] == SKIN]
            if len(hp) < 800 or len(sk) < 800:
                continue
            dark, light = np.percentile(hp, 12), np.percentile(sk, 60)
            if light - dark < 0.10:
                continue
            a = np.clip((light - sample(o["lum"], o["px"])) / (light - dark), 0, 1.0)
            w = o["w"] * (o["at"] == HAIR)
            dn += a * w
            dd += w
        a = fill(np.where(dd > 0, dn / np.maximum(dd, 1e-6), 1.0), np.clip(dd, 0, 1) + 0.003, 40)
        thin = np.clip((a - 0.30) / 0.45, 0, 1)                                    # 0 = skin tone shines through, 1 = covered
        # skin shining through means clipped hair, whatever the outline says (a skull a few mm wider than the model's looks
        # like hair standing off it)
        clip = (1 - smoothstep(0.40, 0.75, smooth(thin, 2.0))) * smoothstep(-0.002, 0.006, sd) * (el < 60)
        h = h * (1 - clip) + np.minimum(h, 0.003) * clip
        hc = np.maximum(hc, clip)
        rep["clipped_share"] = round(float(np.average(clip > 0.5, weights=(sd > 0) * head.area + 1e-9)), 3)
        dens = np.where(h < 0.014, 0.30 + 0.70 * thin, 1.0)
        dens = smooth(dens, 1.5)
        cohf = cv2.resize(np.asarray(fn, np.float32), (head.shape[1], head.shape[0]))
        L = 100 * h * (1.5 + 1.6 * np.clip(cohf, 0, 1) * smoothstep(0.008, 0.02, h)) + 0.35
        L = np.where(h < 0.008, np.minimum(L, 0.45 + 1.6 * thin), L)
        L = np.clip(smooth(L, 2.0), 0.35, 11.0)
        # hair above the ears and in front of them ends where the photos show it ending: no longer than the way down to there
        cell = np.radians(STEP / FINE) * np.linalg.norm(head.P - head.C, axis=2) * 100                 # cm
        run = np.zeros(head.shape)
        for i in range(1, head.shape[0]):
            run[i] = np.where(sd[i] > 0, run[i - 1] + cell[i], 0)
        near = smoothstep(30, 45, np.abs(az)) * (1 - smoothstep(25, 45, el))
        if "back" not in around:
            near *= 1 - smoothstep(110, 135, np.abs(az))
        L = L * (1 - near) + np.minimum(L, 0.7 + 0.8 * run) * near
        on = lambda m: float(np.clip(np.average(L, weights=(m & (anat > 0)) * head.area + 1e-9), 0.4, 11))
        fields.update(lengthTopCm=round(on(el > 60), 2), lengthSideCm=round(on((el < 35) & (np.abs(az) < 120)), 2), lengthBackCm=round(on((el < 45) & (np.abs(az) >= 120)), 2),
                      taper=0.0, layering=0.0, crownVolume=1.0, sideVolume=1.0, lengthJitter=0.18)
        ratio = L / np.maximum(length_field(fields, az, el), 0.1)
        if base == "curly_top":                                     # its ringlets part into locks with scalp between them
            fields.update(clumping=0.5, density=1.3, curlPattern=round(min((init or {}).get("fields", {}).get("curlPattern", 2.4), 2.6), 2))
        rep["length_cm"] = {"top": fields["lengthTopCm"], "side": fields["lengthSideCm"], "back": fields["lengthBackCm"]}
    if loose:
        dens = _hem(head, c, seen, flow, fields, init, rep, views, obs)
        pony = None if fringe or rep.get("ear_seen_cm2", 0) < 9 else find_ponytail(head, T, tw)
        if pony:                                                # measured again as hair pulled to that place
            log(f"hair: tied at the back, azimuth {pony[0]:.0f}, elevation {pony[1]:.0f}, agreement {pony[2]}")
            tie = tail_of(pony, rep.get("hem_below_centre_cm", 18.0), rep.get("hem_cut_by_photo"))
            old = {k: x for k, x in (init or {}).get("fields", {}).items() if not k.startswith(("length", "cut"))}
            old.update({k: fields[k] for k in ("curlPattern", "part", "partOffset") if k in fields})
            return measure(V, F, ear_ids, eyeballs, views, {**(init or {}), "class": "tied", "base_style": "ponytail_low", "evidence": {"certain": True}, "fields": old},
                           log, tail=(tie, pony[2], old))
        if fringe:                                              # it ends where the forehead below it is seen bare
            dens = dens * (1 - smooth(((c < -0.2) & (seen > 0.3) & front & (anat < -0.006) & (el > -25)).astype(float), 0.8))
    if cls_name == "tied" and around and not bun and not tail:      # known to be tied from the start: the place still comes from the strands
        pony, low = find_ponytail(head, T, tw), hair_low(head, views, obs)
        if pony and low:
            tail = (tail_of(pony, 100 * float(np.median([a for a, _ in low])), np.mean([q for _, q in low]) > 0.5), pony[2], {})
    # the hair closes about 6 mm behind its first roots, the parsed edge is where it is closed already: a line grown exactly there
    # looked like a higher forehead
    fields.update(hairlineOffsetMm=0.0 if crown_bald else HAIRLINE_MM, highlightFraction=0.0)                      # the preset's dyed streaks are not the person's
    if (init or {}).get("fields", {}).get("bangsLengthCm") and not fringe:          # the photos show no hair hanging over the forehead
        fields["bangsLengthCm"] = 0.0
    if fringe:
        hy = head.P[..., 1][(np.abs(az) < 10) & (np.abs(anat) < 0.004) & (el > 0)]
        drop = float(np.median(hy)) - 0.004 - fringe["lowest_y"] if len(hy) else 0.03
        fields.update(bangsLengthCm=round(float(np.clip(drop / 0.0045, 2, 14)), 1), bangsWidth=round(float(np.clip((fringe_cols.sum() * STEP / FINE / 2 - 18) / 44, 0.55 if loose else 0.3, 1)), 2))
        if loose:
            fields["bangsWispy"] = 0.0
        rep["fringe"] = {**fringe, "drop_mm": round(1000 * drop, 1)}
    if bun:
        fields["ties"] = [bun]
    elif tail:
        fields.update({**tail[2], **fields, "ties": [tail[0]], "tuckBehindEars": True, "lengthTopCm": 40.0, "lengthSideCm": 40.0, "lengthBackCm": 40.0, "cutEnabled": False})
        rep["ponytail"] = {**tail[0], "agreement": tail[1]}
    if fields.get("ties") and "part" not in fields:                 # gathered hair shows its parting at the front, and clearly or not at all
        part = parting(flow[..., 0], head.el[::FINE], head.az[::FINE], (34, 56), 0.76, 0.30)
        fields.update(part=part[0] if part else "none", partOffset=part[1] if part else 0.0)
        rep["part"] = [fields["part"], fields["partOffset"]]
    s = FINE
    ch = np.stack([sd[::s, ::s] / 0.5e-3 + 128, 255 * hw[::s, ::s], h[::s, ::s] / 0.4e-3, 255 * hc[::s, ::s], 128 + 32 * np.log2(np.maximum(ratio[::s, ::s], 1e-2)),
                   128 + 127 * flow[..., 0], 128 + 127 * flow[..., 1], 255 * dens[::s, ::s]])
    ch = np.clip(np.round(ch), 0, 255).astype(np.uint8)
    rows = outline_rows(head.C, views, obs) if loose else None
    fields["photoHair"] = encode(head.C, ch, rows=rows)
    fields["photoHairStrength"] = 1.0
    for n_, m_ in (("top", el > 60), ("sides", (el > 5) & (el < 35) & (np.abs(np.abs(az) - 90) < 30))):
        rep.setdefault("height_mm", {})[n_] = round(float(np.average(h, weights=m_ * head.area) * 1000), 1)
    rep.update(crown_bald=bool(crown_bald), forward=forward, bun=bun)
    log(f"hair: {rep}")
    rep["class"] = cls_name
    rep["hair_seen"] = bool(float((((c > 0) & (seen > 0.4) & (el > -20)) * head.area).sum()) * (np.radians(STEP / FINE) * 0.09) ** 2 > 0.0008)     # > 8 cm^2
    if bun:
        base = "ponytail_low"
    return {"fields": fields, "base_style": base, "report": rep, "map": ch, "rows": rows, "head": head, "colour": colour_map(head, views, obs, h)}


def encode(centre, ch, colour=None, rows=None):
    """the text form (core/include/fbhair/PhotoHair.hpp). colour: three more channels, see tinted(); rows: see outline_rows()"""
    if rows is not None and colour is None:
        colour = np.full((3,) + ch.shape[1:], 128, np.uint8)
    b = np.asarray(centre, "<f4").tobytes() + b"".join(a.tobytes() for a in (ch, colour, rows) if a is not None)
    return ("ccph3:" if rows is not None else "ccph1:" if colour is None else "ccph2:") + base64.b64encode(b).decode()


def outline_rows(C, views, obs):
    """how far hanging hair reaches at 32 heights, 1 cm apart from 6 cm above the head centre: sideways (front and back
    photos), to the back and to the front (side photos). uint8 [4, 32]: 1.5 mm steps around 128, 0 = not known, 1 = no hair this low"""
    y = C[1] + 0.06 - 0.01 * np.arange(32)
    got, some, blind = [[], [], [], []], np.zeros(32, bool), np.zeros(32, bool)
    for v, o in zip(views, obs):
        hair = o["hair"] > 0
        H, W = hair.shape
        p, _ = v["project"](np.stack([np.full(32, C[0]), y, np.full(32, C[2])], 1))
        fwd = np.asarray(v["eye"], float) - C
        fwd = fwd / np.linalg.norm(fwd)
        side = abs(fwd[0]) > 0.7
        axis = np.array([0, 0, 1.0]) if side else np.array([1.0, 0, 0])
        unit = (v["project"](C[None] + 0.1 * axis)[0] - v["project"](C[None])[0])[0, 0] / 0.1                    # px per metre along the axis
        for i in range(32):
            r = int(round(p[i, 1]))
            if not 2 <= r < H - 4:
                blind[i] |= r >= H - 4
                continue
            x = np.nonzero(hair[r - 2: r + 3].mean(0) > 0.5)[0]
            if len(x) < 0.006 * o["m_px"]:
                continue
            some[i] = True
            a, b = x[0] <= 2, x[-1] >= W - 3                                         # cut off by the picture
            e = sorted([((x[0] - p[i, 0]) / unit, a), ((x[-1] - p[i, 0]) / unit, b)])
            if side:
                got[2].append((i, e[0])), got[3].append((i, e[1]))
            else:
                got[0].append((i, e[0])), got[1].append((i, e[1]))
    out = np.zeros((4, 32), np.uint8)
    for k, g in enumerate(got):
        t = np.full(32, np.nan)
        for i in range(32):
            a = [m for j, (m, cut) in g if j == i and not cut]
            if a:
                t[i] = np.mean(a)
        ok = np.isfinite(t)
        if ok.sum() > 3:
            s = np.convolve(np.where(ok, t, 0), [1, 2, 1], "same") / np.maximum(np.convolve(ok * 1.0, [1, 2, 1], "same"), 1e-6)
            out[k] = np.where(ok, np.clip(np.round(s / 1.5e-3 + 128), 2, 255), 0)
    if some.any():
        low = np.nonzero(some)[0].max()
        if not blind[low + 1:low + 2].any():
            out[:, low + 1:] = 1
    return out


def colour_map(head, views, obs, height):
    """linear colour of the hair's outer surface per map cell, without its strand texture; None when too little was seen"""
    from photo_skin import to_linear
    num, den = np.zeros(head.shape + (3,)), np.zeros(head.shape)
    Q = (head.P + head.n * height[..., None]).reshape(-1, 3)
    for v, o in zip(views, obs):
        k = min(1.0, 700.0 / max(o["hair"].shape))
        r = max(3, int(0.004 * o["m_px"])) | 1
        size = (int(o["hair"].shape[1] * k), int(o["hair"].shape[0] * k))
        m = cv2.resize(cv2.erode(o["hair"], np.ones((r, r), np.uint8)).astype(np.float32), size, interpolation=cv2.INTER_AREA)
        lin = to_linear(cv2.resize(v["bgr"], size, interpolation=cv2.INTER_AREA)[:, :, ::-1].astype(np.float64) / 255.0)
        s = max(1.0, 0.006 * o["m_px"] * k)
        a, b = cv2.GaussianBlur(np.log(lin + 0.002) * m[..., None], (0, 0), s), cv2.GaussianBlur(m, (0, 0), s)
        q = (v["project"](Q)[0] * k).reshape(head.shape + (2,))
        w = o["w"] * np.clip(sample(b, q) * 2 - 0.4, 0, 1) * (sample(m, q) > 0.5)
        num += w[..., None] * sample(a, q) / np.maximum(sample(b, q), 1e-3)[..., None]
        den += w
    if (den > 0.3).mean() < 0.03:
        return None
    L = fill(num / np.maximum(den, 1e-6)[..., None], np.clip(den, 0, 1) * (den > 0.05), 60)
    return np.exp(smooth(L, 2.0))[::FINE, ::FINE] - 0.002


def pigment_share(lin_rgb):
    """0..1: how much of a lighter spot in the photographed hair (linear RGB, white balanced) is hair colour and not shine:
    pigmented hair stays about twice as red as blue at any lightness, white hair is far brighter than shine on dark hair"""
    c = np.maximum(np.asarray(lin_rgb, np.float64), 1e-4)
    return np.maximum(smoothstep(1.4, 1.9, c[..., 0] / c[..., 2]), smoothstep(0.12, 0.28, c @ [0.2126, 0.7152, 0.0722]))


def tinted(m, sigma, gain=(1.0, 1.0, 1.0)):
    """the style text with the colour map, as absorption relative to the style's own (sigma: rgb, Melanin.hpp melaninSigma):
    changing the hair colour in the editor shifts the whole map"""
    if m.get("colour") is None:
        return m["fields"]["photoHair"]
    base = -1.6 * np.asarray(sigma, np.float64)
    from hair_analysis import fibre_colour
    seen = m["colour"] * np.asarray(gain, np.float64)
    d = np.log(np.clip(fibre_colour(seen), 0.004, 0.85)) - base
    # shine and shadow change the brightness a little everywhere and the renderer makes its own: only clear differences count.
    # Between clipped hairs the photo shows skin, which is no hair colour
    lum = d @ [0.2126, 0.7152, 0.0722]
    keep = np.sign(lum) * np.clip(np.abs(lum) - 0.25, 0, 1.1) / np.maximum(np.abs(lum), 1e-6)
    thick = smoothstep(0.75, 0.98, m["map"][7] / 255.0) * smoothstep(0.002, 0.006, m["map"][2] * 0.4e-3)
    # a lamp's shine on dark hair is lighter too, but colourless: hair with less pigment is lighter but keeps its warmth, and
    # white hair is far lighter than any shine. Taking shine for pigment turned black hair grey on top
    d = d * (np.abs(keep) * thick * np.where(lum > 0, pigment_share(seen), 1.0))[..., None]
    ratio = np.clip((base + d) / base, 0.35, 2.2)
    ch = np.clip(np.round(128 + 64 * np.log2(ratio)), 0, 255).astype(np.uint8).transpose(2, 0, 1)
    return encode(m["head"].C, m["map"], ch, m.get("rows"))


def without_sideburns(text):
    """the style text without hair roots in front of the ears below their top: a person without facial hair has none there, and
    loose strands hanging down before the ear were measured as hair that grows on the cheek"""
    if text[:6] not in ("ccph1:", "ccph2:", "ccph3:"):
        return text
    raw = np.frombuffer(base64.b64decode(text[6:]), np.uint8).copy()
    m = raw[12:12 + EL * AZ].reshape(EL, AZ)                              # channel 0: mm / 0.5 inside the hairline, + 128
    el, az = np.meshgrid(STEP * np.arange(EL) - 90.0, STEP * np.arange(AZ) - 180.0, indexing="ij")
    side = np.abs(az)                                                     # 0 the face, 90 an ear
    # the edge runs down from the temple to the top of the ear; a level one left a loose tuft standing at its front corner
    edge = -12.0 + 0.7 * np.clip(84.0 - side, 0, 30)
    cut = smoothstep(38, 46, side) * (1 - smoothstep(86, 94, side)) * (1 - smoothstep(edge - 8, edge, el))
    m[:] = np.clip(np.round(m - 100.0 * cut), 0, 255).astype(np.uint8)    # 50 mm outside where it is cut
    return text[:6] + base64.b64encode(raw.tobytes()).decode()


def _chin_y(head):
    """the chin's height as the groom generator finds it (HeadModel::chinY): the lowest point of the front of the face"""
    V, C = head.V, head.C
    m = (np.abs(V[:, 0] - C[0]) < 0.015) & (V[:, 2] > C[2] + 0.06) & (V[:, 1] < C[1] - 0.05)
    return float(V[m, 1].min()) if m.any() else float(C[1] - 0.125)


def parting(east, el, az, rows=(44, 72), wide=0.6, least=0.12):
    """where the combing direction turns from one side to the other over the forehead: ("center" | "side", offset), or None.
    east: sideways part of the direction (rows el, columns az); wide: half width of those rows, of the skull's"""
    e = smooth(east, 1.0)[(el > rows[0]) & (el < rows[1])].mean(0)
    for j in np.nonzero((e[:-1] < -0.12) & (e[1:] >= -0.12))[0]:
        if abs(az[j]) < 60 and e[j + 1: j + 5].max() > least and e[max(j - 4, 0): j + 1].min() < -least:
            x = float(np.sin(np.radians(az[j] + STEP / 2)) * wide)
            return "center" if abs(x) < 0.12 else "side", round(float(np.clip(x / 0.75, -0.8, 0.8)), 2)
    return None


def _hem(head, c, seen, flow, fields, init, rep, views, obs):
    """where loose hair ends: density 0 on the neck the side and back photos see bare, and lengths that reach down to there.
    Hair longer than the neck is cut at the lowest height the photos show"""
    az, el = head.az2, head.el2
    back = np.maximum(smoothstep(62, 78, np.abs(az)), smoothstep(-22, -32, el))
    bare = smooth(((c < -0.2) & (seen > 0.3) & (el < 10) & (head.anat < -0.008)).astype(float), 1.0) * back
    # bare below stays bare: hair does not come back under its own hem
    for i in range(head.shape[0] - 2, -1, -1):
        bare[i] = np.where(el[i] < -5, np.maximum(bare[i], bare[i + 1]), bare[i])
    # the ears and the temples the side photos show uncovered; the hairline itself keeps a margin
    ear = np.any([np.isin(o["at"], EARS) & (o["cosv"] > 0.35) for v, o in zip(views, obs) if v.get("around")] or [np.zeros(head.shape, bool)], axis=0)
    temple = (c < -0.2) & (seen > 0.3) & (head.anat < -0.010) & (np.abs(az) > 30) & (el < 40)
    bare = np.maximum(bare, smooth((ear | temple).astype(float), 0.8))
    dens = 1.0 - np.clip(bare, 0, 1)
    f = (init or {}).get("fields", {})
    p = float(f.get("curlPattern", 1.4))
    if p < 2.7:                                                                    # crossing layers look like curls to the texture measure: waves
        fields["curlPattern"] = round(1.4 + 0.35 * (p - 1.0), 2)
    lows = []
    for v, o in zip(views, obs):
        if not v.get("around"):
            continue
        ys = np.nonzero((o["hair"] > 0).sum(1) > 0.012 * o["m_px"])[0]
        if len(ys):
            p, _ = v["project"](np.stack([head.C, head.C - [0, 0.1, 0]]))
            lows.append(((ys[-1] - p[0, 1]) / (p[1, 1] - p[0, 1]) * 0.1, ys[-1] >= o["hair"].shape[0] - 3))
    if lows:
        low = float(np.median([a for a, _ in lows]))                                # below the head centre, metres
        rep["hem_below_centre_cm"], rep["hem_cut_by_photo"] = round(100 * low, 1), bool(np.mean([b for _, b in lows]) > 0.5)
        over = 100 * (low + 0.13)                                                   # from the crown over the back of the head
        fields.update(lengthSideCm=round(float(np.clip(max(100 * low + 5, 8), 8, 70)), 1), lengthBackCm=round(float(np.clip(max(100 * low + 6, 8), 8, 70)), 1),
                      lengthTopCm=round(float(np.clip(over, 10, 75)), 1), cutEnabled=not rep["hem_cut_by_photo"], cutFrontDropCm=0.0,
                      cutHeightCm=round(float(np.clip(100 * (head.C[1] - low - _chin_y(head)) - 0.3, -60, 10)), 1))
    part = parting(flow[..., 0], head.el[::FINE], head.az[::FINE])
    if part:
        fields.update(part=part[0], partOffset=part[1])
        rep["part"] = list(part)
    vis = [float(np.isin(o["L"], EARS).sum()) / o["m_px"] ** 2 for v, o in zip(views, obs) if v.get("around") and v["name"] != "back"]
    if vis:                                                                        # an ear seen whole measures ~14 cm^2
        fields["tuckBehindEars"] = bool(np.median(vis) > 0.0009)
        rep["ear_seen_cm2"] = round(1e4 * float(np.median(vis)), 1)
    return dens


def _stands_up(head, obs):
    """typical stand-off of the hair outline over the front half of the crown is more than gathered hair has"""
    m = (head.el2 > 45) & (head.P[..., 2] > head.C[2]) & (head.anat > 0)
    h = np.concatenate([np.maximum(np.nan_to_num(o["h"]), o["low"])[m & ((o["rim"] > 0.4) | (o["low"] > 0) & (np.abs(o["cosv"]) < 0.2))] for o in obs])
    return len(h) > 20 and float(np.median(h)) > 0.017


def find_bun(head, views, obs, rep):
    """gathered hair standing well off the head: its outline blobs in the photos, joined to one place in space"""
    if any(cut or a > 0.135 for a, cut in hair_low(head, views, obs)):     # hair hangs below it (a back photo shows it): a tail
        return None
    rays = []
    for v, o in zip(views, obs):
        H, W = o["L"].shape
        k = 0.5
        ids = head.P[(head.el2 > -10)] + head.n[(head.el2 > -10)] * 0.024                # the head with a usual layer of hair
        q, _ = v["project"](ids.reshape(-1, 3))
        m = np.zeros((int(H * k), int(W * k)), np.uint8)
        cv2.fillConvexPoly(m, cv2.convexHull(np.round(q * k).astype(np.int32)), 1)
        q, _ = v["project"](head.V)
        blob = (cv2.resize(o["hair"], (m.shape[1], m.shape[0]), interpolation=cv2.INTER_NEAREST) > 0) & (m == 0)
        ear_y = v["project"](head.C[None])[0][0, 1] * k
        blob[int(np.clip(ear_y, 0, m.shape[0])):] = False
        r = max(2, int(0.006 * o["m_px"] * k))
        blob = cv2.morphologyEx(blob.astype(np.uint8), cv2.MORPH_OPEN, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * r + 1,) * 2))
        nlab, _, st, cen = cv2.connectedComponentsWithStats(blob)
        if nlab < 2:
            continue
        i = 1 + int(np.argmax(st[1:, cv2.CC_STAT_AREA]))
        area = st[i, cv2.CC_STAT_AREA] / (o["m_px"] * k) ** 2
        if area < 0.0006:                                                          # smaller than 25 x 25 mm
            continue
        cut = st[i, cv2.CC_STAT_TOP] <= 1 or st[i, cv2.CC_STAT_LEFT] <= 1 or st[i, cv2.CC_STAT_LEFT] + st[i, cv2.CC_STAT_WIDTH] >= m.shape[1] - 1
        rays.append((v, cen[i] / k, area, bool(cut)))
    if len(rays) < 1:
        return None
    # least squares over places near the head: the reprojection of the blob centres
    A, E, R = np.meshgrid(np.radians(np.arange(-180, 180, 6)), np.radians(np.arange(0, 91, 6)), np.arange(0.10, 0.185, 0.01), indexing="ij")
    X = head.C + np.stack([np.sin(A) * np.cos(E), np.sin(E), np.cos(A) * np.cos(E)], -1).reshape(-1, 3) * R.reshape(-1, 1)
    err = 0
    for v, cpx, _, _ in rays:
        o_px = np.linalg.norm(v["project"](X)[0] - cpx, axis=1)
        err = err + (o_px / obs[views.index(v)]["m_px"]) ** 2
    if len(rays) == 1:                                                              # one photo gives no depth: over the back of the crown
        err = err + ((A.reshape(-1) % (2 * np.pi) - np.pi) * 0.03) ** 2
    j = int(np.argmin(err))
    d = X[j] - head.C
    area = float(np.median([r[2] for r in rays]))
    radius = float(np.clip(np.sqrt(area / np.pi) * 1.15, 0.018, 0.05))
    if np.sqrt(err[j] / len(rays)) > 0.03:
        return None
    rep["bun_error_mm"] = round(1000 * float(np.sqrt(err[j] / len(rays))), 1)
    return {"kind": "bun", "region": "all", "azimuthDeg": round(float(np.degrees(np.arctan2(d[0], d[2]))), 1),
            "elevationDeg": round(float(np.degrees(np.arcsin(d[1] / np.linalg.norm(d)))), 1), "liftMm": 8.0, "tailLengthCm": 0.0,
            "bunRadiusCm": round(100 * radius, 1)}
