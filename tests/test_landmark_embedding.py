"""Optional FLAME landmark embedding for the photo fit (pipeline/landmark_embedding.py, phase 10).

Deterministic. Needs the FLAME landmark_embedding.npy asset (skipped without it). Covers: without CC_LMK_EMBEDDING the
default file is returned exactly as the builder loaded it before phase 10 (same arrays, same dtypes); a valid
alternative file round-trips with its provenance; malformed files raise instead of falling back; the builder records
the embedding only when it is not the default; nothing in the module reads ground truth."""
import os
import sys
import tempfile
import unittest
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "pipeline"))
import landmark_embedding as le  # noqa: E402

try:
    from cc_paths import FLAME_DIR
    EMB = FLAME_DIR / "landmark_embedding.npy"
except Exception:                         # pragma: no cover - asset layout missing
    EMB = None
HAVE = EMB is not None and EMB.exists()


@unittest.skipUnless(HAVE, "FLAME landmark_embedding.npy not available")
class Loader(unittest.TestCase):
    def setUp(self):
        e = np.load(EMB, allow_pickle=True, encoding="latin1").item()
        self.f0 = np.asarray(e["full_lmk_faces_idx"]).reshape(-1).astype(np.int64)
        self.b0 = np.asarray(e["full_lmk_bary_coords"]).reshape(-1, 3)
        self.tmp = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, name="alt.npz", **over):
        d = dict(faces_idx=self.f0.copy(), bary=self.b0.astype(np.float64), schema=le.SCHEMA, source="test",
                 trained_on=np.array(["a", "b"]))
        d.update(over)
        p = Path(self.tmp.name) / name
        np.savez(p, **d)
        return str(p)

    def test_default_identical_to_pre_phase10_load(self):
        f, b, rep = le.load(EMB, 9976, path="")
        self.assertTrue(rep["default"])
        np.testing.assert_array_equal(f, self.f0)
        np.testing.assert_array_equal(b, self.b0)
        self.assertEqual(f.dtype, self.f0.dtype)
        self.assertEqual(b.dtype, self.b0.dtype)

    def test_alternative_round_trip(self):
        f1 = self.f0.copy(); f1[30] = (f1[30] + 1) % 9976
        p = self.write(faces_idx=f1)
        f, b, rep = le.load(EMB, 9976, path=p)
        self.assertFalse(rep["default"])
        np.testing.assert_array_equal(f, f1)
        self.assertEqual(rep["changed_landmarks"], 1)
        self.assertEqual(rep["trained_on"], ["a", "b"])
        self.assertEqual(len(rep["sha256"]), 64)

    def test_invalid_files_raise(self):
        bad_b = self.b0.astype(np.float64).copy(); bad_b[0] = [0.5, 0.5, 0.5]
        cases = {"shape": dict(faces_idx=self.f0[:67]), "bary_sum": dict(bary=bad_b),
                 "face_range": dict(faces_idx=np.full(68, 99999)), "schema": dict(schema="other")}
        for k, over in cases.items():
            with self.subTest(k=k), self.assertRaises(ValueError):
                le.load(EMB, 9976, path=self.write(f"{k}.npz", **over))


class Static(unittest.TestCase):
    def test_builder_hook_and_meta(self):
        src = (ROOT / "pipeline" / "photo_to_character.py").read_text()
        self.assertIn("lmk_f, lmk_b, lmk_report = lmk_embed.load(LMK_EMB, len(F))", src)
        self.assertRegex(src, r"if not lmk_report\[\"default\"\]:\s+meta\[\"landmark_embedding\"\] = lmk_report")

    def test_env_default_off(self):
        self.assertEqual(os.environ.get("CC_LMK_EMBEDDING", ""), le.PATH)

    def test_no_ground_truth(self):
        src = (ROOT / "pipeline" / "landmark_embedding.py").read_text()
        for word in ("cameras.json", "gt_mesh", "gt_lmk", "_pos.npy", "recon_research.bench"):
            self.assertNotIn(word, src)


if __name__ == "__main__":
    unittest.main()
