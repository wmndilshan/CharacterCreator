#!/usr/bin/env python3
"""Clothes in motion: during a fast dance the simulated clothes stay on the body.
The same dance is played with the cloth only dragged by the body (carry 0) and riding along with it (carry 1, the default):
  * tee and jeans stay within reach of the place the body carries them to, and do not go through the skin
  * the cloth still swings: it is not simply glued to the body
  * a skirt still hangs free
-> artifacts/tests/cloth_motion/report.json + captures
"""
import json, os, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/cloth_motion")
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + "  " + json.dumps(detail, default=str)[:400], flush=True)


def main():
    safe_paths.reset_output_dir(OUT, "test_cloth_motion", default=True)
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    b.s.settimeout(300)
    try:
        b.call("session.open", client="cloth-motion-test", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=120000)
        ap = lambda op, **a: b.call("cmd.apply", op=op, args=a)

        def dance(name, seconds=5.0, **cfg):
            ap("body.cloth.config", **cfg)
            b.call("cmd.timeline", op="clear")
            b.call("cmd.timeline", op="add_motion", name="Mandiya Dance")
            b.call("cmd.timeline", op="play")
            time.sleep(1.0)
            rows, t0 = [], time.time()
            while time.time() - t0 < seconds:
                rows.append(ap("body.cloth.stats"))
            b.call("studio.capture_viewport", name=name)
            m = lambda k: sum(r[k] for r in rows) / len(rows)
            # a seam under a raised arm joins cloth of the sleeve and of the trunk, whose places are then far apart: it may lie
            # anywhere between them, every other point stays within 14 cm
            strays = [dict(g["away"], name=g["name"]) for r in rows for g in r["garments"]
                      if g.get("away") and g["away"]["max_mm"] > max(140.0, g["away"]["seam_pulled_apart_mm"])]
            return {"strays": strays[:5], "p99_mm": round(max(g["away"]["p99_mm"] for r in rows for g in r["garments"] if g.get("away")), 1), "samples": len(rows), "mean_dev_mm": round(m("mean_dev_mm"), 1), "max_dev_mm": round(max(r["max_dev_mm"] for r in rows), 1),
                    "pen_frac": round(m("body_pen_frac"), 5), "step_ms": round(m("step_ms"), 1)}

        ap("body.cloth.action", action="outfit_preset", preset=2)   # tee and jeans
        drag = dance("dragged", carry=0.0)
        ride = dance("carried", carry=1.0)
        check("tee and jeans stay within 14 cm of their place", not ride["strays"], {"dragged": drag, "carried": ride})
        check("the cloth that is only dragged does stray (the check can fail)", bool(drag["strays"]), drag["strays"][:2])
        check("on average at least three times closer than when only dragged", ride["mean_dev_mm"] * 3 < drag["mean_dev_mm"], {"dragged": drag, "carried": ride})
        check("no more cloth goes under the skin than before", ride["pen_frac"] <= max(drag["pen_frac"], 0.002), {"dragged": drag, "carried": ride})
        check("the cloth still moves against the body", ride["mean_dev_mm"] > 2.0, ride)
        ap("body.cloth.action", action="outfit_preset", preset=1)   # blouse and skirt
        skirt = dance("skirt", carry=1.0)
        check("a skirt hangs further from its place than the jeans did", skirt["max_dev_mm"] > ride["max_dev_mm"], {"skirt": skirt})
        check("a skirt does not go through the legs", skirt["pen_frac"] < 0.01, skirt)
        # clothes cut and fitted by clo3d move the same way
        b.call("garment.command", commands=[{"op": "create_fabric", "name": "Denim", "physicalPreset": "denim", "color": [0.08, 0.11, 0.2]},
                                            {"op": "create_fabric", "name": "Cotton", "physicalPreset": "woven_blouse", "color": [0.35, 0.45, 0.6]}])
        fab = {f["name"]: f["id"] for f in b.call("garment.state")["outfit"]["fabrics"]}
        b.call("garment.command", commands=[{"op": "add_garment", "style": "jeans", "fabric": fab["Denim"], "layer": 0},
                                            {"op": "add_garment", "style": "setin_tee", "fabric": fab["Cotton"], "layer": 1}])
        for _ in range(3):
            time.sleep(1.0)
            b.call("studio.wait_for_condition", pointer="/garments/state", op="eq", value="idle", timeout_ms=200000)
        made = dance("clo3d", carry=1.0)
        worn = [g["name"] for g in ap("body.cloth.stats")["garments"] if g["visible"] and g["from_engine"]]
        check("clo3d jeans and tee stay on in the dance", len(worn) == 2 and not made["strays"] and made["pen_frac"] < 0.002, {"worn": worn, "clo3d": made})
        errs = b.call("studio.get_errors")["errors"]
        check("no editor errors", not errs, errs)
    finally:
        json.dump({"pass": all(c["pass"] for c in checks), "checks": checks}, open(os.path.join(OUT, "report.json"), "w"), indent=1, default=str)
        p.terminate()
    ok = sum(c["pass"] for c in checks)
    print("PASS" if ok == len(checks) else "FAIL", f"{ok}/{len(checks)}")
    return 0 if ok == len(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
