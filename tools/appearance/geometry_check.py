#!/usr/bin/env python3
"""Geometry preservation check for the appearance phase: refit every subject with the current pipeline (the 'full'
variant of tools/recon_benchmark.py, on the same cached alignment folders) and compare against the previous phase's
fits in artifacts/recon/<S>/full: vertex displacement of flame_posed.npy and the independent evaluator's summary.

    geometry_check.py <out_dir> S1 S2 ... [--recon artifacts/recon]

Writes <out_dir>/geometry_check.json. Subject photos are read in place; outputs stay under artifacts/ (git-ignored).
"""
import argparse, json, sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tools" / "appearance"))
import recon_benchmark as rb  # noqa: E402
import identity_eval as ie  # noqa: E402
from editor_session import SUBJECTS, subject_dir  # noqa: E402

KEYS = ["front_lmk_rms_iod", "front_outline_mean_iod", "left_contour_mean_fh", "right_contour_mean_fh",
        "left_cranium_skin_mean_fh", "right_cranium_skin_mean_fh"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("sids", nargs="+")
    ap.add_argument("--recon", default=str(ROOT / "artifacts" / "recon"))
    a = ap.parse_args()
    out, recon = Path(a.out), Path(a.recon)
    res = {}
    for sid in a.sids:
        wd = out / sid
        wd.mkdir(parents=True, exist_ok=True)
        # reuse the previous phase's observation folder so both fits see identical alignment input
        if not (wd / "align").exists():
            import shutil
            shutil.copytree(recon / sid / "align", wd / "align")
        t = rb.fit(subject_dir(sid), wd, SUBJECTS[sid][1], "full")
        ev = ie.evaluate(wd / "full", wd / "align")
        prev = json.loads((recon / sid / "full" / "eval.json").read_text())["summary"] \
            if (recon / sid / "full" / "eval.json").exists() else {}
        r = {"fit_s": round(t, 1), "now": {k: ev["summary"].get(k) for k in KEYS}, "prev": {k: prev.get(k) for k in KEYS}}
        a0, a1 = recon / sid / "full" / "flame_posed.npy", wd / "full" / "flame_posed.npy"
        if a0.exists() and a1.exists():
            v0, v1 = np.load(a0), np.load(a1)
            if v0.shape == v1.shape:
                d = np.linalg.norm(v1 - v0, axis=-1) * 1000.0
                r["vertex_mm"] = {"mean": round(float(d.mean()), 4), "max": round(float(d.max()), 4)}
            else:
                r["vertex_mm"] = {"shape_mismatch": [list(v0.shape), list(v1.shape)]}
        res[sid] = r
        print(sid, json.dumps(r), flush=True)
        (out / "geometry_check.json").write_text(json.dumps(res, indent=1))


if __name__ == "__main__":
    main()
