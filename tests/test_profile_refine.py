"""A side photo whose first face parse loses the nose is parsed again on crops (prepare_photo_views.refine_profile)."""
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pipeline"))
import prepare_photo_views as ppv   # noqa: E402

LOST = np.zeros((400, 300), np.uint8)
LOST[100:300, 100:200] = 1                       # skin, no nose


def run(monkeypatch, good_at=None, first=(False, 0)):
    """parse() returns a face with a nose for the crop number good_at; quality is read from the nose"""
    calls = []

    def parse(torch, net, img, box):
        calls.append(box)
        t = LOST.copy()
        if good_at is not None and len(calls) == good_at:
            t[180:220, 200:230] = 10
        return t
    monkeypatch.setattr(ppv, "parse", parse)
    monkeypatch.setattr(ppv, "profile_quality", lambda lab: (True, 18) if (lab == 10).any() else first)
    lab, rep = ppv.refine_profile(None, None, np.full((400, 300, 3), 128, np.uint8), LOST.copy())
    return lab, rep, calls


def test_a_good_parse_is_kept_as_it_is(monkeypatch):
    lab, rep, calls = run(monkeypatch, first=(True, 18))
    assert rep == {"whole_frame_accepted": True, "crop": None} and not calls and (lab == LOST).all()


def test_the_crop_that_finds_the_nose_is_used(monkeypatch):
    lab, rep, calls = run(monkeypatch, good_at=3)
    assert (lab == 10).sum() > 0 and rep["crop"]["accepted"] and rep["crop"]["points"] == 18
    assert len(calls) == 6                        # no further crop size once one works


def test_nothing_better_changes_nothing(monkeypatch):
    lab, rep, calls = run(monkeypatch)
    assert (lab == LOST).all() and rep["crop"] is None and len(calls) == 18


def test_quality_refuses_a_face_without_a_nose():
    assert ppv.profile_quality(LOST)[0] is False
