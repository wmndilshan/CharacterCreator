#!/usr/bin/env python3
"""A photo-reconstructed head in the real editor: build -> expressions / visemes deform it -> save -> reload in a new
process (same geometry) -> GLB export validates.

usage: test_recon_integration.py <subject_dir> <gender> <out_dir>
  subject_dir holds front.png, side_a.png, side_b.png (local photos; nothing is copied into the repository)

The GLB is exported in mode 0 (garments / accessories, no FLAME geometry). The head itself is FLAME-derived and is only
exportable in the licence-gated research mode, which needs the user's explicit acknowledgement; this test does not
give it.
"""
import json, math, os, shutil, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import safe_paths
from bridge_inventory import launch

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sdir = gender = OUT = None   # set by main() from the command line; importing this module does nothing
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f"  {json.dumps(detail, default=str)[:300]}"), flush=True)


def dist(a, b):
    return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b)))


def main(argv=None):
    global sdir, gender, OUT
    argv = sys.argv if argv is None else argv
    if len(argv) < 4:
        print(__doc__, file=sys.stderr)
        return 2
    sdir, gender = os.path.abspath(argv[1]), argv[2]
    OUT = str(safe_paths.reset_output_dir(argv[3], "test_recon_integration"))   # new or this driver's own
    p, b = launch(OUT)
    b.s.settimeout(1800)
    res = {}
    try:
        b.call("studio.wait_for_idle", timeout_ms=180000)
        r = b.call("photo.build", front=os.path.join(sdir, "front.png"), left=os.path.join(sdir, "side_a.png"),
                   right=os.path.join(sdir, "side_b.png"), gender=gender)
        t0 = time.time()
        time.sleep(5)
        while time.time() - t0 < 900:
            st = b.call("photo.status")
            if not st["busy"] and st["completed"]:
                break
            time.sleep(5)
        res["build_s"] = time.time() - t0
        check("photo build ok (with side views)", st["ok"], st)
        meta = json.load(open(st["meta"], encoding="utf-8"))
        mv = meta.get("multiview") or {}
        check("side views used by the fit", len(mv.get("views", [])) >= 1, mv)
        b.call("session.open", client="recon-integration", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        ap = lambda op, **a: b.call("cmd.apply", op=op, args=a, timeout_ms=120000)
        info = ap("face.mesh.info")
        res["mesh"] = info
        nv = int(info["vertices"])
        probe = list(range(0, nv, max(1, nv // 300)))      # a spread of vertices (region names differ per head)
        neutral = {e["id"]: e["position_mm"] for e in ap("face.mesh.vertex", vertices=probe)["points"]}

        # expression / viseme deform the reconstructed head (FACS rig carried over)
        ap("face.expression", name="Warm Smile", intensity=1.0)
        time.sleep(1.0)
        smile = {e["id"]: e["position_mm"] for e in ap("face.mesh.vertex", vertices=probe)["points"]}
        moved = max(dist(neutral[k], smile[k]) for k in neutral)
        check("expression deforms the reconstructed head", moved > 0.5, {"max_move_mm": moved})
        ap("face.expression", name="Neutral")
        ap("face.viseme", index=1, weight=1.0)
        time.sleep(1.0)
        vis = {e["id"]: e["position_mm"] for e in ap("face.mesh.vertex", vertices=probe)["points"]}
        check("viseme deforms the reconstructed head", max(dist(neutral[k], vis[k]) for k in neutral) > 0.5)
        ap("face.viseme", index=1, weight=0.0)
        ap("face.expression", name="Neutral")
        time.sleep(1.0)
        back = {e["id"]: e["position_mm"] for e in ap("face.mesh.vertex", vertices=probe)["points"]}
        check("neutral restores the reconstructed geometry", max(dist(neutral[k], back[k]) for k in neutral) <= 0.05)

        # GLB (mode 0) and the independent validator
        g = b.call("cmd.export_glb", mode=0, timeout_ms=180000)
        v = subprocess.run([sys.executable, os.path.join(ROOT, "pipeline/validate_glb.py"), g["file"]], capture_output=True, text=True)
        check("GLB export validates", v.returncode == 0, (v.stdout + v.stderr)[-400:])

        # save -> reload in a new process
        proj = os.path.join(OUT, "project")
        b.call("studio.save_project", dir=proj, timeout_ms=120000)
        b.call("session.close")
        p.terminate(); p.wait(30)
        os.makedirs(safe_paths.validate_output_dir(OUT + "_reload"), exist_ok=True)
        p, b = launch(OUT + "_reload")
        b.s.settimeout(600)
        b.call("session.open", client="recon-integration-reload", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        b.call("studio.load_project", dir=proj, timeout_ms=120000)
        time.sleep(2.0)
        ap = lambda op, **a: b.call("cmd.apply", op=op, args=a, timeout_ms=120000)
        for _ in range(30):     # the project's head is adopted asynchronously after load
            info2 = ap("face.mesh.info")
            if info2.get("vertices") == info.get("vertices"):
                break
            time.sleep(1.0)
        res["reload_mesh"] = {k: info2.get(k) for k in ("vertices", "head")}
        res["saved_mesh"] = {k: info.get(k) for k in ("vertices", "head")}
        pos2 = {e["id"]: e["position_mm"] for e in ap("face.mesh.vertex", vertices=probe)["points"]}
        drift = max(dist(neutral[k], pos2[k]) for k in neutral)
        check("reconstructed head survives save -> reload in a new process (<= 0.01 mm)",
              drift <= 0.01 and info2.get("vertices") == info.get("vertices"), {"max_drift_mm": drift, "v": [info.get("vertices"), info2.get("vertices")]})
        b.call("session.close")
    except Exception as ex:
        check("test ran to completion", False, repr(ex))
    finally:
        res["checks"] = checks
        json.dump(res, open(os.path.join(OUT, "report.json"), "w"), indent=1, default=str)
        try:
            p.terminate(); p.wait(30)
        except Exception:
            pass
    print(f"{sum(c['pass'] for c in checks)}/{len(checks)} checks passed")
    return 0 if checks and all(c["pass"] for c in checks) else 1


if __name__ == "__main__":
    sys.exit(main())
