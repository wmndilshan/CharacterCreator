"""Learned identity prior contract (photo_to_character.load_identity_prior, schema cc_identity_prior_v1).

Checks, with the local FLAME 2020 models (skipped, not failed, when the restricted assets are absent):
  * generic basis: the fitted-basis coefficients equal the prior's first N coefficients, and template + offset +
    basis @ coefficients rebuilds the prior mesh exactly (no blind copy across bases);
  * gender basis: the same exact rebuild through least squares + offset (female/male templates differ from generic);
  * every malformed prior is rejected with a recorded reason, so the build falls back to the mean-face prior;
  * the yaw-scaled prior weight: 1 for a frontal head, 1 + gain at a profile, symmetric, off at gain 0, and the head
    yaw it is driven by is read correctly from the rigid stage's rotation.
"""
from pathlib import Path
import json
import pickle
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
import photo_to_character as pc   # noqa: E402

N_PC = 50


def flame(name):
    pc.install_chumpy_shim()
    return pickle.load(open(pc.flame_model(name), "rb"), encoding="latin1")


HAVE_FLAME = all(pc.flame_model(n).exists() for n in ("generic_model.pkl", "female_model.pkl"))


@unittest.skipUnless(HAVE_FLAME, "FLAME 2020 models not installed")
class PriorTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.gen = flame("generic_model.pkl")
        cls.fem = flame("female_model.pkl")
        cls.c = np.random.default_rng(3).normal(0, 0.8, 300)
        cls.tmp = tempfile.TemporaryDirectory()

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def write(self, payload, name="prior.json"):
        p = Path(self.tmp.name) / name
        p.write_text(json.dumps(payload))
        return p

    def good(self, c=None):
        return {"schema": "cc_identity_prior_v1", "model": "generic_flame2020",
                "shape": (self.c if c is None else c).tolist(), "source": "unit test"}

    def basis(self, fd):
        return (np.asarray(fd["v_template"], np.float64), np.asarray(fd["shapedirs"], np.float64)[:, :, :N_PC])

    def prior_mesh(self, c):
        return np.asarray(self.gen["v_template"], np.float64) + np.asarray(self.gen["shapedirs"], np.float64)[:, :, :len(c)] @ c

    def test_generic_basis_is_exact(self):
        vt, S = self.basis(self.gen)
        beta, D, rep = pc.load_identity_prior(self.write(self.good()), vt, S, self.gen)
        self.assertTrue(rep["used"], rep)
        np.testing.assert_allclose(beta, self.c[:N_PC], atol=1e-6)
        np.testing.assert_allclose(vt + D + S @ beta, self.prior_mesh(self.c), atol=1e-9)
        # the offset is exactly the prior's components beyond N (FLAME's shape PCs are mutually orthogonal)
        tail = np.asarray(self.gen["shapedirs"], np.float64)[:, :, N_PC:300] @ self.c[N_PC:]
        np.testing.assert_allclose(D, tail, atol=1e-7)
        self.assertEqual(rep["n_coeffs"], 300)
        self.assertEqual(len(rep["sha256"]), 64)

    def test_coefficient_hash_ignores_timings(self):
        # numerical-reproducibility-phase7.md: the file hash changes with MICA's timing fields, the coefficient hash
        # only with the coefficients
        vt, S = self.basis(self.gen)
        a = pc.load_identity_prior(self.write({**self.good(), "timing_s": {"infer": 15.5}}, "a.json"), vt, S, self.gen)[2]
        b = pc.load_identity_prior(self.write({**self.good(), "timing_s": {"infer": 16.1}}, "b.json"), vt, S, self.gen)[2]
        c2 = self.c.copy(); c2[5] += 1e-9
        c = pc.load_identity_prior(self.write(self.good(c2), "c.json"), vt, S, self.gen)[2]
        self.assertNotEqual(a["sha256"], b["sha256"])
        self.assertEqual(a["coeff_sha256"], b["coeff_sha256"])
        self.assertNotEqual(a["coeff_sha256"], c["coeff_sha256"])

    def test_gender_basis_rebuilds_the_prior_mesh(self):
        vt, S = self.basis(self.fem)
        beta, D, rep = pc.load_identity_prior(self.write(self.good()), vt, S, self.gen)
        self.assertTrue(rep["used"])
        np.testing.assert_allclose(vt + D + S @ beta, self.prior_mesh(self.c), atol=1e-9)
        self.assertGreater(rep["offset_rms_mm"], 0.0)

    def test_shorter_prior_and_zero_prior(self):
        vt, S = self.basis(self.gen)
        beta, D, rep = pc.load_identity_prior(self.write(self.good(self.c[:N_PC])), vt, S, self.gen)
        self.assertTrue(rep["used"])
        self.assertLess(np.abs(D).max(), 1e-9)                     # nothing beyond the fitted basis
        beta, D, rep = pc.load_identity_prior(self.write(self.good(np.zeros(300))), vt, S, self.gen)
        self.assertLess(np.abs(beta).max(), 1e-9)                  # zero prior == the mean face, the old behaviour
        self.assertLess(np.abs(D).max(), 1e-9)

    def test_malformed_priors_fall_back(self):
        vt, S = self.basis(self.gen)
        bad = {
            "schema": dict(self.good(), schema="other"),
            "model": dict(self.good(), model="flame2023"),
            "short": self.good(self.c[:10]),
            "long": self.good(np.r_[self.c, self.c]),
            "nan": dict(self.good(), shape=[float("nan")] * 300),
            "range": self.good(np.full(300, 9.0)),
        }
        for name, payload in bad.items():
            beta, D, rep = pc.load_identity_prior(self.write(payload, name + ".json"), vt, S, self.gen)
            self.assertIsNone(beta, name)
            self.assertIsNone(D, name)
            self.assertFalse(rep["used"], name)
            self.assertIn("invalid identity prior", rep["fallback"], name)
        beta, _, rep = pc.load_identity_prior(Path(self.tmp.name) / "missing.json", vt, S, self.gen)
        self.assertIsNone(beta)
        (Path(self.tmp.name) / "garbage.json").write_text("{not json")
        beta, _, rep = pc.load_identity_prior(Path(self.tmp.name) / "garbage.json", vt, S, self.gen)
        self.assertIsNone(beta)


class PriorYawGainTest(unittest.TestCase):
    def test_frontal_is_unchanged_and_profile_is_one_plus_gain(self):
        self.assertEqual(pc.prior_yaw_gain(0.0, 4.0), 1.0)
        self.assertAlmostEqual(pc.prior_yaw_gain(np.pi / 2, 4.0), 5.0)
        self.assertAlmostEqual(pc.prior_yaw_gain(np.radians(40), 4.0), 1 + 4 * np.sin(np.radians(40)) ** 2)

    def test_symmetric_monotone_and_disabled(self):
        a = [pc.prior_yaw_gain(np.radians(d), 4.0) for d in (0, 10, 20, 40, 60, 90)]
        self.assertTrue(all(x < y for x, y in zip(a, a[1:])))
        self.assertAlmostEqual(pc.prior_yaw_gain(np.radians(-35), 4.0), pc.prior_yaw_gain(np.radians(35), 4.0))
        self.assertEqual(pc.prior_yaw_gain(1.0, 0.0), 1.0)
        self.assertEqual(pc.prior_yaw_gain(float("nan"), 4.0), 1.0)

    def test_yaw_read_from_the_rigid_rotation(self):
        # the builder reads yaw as atan2(R[0, 2], R[2, 2]) from rodrigues(rotation vector), with pitch/roll present
        for yaw in (-60, -20, 0, 35, 70):
            R = pc.rodrigues(np.array([0.0, np.radians(yaw), 0.0])) @ pc.rodrigues(np.array([np.radians(8), 0.0, 0.0]))
            self.assertAlmostEqual(np.degrees(np.arctan2(R[0, 2], R[2, 2])), yaw, delta=1.0)


class StrictPriorTest(unittest.TestCase):
    """CC_IDENTITY_PRIOR_REQUIRED=1 (research, benchmarks): no silent no-prior fit; the default keeps the fallback"""

    def run_main(self, required, prior_arg="auto", auto=(None, {"estimator": "mica", "exit": 75, "skipped": "not enough free memory"}),
                 fit_meta=None):
        from unittest import mock
        import os
        fit_meta = fit_meta if fit_meta is not None else {"ok": True, "identity_prior": {"used": True}}
        env = {"CC_IDENTITY_PRIOR_REQUIRED": "1" if required else "0"}
        with tempfile.TemporaryDirectory() as td, mock.patch.dict(os.environ, env), \
                mock.patch.object(pc, "VIEW_ROUTING", "off"), \
                mock.patch.object(pc, "make_identity_prior", return_value=auto), \
                mock.patch.object(pc, "fit_photo_3d", side_effect=lambda *a, **k: (     # writes its meta like the real fit
                    (Path(a[4]) / "character_meta.json").write_text(json.dumps(fit_meta)), fit_meta)[1]) as fit, \
                mock.patch.object(sys, "argv", ["photo_to_character.py", "--front", "x.png", "--out", td,
                                                "--identity-prior", prior_arg, "--ears", "flame", "--scan-detail", "off"]):
            rc = pc.main()
            meta = Path(td) / "character_meta.json"
            return rc, (json.loads(meta.read_text()) if meta.exists() else None), fit.called

    def test_required_and_unavailable_is_refused_before_the_fit(self):
        for arg in ("auto", "off"):
            rc, meta, fitted = self.run_main(True, arg)
            self.assertEqual(rc, 3, arg)
            self.assertFalse(fitted)
            self.assertEqual((meta["ok"], meta["code"]), (False, "identity_prior_missing"))
        self.assertIn("not enough free memory", self.run_main(True)[1]["error"])

    def test_required_but_rejected_by_the_fit_is_refused(self):
        rc, meta, fitted = self.run_main(True, auto=(Path("p.json"), {}),
                                         fit_meta={"ok": True, "identity_prior": {"used": False, "fallback": "invalid identity prior: schema"}})
        self.assertEqual(rc, 3)
        self.assertTrue(fitted)
        self.assertIn("invalid identity prior", meta["error"])

    def test_default_keeps_the_documented_fallback(self):
        rc, meta, fitted = self.run_main(False, fit_meta={"ok": True, "identity_prior": {"used": False}})
        self.assertTrue(fitted)
        self.assertNotEqual(rc, 3)
        self.assertTrue(meta["ok"])
        self.assertEqual(meta["identity_prior"]["auto"]["skipped"], "not enough free memory")   # recorded, not hidden


if __name__ == "__main__":
    unittest.main()
