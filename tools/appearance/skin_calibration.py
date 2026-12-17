#!/usr/bin/env python3
"""Skin colour calibration in the native editor: one subject, the head shader's colour-pipeline stages
(render.debug_view) under both display mappings (render.colour tone_map), lighting presets, measured on the same
skin regions as the photo.

    skin_calibration.py <out_dir> S7 S1 ... [--lighting "Studio Key,Soft Portrait"] [--stages final|all|final,albedo,...]

Writes <out_dir>/calib.json and the captures. Region pixels come from landmarks detected once on the final render
and reused for every stage image (same camera), so unlit stage images need not be detectable faces.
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

STAGES = ["final", "albedo", "graded_albedo", "irradiance", "pre_tonemap", "specular"]


def calibrate(ed, sid, out, lights, stages):
    res = {"subject": sid, "runs": []}
    res["build"] = ed.build(sid)
    ed.apply("hair.set_bald", bald=True)
    ed.apply("face.beard", enabled=False)
    ed.apply("face.expression", name="Neutral", intensity=1.0)
    res["features"] = ed.call("cmd.apply", op="render.features", args={}, timeout_ms=60000)
    ed.camera(yaw=0.0, dist=0.55, fov=30.0)
    photo = cv2.imread(str(subject_dir(sid) / "front.png"))
    photo_reg, _ = ae.skin_regions(photo)
    res["photo"] = photo_reg
    for light in lights:
        if light:
            ed.apply("render.lighting", name=light)
        for tm in ("legacy", "calibrated"):
            ed.apply("render.colour", tone_map=tm)
            ed.apply("render.debug_view", stage="final")
            time.sleep(2.5)
            tag = f"{sid}_{(light or 'default').replace(' ', '')}_{tm}"
            img = cv2.imread(ed.capture(f"{tag}_final", out / f"{tag}_final.png"))
            P = ae.landmarks(img)
            lab_map = ae.parse_face(img, P) if P is not None else None
            run = {"lighting": light, "tone_map": tm, "stages": {}}
            for stg in stages:
                if stg != "final":
                    r = ed.apply("render.debug_view", stage=stg)
                    time.sleep(2.0)
                    im = cv2.imread(ed.capture(f"{tag}_{stg}", out / f"{tag}_{stg}.png"))
                    run["head_shader"] = r.get("head_shader", run.get("head_shader"))
                else:
                    im = img
                reg, _ = ae.skin_regions(im, P=P, lab_map=lab_map) if P is not None else (None, None)
                run["stages"][stg] = reg
            ed.apply("render.debug_view", stage="final")
            if photo_reg and run["stages"].get("final"):
                run["photo_vs_final"] = ae.compare_regions(photo_reg, run["stages"]["final"])
            if run["stages"].get("graded_albedo") and run["stages"].get("final"):
                run["albedo_vs_final"] = ae.compare_regions(run["stages"]["graded_albedo"], run["stages"]["final"])
            res["runs"].append(run)
            print(tag, "photo->final", json.dumps(run.get("photo_vs_final", {}).get("mean")), flush=True)
    ed.apply("render.colour", tone_map="calibrated")
    return res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("sids", nargs="+")
    ap.add_argument("--lighting", default="Studio Key,Soft Portrait,Golden Hour")
    ap.add_argument("--stages", default="final", help="comma list; 'all' = " + ",".join(STAGES))
    a = ap.parse_args()
    out = Path(a.out); out.mkdir(parents=True, exist_ok=True)
    stages = STAGES if a.stages == "all" else [x for x in a.stages.split(",") if x]
    lights = [x for x in a.lighting.split(",") if x] or [None]
    ed = Editor(out / "editor")
    allres = {}
    try:
        for sid in a.sids:
            allres[sid] = calibrate(ed, sid, out, lights, stages)
            (out / "calib.json").write_text(json.dumps(allres, indent=1))
    finally:
        (out / "calib.json").write_text(json.dumps(allres, indent=1))
        ed.close()


if __name__ == "__main__":
    main()
