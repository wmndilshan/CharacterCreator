"""Registered mask and response-solver tests. No editor or learned weights required."""
import sys
import unittest
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools" / "appearance"))
import hair_envelope as he


class EnvelopeTest(unittest.TestCase):
    def setUp(self):
        self.points = np.zeros((478, 2))
        self.points[[33, 263]] = [[140, 360], [340, 360]]
        self.labels = np.ones((400, 480), np.uint8)
        self.labels[80:200, 60:420] = 17
        self.labels[180:360, 60:95] = 17
        self.labels[180:360, 385:420] = 17
        self.start = dict(hairlineOffsetMm=0, lengthTopCm=8, lengthSideCm=2.5,
                          crownVolume=1, sideVolume=1, lengthBackCm=4)

    def test_registration(self):
        expected = he.measure(self.labels, he.frame(self.points))
        shifted = he.measure(self.labels[20:, 10:], he.frame(self.points - [10, 20]))
        for k in expected:
            np.testing.assert_equal(expected[k], shifted[k])
        self.assertEqual(np.median(expected["crown"]), 1.4)
        self.assertEqual(np.median(expected["hairline"]), .8)
        self.assertEqual(np.median(expected["image_left"]), .9)
        self.assertEqual(np.median(expected["image_right"]), .9)

    def test_cropped_crown_and_detached_speck(self):
        self.labels[231:241, 235:245] = 17
        data = he.measure(self.labels[100:], he.frame(self.points - [0, 100]))
        self.assertTrue(np.isnan(data["crown"]).all())
        self.assertEqual(data["hairline"][16], .8)
        with self.assertRaises(ValueError):
            he.fit(self.start, lambda _: data, data, 8)

    def test_joint_fit_bounded_and_back_unchanged(self):
        def observe(p):
            self.assertNotIn('lengthBackCm', p)
            self.assertLessEqual(abs(p['hairlineOffsetMm']), 12.)
            return dict(crown=np.full(41, p['lengthTopCm'] / 10 + .5),
                        hairline=np.full(33, .9 + p['hairlineOffsetMm'] / 100))

        target = dict(crown=np.full(41, 1.1), hairline=np.full(33, .82))
        result = he.fit(self.start, observe, target, 8)
        self.assertTrue(result['accepted'])
        self.assertLessEqual(len(result['history']), 8)
        self.assertAlmostEqual(result['fields']['hairlineOffsetMm'], -8, delta=.1)
        self.assertAlmostEqual(result['fields']['lengthTopCm'], 6, delta=.1)

    def test_physical_gates_are_independent_of_silhouette(self):
        baseline = dict(strands=100, guides=10, invalid_segments=0, ear_roots=0, ear_pinna=0,
                        penetrating=0, min_root_mm=.2, max_root_mm=.5, max_step_mm=3., max_guide_step_mm=4.)
        self.assertTrue(he.safe_groom(baseline, dict(baseline)))
        for field in ("invalid_segments", "ear_roots", "ear_pinna", "penetrating",
                      "max_root_mm", "max_step_mm", "max_guide_step_mm"):
            with self.subTest(field=field):
                self.assertFalse(he.safe_groom(baseline, dict(baseline, **{field: baseline[field] + 1})))
        self.assertFalse(he.safe_groom(baseline, dict(baseline, min_root_mm=-.1)))

    def test_roll_and_scale(self):
        pts = self.points.copy()
        pts[[33, 263]] = [[40, 50], [160, 140]]
        mapped = np.c_[pts[[33, 263]], np.ones(2)] @ he.frame(pts).T
        np.testing.assert_allclose(mapped, self.points[[33, 263]])

    def test_lost_evidence_cannot_win(self):
        curves = dict(crown=np.full(41, 1.), hairline=np.full(33, .8))
        lost = dict(crown=np.full(41, np.nan), hairline=np.full(33, .7))
        result = he.fit(self.start, lambda p: lost if p['hairlineOffsetMm'] else curves,
                        dict(curves, hairline=np.full(33, .7)), 8)
        self.assertFalse(result['accepted'])


if __name__ == "__main__":
    unittest.main()
