"""Profile gate (pipeline/profile_gate.py) and profile observation robustness (pipeline/photo_points.py).

Deterministic and asset-light: the decisions on synthetic numbers and FLAME geometry, the gate switch, and the
profile-point extraction on synthetic BiSeNet label maps (including the gapped ear mask that crashed the LPS build).
The builder integration (bit-identical gate-off builds, scan-GT effect) is measured in docs/research/profile-gate.md."""
import importlib
import os
import pickle
import sys
import unittest
from pathlib import Path
from unittest import mock

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "pipeline"))
import profile_gate as pg  # noqa: E402
import photo_points as pp  # noqa: E402


def synthetic_profile(ear_gap=False, facing_right=True, H=400, W=400):
    """a BiSeNet-style label map of a side profile: skin, nose, lips, an ear (optionally split at mid height)"""
    lab = np.zeros((H, W), np.uint8)
    yy, xx = np.mgrid[0:H, 0:W]
    cx = 200
    lab[((xx - cx) / 90.0) ** 2 + ((yy - 200) / 140.0) ** 2 <= 1] = pp.SKIN
    lab[(lab == pp.SKIN) & (yy < 90)] = pp.HAIR          # a hair cap on the skull
    lab[(yy > 170) & (yy < 230) & (xx > 280) & (xx < 300 + (yy - 170) // 3)] = pp.NOSE
    lab[(yy >= 250) & (yy < 262) & (xx > 270) & (xx < 292)] = pp.ULIP
    lab[(yy >= 262) & (yy < 274) & (xx > 268) & (xx < 290)] = pp.LLIP
    ear = (((xx - 150) / 14.0) ** 2 + ((yy - 200) / 34.0) ** 2) <= 1
    if ear_gap:
        ear &= np.abs(yy - 200) > 12          # upper and lower halves only: nothing near mid height
    lab[ear] = pp.LEAR
    return lab if facing_right else lab[:, ::-1].copy()


class ObservationGateTest(unittest.TestCase):
    def test_view_observation(self):
        self.assertTrue(pg.view_observation(0.05 * 300, 300)["accept"])
        r = pg.view_observation(0.5 * 300, 300)
        self.assertFalse(r["accept"]); self.assertIn("not explained", r["reason"])
        for bad in ((float("nan"), 300), (10.0, 0.0), (10.0, float("nan")), (float("inf"), 300)):
            self.assertFalse(pg.view_observation(*bad)["accept"], bad)

    def test_threshold_is_relative_to_face_height(self):
        """the same pixel residual is acceptable on a large profile and refused on a small one"""
        self.assertTrue(pg.view_observation(20.0, 400.0)["accept"])
        self.assertFalse(pg.view_observation(20.0, 50.0)["accept"])


class OutlineObservationTest(unittest.TestCase):
    # docs/research/profile-geometry-phase6.md: research option CC_PROFILE_OUTLINE=anchored, default off
    def test_default_is_off(self):
        env = {k: v for k, v in os.environ.items() if not k.startswith(("CC_PROFILE", "CC_OUTLINE"))}
        with mock.patch.dict(os.environ, env, clear=True):
            m = importlib.reload(pg)
            self.assertFalse(m.OUTLINE_ANCHORED)
            self.assertFalse(m.OUTLINE_IN_PROFILE)
            self.assertEqual(m.OUTLINE_OBS_MAX, 0.10)
        with mock.patch.dict(os.environ, {"CC_PROFILE_OUTLINE": "anchored"}):
            self.assertTrue(importlib.reload(pg).OUTLINE_ANCHORED)
        importlib.reload(pg)

    def test_phase7_solver_switches_default_off(self):
        # numerical-reproducibility-phase7.md: the silhouette taper and Jacobian scaling were not promoted
        env = {k: v for k, v in os.environ.items() if not k.startswith("CC_PROFILE")}
        with mock.patch.dict(os.environ, env, clear=True):
            m = importlib.reload(pg)
            self.assertEqual((m.SILHOUETTE_TAPER, m.PROFILE_X_SCALE), (0.0, 1.0))
        with mock.patch.dict(os.environ, {"CC_PROFILE_SILHOUETTE_TAPER": "0.03", "CC_PROFILE_X_SCALE": "jac"}):
            m = importlib.reload(pg)
            self.assertEqual((m.SILHOUETTE_TAPER, m.PROFILE_X_SCALE), (0.03, "jac"))
        importlib.reload(pg)

    def test_dev_observability_split(self):
        # dev edge residual / face height: lps 0.071 (real contour) vs lincoln_volk 0.12 / mills 0.13 (cast edge, beard)
        self.assertTrue(pg.outline_observation(0.071 * 500, 500)["accept"])
        r = pg.outline_observation(0.12 * 500, 500)
        self.assertFalse(r["accept"])
        self.assertIn("not explained", r["reason"])

    def test_degenerate_inputs_reject(self):
        self.assertFalse(pg.outline_observation(float("nan"), 500)["accept"])
        self.assertFalse(pg.outline_observation(10.0, 0.0)["accept"])
        self.assertFalse(pg.outline_observation(float("inf"), 500)["accept"])


class CandidateGateTest(unittest.TestCase):
    ok_views = [{"name": "left", "rms_px": 10.0, "face_h_px": 400.0}]

    def test_accept(self):
        r = pg.profile_candidate(5.0, 5.2, self.ok_views, {"rms_mm": 0.6, "max_mm": 1.5})
        self.assertTrue(r["accept"], r); self.assertEqual(r["reasons"], [])

    def test_front_landmarks_degrade(self):
        r = pg.profile_candidate(5.0, 7.0, self.ok_views, {"rms_mm": 0.6, "max_mm": 1.5})
        self.assertFalse(r["accept"]); self.assertIn("front landmark", r["reasons"][0])

    def test_view_unexplained_after_fit(self):
        r = pg.profile_candidate(5.0, 5.0, [{"name": "right", "rms_px": 160.0, "face_h_px": 400.0}], {"rms_mm": 0.6, "max_mm": 1.5})
        self.assertFalse(r["accept"]); self.assertIn("right", r["reasons"][0])

    def test_excessive_neutral_displacement(self):
        r = pg.profile_candidate(5.0, 5.0, self.ok_views, {"rms_mm": 3.0, "max_mm": pg.FACE_MAX_DISP_MM + 0.5})
        self.assertFalse(r["accept"]); self.assertIn("face moved", r["reasons"][0])
        r = pg.profile_candidate(5.0, 5.0, self.ok_views, {"rms_mm": float("nan"), "max_mm": float("nan")})
        self.assertFalse(r["accept"])

    def test_cranium_forehead_bound(self):
        self.assertTrue(pg.cranium_candidate({"rms_mm": 0.3, "max_mm": 1.0})["accept"])
        r = pg.cranium_candidate({"rms_mm": 4.0, "max_mm": 11.0})
        self.assertFalse(r["accept"]); self.assertIn("forehead", r["reason"])
        self.assertFalse(pg.cranium_candidate({})["accept"])

    def test_displacement_on_flame(self):
        """a pure shape change on FLAME: identical meshes move 0, a 2 mm push of the face mask moves exactly 2 mm"""
        sys.path.insert(0, str(ROOT / "pipeline"))
        import photo_to_character as pc
        pc.install_chumpy_shim()
        fd = pickle.load(open(pc.flame_model("generic_model.pkl"), "rb"), encoding="latin1")
        V = np.asarray(fd["v_template"], np.float64)
        face = np.asarray(pickle.load(open(pc.FLAME_MASKS, "rb"), encoding="latin1")["face"])
        self.assertEqual(pg.displacement_mm(V, V, face), {"rms_mm": 0.0, "max_mm": 0.0})
        W = V.copy(); W[face, 2] += 0.002
        d = pg.displacement_mm(W, V, face)
        self.assertAlmostEqual(d["rms_mm"], 2.0, places=6); self.assertAlmostEqual(d["max_mm"], 2.0, places=6)
        source = V.copy()
        pg.displacement_mm(W, V, face)
        np.testing.assert_array_equal(V, source)          # the gate never modifies the geometry it measures

    def test_switch_off(self):
        with mock.patch.dict(os.environ, {"CC_PROFILE_GATE": "off"}):
            m = importlib.reload(pg)
            self.assertFalse(m.ENABLED)
        with mock.patch.dict(os.environ, {"CC_PROFILE_GATE": "on"}):
            m = importlib.reload(pg)
            self.assertTrue(m.ENABLED)
        importlib.reload(pg)


class ProfilePointsTest(unittest.TestCase):
    def test_points_and_handedness(self):
        for right in (True, False):
            r = pp.profile_points(synthetic_profile(facing_right=right))
            self.assertIsNotNone(r)
            self.assertEqual(r["facing"], "right" if right else "left")
            P = r["points"]
            for k in ("nasion", "pronasale", "menton", "tragus"):
                self.assertIn(k, P)
            # the nose tip lies in front of the ear opening, in the facing direction
            self.assertEqual(np.sign(P["pronasale"][0] - P["tragus"][0]), 1 if right else -1)

    def test_gapped_ear_mask_does_not_crash(self):
        """the LPS left profile: no ear pixel near the ear's mid height used to raise in np.argmax"""
        r = pp.profile_points(synthetic_profile(ear_gap=True))
        self.assertIsNotNone(r)
        self.assertIn("tragus", r["points"])

    def test_no_face_is_no_observation(self):
        self.assertIsNone(pp.profile_points(np.zeros((200, 200), np.uint8)))


class FrozenThresholdTest(unittest.TestCase):
    def test_defaults_frozen_on_development_subjects(self):
        # docs/research/profile-gate.md: chosen on scanstore/lps/lincoln_volk/lincoln_mills before the held-out runs;
        # explained dev views reached 0.147, the unexplained mills view 0.917
        env = {k: v for k, v in os.environ.items() if not k.startswith(("CC_PROFILE", "CC_CRANIUM"))}
        with mock.patch.dict(os.environ, env, clear=True):
            m = importlib.reload(pg)
            self.assertEqual((m.OBS_MAX_RESID, m.FACE_MAX_DISP_MM, m.CRANIUM_MAX_FOREHEAD_MM), (0.30, 4.0, 1.0))
            self.assertTrue(m.view_observation(0.147 * 400, 400)["accept"])
            self.assertFalse(m.view_observation(0.917 * 400, 400)["accept"])
        importlib.reload(pg)


class SummaryTest(unittest.TestCase):
    """the one-line status the editor shows after a profile build (character_meta profile_summary)"""
    OBS_OK = {"observation": {"accept": True, "resid_over_face_h": 0.05, "reason": ""}}

    def test_used_and_rejected_views_are_named_with_reasons(self):
        bad = pg.view_observation(0.9 * 400, 400)
        s = pg.summary(None, {"enabled": True, "views": {"left": self.OBS_OK, "right": {"observation": bad}},
                              "candidate": {"accept": True, "reasons": []}})
        self.assertIn("left: used", s)
        self.assertIn("right: left out (profile not explained by any camera", s)

    def test_routing_refusal_and_missing_outline(self):
        pv = {"views": {"left": {"route": {"accept": True}},
                        "right": {"route": {"accept": False, "code": "side_not_profile", "message": "not a side profile."}}}}
        s = pg.summary(pv, {"enabled": True, "views": {}, "candidate": {}})
        self.assertIn("left: left out (no profile outline found)", s)
        self.assertIn("right: left out (not a side profile)", s)

    def test_candidate_rejection_and_gate_off(self):
        g = {"enabled": True, "views": {"left": self.OBS_OK},
             "candidate": {"accept": False, "reasons": ["face moved 11.28 mm (> 4.0)"]}}
        self.assertIn("left: not used (face moved 11.28 mm", pg.summary(None, g))
        self.assertIn("left: used (quality gate off)", pg.summary(None, dict(g, enabled=False)))

    def test_no_profiles_no_message(self):
        self.assertEqual(pg.summary(None, None), "")
        self.assertEqual(pg.summary({"views": {"front": {}}}, None), "")

    def test_structured_status_matches_summary(self):
        bad = pg.view_observation(0.9 * 400, 400)
        pv = {"views": {"left": {"source": "/p/l.png", "route": {"accept": True}},
                        "right": {"source": "/p/r.png", "route": {"accept": True}}}}
        g = {"enabled": True, "views": {"left": self.OBS_OK, "right": {"observation": bad}}, "candidate": {"accept": True}}
        st = pg.status(pv, g, ("left", "right"))
        self.assertEqual(st["schema"], "cc_profile_status_v1")
        self.assertEqual((st["supplied"], st["used"], st["geometry"]), (["left", "right"], ["left"], "front_and_profiles"))
        r = st["views"][1]
        self.assertEqual((r["status"], r["step"], r["path"], r["limit"]), ("left_out", "camera_check", "/p/r.png", pg.OBS_MAX_RESID))
        self.assertAlmostEqual(r["value"], 0.9)
        self.assertEqual(pg.summary(pv, g, ("left", "right")),
                         "Side profiles - left: used; right: left out (" + bad["reason"] + ")")

    def test_structured_status_fit_rejected_is_front_only(self):
        g = {"enabled": True, "views": {"left": self.OBS_OK},
             "candidate": {"accept": False, "reasons": ["a", "b"]}}
        st = pg.status(None, g, ("left",), {"left": "/x/left.png"})
        self.assertEqual((st["used"], st["geometry"]), ([], "front_only"))
        self.assertEqual((st["views"][0]["status"], st["views"][0]["reason"], st["views"][0]["path"]),
                         ("not_used", "a; b", "/x/left.png"))

    def test_candidate_reasons_are_readable(self):
        c = pg.profile_candidate(10.0, 10.2, [{"name": "left", "rms_px": 200.0, "face_h_px": 400.0}],
                                 {"rms_mm": 5.0, "max_mm": 11.2754})
        self.assertIn("left: residual 0.500 x face height after the fit", c["reasons"])
        self.assertIn("face moved 11.28 mm (> 4.0)", c["reasons"])


if __name__ == "__main__":
    unittest.main()
