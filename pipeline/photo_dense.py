"""Dense front-photo likeness: shape and expression against ~130 MediaPipe points and the face outline.

The 68 landmark fit meets its lip and eye points by over-driving the expression (spread nose, narrow eyes, gaping
smile), because it sees neither the alae nor the lip outline, and its brow and jaw points mean something else on FLAME
than on the photo. Here every point has a FLAME position measured with the detector itself: MediaPipe was run on
renders of FLAME heads (neutral and smiling) and each point was traced back to the surface, so its habits cancel
(photo_dense_points.json: triangle corners, barycentric weights and the spread between heads in mm).

The start is the finished landmark / multi-view fit. Camera moves are held close to it (the side photos fixed its
pitch), the shape stays near it, and the expression is small unless the points ask for more.
"""
from __future__ import annotations

import json
import os
from pathlib import Path

import numpy as np

MODE = os.environ.get("CC_PHOTO_DENSE", "on")        # on | off
POINTS = Path(__file__).resolve().parent / "photo_dense_points.json"
N_SHAPE, N_EXPR = 100, 50
REG_SHAPE = float(os.environ.get("CC_DENSE_SHAPE", 0.04))     # residual per coefficient, in eye distances
REG_EXPR = float(os.environ.get("CC_DENSE_EXPR", 0.03))
WEIGHT = {"brows": 0.7, "eyes": 1.2, "nose": 1.2, "mouth": 1.8}
W_OUTLINE = 0.35
MAX_YAW_DEG = 25.0         # the points were measured on front views
MAX_SHAPE_MM = 5.0         # a larger change of the face is a wrong photo reading, not a better likeness
OUTLINE = [234, 93, 132, 58, 172, 136, 150, 149, 176, 148, 152, 377, 400, 378, 379, 365, 397, 288, 361, 323, 454]


def _rodrigues(r):
    a = float(np.linalg.norm(r))
    if a < 1e-12:
        return np.eye(3)
    k = r / a
    K = np.array([[0, -k[2], k[1]], [k[2], 0, -k[0]], [-k[1], k[0], 0]])
    return np.eye(3) + np.sin(a) * K + (1 - np.cos(a)) * K @ K


def _camera(cam, q, iod):
    """The start camera moved by q: shift (eye distances), log scale, rotation vector."""
    return {"R": _rodrigues(q[3:6]) @ cam["R"], "sc": cam["sc"] * float(np.exp(q[2])), "f_px": cam["f_px"],
            "tx": cam["tx"] + q[0] * iod, "ty": cam["ty"] + q[1] * iod}


def project(V, cam):
    Q = V @ cam["R"].T
    ps = cam["f_px"] / (cam["f_px"] / cam["sc"] - Q[:, 2])
    return np.stack([ps * Q[:, 0] + cam["tx"], -ps * Q[:, 1] + cam["ty"]], 1)


def fit(V_neutral, V_posed, shapedirs, masks, cam, lms478, iod_px, jaw_delta=0.0):
    """-> (V_neutral, V_posed, camera, report); the inputs come back unchanged when the result is not accepted.
    jaw_delta: the fitted opening of the jaw (vertex displacement), kept under the new expression."""
    from scipy.optimize import least_squares
    keep = (V_neutral, V_posed, cam)
    if MODE == "off":
        return *keep, {"accepted": False, "reason": "off"}
    R = cam["R"]
    yaw = float(np.degrees(np.arctan2(R[0, 2], R[2, 2])))
    if abs(yaw) > MAX_YAW_DEG:
        return *keep, {"accepted": False, "reason": f"front photo turned {yaw:.0f} deg"}
    P = json.loads(POINTS.read_text())
    ids, group = np.array(P["ids"]), np.array(P["group"])
    tri, bary, spread = np.array(P["tri"]), np.array(P["bary"]), np.array(P["spread_mm"])
    obs = np.asarray(lms478, np.float64)[ids, :2]
    w = np.array([WEIGHT[g] * np.sqrt(12.0 / np.sum(group == g)) for g in group]) * 0.8 / np.maximum(spread, 0.6)
    S = np.asarray(shapedirs[:, :, :N_SHAPE], np.float64)
    E = np.asarray(shapedirs[:, :, 300:300 + N_EXPR], np.float64)
    at = lambda M: np.einsum("lk,lk...->l...", bary, M[tri])
    V_base = V_neutral + jaw_delta
    Ln, Ls, Le = at(V_base), at(S), at(E)
    skin = np.setdiff1d(masks["face"], np.concatenate([masks[k] for k in ("boundary", "neck", "left_ear", "right_ear",
                                                                          "left_eyeball", "right_eyeball")]))
    lm = np.asarray(lms478, np.float64)[:, :2]
    centre = lm[1]
    out = lm[[i for i in OUTLINE if lm[i, 1] > lm[[33, 263], 1].mean() + 0.15 * iod_px]]
    ray = (out - centre) / np.linalg.norm(out - centre, axis=1, keepdims=True)
    wo = W_OUTLINE * np.sqrt(20.0 / max(1, len(out)))

    q = np.zeros(6 + N_SHAPE + N_EXPR)
    for _ in range(3):                                   # the outline vertices are looked up again as the head moves
        b, e = q[6:6 + N_SHAPE], q[6 + N_SHAPE:]
        rel = project(V_base[skin] + S[skin] @ b + E[skin] @ e, _camera(cam, q, iod_px)) - centre
        far = np.linalg.norm(rel, axis=1)
        c = skin[np.where((rel @ ray.T) / far[:, None] > 0.9985, far[:, None], -1.0).argmax(0)]
        Cn, Cs, Ce = V_base[c], S[c], E[c]

        def residual(x):
            b, e, k = x[6:6 + N_SHAPE], x[6 + N_SHAPE:], _camera(cam, x, iod_px)
            points = ((project(Ln + Ls @ b + Le @ e, k) - obs) * w[:, None]).ravel()
            edge = ((project(Cn + Cs @ b + Ce @ e, k) - out) * ray).sum(1) * wo
            return np.concatenate([points, edge, iod_px * REG_SHAPE * b, iod_px * REG_EXPR * e,
                                   iod_px * 0.3 * x[2:3], iod_px * x[3:6]])

        q = least_squares(residual, q, max_nfev=12).x
    b, e, cam1 = q[6:6 + N_SHAPE], q[6 + N_SHAPE:], _camera(cam, q, iod_px)
    Vn = V_neutral + S @ b
    Vp = Vn + jaw_delta + E @ e
    err = lambda V, k: np.linalg.norm(project(at(V), k) - obs, axis=1) / iod_px * 100
    e0, e1 = err(V_posed, cam), err(Vp, cam1)
    moved = float(np.sqrt(np.mean(np.sum((S[skin] @ b) ** 2, axis=1))) * 1e3)
    rep = {"points": len(ids), "yaw_deg": round(yaw, 1), "shape_moved_mm": round(moved, 2),
           "expression_norm": round(float(np.linalg.norm(e)), 2),
           "error_pct_eye_distance": {g: [round(float(e0[group == g].mean()), 2), round(float(e1[group == g].mean()), 2)] for g in WEIGHT}}
    rep["accepted"] = bool(np.isfinite(q).all() and moved <= MAX_SHAPE_MM and e1.mean() < e0.mean())
    if not rep["accepted"]:
        rep["reason"] = "shape change too large" if moved > MAX_SHAPE_MM else "no better than the landmark fit"
        return *keep, rep
    rep["psi"] = [float(v) for v in e]
    return Vn, Vp, cam1, rep
