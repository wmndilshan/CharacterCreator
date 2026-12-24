"""Phase 14: side and back photos around the finished head - the camera from the mirrored outline, the outline of hanging hair,
and what must be refused. A synthetic head with rendered label maps; no model, network or photo is loaded."""
import base64
import sys
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import photo_around as pa       # noqa: E402
import photo_hair as ph         # noqa: E402
from test_photo_hair_ears import SIZE, head, view      # noqa: E402

CENTRE = np.zeros(3)


def lopsided():
    """the synthetic head with a bump on one side, so that a mirrored picture cannot pass for the right one"""
    V, F, L, R = head()
    V = V.copy()
    V[:, 0] += 0.018 * np.exp(-((V[:, 1] - 0.05) ** 2 + V[:, 2] ** 2) / 0.03 ** 2) * (V[:, 0] > 0)
    return V, F, L, R


def test_the_back_photo_is_placed_by_its_outline():
    V, F, L, R = lopsided()
    front, back = view(V, F, np.r_[L, R], 0, name="front"), view(V, F, np.r_[L, R], 180, name="back")
    # another picture size, a tilted camera, an off-centre head
    A = np.array([[0.8 * np.cos(0.08), -0.8 * np.sin(0.08), 90], [0.8 * np.sin(0.08), 0.8 * np.cos(0.08), 20]])
    lab = cv2.warpAffine(back["parse"], A, (SIZE, SIZE), flags=cv2.INTER_NEAREST)
    v, rep = pa.opposite_view("back", np.zeros((SIZE, SIZE, 3), np.uint8), lab, front, SIZE, CENTRE)
    assert v is not None, rep
    assert v["eye"][2] < 0
    rear = V[V[:, 2] < -0.02]
    want = back["project"](rear)[0] @ A[:, :2].T + A[:, 2]
    scale = 0.8 * 2000                                                                      # px per metre
    assert np.median(np.linalg.norm(v["project"](rear)[0] - want, axis=1)) / scale < 0.004   # the parallel camera itself costs ~2 mm


def test_a_wrong_back_photo_is_refused(tmp_path, monkeypatch):
    V, F, L, R = lopsided()
    front = view(V, F, np.r_[L, R], 0, name="front")
    path = tmp_path / "back.png"
    cv2.imwrite(str(path), front["bgr"])
    face = front["parse"].copy()
    cv2.circle(face, (SIZE // 2, SIZE // 2), 40, 10, -1)                                     # a nose: somebody looks at the camera
    eyes = [np.arange(5), np.arange(5, 10)]
    monkeypatch.setattr(pa, "parse_whole", lambda *a: face)
    views, rep = pa.views_around(tmp_path, V, F, eyes, [L, R], V[:68], np.eye(3), front, back=path, log=lambda s: None)
    assert not views and "face" in rep["back"]["reason"]
    monkeypatch.setattr(pa, "parse_whole", lambda *a: None)
    views, rep = pa.views_around(tmp_path, V, F, eyes, [L, R], V[:68], np.eye(3), front, back=path, log=lambda s: None)
    assert not views and rep["back"]["reason"] == pa.UNREAD
    monkeypatch.setattr(pa, "MODE", "off")
    assert pa.views_around(tmp_path, V, F, eyes, [L, R], V[:68], np.eye(3), front, back=path) == ([], {})


def hanging(yaw, half, low, cut=False):
    """a view and its hair mask: a box of hair, half metres to each side (x) and 60 mm to front and back (z), down to y = -low"""
    v = view(*head()[:2], np.arange(3), yaw)
    e = half if abs(np.cos(np.radians(yaw))) > 0.7 else 0.06
    p = v["project"](np.array([[0, 0.05, 0], [0, -low, 0]]))[0]
    u = 2000.0 * e
    hair = np.zeros((SIZE, SIZE), np.uint8)
    hair[int(p[0, 1]):int(p[1, 1]), int(p[0, 0] - u):int(p[0, 0] + u)] = 1
    end = int(p[1, 1]) - 20 if cut else SIZE
    return v, {"hair": hair[:end], "m_px": 2000.0}


def test_the_outline_of_hanging_hair():
    vo = [hanging(y, 0.10, 0.12) for y in (0, 180, 90, -90)]
    rows = ph.outline_rows(CENTRE, *zip(*vo))
    y = 0.06 - 0.01 * np.arange(32)
    mid = (y < 0.03) & (y > -0.10)
    m = (rows.astype(float) - 128) * 1.5
    assert np.abs(m[0, mid] + 100).max() < 4 and np.abs(m[1, mid] - 100).max() < 4          # sideways, mm
    assert np.abs(m[2, mid] + 60).max() < 4 and np.abs(m[3, mid] - 60).max() < 4            # back, front
    assert (rows[:, y < -0.135] == 1).all()                                                 # no hair this low


def test_a_photo_cut_off_below_the_hair_gives_no_hem():
    rows = ph.outline_rows(CENTRE, *zip(*[hanging(y, 0.10, 0.12, cut=True) for y in (0, 180)]))
    assert not (rows == 1).any()


def test_the_text_forms():
    ch = np.zeros((8, ph.EL, ph.AZ), np.uint8)
    tint = np.full((3, ph.EL, ph.AZ), 128, np.uint8)
    size = {k: len(base64.b64decode(t.split(":")[1])) for k, t in
            {1: ph.encode(CENTRE, ch), 2: ph.encode(CENTRE, ch, tint), 3: ph.encode(CENTRE, ch, None, np.zeros((4, 32), np.uint8))}.items()}
    n = ph.EL * ph.AZ
    assert size == {1: 12 + 8 * n, 2: 12 + 11 * n, 3: 12 + 11 * n + 128}
    assert ph.encode(CENTRE, ch).startswith("ccph1:") and ph.encode(CENTRE, ch, tint, np.zeros((4, 32), np.uint8)).startswith("ccph3:")
