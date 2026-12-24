"""The person's own ears: place, size, tilt, stand-off and outline, fitted to the parsed ears of the photographs.

FLAME's identity space hardly varies the ear and the face fit never looks at it. Here each auricle moves as a whole about its
attachment (shift, two scales, tilt, stand-off from the head), then its outline follows the photographed one with a smooth
residual. Fold shape inside the outline stays the model's: outlines carry no information about it. An ear covered by hair or
seen in no photo takes the other one's proportions; with none seen, nothing changes.

Only shape corrections that the photos agree on are kept: the fit is refused when it does not bring the outlines closer."""
from __future__ import annotations

import os

import cv2
import numpy as np

from photo_stereo import raster

MODE = os.environ.get("CC_PHOTO_EARS", "on").strip().lower()       # on | off
HAIR, SKIN, EARS = 17, 1, (7, 8)
NAMES = ("up_mm", "back_mm", "height", "width", "tilt_deg", "standoff_deg")
UNIT = np.array([1e-3, 1e-3, 0.01, 0.01, np.pi / 180, np.pi / 180])
SIGMA = np.array([6.0, 6.5, 11.0, 12.0, 8.0, 14.0])                # prior spread in those units (per cent for the scales)
LOW = np.array([-15.0, -16.0, -26.0, -20.0, -18.0, -14.0])
HIGH = np.array([15.0, 14.0, 28.0, 28.0, 18.0, 32.0])
PRIOR = 0.35
CLEAR = 60.0                                                       # weight of staying outside the head
MIN_HEIGHT, MIN_SOLID = 0.045, 0.88
MIN_AREA = 90e-6                                                   # m^2 of ear a photo must show


class Ear:
    def __init__(self, V, F, ids, side):
        self.side, self.ids = side, np.asarray(ids, int)
        X = V[self.ids]
        self.sx = 1.0 if side == "left" else -1.0                                      # +x is the person's left
        inside = np.zeros(len(V), bool)
        inside[self.ids] = True
        nf = inside[F].sum(1)
        self.faces = np.nonzero(nf >= 2)[0]
        ring = np.unique(F[(nf > 0) & (nf < 3)])
        ring = ring[inside[ring]]                                                       # the attachment: ear vertices beside the head
        self.c = V[ring].mean(0)
        self.front = np.array([self.c[0], self.c[1], np.percentile(V[ring][:, 2], 90)])    # hinge of the stand-off
        # the ear moves as one piece; the skin around it slides along and fades out over 32 mm
        from scipy.spatial import cKDTree
        d = cKDTree(V[ring]).query(V)[0]
        out = np.clip(1 - d / 0.032, 0, 1)
        lateral = np.sign(V[:, 0] - 0) == self.sx
        self.w = np.where(inside, 1.0, out * out * (3 - 2 * out)) * lateral
        self.near = np.nonzero(self.w > 0)[0]
        n = np.zeros_like(V)
        t = np.cross(V[F[:, 1]] - V[F[:, 0]], V[F[:, 2]] - V[F[:, 0]])
        for k in range(3):
            np.add.at(n, F[:, k], t)
        self.vn = n / (np.linalg.norm(n, axis=1, keepdims=True) + 1e-12)
        self.slide = np.where(inside, 0.0, np.clip(d / 0.008, 0, 1))[self.near, None]         # 1 = only along the head's surface
        self.size = np.ptp(X, axis=0)
        # the free part must stay outside the head: its clearance above the skin beside the ear
        self.free = self.ids[d[self.ids] > 0.005]
        skin = np.unique(F[~inside[F].any(1)])
        self.skin = skin[(np.linalg.norm(V[skin] - self.c, axis=1) < 0.06) & (V[skin][:, 0] * self.sx > 0)]
        self.F = F
        self.room = np.minimum(self.clearance(V)[0], 0.003)

    def clearance(self, V):
        """height of the free ear vertices above the head's skin (metres), and the skin's outward direction there"""
        from scipy.spatial import cKDTree
        S = V[self.skin]
        d, j = cKDTree(S).query(V[self.free], k=6)
        w = 1 / (d + 1e-3) ** 2
        w /= w.sum(1, keepdims=True)
        n = np.einsum("nk,nkc->nc", w, self.vn[self.skin][j])
        n /= np.linalg.norm(n, axis=1, keepdims=True) + 1e-12
        return np.einsum("nc,nc->n", V[self.free] - np.einsum("nk,nkc->nc", w, S[j]), n), n

    def lift(self, V, rounds=4):
        """V with free ear vertices that sank toward the head pushed out again, smoothly"""
        V = V.copy()
        for _ in range(rounds):
            h, n = self.clearance(V)
            push = np.maximum(self.room - h, 0)
            if push.max(initial=0) < 2e-4:
                break
            X = V[self.free]
            G = np.exp(-((X[:, None] - X[None]) ** 2).sum(2) / (2 * 0.006 ** 2))
            V[self.free] += 1.4 * (G @ push / G.sum(1))[:, None] * n
        return V

    def move(self, V, q):
        """V with the ear changed by q (NAMES units)"""
        up, back, sy, sz, tilt, off = np.asarray(q, float) * UNIT
        k = self.near
        X = V[k] - self.c
        Y = X * [1 + 0.5 * (sy + sz) * 0.5, 1 + sy, 1 + sz]
        a = tilt                                                                        # + = the top leans back
        Y = np.stack([Y[:, 0], Y[:, 1] * np.cos(a) + Y[:, 2] * np.sin(a), Y[:, 2] * np.cos(a) - Y[:, 1] * np.sin(a)], 1)
        h = self.front - self.c
        Z = Y - h
        b = off * self.sx                                                               # + = stands further off the head
        Y = h + np.stack([Z[:, 0] * np.cos(b) - Z[:, 2] * np.sin(b), Z[:, 1], Z[:, 2] * np.cos(b) + Z[:, 0] * np.sin(b)], 1)
        out = V.copy()
        D = Y + [0, up, -back] - X
        out[k] += self.w[k, None] * (D - self.slide * np.einsum("nc,nc->n", D, self.vn[k])[:, None] * self.vn[k])
        return out


def contour(mask):
    """boundary pixels of a mask: (n, 2) x, y"""
    e = mask & (cv2.erode(mask.astype(np.uint8), np.ones((3, 3), np.uint8)) == 0)
    y, x = np.nonzero(e)
    return np.stack([x, y], 1).astype(np.float64)


class Seen:
    """one ear in one photo: a crop with the photographed outline that is a real edge of the ear"""

    def __init__(self, view, V, F, ear):
        self.view, self.ear = view, ear
        lab = view["parse"]
        self.ok = False
        e = view["eye"] - V[ear.ids].mean(0)
        if e[0] * ear.sx / np.linalg.norm(e) < -0.25:                                   # the far side of the head
            return
        px, z = view["project"](V)
        ex = px[ear.ids]
        m_px = float(np.ptp(ex[:, 1]) / max(np.ptp(V[ear.ids][:, 1]), 1e-6))
        c = ex.mean(0)
        r = 0.060 * m_px
        self.k = min(1.0, 160.0 / r)                                                    # crop 320 px wide at most
        x0, y0 = np.floor(c - r).astype(int)
        x1, y1 = np.ceil(c + r).astype(int)
        self.o = np.array([x0, y0], float)
        pad = cv2.copyMakeBorder(lab, max(0, -y0), max(0, y1 - lab.shape[0]), max(0, -x0), max(0, x1 - lab.shape[1]), cv2.BORDER_CONSTANT, value=255)
        crop = pad[y0 + max(0, -y0):y1 + max(0, -y0), x0 + max(0, -x0):x1 + max(0, -x0)]
        if min(crop.shape) < 20:
            return
        self.wh = (int(crop.shape[1] * self.k), int(crop.shape[0] * self.k))
        L = cv2.resize(crop, self.wh, interpolation=cv2.INTER_NEAREST)
        self.mpp = m_px * self.k                                                        # crop px per metre
        m = np.isin(L, EARS).astype(np.uint8)
        n, lb, st, cen = cv2.connectedComponentsWithStats(m)
        if n < 2:
            return
        # the piece near the model's ear
        i = 1 + int(np.argmax(st[1:, cv2.CC_STAT_AREA] / (1 + (np.linalg.norm(cen[1:] - np.array(self.wh) / 2, axis=1) / (0.02 * self.mpp)) ** 2)))
        self.mask = cv2.morphologyEx((lb == i).astype(np.uint8), cv2.MORPH_OPEN, np.ones((3, 3), np.uint8)) > 0
        self.area = self.mask.sum() / self.mpp ** 2
        if self.area < MIN_AREA or np.linalg.norm(cen[i] - np.array(self.wh) / 2) > 0.035 * self.mpp:
            return
        q = contour(self.mask)
        # a mask shorter than any adult ear, or with a bite out of it, is a parsing failure or an ear half under hair
        hull = cv2.contourArea(cv2.convexHull(q.astype(np.float32)))
        self.height, self.solid = float(np.ptp(q[:, 1]) / self.mpp), float(self.mask.sum() / max(hull, 1.0))
        if self.height < MIN_HEIGHT or self.solid < MIN_SOLID:
            return
        g = cv2.GaussianBlur(self.mask.astype(np.float32), (0, 0), 0.0022 * self.mpp)
        gx, gy = cv2.Sobel(g, cv2.CV_32F, 1, 0), cv2.Sobel(g, cv2.CV_32F, 0, 1)
        qi = q.astype(int)
        n = np.stack([gx[qi[:, 1], qi[:, 0]], gy[qi[:, 1], qi[:, 0]]], 1)
        n /= np.linalg.norm(n, axis=1, keepdims=True) + 1e-9                             # into the ear
        # only the free rim is an outline: toward the face the ear runs into the cheek and the label border is vague;
        # against hair it may be covered; at the photo's edge it is cut off
        c0 = V[ear.ids].mean(0)
        f = view["project"](np.stack([c0, c0 + [-0.012 * ear.sx, 0, 0.016]]))[0]
        f = (f[1] - f[0]) / (np.linalg.norm(f[1] - f[0]) + 1e-9)
        self.face = f
        r = max(2, int(0.002 * self.mpp))
        near = lambda lbls: cv2.dilate(np.isin(L, lbls).astype(np.uint8), np.ones((2 * r + 1,) * 2, np.uint8))[qi[:, 1], qi[:, 0]] > 0
        w = np.clip(0.9 - 1.5 * np.maximum(-(n @ f), 0), 0, 1) / 0.9
        w[near((HAIR,))] *= 0.4
        cut = near((255,))
        w[cut] = 0.0
        self.cut = q[cut][:: max(1, int(cut.sum()) // 40)]                               # the ear goes on beyond the photo here
        if (w > 0.2).sum() < 0.02 * self.mpp:                                            # less than ~2 cm of rim
            return
        step = max(1, len(q) // 160)
        self.q, self.qw, self.qn = q[::step], w[::step], n[::step]
        self.hidden = L == 255
        self.faces = np.nonzero((np.linalg.norm(V[F].mean(1) - V[ear.ids].mean(0), axis=1) < 0.065))[0]
        flag = np.zeros(len(F), bool)
        flag[ear.faces] = True
        self.isear = flag[self.faces]
        self.F = F[self.faces]
        from scipy.spatial import cKDTree
        self.tree = cKDTree(self.q[self.qw > 0.05])
        self.ok = True

    def render(self, V):
        px, z = self.view["project"](V)
        tri, bar = raster((px - self.o) * self.k, z, self.F, *self.wh)
        self.tri, self.bar = tri, bar
        self.dep = np.where(tri >= 0, (z[self.F[np.maximum(tri, 0)]] * bar).sum(2), 1e9)
        return (tri >= 0) & self.isear[np.maximum(tri, 0)]

    def rim(self, V):
        """outline pixels where the auricle ends in front of something farther away"""
        m = self.render(V)
        p = contour(m)
        if not len(p):
            return p
        r = max(2, int(round(0.0016 * self.mpp)))
        i = p.astype(int)
        far = cv2.dilate(np.where(m, 0, self.dep).astype(np.float32), np.ones((2 * r + 1,) * 2, np.uint8))
        keep = far[i[:, 1], i[:, 0]] > self.dep[i[:, 1], i[:, 0]] + 0.004
        g = cv2.GaussianBlur(m.astype(np.float32), (0, 0), 0.0022 * self.mpp)
        n = np.stack([cv2.Sobel(g, cv2.CV_32F, 1, 0)[i[:, 1], i[:, 0]], cv2.Sobel(g, cv2.CV_32F, 0, 1)[i[:, 1], i[:, 0]]], 1)
        n /= np.linalg.norm(n, axis=1, keepdims=True) + 1e-9
        return p[keep & (-(n @ self.face) < 0.5)]

    def error(self, V):
        from scipy.spatial import cKDTree
        p = self.rim(V)
        if len(p) < 10:
            return 10.0
        d = cKDTree(p).query(self.q)[0] * 1e3 / self.mpp
        return float(np.average(d, weights=self.qw))

    def iou(self, V):
        m = self.render(V) & ~self.hidden
        return float((m & self.mask).sum() / max((m | self.mask).sum(), 1))


def _pairs(s, V):
    """matched outline points: mesh face, barycentrics, photographed place (photo px) and outline normal there, weight"""
    from scipy.spatial import cKDTree
    p = s.rim(V)
    if len(p) < 15:
        return None
    d1, j1 = cKDTree(p).query(s.q)
    vis = ~s.hidden[p[:, 1].astype(int), p[:, 0].astype(int)]
    k2 = np.nonzero(vis)[0][:: max(1, vis.sum() // 120)]
    qv = s.q[s.qw > 0.05]
    d2, j2 = s.tree.query(p[k2])
    a, b = np.r_[p[j1], p[k2]], np.r_[s.q, qv[j2]]
    w = np.r_[s.qw, 0.6 * s.qw[s.qw > 0.05][j2]] / np.r_[np.full(len(s.q), len(s.q)), np.full(len(k2), max(len(k2), 1))]
    e = np.zeros((0, 2))
    if len(s.cut):                                                                   # the model must reach the photo's edge there
        m = s.tri >= 0
        m &= s.isear[np.maximum(s.tri, 0)]
        c = s.cut.astype(int)
        e = s.cut[~m[c[:, 1], c[:, 0]]]
    i = a.astype(int)
    d = b - a
    # distance across the photographed outline counts, sliding along it is free (a little kept for stability)
    n = np.concatenate([s.qn, s.qn[s.qw > 0.05][j2]])
    if len(e):
        j = cKDTree(p).query(e)[1]
        i = np.r_[i, p[j].astype(int)]
        de = e - p[j]
        d, w = np.r_[d, de], np.r_[w, np.full(len(e), 1.0 / len(s.cut))]
        n = np.r_[n, de / (np.linalg.norm(de, axis=1, keepdims=True) + 1e-9)]
    return s.F[s.tri[i[:, 1], i[:, 0]]], s.bar[i[:, 1], i[:, 0]], d / s.k, n, w


def _solve(V, sides, q0, iters=14, mean=np.zeros(6), tight=1.0):
    """six numbers shared by the given [(ear, its photos)], mirrored; mean / tight: where the prior sits and how much narrower than SIGMA it is"""
    q = np.array(q0, float)
    S = SIGMA / tight
    step = np.eye(6) * [0.5, 0.5, 1.0, 1.0, 1.0, 1.0]
    best, stale = (np.inf, q), 0
    for it in range(iters + 1):
        score = sum(s.error(ear.move(V, q)) for ear, seen in sides for s in seen) + 0.05 * float(np.sum(((q - mean) / S) ** 2))
        best, stale = ((score, q), 0) if score < best[0] - 1e-3 else (best, stale + 1)
        if stale > 3 or it == iters:                                                     # one photo leaves directions free to drift
            break
        A, g = np.diag(1.0 / S ** 2) * PRIOR, -(q - mean) / S ** 2 * PRIOR
        for ear, seen in sides:
            X = ear.move(V, q)
            dX = [(ear.move(V, q + e) - X) / e.max() for e in step]
            for s in seen:
                m = _pairs(s, X)
                if m is None:
                    continue
                f, bar, d, n, w = m
                P = np.einsum("nk,nkc->nc", bar, X[f])
                p0 = s.view["project"](P)[0]
                J = np.stack([s.view["project"](P + np.einsum("nk,nkc->nc", bar, D[f]) * 0.2)[0] - p0 for D in dX], 2) / 0.2      # n x 2 x 6, photo px per unit
                mm = 1e3 * s.k / s.mpp                                                          # mm per photo px
                for dirn, share in ((n, 1.0), (np.stack([-n[:, 1], n[:, 0]], 1), 0.15)):
                    r, Jr = (d * dirn).sum(1) * mm, np.einsum("nc,nck->nk", dirn, J) * mm
                    h = w * share / np.sqrt(1 + (r / 3.0) ** 2) * s.weight / 1.5 ** 2 * 10
                    A = A + (Jr * h[:, None]).T @ Jr
                    g = g + Jr.T @ (h * r)
            h, up = ear.clearance(X)
            low = np.maximum(ear.room - h, 0) * 1e3                                              # mm sunk toward the head
            Jr = np.stack([np.einsum("nc,nc->n", D[ear.free], up) for D in dX], 1) * 1e3
            A = A + (Jr * (low > 0)[:, None]).T @ Jr * CLEAR / len(low)
            g = g + Jr.T @ low * CLEAR / len(low)
        dq = np.linalg.solve(A, g)
        dq = np.clip(dq, -0.6 * SIGMA, 0.6 * SIGMA)
        q = np.clip(q + dq, LOW, HIGH)
        if np.abs(dq / SIGMA).max() < 0.01:
            break
    return best[1]


def _outline(V, F, ear, seen, rounds=2, cap=0.003):
    """what is left of the outline mismatch as a smooth displacement of the auricle, in the planes of the photos"""
    from scipy.spatial import cKDTree
    for _ in range(rounds):
        P, D, W = [], [], []
        for s in seen:
            p = s.rim(V)
            if len(p) < 15:
                continue
            tr = cKDTree(p)
            d, j = tr.query(s.q)
            ok = (s.qw > 0.35) & (d / s.mpp < 0.009)
            i = p[j[ok]].astype(int)
            f, b = s.F[s.tri[i[:, 1], i[:, 0]]], s.bar[i[:, 1], i[:, 0]]
            X = np.einsum("nk,nkc->nc", b, V[f])
            # image displacement -> metres in the plane facing the camera
            e = 1e-3 * np.eye(3)
            p0 = s.view["project"](X)[0]
            J = np.stack([(s.view["project"](X + e[k])[0] - p0) / 1e-3 for k in range(3)], 2)        # n x 2 x 3
            dx = (s.q[ok] - i) / s.k
            P.append(X)
            D.append(np.einsum("nij,nj->ni", np.linalg.pinv(J), dx))
            W.append(np.ones(len(X)) * abs(s.weight))
        if not P or sum(map(len, P)) < 15:
            return V
        P, D, W = np.concatenate(P), np.concatenate(D), np.concatenate(W)
        k = ear.near
        G = np.exp(-((V[k][:, None] - P[None]) ** 2).sum(2) / (2 * 0.009 ** 2)) * W
        # where outline points are dense their mean counts; far from any the displacement fades
        d = G @ D / (G.sum(1, keepdims=True) + 1.5)
        n = np.linalg.norm(d, axis=1, keepdims=True)
        d *= np.minimum(1, cap / np.maximum(n, 1e-9))
        V = V.copy()
        V[k] += 0.8 * ear.w[k, None] * d
    return V


def fit(V, F, ids_left, ids_right, views, log=print):
    """V, F: FLAME head (metres); views: [{"name", "parse", "project", "eye"}]. Returns (V with the person's ears, report)."""
    rep = {"accepted": False, "sides": {}}
    if MODE == "off":
        rep["reason"] = "switched off"
        return V, rep
    V = np.asarray(V, np.float64)
    ears = {s: Ear(V, F, i, s) for s, i in (("left", ids_left), ("right", ids_right))}
    sol, seen_all = [], {}
    for s, ear in ears.items():
        seen = []
        for v in views:
            if v.get("parse") is None:
                continue
            o = Seen(v, V, F, ear)
            if o.ok:
                o.weight = 1.0
                seen.append(o)
        seen_all[s] = seen
        if not seen:
            rep["sides"][s] = {"photos": []}
            continue
        sol.append(s)
    if not sol:
        rep["reason"] = "no ear usable in the photos"
        return V, rep
    # a person's two ears are nearly mirror images, and a front photo cannot tell how far back an ear sits: what all photos
    # say about both comes first, then each ear is refitted around it
    pair = [(ears[s], seen_all[s]) for s in sol]
    both = min((_solve(V, pair, q0) for q0 in ([0] * 6, [0, 0, 5, 5, 0, 12])),
               key=lambda q: sum(o.error(e.move(V, q)) for e, seen in pair for o in seen) + 0.05 * np.sum((q / SIGMA) ** 2))
    out = V
    for s, ear in ears.items():
        seen = seen_all[s]
        if s in sol:
            q, src = _solve(V, [(ear, seen)], both, mean=both, tight=2.5), "photos"
        else:
            q, src = both, "the other ear"
        X = ear.lift(_outline(ear.move(out, q), F, ear, seen) if seen else ear.move(out, q))
        r = rep["sides"][s] = {"from": src, "photos": [o.view["name"] for o in seen], **{n: round(float(x), 1) for n, x in zip(NAMES, q)}}
        if seen:
            before, after = np.mean([o.error(V) for o in seen]), np.mean([o.error(X) for o in seen])
            r.update(outline_mm=[round(float(before), 2), round(float(after), 2)], iou=[round(float(np.mean([o.iou(V) for o in seen])), 3), round(float(np.mean([o.iou(X) for o in seen])), 3)])
            if after > 0.9 * before and after > 1.0:
                r["kept_model"] = True
                continue
        out = X
        rep["accepted"] = True
    log(f"ears: {rep}")
    return out, rep
