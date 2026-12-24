#!/usr/bin/env python3
"""Hair / scene frame benchmark on the real editor (not part of run_all: it measures, it does not assert).

Ten scenes, each measured over several windows of studio.get_performance after a settle period:
FPS mean / 1 % low / p99 / max, frames over 50 ms, hair strands kept / drawn, index budget, cloth state, process RSS
and VRAM in use. The GPU is whatever the editor's GL context reports (written to the report).

usage: python tests/bench_hair_scenes.py [--windows N] [--seconds S] [--only name,name]
-> artifacts/bench/hair_scenes/report.json and report.md
"""
import argparse, json, os, shutil, statistics as stt, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/bench/hair_scenes")

# name, description, setup steps (op, args) applied in order on top of the previous scene's state is avoided: each
# scene starts from the procedural style builder (groom.exit) or a fresh groom.begin
SCENES = [
    ("proc_long_curly", "procedural long_curly, Interactive tier", [("style", "long_curly"), ("tier", "Interactive")]),
    ("proc_bob_bangs", "procedural bob_bangs, Interactive tier", [("style", "bob_bangs"), ("tier", "Interactive")]),
    ("proc_wavy_shoulder", "procedural wavy_shoulder, Interactive tier", [("style", "wavy_shoulder"), ("tier", "Interactive")]),
    ("proc_long_straight_layered", "procedural long_straight_layered, Interactive tier",
     [("style", "long_straight_layered"), ("tier", "Interactive")]),
    ("groom_long_curly_interactive", "manual guide groom from long_curly (5M points), Interactive tier",
     [("groom", "long_curly"), ("tier", "Interactive")]),
    ("groom_long_curly_balanced", "manual guide groom from long_curly, Balanced tier", [("groom", "long_curly"), ("tier", "Balanced")]),
    ("groom_long_curly_high", "manual guide groom from long_curly, High preview tier (every strand)",
     [("groom", "long_curly"), ("tier", "High preview")]),
    ("groom_long_curly_cloth_awake", "manual long_curly, Interactive, body cloth kept simulating (rest sleep off)",
     [("groom", "long_curly"), ("tier", "Interactive"), ("cloth", {"rest_sleep": False})]),
    ("groom_long_curly_wind", "manual long_curly, Interactive, hair physics with 3 m/s wind",
     [("groom", "long_curly"), ("tier", "Interactive"), ("wind", 3.0)]),
    ("groom_long_curly_closeup", "manual long_curly, Interactive, hairline close-up",
     [("groom", "long_curly"), ("tier", "Interactive"), ("camera", {"view": "face", "yaw": -15.0, "dist": 0.32})]),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--windows", type=int, default=3)
    ap.add_argument("--seconds", type=float, default=8.0)
    ap.add_argument("--only", default="")
    args = ap.parse_args()
    only = set(x for x in args.only.split(",") if x)
    safe_paths.reset_output_dir(OUT, "bench_hair_scenes", default=True)
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    b.s.settimeout(900)
    g = lambda op, **a: b.call("cmd.apply", op=op, args=a)

    def idle(timeout=600):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if not b.call("studio.get_state")["state"]["hair"]["busy"]:
                return
            time.sleep(0.25)

    rows = []
    try:
        b.call("session.open", client="bench", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        gpu = b.call("studio.hello").get("gpu", {})
        b.call("studio.click_control", selector={"label": "Character", "panel": "FBWorkspaces"})
        for name, desc, steps in SCENES:
            if only and name not in only:
                continue
            # reset: procedural builder, no wind, cloth defaults, default camera
            try:
                g("groom.exit")
            except Exception:
                pass
            idle()
            g("hair.wind", on=False, speed=0.0)
            g("body.cloth.config", rest_sleep=True, fixed_step=True)
            b.call("cmd.camera", view="face", yaw=-35.0)
            t_setup = time.time()
            for kind, val in steps:
                if kind == "style":
                    g("hair.style", style=val); idle()
                elif kind == "groom":
                    g("groom.begin", **{"from": "style", "style": val, "reset": True}); idle()
                elif kind == "tier":
                    g("render.quality", name=val)
                elif kind == "cloth":
                    g("body.cloth.config", **val)
                elif kind == "wind":
                    g("hair.wind", on=True, speed=val)
                elif kind == "camera":
                    b.call("cmd.camera", **val)
            setup_s = time.time() - t_setup
            time.sleep(6.0)   # settle: adaptive budget, cloth rest
            b.call("studio.capture_viewport", name=name)
            wins = []
            for _ in range(args.windows):
                b.call("studio.get_performance", reset=True)
                time.sleep(args.seconds)
                pf = b.call("studio.get_performance")
                wins.append(pf)
            hair = wins[-1].get("hair") or {}
            mem = wins[-1].get("memory") or {}
            cloth = wins[-1].get("cloth") or {}
            row = {
                "scene": name, "description": desc, "setup_s": round(setup_s, 1),
                "fps_mean": round(stt.mean(w["fps_mean"] for w in wins), 1),
                "fps_1pct_low": round(min(w["fps_1pct_low_mean"] for w in wins), 1),
                "frame_ms_p99": round(max(w["frame_ms_p99"] for w in wins), 1),
                "frame_ms_max": round(max(w["frame_ms_max"] for w in wins), 1),
                "frames_over_50ms": sum(sum(1 for f in w["cpu"]["slowest"] if f["frame_ms"] > 50) for w in wins),
                "strands_kept": hair.get("strands"), "drawn_strands": hair.get("drawn_strands"), "drawn_indices": hair.get("drawn_indices"),
                "index_budget": hair.get("index_budget"), "lod_fraction": hair.get("lod_fraction"), "quality": hair.get("quality"),
                "manual": hair.get("manual"), "rss_mib": round(mem.get("rss_mib", 0)),
                "vram_used_mib": round(mem.get("vram_total_mib", 0) - mem.get("vram_available_mib", 0)) if mem.get("vram_total_mib") else None,
                "cloth_asleep": cloth.get("asleep"), "cloth_ms": round(wins[-1]["cpu"]["stages"].get("body.cloth", {}).get("mean_ms", 0), 2),
            }
            rows.append(row)
            print(json.dumps(row), flush=True)
    finally:
        try:
            b.call("session.close")
        except Exception:
            pass
        p.terminate()
    rep = {"gpu": gpu if 'gpu' in dir() else None, "windows": args.windows, "seconds": args.seconds, "scenes": rows}
    with open(os.path.join(OUT, "report.json"), "w") as f:
        json.dump(rep, f, indent=2, default=str)
    cols = ["scene", "fps_mean", "fps_1pct_low", "frame_ms_p99", "frame_ms_max", "frames_over_50ms", "strands_kept", "drawn_strands",
            "rss_mib", "vram_used_mib", "cloth_asleep", "cloth_ms"]
    with open(os.path.join(OUT, "report.md"), "w") as f:
        f.write("| " + " | ".join(cols) + " |\n|" + "---|" * len(cols) + "\n")
        for r in rows:
            f.write("| " + " | ".join(str(r.get(c)) for c in cols) + " |\n")
    print(f"{len(rows)} scenes -> {OUT}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
