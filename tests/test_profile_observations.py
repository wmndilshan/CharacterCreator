"""Side-profile observation validator and side-camera prior (pipeline/profile_observations.py, profile_camera.py,
phase 9) and their profile-status reporting (profile_gate.status).

Deterministic and asset-free: a synthetic right-facing profile parse (skin head ellipse, hair behind, a nose label,
lip labels, an eye, an ear) with hand-placed anatomical points on its outline, then single defects of the kinds the
phase-9 benchmark audit found (no nose label, a point behind the outline from a mislabelled notch, a menton in the
neck, an ear blob on the chin, no facial-feature labels, missing lip labels). Measurements on the scan benchmark are
in docs/research/profile-observation-phase9.md."""
import importlib
import os
import subprocess
import sys
import unittest
from pathlib import Path
from unittest import mock

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "pipeline"))
import profile_camera as pc  # noqa: E402
import profile_gate as pg  # noqa: E402
import profile_observations as po  # noqa: E402

H = W = 420
NAS, PRN, SBN, ULP, STO, LLP, MEN = 150, 210, 240, 262, 270, 280, 360


def ellipse_front(y):
    return 200.0 + 110.0 * np.sqrt(np.clip(1.0 - ((np.asarray(y, float) - 220.0) / 170.0) ** 2, 0.0, None))


def make_parse(nose=True, lips=True, eye=True, ear=True, chin_ear=False, neck_block=False):
    yy, xx = np.mgrid[0:H, 0:W]
    lab = np.zeros((H, W), np.uint8)
    inside = ((xx - 200.0) / 110.0) ** 2 + ((yy - 220.0) / 170.0) ** 2 <= 1.0
    lab[inside] = po.SKIN
    lab[inside & (xx < 150)] = po.HAIR
    if neck_block:      # a neck going straight down under the chin: the outline never retreats
        lab[300:H, 200:int(ellipse_front(300))] = po.SKIN
    if nose:
        poly = np.array([[ellipse_front(185) - 4, 185], [ellipse_front(PRN) + 40, PRN], [ellipse_front(238) - 4, 238]], np.int32)
        import cv2
        cv2.fillPoly(lab, [poly], int(po.NOSE))
    if lips:
        for y0, y1, lb in ((258, 268, po.ULIP), (272, 286, po.LLIP)):
            for y in range(y0, y1):
                lab[y, int(ellipse_front(y)) - 12:int(ellipse_front(y)) + 1] = lb
    if eye:
        lab[((xx - 265) / 10.0) ** 2 + ((yy - 172) / 5.0) ** 2 <= 1.0] = po.LEYE
    if ear:
        lab[((xx - 130) / 15.0) ** 2 + ((yy - 240) / 25.0) ** 2 <= 1.0] = po.LEAR
    if chin_ear:
        lab[352:356, 250:254] = po.LEAR
    return lab


def make_points(lab):
    front = po._rows_front((lab != 0) & (lab != po.CLOTH), 1)
    p = {n: (float(front[y]), float(y)) for n, y in (("nasion", NAS), ("pronasale", PRN), ("subnasale", SBN),
                                                       ("upper_lip", ULP), ("stomion", STO), ("lower_lip", LLP),
                                                       ("menton", MEN))}
    p.update(ear_top=(130.0, 218.0), ear_bottom=(130.0, 262.0), tragus=(144.0, 240.0), apex=(200.0, 50.0))
    return p


class ValidatorTest(unittest.TestCase):
    def setUp(self):
        self.lab = make_parse()
        self.pts = make_points(self.lab)

    def test_valid_profile_accepted_with_provenance(self):
        rec = po.validate(self.lab, self.pts)
        self.assertTrue(rec["accept"], rec["reason"])
        self.assertEqual(rec["facing"], "right")
        for n in po.ORDER + po.EAR_POINTS:
            self.assertEqual(rec["points"][n]["status"], "accepted", (n, rec["points"][n]))
            self.assertEqual(rec["points"][n]["confidence"], "unavailable (uncalibrated)")
            self.assertIn("parse_heuristic", rec["points"][n]["source"])
        self.assertEqual(rec["points"]["apex"]["status"], "unvalidated")
        self.assertEqual(set(po.filter_points(self.pts, rec)), set(self.pts))

    def test_deterministic(self):
        a, b = po.validate(self.lab, self.pts), po.validate(self.lab.copy(), dict(self.pts))
        self.assertEqual(a, b)

    def test_missing_nose_label_rejects_profile(self):
        rec = po.validate(make_parse(nose=False), self.pts)
        self.assertFalse(rec["accept"])
        self.assertIn("nose label", rec["reason"])
        self.assertEqual(po.filter_points(self.pts, rec), {})
        self.assertTrue(all(r["status"] == "rejected" for r in rec["points"].values()))

    def test_no_feature_labels_rejects_profile(self):
        lab = make_parse(nose=False, lips=False, eye=False)
        rec = po.validate(lab, self.pts)
        self.assertFalse(rec["accept"])
        self.assertIn("facing direction unknown", rec["reason"])

    def test_required_point_behind_outline_rejects_profile(self):
        pts = dict(self.pts, nasion=(self.pts["nasion"][0] - 0.3 * (MEN - NAS), NAS))
        rec = po.validate(self.lab, pts)
        self.assertFalse(rec["accept"])
        self.assertEqual(rec["points"]["nasion"]["checks"].get("outline"), False)

    def test_optional_point_behind_outline_is_dropped(self):
        pts = dict(self.pts, stomion=(self.pts["stomion"][0] - 0.25 * (MEN - NAS), STO))
        rec = po.validate(self.lab, pts)
        self.assertTrue(rec["accept"], rec["reason"])
        self.assertEqual(rec["points"]["stomion"]["status"], "rejected")
        kept = po.filter_points(pts, rec)
        self.assertNotIn("stomion", kept)
        self.assertIn("lower_lip", kept)

    def test_menton_in_neck_rejects_profile(self):
        # the lowest face pixel deep in the neck: nasion-menton doubles, the pronasale falls below its band
        pts = dict(self.pts, menton=(ellipse_front(389), 389.0 + 2.0 * (MEN - NAS)))
        rec = po.validate(self.lab, pts)
        self.assertFalse(rec["accept"])

    def test_missing_lip_labels_drop_lip_points_only(self):
        rec = po.validate(make_parse(lips=False), self.pts)
        self.assertTrue(rec["accept"], rec["reason"])
        for n in po.LIP_POINTS:
            self.assertEqual(rec["points"][n]["status"], "rejected")
            self.assertIn("lip labels", rec["points"][n]["reason"])
        self.assertEqual(rec["points"]["subnasale"]["status"], "accepted")

    def test_ear_blob_on_chin_rejected(self):
        lab = make_parse(ear=False, chin_ear=True)
        pts = dict(self.pts, ear_top=(251.0, 352.0), ear_bottom=(252.0, 355.0), tragus=(253.0, 354.0))
        rec = po.validate(lab, pts)
        self.assertTrue(rec["accept"], rec["reason"])
        for n in po.EAR_POINTS:
            self.assertEqual(rec["points"][n]["status"], "rejected", n)

    def test_pronasale_on_hair_side_rejected(self):
        pts = dict(self.pts, pronasale=(95.0, PRN))
        rec = po.validate(self.lab, pts)
        self.assertFalse(rec["accept"])

    def test_no_parse_or_missing_required(self):
        self.assertFalse(po.validate(None, self.pts)["accept"])
        pts = {k: v for k, v in self.pts.items() if k != "menton"}
        rec = po.validate(self.lab, pts)
        self.assertFalse(rec["accept"])
        self.assertIn("menton", rec["reason"])


class CorrectionTest(unittest.TestCase):
    def test_rederive_menton_on_outline(self):
        lab = make_parse()
        pts = dict(make_points(lab), menton=(240.0, 389.0))       # under the jaw, behind the chin
        out, rec = po.rederive_menton(lab, pts)
        self.assertTrue(rec["applied"], rec)
        x, y = out["menton"]
        front = po._rows_front((lab != 0) & (lab != po.CLOTH), 1)
        self.assertEqual(x, front[int(y)])
        self.assertGreater(y, rec["pogonion_row"])
        self.assertLess(y, 389)
        self.assertEqual(rec["original"], [240.0, 389.0])
        self.assertEqual(pts["menton"], (240.0, 389.0))           # input untouched

    def test_no_retreat_keeps_menton(self):
        lab = make_parse(neck_block=True)
        lab[389:, :] = 0
        lab[300:, 200:int(ellipse_front(300))] = po.SKIN
        pts = make_points(lab)
        out, rec = po.rederive_menton(lab, pts)
        self.assertFalse(rec["applied"])
        self.assertEqual(out["menton"], pts["menton"])
        self.assertIn("never retreats", rec["reason"])

    def test_observe_modes(self):
        lab = make_parse()
        pts = make_points(lab)
        used, rec = po.observe(lab, pts, "off")
        self.assertEqual(used, pts)
        self.assertEqual(rec["mode"], "off")
        used, rec = po.observe(lab, pts, "reject")
        self.assertTrue(rec["accept"])
        self.assertNotIn("correction", rec)
        used, rec = po.observe(lab, pts, "correct")
        self.assertIn("correction", rec)
        self.assertIn("menton", used)
        s = po.summary(rec)
        self.assertEqual(s["confidence"], "unavailable (uncalibrated)")
        self.assertEqual(s["mode"], "correct")

    def test_default_off_and_invalid_mode(self):
        env = {k: v for k, v in os.environ.items() if k not in ("CC_PROFILE_OBSERVATION_GATE", "CC_PROFILE_CAMERA_PRIOR")}
        code = ("import sys; sys.path.insert(0, 'pipeline'); import profile_observations as po, profile_camera as pc;"
                "print(po.MODE, po.ENABLED, pc.ENABLED)")
        r = subprocess.run([sys.executable, "-c", code], cwd=ROOT, env=env, capture_output=True, text=True)
        self.assertEqual(r.stdout.split(), ["off", "False", "False"], r.stderr)
        with mock.patch.dict(os.environ, {"CC_PROFILE_OBSERVATION_GATE": "maybe"}):
            with self.assertRaises(ValueError):
                importlib.reload(po)
        with mock.patch.dict(os.environ, {"CC_PROFILE_OBSERVATION_GATE": "on"}):
            importlib.reload(po)
            self.assertEqual(po.MODE, "reject")
        importlib.reload(po)


class StatusTest(unittest.TestCase):
    def test_rejected_observations_left_out(self):
        gate = {"enabled": True, "views": {"left": {"points": {"accept": False, "reason": "no nose label"}}}}
        st = pg.status(None, gate, ("left",))
        self.assertEqual(st["used"], [])
        self.assertEqual(st["geometry"], "front_only")
        self.assertEqual(st["views"][0]["step"], "observation_check")
        self.assertIn("no nose label", pg.summary(None, gate, ("left",)))

    def test_accepted_points_without_outline(self):
        gate = {"enabled": True, "views": {"left": {"points": {"accept": True}}}}
        st = pg.status(None, gate, ("left",))
        self.assertEqual(st["views"][0]["step"], "profile_outline")
        self.assertEqual(st["used"], [])

    def test_used_profile(self):
        gate = {"enabled": True, "views": {"left": {"points": {"accept": True}, "observation": {"accept": True}}},
                "candidate": {"accept": True}}
        self.assertEqual(pg.status(None, gate, ("left",))["used"], ["left"])


def rot(axis, deg):
    a = np.radians(deg)
    c, s = np.cos(a), np.sin(a)
    if axis == "x":
        return np.array([[1, 0, 0], [0, c, -s], [0, s, c]])
    if axis == "y":
        return np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])
    return np.array([[c, -s, 0], [s, c, 0], [0, 0, 1]])


class CameraPriorTest(unittest.TestCase):
    def test_zero_at_nominal_any_front(self):
        Rf = rot("x", 7) @ rot("y", -12)
        for facing, yaw in (("right", 90), ("left", -90)):
            r = pc.residual(Rf, rot("y", yaw) @ Rf, facing)
            np.testing.assert_allclose(r, 0.0, atol=1e-9)

    def test_one_sigma_costs_f_scale(self):
        Rf = np.eye(3)
        for facing, yaw in (("right", 90), ("left", -90)):
            for extra in (rot("y", 10), rot("x", 10), rot("z", -10)):
                r = pc.residual(Rf, extra @ rot("y", yaw), facing, sigma_deg=10.0)
                self.assertAlmostEqual(float(np.linalg.norm(r)), pc.F_SCALE_PX, places=6)

    def test_log_so3(self):
        rng = np.random.default_rng(3)
        for _ in range(20):
            w = rng.normal(size=3)
            w *= rng.uniform(0.0, 3.1) / np.linalg.norm(w)
            import cv2
            R, _ = cv2.Rodrigues(w)
            np.testing.assert_allclose(pc.log_so3(R), w, atol=1e-6)
        np.testing.assert_allclose(pc.log_so3(np.eye(3)), 0.0)

    def test_relative_angles(self):
        a = pc.relative_angles_deg(np.eye(3), rot("y", 75))
        self.assertAlmostEqual(a["yaw"], 75.0, places=6)
        self.assertAlmostEqual(a["pitch"], 0.0, places=6)

    def test_provenance(self):
        p = pc.provenance(True)
        self.assertFalse(p["scale_prior"])
        self.assertEqual(p["sigma_deg"], pc.SIGMA_DEG)


if __name__ == "__main__":
    unittest.main()
