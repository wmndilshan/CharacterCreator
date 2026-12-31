"""Foot-locked root travel: the motion's travel is rebuilt from the feet, on the skeleton that will perform it.

While a foot is planted, the pelvis moves exactly opposite to that foot's motion relative to the pelvis, so the
planted foot cannot slide, whatever the body's proportions: a character with shorter legs takes shorter strides. In the
air (or with no contact) the source's travel continues, scaled by leg length. The solver applies it on the performer's
body. The editor (MotionLibrary.cpp loadVideoTake) then only scales that travel by the character's leg length: across
SMPL proportions that adds under 2 cm/s of foot slide (tests/test_mocap_solver.py), so the exact re-lock is left here.
"""
from __future__ import annotations

import numpy as np

from .body import Body, mean_body

FOOT = {0: (7, 10), 1: (8, 11)}   # left, right: ankle and toe joints


def foot_points(R: np.ndarray, body: Body) -> np.ndarray:
    """[N, 2, 2, 3] ankle and toe of each foot, pelvis at the origin (gravity frame)"""
    _, P = body.fk(R)
    return np.stack([P[:, [a, t]] for a, t in FOOT.values()], 1)


def locked_travel(R: np.ndarray, body: Body, planted: np.ndarray, travel_src: np.ndarray, scale: float = 1.0,
                  blend: int = 2) -> np.ndarray:
    """R [N,24,3,3] (gravity frame), planted [N,2] (left, right), travel_src [N,2] (x, z of the source pelvis path)
    -> [N, 2] travel. scale multiplies the source travel where no foot is planted."""
    N = len(R)
    F = foot_points(R, body)
    v_src = np.zeros((N, 2))
    v_src[1:] = np.diff(travel_src, axis=0) * scale
    v = v_src.copy()
    w = np.zeros(N)
    for t in range(1, N):
        acc, n = np.zeros(2), 0
        for k in (0, 1):
            if planted[t, k] and planted[t - 1, k]:
                j = int(np.argmin(F[t, k, :, 1]))            # the lower of ankle / toe carries the weight
                acc += -(F[t, k, j, [0, 2]] - F[t - 1, k, j, [0, 2]])
                n += 1
        if n:
            v[t] = acc / n
            w[t] = 1.0
    # ease in and out of contacts over a couple of frames (no velocity step when a foot lands or lifts)
    if blend > 0:
        k = np.ones(2 * blend + 1) / (2 * blend + 1)
        ws = np.convolve(np.pad(w, blend, mode="edge"), k, "valid")
        v = ws[:, None] * v + (1 - ws[:, None]) * v_src
    return np.cumsum(v, axis=0) - v[0]


def planted_lr(contacts4: np.ndarray) -> np.ndarray:
    """[N,4] (L heel, L toe, R heel, R toe) -> [N,2]"""
    return np.stack([contacts4[:, 0] | contacts4[:, 1], contacts4[:, 2] | contacts4[:, 3]], 1)


def retarget_root(R: np.ndarray, root: np.ndarray, contacts4: np.ndarray, src: Body | None, dst: Body) -> np.ndarray:
    """root [N,3] (x, z travel; y airborne) of a solved take -> root for body dst"""
    src = src or mean_body()
    s = dst.leg_length / src.leg_length
    tr = locked_travel(R, dst, planted_lr(contacts4), root[:, [0, 2]], s)
    return np.stack([tr[:, 0], root[:, 1] * s, tr[:, 1]], 1)
