"""The cleaned photograph as skin (pipeline/skin_clean.py): the person's skin stays, hair, glare and room light go."""
import sys
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
import skin_clean as c    # noqa: E402

W = c.W
TONE = np.float32([0.45, 0.24, 0.14])
Y, X = np.mgrid[0:W, 0:W].astype(np.float32) / W


def spot(x, y, r):
    return np.exp(-((X - x) ** 2 + (Y - y) ** 2) / (2 * r * r))[..., None]


def run(photo, **masks):
    z = np.zeros((W, W), np.float32)
    lips = (((X - c.MOUTH[0]) / 0.058) ** 2 + ((Y - c.MOUTH[1]) / 0.060) ** 2 < 1).astype(np.float32)
    a = {"brow": z, "beard": z, "lips": lips, "seen": np.ones((W, W), np.float32), **masks}
    gen = np.ones((2 * W, 2 * W, 3), np.float32) * TONE
    return c.clean(photo.astype(np.float32), gen, a["brow"], a["beard"], a["lips"], a["seen"], np.ones(3, np.float32), TONE)[::2, ::2]


def at(im, x, y, r=4):
    i, j = int(y * W), int(x * W)
    return im[i - r:i + r, j - r:j + r].mean((0, 1))


@pytest.fixture(scope="module")
def plain():
    return np.ones((W, W, 3), np.float32) * TONE


def test_plain_skin_is_left_as_it_is(plain):
    assert np.abs(run(plain) / TONE - 1).max() < 0.03


def test_the_persons_own_marks_and_shades_stay(plain):
    out = run(plain * np.exp(-0.3 * spot(0.34, 0.50, 0.006)))
    assert at(out, 0.34, 0.50, 2) @ c.LUM < 0.85 * (TONE @ c.LUM)


def test_brow_and_beard_are_replaced_by_skin(plain):
    hair = np.exp(-1.6 * spot(0.38, 0.30, 0.012) - 1.6 * spot(0.50, 0.72, 0.030))
    brow, beard = spot(0.38, 0.30, 0.016)[..., 0], (spot(0.50, 0.72, 0.045)[..., 0] > 0.2).astype(np.float32)
    out = run(plain * hair, brow=brow.astype(np.float32), beard=beard)
    assert np.abs(at(out, 0.50, 0.72) / TONE - 1).max() < 0.08                   # no beard is left
    assert at(out, 0.38, 0.30) @ c.LUM > 0.40 * (TONE @ c.LUM)                    # under the brow only its soft shade
    assert at(plain * hair, 0.38, 0.30) @ c.LUM < 0.30 * (TONE @ c.LUM)


def test_glare_and_coloured_light_are_limited(plain):
    glare = plain * np.exp(0.7 * spot(0.35, 0.50, 0.010))
    assert at(run(glare), 0.35, 0.50) @ c.LUM < 1.25 * (TONE @ c.LUM)
    blue = plain * np.exp(spot(0.35, 0.50, 0.05) * np.float32([-0.2, 0.0, 0.5]))
    out = at(run(blue), 0.35, 0.50)
    assert out[2] / out[1] < 1.25 * TONE[2] / TONE[1]


def test_one_bright_side_is_evened_out(plain):
    out = run(plain * np.exp(0.30 * np.tanh((X - c.CENTRE) / 0.08))[..., None])
    ratio = (at(out, c.CENTRE + 0.14, 0.50) @ c.LUM) / (at(out, c.CENTRE - 0.14, 0.50) @ c.LUM)
    assert 0.9 < ratio < 1.30                                                    # exp(0.57) = 1.77 in the photo


def test_lips_keep_their_colour(plain):
    red = np.float32([0.42, 0.10, 0.09])
    lips = (((X - c.MOUTH[0]) / 0.058) ** 2 + ((Y - c.MOUTH[1]) / 0.060) ** 2 < 1)
    out = run(np.where(lips[..., None], red, plain))
    p = at(out, c.MOUTH[0], c.MOUTH[1] + 0.052, 2)
    assert p[0] / p[1] > 1.6 * TONE[0] / TONE[1]


def test_thin_hairs_beside_the_hairline_are_found_wrinkles_are_not():
    q = np.zeros((W, W), np.float32)
    q[np.abs((Y - 0.20) * W - 0.5 * (X - 0.4) * W) < 1.2] = -0.4                  # a hair
    q[:, W // 2:] = 0
    q += -0.2 * np.exp(-(((Y - 0.30) * W) / 7.0) ** 2)                            # a wrinkle
    near = np.ones((W, W), np.float32)
    got = c.loose_hairs(q, near)
    assert got[int(0.20 * W), int(0.40 * W)] and not got[int(0.30 * W), 100:900].any()
    assert not c.loose_hairs(q, 0 * near).any()


def test_unseen_skin_takes_the_generated_one(plain):
    out = run(plain * 0.2, seen=(X < 0.5).astype(np.float32))
    assert np.isfinite(out).all() and np.abs(at(out, 0.95, 0.95) / TONE - 1).max() < 0.1
