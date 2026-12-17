#!/usr/bin/env python3
"""Synthetic checks for exact FLAME-to-studio photo-expression persistence."""
import json
import os
import sys
import tempfile
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "pipeline"))
from photo_to_character import photo_flame_rig_entry  # noqa: E402


def transfer_fixture():
    return {
        "n_obj": np.array(5), "n_flame": np.array(3), "harm_ids": np.array([], dtype=np.int64),
        "luu_d": np.array([]), "luu_r": np.array([], dtype=np.int64), "luu_c": np.array([], dtype=np.int64),
        "lub_d": np.array([]), "lub_r": np.array([], dtype=np.int64), "lub_c": np.array([], dtype=np.int64),
        "aux_ids": np.array([], dtype=np.int64), "aux_knn_idx": np.zeros((0, 1), dtype=np.int64),
        "aux_knn_w": np.zeros((0, 1)), "eyeball_5023": np.array([], dtype=np.int64),
        "eye_l_v": np.array([3]), "eye_l_mask": np.array([1]), "eye_r_v": np.array([4]), "eye_r_mask": np.array([2]),
        "dental_upper_v": np.array([], dtype=np.int64), "dental_lower_v": np.array([], dtype=np.int64),
        "upper_lip_anc": np.array([], dtype=np.int64), "chin_anc": np.array([], dtype=np.int64),
    }


def main():
    op = transfer_fixture()
    neutral = np.array([[0.0, 0.0, 0.0], [0.1, 0.0, 0.0], [0.0, 0.1, 0.0]])
    expression = np.array([[0.001, 0.002, 0.003], [0.004, 0.0, 0.0], [0.0, -0.002, 0.001]])
    entry = photo_flame_rig_entry(neutral, neutral + expression, op)
    delta = np.asarray(entry["vertex_delta"])
    assert entry["space"] == "studio_head_metres"
    assert np.allclose(delta[:3], expression)
    assert np.allclose(delta[3], expression[1])
    assert np.allclose(delta[4], expression[2])
    assert np.allclose(photo_flame_rig_entry(neutral, neutral, op)["vertex_delta"], 0.0)

    with tempfile.TemporaryDirectory() as td:
        path = Path(td) / "rig.json"
        path.write_text(json.dumps({"photo_flame_expression": entry}))
        loaded = np.asarray(json.loads(path.read_text())["photo_flame_expression"]["vertex_delta"])
        assert np.allclose(loaded, delta)

    for bad in (np.full_like(neutral, np.nan), neutral[:2], neutral + 0.2):
        posed = bad if bad.shape == neutral.shape else bad
        try:
            photo_flame_rig_entry(neutral, posed, op)
        except ValueError:
            pass
        else:
            raise AssertionError(f"invalid expression accepted: shape={bad.shape}")
    print("photo expression: transfer, neutral separation, JSON round trip and validation passed")


if __name__ == "__main__":
    main()
