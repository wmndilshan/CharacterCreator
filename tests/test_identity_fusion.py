"""Several photos -> one identity embedding (pipeline/identity_fusion.py) and its wiring into the identity prior.

No model is loaded: embeddings are synthetic, the detector and MICA are replaced where the estimator is exercised.
  * rules: weights by yaw, order invariance, duplicates, a different person, missing faces, bad embeddings;
  * estimator: mirror and extra photos reach the fusion, CC_IDENTITY_FUSION=off takes the old single-photo path, a face
    that fills the frame is found on the second, bordered attempt with coordinates of the original picture;
  * builder: which photos it hands over, their yaw, the command line, and the warning for a different person."""
from pathlib import Path
from types import SimpleNamespace
from unittest import mock
import json
import sys
import tempfile
import unittest

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
import identity_fusion as fus   # noqa: E402
import identity_prior as ip   # noqa: E402
import photo_to_character as pc   # noqa: E402

RNG = np.random.default_rng(7)
PERSON = fus.unit(RNG.normal(size=512))


def shot(noise=0.5, seed=0, person=PERSON):
    """an embedding of the person, not normalised, as ArcFace returns it"""
    return 17.0 * (person + noise * fus.unit(np.random.default_rng(seed).normal(size=512)))


def extra(name, yaw=45.0, seed=1, **kw):
    return {"name": name, "yaw_deg": yaw, "embeddings": [shot(seed=seed), shot(seed=seed + 100)], **kw}


class FusionRules(unittest.TestCase):
    def test_one_crop_is_its_unit_vector(self):
        e = shot()
        u, rep = fus.fuse([e], [])
        np.testing.assert_allclose(u, e / np.linalg.norm(e), atol=1e-12)
        self.assertEqual(rep["extras"], [])

    def test_more_photos_come_closer_to_the_person(self):
        one = fus.fuse([shot(1.0, 0)], [])[0] @ PERSON
        mirrored = fus.fuse([shot(1.0, 0), shot(1.0, 1)], [])[0] @ PERSON
        more = fus.fuse([shot(1.0, 0), shot(1.0, 1)], [extra("a", seed=2), extra("b", seed=3)])[0] @ PERSON
        self.assertLess(one, mirrored)
        self.assertLess(mirrored, more)

    def test_weights(self):
        self.assertAlmostEqual(fus.view_weight(0), 1.0)
        self.assertAlmostEqual(fus.view_weight(45), np.cos(np.pi / 4))
        self.assertEqual(fus.view_weight(-45), fus.view_weight(45))
        for y in (90, -90, 120, float("nan")):
            self.assertEqual(fus.view_weight(y), fus.PROFILE_WEIGHT)

    def test_exact_weighted_mean(self):
        x = extra("left", -90.0)
        u, rep = fus.fuse([shot()], [x])
        f, e = fus.photo_embedding([shot()]), fus.photo_embedding(x["embeddings"])
        np.testing.assert_allclose(u, fus.unit(f + 0.3 * e), atol=1e-12)
        self.assertEqual(rep["extras"][0]["weight"], 0.3)

    def test_order_does_not_matter(self):
        xs = [extra("left", -80, 2), extra("right", 80, 3), extra("aux1", 40, 4)]
        a, b = fus.fuse([shot()], xs), fus.fuse([shot()], xs[::-1])
        np.testing.assert_array_equal(a[0], b[0])
        self.assertEqual(a[1], b[1])

    def test_duplicate_photo_counts_once(self):
        a = fus.fuse([shot()], [extra("aux1", digest="x")])[0]
        b, rep = fus.fuse([shot()], [extra("aux1", digest="x"), extra("aux2", digest="x")])
        np.testing.assert_array_equal(a, b)
        self.assertEqual(rep["extras"][1]["reason"], "duplicate_photo")

    def test_a_different_person_is_left_out(self):
        other = fus.unit(np.random.default_rng(99).normal(size=512))
        x = {"name": "aux1", "yaw_deg": 30, "embeddings": [shot(0.2, 5, other)]}
        u, rep = fus.fuse([shot(0.2)], [x])
        np.testing.assert_array_equal(u, fus.fuse([shot(0.2)], [])[0])
        self.assertEqual((rep["extras"][0]["used"], rep["extras"][0]["reason"]), (False, "different_person"))

    def test_missing_and_broken_extras_are_reported_not_raised(self):
        u, rep = fus.fuse([shot()], [{"name": "a", "yaw_deg": 0, "embeddings": []},
                                     {"name": "b", "yaw_deg": 0, "embeddings": [np.full(512, np.nan)]}])
        self.assertEqual([r["reason"] for r in rep["extras"]], ["no_face", "invalid_embedding"])
        np.testing.assert_array_equal(u, fus.fuse([shot()], [])[0])

    def test_a_broken_front_embedding_is_an_error(self):
        for bad in (np.zeros(512), np.full(512, np.inf)):
            with self.assertRaises(ValueError):
                fus.fuse([bad], [])


class FakeMica:
    """embedding = person + a term from the crop's left/right balance; decode = the first 300 entries"""
    torch = SimpleNamespace(from_numpy=lambda a: a)
    calls = 0

    def embed(self, crop):
        type(self).calls += 1
        return [_Arr(shot(0.5, int(crop.astype(int).sum()) % 1000))]

    def decode(self, u):
        return np.asarray(u)[0][:300].astype(np.float64)

    def shape(self, crop):
        type(self).calls += 1
        return np.arange(300) / 300.0


class _Arr(np.ndarray):
    def __new__(cls, a):
        return np.asarray(a).view(cls)

    def numpy(self):
        return np.asarray(self)


def fake_face(img, *_):
    h, w = img.shape[:2]
    k = np.array([[.35, .4], [.65, .4], [.5, .55], [.4, .7], [.6, .7]]) * [w, h]
    return np.array([.2 * w, .2 * h, .8 * w, .9 * h]), 0.9, k


class Estimator(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.d = Path(self.tmp.name)
        for i, n in enumerate(("front", "side")):
            cv2.imwrite(str(self.d / f"{n}.png"), np.random.default_rng(i).integers(0, 255, (80, 60, 3), np.uint8))
        FakeMica.calls = 0

    def tearDown(self):
        self.tmp.cleanup()

    def run_it(self, fusion, extras=(), detect=fake_face):
        with mock.patch.object(ip, "FUSION", fusion), mock.patch.object(ip, "Mica", FakeMica), \
                mock.patch.object(ip, "missing_assets", return_value=[]), mock.patch.object(ip, "scrfd_detect", detect), \
                mock.patch.object(ip, "MICA_WEIGHTS", Path(__file__)):
            rc = ip.estimate(self.d / "front.png", self.d / "o.json", list(extras))
        return rc, json.loads((self.d / "o.json").read_text()) if rc == 0 else None

    def test_mirror_and_extra_photo_are_embedded(self):
        rc, d = self.run_it(True, [("left", -88.0, self.d / "side.png"), ("aux1", 40.0, self.d / "missing.png")])
        self.assertEqual((rc, FakeMica.calls), (0, 4))
        self.assertEqual(d["fusion"]["crops_front"], 2)
        rows = {r["name"]: r for r in d["fusion"]["extras"]}
        self.assertTrue(rows["left"]["used"])
        self.assertEqual(rows["aux1"]["reason"], "no_face")

    def test_repeatable(self):
        ex = [("left", -88.0, self.d / "side.png")]
        self.assertEqual(self.run_it(True, ex)[1]["shape"], self.run_it(True, ex)[1]["shape"])

    def test_off_is_the_single_photo_path(self):
        rc, d = self.run_it(False, [("left", -88.0, self.d / "side.png")])
        self.assertEqual((rc, FakeMica.calls), (0, 1))
        self.assertNotIn("fusion", d)
        self.assertEqual(d["shape"], (np.arange(300) / 300.0).tolist())

    def test_no_face_at_all(self):
        self.assertEqual(self.run_it(True, detect=lambda *_: None)[0], 4)

    def test_border_retry_returns_original_coordinates(self):
        img = np.zeros((80, 60, 3), np.uint8)
        seen = []

        def only_with_border(im, *_):
            seen.append(im.shape[:2])
            return None if im.shape[0] == 80 else (np.array([20., 20., 80., 100.]), .8, np.full((5, 2), 50.))
        with mock.patch.object(ip, "scrfd_detect", only_with_border):
            (box, _, kps), bordered = ip.detect_portrait(img)
        self.assertTrue(bordered)
        self.assertEqual(seen, [(80, 60), (120, 100)])
        np.testing.assert_array_equal(box, [0, 0, 60, 80])
        np.testing.assert_array_equal(kps, np.full((5, 2), 30.))
        with mock.patch.object(ip, "scrfd_detect", fake_face):
            self.assertFalse(ip.detect_portrait(img)[1])          # found at once: no second attempt


class BuilderWiring(unittest.TestCase):
    def test_photos_handed_to_the_prior(self):
        args = SimpleNamespace(left="l.png", right="")
        views = {"views": {"left": {"yaw_deg": -71.5}}}
        self.assertEqual(pc.prior_photos(args, [(Path("a.png"), {"yaw_deg": 38.0}), (Path("b.png"), None)], views),
                         [("left", -71.5, Path("l.png")), ("aux1", 38.0, Path("a.png")), ("aux2", 45.0, Path("b.png"))])
        self.assertEqual(pc.prior_photos(SimpleNamespace(left="", right="r.png"), [], None), [("right", 90.0, Path("r.png"))])

    def run_main(self, fusion):
        rec = {"view_class": "three_quarter", "yaw_deg": -42.0,
               "route": {"accept": False, "code": "side_not_profile", "message": "left out."}}
        views = {"views": {"front": {"route": {"accept": True}}, "left": rec}, "warnings": [], "rejected": ["left: left out."]}
        with tempfile.TemporaryDirectory() as td, mock.patch.object(pc, "IDENTITY_FUSION", fusion), \
                mock.patch.object(pc, "check_views", return_value=(views, None)), \
                mock.patch.object(pc, "make_identity_prior", return_value=(None, {})) as prior, \
                mock.patch.object(pc, "fit_photo_3d", side_effect=lambda *a, **k: (
                    (Path(a[4]) / "character_meta.json").write_text('{"ok": true}'), {"ok": True})[1]) as fit, \
                mock.patch.object(sys, "argv", ["x", "--front", "f.png", "--left", "l.png", "--out", td, "--ears", "flame",
                                                "--scan-detail", "off"]):
            self.assertEqual(pc.main(), 0)
            meta = json.loads((Path(td) / "character_meta.json").read_text())
        return prior.call_args.args[2], fit.call_args.args, meta

    def test_three_quarter_photo_in_a_side_slot_is_used_as_an_extra_view(self):
        photos, fit, meta = self.run_main(True)
        self.assertEqual(photos, [("aux1", -42.0, Path("l.png"))])
        self.assertIsNone(fit[1])                                       # never fitted as a profile
        self.assertEqual([str(p) for p, _ in fit[9]], ["l.png"])
        self.assertEqual(meta["photo_views"]["rejected"], [])
        self.assertIn("used as an extra view", meta["photo_views"]["warnings"][0])
        self.assertEqual(meta["profile_summary"], "Side profiles - left: not a side profile, used as an extra view of the face")

    def test_switched_off_the_photo_is_left_out_as_before(self):
        photos, fit, meta = self.run_main(False)
        self.assertEqual((photos, fit[9]), ([], []))
        self.assertEqual(meta["photo_views"]["views"]["left"]["route"]["code"], "side_not_profile")

    def test_command_line_and_warning(self):
        fusion = {"extras": [{"name": "left", "used": False, "reason": "different_person"}]}
        with tempfile.TemporaryDirectory() as td:
            def fake_run(cmd, **_):
                (Path(td) / "identity_prior.json").write_text(json.dumps({"fusion": fusion}))
                self.cmd = cmd
                return SimpleNamespace(returncode=0)
            with mock.patch.object(pc.subprocess, "run", fake_run):
                p, rep = pc.make_identity_prior(Path("f.png"), Path(td), [("left", -0.00001, Path("l.png"))])
        self.assertEqual(self.cmd[-4:], ["--extra", "left", "-0.00", "l.png"])
        with mock.patch.object(ip, "estimate", side_effect=lambda i, o, e: e) as est:      # argparse takes a negative yaw
            ip.main(["f.png", "o.json", "--extra", "left", "-71.50", "l.png"])
        self.assertEqual(est.call_args.args[2], [("left", -71.5, "l.png")])
        self.assertIn("left photo does not look like", rep["warnings"][0])


if __name__ == "__main__":
    unittest.main()
