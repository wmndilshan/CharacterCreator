"""Stage 2b profile-silhouette residual (pipeline/profile_silhouette.py, phase 8).

Deterministic and asset-free: a synthetic profile contour rasterised the way photo_points._rows_front produces it
(integer most-forward pixel per row, a steep nose base), the legacy "row" term and the phase-8 modes. Covers the
legacy expression, continuity / derivative behaviour, the normal distance, the fixed anatomical weights, the crop
fade, invalid contours, the facing convention, the mode switch, and a small camera fit's convergence and
perturbation stability. The builder-level measurements are in docs/research/profile-silhouette-phase8.md."""
import importlib
import os
import sys
import unittest
from pathlib import Path
from unittest import mock

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "pipeline"))
import profile_silhouette as ps  # noqa: E402

SMOOTH_MODES = ("smooth", "smooth_anat", "normal", "normal_anat")


def shape_x(y):
    """a profile-like forward contour (px): forehead slope, a nose bump with a steep base, lips"""
    y = np.asarray(y, np.float64)
    nose = 55.0 / (1.0 + np.exp((y - 215.0) / 1.5)) * np.exp(-((y - 190.0) / 30.0) ** 2) * 1.6
    lips = 12.0 * np.exp(-((y - 250.0) / 8.0) ** 2)
    return 300.0 + 0.12 * (y - 100.0) + nose + lips


def side_fit(facing_right=True, gap=False, W=600):
    rows = np.arange(80, 321, dtype=np.float64)
    front = np.round(shape_x(rows))
    if not facing_right:
        front = (W - 1) - front
    if gap:                                   # a parse hole under the nose (rows with no face pixel)
        keep = (rows < 218) | (rows > 223)
        rows, front = rows[keep], front[keep]
    pts = {"nasion": np.array([300.0, 130.0]), "menton": np.array([330.0, 300.0])}
    h = 170.0
    return {"rows": rows, "front": front, "pts": pts, "y_lo": 130.0 - 0.15 * h, "y_hi": 300.0 - 0.03 * h,
            "sil_anat_w": None}


def legacy(pm, sf, wc):
    """the pre-phase-8 inline expression of photo_to_character.view_residuals"""
    inr = (pm[:, 1] >= sf["y_lo"]) & (pm[:, 1] <= sf["y_hi"])
    cx = np.interp(pm[:, 1], sf["rows"], sf["front"])
    return np.where(inr, wc * (pm[:, 0] - cx), 0.0)


def with_weights(sf, n):
    sf = dict(sf)
    sf["sil_anat_w"] = np.ones(n)
    return sf


class LegacyModeTest(unittest.TestCase):
    def test_row_mode_is_the_legacy_expression(self):
        sf = side_fit()
        rng = np.random.default_rng(0)
        pm = np.stack([rng.uniform(250, 400, 200), rng.uniform(60, 340, 200)], axis=1)
        np.testing.assert_array_equal(ps.residual(pm, sf, 0.55, "row"), legacy(pm, sf, 0.55))

    def test_default_mode_is_row_and_unknown_modes_fail(self):
        with mock.patch.dict(os.environ, {}, clear=False):
            os.environ.pop("CC_PROFILE_SILHOUETTE", None)
            import profile_gate as pg
            pg = importlib.reload(pg)
            self.assertEqual(pg.SILHOUETTE_MODE, "row")
            os.environ["CC_PROFILE_SILHOUETTE"] = "nearest"
            with self.assertRaises(ValueError):
                importlib.reload(pg)
            os.environ["CC_PROFILE_SILHOUETTE"] = "smooth_anat"
            self.assertEqual(importlib.reload(pg).SILHOUETTE_MODE, "smooth_anat")
        os.environ.pop("CC_PROFILE_SILHOUETTE", None)
        importlib.reload(pg)
        with self.assertRaises(ValueError):
            ps.residual(np.zeros((1, 2)), side_fit(), 1.0, "nearest")


class ProvenanceTest(unittest.TestCase):
    def test_meta_records_the_mode_and_its_constants(self):
        self.assertEqual(ps.provenance("row"), {"mode": "row"})
        p = ps.provenance("smooth_anat")
        self.assertEqual(p["mode"], "smooth_anat")
        self.assertEqual(p["sigma_face_h"], ps.SIGMA_FACE_H)
        self.assertEqual(set(p), {"mode", "sigma_face_h", "taper_t", "crop_fade_face_h"})


class ContinuityTest(unittest.TestCase):
    """the phase-8 root cause: the legacy target is piecewise linear between integer rows of an integer staircase, so
    dr/dy jumps at every row; the smoothed spline target is C2"""

    def d2_max(self, mode, dt):
        sf = with_weights(side_fit(), 1)
        ys = np.arange(150.0, 290.0, dt)
        r = np.array([ps.residual(np.array([[320.0, y]]), sf, 1.0, mode)[0] for y in ys])
        return np.abs(np.diff(r, 2)).max()

    def test_smooth_modes_are_c1_legacy_is_not(self):
        for mode in SMOOTH_MODES:
            a, b = self.d2_max(mode, 0.02), self.d2_max(mode, 0.01)
            self.assertLess(b, 0.4 * a, mode)              # O(dt^2): halving dt quarters the second difference
        a, b = self.d2_max("row", 0.02), self.d2_max("row", 0.01)
        self.assertGreater(b, 0.4 * a)                     # O(dt): a kink at every row

    def test_two_point_derivative_matches_the_local_trend(self):
        rng = np.random.default_rng(1)
        ys = rng.uniform(150, 290, 60)
        worst = {}
        for mode in ("row",) + SMOOTH_MODES:
            sf = with_weights(side_fit(), 1)
            f = lambda y: ps.residual(np.array([[320.0, y]]), sf, 1.0, mode)[0]
            errs = []
            for y in ys:
                d_fd = (f(y + 1.5e-8) - f(y)) / 1.5e-8        # scipy's 2-point step on an O(100) coordinate ~ 1e-6
                d_w = (f(y + 0.25) - f(y - 0.25)) / 0.5
                errs.append(abs(d_fd - d_w) / (abs(d_w) + 1.0))
            worst[mode] = max(errs)
        for mode in SMOOTH_MODES:
            self.assertLess(worst[mode], 0.15, (mode, worst))
        self.assertGreater(worst["row"], 10 * worst["smooth"], worst)   # real contours: 20-60 % (phase-8 report)

    def test_fixed_weight_modes_do_not_switch_at_the_window_edge(self):
        sf = side_fit()
        for mode in ("smooth_anat", "normal_anat"):
            s = with_weights(sf, 1)
            ys = np.linspace(sf["y_lo"] - 1e-3, sf["y_lo"] + 1e-3, 21)
            r = np.array([ps.residual(np.array([[350.0, y]]), s, 1.0, mode)[0] for y in ys])
            self.assertLess(np.abs(np.diff(r)).max(), 1e-2, mode)
        ys = np.linspace(sf["y_lo"] - 1e-3, sf["y_lo"] + 1e-3, 21)
        r = np.array([ps.residual(np.array([[350.0, y]]), sf, 1.0, "smooth")[0] for y in ys])
        self.assertGreater(np.abs(np.diff(r)).max(), 1.0)  # row-window modes switch the residual on

    def test_parse_gap_is_bridged_continuously(self):
        sf = with_weights(side_fit(gap=True), 1)
        ys = np.arange(214.0, 228.0, 0.01)
        r = np.array([ps.residual(np.array([[320.0, y]]), sf, 1.0, "smooth_anat")[0] for y in ys])
        self.assertTrue(np.all(np.isfinite(r)))
        self.assertLess(np.abs(np.diff(r)).max(), 1.0)


class GeometryTest(unittest.TestCase):
    def test_normal_distance_is_exact_for_a_straight_contour(self):
        rows = np.arange(0.0, 400.0)
        a, b = 0.7, 100.0
        sf = {"rows": rows, "front": a * rows + b, "pts": {"nasion": np.array([0.0, 50.0]), "menton": np.array([0.0, 350.0])},
              "y_lo": 0.0, "y_hi": 400.0}
        p = np.array([[260.0, 180.0], [140.0, 210.0]])
        perp = (p[:, 0] - (a * p[:, 1] + b)) / np.sqrt(1 + a * a)
        np.testing.assert_allclose(ps.residual(p, sf, 1.0, "normal"), perp, atol=1e-6)

    def test_normal_distance_gain_is_bounded_where_the_contour_is_steep(self):
        sf = side_fit()
        c = ps.contour(sf)
        grid = np.arange(205.0, 225.0, 0.05)
        yc = float(grid[np.argmax(np.abs(c.dx(grid)))])
        steep = float(np.abs(c.dx(yc)))
        self.assertGreater(steep, 5.0)                     # the nose base: a near-horizontal contour segment
        xf = float(c.x(yc))                                # a fixed image point on the contour, moved vertically
        ys = np.arange(yc - 0.5, yc + 0.5, 0.01)
        gain = {m: np.abs(np.diff([ps.residual(np.array([[xf, y]]), sf, 1.0, m)[0] for y in ys]) / 0.01).max()
                for m in ("normal", "smooth")}
        self.assertLess(gain["normal"], 1.5, gain)         # distance: about 1 px per px
        self.assertGreater(gain["smooth"], 0.9 * steep, gain)   # the horizontal residual inherits |dx/dy|

    def test_single_row_outlier_is_attenuated(self):
        sf = side_fit()
        spike = dict(sf)
        spike["front"] = sf["front"].copy()
        k = int(np.searchsorted(sf["rows"], 160.0))
        spike["front"][k] += 40.0                          # one mislabelled parse row
        d = abs(ps.contour(spike).x(160.0) - ps.contour(sf).x(160.0))
        self.assertLess(d, 40.0 * 0.5)

    def test_facing_left_mirrors_the_residual(self):
        W = 600
        r_ = side_fit(True, W=W)
        l_ = side_fit(False, W=W)
        pm = np.array([[330.0, 200.0], [310.0, 250.0], [345.0, 170.0]])
        pm_l = pm.copy(); pm_l[:, 0] = (W - 1) - pm[:, 0]
        for mode in ("row", "smooth", "normal"):
            np.testing.assert_allclose(ps.residual(pm_l, l_, 1.0, mode), -ps.residual(pm, r_, 1.0, mode), atol=1e-9)

    def test_invalid_contours_are_refused(self):
        with self.assertRaises(ValueError):
            ps.SmoothContour(np.arange(3.0), np.arange(3.0), 1.0)
        with self.assertRaises(ValueError):
            ps.SmoothContour(np.arange(10.0), np.r_[np.arange(9.0), np.nan], 1.0)


class AnatomicalWeightTest(unittest.TestCase):
    def test_window_maps_to_model_heights(self):
        sf = side_fit()
        t_lo, t_hi = ps.window_t(sf)
        self.assertAlmostEqual(t_lo, 0.03, places=9)       # y_hi = menton - 0.03 h
        self.assertAlmostEqual(t_hi, 1.15, places=9)       # y_lo = nasion - 0.15 h
        nas, men = 0.05, -0.07                              # model y (up), metres
        y = men + np.array([-0.5, 0.0, 0.03, 0.5, 1.0, 1.15, 1.6]) * (nas - men)
        w = ps.anatomical_weights(y, nas, men, sf)
        self.assertEqual(w[0], 0.0)
        self.assertEqual(w[-1], 0.0)
        np.testing.assert_allclose(w[[3, 4]], 1.0)
        np.testing.assert_allclose(w[[2, 5]], 0.5, atol=1e-12)   # the ramps are centred on the window edges
        self.assertTrue(np.all((w >= 0) & (w <= 1)))

    def test_crop_factor_fades_smoothly_past_the_contour(self):
        sf = side_fit()
        c = ps.contour(sf)
        fh = ps.face_h(sf)
        L = ps.CROP_FADE_FACE_H * fh
        self.assertEqual(ps.crop_factor(np.array([c.y0 + L + 1, c.y1 - L - 1]), c, fh).tolist(), [1.0, 1.0])
        self.assertEqual(ps.crop_factor(np.array([c.y0 - 1, c.y1 + 1]), c, fh).tolist(), [0.0, 0.0])
        ys = np.linspace(c.y0 - 2, c.y0 + L + 2, 4001)
        f = ps.crop_factor(ys, c, fh)
        self.assertLess(np.abs(np.diff(f, 2)).max(), 1e-5)  # C1 smoothstep


class CameraFitTest(unittest.TestCase):
    """a profile camera (scale, tx, ty) fitted to the rasterised contour from many nearby starts: the smoothed modes
    converge (not on xtol) and agree; this is the phase-8 instability in miniature"""

    def fit(self, mode, x0):
        from scipy.optimize import least_squares
        sf = side_fit()
        ym = np.linspace(140.0, 292.0, 50)
        M = np.stack([shape_x(ym) - 300.0, ym - 200.0], axis=1)       # model midline, centred
        sf_w = dict(sf, sil_anat_w=np.ones(len(ym)))

        def res(p):
            s, tx, ty = np.exp(p[0]), p[1], p[2]
            pm = np.stack([s * M[:, 0] + 300.0 + tx, s * M[:, 1] + 200.0 + ty], axis=1)
            return ps.residual(pm, sf_w, 1.0, mode)
        return least_squares(res, x0, loss="soft_l1", f_scale=8.0, max_nfev=200)

    def test_smooth_fit_converges_and_is_stable_under_start_perturbations(self):
        rng = np.random.default_rng(3)
        starts = [np.array([0.02, 1.5, -2.0]) + 1e-5 * rng.standard_normal(3) for _ in range(5)]
        for mode in ("smooth", "smooth_anat"):
            sols = [self.fit(mode, x) for x in starts]
            self.assertTrue(all(s.status in (1, 2, 4) for s in sols), (mode, [s.status for s in sols]))
            X = np.array([s.x for s in sols])
            self.assertLess(np.ptp(X, axis=0).max(), 1e-3, mode)
            self.assertLess(abs(X[0, 2]), 1.0, mode)               # ty recovered to within a pixel
            self.assertLess(abs(X[0, 0]), 0.01, mode)              # scale within 1 %


if __name__ == "__main__":
    unittest.main()
