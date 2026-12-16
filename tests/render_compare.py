#!/usr/bin/env python3
"""Compare two render_matrix.py runs of the same subject capture by capture: per-image difference statistics and
side-by-side sheets (A | B | |A-B| x4). Images stay local (artifacts/, git-ignored).

    python tests/render_compare.py artifacts/render_matrix/baseline/face5 artifacts/render_matrix/candidate/face5 OUT
"""
import json, os, sys
import numpy as np
from PIL import Image


def load(p):
    return np.asarray(Image.open(p).convert("RGB")).astype(np.float32)


def stats(a, b):
    d = np.abs(a - b)
    m = d.max(axis=2)
    return {"mean_abs": float(d.mean()), "p99_abs": float(np.percentile(m, 99)), "max_abs": float(m.max()),
            "changed_frac_gt2": float((m > 2).mean()), "changed_frac_gt8": float((m > 8).mean()),
            "luma_mean_a": float((a @ [0.2126, 0.7152, 0.0722]).mean()), "luma_mean_b": float((b @ [0.2126, 0.7152, 0.0722]).mean())}


def main():
    A, B, out = sys.argv[1], sys.argv[2], sys.argv[3]
    os.makedirs(out, exist_ok=True)
    ma, mb = json.load(open(os.path.join(A, "manifest.json"))), json.load(open(os.path.join(B, "manifest.json")))
    ib = {(c["light"], c["view"]): c for c in mb["captures"]}
    rows = []
    for ca in ma["captures"]:
        cb = ib.get((ca["light"], ca["view"]))
        if not cb or not ca.get("file") or not cb.get("file"):
            continue
        cam_match = ca["camera_request"] == cb["camera_request"]
        a, b = load(ca["file"]), load(cb["file"])
        if a.shape != b.shape:
            rows.append({"light": ca["light"], "view": ca["view"], "error": f"size {a.shape} vs {b.shape}"})
            continue
        s = stats(a, b)
        s.update({"light": ca["light"], "view": ca["view"], "camera_match": cam_match})
        rows.append(s)
        diff = np.clip(np.abs(a - b) * 4.0, 0, 255)
        sheet = np.concatenate([a, b, diff], axis=1).astype(np.uint8)
        Image.fromarray(sheet).save(os.path.join(out, f"{ca['light']}__{ca['view']}.png"))
    json.dump({"a": ma["label"], "b": mb["label"], "subject": ma["subject"], "rows": rows}, open(os.path.join(out, "compare.json"), "w"), indent=1)
    for r in rows:
        if "error" in r:
            print(r["light"], r["view"], r["error"])
        else:
            print(f"{r['light']:7s} {r['view']:14s} cam={'ok' if r['camera_match'] else 'MISMATCH'} mean|d|={r['mean_abs']:.3f} "
                  f"p99={r['p99_abs']:.0f} max={r['max_abs']:.0f} >8:{100*r['changed_frac_gt8']:.2f}%  luma {r['luma_mean_a']:.1f}->{r['luma_mean_b']:.1f}")


if __name__ == "__main__":
    main()
