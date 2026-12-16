#!/usr/bin/env python3
"""Facial hair in the native editor vs. the photo: build each subject (the photo build applies its facial-hair layer),
capture the front portrait with and without the beard, and measure the render with the same detector as the photo
(pipeline/facial_hair.py), so the beard's coverage per region and its colour are compared like with like.

    beard_check.py <out_dir> S7 S6 S1 [--beard-args '{"density": 1.2}']

Writes <out_dir>/beard_check.json and, per subject, photo | render | render without beard | coverage maps.
"""
import argparse, json, sys, time
from pathlib import Path

import cv2
import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE.parents[1] / "pipeline"))
from editor_session import Editor, subject_dir  # noqa: E402
import appearance_eval as ae  # noqa: E402
import facial_hair as fh  # noqa: E402
from appearance_lab import linear_to_lab  # noqa: E402


def measure(bgr):
    P = ae.landmarks(bgr)
    if P is None:
        return None, None
    parse = ae.parse_face(bgr, P)
    r = fh.analyse(bgr, P=P, parse=parse)
    if r is None:
        return None, None
    info = r["info"]
    reg = {k: v["coverage"] for k, v in info["regions"].items()}
    col = info.get("hair_lin_rgb")
    out = {"coverage_mean": info["coverage_mean"], "regions": reg, "grey_fraction": info.get("grey_fraction"),
           "hair_lab": None if col is None else [round(float(x), 1) for x in linear_to_lab(np.array([col]))[0]]}
    vis = bgr.copy()
    heat = cv2.applyColorMap((r["coverage"] * 255).astype(np.uint8), cv2.COLORMAP_INFERNO)
    m = r["roi"]
    vis[m] = (0.4 * vis[m] + 0.6 * heat[m]).astype(np.uint8)
    return out, vis


def crop_face(img, P=None, size=420):
    P = ae.landmarks(img) if P is None else P
    if P is None:
        return cv2.resize(img, (size, size))
    lo, hi = P[:, :2].min(0), P[:, :2].max(0)
    c, s = (lo + hi) / 2, max(hi - lo) * 1.35
    x0, y0 = int(c[0] - s / 2), int(c[1] - s / 2 + 0.05 * s)
    pad = cv2.copyMakeBorder(img, 2000, 2000, 2000, 2000, cv2.BORDER_CONSTANT, value=(40, 40, 40))
    return cv2.resize(pad[y0 + 2000:y0 + 2000 + int(s), x0 + 2000:x0 + 2000 + int(s)], (size, size))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("sids", nargs="+")
    ap.add_argument("--beard-args", default="")
    ap.add_argument("--lighting", default="Studio Key")
    a = ap.parse_args()
    out = Path(a.out); out.mkdir(parents=True, exist_ok=True)
    ed = Editor(out / "editor")
    res = {}
    try:
        for sid in a.sids:
            r = {"build": ed.build(sid)}
            ed.apply("render.lighting", name=a.lighting)
            if a.beard_args:
                r["beard_override"] = ed.apply("face.beard", **json.loads(a.beard_args))
            r["beard_state"] = ed.call("cmd.apply", op="face.beard", args={}, timeout_ms=60000)
            ed.camera(yaw=0.0, dist=0.55, fov=30.0)
            time.sleep(3)
            on = cv2.imread(ed.capture(f"{sid}_beard", out / f"{sid}_beard.png"))
            ed.apply("face.beard", enabled=False)
            time.sleep(3)
            off = cv2.imread(ed.capture(f"{sid}_nobeard", out / f"{sid}_nobeard.png"))
            ed.apply("face.beard", enabled=True)
            photo = cv2.imread(str(subject_dir(sid) / "front.png"))
            r["photo"], pv = measure(photo)
            r["render"], rv = measure(on)
            r["render_no_beard"], _ = measure(off)
            if r["photo"] and r["render"]:
                d = {k: round(r["render"]["regions"].get(k, 0) - v, 3) for k, v in r["photo"]["regions"].items()}
                r["region_error"] = d
                r["region_mae"] = round(float(np.mean(np.abs(list(d.values())))), 3)
            sk_p, _ = ae.skin_regions(photo)
            sk_r, _ = ae.skin_regions(on)
            if sk_p and sk_r:
                r["skin"] = ae.compare_regions(sk_p, sk_r)
            tiles = [crop_face(photo), crop_face(on), crop_face(off)]
            if pv is not None:
                tiles.append(crop_face(pv))
            if rv is not None:
                tiles.append(crop_face(rv))
            cv2.imwrite(str(out / f"{sid}_sheet.jpg"), np.hstack(tiles), [cv2.IMWRITE_JPEG_QUALITY, 90])
            res[sid] = r
            print(sid, json.dumps({k: r.get(k) for k in ("region_mae", "region_error")}),
                  "photo", json.dumps(r["photo"]), "render", json.dumps(r["render"]), flush=True)
            (out / "beard_check.json").write_text(json.dumps(res, indent=1, default=str))
    finally:
        ed.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
