"""The SMPL body the editor animates (assets/body/smpl): rest joints, forward kinematics and skinning.

Conventions match BodyMotion.hpp: 24 local joint rotations, +X = the body's left, +Y up, +Z forward, the pelvis rotation
is the root's orientation. Poses are float [N, 72] axis-angle or [N, 24, 3, 3] matrices.
"""
from __future__ import annotations

import sys
from functools import lru_cache
from pathlib import Path

import numpy as np
from scipy.spatial.transform import Rotation

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from cc_paths import asset  # noqa: E402

PARENTS = np.array([-1, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 9, 12, 13, 14, 16, 17, 18, 19, 20, 21])
NAMES = ["pelvis", "l_hip", "r_hip", "spine1", "l_knee", "r_knee", "spine2", "l_ankle", "r_ankle", "spine3", "l_toes",
         "r_toes", "neck", "l_collar", "r_collar", "head", "l_shoulder", "r_shoulder", "l_elbow", "r_elbow", "l_wrist",
         "r_wrist", "l_hand", "r_hand"]


class Body:
    """SMPL rest mesh and joints for a shape (betas, 10 values; zeros = the mean body)."""

    def __init__(self, betas=None, smpl_dir: Path | None = None):
        d = Path(smpl_dir or asset("body/smpl"))
        r = lambda n, t, *s: np.fromfile(d / n, t).reshape(*s)  # noqa: E731
        self.v_template = r("v_template_f32.bin", "<f4", 6890, 3).astype(np.float64)
        self.shapedirs = r("shapedirs_10_f32.bin", "<f4", 10, 6890, 3).transpose(1, 2, 0).astype(np.float64)  # stored [10, V, 3] like the C++ loader
        self.J_reg = r("joint_regressor_f32.bin", "<f4", 24, 6890).astype(np.float64)
        self.weights = r("lbs_weights_f32.bin", "<f4", 6890, 24).astype(np.float64)
        self.faces = r("faces_u16.bin", "<u2", -1, 3).astype(np.int64)
        self.set_shape(np.zeros(10) if betas is None else np.asarray(betas, np.float64))

    def set_shape(self, betas: np.ndarray) -> None:
        self.betas = betas
        self.v_rest = self.v_template + self.shapedirs @ betas
        self.J = self.J_reg @ self.v_rest
        self.offsets = self.J - np.where(PARENTS[:, None] >= 0, self.J[np.maximum(PARENTS, 0)], 0.0)
        self.offsets[0] = 0.0

    @property
    def leg_length(self) -> float:
        """hip to ankle (m), for scaling travel between bodies"""
        return float(np.linalg.norm(self.offsets[4]) + np.linalg.norm(self.offsets[7]))

    def fk(self, R: np.ndarray, root: np.ndarray | None = None):
        """R [N, 24, 3, 3] local rotations -> (global rotations [N, 24, 3, 3], joint positions [N, 24, 3]); the pelvis
        sits at the origin plus root [N, 3]."""
        N = R.shape[0]
        G = np.zeros_like(R)
        P = np.zeros((N, 24, 3))
        for j in range(24):
            p = PARENTS[j]
            if p < 0:
                G[:, j] = R[:, j]
                P[:, j] = 0.0 if root is None else root
            else:
                G[:, j] = G[:, p] @ R[:, j]
                P[:, j] = P[:, p] + np.einsum("nij,j->ni", G[:, p], self.offsets[j])
        return G, P

    def skin(self, R: np.ndarray, root: np.ndarray | None = None) -> np.ndarray:
        """posed vertices [N, 6890, 3] (linear blend skinning, no pose blend shapes)"""
        G, P = self.fk(R, root)
        T = P - np.einsum("njab,jb->nja", G, self.J)                      # joint transform translations
        A = np.einsum("vj,njab->nvab", self.weights, G)
        t = np.einsum("vj,nja->nva", self.weights, T)
        return np.einsum("nvab,vb->nva", A, self.v_rest) + t

    def centre_of_mass(self, R: np.ndarray, root: np.ndarray | None = None, step: int = 7) -> np.ndarray:
        """[N, 3] mean of every step-th posed vertex (SMPL vertices are close to evenly spread over the body's volume
        surface, so this tracks the mass centre within a few cm; a subset keeps long takes cheap)"""
        G, P = self.fk(R, root)
        T = P - np.einsum("njab,jb->nja", G, self.J)
        w = self.weights[::step]
        A = np.einsum("vj,njab->nvab", w, G)
        return (np.einsum("nvab,vb->nva", A, self.v_rest[::step]) + np.einsum("vj,nja->nva", w, T)).mean(1)


@lru_cache(maxsize=1)
def mean_body() -> Body:
    return Body()


def aa_to_mat(pose72: np.ndarray) -> np.ndarray:
    N = pose72.shape[0]
    return Rotation.from_rotvec(pose72.reshape(-1, 3)).as_matrix().reshape(N, 24, 3, 3)


def mat_to_aa(R: np.ndarray) -> np.ndarray:
    N = R.shape[0]
    return Rotation.from_matrix(R.reshape(-1, 3, 3)).as_rotvec().reshape(N, 72)
