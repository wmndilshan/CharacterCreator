"""Dense front-photo fit and the studio head's extra points: a known face, seen through a known camera, must come back."""
import pickle
import sys
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
import photo_dense  # noqa: E402
import photo_to_character as pc  # noqa: E402
import studio_surface  # noqa: E402

CAM = {"R": np.eye(3), "sc": 4600.0, "f_px": 3450.0, "tx": 500.0, "ty": 590.0}
IOD = 410.0


@pytest.fixture(scope="module")
def flame():
    model = Path(pc.flame_model("generic_model.pkl"))
    if not model.is_file() or not Path(pc.TRANSFER_NPZ).is_file():
        pytest.skip("FLAME assets not installed")
    pc.install_chumpy_shim()
    fd = pickle.load(open(model, "rb"), encoding="latin1")
    return {"F": np.asarray(fd["f"], int), "vt": np.asarray(fd["v_template"], float), "S": np.asarray(fd["shapedirs"], float),
            "masks": pickle.load(open(pc.FLAME_MASKS, "rb"), encoding="latin1")}


def seen(V, m):
    """the photo's 478 points for the head V: the interior ones, and an outline from the head itself"""
    P = __import__("json").loads(photo_dense.POINTS.read_text())
    lm = np.zeros((478, 2))
    lm[P["ids"]] = photo_dense.project(np.einsum("lk,lkc->lc", np.array(P["bary"]), V[np.array(P["tri"])]), CAM)
    skin = np.setdiff1d(m["masks"]["face"], np.concatenate([m["masks"][k] for k in ("boundary", "neck", "left_ear", "right_ear",
                                                                                    "left_eyeball", "right_eyeball")]))
    rel = photo_dense.project(V[skin], CAM) - lm[1]
    far = np.linalg.norm(rel, axis=1)
    for i, a in zip(photo_dense.OUTLINE, np.radians(np.linspace(190, -10, len(photo_dense.OUTLINE)))):
        d = np.array([np.cos(a), np.sin(a)])
        lm[i] = lm[1] + d * np.where(rel @ d / far > 0.9985, far, -1).max()
    return lm


def person(m):
    rng = np.random.default_rng(3)
    Vn = m["vt"] + m["S"][:, :, :20] @ rng.normal(0, 0.5, 20)
    return Vn, Vn + m["S"][:, :, 300:310] @ np.array([1.5, .3, .4, .8, .3, .2, .3, -.6, 0, .3])


def aligned_error(A, B):
    """mean distance after the best similarity: one photo cannot tell size and distance"""
    a, b = A - A.mean(0), B - B.mean(0)
    U, s, Vt = np.linalg.svd(a.T @ b)
    s[2] *= np.sign(np.linalg.det(U @ Vt))
    R = U @ np.diag([1, 1, np.sign(np.linalg.det(U @ Vt))]) @ Vt
    return np.linalg.norm(a @ R * s.sum() / (a * a).sum() - b, axis=1).mean()


def test_a_known_face_comes_back(flame):
    Vn, Vp = person(flame)
    n, p, _, rep = photo_dense.fit(flame["vt"], flame["vt"], flame["S"], flame["masks"], CAM, seen(Vp, flame), IOD)
    assert rep["accepted"]
    face = flame["masks"]["face"]
    e = lambda A, B: aligned_error(A[face], B[face])
    assert e(p, Vp) < 0.6 * e(flame["vt"], Vp)
    assert all(after < 1.0 for _, after in rep["error_pct_eye_distance"].values())


def test_an_overdriven_smile_is_brought_back(flame):
    Vn, Vp = person(flame)
    much = Vn + 2.0 * (Vp - Vn)
    _, p, _, rep = photo_dense.fit(Vn, much, flame["S"], flame["masks"], CAM, seen(Vp, flame), IOD)
    lips = flame["masks"]["lips"]
    e = lambda A: np.linalg.norm(A[lips] - Vp[lips], axis=1).mean()
    assert rep["accepted"] and e(p) < 0.5 * e(much)


def test_turned_photo_and_nonsense_points_change_nothing(flame):
    Vn, Vp = person(flame)
    a = np.radians(40)
    turned = dict(CAM, R=np.array([[np.cos(a), 0, np.sin(a)], [0, 1, 0], [-np.sin(a), 0, np.cos(a)]]))
    lm = seen(Vp, flame)
    n, p, c, rep = photo_dense.fit(Vn, Vp, flame["S"], flame["masks"], turned, lm, IOD)
    assert not rep["accepted"] and n is Vn and p is Vp and c is turned
    wrong = lm * [1.0, 1.6]
    n, p, _, rep = photo_dense.fit(Vn, Vp, flame["S"], flame["masks"], CAM, wrong, IOD)
    assert not rep["accepted"] and n is Vn and p is Vp


def test_base_relief_does_not_reach_another_face(flame):
    op = np.load(pc.TRANSFER_NPZ)
    base = np.asarray(op["verts_f5"], float)
    m = flame["masks"]
    s = studio_surface.Settle(base, flame["F"], pc.parse_skin_triangles(pc.NEUTRAL_OBJ)[1], m,
                              np.r_[m["left_eyeball"], m["right_eyeball"]])
    assert 300 < len(s.ids) < 2500 and s.ids.min() >= 5023
    assert s.relief_mm.max() > 0.5                                   # there is relief to remove
    Vn, _ = person(flame)
    V = base + pc.apply_transfer(Vn - base[:5023], op)
    W = s.place(V, V[:5023])
    d, _, _ = studio_surface.nearest(W[s.ids], Vn, s.F)
    assert d.max() < 1e-5
    rest = np.setdiff1d(np.arange(len(V)), s.ids)
    assert np.array_equal(W[rest], V[rest])
