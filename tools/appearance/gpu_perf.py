#!/usr/bin/env python3
"""Appearance GPU cost in the native editor (docs/windows/APPEARANCE_GPU_PERFORMANCE.md): one subject's portrait with
the photo beard and hair, frame time under each configuration, measured over the same camera after a settle period.

    gpu_perf.py <out_dir> [S7] [--seconds 8]

Configurations: everything on (calibrated display mapping, photo beard with the multiplicative under-hair pass, fitted
hair); legacy display mapping; beard off; hair off; beard + hair off. Frame times come from studio.get_performance
(reset before each window), so they include the whole frame the user sees.
"""
import argparse, json, sys, time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from editor_session import Editor  # noqa: E402


def window(ed, seconds):
    ed.call("studio.get_performance", reset=True)
    time.sleep(seconds)
    return ed.call("studio.get_performance")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("sid", nargs="?", default="S7")
    ap.add_argument("--seconds", type=float, default=8.0)
    a = ap.parse_args()
    out = Path(a.out); out.mkdir(parents=True, exist_ok=True)
    ed = Editor(out / "editor")
    res = {"subject": a.sid}
    try:
        res["build"] = ed.build(a.sid)
        ed.apply("face.expression", name="Neutral", intensity=1.0)
        ed.camera(yaw=0.0, dist=0.55, fov=30.0)
        time.sleep(3)
        st = ed.state()
        res["beard_hairs"] = st.get("beard", {}).get("hairs")
        res["hair_strands"] = st.get("hair", {}).get("strands")
        res["features"] = ed.call("cmd.apply", op="render.features", args={}, timeout_ms=60000)
        configs = [
            ("all_on_calibrated", []),
            ("legacy_tonemap", [("render.colour", {"tone_map": "legacy"})]),
            ("beard_off", [("render.colour", {"tone_map": "calibrated"}), ("face.beard", {"enabled": False})]),
            ("beard_and_hair_off", [("hair.set_bald", {"bald": True})]),
            ("hair_off_beard_on", [("face.beard", {"enabled": True})]),
        ]
        res["runs"] = {}
        for name, ops in configs:
            for op, args in ops:
                ed.apply(op, **args)
            time.sleep(3)
            res["runs"][name] = window(ed, a.seconds)
            print(name, json.dumps(res["runs"][name])[:400], flush=True)
        # beard rebuild cost: a density change rebuilds the strands from the coverage map
        ed.apply("hair.set_bald", bald=False)
        t0 = time.time()
        ed.apply("face.beard", values={"density": 1.3})
        ed.call("studio.wait_for_idle", timeout_ms=120000)
        res["beard_rebuild_wall_s"] = round(time.time() - t0, 2)
    finally:
        (out / "gpu_perf.json").write_text(json.dumps(res, indent=1, default=str))
        ed.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
