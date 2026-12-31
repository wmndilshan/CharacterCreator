"""Motion quality measures.

against_truth: a reconstruction against known motion, both on the same (mean) SMPL body.
  mpjpe_mm     joint position error, pelvis-centred, after one yaw rotation for the whole take (heading is free;
               lean and tilt count as errors)
  pa_mpjpe_mm  per-frame Procrustes-aligned joint error (articulation only)
  lean_deg     |trunk angle from vertical, recon - truth|
  limb_deg     bone direction error of upper arms, forearms, thighs and shins in the pelvis frame
  path_err_m   root travel error (x, z), after the same yaw and the start position
  jitter_ratio mean joint acceleration, recon / truth (1 = as smooth as the truth), with root as the pelvis position
               (Phase 2/3 definition; the solver's root height is air under the feet, so its vertical part differs)
  jitter_shown the same with both bodies placed as the editor shows them: lowest foot point on the floor plus the air
  detail_ratio joint acceleration relative to the pelvis, recon / truth (< 1: the performance is smoothed away)
  skate_cm_s   horizontal speed of feet that are planted in the truth
plausibility (no truth needed): skate, ground penetration, jitter, joint-limit violations, lean statistics.
"""
from __future__ import annotations

import numpy as np

from .body import mean_body

LIMBS = [(16, 18), (17, 19), (18, 20), (19, 21), (1, 4), (2, 5), (4, 7), (5, 8)]
FEET = [7, 8, 10, 11]


def _yaw_align(A: np.ndarray, B: np.ndarray) -> np.ndarray:
    """rotation about Y that best maps B onto A (point sets [..., 3])"""
    a, b = A.reshape(-1, 3), B.reshape(-1, 3)
    s = np.sum(a[:, 0] * b[:, 2] - a[:, 2] * b[:, 0])
    c = np.sum(a[:, 0] * b[:, 0] + a[:, 2] * b[:, 2])
    t = np.arctan2(s, c)
    return np.array([[np.cos(t), 0, np.sin(t)], [0, 1, 0], [-np.sin(t), 0, np.cos(t)]])


def _procrustes(A: np.ndarray, B: np.ndarray) -> np.ndarray:
    """B rotated (and scaled) onto A, per frame [N, J, 3]"""
    out = np.empty_like(B)
    for i in range(len(A)):
        a, b = A[i] - A[i].mean(0), B[i] - B[i].mean(0)
        U, S, Vt = np.linalg.svd(b.T @ a)
        d = np.sign(np.linalg.det(U @ Vt))
        D = np.diag([1, 1, d])
        Rm = U @ D @ Vt
        s = (S * np.diag(D)).sum() / max((b ** 2).sum(), 1e-12)
        out[i] = s * b @ Rm + A[i].mean(0)
    return out


def trunk_lean(P: np.ndarray) -> np.ndarray:
    v = P[:, 12] - P[:, 0]
    return np.degrees(np.arccos(np.clip(v[:, 1] / np.linalg.norm(v, axis=1), -1, 1)))


def foot_contacts(P: np.ndarray, fps: float, h_tol: float = 0.035, v_tol: float = 0.25) -> np.ndarray:
    """[N, 4] planted flags for ankle/toe points: near the lowest point and slow"""
    y = P[:, FEET, 1]
    floor = np.percentile(y.min(1), 5)
    v = np.zeros_like(y)
    v[1:] = np.linalg.norm(np.diff(P[:, FEET][:, :, [0, 2]], axis=0), axis=2) * fps
    return (y - floor < h_tol) & (v < v_tol)


def skate(P: np.ndarray, contacts: np.ndarray, fps: float) -> float:
    v = np.zeros(contacts.shape)
    v[1:] = np.linalg.norm(np.diff(P[:, FEET][:, :, [0, 2]], axis=0), axis=2) * fps
    return float(100.0 * v[contacts].mean()) if contacts.any() else 0.0


def accel(P: np.ndarray, fps: float) -> float:
    if len(P) < 3:
        return 0.0
    a = (P[2:] - 2 * P[1:-1] + P[:-2]) * fps * fps
    return float(np.linalg.norm(a, axis=-1).mean())


def placed(body, R, root, truth: bool) -> np.ndarray:
    """joint positions as the editor shows a take: pelvis at the travel (x, z), the lowest foot point on the floor plus
    the air (the solver's root y). truth: root y is the pelvis height, so the air is measured from its own floor"""
    _, P = body.fk(R)
    P = P + np.stack([root[:, 0], np.zeros(len(root)), root[:, 2]], 1)[:, None]
    low = P[:, FEET, 1].min(1)
    if truth:
        _, Pt = body.fk(R, root)
        lt = Pt[:, FEET, 1].min(1)
        air = lt - lt.min()
    else:
        air = root[:, 1]
    P[..., 1] += (air - low)[:, None]
    return P


def against_truth(R_gt, root_gt, R, root, fps: float, body_gt=None, body=None) -> dict:
    """body_gt: the performer's body (default mean); body: the body the reconstruction was solved on (default mean).
    Joint positions are compared, so a solver that gets the performer's proportions right is rewarded."""
    bg = body_gt or mean_body()
    b = body or mean_body()
    n = min(len(R_gt), len(R))
    _, Pg = bg.fk(R_gt[:n], root_gt[:n])
    _, Pr = b.fk(R[:n], root[:n])
    rel_g = Pg - Pg[:, :1]
    rel_r = Pr - Pr[:, :1]
    Y = _yaw_align(rel_g, rel_r)
    rel_r = rel_r @ Y.T
    mpjpe = np.linalg.norm(rel_r - rel_g, axis=-1).mean() * 1000
    pa = np.linalg.norm(_procrustes(rel_g, rel_r) - rel_g, axis=-1).mean() * 1000
    # limbs in the pelvis frame of each
    Gg, _ = bg.fk(R_gt[:n])
    Gr, _ = b.fk(R[:n])
    errs = []
    for a, c in LIMBS:
        dg = np.einsum("nji,nj->ni", Gg[:, 0], Pg[:, c] - Pg[:, a])
        dr = np.einsum("nji,nj->ni", Gr[:, 0], Pr[:, c] - Pr[:, a])
        cos = np.sum(dg * dr, 1) / (np.linalg.norm(dg, axis=1) * np.linalg.norm(dr, axis=1))
        errs.append(np.degrees(np.arccos(np.clip(cos, -1, 1))))
    lean = np.abs(trunk_lean(Pr) - trunk_lean(Pg)).mean()
    tg = (root_gt[:n] - root_gt[0])[:, [0, 2]]
    tr = ((root[:n] - root[0]) @ Y.T)[:, [0, 2]]
    con = foot_contacts(Pg, fps)
    sg, sr = placed(bg, R_gt[:n], root_gt[:n], True), placed(b, R[:n], root[:n], False)
    extra = dict(jitter_shown=round(accel(sr, fps) / max(accel(sg, fps), 1e-6), 2),
                 detail_ratio=round(accel(rel_r, fps) / max(accel(rel_g, fps), 1e-6), 2))
    return extra | dict(mpjpe_mm=round(float(mpjpe), 1), pa_mpjpe_mm=round(float(pa), 1), lean_deg=round(float(lean), 2),
                limb_deg=round(float(np.mean(errs)), 2), path_err_m=round(float(np.linalg.norm(tr - tg, axis=1).mean()), 3),
                jitter_ratio=round(accel(Pr, fps) / max(accel(Pg, fps), 1e-6), 2),
                skate_cm_s=round(skate(Pr, con, fps), 1), truth_skate_cm_s=round(skate(Pg, con, fps), 1))


def plausibility(R, root, fps: float) -> dict:
    """for real videos: no truth, only physical and temporal sanity"""
    b = mean_body()
    _, P = b.fk(R, root)
    con = foot_contacts(P, fps)
    floor = np.percentile(P[:, FEET, 1].min(1), 5)
    pen = np.clip(floor - P[:, FEET, 1], 0, None)
    lean = trunk_lean(P)
    return dict(skate_cm_s=round(skate(P, con, fps), 1), contact_ratio=round(float(con.any(1).mean()), 2),
                penetration_cm=round(float(100 * pen.max()), 1), accel_m_s2=round(accel(P, fps), 2),
                lean_mean_deg=round(float(lean.mean()), 1), lean_p95_deg=round(float(np.percentile(lean, 95)), 1))
