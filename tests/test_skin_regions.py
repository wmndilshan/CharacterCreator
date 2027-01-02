"""every area of the face has skin of its own (pipeline/skin_regions.py)"""
import sys
from pathlib import Path

import cv2
import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
import skin_clean as c    # noqa: E402
import skin_regions as r    # noqa: E402

N, W = 2048, 1024
SPOT = {"front": (0.50, 0.215), "nose": (0.50, 0.475), "cheek": (0.36, 0.52), "chin": (0.50, 0.705), "lid": (0.392, 0.44), "temple": (0.245, 0.34)}


@pytest.fixture(scope="module")
def z():
    return r.zones(W)


@pytest.fixture(scope="module")
def height(z):
    return r.relief(N, z, dict.fromkeys(z, 1.0))


def patch(q, area, half=0.018):
    x, y = SPOT[area]
    n = q.shape[0]
    return q[int((y - half) * n):int((y + half) * n), int((x - half) * n):int((x + half) * n)]


def test_areas_cover_the_head_once(z):
    assert set(z) == set(r.AREAS)
    assert np.abs(sum(z.values()) - 1).max() < 1e-4 and min(w.min() for w in z.values()) > -1e-6
    for k in SPOT:
        assert patch(z[k], k).mean() > 0.75, k


def test_areas_differ(height):
    h, pit = height
    grad = {k: (np.abs(np.diff(patch(h, k), axis=0)).mean(), np.abs(np.diff(patch(h, k), axis=1)).mean()) for k in SPOT}
    strong = {k: sum(v) for k, v in grad.items()}
    assert strong["nose"] > 1.5 * strong["temple"] and strong["cheek"] > 1.2 * strong["temple"]
    assert grad["front"][0] > 1.25 * grad["front"][1]                           # lines run across the forehead
    assert 0.8 < grad["nose"][0] / grad["nose"][1] < 1.25                       # its pores are round
    assert patch(pit, "nose").mean() > 2 * patch(pit, "temple").mean() and patch(pit, "lid").max() < 0.1
    assert -0.6 < h.min() and h.max() < 0.3                                     # millimetres


def test_strength_follows_the_photo_and_not_its_sharpness(z):
    rng = np.random.default_rng(0)
    q = cv2.GaussianBlur(rng.standard_normal((W, W)).astype(np.float32), (0, 0), 1.5) * 0.02
    rough = q * (1 + 2 * z["nose"])
    ok = np.ones((W, W), np.float32)
    s = r.strengths(rough, ok, z)
    assert s["nose"] > 1.25 and 0.7 <= min(s.values()) and max(s.values()) <= 1.45
    soft = r.strengths(0.3 * rough, ok, z)
    assert all(abs(s[k] - soft[k]) < 0.02 for k in s)
    assert set(r.strengths(rough, 0 * ok, z).values()) == {1.0}


def test_lids_are_thin_and_uneven(z):
    t = r.tint(N, z)
    lum = t @ c.LUM
    assert patch(lum, "lid").mean() < patch(lum, "front").mean() - 0.03 and patch(lum, "lid").std() > 0.012
    assert np.abs(t).max() < 0.6


def test_alpha_tells_the_shader(z):
    flat = np.zeros((N // 4, N // 4, 3), np.float32)
    flat[..., 2] = 1
    a = r.encode(flat, z)
    assert a.shape[2] == 4 and a[..., 3].max() / 255 <= 0.92 and a[..., 3].min() > 0        # above that: the renderer's own pattern


def test_lashes_leave_no_patches_round_the_eye():
    tone = np.float32([0.42, 0.25, 0.18])
    y, x = (np.mgrid[0:W, 0:W].astype(np.float32) + 0.5) / W
    photo = np.tile(tone, (W, W, 1))
    smear = (np.abs(y - 0.40 - 0.4 * (0.33 - x)) < 0.010) & (x > 0.285) & (x < 0.36)
    photo[smear] *= 0.15
    none = np.zeros((W, W), np.float32)
    out = c.clean(photo, np.tile(tone, (N, N, 1)), none, none, none, none + 1, np.ones(3, np.float32), tone)
    lum = np.log(cv2.resize(out, (W, W), interpolation=cv2.INTER_AREA) @ c.LUM)
    box = lum[int(0.35 * W):int(0.46 * W), int(0.27 * W):int(0.37 * W)]
    assert box.min() > np.log(tone @ c.LUM) - 0.22                              # no smudge
    assert max(np.abs(np.diff(box, axis=k)).max() for k in (0, 1)) < 0.03       # and no outline of one


def test_glitter_in_one_place_is_not_the_skin():
    rng = np.random.default_rng(1)
    b = cv2.GaussianBlur(rng.standard_normal((W, W)).astype(np.float32), (0, 0), 1.0) * 0.03
    b[200:300, 600:700] *= 6
    k = c.believable(b, np.ones((W, W), np.float32))
    assert k[230:270, 630:670].max() < 0.4 and k[600:900, 200:500].min() > 0.95


def test_eyes_lie_in_shade_deeper_where_the_photo_is_but_the_light_is_left_to_the_renderer():
    d, upper, along = r.lid_distance(W)
    ok, eye = np.ones((W, W), np.float32), (along > 0.2) & (along < 0.7)
    deep = np.where(d < 12, -1.3, 0).astype(np.float32)
    a, _ = r.sockets(W, deep, ok, 0.0)
    b, _ = r.sockets(W, 0 * deep, ok, 0.0)
    under = eye & ~upper & (np.abs(d - 4) < 1)
    assert a[under].mean() < b[under].mean() - 0.2 and b[under].mean() < -0.05
    assert a[under].mean() > -0.6                       # not the photo's -1.3: most of that is light, lit again (grey rings)
    assert np.abs(a[(d > 18)]).max() < 0.02                                          # nothing reaches the cheek
    line = eye & upper & (np.abs(d) < 0.5)
    assert a[line].mean() < a[eye & upper & (np.abs(d - 4) < 1)].mean() - 0.2       # the lashes' own line
    assert np.abs(np.diff(a[..., 1], axis=0)).max() < 0.75
