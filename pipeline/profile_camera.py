"""Front-informed side-camera prior (phase 9, research, opt-in: CC_PROFILE_CAMERA_PRIOR=on).

Each side profile has its own free orthographic camera (Rodrigues rotation, log scale, translation). Phase 8 measured
that its yaw is first-order unobservable from the midline silhouette near +-90 deg (rotating the head about the
vertical axis barely moves the outline), and that the pitch trades against the face's shape. The only camera
knowledge the builder has without calibration is the capture protocol itself: a profile is the same head seen with
the camera turned by about 90 deg about the vertical axis, at about the same height. This module states exactly that,
as a soft prior on the side camera's rotation relative to the front camera's fitted rotation:

    E = R_side R_front^T Ry(yaw0)^T,  yaw0 = +90 deg (profile facing right) or -90 deg (facing left)
    residual = (F_SCALE_PX / sigma) * log(E)   (a 3-vector: pitch, yaw and roll error, radians)

so a 1-sigma deviation costs what one point at the solver's robust scale costs. There is no scale or translation
prior: the side photo may be taken at another distance or crop. sigma (10 deg) is a stated tolerance of hand-held
capture, not a measured calibration; nothing here reads the render camera.
"""
from __future__ import annotations

import os

import numpy as np

SCHEMA = "cc_profile_camera_prior_v1"
ENABLED = os.environ.get("CC_PROFILE_CAMERA_PRIOR", "off").strip().lower() in ("1", "on", "true", "yes")
SIGMA_DEG = float(os.environ.get("CC_PROFILE_CAMERA_PRIOR_SIGMA_DEG", "10"))
F_SCALE_PX = 8.0        # the profile solve's soft_l1 f_scale


def ry(a: float) -> np.ndarray:
    c, s = np.cos(a), np.sin(a)
    return np.array([[c, 0.0, s], [0.0, 1.0, 0.0], [-s, 0.0, c]])


def log_so3(R: np.ndarray) -> np.ndarray:
    """rotation vector of R (radians), stable near 0 and pi"""
    c = np.clip((np.trace(R) - 1.0) / 2.0, -1.0, 1.0)
    th = float(np.arccos(c))
    w = np.array([R[2, 1] - R[1, 2], R[0, 2] - R[2, 0], R[1, 0] - R[0, 1]])
    if th < 1e-6:
        return 0.5 * w
    if np.pi - th < 1e-4:     # near pi: axis from the symmetric part
        A = (R + np.eye(3)) / 2.0
        ax = np.sqrt(np.clip(np.diag(A), 0.0, None))
        i = int(np.argmax(ax))
        ax = A[:, i] / max(np.sqrt(A[i, i]), 1e-12)
        return th * ax / np.linalg.norm(ax)
    return th / (2.0 * np.sin(th)) * w


def nominal_yaw(facing: str) -> float:
    """the profile's nominal yaw relative to the front camera (radians): the solver's own initialisation convention"""
    return np.pi / 2 if facing == "right" else -np.pi / 2


def relative_error(R_front: np.ndarray, R_side: np.ndarray, facing: str) -> np.ndarray:
    """rotation vector (rad) of the side camera's deviation from the nominal profile, relative to the front camera"""
    return log_so3(R_side @ R_front.T @ ry(nominal_yaw(facing)).T)


def residual(R_front: np.ndarray, R_side: np.ndarray, facing: str, sigma_deg: float = SIGMA_DEG) -> np.ndarray:
    return (F_SCALE_PX / np.radians(sigma_deg)) * relative_error(R_front, R_side, facing)


def relative_angles_deg(R_front: np.ndarray, R_side: np.ndarray) -> dict:
    """reporting: yaw / pitch / roll (deg) of R_side R_front^T, yaw about the vertical (as the phase-8 probe)"""
    Rr = R_side @ R_front.T
    return {"yaw": float(np.degrees(np.arctan2(Rr[0, 2], Rr[2, 2]))),
            "pitch": float(np.degrees(np.arcsin(np.clip(-Rr[1, 2], -1, 1)))),
            "roll": float(np.degrees(np.arctan2(Rr[1, 0], Rr[1, 1])))}


def provenance(enabled: bool = ENABLED) -> dict:
    return {"schema": SCHEMA, "enabled": bool(enabled), "sigma_deg": SIGMA_DEG, "f_scale_px": F_SCALE_PX,
            "centre": "side camera = front camera turned +-90 deg about the vertical (capture protocol, not calibration)",
            "scale_prior": False}
