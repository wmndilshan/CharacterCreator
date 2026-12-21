"""Auxiliary-view fitting (pipeline/aux_views.py, Stage 2d of photo_to_character.fit_photo_3d): the mathematics on a
known FLAME identity seen by several perspective cameras with exact landmarks (no detector, no photo).

  * a front view alone leaves depth ambiguous; a front + a 35 deg view recovers the 3D landmarks of the true identity
    far better, and the extra camera's pose (yaw sign included) is recovered;
  * camera distance and image size do not matter; a mirrored view gives the mirrored yaw;
  * landmarks MediaPipe would have to guess (far-side contour, back-facing triangles) are excluded by the
    visibility test, so corrupting them barely moves the identity, while using them unmasked does;
  * the builder's gate drops an inconsistent extra view and keeps the front-only fit (fit_aux_stage);
  * the extra view's expression stays in its own coefficients, never in the shared identity.
FLAME-dependent: skipped when the restricted assets are absent.
"""
from pathlib import Path
import pickle
import sys
import unittest
from unittest import mock

import numpy as np
from scipy.optimize import least_squares

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
import photo_to_character as pc   # noqa: E402
import aux_views as av   # noqa: E402

HAVE_FLAME = pc.flame_model("generic_model.pkl").exists() and pc.LMK_EMB.exists()
K = 50


@unittest.skipUnless(HAVE_FLAME, "FLAME 2020 models not installed")
class AuxViewTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        pc.install_chumpy_shim()
        fd = pickle.load(open(pc.flame_model("generic_model.pkl"), "rb"), encoding="latin1")
        vt, F, sd = np.asarray(fd["v_template"]), np.asarray(fd["f"]).astype(int), np.asarray(fd["shapedirs"])
        e = np.load(pc.LMK_EMB, allow_pickle=True, encoding="latin1").item()
        lf = np.asarray(e["full_lmk_faces_idx"]).reshape(-1).astype(int)
        lb = np.asarray(e["full_lmk_bary_coords"]).reshape(-1, 3)
        S, E = sd[:, :, :K], sd[:, :, 300:315]
        w = np.ones(68); w[:17] = 0.65; w[27:36] = 1.45; w[36:48] = 1.35; w[48:68] = 1.15
        cls.m = dict(L_T=np.einsum("lk,lkc->lc", lb, vt[F[lf]]), L_S=np.einsum("lk,lkcj->lcj", lb, S[F[lf]]),
                     L_E=np.einsum("lk,lkcj->lcj", lb, E[F[lf]]), T_T=vt[F[lf]], T_S=S[F[lf]], w_lmk=w, expr_reg=0.5)
        cls.beta = np.random.default_rng(7).normal(0, 1.2, K)
        cls.f = 2.5 * 1024

    def L3(self, beta, psi=None):
        m = self.m
        return m["L_T"] + m["L_S"] @ beta + (m["L_E"] @ psi if psi is not None else 0)

    def cam(self, yaw_deg, dist=1.0, cx=512, cy=512):
        return np.array([np.log(9000.0 / dist), 0.0, np.radians(yaw_deg), 0.0, cx, cy])

    def view(self, yaw_deg, **kw):
        c = self.cam(yaw_deg, **kw)
        return c, av.project(self.L3(self.beta), c, self.f)

    def front_problem(self, obs, reg=20.0):
        """the builder's Stage 2 in miniature, in its parameter layout [log s, rv(3), tx, ty, log f, beta, psi]"""
        m, f = self.m, self.f

        def res(q):
            L = self.L3(q[7:7 + K], q[7 + K:])
            return np.concatenate([((av.project(L, q[:6], float(np.exp(q[6]))) - obs) * m["w_lmk"][:, None]).ravel(),
                                   reg * q[7:7 + K] * 0.05, reg * q[7 + K:]])
        q0 = np.r_[av.init_camera(self.L3(np.zeros(K)), obs, f, 0.0), np.log(f), np.zeros(K + 15)]
        lb = np.r_[np.full(6, -np.inf), np.log(f) - 1e-6, np.full(K, -3.4), np.full(15, -3.0)]
        ub = np.r_[np.full(6, np.inf), np.log(f) + 1e-6, np.full(K, 3.4), np.full(15, 3.0)]
        q = least_squares(res, q0, bounds=(lb, ub), max_nfev=200).x
        return {"res": res, "q": q, "lb": lb, "ub": ub, "ib": 7, "K": K}

    def lmk3d_err(self, beta):
        """3D landmark error (similarity-free: same canonical frame), m"""
        return float(np.linalg.norm(self.L3(beta) - self.L3(self.beta), axis=1).mean())

    def aux(self, front, views, **kw):
        fv = [{"obs": o, "f": self.f, "cam": av.init_camera(self.L3(front["q"][7:7 + K]), o, self.f, np.radians(y0))}
              for o, y0 in views]
        return av.fit(self.m, front, fv, **kw)

    def test_two_cameras_recover_identity_and_camera(self):
        _, o_front = self.view(0)
        c35, o35 = self.view(35)
        front = self.front_problem(o_front)
        e_front = self.lmk3d_err(front["q"][7:7 + K])
        q, out = self.aux(front, [(o35, 30.0)], contour="all", tau=-1.0)
        e_mv = self.lmk3d_err(q[7:7 + K])
        self.assertLess(e_mv, 0.6 * e_front, f"front-only {e_front * 1000:.2f} mm, multi-view {e_mv * 1000:.2f} mm")
        self.assertAlmostEqual(out[0]["yaw_deg"], 35.0, delta=1.0)
        self.assertLess(out[0]["rms_px"], 1.0)

    def test_yaw_sign_distance_and_mirror(self):
        _, o_front = self.view(0)
        front = self.front_problem(o_front)
        for yaw, dist in ((-40, 1.0), (40, 1.6), (25, 0.7)):
            _, o = self.view(yaw, dist=dist)
            _, out = self.aux(front, [(o, 0.0)], contour="all", tau=-1.0)
            self.assertAlmostEqual(out[0]["yaw_deg"], yaw, delta=1.5, msg=f"yaw {yaw} dist {dist}")
        _, o = self.view(30)
        om = o.copy(); om[:, 0] = 1024 - om[:, 0]
        mirror = np.arange(68)
        pairs = [(i, 16 - i) for i in range(8)] + [(17 + i, 26 - i) for i in range(5)] + [(31, 35), (32, 34)] + \
            [(36, 45), (37, 44), (38, 43), (39, 42), (40, 47), (41, 46)] + \
            [(48, 54), (49, 53), (50, 52), (55, 59), (56, 58), (60, 64), (61, 63), (65, 67)]
        for a, b in pairs:
            mirror[a], mirror[b] = b, a
        c_m = av.init_camera(self.L3(np.zeros(K)), om[mirror], self.f, np.radians(-30))
        R = av.rodrigues(c_m[1:4])
        self.assertAlmostEqual(np.degrees(np.arctan2(R[0, 2], R[2, 2])), -30, delta=4.0)

    def test_hidden_landmarks_do_not_drag_identity(self):
        _, o_front = self.view(0)
        c40, o40 = self.view(40)
        vis = av.visibility(self.m["T_T"] + self.m["T_S"] @ self.beta, c40, 0.15, "near", self.L3(self.beta))
        hidden = np.nonzero(vis == 0)[0]
        self.assertTrue(set(range(9, 17)) <= set(hidden), hidden)     # far half of the contour (subject's left)
        self.assertFalse(set(range(0, 8)) & set(hidden))               # near half kept
        bad = o40.copy()
        bad[hidden] += np.random.default_rng(1).normal(0, 25, (len(hidden), 2)) + np.array([30.0, 0.0])
        front = self.front_problem(o_front)
        q_clean, _ = self.aux(front, [(o40, 40.0)])
        q_vis, _ = self.aux(front, [(bad, 40.0)])
        q_all, _ = self.aux(front, [(bad, 40.0)], contour="all", tau=-1.0)
        d_vis = self.lmk3d_err(q_vis[7:7 + K]) - self.lmk3d_err(q_clean[7:7 + K])
        d_all = self.lmk3d_err(q_all[7:7 + K]) - self.lmk3d_err(q_clean[7:7 + K])
        self.assertLess(abs(d_vis), 1e-4)                              # masked: hidden points have no effect
        self.assertGreater(d_all, 5 * max(abs(d_vis), 1e-5))

    def test_expression_stays_per_view(self):
        _, o_front = self.view(0)
        c, _ = self.view(30)
        psi = np.zeros(15); psi[0] = 2.0
        o_smile = av.project(self.L3(self.beta, psi), c, self.f)
        front = self.front_problem(o_front)
        q, out = self.aux(front, [(o_smile, 30.0)], contour="all", tau=-1.0)
        self.assertGreater(out[0]["psi"][0], 1.0)                     # the view's own expression took it
        self.assertLess(self.lmk3d_err(q[7:7 + K]), self.lmk3d_err(front["q"][7:7 + K]))

    def test_perspective_matches_builder(self):
        X = np.random.default_rng(0).normal(0, 0.05, (20, 3))
        np.testing.assert_allclose(av.project_persp(X, 9000.0, 2560.0, 400.0, 300.0)[0],
                                   pc.project_persp(X, 9000.0, 2560.0, 400.0, 300.0)[0])
        np.testing.assert_allclose(av.rodrigues([0.1, -0.5, 0.2]), pc.rodrigues(np.array([0.1, -0.5, 0.2])))

    def test_builder_gate_falls_back(self):
        """fit_aux_stage: an extra photo whose landmarks no single head explains is dropped; the front fit stands"""
        _, o_front = self.view(0)
        front = self.front_problem(o_front)
        junk = np.random.default_rng(3).uniform(200, 800, (68, 2))
        lms = np.zeros((478, 3)); lms[pc.MP_TO_IBUG68, :2] = junk
        fixed = []
        with mock.patch.object(pc, "detect_face", return_value=(np.zeros((1024, 1024, 3), np.uint8), lms, {}, "")):
            rep = pc.fit_aux_stage([(Path("junk.png"), {"yaw_deg": 30.0})], front["q"], front["res"], front["lb"],
                                   front["ub"], 7, K, self.m["L_T"], self.m["L_S"], self.m["L_E"], self.m["T_T"],
                                   self.m["T_S"], self.m["w_lmk"], 0.5, 300.0, o_front,
                                   lambda q: self.L3(q[7:7 + K], q[7 + K:7 + K + 15]), fixed)
        self.assertFalse(rep["accepted"])
        self.assertEqual(fixed, [])
        self.assertFalse(rep["views"][0]["used"])
        self.assertIn("gate", rep["views"][0]["reason"])

    def test_route_aux_slot(self):
        """photo_view.route for --aux-view: any face view but a profile; a profile is refused towards its side slot,
        a missing face is refused; the side slots are untouched (a three-quarter is still no profile there)"""
        import photo_view
        for vc in ("frontal", "three_quarter", "high_yaw"):
            self.assertTrue(photo_view.route({"view_class": vc, "yaw_deg": 30.0}, "aux")["accept"], vc)
        r = photo_view.route({"view_class": "profile_right", "yaw_deg": 80.0}, "aux")
        self.assertFalse(r["accept"]); self.assertEqual(r["code"], "aux_is_profile"); self.assertIn("--right", r["message"])
        r = photo_view.route({"view_class": "no_face", "status": "no_face", "reasons": ["no detector found a face"]}, "aux")
        self.assertFalse(r["accept"]); self.assertEqual(r["code"], "no_face")
        rec = {"view_class": "three_quarter", "yaw_deg": 35.0, "detectors": {"scrfd": {"available": True}}}
        self.assertFalse(photo_view.route(rec, "left")["accept"])

    def test_builder_without_routing_record(self):
        """CC_VIEW_ROUTING=off: no photo-check record, the stage observes the pose itself; a consistent 30 deg view of the
        same head is accepted (not refused by the yaw check against a default of 0) and its camera stored"""
        _, o_front = self.view(0)
        front = self.front_problem(o_front)
        _, o_aux = self.view(30)
        lms = np.zeros((478, 3)); lms[pc.MP_TO_IBUG68, :2] = o_aux
        fixed = []
        with mock.patch.object(pc, "detect_face", return_value=(np.zeros((1024, 1024, 3), np.uint8), lms, {}, "")):
            rep = pc.fit_aux_stage([(Path("tq.png"), None)], front["q"], front["res"], front["lb"], front["ub"], 7, K,
                                   self.m["L_T"], self.m["L_S"], self.m["L_E"], self.m["T_T"], self.m["T_S"],
                                   self.m["w_lmk"], 0.5, 300.0, o_front,
                                   lambda q: self.L3(q[7:7 + K], q[7 + K:7 + K + 15]), fixed)
        v = rep["views"][0]
        self.assertTrue(rep["accepted"], v)
        self.assertEqual(len(fixed), 1)
        self.assertGreater(abs(v["observed_yaw_deg"]), 15.0)
        self.assertLess(v["yaw_diff_deg"], 10.0)


if __name__ == "__main__":
    unittest.main()
