"""Ears of photo heads: jagged edges go, size and everything else stay; skin patterns keep their size on every side of the head."""
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
import ear_surface as es    # noqa: E402
import skin_generate as g    # noqa: E402


def sheet(n=41, step=0.0015):
    """a flat square patch of points in the y-z plane, beside the head"""
    j, i = np.meshgrid(np.arange(n), np.arange(n), indexing="ij")
    V = np.stack([np.full(n * n, 0.08), (j.ravel() - n / 2) * step, -0.04 + (i.ravel() - n / 2) * step], 1)
    a = (j * n + i)[:-1, :-1].ravel()
    return V, np.concatenate([np.stack([a, a + 1, a + n], 1), np.stack([a + 1, a + n + 1, a + n], 1)])


def test_smoothing_takes_the_jags_and_keeps_the_shape():
    V, F = sheet()
    bowl = V.copy()
    bowl[:, 0] += 0.004 * np.cos((V[:, 1]) * 60) * np.cos((V[:, 2] + 0.04) * 60)
    noisy = bowl + np.random.default_rng(3).normal(0, 0.0003, V.shape) * [1, 0, 0]
    inner = (np.abs(V[:, 1]) < 0.02) & (np.abs(V[:, 2] + 0.04) < 0.02)
    out = es.smooth(noisy, F, np.ones(len(V), bool))
    assert np.abs(out - bowl)[inner, 0].mean() < 0.5 * np.abs(noisy - bowl)[inner, 0].mean()
    assert np.allclose(np.ptp(out[inner], 0)[1:], np.ptp(bowl[inner], 0)[1:], rtol=0.02)


def test_only_the_ear_moves():
    V, F = sheet()
    V = V + np.random.default_rng(4).normal(0, 0.0003, V.shape)
    ear = V[:, 1] > 0
    out = es.smooth(V, F, ear)
    assert np.array_equal(out[~ear], V[~ear]) and np.abs(out - V)[ear].max() > 1e-5


def test_patterns_are_as_long_as_wide_where_the_layout_is_stretched():
    """the patch fills the texture three times as wide as it is high; the pattern on it must not show that"""
    V, F = sheet(41, 0.004)
    q = (V[:, 1:] - V[:, 1:].min(0)) / np.ptp(V[:, 1:], axis=0)
    vt = np.stack([q[:, 1], 0.33 + 0.33 * q[:, 0]], 1).astype(np.float32)
    size = 1024
    f = g.Surface((V.astype(np.float32), vt, F, F), size).lay(g.value_noise(size, 12, 5))[380:640, 60:-60]
    along, down = np.abs(np.diff(f, axis=1)).mean(), np.abs(np.diff(f, axis=0)).mean()
    assert 2.4 < down / along < 3.6                      # per texel three times as fast down as along: equal in millimetres
    assert 0.6 < f.std() < 1.4
