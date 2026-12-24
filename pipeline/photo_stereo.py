"""Face shape measured from the skin itself: dense stereo between overlapping photos of one person.

The learned identity prior (identity_prior.py) guesses a face shape from what a person looks like. Two photos from
different directions hold more: pores, freckles and creases seen in both can be triangulated. This module
  1. warps one photo onto the other through the current head, so that only the head's error is left as image motion;
  2. measures that motion densely (DIS optical flow; forward-backward, correlation and visibility checks);
  3. solves cameras, focal lengths, a small expression per photo and the shared FLAME identity in one robust
     Gauss-Newton problem, regularised toward the learned prior;
  4. repeats with the improved head.
No calibration, ground truth or network is used. Photos may be taken one after another: each has its own expression.

numpy + OpenCV only. Conventions: FLAME metres, +y up, +z out of the face; camera x right, y down, z forward;
principal point at the image centre."""
from __future__ import annotations

import os
import time
from dataclasses import dataclass, field

import cv2
import numpy as np

SCHEMA = "cc_photo_stereo_v1"
MODE = os.environ.get("CC_PHOTO_STEREO", "on").strip().lower()        # on | off
FACE_PX = 420.0            # working resolution: nasion-to-chin height in pixels
ROUNDS = 5                 # match / solve rounds
GN_ITERS = 8               # Gauss-Newton steps per round
N_EXPR = 10                # expression components per photo (+ 1 linearised jaw opening)
SIGMA_SURF_MM = 0.6        # surface residual scale
SIGMA_EPI_PX = 0.5         # reprojection residual scale (working pixels)
SIGMA_LMK = 0.030          # landmark residual scale, in face heights
N_EFF = 250.0              # effective number of independent matches per photo pair (neighbours are correlated)
LAMBDA_ID = 0.4            # ridge of the identity toward the prior, per unit coefficient
LAMBDA_EX = 1.0            # ridge of each photo's expression
SIGMA_ANCHOR_MM = 3.0      # how far the unmeasured back of the head and the neck may leave the prior
MAX_MATCH = 700            # matches per pair used by the solver
SIGMA_LOG_F = 0.5          # focal-length prior (log units) around 2.5 x the image size
INNER = np.r_[17:31, 36:48]                                             # iBUG points with a stable meaning: brows, nose line, eyes


def rodrigues(r):
    return cv2.Rodrigues(np.asarray(r, np.float64))[0]


@dataclass
class View:
    """One photo. gray at working resolution; lms = iBUG 68 points in working pixels (or None); yaw = rough head yaw."""
    name: str
    gray: np.ndarray
    lms: np.ndarray | None
    scale: float                              # working px per photo px
    x: np.ndarray = field(default=None)       # log f, rotation vector, translation
    psi: np.ndarray = field(default=None)

    @property
    def c(self):
        return np.array([self.gray.shape[1] / 2.0, self.gray.shape[0] / 2.0])


def cam_apply(x, c, X):
    q = X @ rodrigues(x[1:4]).T + x[4:7]
    return np.exp(x[0]) * q[..., :2] / q[..., 2:] + c


def cam_rays(x, c, p):
    R = rodrigues(x[1:4])
    d = np.c_[(p - c) / np.exp(x[0]), np.ones(len(p))] @ R
    return -x[4:7] @ R, d / np.linalg.norm(d, axis=1, keepdims=True)


def raster(P, z, F, w, h, chunk=1_500_000):
    """z-buffer of the triangles (P pixels, z depth): triangle index (-1 = empty) and perspective-correct barycentrics.
    Front faces only. Every pixel of every bounding box is tested in array form, in chunks."""
    tri = np.full(h * w, -1, np.int32)
    dep = np.full(h * w, np.inf, np.float32)
    bar = np.zeros((h * w, 3), np.float32)
    T = P[F]
    A = (T[:, 1, 0] - T[:, 0, 0]) * (T[:, 2, 1] - T[:, 0, 1]) - (T[:, 2, 0] - T[:, 0, 0]) * (T[:, 1, 1] - T[:, 0, 1])
    ok = (A < -1e-9) & (z[F].min(1) > 1e-6) & np.isfinite(T).all((1, 2))
    T, ids = T[ok], np.nonzero(ok)[0]
    lo = np.maximum(np.ceil(T.min(1) - 0.5 - 1e-6), 0).astype(np.int64)                      # pixel centres are at + 0.5
    hi = np.minimum(np.floor(T.max(1) - 0.5 + 1e-6), [w - 1, h - 1]).astype(np.int64)
    n = np.maximum(hi - lo + 1, 0)
    cnt = n[:, 0] * n[:, 1]
    T, ids, lo, n, cnt = T[cnt > 0], ids[cnt > 0], lo[cnt > 0], n[cnt > 0], cnt[cnt > 0]
    if len(ids) == 0:
        return tri.reshape(h, w), bar.reshape(h, w, 3)
    iz, A = 1.0 / z[F[ids]], A[ids]
    cuts = np.searchsorted(np.cumsum(cnt), np.arange(0, cnt.sum() + chunk, chunk))
    for s0, s1 in zip(cuts[:-1], np.maximum(cuts[1:], cuts[:-1] + 1)):
        if s0 >= len(ids):
            break
        c = cnt[s0:s1]
        k = np.repeat(np.arange(s0, s0 + len(c)), c)
        j = np.arange(len(k)) - np.repeat(np.cumsum(c) - c, c)
        x, y = lo[k, 0] + j % n[k, 0], lo[k, 1] + j // n[k, 0]
        X, Y = x + 0.5, y + 0.5
        t = T[k]
        w0 = ((t[:, 1, 0] - X) * (t[:, 2, 1] - Y) - (t[:, 2, 0] - X) * (t[:, 1, 1] - Y)) / A[k]
        w1 = ((t[:, 2, 0] - X) * (t[:, 0, 1] - Y) - (t[:, 0, 0] - X) * (t[:, 2, 1] - Y)) / A[k]
        w2 = 1.0 - w0 - w1
        s = (w0 >= -1e-6) & (w1 >= -1e-6) & (w2 >= -1e-6)
        k, q = k[s], y[s] * w + x[s]
        b = np.stack([w0[s], w1[s], w2[s]], 1) * iz[k]
        d = 1.0 / np.maximum(b.sum(1), 1e-12)
        o = np.lexsort((d, q))                                                    # nearest first within each pixel
        first = o[np.r_[True, q[o][1:] != q[o][:-1]]] if len(o) else o
        first = first[d[first] < dep[q[first]]]
        dep[q[first]], tri[q[first]], bar[q[first]] = d[first], ids[k[first]], b[first] * d[first, None]
    return tri.reshape(h, w), bar.reshape(h, w, 3)


def vertex_normals(V, F):
    n = np.cross(V[F[:, 1]] - V[F[:, 0]], V[F[:, 2]] - V[F[:, 0]])
    N = np.stack([sum(np.bincount(F[:, k], n[:, c], len(V)) for k in range(3)) for c in range(3)], 1)
    return N / (np.linalg.norm(N, axis=1, keepdims=True) + 1e-12)


def local_contrast(g):
    g = g.astype(np.float32)
    a = cv2.GaussianBlur(g, (0, 0), 12)
    s = np.sqrt(cv2.GaussianBlur((g - a) ** 2, (0, 0), 16)) + 3.0
    return np.clip(128 + 45 * (g - a) / s, 0, 255).astype(np.uint8)


def render_view(v, V, F):
    q = V @ rodrigues(v.x[1:4]).T + v.x[4:7]
    return raster(np.exp(v.x[0]) * q[:, :2] / q[:, 2:] + v.c, q[:, 2], F, v.gray.shape[1], v.gray.shape[0])


def match(va, vb, Va, Vb, F, rend_a, rend_b, step=5, max_flow=45.0):
    """Dense matches of view a in view b through the head. Va / Vb: the head with each photo's own expression."""
    tri, bar = rend_a
    h = tri >= 0
    N = vertex_normals(Va, F)

    def field3(A):
        out = np.zeros(tri.shape + (3,))
        out[h] = (A[F[tri[h]]] * bar[h][..., None]).sum(1)
        return out
    Sa, Sb, Nn = field3(Va), field3(Vb), field3(N)
    Nn /= np.linalg.norm(Nn, axis=2, keepdims=True) + 1e-12
    pb = np.full(tri.shape + (2,), -1e4, np.float32)
    pb[h] = cam_apply(vb.x, vb.c, Sb[h])

    def facing(v):
        d = (-v.x[4:7] @ rodrigues(v.x[1:4])) - Sa
        return (d * Nn).sum(2) / (np.linalg.norm(d, axis=2) + 1e-12)
    # visible in b: b's own z-buffer shows (nearly) the same surface point there
    q = np.round(pb[h] - 0.5).astype(int)
    tb, bb = rend_b
    inside = (q[:, 0] >= 0) & (q[:, 0] < tb.shape[1]) & (q[:, 1] >= 0) & (q[:, 1] < tb.shape[0])
    t = np.full(len(q), -1)
    t[inside] = tb[q[inside, 1], q[inside, 0]]
    near = np.zeros(len(q), bool)
    s = t >= 0
    near[s] = np.linalg.norm((Vb[F[t[s]]] * bb[q[s, 1], q[s, 0]][..., None]).sum(1) - Sb[h][s], axis=1) < 0.006
    vis = np.zeros(tri.shape, bool)
    vis[h] = near
    vis &= (facing(va) > 0.25) & (facing(vb) > 0.25)
    A = va.gray.copy()
    B = cv2.remap(vb.gray, pb[..., 0] - 0.5, pb[..., 1] - 0.5, cv2.INTER_LINEAR)
    B[~h] = A[~h]
    A, B = local_contrast(A), local_contrast(B)
    dis = cv2.DISOpticalFlow_create(cv2.DISOPTICAL_FLOW_PRESET_MEDIUM)
    dis.setFinestScale(0)
    dis.setPatchSize(12)
    dis.setPatchStride(4)
    u, back = dis.calc(A, B, None), dis.calc(B, A, None)
    yy, xx = np.mgrid[0:tri.shape[0], 0:tri.shape[1]].astype(np.float32)
    fb = np.linalg.norm(u + cv2.remap(back, xx + u[..., 0], yy + u[..., 1], cv2.INTER_LINEAR), axis=2)
    a_, b_ = A.astype(np.float32), cv2.remap(B, xx + u[..., 0], yy + u[..., 1], cv2.INTER_LINEAR).astype(np.float32)

    def G(x):
        return cv2.GaussianBlur(x, (0, 0), 6)
    ma, mb = G(a_), G(b_)
    cc = (G(a_ * b_) - ma * mb) / np.sqrt(np.maximum(G(a_ * a_) - ma ** 2, 0) * np.maximum(G(b_ * b_) - mb ** 2, 0) + 625)
    grid = np.zeros(tri.shape, bool)
    grid[step // 2::step, step // 2::step] = True
    cand = (cv2.erode(vis.astype(np.uint8), np.ones((9, 9), np.uint8)) > 0) & grid
    good = cand & (fb < 1.0) & (cc > 0.55) & (np.linalg.norm(u, axis=2) < max_flow)
    y, x = np.nonzero(good)
    if len(y) == 0:
        return None
    p2 = (np.c_[x, y] + u[y, x]).astype(np.float32)
    pbm = np.stack([cv2.remap(pb[..., k], p2[:, :1], p2[:, 1:], cv2.INTER_LINEAR)[:, 0] for k in (0, 1)], 1).astype(np.float64)
    # stereo angle at the surface point
    return {"a": np.c_[x + 0.5, y + 0.5].astype(np.float64), "b": pbm, "w": np.clip((cc[y, x] - 0.55) / 0.3, 0.1, 1.0),
            "face": tri[y, x], "bary": bar[y, x], "n": Nn[y, x], "flow": np.linalg.norm(u[y, x], axis=1),
            "coverage": float(good.sum() / max(1, cand.sum())), "visible": int(cand.sum())}


def triangulate(xa, ca, xb, cb, a, b, shift):
    """midpoint of the two viewing rays, in photo a's head frame; shift = the point's expression offset in photo b"""
    oa, da = cam_rays(xa, ca, a)
    ob, db = cam_rays(xb, cb, b)
    w = ob - shift - oa
    n = np.cross(da, db)
    nn = (n * n).sum(1) + 1e-12
    ta, tb = (np.cross(w, db) * n).sum(1) / nn, (np.cross(w, da) * n).sum(1) / nn
    return 0.5 * (oa + ta[:, None] * da + oa + w + tb[:, None] * db), np.degrees(np.arcsin(np.sqrt(np.clip(nn, 0, 1))))


def expression_basis(expr_dirs, weights_jaw, jaw_joint, vt):
    """(V, 3, N_EXPR + 1): FLAME expression directions and the jaw opening linearised per 5 degrees"""
    r = vt - jaw_joint
    jaw = weights_jaw[:, None] * np.cross(np.array([np.radians(5.0), 0, 0])[None], r)
    return np.concatenate([expr_dirs[:, :, :N_EXPR], jaw[:, :, None]], 2)


def unmeasured(vt, n=300):
    """vertices no photo of a face measures: the skull behind the ears, the crown and the lower neck"""
    k = np.nonzero((vt[:, 2] < -0.045) | (vt[:, 1] > 0.10) | (vt[:, 1] < -0.13))[0]
    return k[:: max(1, len(k) // n)]


def init_camera(v, L, yaw_deg):
    """pose from the stable landmarks at a guessed focal length (2.5 x the longer image side)"""
    from scipy.optimize import least_squares
    f = 2.5 * max(v.gray.shape)
    q = v.lms[INNER]
    X = L[INNER]
    span = max(np.ptp(q[:, 1]), 0.4 * np.ptp(q[:, 0]), 10.0)
    z = f * np.ptp(X[:, 1]) / span
    r0 = cv2.Rodrigues(rodrigues([np.pi, 0, 0]) @ rodrigues([0, -np.radians(yaw_deg), 0]))[0].ravel()
    x0 = np.r_[r0, 0.0, 0.0, z]

    def res(x):
        return ((cam_apply(np.r_[np.log(f), x], v.c, X) - q) / span).ravel()
    s = least_squares(res, x0, x_scale=np.r_[.1, .1, .1, .05, .05, .3], loss="soft_l1", f_scale=0.05, max_nfev=80)
    v.x = np.r_[np.log(f), s.x]


def solve(views, pairs, model, c, c0, fh, lam_id=LAMBDA_ID):
    """joint robust Gauss-Newton over every view's camera + expression and the shared identity"""
    vt, S, E, F, lf, lb, anchor = model
    names = list(views)
    nx, ne, K = 7, E.shape[2], S.shape[2]
    nv = nx + ne
    step = np.r_[1e-4, np.full(3, 1e-5), 1e-6, 1e-6, 1e-5, np.full(ne, 1e-3)]
    logf0 = np.log([2.5 * max(views[n].gray.shape) for n in names])
    data = []
    for (i, j), m in pairs.items():
        k = np.linspace(0, len(m["a"]) - 1, min(MAX_MATCH, len(m["a"]))).astype(int)
        f = F[m["face"][k]]
        b = m["bary"][k]
        data.append((i, j, m["a"][k], m["b"][k], m["n"][k], np.sqrt(m["w"][k] / m["w"][k].sum() * N_EFF),
                     np.einsum("nk,nkc->nc", b, vt[f]), np.einsum("nk,nkcm->ncm", b, S[f]), np.einsum("nk,nkcm->ncm", b, E[f])))
    LT, LS, LE = (np.einsum("lk,lk...->l...", lb[INNER], A[F[lf[INNER]]]) for A in (vt, S, E))
    theta = {n: np.r_[views[n].x, views[n].psi] for n in names}
    lam = 1e-3
    Ja = S[anchor].reshape(-1, K) * 1000.0 / SIGMA_ANCHOR_MM * np.sqrt(20.0 / max(len(anchor), 1))
    Ha = Ja.T @ Ja + np.eye(K) * lam_id ** 2

    def pair_res(ta, tb, ca, cb, d):
        _, _, a, b, n, w, T, Sk, Ek = d
        sh = Ek @ (tb[nx:] - ta[nx:])
        P, _ = triangulate(ta[:nx], ca, tb[:nx], cb, a, b, sh)
        surf = ((P - Ek @ ta[nx:]) * n).sum(1) * 1000.0 / SIGMA_SURF_MM            # minus n . (T + Sk c) below
        return np.c_[surf, (cam_apply(ta[:nx], ca, P) - a) / SIGMA_EPI_PX, (cam_apply(tb[:nx], cb, P + sh) - b) / SIGMA_EPI_PX]

    def lmk_res(t, v):
        return (cam_apply(t[:nx], v.c, LT + LS @ c + LE @ t[nx:]) - v.lms[INNER]) / (SIGMA_LMK * fh) / np.sqrt(len(INNER) / 6.0)

    def system(th, c, build):
        n = nv * len(names) + K
        H, g, cost = (np.zeros((n, n)), np.zeros(n), 0.0) if build else (None, None, 0.0)

        def add(cols, J, r):
            H[np.ix_(cols, cols)] += J.T @ J
            g[cols] += J.T @ r
        ic = np.arange(nv * len(names), n)
        for d in data:
            i, j = names.index(d[0]), names.index(d[1])
            ta, tb, ca, cb = th[d[0]], th[d[1]], views[d[0]].c, views[d[1]].c
            r = pair_res(ta, tb, ca, cb, d)
            Js = np.einsum("nc,ncm->nm", d[4], d[7]) * 1000.0 / SIGMA_SURF_MM
            r[:, 0] -= (d[4] * d[6]).sum(1) * 1000.0 / SIGMA_SURF_MM + Js @ c
            e2 = np.c_[r[:, :1] ** 2, (r[:, 1:] ** 2).sum(1, keepdims=True)]
            cost += float((d[5][:, None] ** 2 * np.log1p(e2 / 4.0) * 4.0).sum())
            if not build:
                continue
            w = d[5][:, None] / np.sqrt(1.0 + e2 / 4.0)
            W = np.c_[w[:, :1], np.repeat(w[:, 1:], 4, 1)]
            J = np.zeros((len(r), 5, 2 * nv + K))
            for q in range(nv):
                dt = np.zeros(nv)
                dt[q] = step[q]
                base = r.copy()
                base[:, 0] += (d[4] * d[6]).sum(1) * 1000.0 / SIGMA_SURF_MM + Js @ c
                J[:, :, q] = (pair_res(ta + dt, tb, ca, cb, d) - base) / step[q]
                J[:, :, nv + q] = (pair_res(ta, tb + dt, ca, cb, d) - base) / step[q]
            J[:, 0, 2 * nv:] = -Js
            add(np.r_[nv * i:nv * i + nv, nv * j:nv * j + nv, ic], (J * W[..., None]).reshape(-1, J.shape[2]), (r * W).ravel())
        for i, nme in enumerate(names):
            v, t = views[nme], th[nme]
            if v.lms is not None:
                r = lmk_res(t, v)
                e2 = (r ** 2).sum(1, keepdims=True)
                cost += float((np.log1p(e2 / 4.0) * 4.0).sum())
                if build:
                    w = 1.0 / np.sqrt(1.0 + e2 / 4.0)
                    J = np.stack([(lmk_res(t + np.eye(nv)[q] * step[q], v) - r) / step[q] for q in range(nv)], 2)
                    add(np.arange(nv * i, nv * i + nv), (J * w[..., None]).reshape(-1, nv), (r * w).ravel())
            pr = np.r_[(t[0] - logf0[i]) / SIGMA_LOG_F, LAMBDA_EX * t[nx:]]
            cost += float(pr @ pr)
            if build:
                J = np.zeros((1 + ne, nv))
                J[0, 0] = 1.0 / SIGMA_LOG_F
                J[1:, nx:] = np.eye(ne) * LAMBDA_EX
                add(np.arange(nv * i, nv * i + nv), J, pr)
        # photos of one session usually share a camera: equal focal length per image size, softly
        lf_ = np.array([th[n][0] for n in names]) - logf0
        r = (lf_ - lf_.mean()) / 0.03
        cost += float(r @ r)
        if build:
            cols = np.arange(len(names)) * nv
            add(cols, (np.eye(len(names)) - 1.0 / len(names)) / 0.03, r)
            H[np.ix_(ic, ic)] += Ha
            g[ic] += Ha @ (c - c0)
        cost += float((c - c0) @ Ha @ (c - c0))
        return H, g, cost
    H, g, cost = system(theta, c, True)
    for _ in range(GN_ITERS):
        done = False
        for _try in range(5):
            dg = np.sqrt(np.diag(H)) + 1e-9
            dx = -np.linalg.solve(H / dg[:, None] / dg[None] + lam * np.eye(len(g)), g / dg) / dg
            th2 = {n: theta[n] + dx[nv * i:nv * i + nv] for i, n in enumerate(names)}
            c2 = c + dx[-K:]
            cost2 = system(th2, c2, False)[2]
            if np.isfinite(cost2) and cost2 < cost:
                done = (cost - cost2) < 1e-4 * cost
                theta, c, lam = th2, c2, max(lam / 5, 1e-7)
                break
            lam *= 10
        else:
            break
        if done:
            break
        H, g, cost = system(theta, c, True)
    for n in names:
        views[n].x, views[n].psi = theta[n][:nx], theta[n][nx:]
    return c, cost


# acceptance, from the photos alone. Chosen on 5 development people x 5 photo situations (docs/research/likeness-phase13.md):
# rays of matched skin points stop meeting when the face changed between the photos, and one side alone leaves the
# depth / focal-length ambiguity open.
MAX_REPROJECTION_PX = 0.20
MIN_COVERAGE = 0.45
MAX_EXPRESSION = 2.5
MAX_COEFF_NORM = 26.0
MIN_SIDE_ANGLE = 20.0


def judge(rep, yaw):
    """sets rep["accepted"] and rep["reason"]; yaw = {photo: head yaw in degrees} relative to the front photo"""
    why = rep.get("reason")
    if why is None:
        sides = {np.sign(yaw[p]) for q in rep["pairs"] for p in q["photos"] if abs(yaw[p]) > 12 and q["angle_deg"] >= MIN_SIDE_ANGLE}
        bad = [q for q in rep["pairs"] if q["reprojection_px"] > MAX_REPROJECTION_PX]
        if len(sides) < 2:
            why = "needs a half-turned photo from each side"
        elif bad:
            why = "the face changed between the photos (" + ", ".join("-".join(q["photos"]) for q in bad) + ")"
        elif min(q["coverage"] for q in rep["pairs"]) < MIN_COVERAGE:
            why = "too little skin could be matched"
        elif max(rep["expression_norm"].values()) > MAX_EXPRESSION or rep["coeff_norm"] > MAX_COEFF_NORM:
            why = "the solution is not a plausible face"
    rep["accepted"] = why is None
    if why:
        rep["reason"] = why
    return rep


def refine(photos, prior, model, log=None, rounds=ROUNDS, V_base=None, lam_id=LAMBDA_ID):
    """V_base: solve only cameras and expressions on this fixed head (for the skin of photos the shape cannot use).
    photos: [{"name", "bgr", "lms68" (photo px), "yaw"}], front first. prior: 300 FLAME-2020 generic shape coefficients.
    model: {"vt", "S" (V,3,300), "E" (V,3,100), "F" (without eyeballs), "F_all", "lmk_f", "lmk_b", "w_jaw", "jaw_joint"}.
    Returns {"shape", "views", "report"}; report["accepted"] tells whether the result should be used."""
    t0 = time.perf_counter()
    vt, S, F = model["vt"], model["S"], model["F"]
    c0 = np.asarray(prior, np.float64)
    if V_base is not None:
        vt, S, c0, lam_id = np.asarray(V_base, np.float64), S[:, :, :1], np.zeros(1), 1e4
    E = expression_basis(model["E"], model["w_jaw"], model["jaw_joint"], vt)
    mdl = (vt, S, E, model["F_all"], model["lmk_f"], model["lmk_b"], unmeasured(vt))
    face = np.setdiff1d(np.unique(F), np.nonzero((vt[:, 2] < 0.0) | (vt[:, 1] < -0.09))[0])
    V0 = vt + S @ c0
    L0 = np.einsum("lk,lkc->lc", model["lmk_b"], V0[model["F_all"][model["lmk_f"]]])
    views, yaw = {}, {}
    for p in photos:
        l2 = np.asarray(p["lms68"], np.float64)[:, :2]
        k = min(1.0, FACE_PX / max(np.linalg.norm(l2[8] - l2[27]), 1.0))
        g = cv2.cvtColor(p["bgr"], cv2.COLOR_BGR2GRAY)
        g = cv2.resize(g, (int(round(g.shape[1] * k)), int(round(g.shape[0] * k))), interpolation=cv2.INTER_AREA)
        views[p["name"]] = View(p["name"], g, l2 * k, k, psi=np.zeros(E.shape[2]))
        yaw[p["name"]] = float(p["yaw"])
        init_camera(views[p["name"]], L0, yaw[p["name"]])
    names = list(views)
    order = sorted(names, key=lambda n: yaw[n])
    cand = [(a, b) if abs(yaw[a]) <= abs(yaw[b]) else (b, a) for a, b in zip(order, order[1:]) if 8.0 <= abs(yaw[a] - yaw[b]) <= 75.0]
    rep = {"schema": SCHEMA, "photos": names, "pairs": [], "accepted": False}
    c, hist = c0.copy(), []
    fh = FACE_PX
    pairs = {}
    for r in range(rounds):
        V = vt + S @ c
        Vv = {n: V + E @ views[n].psi for n in names}
        rend = {n: render_view(views[n], Vv[n], F) for n in names}
        pairs = {}
        for a, b in cand:
            m = match(views[a], views[b], Vv[a], Vv[b], F, rend[a], rend[b], max_flow=60.0 if r == 0 else 25.0)
            if m is not None and len(m["a"]) >= 80:
                m["face"] = model["f_index"][m["face"]]
                pairs[(a, b)] = m
        if not pairs:
            rep["reason"] = "no skin detail could be matched between the photos"
            break
        c1, _ = solve(views, pairs, mdl, c, c0, fh, lam_id)
        move = float(np.sqrt(np.mean(np.sum((S[face] @ (c1 - c)) ** 2, 1))) * 1000)
        c = c1
        rep["pairs"] = []
        for (a, b), m in pairs.items():
            va, vb = views[a], views[b]
            f, bb = model["F_all"][m["face"]], m["bary"]
            sh = np.einsum("nk,nkcm,m->nc", bb, E[f], vb.psi - va.psi)
            P, ang = triangulate(va.x, va.c, vb.x, vb.c, m["a"], m["b"], sh)
            sa = np.einsum("nk,nkc->nc", bb, (vt + S @ c + E @ va.psi)[f])
            d = ((P - sa) * m["n"]).sum(1) * 1000
            e = np.maximum(np.linalg.norm(cam_apply(va.x, va.c, P) - m["a"], axis=1), np.linalg.norm(cam_apply(vb.x, vb.c, P + sh) - m["b"], axis=1))
            m["point"], m["residual_mm"] = P, d
            rep["pairs"].append({"photos": [a, b], "matches": len(d), "coverage": round(m["coverage"], 3), "angle_deg": round(float(np.median(ang)), 1),
                                 "flow_px": round(float(np.median(m["flow"])), 2), "reprojection_px": round(float(np.median(e)), 3),
                                 "surface_mm": round(float(np.median(np.abs(d))), 3)})
        hist.append(round(move, 3))
        if log:
            log(f"stereo round {r}: moved {move:.2f} mm, {rep['pairs']}, f {[round(float(np.exp(views[n].x[0]) / views[n].scale)) for n in names]}", c)
        if r >= (1 if V_base is not None else 2) and move < 0.08:
            break
    rep.update(round_moves_mm=hist, focal_px={n: round(float(np.exp(v.x[0]) / v.scale), 1) for n, v in views.items()},
               expression_norm={n: round(float(np.linalg.norm(v.psi)), 2) for n, v in views.items()},
               moved_from_prior_mm=round(float(np.sqrt(np.mean(np.sum((S[face] @ (c - c0)) ** 2, 1))) * 1000), 3),
               head_moved_from_prior_mm=round(float(np.sqrt(np.mean(np.sum((S @ (c - c0)) ** 2, 1))) * 1000), 3),
               coeff_norm=round(float(np.linalg.norm(c)), 2), timing_s=round(time.perf_counter() - t0, 1))
    if rep["pairs"] or "reason" in rep:
        judge(rep, yaw)
    return {"shape": c, "views": views, "pairs": pairs, "report": rep, "expr_basis": E}


def load_model(fd, lmk_f, lmk_b, eyeball_ids):
    """the arrays refine() needs from the unpickled generic FLAME model"""
    vt = np.asarray(fd["v_template"], np.float64)
    sd = np.asarray(fd["shapedirs"], np.float64)
    F = np.asarray(fd["f"], np.int64)
    eye = np.zeros(len(vt), bool)
    eye[np.asarray(eyeball_ids)] = True
    keep = np.nonzero(~eye[F].any(1))[0]
    J = fd["J_regressor"]
    J = np.asarray(J.todense() if hasattr(J, "todense") else J, np.float64)
    return {"vt": vt, "S": sd[:, :, :300], "E": sd[:, :, 300:], "F_all": F, "F": F[keep], "f_index": keep, "lmk_f": np.asarray(lmk_f), "lmk_b": np.asarray(lmk_b),
            "w_jaw": np.asarray(fd["weights"], np.float64)[:, 2], "jaw_joint": J[2] @ vt}
