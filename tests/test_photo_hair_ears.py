"""Phase 14: hair maps and personal ears measured on photographs, on a synthetic head with rendered label maps.
No model, network or photo is loaded."""
import base64
import sys
from pathlib import Path

import cv2
import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
import photo_ears as pe         # noqa: E402
import photo_hair as ph         # noqa: E402
import photo_stereo as ps       # noqa: E402

RADII = np.array([0.075, 0.105, 0.090])
SIZE = 640


def head(n_lat=90, n_lon=140):
    """an egg with two flat ears that stand off it"""
    la = np.linspace(-np.pi / 2 + 0.03, np.pi / 2 - 0.03, n_lat)
    lo = np.linspace(-np.pi, np.pi, n_lon + 1)[:-1]
    A, O = np.meshgrid(la, lo, indexing="ij")
    V = np.stack([np.cos(A) * np.sin(O), np.sin(A), np.cos(A) * np.cos(O)], -1).reshape(-1, 3) * RADII
    r = np.hypot((V[:, 1] + 0.005) / 0.034, (V[:, 2] + 0.004) / 0.019)
    ear = r < 1
    side = np.sign(V[:, 0])
    # a flap hinged at its front edge
    lift = np.clip(1.25 - r, 0, 0.35) / 0.35
    V[:, 0] += side * ear * lift * (0.006 + 0.35 * np.clip(0.016 - V[:, 2], 0, 0.04))
    V[:, 2] -= ear * lift * 0.010
    i = np.arange(n_lat - 1)[:, None] * n_lon
    j = np.arange(n_lon)
    a, b = (i + j).ravel(), (i + (j + 1) % n_lon).ravel()
    F = np.r_[np.c_[a, b, b + n_lon], np.c_[a, b + n_lon, a + n_lon]]
    ids = np.nonzero(ear)[0]
    return V, F, ids[V[ids, 0] > 0], ids[V[ids, 0] < 0]


def view(V, F, ears, yaw, hair=None, name="v"):
    """camera at yaw (degrees to the person's left) and the label map a parser would give; hair(points) -> bool"""
    a, dist, f = np.radians(yaw), 1.0, 2000.0
    r, fw = np.array([np.cos(a), 0, -np.sin(a)]), np.array([np.sin(a), 0, np.cos(a)])

    def project(X):
        z = dist - X @ fw
        return np.stack([SIZE / 2 + f * (X @ r) / z, SIZE / 2 - f * X[:, 1] / z], 1), z
    px, z = project(V)
    tri, bar = ps.raster(px, z, F, SIZE, SIZE)
    lab = np.where(tri >= 0, 1, 0).astype(np.uint8)
    flag = np.zeros(len(V), bool)
    flag[ears] = True
    t = np.maximum(tri, 0)
    if hair is not None:
        lab[(tri >= 0) & hair(np.einsum("hwk,hwkc->hwc", bar, V[F[t]]))] = 17
    lab[(tri >= 0) & (flag[F[t]].sum(2) >= 2)] = 7
    bgr = np.where((lab == 17)[..., None], 40, np.where((lab > 0)[..., None], 170, 10)).astype(np.uint8).repeat(1, 2)
    return {"name": name, "bgr": np.broadcast_to(bgr, lab.shape + (3,)).copy(), "parse": lab, "project": project, "eye": fw * dist}


@pytest.fixture(scope="module")
def model():
    return head()


def person(model, q):
    V, F, L, R = model
    X = pe.Ear(V, F, L, "left").move(V, q)
    return pe.Ear(V, F, R, "right").move(X, q)


# ---------------------------------------------------------------- ears
def test_ears_follow_the_photographs(model):
    V, F, L, R = model
    T = person(model, [5, 3, -10, 0, 0, 0])
    views = [view(T, F, np.r_[L, R], y, name=str(y)) for y in (0, 45, -45)]
    X, rep = pe.fit(V, F, L, R, views, log=lambda s: None)
    assert rep["accepted"]
    # height and vertical place are certain; how far back and how far out trade off in a single oblique photo
    for s, ids in (("left", L), ("right", R)):
        assert abs(X[ids, 1].mean() - T[ids, 1].mean()) < 0.0015
        assert abs(np.ptp(X[ids, 1]) - np.ptp(T[ids, 1])) < 0.003
        if rep["sides"][s]["from"] == "photos":
            before, after = rep["sides"][s]["outline_mm"]
            assert after < 0.4 * before
    far = np.linalg.norm(V[:, None] - V[np.r_[L, R]][None, ::7], axis=2).min(1) > 0.045
    assert np.abs(X - V)[far].max() == 0                                    # the face is left alone


def test_matching_ears_stay(model):
    V, F, L, R = model
    X, _ = pe.fit(V, F, L, R, [view(V, F, np.r_[L, R], y) for y in (45, -45)], log=lambda s: None)
    assert np.linalg.norm(X - V, axis=1).max() < 0.003


def test_an_unseen_ear_mirrors_the_other(model):
    V, F, L, R = model
    X, rep = pe.fit(V, F, L, R, [view(person(model, [6, 0, 0, 0, 0, 0]), F, np.r_[L, R], 45)], log=lambda s: None)
    assert rep["accepted"] and rep["sides"]["right"]["from"] == "the other ear"
    assert X[R, 1].mean() - V[R, 1].mean() > 0.003


def test_hidden_or_broken_ears_change_nothing(model):
    V, F, L, R = model
    covered = view(V, F, np.r_[L, R], 45)
    covered["parse"][covered["parse"] == 7] = 17
    half = view(person(model, [6, 0, 0, 0, 0, 0]), F, np.r_[L, R], 45)
    y = np.nonzero(half["parse"] == 7)[0]
    half["parse"][int(np.median(y)):][half["parse"][int(np.median(y)):] == 7] = 1
    for v in (covered, half):
        X, rep = pe.fit(V, F, L, R, [v], log=lambda s: None)
        assert not rep["accepted"] and np.array_equal(X, V)


def test_ears_switch(model, monkeypatch):
    V, F, L, R = model
    monkeypatch.setattr(pe, "MODE", "off")
    X, rep = pe.fit(V, F, L, R, [view(person(model, [6, 0, 0, 0, 0, 0]), F, np.r_[L, R], 45)], log=lambda s: None)
    assert X is V and not rep["accepted"]


# ---------------------------------------------------------------- hair
def measure(model, line, crown_bare=False):
    V, F, L, R = model

    def hair(X):
        up = X[..., 1] > np.where(X[..., 2] > 0.02, line, -0.03)
        return up & ~(crown_bare & (X[..., 1] > 0.055))
    views = [view(V, F, np.r_[L, R], y, hair, str(y)) for y in (0, 45, -45)]
    eyes = [np.nonzero(np.linalg.norm(V - [s * 0.03, 0.005, 0.085], axis=1) < 0.012)[0] for s in (-1, 1)]
    return ph.measure(V, F, np.r_[L, R], eyes, views, {"class": "short", "base_style": "side_part", "fields": {}}, log=lambda s: None)


def channel(m, c):
    raw = base64.b64decode(m["fields"]["photoHair"][len("ccph1:"):])
    assert len(raw) == 12 + ph.CH * ph.EL * ph.AZ if hasattr(ph, "CH") else 12 + 8 * ph.EL * ph.AZ
    return np.frombuffer(raw, np.uint8, offset=12).reshape(8, ph.EL, ph.AZ)[c].astype(float)


def front_line(m):
    """elevation (degrees) where the measured hairline crosses the middle of the forehead"""
    col = channel(m, 0)[:, ph.AZ // 2 - 2:ph.AZ // 2 + 3].mean(1)
    k = np.nonzero((col[:-1] < 128) & (col[1:] >= 128))[0]
    return -90 + 4 * float(k[-1])


def test_the_hairline_is_the_photographed_one(model):
    low, high = measure(model, 0.076), measure(model, 0.093)
    lo, hi = front_line(low), front_line(high)
    assert hi - lo > 8, (lo, hi)
    assert low["report"]["hair_seen"] and high["report"]["hair_seen"]


def test_hair_far_below_the_hairline_is_a_fringe(model):
    m = measure(model, 0.045)
    assert m["report"]["fringe"]["share"] > 0.5 and m["fields"]["bangsLengthCm"] >= 2


def test_a_bald_crown_stays_bald(model):
    m = measure(model, 0.03, crown_bare=True)
    assert channel(m, 0)[-4:].mean() < 128                                  # outside the hairline
    assert m["report"]["hair_seen"]                                         # but the ring around it is hair


def test_grey_hair_is_not_blond():
    import hair_analysis as ha
    assert ha.gray_share([0.20, 0.19, 0.18]) > 0.25                         # grey
    assert ha.gray_share([0.27, 0.18, 0.09]) == 0                           # blond
    assert ha.gray_share([0.132, 0.118, 0.100]) == 0                        # ash blond in cool light
    assert ha.gray_share([0.04, 0.035, 0.03]) == 0                          # black, with a neutral sheen


def test_no_photo_no_map(model):
    V, F, L, R = model
    assert ph.measure(V, F, np.r_[L, R], [[0], [1]], [], None) is None


def test_a_lamps_shine_on_dark_hair_is_no_hair_colour():
    """black hair with a colourless shine keeps its black; a brown streak and white hair stay lighter"""
    share = ph.pigment_share([[0.055, 0.056, 0.060],     # shine on black hair
                              [0.080, 0.045, 0.030],     # brown
                              [0.45, 0.33, 0.20],        # blond
                              [0.40, 0.40, 0.42]])       # white
    assert share[0] < 0.02 and (share[1:] > 0.95).all()


def test_brows_of_light_hair_are_not_black():
    import hair_analysis
    assert hair_analysis.brow_shade(6.2, 1.0) == 3.0
    assert hair_analysis.brow_shade(2.0, 1.0) == 2.0        # already light
    assert hair_analysis.brow_shade(7.9, 10.5) == 7.9       # dark hair: as measured


def test_loose_strands_before_the_ear_are_no_sideburn():
    import base64
    import photo_hair as p
    ch = np.full((8, p.EL, p.AZ), 150, np.uint8)
    text = p.encode((0.0, 0.0, 0.0), ch)
    got = np.frombuffer(base64.b64decode(p.without_sideburns(text)[6:]), np.uint8)[12:].reshape(8, p.EL, p.AZ)
    at = lambda el, az: int(got[0, round((el + 90) / p.STEP), round((az + 180) / p.STEP) % p.AZ])    # noqa: E731
    assert at(-30, 64) < 128 and at(-30, -64) < 128                      # the cheek before both ears
    assert at(8, 64) == at(-30, 120) == at(-30, 180) == at(20, 0) == 150  # temple, behind the ear, nape, forehead
    assert at(-6, 52) < 128 and at(-6, 84) == 150                        # the edge falls towards the ear, no tuft at its front corner
    assert (got[1:] == 150).all() and p.without_sideburns("") == ""


def combed(az, el, noise=0.15):
    """strand axes on a round head: all towards one place, with some disorder and any sign"""
    from types import SimpleNamespace
    az2, el2 = np.meshgrid(np.arange(-180, 180, 3.0), np.arange(-60, 88, 3.0))
    a, e = np.radians(az2), np.radians(el2)
    D = np.stack([np.sin(a) * np.cos(e), np.sin(e), np.cos(a) * np.cos(e)], -1)
    east = np.stack([np.cos(a), 0 * a, -np.sin(a)], -1)
    north = np.cross(D, east)
    a, e = np.radians(az), np.radians(el)
    g = np.array([np.sin(a) * np.cos(e), np.sin(e), np.cos(a) * np.cos(e)])
    t = g - (D @ g)[..., None] * D
    phi = np.arctan2((t * north).sum(-1), (t * east).sum(-1)) + np.random.default_rng(0).normal(0, noise, az2.shape)
    s = np.random.default_rng(1).choice((-1, 1), az2.shape)
    head = SimpleNamespace(D=D, east=east, north=north, az2=az2, el2=el2, area=np.cos(np.radians(el2)))
    return head, np.stack([np.cos(phi), np.sin(phi)], -1) * s[..., None], np.ones(az2.shape)


@pytest.mark.parametrize("at", [(180, 6), (174, -18), (-168, 30)])
def test_hair_combed_to_one_place_is_a_ponytail(at):
    a, e, _ = ph.find_ponytail(*combed(*at))
    assert abs((a - at[0] + 180) % 360 - 180) <= 9 and abs(e - at[1]) <= 9


def test_loose_hair_is_no_ponytail():
    assert ph.find_ponytail(*combed(180, -88)) is None
    head, T, _ = combed(180, 6)
    assert ph.find_ponytail(head, T, np.zeros(head.az2.shape)) is None      # the back was not photographed


def test_a_tail_ends_where_the_photos_show_it():
    t = ph.tail_of((180.0, 0.0, None), 17.0, True)
    assert t["kind"] == "ponytail" and t["tailLengthCm"] == 30.0            # 10 cm more: the picture cut it off
    assert ph.tail_of((180.0, 0.0, None), 17.0, False)["tailLengthCm"] == 20.0


def test_a_low_bun_is_no_tail(model):
    """tied hair that ends at the nape is a bun; hair hanging lower or out of the picture is not"""
    V, F, L, R = model
    eyes = [np.nonzero(np.linalg.norm(V - [s * 0.03, 0.005, 0.085], axis=1) < 0.012)[0] for s in (-1, 1)]
    head = ph.Head(V, F, np.r_[L, R], ph.head_centre(V, eyes, (L, R)))

    def seen(low, name, cut=False):
        project = lambda X: (np.stack([500 + 1000 * X[:, 2], 300 - 1000 * (X[:, 1] - head.C[1])], 1), np.ones(len(X)))
        hair = np.zeros((500, 1000), np.uint8)
        hair[100:500 if cut else int(300 + 1000 * low), 400:600] = 1
        return {"name": name, "around": True, "project": project}, {"hair": hair, "m_px": 1000.0}
    pick = lambda low, cut=False: ph.find_low_bun(head, *zip(*[seen(low, n, cut) for n in ("left", "right", "back")]))
    assert pick(0.11)["kind"] == "bun" and pick(0.17) is None and pick(0.11, cut=True) is None
    # the gathered hair above a tail is no bun either (sheet photos: a ponytail's tie read as a bun)
    bun = lambda low, cut=False: ph.find_bun(head, *zip(*[seen(low, n, cut) for n in ("left", "right", "back")]), {})
    assert bun(0.17) is None and bun(0.11, cut=True) is None


def test_a_parting_is_where_the_combing_turns():
    import photo_hair as ph
    az, el = np.arange(ph.AZ) * ph.STEP - 180.0, np.arange(ph.EL) * ph.STEP - 90.0
    comb = lambda at: np.tile(np.where(az < at, -0.8, 0.8), (len(el), 1))    # noqa: E731
    kind, off = ph.parting(comb(-20.0), el, az, (34, 56), 0.76, 0.30)
    assert kind == "side" and -0.5 < off < -0.2
    assert ph.parting(comb(1.0), el, az, (34, 56), 0.76, 0.30)[0] == "center"
    assert ph.parting(np.zeros((len(el), len(az))), el, az) is None              # combed straight back
    assert ph.parting(0.15 * comb(0.0), el, az, (34, 56), 0.76, 0.30) is None    # noise is no parting
