"""Cameras for the photos that show no whole face: side profiles and the back of the head.

A side photo's camera is fitted on the finished head (the profile stage's own cameras belong to an earlier shape and see
only the profile line, so a photo from the side can come out turned by 60 degrees); it lets the ears and the hair be
measured from the side. For a photo from behind there is nothing on a face to align. Seen from
exactly the opposite direction, though, the outline of a head is the mirror image of the one seen from the front, hair
included, so the front photo's outline places it. Every view carries its own alignment error and is dropped above a limit.
Views have the layout of photo_refine.photo_views, without face landmarks."""
from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

import cv2
import numpy as np

from profile_camera import ry

MODE = os.environ.get("CC_PHOTO_AROUND", "on").strip().lower()     # on | off
FACE = (1, 2, 3, 4, 5, 6, 10, 11, 12, 13)
HEAD = FACE + (7, 8, 9, 17)
FAR = 10.0                         # metres; the eye point of a parallel camera
UNREAD = "the photo could not be read or labelled"
SIDE_LIMIT_MM, BACK_LIMIT_MM = 3.5, 6.0


def parallel_view(name, bgr, parse, R, s, t, centre):
    """R: head -> camera (x right, y up, z to the camera); pixel = s * (x, -y) + t"""
    R, t = np.asarray(R, np.float64), np.asarray(t, np.float64)

    def project(X):
        Y = X @ R.T
        return np.stack([s * Y[:, 0] + t[0], -s * Y[:, 1] + t[1]], 1), FAR - Y[:, 2]
    return dict(name=name, bgr=bgr, parse=parse, project=project, eye=centre + FAR * R[2], move=None, around=True, px_per_m=float(s))


def parse_whole(path, bgr, out_png):
    """labels of the whole picture (a face-sized box would cut the skull off), in a child process; None without a parser"""
    H, W = bgr.shape[:2]
    s = max(H, W)
    rc = subprocess.run([sys.executable, str(Path(__file__).with_name("photo_refine.py")), "parse", str(path), str(out_png),
                         str((W - s) // 2), str((H - s) // 2), str(s)], stdout=subprocess.DEVNULL).returncode
    lab = cv2.imread(str(out_png), cv2.IMREAD_GRAYSCALE) if rc == 0 and Path(out_png).exists() else None
    return lab if lab is not None and lab.shape == bgr.shape[:2] else None


def similarity(p, q, w):
    """least squares a, b, t with q ~ [[a, -b], [b, a]] p + t"""
    w = w / w.sum()
    mp, mq = w @ p, w @ q
    P, Q = p - mp, q - mq
    d = (w * (P ** 2).sum(1)).sum()
    a, b = (w * (P * Q).sum(1)).sum() / d, (w * (P[:, 0] * Q[:, 1] - P[:, 1] * Q[:, 0])).sum() / d
    M = np.array([[a, -b], [b, a]])
    return M, mq - M @ mp


def icp(src, dst, M, t, rounds=40, trim=0.8):
    """similarity src -> dst between two outlines. Returns M, t, median distance in dst px of the kept points"""
    from scipy.spatial import cKDTree
    tree = cKDTree(dst)
    for _ in range(rounds):
        d, i = tree.query(src @ M.T + t)
        lim = np.quantile(d, trim) + 1e-6
        M, t = similarity(src, dst[i], 1.0 / (1.0 + (d / lim) ** 2) * (d <= 1.5 * lim))
    d = tree.query(src @ M.T + t)[0]
    return M, t, float(np.mean(np.sort(d)[: int(trim * len(d))]))


def _forward(Y, face, rows, band=0.0022):
    """per height the vertex farthest forward (+u) among the face's: indices, -1 where there is none"""
    out = np.full(len(rows), -1)
    order = np.argsort(Y[face, 1])
    ids = face[order]
    lo, hi = np.searchsorted(Y[ids, 1], rows - band), np.searchsorted(Y[ids, 1], rows + band)
    for i in np.nonzero(hi > lo)[0]:
        c = ids[lo[i]:hi[i]]
        out[i] = c[np.argmax(Y[c, 0])]
    return out


def side_view(name, bgr, parse, R_front, L68, V, eyeballs, ears, centre):
    """the camera of a side profile on the finished head: profile points, eye, ear and the profile line, starting from the front
    camera turned by 90 degrees. L68: the head's landmarks; eyeballs, ears: vertex ids (subject's right, left eye; left, right ear)"""
    import photo_points as pp
    from scipy.optimize import least_squares
    from scipy.spatial.transform import Rotation
    pts = pp.profile_points(parse)
    if pts is None:
        return None, {"reason": "no face in profile"}
    dirn, pts = 1 if pts["facing"] == "right" else -1, pts["points"]    # +1: the subject's right side is seen
    face = np.isin(parse, pp.FACE)
    eye, ear = np.isin(parse, (4, 5)), np.isin(parse, (7, 8))
    vis = 0 if dirn > 0 else 1
    R0 = ry(dirn * np.pi / 2) @ R_front
    names = {"nasion": (27, 0.003), "pronasale": (30, 0.002), "subnasale": (33, 0.002), "upper_lip": (51, 0.004), "menton": (8, 0.005)}
    X, q, sg = [], [], []
    for n, (i, sig) in names.items():
        X.append(L68[i]), q.append(pts[n]), sg.append((sig, sig))
    if eye.sum() > 30:
        i = np.nonzero(eye)
        lids = L68[36:42] if vis == 0 else L68[42:48]
        X.append(0.35 * lids.mean(0) + 0.65 * V[eyeballs[vis]][np.argmax(V[eyeballs[vis], 2])])
        q.append([i[1].mean(), i[0].mean()]), sg.append((0.0035, 0.0035))
    if ear.sum() > 200:
        i = np.nonzero(ear)
        X.append(V[ears[1 - vis]].mean(0)), q.append([i[1].mean(), i[0].mean()]), sg.append((0.010, 0.010))
    X, q, sg = np.array(X), np.array(q, float), np.array(sg)
    fr = pp._rows_front(face, dirn)
    h = pts["menton"][1] - pts["nasion"][1]
    rows = np.arange(int(pts["nasion"][1] - 0.35 * h), int(pts["menton"][1] - 0.05 * h), max(1, int(h / 60)))
    rows = rows[(rows >= 0) & (rows < len(fr))]
    rows = rows[~np.isnan(fr[rows])]
    k = np.linalg.norm(q[0] - q[4]) / np.linalg.norm(((X[0] - X[4]) @ R0.T)[:2])
    facial = np.nonzero(V[:, 2] > centre[2] + 0.03)[0]

    def cam(x):
        R = Rotation.from_euler("yxz", x[:3]).as_matrix() @ R0
        return R, k * np.exp(x[3]), x[4:6]

    def proj(x, P):
        R, s, t = cam(x)
        Y = P @ R.T
        return np.stack([s * Y[:, 0] + t[0], -s * Y[:, 1] + t[1]], 1), s
    x = np.zeros(6)
    p0, _ = proj(x, X[:5])
    x[4:] = (q[:5] - p0).mean(0)
    for _ in range(6):
        P, s = proj(x, V)
        ids = _forward(np.stack([dirn * P[:, 0], P[:, 1]], 1) / s, facial, rows / s)
        ok = ids >= 0

        def res(x):
            p, s = proj(x, X)
            c, _ = proj(x, V[ids[ok]])
            return np.concatenate([((p - q) / s / sg).ravel(), 0.35 * (c[:, 0] - fr[rows[ok]]) / s / 0.002,
                                   x[:3] / np.radians([8, 6, 6]), x[3:4] / 0.2])
        x = least_squares(res, x, loss="soft_l1", x_scale=[0.05, 0.05, 0.05, 0.03, 0.005 * k, 0.005 * k]).x
    R, s, t = cam(x)
    p, _ = proj(x, V[ids[ok]])
    mm = 1000 * float(np.mean(np.abs(p[:, 0] - fr[rows[ok]]))) / s
    pmm = 1000 * float(np.median(np.linalg.norm(proj(x, X)[0] - q, axis=1))) / s
    rep = {"error_mm": round(mm, 2), "points_mm": round(pmm, 2), "turn_deg": round(dirn * 90 + float(np.degrees(x[0])), 1)}
    if mm > SIDE_LIMIT_MM or pmm > 2 * SIDE_LIMIT_MM:
        return None, rep
    v = parallel_view(name, bgr, parse, R, s, t, centre)
    # places known in the photo, for the skin: the points (an outlier, such as a chin inside a beard, left out) and the profile line
    good = np.linalg.norm(proj(x, X)[0] - q, axis=1) < 0.007 * s
    line = ids[ok][::6]
    p = proj(x, V[line])[0]
    v["anchors"] = (np.concatenate([X[good], V[line]]), np.concatenate([q[good], np.stack([fr[rows[ok]][::6], p[:, 1]], 1)]))
    return v, rep


def _after(name, bgr, parse, R, s, t, M, u, centre):
    """the camera (R, s, t) followed by the picture similarity x -> M x + u"""
    g = float(np.sqrt(np.linalg.det(M)))
    c, b = M[0, 0] / g, M[1, 0] / g                                # turn in pixel axes (y down); in camera axes (y up) it runs the other way
    turn = np.array([[c, b, 0], [-b, c, 0], [0, 0, 1.0]])
    return parallel_view(name, bgr, parse, turn @ R, s * g, M @ t + u, centre)


def _outline(lab, y_max):
    """outline of the head (skin and hair) above a row, without the pieces cut by the end of the labels"""
    m = np.isin(lab, HEAD).astype(np.uint8)
    n, cc, st, _ = cv2.connectedComponentsWithStats(m)
    if n < 2:
        return np.zeros((0, 2))
    m = (cc == 1 + int(np.argmax(st[1:, cv2.CC_STAT_AREA]))).astype(np.uint8)
    out = []
    ring = cv2.dilate((lab == 255).astype(np.uint8), np.ones((5, 5), np.uint8))
    ring[:2], ring[-2:], ring[:, :2], ring[:, -2:] = 1, 1, 1, 1
    for c in cv2.findContours(m, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_NONE)[0]:
        c = c[:, 0]
        out.append(c[(ring[c[:, 1], c[:, 0]] == 0) & (c[:, 1] < y_max)])
    return np.concatenate(out).astype(np.float64)


def opposite_view(name, bgr, parse, front, chin_y, centre):
    """The camera of a photo taken from the direction opposite to a known one (back / front, left / right), from the mirrored
    outline. front: the known view; chin_y: its chin row. Hair and shoulders below it are left out: they may lie differently."""
    p, z = front["project"](np.stack([centre, centre + [0, 0, 1e-3], centre + [0, 1e-3, 0]]))
    d = front["eye"] - centre
    ez = d / np.linalg.norm(d)
    up = (p[2] - p[0]) * [1, -1]                                  # where the head's up points in the picture
    y0 = np.array([0, 1.0, 0]) - ez[1] * ez
    y0 /= np.linalg.norm(y0)
    a = np.arctan2(up[0], up[1])
    x0 = np.cross(y0, ez)
    ey = np.cos(a) * y0 - np.sin(a) * x0
    ex = np.cross(ey, ez)
    Rf = np.stack([ex, ey, ez])
    q = front["project"](np.stack([centre + 0.05 * ex, centre - 0.05 * ex]))[0]
    s = float(np.linalg.norm(q[0] - q[1]) / 0.1)
    c2 = p[0] * [-1, 1]                                           # mirrored picture: x -> -x
    src = _outline(front["parse"], chin_y) * [-1, 1]
    dst = _outline(parse, parse.shape[0])
    if len(src) < 200 or len(dst) < 200:
        return None, {"reason": "no head outline"}
    src, dst = src[:: max(1, len(src) // 1500)], dst[:: max(1, len(dst) // 4000)]
    best = None
    top_s, top_d = src[np.argmin(src[:, 1])], dst[np.argmin(dst[:, 1])]
    w_s = np.ptp(src[:, 0])
    for g in np.geomspace(0.6, 1.5, 10) * np.ptp(dst[:, 0]) / w_s:
        mid = np.array([(dst[:, 0].min() + dst[:, 0].max()) / 2 - g * (src[:, 0].min() + src[:, 0].max()) / 2, top_d[1] - g * top_s[1]])
        r = icp(src, dst, np.eye(2) * g, mid)
        # error in the front photo's pixels, so that a shrunken outline gains nothing
        e = r[2] / np.sqrt(max(np.linalg.det(r[0]), 1e-9))
        if best is None or e < best[2]:
            best = (r[0], r[1], e)
    M, t, err = best
    mm = 1000 * err / s
    tilt = float(np.degrees(np.arctan2(M[1, 0], M[0, 0])))
    rep = {"error_mm": round(mm, 2), "tilt_deg": round(tilt, 1)}
    if mm > BACK_LIMIT_MM or abs(tilt) > 20:
        return None, rep
    Rb = np.diag([-1.0, 1.0, -1.0]) @ Rf
    # pixel of a head point in the mirrored front picture: s * (Rb x, -y) + t0
    y = Rb @ centre
    t0 = c2 - s * np.array([y[0], -y[1]])
    return _after(name, bgr, parse, Rb, s, t0, M, t, centre), rep


def views_around(out_dir, V, F, eyeballs, ears, L68, R_front, front, sides=(), back=None, log=print):
    """V, F: the finished head; L68: its landmarks; front: the front photo's view (photo_refine.photo_views), R_front its
    rotation; sides: [(name, path)]; back: path of a photo from behind or None. Returns (views, report)"""
    from photo_hair import head_centre
    out, rep = [], {}
    if MODE == "off" or not (sides or back):
        return out, rep
    centre = head_centre(V, eyeballs, ears)

    def read(name, path):
        bgr = cv2.imread(str(path))
        return bgr, parse_whole(path, bgr, Path(out_dir) / f"parse_{name}.png") if bgr is not None else None

    def opposite(name, bgr, lab, ref):
        r = opposite_view(name, bgr, lab, ref, float(ref["project"](L68[8][None])[0][0, 1]), centre)
        if r[0] is None:                                           # long loose hair lies differently on both sides: the upper head only
            r = opposite_view(name, bgr, lab, ref, float(ref["project"](V[np.concatenate(ears)].mean(0)[None])[0][0, 1]), centre)
        return r
    again = []
    for name, path in sides:
        bgr, lab = read(name, path)
        if lab is None:
            rep[name] = {"reason": UNREAD}
            continue
        v, rep[name] = side_view(name, bgr, lab, R_front, L68, V, eyeballs, ears, centre)
        if v:
            out.append(v)
        else:
            again.append((name, bgr, lab))
    for name, bgr, lab in again:                                   # placed by the outline of the other side
        if out:
            v, r = opposite(name, bgr, lab, out[0])
            rep[name]["by_other_side"] = r
            if v:
                out.append(v)
    if back:
        bgr, lab = read("back", back)
        if lab is None or front.get("parse") is None:
            rep["back"] = {"reason": UNREAD}
        elif np.isin(lab, (2, 3, 4, 5, 10, 11, 12, 13)).mean() > 0.004:
            rep["back"] = {"reason": "a face is visible: this is no photo from behind"}
        else:
            v, rep["back"] = opposite("back", bgr, lab, front)
            if v:
                out.append(v)
    log(f"photos around the head: {rep}")
    return out, rep
