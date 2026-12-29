"""The generated skin of a photo head (pipeline/skin_generate.py): the photo is measured, never wrapped."""
import sys
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
import skin_generate as g    # noqa: E402
import skin_measure as m    # noqa: E402

W = g.W


def skin(tone=(0.45, 0.24, 0.14)):
    rng = np.random.default_rng(0)
    im = np.ones((W, W, 3), np.float32) * np.float32(tone)
    return im * (1 + 0.01 * g.blur(rng.standard_normal((W, W)).astype(np.float32), 1.0))[..., None]


def test_marks_are_round_spots_only():
    im = skin()
    y, x = np.mgrid[0:W, 0:W].astype(np.float32)
    spots = [(300, 300, 3.0), (700, 420, 2.0), (520, 640, 4.0)]
    for cx, cy, s in spots:
        im *= np.exp(-0.5 * np.exp(-((x - cx) ** 2 + (y - cy) ** 2) / (2 * s * s)))[..., None]
    im *= np.exp(-0.5 * np.exp(-((y - 500 - 0.2 * (x - 512)) / 2.5) ** 2) * (np.abs(x - 512) < 150))[..., None]       # a crease
    im *= np.exp(-0.6 * np.exp(-((x - 200) ** 2 + (y - 800) ** 2) / (2 * 40.0 ** 2)))[..., None]                         # a shadow
    got = g.find_marks(im, np.ones((W, W), np.float32))
    for cx, cy, _ in spots:
        assert any(np.hypot(q[0] - cx, q[1] - cy) < 3 for q in got)
    crease = [q for q in got if abs(q[1] - 500 - 0.2 * (q[0] - 512)) < 6 and abs(q[0] - 512) < 140]
    shadow = [q for q in got if np.hypot(q[0] - 200, q[1] - 800) < 60]
    assert not crease and not shadow and len(got) <= len(spots) + 2


def test_marks_outside_the_allowed_skin_are_ignored():
    im = skin()
    y, x = np.mgrid[0:W, 0:W].astype(np.float32)
    im *= np.exp(-0.5 * np.exp(-((x - 300) ** 2 + (y - 300) ** 2) / 18))[..., None]
    ok = np.ones((W, W), np.float32)
    ok[250:350, 250:350] = 0                              # as under a beard, a brow or where no photo saw the skin
    assert not [q for q in g.find_marks(im, ok) if np.hypot(q[0] - 300, q[1] - 300) < 20]


def test_a_mark_changes_only_its_own_patch():
    im = skin()
    y, x = np.mgrid[0:W, 0:W].astype(np.float32)
    im *= np.exp(-0.5 * np.exp(-((x - 300) ** 2 + (y - 300) ** 2) / 18))[..., None]
    layer = g.marks_layer(im, [(300, 300, 3.0, 0.3)])
    k = g.SIZE // W
    assert layer[300 * k, 300 * k].mean() < -0.3
    assert not layer[:, 330 * k:].any() and not layer[330 * k:].any()


@pytest.mark.parametrize("light", [(1.0, 1.0, 1.0), (1.5, 1.0, 0.6), (0.8, 1.0, 1.3)])
def test_tone_stays_human_under_coloured_light(light):
    im = skin() * np.float32(light)
    t = g.person_tone(im, np.ones((W, W), np.float32), np.ones((W, W), np.float32))
    assert g.RG[0] - 1e-3 <= t[0] / t[1] <= g.RG[1] + 1e-3 and g.BG[0] - 1e-3 <= t[2] / t[1] <= g.BG[1] + 1e-3
    assert abs(float(t @ g.LUM) - float(np.median(im @ g.LUM))) < 0.02


def test_overexposed_photo_gives_no_paper_white_skin():
    one = np.ones((W, W), np.float32)
    im = skin()
    y = float(np.median(im @ g.LUM))
    lit = np.clip(im * (0.62 / y), 0, 1)
    t = g.person_tone(lit, one, one)
    assert g.Y_KNEE < float(t @ g.LUM) <= g.Y_TOP


def test_generated_skin_keeps_the_tone_and_has_detail():
    tone = np.float32([0.45, 0.24, 0.14])
    s = g.generate(tone, tone * np.float32([0.8, 0.55, 0.65]))
    assert s.shape == (g.SIZE, g.SIZE, 3) and np.isfinite(s).all() and s.min() > 0
    assert np.abs(np.median(s, (0, 1)) / tone - 1).max() < 0.12
    q = s[500:700, 900:1100] @ g.LUM                      # forehead: pores and pigment, no flat paint, no strong blotches
    assert 0.008 < q.std() / q.mean() < 0.08
    k = g.SIZE
    lip = s[int(0.644 * k), int(g.MOUTH[0] * k)]
    assert lip[0] / lip[1] > 1.15 * tone[0] / tone[1]     # lips are redder than the skin


def test_masked_channels_do_not_broadcast():
    """a one-channel image once turned into a 4 GB array and could have frozen a small machine"""
    im = skin()
    cov, bmap, rep = g.brows(im, np.ones((W, W), np.float32))
    assert cov.shape == (W, W) and bmap.shape == (W, W, 4)
    assert rep == {"right": 0.0, "left": 0.0}             # bare skin has no brows


def test_brows_are_followed_with_their_direction():
    im = skin()
    for side in (-1, 1):
        t, a, inside = g.brow_zone(W, side)
        y, x = np.mgrid[0:W, 0:W].astype(np.float32)
        hair = 0.5 + 0.5 * np.cos((x * side + 1.2 * y) * 1.1)     # strokes that rise towards the temple
        k = inside * (np.abs(a) < 0.45) * (t > 0.05) * (t < 0.85)
        im *= np.exp(-k.astype(np.float32) * (0.8 + 0.7 * hair))[..., None]
    cov, bmap, rep = g.brows(im, np.ones((W, W), np.float32))
    assert min(rep.values()) > 0.6
    for side in (-1, 1):
        t, a, inside = g.brow_zone(W, side)
        core = inside & (np.abs(a) < 0.25) & (t > 0.2) & (t < 0.7)
        assert cov[core].mean() > 0.5 and cov[inside & (np.abs(a) > 0.95)].mean() < 0.1
        ang = 0.5 * np.arctan2(np.median(bmap[core][:, 2]) * 2 - 1, np.median(bmap[core][:, 1]) * 2 - 1)
        assert abs(np.degrees(ang) - side * np.degrees(np.arctan(1 / 1.2))) < 12


def ball():
    """normals of a round head filling the atlas"""
    y, x = (np.mgrid[0:W, 0:W].astype(np.float32) + 0.5) / W * 2 - 1
    n = np.stack([0.68 * x, -0.68 * y], -1)
    return np.dstack([n, np.sqrt(1 - (n ** 2).sum(-1))]).astype(np.float32)


def test_regional_colour_keeps_pigment_and_drops_the_light():
    n, tone = ball(), np.float32([0.45, 0.24, 0.14])
    im = skin(tone) * (0.55 + 0.45 * n[..., 0] + 0.25 * n[..., 1])[..., None]            # lamp from one side
    y, x = np.mgrid[0:W, 0:W].astype(np.float32)
    for cx, cy in ((400, 400), (270, 590), (400, 600)):                 # dark patches: eye socket, cheek, beside the mouth
        im *= np.exp(-0.4 * np.exp(-((x - cx) ** 2 + (y - cy) ** 2) / (2 * 40.0 ** 2)))[..., None]
    off = m.regional(im, n, np.ones((W, W), np.float32), tone)
    lum = off @ g.LUM
    assert abs(lum[512, 200] - lum[512, 820]) < 0.08                    # the lamp made these differ by a factor of three
    assert lum[590, 270] < lum[750, 650] - 0.2
    assert lum[590, 270] < lum[400, 400] - 0.04                         # the socket's is mostly its shadow
    assert lum[590, 270] < lum[600, 400] - 0.04                         # and so is the smile line's


def test_light_of_two_colours_is_not_skin():
    """sun on one side and sky on the other: the generated face has the same colour left and right"""
    tone = np.float32([0.45, 0.24, 0.14])
    y, x = np.mgrid[0:W, 0:W].astype(np.float32)
    side = np.tanh((x / W - m.CENTRE) / 0.08)[..., None]
    socket = g.ellipse(np.abs(x / W - m.CENTRE), y / W, 0.107, 0.40, 0.07, 0.05, 0.6)[..., None]      # on both sides: skin
    im = skin(tuple(tone)) * np.exp(side * np.float32([0.10, 0.0, -0.18]) - 0.35 * socket)
    n = np.dstack([np.zeros((W, W)), np.zeros((W, W)), np.ones((W, W))]).astype(np.float32)
    off = m.regional(im, n, np.ones((W, W), np.float32), tone)
    at = lambda u, v: off[int(v * W), int(u * W)]    # noqa: E731
    left = np.abs(at(m.CENTRE - 0.15, 0.6) - at(m.CENTRE + 0.15, 0.6))
    assert left[0] < 0.20 / 4 and left[2] < 0.36 / 4                    # of the light's difference (ASYMMETRY keeps a fifth)
    assert at(m.CENTRE - 0.107, 0.40) @ g.LUM < at(m.CENTRE - 0.107, 0.60) @ g.LUM - 0.12
    assert np.abs(off[..., 2] - off[..., 1]).max() < 0.16


def test_regional_colour_shows_no_hair_or_edges():
    n, tone = ball(), np.float32([0.45, 0.24, 0.14])
    im, ok = skin(tone), np.ones((W, W), np.float32)
    im[600:800, 300:700] = 0.01                                         # a beard, masked
    ok[590:810, 290:710] = 0
    off = m.regional(im, n, ok, tone)
    assert np.abs(off).max() < 0.05
    im[200:, 512:514] *= 0.3                                            # one hair the masks missed
    assert np.abs(np.diff(m.regional(im, n, ok, tone) @ g.LUM, axis=1)).max() < 0.02


def test_folds_become_relief_only_on_bare_skin():
    im, ok = skin(), np.ones((W, W), np.float32)
    y, x = np.mgrid[0:W, 0:W].astype(np.float32)
    for cy in (300, 700):
        im *= np.exp(-0.5 * np.exp(-((y - cy) / 2.5) ** 2) * (np.abs(x - 512) < 150))[..., None]
    ok[600:800] = 0
    h = m.folds(im, ok)
    assert h[300, 512] < -0.05 and abs(h[700, 512]) < 1e-3 and abs(h[450, 512]) < 0.01
    nn = m.relief_normal(h, (0.3, 0.3), 4.0)
    assert np.allclose(np.linalg.norm(nn, axis=-1), 1, atol=1e-4)
    assert nn[296, 512, 1] * nn[304, 512, 1] < 0                        # the two walls of the groove face each other


def test_black_hair_gets_black_pigment_and_brown_stays_brown():
    from hair_analysis import black_hair
    assert black_hair(6.5, 0.0) == 10.5 and black_hair(6.5, 0.8) == 6.5 and black_hair(3.0, 0.1) == 3.0


def test_glossy_black_hair_under_dark_brows_is_black():
    from hair_analysis import black_hair
    assert black_hair(3.5, 0.0, 5.9, 0.185) == 10.5
    assert black_hair(3.0, 0.0, 6.2, 0.48) == 3.0          # light in the picture: grey or bleached
    assert black_hair(3.5, 0.0, 3.0, 0.185) == 3.5         # fair brows
    assert black_hair(3.5, 0.6, 5.9, 0.185) == 3.5         # warm: brown


def test_a_smile_does_not_wrinkle_the_resting_face():
    assert g.resting_folds(None) == 1.0 and g.resting_folds([0.1] * 15) == 1.0
    assert g.resting_folds([2.5, 0.3, 0.4, 2.7, 0.4, 0.3, 0.8, -2.9, -0.1, 0.8, 0, 0, 0, 0, 0]) == pytest.approx(0.2)


def test_stated_colour(monkeypatch):
    monkeypatch.setenv("CC_SKIN_TONE", "#D9A884")
    t = g.stated_colour("CC_SKIN_TONE")
    assert np.allclose(np.round(g.to_srgb(t) * 255), [0xD9, 0xA8, 0x84])
    monkeypatch.setenv("CC_SKIN_TONE", "tan")
    assert g.stated_colour("CC_SKIN_TONE") is None


def test_socket_shade_stays_light():
    """a shadow in the eye socket is not painted into the skin"""
    n, tone = ball(), np.float32([0.45, 0.24, 0.14])
    y, x = (np.mgrid[0:W, 0:W].astype(np.float32) + 0.5) / W
    im = np.ones((W, W, 3), np.float32) * tone
    eye = np.maximum(g.ellipse(x, y, 0.392, 0.40, 0.08, 0.06), g.ellipse(x, y, 0.606, 0.40, 0.08, 0.06))
    im *= np.exp(-0.7 * eye)[..., None]
    off = g.regional(im, n, np.ones((W, W), np.float32), tone)
    assert off[int(0.40 * W), int(0.392 * W)].min() > -0.16


def test_a_mole_opposite_a_shadow_is_kept():
    """a broad faint spot with a twin across the face is a fold; a sharp one is a mole wherever its mirror image lies"""
    im = skin()
    y, x = np.mgrid[0:W, 0:W].astype(np.float32)
    mx, my = int(0.69 * W), int(0.56 * W)
    im *= np.exp(-0.6 * np.exp(-((x - mx) ** 2 + (y - my) ** 2) / (2 * 2.6 ** 2)))[..., None]
    im *= np.exp(-0.5 * np.exp(-((x - (2 * g.CENTRE * W - mx)) ** 2 + (y - my) ** 2) / (2 * 4.0 ** 2)))[..., None]
    assert any(np.hypot(q[0] - mx, q[1] - my) < 3 for q in g.find_marks(im, np.ones((W, W), np.float32)))


def test_pimples_stand_up_and_moles_hardly():
    y, x = np.mgrid[0:W, 0:W].astype(np.float32)
    spot = lambda cx: np.exp(-((x - cx) ** 2 + (y - 300) ** 2) / (2 * 2.0 ** 2))[..., None]    # noqa: E731
    im = skin() * np.exp(spot(300) * np.float32([-0.1, -0.6, -0.6]) + spot(600) * np.float32([-0.6, -0.6, -0.6]))
    h = g.marks_relief([(300, 300, 2.0, 0.2), (600, 300, 2.0, 0.2)], im)
    assert 0.15 < h[300, 300] < 0.35 and 0 < h[300, 600] < 0.10 and not h[:, 320:580].any()


def test_unevenness_follows_the_person_within_limits():
    ok = np.ones((W, W), np.float32)
    flat = g.unevenness(np.ones((W, W, 3), np.float32) * 0.3, ok)
    rng = np.random.default_rng(1)
    n = g.blur(rng.standard_normal((W, W)).astype(np.float32), 5.0)
    rough = g.unevenness(0.3 * np.exp(0.05 * n / n.std())[..., None] * np.ones(3, np.float32), ok)
    assert flat == (pytest.approx(1.2), pytest.approx(1.3)) and flat[1] < rough[1] <= 2.4


def test_small_spots_stay_faint():
    s = g.blemishes(1, 1.0)
    assert np.isfinite(s).all() and s.min() < -0.08 and s.min() > -0.75 and (np.abs(s).max(-1) > 0.03).mean() < 0.02
    assert np.array_equal(s, g.blemishes(1, 1.0))


def test_no_beard_is_assumed_only_after_a_search():
    assert g.bearded(None) and g.bearded({"detected": True}) and g.bearded({"detected": False, "peak_region_coverage": 0.2})
    assert not g.bearded({"detected": False, "skipped": "gender female"})


def test_dark_iris_has_no_coloured_rings():
    from eye_texture import plain_iris
    c = np.linspace(0.25, 1.3, 8)
    dark = np.float32([[.03, .03, .07], [.05, .05, .10], [.04, .04, .10], [.03, .03, .09], [.08, .09, .16], [.3, .3, .4], [.45, .47, .54], [.45, .47, .54]])
    p = plain_iris(c, dark)
    assert np.allclose(p[:, 1] / p[:, 2], p[0, 1] / p[0, 2]) and 0.6 < p[0, 1] / p[0, 2] < 0.8 and p[1:5, 2].min() > 0.12
    blue = np.tile(np.float32([.55, .42, .30]), (8, 1))
    assert np.allclose(plain_iris(c, blue)[3], blue[3], rtol=0.05)


def test_a_swatch_gives_brightness_and_the_photo_the_hue():
    stated, seen = np.float32([0.716, 0.381, 0.216]), np.float32([0.70, 0.40, 0.31])
    t = g.agreed_tone(stated, seen)
    assert abs(float(t @ g.LUM) - float(stated @ g.LUM)) < 1e-4
    assert stated[2] / stated[1] < t[2] / t[1] < seen[2] / seen[1]
    assert abs(t[2] / t[1] - seen[2] / seen[1]) < abs(t[2] / t[1] - stated[2] / stated[1])


def test_lips_get_the_depth_of_the_photo():
    skin = np.ones((g.SIZE, g.SIZE, 3), np.float32) * np.float32([0.60, 0.33, 0.24])
    lips = (g.beyond_lips(W) < 0).astype(np.float32)
    y, x = (np.mgrid[0:W, 0:W] + 0.5) / W
    cx, cy, rx, ry = g.MOUTH
    photo = np.ones((W, W, 3), np.float32) * np.float32([0.66, 0.40, 0.30])
    photo[lips > 0] *= np.exp(np.float32([-0.35, -1.25, -1.0]))
    plain = ((np.abs(y - 0.45) < 0.04) & (lips == 0)).astype(np.float32)
    corner = (lips > 0) & (x > cx + 0.3 * rx) & (y > cy)
    skin[np.repeat(np.repeat(corner, g.SIZE // W, 0), g.SIZE // W, 1)] *= 0.3            # the shadow of one corner of the mouth
    want = g.deepen_lips(skin, photo, lips, plain)
    assert want == pytest.approx([-0.36, -1.27, -1.02], abs=0.05)
    k = g.SIZE // W
    at = skin[int((cy + ry + 0.012) * W) * k, int(cx * W) * k] / np.float32([0.60, 0.33, 0.24])
    assert -1.6 < np.log(at[1]) < -0.9 and np.log(at[0]) > -0.6                       # deep and red, not grey
    assert np.allclose(skin[int(0.45 * W) * k, W * k // 2], [0.60, 0.33, 0.24], atol=1e-3)
    q, inner = skin[::k, ::k] @ g.LUM, (g.beyond_lips(W) < -0.12) & (y > cy)
    assert np.median(q[corner & inner & (x > cx + 0.45 * rx)]) > 0.75 * np.median(q[inner & (x < cx)])      # it does not stay on the lips
    assert g.beyond_lips(W)[int((cy - 1.2 * ry) * W), int(cx * W)] > 0.05                # the upper lip is not painted toward the nose


def test_tone_is_that_of_lit_skin():
    """half shade is redder than lit skin; the renderer lights nearly all of the face"""
    y, x = np.mgrid[0:W, 0:W] / W
    lit = np.clip((x - 0.2) / 0.6, 0, 1)[..., None]
    im = (0.24 * np.float32([1.95, 1, 0.62]) * (1 - lit) + 0.42 * np.float32([1.55, 1, 0.76]) * lit).astype(np.float32)
    ok = np.ones((W, W), np.float32)
    t = g.person_tone(im, ok, ok)
    assert 1.55 < t[0] / t[1] < 1.72


def test_a_dark_lid_fold_under_the_brow_is_not_part_of_it():
    """heavy lashes and the fold of the lid are darker than the middle of the brow: the brow stays one line"""
    lum = np.full((W, W), 0.45, np.float32)
    t, a, inside = g.brow_zone(W, 1)
    lum[inside & (np.abs(a + 0.35) < 0.22)] = 0.22
    lum[inside & (np.abs(a - 0.62) < 0.18) & (t > 0.3) & (t < 0.6)] = 0.15
    o = g.trace_brow(lum, 1)
    assert o is not None and o[:, 0].max() - o[:, 0].min() > 0.8
    assert np.abs(o[:, 1] + 0.35).max() < 0.12
