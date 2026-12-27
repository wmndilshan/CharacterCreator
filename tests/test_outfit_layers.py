#!/usr/bin/env python3
"""A tee tucked into jeans under a shirt worn open, with shoes in their own colours, through the typed commands (the ones the
panels and the agent send). -> artifacts/tests/outfit_layers/report.json + captures

  A  the three garments fit together: small stretch, seams closed, nothing inside the body
  B  the front shows the tee between the shirt's edges, the jeans under it, and both plaid colours
  C  without tuckedIn the same tee and jeans push each other apart (what the option is for)
  D  shoe colours and sole height are applied, refused when wrong, and kept by save and load
"""
import json, os, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_client import BridgeError
from bridge_inventory import launch
import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/outfit_layers")
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:600]), flush=True)


def main():
    safe_paths.reset_output_dir(OUT, "test_outfit_layers", default=True)
    p, b = launch(OUT)
    b.s.settimeout(600)
    ap = lambda op, **a: b.call("cmd.apply", op=op, args=a, timeout_ms=120000)
    cmd = lambda *c: b.call("garment.command", commands=list(c))
    state = lambda: b.call("studio.get_state")["state"]["garments"]

    def fit():
        time.sleep(1.0)
        for _ in range(20):
            b.call("studio.wait_for_condition", pointer="/garments/state", op="eq", value="idle", timeout_ms=300000)
            s = state()
            if s["state"] == "idle" and not s["pending_auto_fit"]:
                break
            time.sleep(0.4)
        return b.call("garment.state")["report"]

    def shot(name):
        b.call("cmd.camera", view="full"); time.sleep(0.5); b.call("studio.wait_for_idle", timeout_ms=60000)
        a = np.array(Image.open(b.call("studio.capture_viewport", name=name)["file"]).convert("RGB"), np.float32)
        h, w = a.shape[:2]
        a[:int(0.09 * h)] = 0; a[:, :int(0.25 * w)] = 0; a[:, int(0.75 * w):] = 0      # the editor's own coloured buttons
        return a

    try:
        b.call("session.open", client="outfit-layers", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        ap("body.enable", on=True); ap("body.pose", name="Relaxed"); ap("cloth.dynamics", on=False)
        cmd({"op": "add_garment", "style": "jeans", "name": "T jeans", "layer": 1},
            {"op": "add_garment", "style": "setin_tee", "name": "T tee", "layer": 2,
             "parameters": {"chestEase": 0.05, "tuckedIn": True, "neckHalfWidth": 0.09, "frontNeckDepth": 0.10, "sleeveLength": 0.05}},
            {"op": "add_garment", "style": "blouse", "name": "T shirt", "layer": 3,
             "parameters": {"openFront": True, "closedPlacket": False, "collarHeight": 0.045, "elbowOvershoot": 0.22, "sleeveTaper": 0.3, "chestEase": 0.2, "waistEase": 0.28}})
        ids = {g["name"]: g["instanceId"] for g in b.call("garment.state")["outfit"]["garments"]}
        r = fit()
        m = {g["name"]: g["metrics"] for g in r["garments"]}
        check("A jeans, tucked tee and open shirt fit together", len(m) == 3 and all(q["stretch_p95"] < 0.20 and q["seam_gap_max_mm"] < 8 and q["body_max_depth_mm"] < 3 for q in m.values()), m)
        ap("fabric.set", garment="T tee", color=[0.0, 0.9, 0.0]); ap("fabric.set", garment="T jeans", color=[0.1, 0.2, 0.9])
        ap("fabric.set", garment="T shirt", print="plaid", color=[0.85, 0.05, 0.05], print_color=[0.05, 0.05, 0.05], values={"pattern_scale_cm": 7})
        a = shot("tucked")
        hue = lambda k: (a[..., k] > 1.5 * np.maximum(a[..., (k + 1) % 3], a[..., (k + 2) % 3])) & (a[..., k] > 45)
        green, blue, red = hue(1), hue(2), hue(0)
        rows = lambda q: np.percentile(np.nonzero(q)[0], (2, 98)) if q.sum() > 200 else (0, 0)
        gy, by = rows(green), rows(blue)
        check("B the tee shows in the opening, ends at the waistband, and the jeans begin there", green.sum() > 800 and blue.sum() > 3000 and abs(gy[1] - by[0]) < 0.06 * a.shape[0], {"tee": gy, "jeans": by, "px": [int(green.sum()), int(blue.sum())]})
        ys, xs = np.nonzero(red); inside = a[ys.min():ys.max(), xs.min():xs.max()].sum(-1) if red.sum() > 200 else np.zeros((1, 1))
        half = [int(red[:, :red.shape[1] // 2].sum()), int(red[:, red.shape[1] // 2:].sum())]
        check("B the open shirt sits on both shoulders", min(half) > 0.6 * max(half), half)
        check("B the tucked tee is displayed inside the jeans", {g["name"]: g["layer"] for g in r["garments"]}["T tee"] < 1, r["garments"][1])
        check("B plaid: red and dark checks", red.sum() > 1500 and (inside < 110).mean() > 0.05, {"red": int(red.sum()), "dark": float((inside < 110).mean())})
        # the shirt taken off, tee tucked or not
        cmd({"op": "set_garment_visibility", "instance": ids["T shirt"], "visible": False})
        tucked = {g["name"]: g["metrics"]["stretch_max"] for g in fit()["garments"]}
        cmd({"op": "set_garment_parameter", "instance": ids["T tee"], "parameter": "tuckedIn", "value": False},
            {"op": "set_garment_layer", "instance": ids["T tee"], "layer": 0})
        loose = {g["name"]: g["metrics"]["stretch_max"] for g in fit()["garments"]}
        check("C tucked jeans are not stretched by the tee below them", tucked["T jeans"] < loose["T jeans"], {"tucked": tucked, "under": loose})
        # shoes
        ap("footwear.set", kind="sneaker", sole_mm=38, colors={"upper": [0.9, 0.9, 0.9], "sole": [0.2, 0.7, 0.2]})
        s0 = ap("footwear.state")["wearables"]["footwear"]
        for bad in ({"colors": {"upper": [2, 0, 0]}}, {"colors": {"buckle": [0, 0, 0]}}, {"colors": [1, 1, 1]}):
            try:
                ap("footwear.set", kind="sneaker", **bad); refused = False
            except BridgeError as e:
                refused = "INVALID_PARAMS" in str(e)
            check(f"D refused: {json.dumps(bad)}", refused)
        shoe = shot("shoes")
        b.call("studio.save_project", dir=os.path.join(OUT, "bundle"))
        ap("footwear.set", clear=True)
        b.call("studio.load_project", dir=os.path.join(OUT, "bundle")); fit()
        s1 = ap("footwear.state")["wearables"]["footwear"]
        again = shot("shoes_loaded")
        lower = slice(int(0.78 * shoe.shape[0]), int(0.97 * shoe.shape[0]))
        greenish = lambda q: int(((q[lower, :, 1] > 1.4 * q[lower, :, 0]) & (q[lower, :, 1] > 1.4 * q[lower, :, 2]) & (q[lower, :, 1] > 40)).sum())
        check("D sole height applied", s0["active"] and s0["soleLiftMm"] > 30, s0)
        check("D shoes and their colours survive save and load", s1["active"] and s1["kind"] == "sneaker" and abs(s1["soleLiftMm"] - s0["soleLiftMm"]) < 0.5
              and greenish(shoe) > 40 and greenish(again) > 0.5 * greenish(shoe), {"before": s0, "after": s1, "green": [greenish(shoe), greenish(again)]})
        b.call("session.close")
    except Exception as ex:
        check("test ran to completion", False, repr(ex))
    finally:
        p.terminate()
        try: p.wait(20)
        except Exception: p.kill()
    json.dump({"checks": checks}, open(os.path.join(OUT, "report.json"), "w"), indent=1, default=str)
    bad = [c for c in checks if not c["pass"]]
    print(f"{len(checks) - len(bad)}/{len(checks)} passed")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
