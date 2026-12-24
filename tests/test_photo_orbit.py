"""Numerical checks for registration independent of the native renderer."""
from pathlib import Path
import sys
import unittest

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
from photo_orbit import mp, socket_field, socket_shifts


class OrbitTest(unittest.TestCase):
    def setUp(self):
        self.photo = np.random.default_rng(1).uniform(10, 190, (478, 2))
        self.loops = np.array(mp.REGIONS["eyes"]).reshape(2, 16)
        angle = np.arange(16) * np.pi / 8
        for i, loop in enumerate(self.loops):
            self.photo[loop] = np.c_[65 + i * 70 + (-1)**(1-i) * 15 * np.cos(angle),
                                     80 + 4 * np.sin(angle)]
        self.render = self.photo.copy()
        self.render[self.loops, 1] += 1.2
        self.centers = np.array([[.032, .02, .024], [-.032, .02, .024]])
        self.bs = dict(eyeBlinkLeft=.1, eyeBlinkRight=.2)

    def fit(self):
        camera = dict(R=np.eye(3), f_px=650., sc=1100.)
        return socket_shifts(self.photo, self.render, camera, self.centers, [self.bs, self.bs])

    def test_rigid_globe_and_locality(self):
        shifts = self.fit()
        self.assertTrue(np.all(shifts[:, 1] > 0))
        self.assertTrue(np.all(np.linalg.norm(shifts, axis=1) <= .001))
        for center, shift in zip(self.centers, shifts):
            samples = center + np.array([[0, 0, .012], [0, .005, .013], [0, .0175, 0], [0, 0, .022]])
            np.testing.assert_allclose(socket_field(samples, self.centers, shifts), [shift, shift, shift, np.zeros(3)])

    def test_unknown_blink_and_closed_eye(self):
        self.bs.pop('eyeBlinkRight')
        self.assertIsNone(self.fit())
        self.bs['eyeBlinkRight'] = .85
        self.assertIsNone(self.fit())

    def test_outlier_or_invalid_observation_rejected(self):
        self.render[self.loops[0], 0] += 20
        self.assertIsNone(self.fit())
        self.render[33] = np.nan
        self.assertIsNone(self.fit())

    def test_camera_and_gaze_do_not_drive_identity(self):
        self.render = self.photo * 2 + 10
        self.render[468:] += 6
        self.assertIsNone(self.fit())

    def test_aperture_alone_does_not_move_socket(self):
        self.render = self.photo.copy()
        self.render[self.loops, 1] += np.sin(np.arange(16) * np.pi / 8)
        self.assertIsNone(self.fit())


if __name__ == '__main__':
    unittest.main()
