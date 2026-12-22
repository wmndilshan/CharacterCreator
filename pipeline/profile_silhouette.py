"""Stage 2b profile-silhouette residual (phase 8, docs/research/profile-silhouette-phase8.md).

The side-view fit compares the projected FLAME midline (a fixed vertex set) with the photo's profile contour: per image
row, the most forward pixel of the parsed face (photo_points._rows_front). The legacy term ("row") is

    r_i = w * (x_i - interp(y_i; rows, front))          for midline vertices whose projected row y_i is in [y_lo, y_hi]

and phase 8 measured why the solver stalls on it (xtol at optimality 1e2..1e4) and amplifies 1e-5 start perturbations
into ~1 mm of face change:
  1. the target is an integer staircase in x linearly interpolated between integer rows: dr/dy jumps at every row, so
     the 2-point Jacobian (step ~1e-8) sees one row segment's slope, 20-60 % off the local trend;
  2. the residual is horizontal: its gain to a vertical error is |dx/dy| of the contour, up to ~40 px/px under the nose;
  3. the vertex set is chosen by projected row, so residuals switch on/off when a vertex crosses the window edge;
  4. a vertex projected outside the contour's rows (a photo that crops the forehead) is held to a clamped target.

Modes (CC_PROFILE_SILHOUETTE, research; "row" is the default and is byte-identical to the pre-phase-8 builder):
  row          legacy term above
  smooth       fixes (1): Gaussian-smoothed contour as a C2 cubic spline; horizontal residual; legacy row window
  smooth_anat  fixes (1)+(3)+(4): smooth contour, horizontal residual, fixed anatomical weights x crop fade
  normal       fixes (1)+(2): signed distance to the smoothed contour along its normal (first order); legacy window
  normal_anat  fixes (1)+(2)+(3)+(4)
"fixed anatomical weights": per midline vertex, constant for the solve, from the vertex's height between the model
nasion and menton (the image window mapped into the model); "crop fade": a smooth factor that fades a vertex out when
it projects past the contour's first / last row.

The gate (profile_gate.py) keeps measuring the legacy geometric residual in every mode, so its frozen thresholds keep
their meaning."""
from __future__ import annotations

import os

import numpy as np

MODES = ("row", "smooth", "smooth_anat", "normal", "normal_anat")
SIGMA_FACE_H = float(os.environ.get("CC_PROFILE_SIL_SIGMA", "0.012"))   # contour smoothing, x nasion-menton height (px); >= 1 px
# (0.012 frozen on the development subjects, phase 8 section I; 0.006 / 0.003 were less stable)
TAPER_T = 0.03              # anatomical weight ramp, fraction of the nasion-menton height
CROP_FADE_FACE_H = 0.03     # fade length past the contour's row extent, fraction of the nasion-menton height


def provenance(mode: str) -> dict:
    """what the build's meta records about the silhouette term"""
    if mode == "row":
        return {"mode": "row"}
    return {"mode": mode, "sigma_face_h": SIGMA_FACE_H, "taper_t": TAPER_T, "crop_fade_face_h": CROP_FADE_FACE_H}


class SmoothContour:
    """x_s(y): the per-row forward contour, gaps filled linearly, Gaussian-smoothed (sigma px), as a C2 cubic spline
    on the contiguous row grid. Evaluation clamps y to the grid (the anatomical mode fades such vertices out)."""

    def __init__(self, rows: np.ndarray, front: np.ndarray, sigma_px: float):
        from scipy.interpolate import CubicSpline
        from scipy.ndimage import gaussian_filter1d
        rows = np.asarray(rows, np.float64)
        front = np.asarray(front, np.float64)
        if rows.size < 4 or not np.all(np.isfinite(front)):
            raise ValueError("contour needs >= 4 finite rows")
        y = np.arange(np.floor(rows.min()), np.ceil(rows.max()) + 1.0)
        x = np.interp(y, rows, front)
        if sigma_px > 0:
            x = gaussian_filter1d(x, float(sigma_px), mode="nearest")
        self.y0, self.y1 = float(y[0]), float(y[-1])
        self.sigma_px = float(sigma_px)
        self._cs = CubicSpline(y, x, bc_type="natural")
        self._d1 = self._cs.derivative(1)

    def x(self, y):
        return self._cs(np.clip(y, self.y0, self.y1))

    def dx(self, y):
        return self._d1(np.clip(y, self.y0, self.y1))


def _smoothstep(u):
    u = np.clip(u, 0.0, 1.0)
    return u * u * (3.0 - 2.0 * u)


def face_h(sf: dict) -> float:
    return abs(float(sf["pts"]["nasion"][1] - sf["pts"]["menton"][1]))


def contour(sf: dict) -> SmoothContour:
    """the view's smoothed contour (cached in the side-fit dict)"""
    c = sf.get("_sil_contour")
    if c is None:
        c = SmoothContour(sf["rows"], sf["front"], max(1.0, SIGMA_FACE_H * face_h(sf)))
        sf["_sil_contour"] = c
    return c


def window_t(sf: dict) -> tuple[float, float]:
    """the image's trusted row window [y_lo, y_hi] as heights t between menton (0) and nasion (1): y_lo is above the
    nasion (t > 1), y_hi just above the menton"""
    yn, ym = float(sf["pts"]["nasion"][1]), float(sf["pts"]["menton"][1])
    h = ym - yn
    if abs(h) < 1e-6:
        raise ValueError("no nasion-menton height")
    return (ym - float(sf["y_hi"])) / h, (ym - float(sf["y_lo"])) / h


def anatomical_weights(mid_y: np.ndarray, nasion_y: float, menton_y: float, sf: dict) -> np.ndarray:
    """fixed per-vertex weights in [0, 1]: the model midline vertex's height t between the model menton and nasion
    (template + the identity entering the stage; constant during the solve) inside the image window, with TAPER_T
    ramps. Model y is up, image y is down; t is the same anatomical fraction in both."""
    h = float(nasion_y - menton_y)
    if abs(h) < 1e-9:
        raise ValueError("no model nasion-menton height")
    t = (np.asarray(mid_y, np.float64) - menton_y) / h
    t_lo, t_hi = window_t(sf)
    return _smoothstep((t - t_lo) / TAPER_T + 0.5) * _smoothstep((t_hi - t) / TAPER_T + 0.5)


def crop_factor(py: np.ndarray, c: SmoothContour, fh: float) -> np.ndarray:
    """1 inside the contour's rows, smoothly 0 within CROP_FADE_FACE_H * face height past the first / last row"""
    L = max(1.0, CROP_FADE_FACE_H * fh)
    return _smoothstep((py - c.y0) / L) * _smoothstep((c.y1 - py) / L)


def residual(pm: np.ndarray, sf: dict, wc: float, mode: str) -> np.ndarray:
    """per midline vertex silhouette residual (px) in the given mode; pm: projected midline (n, 2) in image px.
    The legacy "row" mode reproduces the pre-phase-8 expression exactly (see module doc)."""
    if mode == "row":
        inr = (pm[:, 1] >= sf["y_lo"]) & (pm[:, 1] <= sf["y_hi"])
        cx = np.interp(pm[:, 1], sf["rows"], sf["front"])
        return np.where(inr, wc * (pm[:, 0] - cx), 0.0)
    if mode not in MODES:
        raise ValueError(f"unknown silhouette mode {mode!r}")
    c = contour(sf)
    r = pm[:, 0] - c.x(pm[:, 1])
    if mode.startswith("normal"):
        r = r / np.sqrt(1.0 + c.dx(pm[:, 1]) ** 2)      # signed distance along the contour normal (first order)
    if mode.endswith("_anat"):
        return wc * sf["sil_anat_w"] * crop_factor(pm[:, 1], c, face_h(sf)) * r
    inr = (pm[:, 1] >= sf["y_lo"]) & (pm[:, 1] <= sf["y_hi"])
    return np.where(inr, wc * r, 0.0)
