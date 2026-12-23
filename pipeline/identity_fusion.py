"""Fusing several photos of one person into a single identity embedding (docs/research/high-fidelity-identity-phase12.md).

The identity prior (identity_prior.py) turns a photo into a 512-D unit ArcFace embedding and decodes that into a face
shape. ArcFace embeddings of one person's photos scatter around a common direction, so their mean direction is a
better estimate of the person than any single one:

- every photo is embedded together with its mirror image; the mirror is a second observation of the same person that
  costs no extra photo;
- extra photos join with weight cos(yaw), never below PROFILE_WEIGHT: ArcFace was trained on mostly frontal faces, and
  a side profile at full weight makes the average person worse;
- an extra photo that does not look like the front photo's person (cosine below MIN_SAME_PERSON) is left out and
  reported, and so is a second copy of the same file.

Only numpy: no models, no files, so the rules are testable on their own."""
from __future__ import annotations

import numpy as np

PROFILE_WEIGHT = 0.3       # weight floor of a side photo; 0.15-0.5 measured within 0.02 mm of each other
MIN_SAME_PERSON = 0.15     # cosine to the front photo; measured: same person >= 0.25, different people 0.08 mean, 0.34 max
SCHEMA = "cc_identity_fusion_v1"


def unit(v) -> np.ndarray:
    v = np.asarray(v, dtype=np.float64)
    n = np.linalg.norm(v)
    if not np.isfinite(n) or n < 1e-9:
        raise ValueError("embedding is zero or not finite")
    return v / n


def view_weight(yaw_deg: float) -> float:
    """weight of an extra photo whose head is turned by yaw_deg (the front photo always has weight 1)"""
    if not np.isfinite(yaw_deg):
        return PROFILE_WEIGHT
    return max(PROFILE_WEIGHT, float(np.cos(np.radians(yaw_deg))))


def photo_embedding(embeddings) -> np.ndarray:
    """one photo's unit embedding from its crops (the photo and its mirror)"""
    return unit(np.mean([unit(e) for e in embeddings], axis=0))


def fuse(front, extras) -> tuple[np.ndarray, dict]:
    """front: the front photo's crops [512-D, ...]; extras: [{"name", "yaw_deg", "embeddings", "digest"?}, ...].
    Returns (fused unit embedding, report). Independent of the order of the extras."""
    f = photo_embedding(front)
    rows, terms, seen = [], [], set()
    for x in sorted(extras, key=lambda x: str(x["name"])):
        row = {"name": str(x["name"]), "yaw_deg": round(float(x["yaw_deg"]), 1), "used": False}
        rows.append(row)
        if not len(x["embeddings"]):
            row["reason"] = "no_face"
            continue
        if x.get("digest") is not None and x["digest"] in seen:
            row["reason"] = "duplicate_photo"
            continue
        seen.add(x.get("digest"))
        try:
            e = photo_embedding(x["embeddings"])
        except ValueError:
            row["reason"] = "invalid_embedding"
            continue
        row["cosine_to_front"] = round(float(f @ e), 4)
        if f @ e < MIN_SAME_PERSON:
            row["reason"] = "different_person"
            continue
        w = view_weight(float(x["yaw_deg"]))
        row.update(used=True, weight=round(w, 4))
        terms.append(w * e)
    return unit(f + np.sum(terms, axis=0) if terms else f), {"schema": SCHEMA, "crops_front": len(front), "extras": rows}
