"""Smooth auricles for photo heads.

The studio head's fine ear points hang on FLAME's coarse ones. When photo_ears.py scales, tilts and reshapes the auricle to the
photographs, neighbouring points move unevenly: the rim turns angular and the lobe gets teeth where it meets the cheek. This
takes out what is finer than the folds of an ear and keeps its size (Taubin 1995: a smoothing step and a slightly larger step back).

    python pipeline/ear_surface.py <photo build folder> ...      gives existing builds the smooth ears, once
"""
from __future__ import annotations

import json
import shutil
import sys
from pathlib import Path

import numpy as np

from skin_measure import read_skin

ROUNDS, STEP, BACK = 12, 0.5, -0.53
# the ears in the shared texture layout: u from, u to, v from, v to
AREAS = ((0.09, 0.20, 0.33, 0.63), (0.80, 0.91, 0.33, 0.63))


def ear_points(V, vt, F, FT):
    """mask of the points of both auricles"""
    uv = np.full((len(V), 2), -1.0)
    uv[F.ravel()] = vt[FT.ravel()]
    m = np.zeros(len(V), bool)
    for a, b, c, d in AREAS:
        m |= (uv[:, 0] > a) & (uv[:, 0] < b) & (uv[:, 1] > c) & (uv[:, 1] < d)
    return m & (np.abs(V[:, 0]) > 0.055) & (V[:, 2] < 0.0)


def smooth(V, F, ear, rounds=ROUNDS):
    """V with the points `ear` smoothed, fading out over the three rings of points at their border"""
    import scipy.sparse as sp
    n = len(V)
    e = np.unique(np.sort(np.concatenate([F[:, [0, 1]], F[:, [1, 2]], F[:, [2, 0]]]), 1), axis=0)
    w = 1 / np.maximum(np.linalg.norm(V[e[:, 0]] - V[e[:, 1]], axis=1), 2e-4)
    A = sp.coo_matrix((np.r_[w, w], (np.r_[e[:, 0], e[:, 1]], np.r_[e[:, 1], e[:, 0]])), (n, n)).tocsr()
    A = sp.diags(1 / np.maximum(np.asarray(A.sum(1)).ravel(), 1e-9)) @ A
    m = ear.astype(float)
    for _ in range(3):
        m = np.minimum(m, A @ m)
    X = np.asarray(V, float).copy()
    for _ in range(rounds):
        for k in (STEP, BACK):
            X += k * m[:, None] * (A @ X - X)
    X[m == 0] = V[m == 0]
    return X


def apply(folder):
    d = Path(folder).resolve()
    if d.name == "studio_photo":
        raise SystemExit("studio_photo is a protected reference build")
    meta = json.loads((d / "character_meta.json").read_text())
    if meta.get("ears_smoothed") or not (meta.get("photo_ears") or {}).get("accepted"):
        return False
    obj = d / "head.obj"
    V, vt, F, FT = read_skin(obj)
    X = smooth(V, F, ear_points(V, vt, F, FT))
    lines, i = obj.read_text().splitlines(), 0
    for k, ln in enumerate(lines):
        if ln.startswith("v "):
            if np.any(X[i] != V[i]):
                lines[k] = " ".join(["v", *(f"{c:.6f}" for c in X[i]), *ln.split()[4:]])
            i += 1
    shutil.copy2(obj, d / "head_before_ear_smoothing.obj")
    obj.write_text("\n".join(lines) + "\n")
    meta["ears_smoothed"] = True
    (d / "character_meta.json").write_text(json.dumps(meta, indent=1))
    return True


if __name__ == "__main__":
    for f in sys.argv[1:]:
        print(f, "ears smoothed" if apply(f) else "left as it is (done before, or not fitted to photos)")
