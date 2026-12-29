"""The last millimetre of likeness: ~450 calibrated points of the front photo against the finished fit.

The points come from the landmark model of GNM (Google, Apache 2.0; 33 MB, a second per photo, optional). Where each one
lies on FLAME was measured by running it on renders of known heads (photo_points_dense.json), so its habits cancel. The
eyelids in particular were read about 2 mm too closed before: MediaPipe's lid points are not FLAME's.

What the shape space leaves over is taken up by a smooth, bounded shift in the plane of the photo: broad over the face, fine
round the eyes and the mouth. It ends at the ears and the neck, and lids stay on their eyeball."""
from __future__ import annotations

import json
import os
from pathlib import Path

import numpy as np

MODE = os.environ.get("CC_PHOTO_WARP", "on")            # on | off
POINTS = Path(__file__).resolve().parent / "photo_points_dense.json"
CAP_MM = 3.5
MAX_YAW_DEG = 25.0
BROAD, FINE = 0.016, 0.0055                             # metres: reach of a point's pull
BROAD_STIFF, FINE_STIFF = 25.0, 0.8                      # how reluctantly it follows; a freer broad field moved heads away from their scans
FINE_GROUPS = ("eyes", "mouth", "brows", "nose", "chin")


def model_path():
    from cc_paths import asset
    p = os.environ.get("CC_GNM_LANDMARKS", "").strip()
    return Path(p) if p else asset("external/gnm/glr_head_small.tflite")


def available():
    if MODE == "off" or not model_path().is_file():
        return False
    try:
        import ai_edge_litert.interpreter  # noqa: F401
    except ImportError:
        return False
    return True


def detect(bgr, box):
    """(729 x 2 pixels, spread in pixels) of the face in box (x0, y0, x1, y1)"""
    import cv2
    import warnings
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        from ai_edge_litert.interpreter import Interpreter
    run = Interpreter(str(model_path()), num_threads=2).get_signature_runner("serving_default")
    rgb, n = bgr[..., ::-1], 448
    for _ in range(3):                                  # the box follows its own points
        c = np.array([(box[0] + box[2]) / 2, (box[1] + box[3]) / 2])
        side = max(box[2] - box[0], box[3] - box[1]) * 1.2
        k = n / side
        M = np.float32([[k, 0, n / 2 - k * c[0]], [0, k, n / 2 - k * c[1]]])
        r = run(image=cv2.warpAffine(rgb, M, (n, n), flags=cv2.INTER_AREA if k < 1 else cv2.INTER_LINEAR)[None])
        p = r["landmarks_pixel"][0] / k + c - side / 2
        box = [*p.min(0), *p.max(0)]
    return p.astype(np.float64), np.sqrt(np.maximum(r["landmarks_variances"][0, :, 0], 1e-8)) / k


def _field(X, at, d, w, sigma, stiff):
    """regularised Gaussian field through the shifts d (n x 2 or 3) at the places at (n x 3), read at X"""
    K = np.exp(-((at[:, None] - at[None]) ** 2).sum(-1) / (2 * sigma ** 2))
    c = np.linalg.solve(K + np.diag(stiff / np.maximum(w, 1e-3)), d)
    return np.exp(-((X[:, None] - at[None]) ** 2).sum(-1) / (2 * sigma ** 2)) @ c


def _place(L, N, w, p, nose):
    """camera of a turned photo of the same head: (camera, weights) or None. Placed without the nose, or it would hide what is wrong there"""
    from scipy.optimize import least_squares
    from photo_dense import _camera, project
    size, best = float(np.ptp(p, axis=0).max()), None
    for yaw in (-45.0, 45.0):
        a = np.radians(yaw)
        R = np.array([[np.cos(a), 0, np.sin(a)], [0, 1, 0], [-np.sin(a), 0, np.cos(a)]])
        vis = np.clip((N @ R[2] - 0.25) / 0.3, 0, 1) * w
        if (vis > 0.05).sum() < 40:
            continue
        Q, sc = L @ R.T, 0.75 * size / np.ptp(L[:, 1])
        c0 = {"R": R, "sc": sc, "f_px": 0.8 * sc, "tx": p[:, 0].mean() - sc * Q[:, 0].mean(), "ty": p[:, 1].mean() + sc * Q[:, 1].mean()}
        r = least_squares(lambda q: ((project(L, _camera(c0, q, 0.35 * size)) - p) / size * 100 * np.sqrt(vis * ~nose)[:, None]).ravel(),
                          np.zeros(6), loss="soft_l1", f_scale=1.5, max_nfev=60)
        if best is None or r.cost < best[2]:
            best = _camera(c0, r.x, 0.35 * size), vis, r.cost
    return best and best[:2]


def nose_from_turned(V_posed, faces, eyeballs, cam, points, turned):
    """-> (shift, report). From the front nobody can tell how far a nose stands out or tips up. turned: [(points, spread)] of photos
    from about 45 degrees; full profiles brought nothing on scanned people, and other parts of the face change between photos"""
    from photo_dense import project
    P = json.loads(POINTS.read_text())
    ids, group, tri, bary = (np.array(P[k]) for k in ("ids", "group", "tri", "bary"))
    f = np.cross(V_posed[faces[:, 1]] - V_posed[faces[:, 0]], V_posed[faces[:, 2]] - V_posed[faces[:, 0]])
    n = np.zeros_like(V_posed)
    for k in range(3):
        np.add.at(n, faces[:, k], f)
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    L, N = (np.einsum("lk,lkc->lc", bary, q[tri]) for q in (V_posed, n))
    w = ~np.isin(group, ("mouth",)) / (np.array(P["spread_mm"]) ** 2 + 0.5)
    H, b, used = 0.1 * np.eye(3) + np.zeros((len(L), 3, 3)), np.zeros((len(L), 3)), []

    def see(c, vis, p):
        nonlocal H, b
        depth = c["f_px"] / (c["f_px"] / c["sc"] - (L @ c["R"].T)[:, 2])
        e = (p - project(L, c)) / depth[:, None] * [1, -1]                       # metres right, up
        far = np.linalg.norm(e, axis=1)
        if np.average(far, weights=vis + 1e-9) > 0.0025:                         # another face or expression
            return False
        vis = vis / (1 + (far / 0.004) ** 2)
        A = c["R"][:2]
        H = H + vis[:, None, None] * (A.T @ A)
        b = b + vis[:, None] * (e @ A)
        return True
    see(cam, np.clip((N @ cam["R"][2] - 0.25) / 0.3, 0, 1) * w, points[ids])
    for p, _ in turned:
        placed = _place(L, N, w, p[ids], group == "nose")
        yaw = float(np.degrees(np.arctan2(placed[0]["R"][0, 2], placed[0]["R"][2, 2]))) if placed else 0.0
        if 28 < abs(yaw) < 65 and see(*placed, p[ids]):
            used.append(round(yaw))
    if not used:
        return np.zeros_like(V_posed), {"accepted": False, "reason": "no matching photo from about 45 degrees"}
    m = group == "nose"
    near = np.sqrt(((V_posed[:, None] - L[m][None]) ** 2).sum(-1).min(1))
    s = np.clip((0.022 - near) / 0.012, 0, 1)[:, None] * _field(V_posed, L[m], np.linalg.solve(H, b[..., None])[m, :, 0], np.trace(H, axis1=1, axis2=2)[m], 0.012, 2.0)
    size = np.linalg.norm(s, axis=1, keepdims=True)
    s *= 0.004 * np.tanh(size / 0.004) / np.maximum(size, 1e-9)
    s[eyeballs] = 0
    return s, {"accepted": True, "yaw_deg": used, "tip_mm": [round(1e3 * float(v), 1) for v in s[int(np.argmax(V_posed[:, 2] * (np.linalg.norm(V_posed - L[m].mean(0), axis=1) < 0.03)))]]}


def fit(V_neutral, V_posed, masks, cam, points, spread, iod_px):
    """-> (shift for neutral, shift for posed, camera, report); zeros and the camera as it came when not accepted"""
    from scipy.optimize import least_squares
    from photo_dense import _camera, project
    none = np.zeros_like(V_neutral)
    R = cam["R"]
    yaw = float(np.degrees(np.arctan2(R[0, 2], R[2, 2])))
    if abs(yaw) > MAX_YAW_DEG:
        return none, none, cam, {"accepted": False, "reason": f"front photo turned {yaw:.0f} deg"}
    P = json.loads(POINTS.read_text())
    ids, group = np.array(P["ids"]), np.array(P["group"])
    tri, bary = np.array(P["tri"]), np.array(P["bary"])
    obs, sd = points[ids], spread[ids] / iod_px * 100
    w = 1.0 / (np.array(P["spread_mm"]) ** 2 + (0.63 * sd) ** 2 + 0.3)
    w[sd > 4] = 0
    at3 = np.einsum("lk,lkc->lc", bary, V_posed[tri])
    err = lambda L, k: (obs - project(L, k)) / iod_px * 100    # noqa: E731
    # the camera first: what a small turn explains is not the face
    sw = np.sqrt(w)[:, None]
    r = least_squares(lambda q: np.r_[(np.clip(err(at3, _camera(cam, q, iod_px)), -12, 12) * sw).ravel(), 40 * q[2], 60 * q[3:6]],
                      np.zeros(6), loss="soft_l1", f_scale=1.5)
    cam1 = _camera(cam, r.x, iod_px)
    e0 = err(at3, cam1)
    before = np.linalg.norm(e0, axis=1)
    use = (w > 0) & (before < 12)
    if use.sum() < 150 or np.median(before[use]) > 6:
        return none, none, cam, {"accepted": False, "reason": "the points and the head do not belong together"}
    mm = lambda L, k: (lambda e: np.stack([e[:, 0], -e[:, 1]], 1) * iod_px / 100 / depth(L, k)[:, None])(err(L, k))    # noqa: E731  metres right, up

    def depth(L, k):
        Q = L @ k["R"].T
        return k["f_px"] / (k["f_px"] / k["sc"] - Q[:, 2])
    skin = np.setdiff1d(np.arange(len(V_posed)), np.r_[masks["left_eyeball"], masks["right_eyeball"]])
    centre = at3[use].mean(0)
    far = np.linalg.norm(V_posed - centre, axis=1)
    keep = np.clip((0.105 - far) / 0.030, 0, 1)
    for k in ("left_ear", "right_ear", "neck", "boundary"):
        near = np.sqrt(((V_posed[:, None] - V_posed[masks[k]][None, ::4]) ** 2).sum(-1).min(1))
        keep *= np.clip(near / 0.014, 0, 1)
    shift2 = np.zeros((len(V_posed), 2))
    fine = use & np.isin(group, FINE_GROUPS)
    for sigma, stiff, m in ((BROAD, BROAD_STIFF, use), (FINE, FINE_STIFF, fine)):
        L = at3 + (np.einsum("lk,lkc->lc", bary, shift2[tri]) @ cam1["R"][:2])
        shift2[skin] += _field(V_posed[skin], at3[m], mm(L, cam1)[m], w[m], sigma, stiff) * keep[skin, None]
    size = np.linalg.norm(shift2, axis=1, keepdims=True)
    shift2 *= CAP_MM * 1e-3 * np.tanh(size / (CAP_MM * 1e-3)) / np.maximum(size, 1e-9)
    shift = shift2 @ cam1["R"][:2]                      # the plane of the photo, in the head's own axes
    out = []
    for V in (V_neutral, V_posed):
        d = shift.copy()
        for k in ("left_eyeball", "right_eyeball"):
            ball = masks[k]
            c = V[ball].mean(0)
            rad = np.linalg.norm(V - c, axis=1)
            near = np.clip((0.021 - rad) / 0.006, 0, 1)
            near[ball] = 0
            ring = (rad < 0.019) & (near > 0)
            move = d[ring].mean(0) if ring.any() else np.zeros(3)        # the eye goes with its socket
            d[ball] = move
            q = V + d - (c + move)
            on = q * (rad / np.maximum(np.linalg.norm(q, axis=1), 1e-6))[:, None]
            d += near[:, None] * (on - q)
        out.append(d)
    after = np.linalg.norm(err(at3 + np.einsum("lk,lkc->lc", bary, out[1][tri]), cam1), axis=1)
    rep = {"points": int(use.sum()), "moved_mm": {"mean": round(1e3 * float(np.linalg.norm(shift[skin][keep[skin] > 0.5], axis=1).mean()), 2),
                                                  "most": round(1e3 * float(np.linalg.norm(shift, axis=1).max()), 2)},
           "error_pct_eye_distance": {str(g): [round(float(before[use & (group == g)].mean()), 2), round(float(after[use & (group == g)].mean()), 2)]
                                      for g in sorted(set(group)) if (use & (group == g)).any()}}
    rep["accepted"] = bool(np.isfinite(out[0]).all() and np.isfinite(out[1]).all() and after[use].mean() < before[use].mean())
    if not rep["accepted"]:
        return none, none, cam, {**rep, "reason": "no better than the fit"}
    return out[0], out[1], cam1, rep
