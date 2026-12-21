"""Learned identity prior contract (photo_to_character.load_identity_prior, schema cc_identity_prior_v1).

Checks, with the local FLAME 2020 models (skipped, not failed, when the restricted assets are absent):
  * generic basis: the fitted-basis coefficients equal the prior's first N coefficients, and template + offset +
    basis @ coefficients rebuilds the prior mesh exactly (no blind copy across bases);
  * gender basis: the same exact rebuild through least squares + offset (female/male templates differ from generic);
  * every malformed prior is rejected with a recorded reason, so the build falls back to the mean-face prior.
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


if __name__ == "__main__":
    unittest.main()
