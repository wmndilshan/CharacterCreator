import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import agent_design_loop as adl  # noqa: E402

CAT = {"hair_fields": [{"name": "hairlineOffsetMm", "min": -12, "max": 12}],
       "skin_fields": [{"name": "warmth", "min": -1, "max": 1, "value": 0}],
       "brow_fields": [{"name": "thickness", "lo": 0.2, "hi": 2.0}],
       "morphs": [{"name": "jawWidth", "group": "jaw", "min": -1, "max": 1}]}


def test_model_edits_are_checked_and_clamped():
    edits, notes = adl.validate([{"op": "hair.set", "values": {"hairlineOffsetMm": -40, "nope": 1}},
                                 {"op": "face.brow", "values": {"thickness": 0.5}},
                                 {"op": "studio.quit", "values": {}},
                                 {"op": "face.morph", "values": {"jawWidth": "wide"}}], CAT)
    assert edits == [{"op": "hair.set", "values": {"hairlineOffsetMm": -12.0}}, {"op": "face.brow", "values": {"thickness": 0.5}}]
    assert len(notes) == 3
    assert adl.validate("not a list", CAT) == ([], [])


def test_at_most_four_fields_a_round():
    many = [{"op": "face.morph", "values": {"jawWidth": 0.1}}] * 6
    edits, notes = adl.validate(many, CAT)
    assert sum(len(e["values"]) for e in edits) == 4 and len(notes) == 2


def test_an_edit_is_kept_only_if_it_helps_without_breaking_another_error():
    m0 = {"hair": 1.0, "skin": 10.0, "face": 0.2}
    assert adl.objective(m0, m0) == 3.0
    assert adl.keep({"hair": 0.8, "skin": 10.0, "face": 0.2}, m0, m0)
    assert not adl.keep({"hair": 1.0, "skin": 10.0, "face": 0.2}, m0, m0)              # no change
    assert not adl.keep({"hair": 0.5, "skin": 12.0, "face": 0.2}, m0, m0)              # skin 20 % worse
    assert adl.keep({"hair": 0.9, "skin": None, "face": 0.2}, m0, m0)                  # an unmeasured term counts as unchanged


def test_face_error_is_relative_and_uses_shared_measures():
    assert abs(adl.face_error({"a": 1.0, "b": 2.0}, {"a": 1.1, "c": 5.0}) - 0.1) < 1e-9
    assert adl.face_error({"a": 1.0}, {}) is None
