"""Pose-aware photo routing (pipeline/photo_view.py, schema cc_photo_view_v1; photo_to_character.check_views).

Deterministic: the observations are the mean FLAME face's 68 landmarks and 5 SCRFD-style keypoints projected with the
builder's own camera at a known pose (no detector runs, no photo is needed). What a real detector returns on real
photos is measured in docs/research/pose-aware-photo-routing.md; these tests pin the decisions made from it:
  * frontal / three-quarter / high-yaw photos are fitted; a profile given as the front photo is refused with the slot
    it belongs in; no face, several similar faces, an occluded face, a rotated photo or a tiny face are refused with
    a structured status, never fitted;
  * the rigid yaw recovers the true yaw and is the same quantity the identity prior's yaw gain reads;
  * mirroring flips the sign and the side, resizing changes nothing;
  * side slots: a profile is accepted (a swapped one with a mismatch note), a non-profile is left out;
  * without the SCRFD weights nothing raises and side photos are fitted unchecked, as before;
  * a refused front photo stops the build before the identity prior and the fit, with an ok=false meta.
FLAME-dependent tests are skipped, not failed, when the restricted assets are absent.
"""
from pathlib import Path
import json
import sys
import tempfile
import unittest
from unittest import mock

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
import photo_to_character as pc   # noqa: E402
import photo_view as pv   # noqa: E402

HAVE_FLAME = pc.flame_model("generic_model.pkl").exists() and pc.LMK_EMB.exists()
W, H = 1024, 768


def _mirror68():
    """iBUG-68 left/right relabelling of a mirrored face"""
    m = list(range(68))
    pairs = [(i, 16 - i) for i in range(8)] + [(17 + i, 26 - i) for i in range(5)] + [(31, 35), (32, 34)] + \
        [(36, 45), (37, 44), (38, 43), (39, 42), (40, 47), (41, 46)] + \
        [(48, 54), (49, 53), (50, 52), (55, 59), (56, 58), (60, 64), (61, 63), (65, 67)]
    for a, b in pairs:
        m[a], m[b] = b, a
    return np.array(m)


MIRROR68 = _mirror68()


def render(L3, yaw_deg, pitch_deg=0.0, roll_deg=0.0, scale=1.0, size=(W, H), centre=None):
    """68 landmarks + SCRFD keypoints of the 3D landmarks L3 at a head pose (builder convention), with the
    builder's camera (f = 2.5 max(W, H)); returns (obs68, faces, bgr)"""
    w, h = size
    R = pv.rodrigues(np.radians([pitch_deg, yaw_deg, 0.0]))
    Rr = pv.rodrigues(np.radians([0.0, 0.0, -roll_deg]))     # image-plane rotation (y is flipped in the image)
    X = (Rr @ R @ L3.T).T
    f = 2.5 * max(w, h)
    sc = 0.30 * w / np.ptp(L3[:, 0]) * scale
    cx, cy = centre or (w / 2, h / 2)
    obs, _ = pv.project_persp(X, sc, f, cx, cy)
    kps = np.stack([obs[36:42].mean(0), obs[42:48].mean(0), obs[30], obs[48], obs[54]])
    if kps[0, 0] > kps[1, 0] and abs(roll_deg) < 90:          # SCRFD orders the eyes by image x
        kps[[0, 1]] = kps[[1, 0]]
    lo, hi = obs.min(0), obs.max(0)
    box = np.r_[lo - 0.1 * (hi - lo), hi + 0.1 * (hi - lo)]
    return obs, [(box, 0.8, kps)], np.zeros((h, w, 3), np.uint8)


@unittest.skipUnless(HAVE_FLAME, "FLAME 2020 models not installed")
class PhotoViewTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.L3 = pc.flame_mean_landmarks()

    def obs(self, yaw, mp=True, **kw):
        o, faces, bgr = render(self.L3, yaw, **kw)
        return pv.observe(bgr, o if mp else None, self.L3, scrfd=faces)

    # 1-2 the front path keeps frontal and three-quarter photos
    def test_frontal(self):
        r = self.obs(0)
        self.assertEqual(r["view_class"], "frontal")
        self.assertEqual(pv.route(r, "front")["code"], "ok")

    def test_three_quarter_and_high_yaw(self):
        self.assertEqual(self.obs(30)["view_class"], "three_quarter")
        r = self.obs(-52)
        self.assertEqual(r["view_class"], "high_yaw")
        self.assertTrue(pv.route(r, "front")["accept"])
        self.assertTrue(r["warnings"])

    # 3-4 a profile as the front photo is refused, naming the slot it belongs in
    def test_left_profile_without_mediapipe(self):
        r = self.obs(-85, mp=False)
        self.assertEqual(r["view_class"], "profile_left")
        self.assertEqual(r["yaw_source"], "kps")
        d = pv.route(r, "front")
        self.assertFalse(d["accept"])
        self.assertEqual(d["code"], "front_is_profile")
        self.assertIn("--left", d["message"])

    def test_right_profile_with_hallucinated_landmarks(self):
        r = self.obs(70)                                       # MediaPipe answered: the rigid yaw decides
        self.assertEqual(r["view_class"], "profile_right")
        self.assertIn("--right", pv.route(r, "front")["message"])

    def test_profile_boundaries(self):
        """each profile rule on its own: rigid yaw >= 63; or >= 58 with a collapsed near cheek (ratio >= 0.48)"""
        with mock.patch.object(pv, "cheek_ratio", return_value=0.0):
            self.assertEqual(self.obs(61)["view_class"], "high_yaw")
            self.assertEqual(self.obs(65)["view_class"], "profile_right")
        with mock.patch.object(pv, "cheek_ratio", return_value=0.6):
            self.assertEqual(self.obs(-56)["view_class"], "high_yaw")
            self.assertEqual(self.obs(-60)["view_class"], "profile_left")

    # 5 mirroring swaps the side and the sign
    def test_mirroring(self):
        o, faces, bgr = render(self.L3, 35)
        om = o.copy(); om[:, 0] = W - om[:, 0]
        b, s, k = faces[0]
        km = k.copy(); km[:, 0] = W - km[:, 0]; km[[0, 1]] = km[[1, 0]]; km[[3, 4]] = km[[4, 3]]
        bm = np.array([W - b[2], b[1], W - b[0], b[3]])
        r1 = pv.observe(bgr, o, self.L3, scrfd=faces)
        r2 = pv.observe(bgr, om[MIRROR68], self.L3, scrfd=[(bm, s, km)])
        self.assertAlmostEqual(r1["yaw_deg"], -r2["yaw_deg"], delta=1.0)
        self.assertAlmostEqual(r1["pose"]["kps_yaw_deg"], -r2["pose"]["kps_yaw_deg"], delta=0.5)
        self.assertEqual(r1["view_class"], r2["view_class"])
        r1 = self.obs(80, mp=False)
        _, faces, bgr = render(self.L3, 80)
        b, s, k = faces[0]
        km = k.copy(); km[:, 0] = W - km[:, 0]; km[[0, 1]] = km[[1, 0]]; km[[3, 4]] = km[[4, 3]]
        r2 = pv.observe(bgr, None, self.L3, scrfd=[(b, s, km)])
        self.assertEqual({r1["view_class"], r2["view_class"]}, {"profile_left", "profile_right"})

    # 6 known yaw, and the prior's yaw definition
    def test_known_yaw(self):
        for y in (0, 15, -30, 45, -60):
            r = self.obs(y)
            self.assertAlmostEqual(r["pose"]["rigid_yaw_deg"], y, delta=0.5, msg=f"yaw {y}")
        rp = pv.rigid_pose(render(self.L3, 40)[0], self.L3, W, H)
        R = pv.rodrigues(np.radians([0, 40, 0]))
        self.assertAlmostEqual(rp["yaw_deg"], np.degrees(np.arctan2(R[0, 2], R[2, 2])), delta=0.5)  # = builder yaw1
        self.assertAlmostEqual(pc.prior_yaw_gain(np.radians(rp["yaw_deg"]), 4.0), 1 + 4 * np.sin(np.radians(40)) ** 2, places=2)

    def test_pitch_does_not_change_class(self):
        for p in (-15, 15):
            self.assertEqual(self.obs(0, pitch_deg=p)["view_class"], "frontal")
            self.assertEqual(self.obs(30, pitch_deg=p)["view_class"], "three_quarter")

    # 7 no face / unreadable
    def test_no_face(self):
        r = pv.observe(np.zeros((H, W, 3), np.uint8), None, self.L3, scrfd=[])
        self.assertEqual(r["view_class"], "no_face")
        self.assertEqual(pv.route(r, "front")["code"], "no_face")
        self.assertEqual(pv.observe(None, None, self.L3)["view_class"], "no_face")

    # 8 several faces
    def test_multiple_faces(self):
        o, faces, bgr = render(self.L3, 0, centre=(300, 384))
        _, f2, _ = render(self.L3, 0, centre=(724, 384))
        r = pv.observe(bgr, o, self.L3, scrfd=faces + f2)
        self.assertEqual(r["status"], "multiple_faces")
        self.assertFalse(pv.route(r, "front")["accept"])
        _, small, _ = render(self.L3, 0, scale=0.3, centre=(900, 150))
        r = pv.observe(bgr, o, self.L3, scrfd=faces + small)
        self.assertEqual(r["view_class"], "frontal")
        self.assertTrue(r["warnings"])
        r = pv.observe(bgr, render(self.L3, 0, scale=0.3, centre=(900, 150))[0], self.L3, scrfd=faces + small)
        self.assertEqual(r["status"], "subject_mismatch")        # MediaPipe landmarks on the smaller face

    # 9 occluded: a face, but no landmarks
    def test_occlusion(self):
        r = self.obs(5, mp=False)
        self.assertEqual(r["status"], "landmarks_unavailable")
        self.assertFalse(pv.route(r, "front")["accept"])

    # 10-11 tiny face is refused; resizing changes nothing
    def test_too_small_and_resize(self):
        r = self.obs(0, scale=0.05)
        self.assertEqual(r["status"], "face_too_small")
        a = self.obs(30)
        o, faces, _ = render(self.L3, 30)
        b = pv.observe(np.zeros((H // 2, W // 2, 3), np.uint8), o / 2, self.L3,
                       scrfd=[(faces[0][0] / 2, faces[0][1], faces[0][2] / 2)])
        self.assertAlmostEqual(a["yaw_deg"], b["yaw_deg"], delta=0.5)
        self.assertEqual(a["view_class"], b["view_class"])

    # 12-13 rotation, including MediaPipe's upright face laid over an upside-down one
    def test_rotation(self):
        self.assertEqual(self.obs(0, roll_deg=20)["view_class"], "frontal")
        self.assertEqual(self.obs(0, roll_deg=90)["status"], "rotated")
        self.assertEqual(self.obs(0, roll_deg=180)["status"], "rotated")
        o, _, bgr = render(self.L3, 0)
        _, f180, _ = render(self.L3, 0, roll_deg=180)
        self.assertEqual(pv.observe(bgr, o, self.L3, scrfd=f180)["status"], "rotated")

    # 14 detector fallback and conflicts
    def test_detector_conflict(self):
        o, _, bgr = render(self.L3, 35)
        _, f, _ = render(self.L3, -35)
        self.assertEqual(pv.observe(bgr, o, self.L3, scrfd=f)["status"], "pose_conflict")

    # 15 missing SCRFD weights: nothing raises, the front is classified from MediaPipe, sides run unchecked
    def test_missing_scrfd_assets(self):
        import identity_prior as ip
        o, _, bgr = render(self.L3, 0)
        with mock.patch.object(ip, "MICA_SCRFD", Path("/nonexistent/scrfd.onnx")):
            r = pv.observe(bgr, o, self.L3)
            self.assertFalse(r["detectors"]["scrfd"]["available"])
            self.assertEqual(r["view_class"], "frontal")
            s = pv.observe(bgr, None, self.L3)
            self.assertEqual(s["view_class"], "no_face")
            self.assertEqual(pv.route(s, "left")["code"], "unverified")
            self.assertTrue(pv.route(s, "left")["accept"])
            self.assertFalse(pv.route(s, "front")["accept"])
            r = pv.observe(bgr, render(self.L3, 72)[0], self.L3)
            self.assertEqual(r["view_class"], "profile_right")       # the rigid yaw alone still refuses it

    # 16 side slots
    def test_side_slots(self):
        left = self.obs(-85, mp=False)
        self.assertEqual(pv.route(left, "left")["code"], "ok")
        d = pv.route(left, "right")
        self.assertTrue(d["accept"]); self.assertEqual(d["code"], "slot_mismatch")
        d = pv.route(self.obs(40), "left")
        self.assertFalse(d["accept"]); self.assertEqual(d["code"], "side_not_profile")
        self.assertFalse(pv.route(pv.observe(np.zeros((H, W, 3), np.uint8), None, self.L3, scrfd=[]), "right")["accept"])

    def test_duplicate_side(self):
        recs = {"front": self.obs(0), "left": self.obs(-85, mp=False), "right": self.obs(-85, mp=False)}
        with mock.patch.object(pc, "detect_face", return_value=(np.zeros((H, W, 3), np.uint8), None, None, "")), \
                mock.patch.object(pv, "observe", side_effect=lambda *a, **k: json.loads(json.dumps(recs[order.pop(0)]))):
            order = ["front", "left", "right"]
            rep, rej = pc.check_views({"front": Path("f.png"), "left": Path("l.png"), "right": Path("r.png")})
        self.assertIsNone(rej)
        self.assertTrue(rep["views"]["left"]["route"]["accept"])
        self.assertEqual(rep["views"]["right"]["route"]["code"], "duplicate_side")

    # contract
    def test_record_contract(self):
        r = self.obs(30)
        for k in ("schema", "yaw_convention", "view_class", "confidence", "pose", "detectors", "reasons", "warnings",
                  "timing_s", "yaw_deg", "yaw_source", "status"):
            self.assertIn(k, r)
        self.assertEqual(r["schema"], "cc_photo_view_v1")
        self.assertIn(r["view_class"], pv.CLASSES)
        json.dumps(r)

    def test_geometry_matches_builder(self):
        rv = np.array([0.1, -0.7, 0.2])
        np.testing.assert_allclose(pv.rodrigues(rv), pc.rodrigues(rv))
        X = np.random.default_rng(0).normal(0, 0.05, (20, 3))
        np.testing.assert_allclose(pv.project_persp(X, 9000.0, 2560.0, 400.0, 300.0)[0],
                                   pc.project_persp(X, 9000.0, 2560.0, 400.0, 300.0)[0])


class BuilderGateTest(unittest.TestCase):
    """the routing gate in photo_to_character.main: a refused front photo stops the build before the prior and fit"""

    def run_main(self, rej, routing="on"):
        rep = {"schema": "cc_photo_view_v1", "views": {"front": {"route": rej or {"accept": True}}}, "warnings": []}
        with tempfile.TemporaryDirectory() as td, \
                mock.patch.object(pc, "VIEW_ROUTING", routing), \
                mock.patch.object(pc, "check_views", return_value=(rep, rej)) as cv, \
                mock.patch.object(pc, "make_identity_prior", side_effect=AssertionError("prior must not run")), \
                mock.patch.object(pc, "fit_photo_3d", return_value={"ok": False, "error": "stub"}) as fit, \
                mock.patch.object(sys, "argv", ["photo_to_character.py", "--front", "x.png", "--out", td,
                                                "--identity-prior", "off" if rej is None else "auto"]):
            rc = pc.main()
            meta = Path(td) / "character_meta.json"
            return rc, (json.loads(meta.read_text()) if meta.exists() else None), cv.called, fit.called

    def test_profile_front_is_refused(self):
        rej = {"accept": False, "code": "front_is_profile", "message": "The front photo is a right side profile ... (--right)."}
        rc, meta, _, fit_called = self.run_main(rej)
        self.assertEqual(rc, 1)
        self.assertFalse(fit_called)
        self.assertFalse(meta["ok"])
        self.assertEqual(meta["code"], "front_is_profile")
        self.assertIn("--right", meta["error"])
        self.assertIn("photo_views", meta)

    def test_accepted_front_is_fitted_and_routing_can_be_disabled(self):
        rc, meta, cv_called, fit_called = self.run_main(None)
        self.assertTrue(cv_called and fit_called)
        rc, meta, cv_called, fit_called = self.run_main(None, routing="off")
        self.assertFalse(cv_called)
        self.assertTrue(fit_called)


if __name__ == "__main__":
    unittest.main()
