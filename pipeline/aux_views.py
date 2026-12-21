#!/usr/bin/env python3
"""Auxiliary views: extra photos of the same person (three-quarters, a second front) as additional perspective cameras
on ONE shared FLAME identity (Stage 2d of photo_to_character.fit_photo_3d).

Per auxiliary view v:  camera  [log s, rotation vector (3), tx, ty]   (focal fixed at the builder's 2.5 max(W, H))
                       expression psi_v (15 FLAME expression coefficients; never shared, never kept in the neutral)
Shared:                the front photo's whole parameter vector (its camera, focal, identity beta, expression, jaw)
Objective:             front residuals (unchanged)  +  sum_v  lam * w_lmk * vis_v * (project_v(L(beta, psi_v)) - obs_v)
                                                    +  expr_reg * psi_v
Visibility vis_v: a landmark counts only if its FLAME surface faces the view's camera (normal of the landmark's mesh
triangle, after the view's rotation, has a +z component above `tau`); the 17 jaw-contour points are fixed mesh points,
not the silhouette MediaPipe outlines on a turned face, so `contour` chooses all / visible-side / none.

Camera convention: the builder's (photo_to_character.project_persp): camera on +z looking down -z, image y down,
rotation applied to the model; yaw = atan2(R[0,2], R[2,2]) as photo_view (+ = nose toward image right).
"""
from __future__ import annotations

import numpy as np
from scipy.optimize import least_squares

SCHEMA = "cc_aux_view_fit_v1"
N_CAM = 6
N_PSI = 15
CONTOUR = np.arange(17)


def rodrigues(rv) -> np.ndarray:
    import cv2
    R, _ = cv2.Rodrigues(np.asarray(rv, np.float64))
    return R


def project_persp(V_rot, sc, f_px, tx, ty):
    """= photo_to_character.project_persp"""
    d_cam = max(0.05, f_px / max(sc, 1e-3))
    denom = np.maximum(0.25 * d_cam, d_cam - V_rot[:, 2])
    ps = f_px / denom
    return np.stack([ps * V_rot[:, 0] + tx, -ps * V_rot[:, 1] + ty], axis=1), ps


def project(L3, cam, f):
    return project_persp((rodrigues(cam[1:4]) @ L3.T).T, float(np.exp(cam[0])), f, cam[4], cam[5])[0]


def landmark_normals(tri):
    """tri: (68, 3, 3) the landmarks' mesh triangles -> unit normals (68, 3), FLAME winding (outward)"""
    n = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
    return n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)


def visibility(tri, cam, tau=0.15, contour="near", L3=None) -> np.ndarray:
    """1/0 per landmark for this camera. Inner points (17..67): the landmark's mesh triangle faces the camera
    (rotated normal z > tau). Contour (0..16), whose triangles are edge-on even from the front: 'all', 'none', or
    'near' = the half on the side turned toward the camera plus the chin (the far half is where MediaPipe guesses)."""
    R = rodrigues(cam[1:4])
    nz = (R @ landmark_normals(tri).T).T[:, 2]
    vis = (nz > tau).astype(np.float64)
    if contour == "none":
        vis[CONTOUR] = 0.0
    elif contour == "all":
        vis[CONTOUR] = 1.0
    else:
        if L3 is None:
            L3 = tri.mean(axis=1)
        yaw = np.arctan2(R[0, 2], R[2, 2])
        x = L3[CONTOUR, 0] - L3[CONTOUR, 0].mean()
        near = (np.abs(x) < 0.012) | (np.sign(x) == -np.sign(yaw)) | (abs(yaw) < np.radians(10))
        vis[CONTOUR] = near.astype(np.float64)
    return vis


def init_camera(L3, obs, f, yaw0_rad=0.0) -> np.ndarray:
    """rigid camera of one view (the builder's Stage 1, started at the observed yaw)"""
    s0 = np.linalg.norm(obs[45] - obs[36]) / max(np.linalg.norm(L3[45] - L3[36]) * max(np.cos(yaw0_rad), 0.3), 1e-6)
    c2, c3 = obs[27:48].mean(0), L3[27:48].mean(0)
    R0 = rodrigues([0.0, yaw0_rad, 0.0])
    c3r = R0 @ c3
    p0 = np.array([np.log(s0), 0.0, yaw0_rad, 0.0, c2[0] - s0 * c3r[0], c2[1] + s0 * c3r[1]])
    w = np.ones(68); w[:17] = 0.3
    sol = least_squares(lambda p: ((project(L3, p, f) - obs) * w[:, None]).ravel(), p0, method="lm", max_nfev=200)
    return sol.x


def fit(model: dict, front: dict, views: list[dict], lam=1.0, tau=0.15, contour="near", rounds=2, max_nfev=120,
        lam_per_view=None, drop=None):
    """model: L_T (68,3), L_S (68,3,K), L_E (68,3,15), T_T (68,3,3), T_S (68,3,3,K), w_lmk (68), expr_reg
    front: res (q_front -> residuals), q (initial front vector), lb, ub, ib (beta slice start), K (number of betas)
    views: [{obs (68,2), f, cam (6, initialised)}]; lam_per_view: a weight per view (default lam for all)
    Returns (q_front, per-view list of {cam, psi, vis, rms_px}), with visibility refreshed between `rounds` solves."""
    nf, K, ib = len(front["q"]), front["K"], front["ib"]
    nv = len(views)
    x = np.concatenate([front["q"]] + [np.concatenate([v["cam"], np.zeros(N_PSI)]) for v in views])
    lb = np.concatenate([front["lb"]] + [np.r_[np.full(N_CAM, -np.inf), np.full(N_PSI, -3.0)]] * nv)
    ub = np.concatenate([front["ub"]] + [np.r_[np.full(N_CAM, np.inf), np.full(N_PSI, 3.0)]] * nv)
    x = np.clip(x, lb + 1e-9, ub - 1e-9)
    w = model["w_lmk"]

    def geo(beta, psi):
        return model["L_T"] + model["L_S"] @ beta + model["L_E"] @ psi

    def tri(beta):
        return model["T_T"] + model["T_S"] @ beta

    vis = [np.ones(68)] * nv
    for _ in range(max(1, rounds)):
        beta = x[ib:ib + K]
        vis = [visibility(tri(beta), x[nf + k * 21: nf + k * 21 + N_CAM], tau, contour, model['L_T'] + model['L_S'] @ beta) for k in range(nv)]
        if drop is not None:                # landmark groups not trusted off-frontal (e.g. brows)
            for vk in vis:
                vk[np.asarray(drop, int)] = 0.0

        def res(xx):
            out = [front["res"](xx[:nf])]
            b = xx[ib:ib + K]
            for k, v in enumerate(views):
                o = nf + k * 21
                cam, psi = xx[o:o + N_CAM], xx[o + N_CAM:o + 21]
                px = project(geo(b, psi), cam, v["f"])
                lk = lam if lam_per_view is None else lam_per_view[k]
                out.append(lk * ((px - v["obs"]) * (w * vis[k])[:, None]).ravel())
                out.append(model["expr_reg"] * psi)
            return np.concatenate(out)
        x = least_squares(res, x, bounds=(lb, ub), max_nfev=max_nfev).x
    out = []
    beta = x[ib:ib + K]
    for k, v in enumerate(views):
        o = nf + k * 21
        cam, psi = x[o:o + N_CAM], x[o + N_CAM:o + 21]
        px = project(geo(beta, psi), cam, v["f"])
        e = np.linalg.norm(px - v["obs"], axis=1)
        m = vis[k] > 0
        R = rodrigues(cam[1:4])
        out.append({"cam": cam, "psi": psi, "vis": vis[k], "rms_px": float(np.sqrt(np.mean(e[m] ** 2))) if m.any() else None,
                    "yaw_deg": float(np.degrees(np.arctan2(R[0, 2], R[2, 2]))), "n_visible": int(m.sum())})
    return x[:nf], out
