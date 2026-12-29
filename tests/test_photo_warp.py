"""the calibrated dense points (pipeline/photo_warp.py): a known face seen by a known camera"""
import json
import pickle
import sys
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
import photo_dense  # noqa: E402
import photo_to_character as pc  # noqa: E402
import photo_warp as w  # noqa: E402

CAM = {"R": np.eye(3), "sc": 4600.0, "f_px": 3450.0, "tx": 500.0, "ty": 590.0}
IOD = 410.0


@pytest.fixture(scope="module")
def m():
    model = Path(pc.flame_model("generic_model.pkl"))
    if not model.is_file():
        pytest.skip("FLAME assets not installed")
    pc.install_chumpy_shim()
    fd = pickle.load(open(model, "rb"), encoding="latin1")
    return np.asarray(fd["v_template"], float), pickle.load(open(pc.FLAME_MASKS, "rb"), encoding="latin1")


def seen(V, noise=0.0):
    P = json.loads(w.POINTS.read_text())
    p = np.zeros((729, 2))
    p[P["ids"]] = photo_dense.project(np.einsum("lk,lkc->lc", np.array(P["bary"]), V[np.array(P["tri"])]), CAM)
    return p + np.random.default_rng(0).normal(0, noise, p.shape), np.full(729, 0.003 * IOD)


def wider_eyes(V, masks, mm=2.0):
    """the upper lids raised"""
    d = np.zeros_like(V)
    for k in ("left_eyeball", "right_eyeball"):
        c = V[masks[k]].mean(0)
        r = V - (c + [0, 0.006, 0.010])
        d[:, 1] += mm * 1e-3 * np.exp(-(r ** 2).sum(1) / (2 * 0.005 ** 2))
        d[masks[k]] = 0
    return V + d


def test_a_wider_eye_comes_back(m):
    V, masks = m
    true = wider_eyes(V, masks)
    p, sd = seen(true)
    dn, dp, cam, rep = w.fit(V, V, masks, CAM, p, sd, IOD)
    assert rep["accepted"] and rep["error_pct_eye_distance"]["eyes"][1] < 0.6 * rep["error_pct_eye_distance"]["eyes"][0]
    lids = np.linalg.norm(true - V, axis=1) > 1.2e-3
    assert np.linalg.norm((V + dp - true)[lids], axis=1).mean() < 0.6 * np.linalg.norm((V - true)[lids], axis=1).mean()
    assert np.linalg.norm(dp, axis=1).max() < 1.5e-3 * w.CAP_MM
    for k in ("neck", "boundary", "left_ear", "right_ear"):
        assert np.linalg.norm(dp[masks[k]], axis=1).max() < 1e-4
    for k in ("left_eyeball", "right_eyeball"):                    # the eye stays a ball, and no lid goes into it
        ball = masks[k]
        assert np.ptp(dp[ball], axis=0).max() < 1e-6
        near = np.linalg.norm(V - V[ball].mean(0), axis=1) < 0.014
        near[ball] = False
        q = V + dp
        assert np.abs(np.linalg.norm(q[near] - q[ball].mean(0), axis=1) - np.linalg.norm(V[near] - V[ball].mean(0), axis=1)).max() < 2e-4


def test_a_head_that_fits_stays(m):
    V, masks = m
    p, sd = seen(V, noise=0.4)
    dn, dp, cam, rep = w.fit(V, V, masks, CAM, p, sd, IOD)
    assert np.linalg.norm(dp, axis=1).max() < 0.8e-3


def test_turned_and_foreign_points_change_nothing(m):
    V, masks = m
    p, sd = seen(V)
    a = np.radians(40)
    turned = dict(CAM, R=np.array([[np.cos(a), 0, np.sin(a)], [0, 1, 0], [-np.sin(a), 0, np.cos(a)]]))
    for cam, q in ((turned, p), (CAM, p * [1.0, 1.7])):
        dn, dp, c, rep = w.fit(V, V, masks, cam, q, sd, IOD)
        assert not rep["accepted"] and c is cam and not dn.any() and not dp.any()


def test_without_the_model_file_the_step_is_skipped(monkeypatch, tmp_path):
    monkeypatch.setenv("CC_GNM_LANDMARKS", str(tmp_path / "none.tflite"))
    assert not w.available()


def view(yaw):
    a = np.radians(yaw)
    return dict(CAM, R=np.array([[np.cos(a), 0, np.sin(a)], [0, 1, 0], [-np.sin(a), 0, np.cos(a)]]))


def seen_from(V, cam):
    P = json.loads(w.POINTS.read_text())
    p = np.zeros((729, 2))
    p[P["ids"]] = photo_dense.project(np.einsum("lk,lkc->lc", np.array(P["bary"]), V[np.array(P["tri"])]), cam)
    return p, np.full(729, 0.003 * IOD)


def test_a_nose_is_corrected_in_depth_from_turned_photos_only(m):
    V, masks = m
    pc.install_chumpy_shim()
    F = np.asarray(pickle.load(open(pc.flame_model("generic_model.pkl"), "rb"), encoding="latin1")["f"], int)
    balls = np.r_[masks["left_eyeball"], masks["right_eyeball"]]
    tip = V[masks["nose"]][V[masks["nose"], 2].argmax()]
    true = V + np.array([0, 0.0015, 0.003]) * np.exp(-((V - tip) ** 2).sum(1) / (2 * 0.010 ** 2))[:, None]
    at = np.linalg.norm(V - tip, axis=1) < 0.006
    front = seen_from(true, CAM)[0]
    d, rep = w.nose_from_turned(V, F, balls, CAM, front, [seen_from(true, view(45)), seen_from(true, view(-40))])
    assert rep["accepted"] and len(rep["yaw_deg"]) == 2
    assert np.linalg.norm((V + d - true)[at], axis=1).mean() < 0.6 * np.linalg.norm((V - true)[at], axis=1).mean()
    assert not d[balls].any() and np.abs(d[np.linalg.norm(V - tip, axis=1) > 0.05]).max() < 1e-4
    for turned in ([], [seen_from(true, view(88))], [(seen_from(true, view(45))[0] * [1.0, 1.5], None)]):       # none, a profile, another face
        d, rep = w.nose_from_turned(V, F, balls, CAM, front, turned)
        assert not rep["accepted"] and not d.any()
