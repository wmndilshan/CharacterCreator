"""FLAME landmark embedding for the photo fit, with an opt-in alternative (phase 10, research: CC_LMK_EMBEDDING=<file>).

The builder fits FLAME's static iBUG-68 embedding (landmark_embedding.npy: a FLAME triangle and barycentric
coordinates per landmark) to the 68 MediaPipe-derived photo points. Phase 10 measured that the two definitions
disagree by millimetres on ground-truth-fitted FLAME surfaces (docs/research/profile-objective-phase10.md), so the
landmark terms pull the identity toward a shape that matches the definitions rather than the face. An alternative
embedding (same format) can be supplied for research: for example one re-estimated offline from scans of OTHER people
(recon_research/src/p10_lmk_embed.py writes one per held-out identity). Nothing here reads a scan or a camera; the
file is a fixed asset like the default embedding. Without CC_LMK_EMBEDDING the default file is loaded exactly as before.

File (.npz): faces_idx (68,) int, bary (68, 3) float, schema "cc_landmark_embedding_v1", source (str), and
optionally trained_on (list of str). A file that fails validation raises (a research switch never falls back silently).
"""
from __future__ import annotations

import hashlib
import os
from pathlib import Path

import numpy as np

SCHEMA = "cc_landmark_embedding_v1"
PATH = os.environ.get("CC_LMK_EMBEDDING", "").strip()


def load_default(default_path: Path):
    e = np.load(default_path, allow_pickle=True, encoding="latin1").item()
    return (np.asarray(e["full_lmk_faces_idx"]).reshape(-1).astype(np.int64),
            np.asarray(e["full_lmk_bary_coords"]).reshape(-1, 3))


def validate(faces_idx, bary, n_faces: int) -> None:
    f, b = np.asarray(faces_idx), np.asarray(bary, np.float64)
    if f.shape != (68,) or b.shape != (68, 3):
        raise ValueError(f"landmark embedding shapes {f.shape} / {b.shape} (need (68,) / (68, 3))")
    if not np.all(np.isfinite(b)) or np.any(b < -1e-6) or np.abs(b.sum(1) - 1.0).max() > 1e-6:
        raise ValueError("landmark embedding barycentrics must be finite, >= 0 and sum to 1")
    if f.min() < 0 or f.max() >= n_faces:
        raise ValueError(f"landmark embedding face index outside 0..{n_faces - 1}")


def load(default_path: Path, n_faces: int, path: str | None = None):
    """(faces_idx (68,), bary (68, 3), report). report["default"] is True when the default file was used."""
    path = PATH if path is None else path
    if not path:
        f, b = load_default(default_path)
        return f, b, {"schema": SCHEMA, "default": True}
    raw = Path(path).read_bytes()
    z = np.load(path, allow_pickle=False)
    if str(z["schema"]) != SCHEMA:
        raise ValueError(f"{path}: schema {z['schema']!r} (need {SCHEMA})")
    f = np.asarray(z["faces_idx"]).astype(np.int64)
    b = np.asarray(z["bary"], np.float64)
    validate(f, b, n_faces)
    f0, b0 = load_default(default_path)
    return f, b, {"schema": SCHEMA, "default": False, "path": str(path), "sha256": hashlib.sha256(raw).hexdigest(),
                  "source": str(z["source"]) if "source" in z.files else "",
                  "trained_on": [str(x) for x in z["trained_on"]] if "trained_on" in z.files else [],
                  "changed_landmarks": int(np.sum((f != f0) | (np.abs(b - b0).max(1) > 1e-9)))}
