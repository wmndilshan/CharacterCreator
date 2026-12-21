#!/usr/bin/env python3
"""Phase 20 accessories: necklace / belt / shoes fitted to the posed body (accessory.fit: mm from the body surface) on Girl and
Face5, across poses, body presets and a walk frame; glasses / earrings visually from four views.
Necklace gate (the owner's screenshot showed a shoulder-wide floating loop): nothing beyond 25 mm, p95 <= 12 mm, half width
<= 80 mm. -> artifacts/tests/accessories/<subject>/report.json + captures
Usage: test_accessories.py [girl|face5]
"""
import json, re, os, shutil, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import cc_testenv
import safe_paths
from bridge_inventory import launch

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SUBJ = sys.argv[1] if len(sys.argv) > 1 else "girl"   # a subject name, never a path (checked in main)
OUT = os.path.join(ROOT, "artifacts/tests/accessories", SUBJ)
checks, res = [], {}


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:500]), flush=True)


def main():
    if not re.fullmatch(r"[A-Za-z0-9_-]+", SUBJ):
        raise SystemExit(f"invalid subject name {SUBJ!r}")
    safe_paths.reset_output_dir(OUT, "test_accessories", default=True)
    os.makedirs(OUT, exist_ok=True)
    extra = [] if SUBJ == "girl" else ["--obj", cc_testenv.asset("heads/face5_ohp_head.obj")]
    p, b = launch(OUT, extra)
    b.s.settimeout(600)
    ap = lambda op, **a: b.call("cmd.apply", op=op, args=a, timeout_ms=120000)
    try:
        b.call("session.open", client="p20-acc", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        cat = b.call("cmd.catalog")
        for a in ["necklace", "belt", "shoes", "glasses", "earrings"]:
            if a in cat["body"]["accessories"]:
                ap("accessory.wear", name=a, on=True)
        cases = [("relaxed", {"pose": "Relaxed"}), ("a_pose", {"pose": "A-Pose"})]
        for bp in cat["body"]["presets"][:4]:
            cases.append(("preset_" + bp.replace(" ", "_").lower(), {"pose": "Relaxed", "preset": bp}))
        cases.append(("walk", {"motion": cat["body"]["motions"][1] if len(cat["body"]["motions"]) > 1 else None}))
        fits = {}
        for name, c in cases:
            if c.get("preset"):
                ap("body.preset", name=c["preset"])
            if c.get("pose"):
                ap("body.pose", name=c["pose"])
            if c.get("motion"):
                ap("body.motion", name=c["motion"], play=True)
                time.sleep(1.3)
                ap("body.motion", name=c["motion"], play=False)
            time.sleep(0.6)
            fits[name] = {f["name"]: f for f in ap("accessory.fit")["accessories"]}
            for v, cam in [("front", {"view": "upper"}), ("34", {"view": "three_quarter"}), ("side", {"view": "upper", "yaw": 70.0}), ("back", {"view": "back"})]:
                if name in ("relaxed", "walk") or v == "front":
                    b.call("cmd.camera", **cam); time.sleep(0.5)
                    b.call("studio.capture_viewport", name=f"{name}_{v}")
        b.call("cmd.camera", view="face"); time.sleep(0.5)
        b.call("studio.capture_viewport", name="glasses_earrings_front")
        b.call("cmd.camera", view="face", yaw=-70.0); time.sleep(0.5)
        b.call("studio.capture_viewport", name="glasses_earrings_side")
        res["fits"] = fits
        nk = {k: v.get("necklace") for k, v in fits.items()}
        check("necklace sits on the neck/upper chest in every case (no vertex > 25 mm off, p95 <= 12 mm)",
              all(f and f["floating_frac_gt25mm"] == 0 and f["p95_mm"] <= 12.0 for f in nk.values()),
              {k: (round(f["p95_mm"], 1), round(f["max_mm"], 1), f["floating_frac_gt25mm"]) for k, f in nk.items() if f})
        check("necklace is neck-wide, not shoulder-wide (half width <= 80 mm)", all(f and f["half_width_mm"] <= 80.0 for f in nk.values()),
              {k: round(f["half_width_mm"], 1) for k, f in nk.items() if f})
        for acc, lim in [("belt", 25.0), ("shoes", 25.0)]:
            fa = {k: v.get(acc) for k, v in fits.items() if v.get(acc)}
            if fa:
                check(f"{acc} follows the body (p95 <= {lim:.0f} mm in every pose / shape)", all(f["p95_mm"] <= lim for f in fa.values()),
                      {k: round(f["p95_mm"], 1) for k, f in fa.items()})
        b.call("session.close")
    except Exception as ex:
        check("test ran to completion", False, repr(ex))
        raise
    finally:
        res["checks"] = checks
        res["pass"] = all(c["pass"] for c in checks) and len(checks) > 0
        json.dump(res, open(os.path.join(OUT, "report.json"), "w"), indent=1, default=str)
        print("PASS" if res["pass"] else "FAIL", f"{sum(c['pass'] for c in checks)}/{len(checks)}")
        try:
            p.terminate(); p.wait(30)
        except Exception:
            pass


if __name__ == "__main__":
    main()
