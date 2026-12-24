"""Shared front-photo observations (pipeline/photo_observations.py) on synthetic label maps: validation gates,
the Workspace crop, and every fallback path. No model weights or subject photos are needed."""
from pathlib import Path
import os
import sys
import unittest
from unittest import mock

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
import photo_observations as po   # noqa: E402

SKIN, LEYE, REYE, NOSE, HAIR = 1, 4, 5, 10, 17


def face_fixture(H=480, W=480, iod=110.0):
    """an elliptical skin face with eyes and a nose, and 68 iBUG-like points inside it"""
    yy, xx = np.mgrid[:H, :W]
    lab = np.zeros((H, W), np.uint8)
    cx, cy = W / 2, H / 2
    lab[((xx - cx) / 120) ** 2 + ((yy - cy) / 160) ** 2 < 1] = SKIN
    for ex, cls in ((cx - iod / 2, LEYE), (cx + iod / 2, REYE)):
        lab[((xx - ex) / 18) ** 2 + ((yy - cy + 30) / 8) ** 2 < 1] = cls
    lab[((xx - cx) / 14) ** 2 + ((yy - cy - 10) / 22) ** 2 < 1] = NOSE
    pts = np.zeros((68, 2))
    t = np.linspace(-1.2, 1.2, 17)
    pts[:17] = np.c_[cx + 112 * np.sin(t), cy + 150 * np.cos(t) * 0.9]          # jaw contour, on the face edge
    rng = np.random.default_rng(0)
    pts[17:] = np.c_[cx + rng.uniform(-80, 80, 51), cy + rng.uniform(-60, 90, 51)]
    pts[36] = [cx - iod / 2 - 15, cy - 30]
    pts[45] = [cx + iod / 2 + 15, cy - 30]
    return lab, pts


class ValidateTest(unittest.TestCase):
    def test_clean_parse_is_valid(self):
        lab, pts = face_fixture()
        v = po.validate(lab, pts)
        self.assertTrue(v["valid"], v)
        self.assertGreaterEqual(v["checks"]["inner_landmark_agreement"], 0.99)

    def test_occluded_face_is_rejected(self):
        lab, pts = face_fixture()
        lab[: lab.shape[0] // 2 + 40] = np.where(lab[: lab.shape[0] // 2 + 40] > 0, HAIR, 0)   # hair / hand over the face
        v = po.validate(lab, pts)
        self.assertFalse(v["valid"])
        self.assertTrue(any("agreement" in r or "coverage" in r for r in v["rejected"]))

    def test_missing_classes_and_tiny_face_are_rejected(self):
        lab, pts = face_fixture()
        lab[lab == NOSE] = SKIN
        self.assertIn("skin / nose label missing", po.validate(lab, pts)["rejected"])
        lab, pts = face_fixture()
        lab[np.isin(lab, (LEYE, REYE))] = SKIN                  # closed eyes carry no eye label: still a valid parse
        v = po.validate(lab, pts)
        self.assertTrue(v["valid"], v)
        self.assertFalse(v["checks"]["eye_present"])
        lab, pts = face_fixture(iod=30.0)
        pts[45] = pts[36] + [30.0, 0.0]
        self.assertTrue(any("too small" in r for r in po.validate(lab, pts)["rejected"]))

    def test_landmarks_outside_the_image(self):
        lab, pts = face_fixture()
        pts[17:] += 1000.0
        self.assertFalse(po.validate(lab, pts)["valid"])


class CropAndFallbackTest(unittest.TestCase):
    def setUp(self):                                               # the step is opt-in; tests that need it run it
        p = mock.patch.dict(os.environ, {"CC_FRONT_PARSE": "on"})
        p.start()
        self.addCleanup(p.stop)

    def test_workspace_crop(self):
        L = np.array([[100.0, 200.0], [300.0, 260.0], [200.0, 400.0]])
        x0, y0, s = po.crop_box(L)
        self.assertEqual(s, int(200 * 2.2))                       # 2.2x the larger landmark extent
        self.assertEqual((x0, y0), (int(200 - s / 2), int(L[:, 1].mean() - s / 2)))

    def test_disabled(self):
        lab, pts = face_fixture()
        with mock.patch.dict(os.environ, {"CC_FRONT_PARSE": "off"}):
            out, rep = po.front_parse(np.zeros((480, 480, 3), np.uint8), np.c_[pts, np.zeros(68)], pts)
        self.assertIsNone(out)
        self.assertFalse(rep["used"])
        self.assertIn("disabled", rep["fallback"])

    def test_default_is_off(self):
        env = {k: v for k, v in os.environ.items() if k != "CC_FRONT_PARSE"}
        with mock.patch.dict(os.environ, env, clear=True):
            self.assertFalse(po.enabled())
        with mock.patch.dict(os.environ, {"CC_FRONT_PARSE": "on"}):
            self.assertTrue(po.enabled())

    def test_missing_weights_fall_back(self):
        import prepare_photo_views as ppv
        lab, pts = face_fixture()
        with mock.patch.object(ppv, "BISENET_W", Path("/nonexistent/79999_iter.pth")), \
                mock.patch.dict(os.environ, {"CC_FRONT_PARSE": "on"}):
            out, rep = po.front_parse(np.zeros((480, 480, 3), np.uint8), np.c_[pts, np.zeros(68)], pts)
        self.assertIsNone(out)
        self.assertIn("weights missing", rep["fallback"])

    def test_model_failure_and_rejection_fall_back(self):
        import prepare_photo_views as ppv
        lab, pts = face_fixture()
        bgr = np.zeros((480, 480, 3), np.uint8)
        with mock.patch.object(ppv, "load_net", side_effect=RuntimeError("boom")), \
                mock.patch.object(ppv, "BISENET_W", Path(__file__)):
            out, rep = po.front_parse(bgr, np.c_[pts, np.zeros(68)], pts)
        self.assertIsNone(out)
        self.assertIn("segmentation failed", rep["fallback"])
        bad = np.zeros_like(lab)
        with mock.patch.object(ppv, "load_net", return_value=(None, None)), \
                mock.patch.object(ppv, "parse", return_value=bad), mock.patch.object(ppv, "BISENET_W", Path(__file__)):
            out, rep = po.front_parse(bgr, np.c_[pts, np.zeros(68)], pts)
        self.assertIsNone(out)
        self.assertIn("parse rejected", rep["fallback"])
        with mock.patch.object(ppv, "load_net", return_value=(None, None)), \
                mock.patch.object(ppv, "parse", return_value=lab), mock.patch.object(ppv, "BISENET_W", Path(__file__)):
            out, rep = po.front_parse(bgr, np.c_[pts, np.zeros(68)], pts)
        self.assertIs(out, lab)
        self.assertTrue(rep["used"])


if __name__ == "__main__":
    unittest.main()
