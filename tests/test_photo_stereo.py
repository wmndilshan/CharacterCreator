"""Phase 13: skin stereo, the full-face skin atlas, eyelid opening and the tied-hair class, on a synthetic head.
No model, network or photo is loaded."""
import sys
from pathlib import Path

import cv2
import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
import hair_analysis as ha      # noqa: E402
import photo_refine as pr       # noqa: E402
import photo_skin as sk         # noqa: E402
import photo_stereo as ps       # noqa: E402

RADII = np.array([0.075, 0.105, 0.085])


def head(n_lat=60, n_lon=96):
    """an egg with a nose; UV = longitude / latitude"""
    la = np.linspace(-np.pi / 2 + 0.04, np.pi / 2 - 0.04, n_lat)
    lo = np.linspace(-np.pi, np.pi, n_lon + 1)
    A, O = np.meshgrid(la, lo, indexing="ij")
    V = np.stack([np.cos(A) * np.sin(O), np.sin(A), np.cos(A) * np.cos(O)], -1).reshape(-1, 3) * RADII
    V[:, 2] += 0.018 * np.exp(-((V[:, 0] / 0.010) ** 2 + ((V[:, 1] + 0.005) / 0.018) ** 2) / 2) * (V[:, 2] > 0)
    uv = np.stack([(O / (2 * np.pi) + 0.5), A / np.pi + 0.5], -1).reshape(-1, 2)
    i = (np.arange(n_lat - 1)[:, None] * (n_lon + 1) + np.arange(n_lon)).ravel()
    F = np.r_[np.c_[i, i + 1, i + n_lon + 2], np.c_[i, i + n_lon + 2, i + n_lon + 1]]
    return V, F, uv


def paint(X):
    """fine, resolution-independent skin pattern as a function of the undeformed surface point"""
    rng = np.random.default_rng(4)
    k = rng.normal(size=(60, 3))
    k = k / np.linalg.norm(k, axis=1, keepdims=True) * rng.uniform(300, 1500, (60, 1))
    g = np.sin(X @ k.T + rng.uniform(0, 6.28, 60)).sum(1) / np.sqrt(30)
    base = np.array([0.42, 0.52, 0.70])                                        # BGR
    return np.clip(base * (1 + 0.16 * g[:, None]), 0, 1)


def camera(yaw, f=2600.0, dist=1.1, size=700):
    R = ps.rodrigues([np.pi, 0, 0]) @ ps.rodrigues([0, -np.radians(yaw), 0])
    return np.r_[np.log(f), cv2.Rodrigues(R)[0].ravel(), 0.004, -0.003, dist], np.array([size / 2, size / 2])


def shoot(x, c, V, V0, F, size=700):
    q = V @ ps.rodrigues(x[1:4]).T + x[4:7]
    tri, bar = ps.raster(ps.cam_apply(x, c, V), q[:, 2], F, size, size)
    im, m = np.full((size, size, 3), 0.05), tri >= 0
    im[m] = paint((V0[F[tri[m]]] * bar[m][..., None]).sum(1))
    return (im * 255 + 0.5).astype(np.uint8)


@pytest.fixture(scope="module")
def scene():
    V, F, uv = head()
    x, y, z = (V / RADII).T
    front = z > 0
    # smooth shape changes a face identity could have
    S = np.stack([np.stack([x * 0, y * 0, 0.0030 * np.exp(-(x ** 2 + (y + 0.4) ** 2) * 4) * front], 1),
                  np.stack([0.0030 * x * np.exp(-((y + 0.3) ** 2) * 5), y * 0, z * 0], 1),
                  np.stack([x * 0, y * 0, 0.0030 * np.exp(-((np.abs(x) - 0.55) ** 2 + (y + 0.05) ** 2) * 8) * front], 1),
                  np.stack([x * 0, y * 0, 0.0025 * np.exp(-(x ** 2 * 3 + (y - 0.5) ** 2 * 8)) * front], 1)], 2)
    E = np.zeros((len(V), 3, 100))
    E[:, 1, 0] = 0.0010 * np.exp(-(x ** 2 + (y + 0.55) ** 2) * 10) * front
    rng = np.random.default_rng(0)
    a, o = rng.uniform(-0.55, 0.45, 68), rng.uniform(-0.55, 0.55, 68)
    a[8], o[8], a[27], o[27] = -0.62, 0.0, 0.18, 0.0
    lmk = np.array([np.argmin(((V / RADII) - [np.cos(p) * np.sin(q), np.sin(p), np.cos(p) * np.cos(q)]) ** 2 @ np.ones(3)) for p, q in zip(a, o)])
    lf = np.array([np.nonzero((F == v).any(1))[0][0] for v in lmk])
    lb = (F[lf] == lmk[:, None]).astype(float)
    model = dict(vt=V, S=S, E=E, F_all=F, F=F, f_index=np.arange(len(F)), lmk_f=lf, lmk_b=lb, w_jaw=np.zeros(len(V)), jaw_joint=np.zeros(3))
    true = np.array([1.2, -1.0, 0.9, 0.8])
    Vt = V + S @ true
    photos = []
    for name, yaw in (("front", 0.0), ("aux1", 38.0), ("aux2", -38.0)):
        cx, cc = camera(yaw)
        photos.append(dict(name=name, yaw=yaw, bgr=shoot(cx, cc, Vt, V, F), lms68=ps.cam_apply(cx, cc, Vt[lmk]) + rng.normal(0, 1.0, (68, 2)), cam=(cx, cc)))
    return dict(V=V, F=F, uv=uv, model=model, true=true, Vt=Vt, photos=photos, lmk=lmk)


def face_error(scene, c):
    face = (scene["V"][:, 2] > 0.03) & (np.abs(scene["V"][:, 1]) < 0.07)
    d = (scene["model"]["S"] @ (c - scene["true"]))[face]
    d = d - d.mean(0)                                                           # position of the head is free
    return 1000 * float(np.sqrt((d ** 2).sum(1).mean()))


@pytest.fixture(scope="module")
def solved(scene):
    return ps.refine(scene["photos"], np.zeros(4), scene["model"])


def test_stereo_recovers_the_shape(scene, solved):
    before, after = face_error(scene, np.zeros(4)), face_error(scene, solved["shape"])
    assert solved["report"]["accepted"], solved["report"]
    assert before > 1.0 and after < 0.45 * before, (before, after)


def test_stereo_needs_both_sides(scene):
    r = ps.refine(scene["photos"][:2], np.zeros(4), scene["model"], rounds=1)["report"]
    assert not r["accepted"] and "each side" in r["reason"]


def test_stereo_rejects_photos_without_common_detail(scene):
    rng = np.random.default_rng(1)
    photos = [dict(p, bgr=np.where(p["bgr"] > 20, cv2.GaussianBlur(rng.integers(0, 255, p["bgr"].shape, np.uint8), (0, 0), 1.5), p["bgr"])) for p in scene["photos"]]
    assert not ps.refine(photos, np.zeros(4), scene["model"], rounds=2)["report"]["accepted"]


@pytest.mark.parametrize("change,word", [({"reprojection_px": 0.5}, "changed"), ({"coverage": 0.1}, "little")])
def test_gate_reasons(change, word):
    q = [dict(photos=["front", s], angle_deg=35.0, reprojection_px=0.06, coverage=0.7) for s in ("aux1", "aux2")]
    q[1].update(change)
    rep = ps.judge(dict(pairs=q, expression_norm={"front": 0.5}, coeff_norm=14.0), {"front": 0.0, "aux1": 40.0, "aux2": -40.0})
    assert not rep["accepted"] and word in rep["reason"]


def test_builder_camera_from_stereo_view(scene, solved):
    v = solved["views"]["front"]
    c = pr.camera_from_view(v, scene["Vt"][::5])
    assert c["error_px"] < 0.05
    assert c["R"] @ c["R"].T == pytest.approx(np.eye(3), abs=1e-6) and np.linalg.det(c["R"]) > 0


def test_raster_matches_a_plane():
    P = np.array([[1.0, 1.0], [1.0, 9.0], [9.0, 9.0], [9.0, 1.0]])
    tri, bar = ps.raster(P, np.ones(4), np.array([[0, 1, 2], [0, 2, 3]]), 10, 10)
    assert (tri >= 0).sum() == 64 and set(np.unique(tri)) == {-1, 0, 1}
    q = (P[np.array([[0, 1, 2], [0, 2, 3]])[tri[4, 6]]] * bar[4, 6][:, None]).sum(0)
    assert q == pytest.approx([6.5, 4.5], abs=1e-5)


def views_for_skin(scene, light=0.0):
    out = []
    for p in scene["photos"]:
        x, c = p["cam"]

        def project(X, x=x, c=c):
            return ps.cam_apply(x, c, X), (X @ ps.rodrigues(x[1:4]).T + x[4:7])[:, 2]
        lab = np.where(p["bgr"].max(2) > 40, 1, 0).astype(np.uint8)
        bgr = p["bgr"]
        if light:
            ramp = np.exp(light * np.linspace(-1, 1, bgr.shape[1]))[None, :, None]                # side light, linear space
            bgr = (np.clip(sk.to_srgb(sk.to_linear(bgr / 255.0) * ramp), 0, 1) * 255).astype(np.uint8)
        out.append(dict(name=p["name"], bgr=bgr, V=scene["Vt"], project=project, eye=-x[4:7] @ ps.rodrigues(x[1:4]),
                        lms478=None, obs68=None, parse=lab, lmk_mesh=scene["Vt"][scene["lmk"]]))
    return out


@pytest.fixture(scope="module")
def baked(scene):
    atlas = sk.Atlas(scene["uv"], scene["F"], scene["F"], size=512)
    rgb, prov, rep = sk.bake(atlas, views_for_skin(scene), log=lambda s: None)
    return atlas, rgb, prov, rep


def test_skin_covers_the_face_and_keeps_its_colour(scene, baked):
    atlas, rgb, prov, rep = baked
    P = atlas.image(atlas.interp(scene["V"]))
    face = atlas.mask & (P[..., 2] > 0.03) & (np.abs(P[..., 1]) < 0.06)
    assert prov[..., 0][face].mean() > 0.95 and len(rep["photos"]) == 3
    truth = paint(P[face])[:, ::-1]
    assert np.abs(rgb[face].mean(0) - truth.mean(0)).max() < 0.03
    # pattern, not just tone: the fine detail lands where it belongs
    assert np.corrcoef(rgb[face][:, 1], truth[:, 1])[0, 1] > 0.8
    assert np.isfinite(rgb).all()


def test_unseen_skin_continues_smoothly(scene, baked):
    atlas, rgb, prov, _ = baked
    back = atlas.mask & (prov[..., 0] < 0.01)
    face = atlas.mask & (prov[..., 0] > 0.99)
    assert back.sum() > 1000
    assert np.abs(np.median(rgb[back], 0) - np.median(rgb[face], 0)).max() < 0.08


def test_side_light_is_reduced(scene):
    atlas = sk.Atlas(scene["uv"], scene["F"], scene["F"], size=256)
    P = atlas.image(atlas.interp(scene["V"]))
    a, b = (atlas.mask & (P[..., 2] > 0.045) & (s * P[..., 0] > 0.025) & (np.abs(P[..., 1]) < 0.05) for s in (1, -1))
    view = views_for_skin(scene, light=0.8)[:1]
    rgb = sk.bake(atlas, view, log=lambda s: None)[0]
    px, _ = view[0]["project"](scene["Vt"])
    assert px[scene["V"][:, 0] > 0.02, 0].mean() > px[scene["V"][:, 0] < -0.02, 0].mean()        # the photo is brighter on +x
    lum = [np.median(sk.to_linear(rgb[m])[:, 1]) for m in (a, b)]
    raw = np.exp(0.8 * 2 * (px[(scene["V"][:, 0] > 0.025) & (scene["V"][:, 2] > 0.045), 0].mean() - 350) / 350) ** 2
    assert abs(np.log(lum[0] / lum[1])) < 0.45 * abs(np.log(raw))


def test_push_pull_keeps_what_was_seen():
    im = np.zeros((64, 64, 3), np.float32)
    im[:, :20] = 0.6
    w = np.zeros((64, 64), np.float32)
    w[:, :20] = 1
    out = sk.push_pull(im, w)
    assert np.allclose(out[:, :18], 0.6, atol=1e-3) and np.allclose(out[:, 40:], 0.6, atol=0.02)


def lids(photo_open_mm, squint=1.0):
    """a sphere eye with an upper and a lower lid patch around it; squint: opening of the photo's expression over the resting one"""
    c, r = np.array([-0.03, 0.03, 0.06]), 0.0125
    a, b = np.meshgrid(np.radians(np.linspace(-40, 40, 41)), np.radians(np.linspace(-50, 50, 51)), indexing="ij")
    skin = np.stack([np.sin(b) * np.cos(a), np.sin(a), np.cos(a) * np.cos(b)], -1).reshape(-1, 3) * r + c
    ball = c + 0.012 * np.random.default_rng(0).normal(size=(200, 3)) / 1.0
    ball = c + 0.012 * (ball - c) / np.linalg.norm(ball - c, axis=1, keepdims=True)
    V = np.r_[skin, ball, ball + [0.06, 0, 0], skin + [0.06, 0, 0]]
    n, L = len(skin), np.zeros((68, 3))
    for k, dx in ((0, 0.0), (6, 0.06)):
        for i, (ang, bb) in enumerate(((0, -45), (21, -12), (21, 12), (0, 45), (-21, 12), (-21, -12))):
            q = np.radians(ang), np.radians(bb)
            L[36 + k + i] = c + r * np.array([np.sin(q[1]) * np.cos(q[0]), np.sin(q[0]), np.cos(q[0]) * np.cos(q[1])]) + [dx, 0, 0]
    scale = 5000.0
    Lp = L.copy()
    for up, lo in ((37, 41), (38, 40), (43, 47), (44, 46)):
        mid, half = 0.5 * (L[up, 1] + L[lo, 1]), 0.5 * (L[up, 1] - L[lo, 1])
        Lp[up, 1], Lp[lo, 1] = mid + squint * half, mid - squint * half
    px = np.stack([Lp[:, 0] * scale, -Lp[:, 1] * scale], 1)
    obs = px.copy()
    have = 1e3 * (Lp[37, 1] - Lp[41, 1])
    for up, lo in ((37, 41), (38, 40), (43, 47), (44, 46)):
        obs[up, 1] += (have - photo_open_mm) / 2 * 1e-3 * scale
        obs[lo, 1] -= (have - photo_open_mm) / 2 * 1e-3 * scale
    balls = [np.arange(n, n + 200), np.arange(n + 200, n + 400)]
    ids = np.r_[np.arange(n), np.arange(n + 400, 2 * n + 400)]
    d, _, rep = pr.fit_lids(V, V, L, Lp, px, np.full(68, scale), obs, balls, ids)
    up = np.argmin(((V - L[[37, 38]].mean(0)) ** 2).sum(1))
    lo = np.argmin(((V - L[[41, 40]].mean(0)) ** 2).sum(1))
    return V, d, up, lo, c, rep


def test_heavy_lids_follow_the_photo_on_the_eyeball():
    V, d, up, lo, c, rep = lids(6.0)
    got = 1e3 * ((V + d)[up, 1] - (V + d)[lo, 1])
    assert rep["right"]["neutral_mm"] > 8 and got == pytest.approx(6.0, abs=0.8)
    r0, r1 = (np.linalg.norm(X[[up, lo]] - c, axis=1) for X in (V, V + d))
    assert np.abs(r1 - r0).max() < 2e-4                                          # neither into the eyeball nor off it


def test_a_smile_does_not_narrow_the_resting_eyes():
    V, d, up, lo, _, rep = lids(6.6, squint=0.75)              # the photo shows about what the smiling model shows
    assert rep["right"]["posed_mm"] < 0.8 * rep["right"]["neutral_mm"]
    rest = 1e3 * (V[up, 1] - V[lo, 1])
    assert 1e3 * ((V + d)[up, 1] - (V + d)[lo, 1]) == pytest.approx(rest * 6.6 / rep["right"]["posed_mm"], abs=0.8)


def test_shut_eyes_leave_the_lids_alone():
    assert np.abs(lids(1.0)[1]).max() == 0


def side(nape, ear=0.05, top=0.03):
    return dict(bald=False, skin_h_px=900, nape_low=nape, back_ext=0.25, top_ext=top, ear_area=ear)


@pytest.mark.parametrize("l,r,hairline,want", [
    (side(0.02), side(0.243), 0.6, "ponytail_low"), (side(0.39, top=0.49), side(0.44, top=0.47), 0.6, "ponytail_high"),
    (side(0.10), side(0.17), 0.6, "side_part"), (side(0.35, ear=0.0), side(0.33, ear=0.0), 0.6, "bob_bangs"),
    (side(0.54), side(0.80), 0.6, "long_straight_layered")])
def test_hair_class(l, r, hairline, want):
    i = ha.hair_init({"front": {"hairline_h": hairline, "curl_coherence": 0.8}, "left": l, "right": r})
    assert i["base_style"] == want


@pytest.mark.parametrize("nape, below, sides, short, want, certain", [
    ([0.55, 0.70], None, 0, False, "long", True),               # loose hair on both sides
    ([-0.30, 0.21], None, 0, False, "tied", True),              # a tail shows behind one side of the neck
    ([-0.25, -0.26], None, 0, True, "short", False),            # nothing below the ears: a beard decides
    ([-0.25, -0.26], None, 0, False, "tied", False),
    ([], 1.1, 2, False, "long", True),                          # front photo only
    ([], 0.8, 1, True, "tied", True),
])
def test_hair_class_without_side_photos(nape, below, sides, short, want, certain):
    front = {"bald": False, "hairline_h": 0.5, "width_top": 1.0, "curl_coherence": 0.85}
    if below is not None:
        front.update(below_mouth=below, below_mouth_sides=sides)
    r = ha.hair_init({"front": front, "short_likely": short, "three_quarter": [{"bald": False, "nape_low": n, "top_ext": 0.15, "ear_area": 0.04} for n in nape]})
    assert (r["class"], r["evidence"]["certain"]) == (want, certain)


def test_hair_colour_ignores_skin_between_clippered_hairs():
    rng = np.random.default_rng(2)
    im = np.where(rng.random((300, 300, 1)) < 0.45, np.float32([150, 170, 210]), np.float32([22, 26, 34])).astype(np.uint8)
    c = ha.hair_colour([(im, np.full((300, 300), ha.HAIR, np.uint8))], clipped=True)
    assert c.max() < 0.03
    assert ha.hair_colour([(im, np.zeros((300, 300), np.uint8))]) is None


def test_colour_cast_correction_leaves_real_skin_alone():
    for tone in ((0.54, 0.30, 0.22), (0.17, 0.080, 0.057), (0.60, 0.40, 0.30)):          # light, dark, pale skin
        assert np.allclose(sk.cast_gain(tone), 1.0)
    blue = np.array([0.107, 0.089, 0.133])
    fixed = blue * sk.cast_gain(blue)
    assert fixed[0] / fixed[1] >= 1.349 and fixed[2] / fixed[1] <= 0.821
    lum = np.array([0.2126, 0.7152, 0.0722])
    assert abs(fixed @ lum - blue @ lum) < 1e-6


def test_only_dense_beard_keeps_strands(tmp_path):
    a = np.zeros((512, 512), np.uint8)
    a[100:220, 100:300] = 130                    # moustache-like: dense
    a[300:420, 100:300] = 25                     # light stubble on the jaw
    f = tmp_path / "beard_coverage.png"
    cv2.imwrite(str(f), a)
    pr.dense_beard_only(f)
    b = cv2.imread(str(f), cv2.IMREAD_GRAYSCALE)
    assert b[160, 200] > 120 and b[360, 200] == 0
