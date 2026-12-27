"""The studio head's extra skin points on the person's own surface.

The studio mesh is FLAME plus ~4600 extra points (finer faces, lid and nostril linings). The extra points come from one
modelled head and carry its relief: up to 0.9 mm of somebody else's folds beside the nose, on the cheeks and at the
inner eye corners, which show as dents on every other face. Those that lie on the open face skin are placed on the
fitted surface instead (flat between its corners: the shading normals round it, and a curved placement dents tight
smile folds); linings, lids, lips and nostrils keep their modelled shape.
"""
from __future__ import annotations

import numpy as np

MAX_RELIEF_M = 0.0016      # farther from the surface it is a lining, not relief


def vertex_normals(V, F):
    n = np.zeros_like(V)
    f = np.cross(V[F[:, 1]] - V[F[:, 0]], V[F[:, 2]] - V[F[:, 0]])
    for k in range(3):
        np.add.at(n, F[:, k], f)
    return n / (np.linalg.norm(n, axis=1, keepdims=True) + 1e-15)


def nearest(X, V, F, k=24):
    """closest point on the triangles F of V: (distance, triangle, barycentric weights)"""
    from scipy.spatial import cKDTree
    k = min(k, len(F))
    cand = cKDTree(V[F].mean(1)).query(X, k=k)[1].reshape(len(X), k)
    best, tri, bary = np.full(len(X), np.inf), np.zeros(len(X), int), np.zeros((len(X), 3))
    for j in range(k):
        i = cand[:, j]
        a, b, c = V[F[i, 0]], V[F[i, 1]], V[F[i, 2]]
        n = np.cross(b - a, c - a)
        nn = np.maximum((n * n).sum(1), 1e-30)
        u = (np.cross(c - b, X - b) * n).sum(1) / nn
        v = (np.cross(a - c, X - c) * n).sum(1) / nn
        w = np.clip(np.stack([u, v, 1 - u - v], 1), 0, 1)
        w /= w.sum(1, keepdims=True)
        d = np.linalg.norm((V[F[i]] * w[..., None]).sum(1) - X, axis=1)
        m = d < best
        best[m], tri[m], bary[m] = d[m], i[m], w[m]
    return best, tri, bary


class Settle:
    """which extra points to place, and where on FLAME's triangles; found once on the base head"""

    def __init__(self, base, F, studio_skin_tris, masks, eyeballs, lids_m=0.0045):
        n = 5023
        skip = np.zeros(n, bool)
        for k in ("left_eyeball", "right_eyeball", "left_ear", "right_ear", "neck", "boundary", "scalp"):
            skip[np.asarray(masks[k])] = True
        eye = base[np.asarray(eyeballs)]
        from scipy.spatial import cKDTree
        t = cKDTree(eye)
        lips = np.zeros(n, bool)
        lips[np.asarray(masks["lips"])] = True
        self.F = F[~skip[F].any(1) & ~lips[F].all(1)]        # up to the border of the lips
        nose = np.zeros(n, bool)
        nose[np.asarray(masks["nose"])] = True
        ids = np.unique(studio_skin_tris)
        ids = ids[ids >= n]
        d, tri, bary = nearest(base[ids], base[:n], self.F)
        facing = (vertex_normals(base, studio_skin_tris)[ids]
                  * vertex_normals(base[:n], F)[self.F[tri]].mean(1)).sum(1)
        ok = (d < MAX_RELIEF_M) & (facing > 0.75) & (t.query(base[ids])[0] > lids_m)
        # the wings and the base of the nose are modelled around the nostrils
        tip = base[np.asarray(masks["nose"])][:, 1].min()
        ok &= ~(nose[self.F[tri]].all(1) & (base[ids, 1] < tip + 0.016))
        self.ids, self.tri, self.bary = ids[ok], tri[ok], bary[ok]
        self.relief_mm = d[ok] * 1e3

    def place(self, V_studio, V_flame):
        """V_studio with the chosen points on V_flame's surface"""
        out = V_studio.copy()
        out[self.ids] = (V_flame[self.F[self.tri]] * self.bary[..., None]).sum(1)
        return out
