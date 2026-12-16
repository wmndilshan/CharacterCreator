#!/usr/bin/env python3
"""GTX 950M A/B benchmark of the scene lighting features on a real character (Face5, long curly hair, SMPL body):
legacy (shadows off, legacy skin, legacy output) vs full (key-light shadow map, pre-integrated skin, exact sRGB),
interleaved A/B/A/B... so background load on the laptop hits both arms alike.

Scenes: face close-up at the Interactive and Still tiers, full body walking with garments, facial animation
(expression changes every 0.25 s, so the CPU rig re-evaluates and re-uploads). Each window reports mean FPS, 1 % low,
p99 frame time, the shadow pass GPU time (GL timestamps), VRAM and the CPU stage breakdown.

    python tests/bench_render_features.py [OUT] [--reps 3] [--window 6]
"""
import argparse, json, os, statistics, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import cc_testenv
from render_matrix import launch, VIEWS

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ARMS = {"legacy": {"shadows": False, "skin": "legacy", "output": "legacy"},
        "full": {"shadows": True, "skin": "preintegrated", "output": "srgb"}}


def set_arm(b, arm):
    c = ARMS[arm]
    b.call("cmd.apply", op="render.shadows", args={"enabled": c["shadows"]})
    b.call("cmd.apply", op="render.skin_model", args={"model": c["skin"]})
    b.call("cmd.apply", op="render.colour", args={"output": c["output"]})


def window(b, seconds, animate=None):
    b.call("studio.get_performance", reset=True)
    t0 = time.time()
    k = 0
    while time.time() - t0 < seconds:
        if animate:
            animate(k)
            k += 1
            time.sleep(0.25)
        else:
            time.sleep(0.5)
    perf = b.call("studio.get_performance")
    feats = b.call("cmd.apply", op="render.features", args={})
    return {"fps_mean": perf.get("fps_mean"), "fps_1pct_low": perf.get("fps_1pct_low"), "frame_ms_p99": perf.get("frame_ms_p99"),
            "frame_ms_p50": perf.get("frame_ms_p50"), "frames": perf.get("frames_sampled"), "draw_ms": perf.get("draw_ms"),
            "shadow_gpu_ms": feats["shadows"]["last_gpu_ms"] if feats["shadows"]["enabled"] else 0.0,
            "shadow_res": feats["shadows"]["resolution"], "vram_available_mib": perf.get("memory", {}).get("vram_available_mib"),
            "sim_ms": perf.get("sim_ms"), "ui_ms": perf.get("ui_ms"),
            "cpu_frame_ms_mean": (perf.get("cpu") or {}).get("frame_ms_mean"),
            "cpu_stages": {k: {"mean_ms": v.get("mean_ms"), "p99_ms": v.get("p99_ms"), "bytes_per_frame": v.get("bytes_per_frame")}
                           for k, v in ((perf.get("cpu") or {}).get("stages") or {}).items()}}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out", nargs="?", default=os.path.join(ROOT, "artifacts", "bench", "render_features"))
    ap.add_argument("--reps", type=int, default=3)
    ap.add_argument("--window", type=float, default=6.0)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    p, b = launch(cc_testenv.editor_bin(), None, "face5", a.out)
    res = {"gpu": None, "scenes": {}}
    try:
        b.call("session.open", client="bench_render_features", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=300000)
        res["gpu"] = b.call("studio.gpu")["gpu"]
        cat = b.call("cmd.catalog")
        motions = [m for m in cat.get("body", {}).get("motions", []) if "walk" in str(m).lower()]
        exprs = [e for e in cat.get("expressions", []) if str(e).lower() != "neutral"][:4] or ["Neutral"]
        T = b.call("cmd.camera", view="face")["camera"]["target"]

        def face_cam():
            y, pi, d, f, o = VIEWS["front"]
            b.call("cmd.camera", yaw=y, pitch=pi, dist=d, fov=f, target=[T[0] + o[0], T[1] + o[1], T[2] + o[2]])

        scenes = [
            ("face_interactive", "Interactive", face_cam, None, None),
            ("face_still_tier", "Still capture", face_cam, None, None),
            ("body_walk_garments", "Interactive", lambda: b.call("cmd.camera", view="full"), motions[0] if motions else None, None),
            ("facial_animation", "Interactive", face_cam, None,
             lambda k: b.call("cmd.apply", op="face.expression", args={"name": exprs[k % len(exprs)]})),
        ]
        for name, tier, cam, motion, anim in scenes:
            b.call("cmd.apply", op="render.quality", args={"name": tier})
            cam()
            if motion:
                b.call("cmd.apply", op="body.motion", args={"name": motion, "play": True})
            b.call("studio.wait_for_idle", timeout_ms=120000)
            runs = {"legacy": [], "full": []}
            for rep in range(a.reps):
                for arm in (("legacy", "full") if rep % 2 == 0 else ("full", "legacy")):
                    set_arm(b, arm)
                    time.sleep(1.0)
                    runs[arm].append(window(b, a.window, anim))
            if motion:
                b.call("cmd.apply", op="body.motion", args={"name": motion, "play": False})
            if anim:
                b.call("cmd.apply", op="face.expression", args={"name": "Neutral"})
            summ = {}
            for arm, rs in runs.items():
                summ[arm] = {k: statistics.median([r[k] for r in rs if r.get(k) is not None])
                             for k in ("fps_mean", "fps_1pct_low", "frame_ms_p99", "frame_ms_p50", "shadow_gpu_ms")
                             if any(r.get(k) is not None for r in rs)}
            res["scenes"][name] = {"tier": tier, "motion": motion, "runs": runs, "median": summ}
            print(name, json.dumps(summ))
        b.call("session.close")
    finally:
        json.dump(res, open(os.path.join(a.out, "bench.json"), "w"), indent=1)
        p.terminate(); p.wait(60)


if __name__ == "__main__":
    main()
