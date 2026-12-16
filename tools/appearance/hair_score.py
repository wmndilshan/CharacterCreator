#!/usr/bin/env python3
"""Hair silhouette / hairline error between the subject's photos and renders of the character, from the same
measurements on both (pipeline/hair_analysis.py). Shared by the hairstyle fit (tools/appearance_fit.py) and the agent's
hair.fit_silhouette / hair.inspect_hairline tools.

    hair_score.py --photo-front F [--photo-side S ...] [--render-front RF] [--render-side RS ...] [--json out.json]

The score only compares hair quantities (hairline height and shape, crown height, widths, back / top extent); it never
looks at face shape, skin colour or the beard, so the fit cannot trade hair error against identity.
"""
import argparse, json, sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "pipeline"))
sys.path.insert(0, str(HERE.parent))

# metric -> (weight, scale): error term = weight * |render - photo| / scale
FRONT = {"hairline_h": (1.5, 0.10), "hairline_curve": (0.5, 0.10), "top_h": (1.0, 0.10),
         "width_temple": (0.8, 0.08), "width_top": (1.0, 0.08)}
SIDE = {"back_ext": (0.8, 0.10), "top_ext": (1.0, 0.10), "nape_low": (0.5, 0.10)}


def metrics(front=None, sides=()):
    import cv2
    import hair_analysis as ha
    out = {}
    if front:
        out["front"] = ha.analyse(cv2.imread(str(front)), view="front")
    out["sides"] = [ha.analyse(cv2.imread(str(s)), view="side") for s in sides]
    return out


def _side_mean(sides, k):
    v = [s[k] for s in sides if isinstance(s, dict) and s.get(k) is not None]
    return float(np.mean(v)) if v else None


def score(photo: dict, render: dict) -> dict:
    """{total, terms {metric: {photo, render, err}}, bald_mismatch}. Lower is better; terms missing on either side are
    skipped (a side render that does not parse is not a zero error)."""
    terms, total, wsum = {}, 0.0, 0.0
    pf, rf = photo.get("front") or {}, render.get("front") or {}
    bald_mismatch = bool(pf.get("bald")) != bool(rf.get("bald")) if pf and rf else False
    for k, (w, s) in FRONT.items():
        if pf.get(k) is None or rf.get(k) is None:
            continue
        e = w * abs(rf[k] - pf[k]) / s
        terms[k] = {"photo": pf[k], "render": rf[k], "err": round(e, 3)}
        total += e; wsum += w
    for k, (w, s) in SIDE.items():
        a, b = _side_mean(photo.get("sides", []), k), _side_mean(render.get("sides", []), k)
        if a is None or b is None:
            continue
        e = w * abs(b - a) / s
        terms["side_" + k] = {"photo": round(a, 3), "render": round(b, 3), "err": round(e, 3)}
        total += e; wsum += w
    out = {"total": round(total / wsum, 4) if wsum else None, "terms": terms, "bald_mismatch": bald_mismatch}
    if bald_mismatch:
        out["total"] = 99.0
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--photo-front")
    ap.add_argument("--photo-side", action="append", default=[])
    ap.add_argument("--photo-metrics", help="character_meta.json (its hair_photo block) instead of the photos")
    ap.add_argument("--render-front")
    ap.add_argument("--render-side", action="append", default=[])
    ap.add_argument("--json")
    a = ap.parse_args()
    if a.photo_metrics:
        hp = json.loads(Path(a.photo_metrics).read_text()).get("hair_photo", {})
        photo = {"front": hp.get("front"), "sides": [hp[k] for k in ("left", "right") if k in hp]}
    else:
        photo = metrics(a.photo_front, a.photo_side)
    rep = {"photo": photo}
    if a.render_front or a.render_side:
        rep["render"] = metrics(a.render_front, a.render_side)
        rep["score"] = score(photo, rep["render"])
    s = json.dumps(rep, indent=1, default=str)
    if a.json:
        Path(a.json).write_text(s)
    print(s)
    return 0


if __name__ == "__main__":
    sys.exit(main())
