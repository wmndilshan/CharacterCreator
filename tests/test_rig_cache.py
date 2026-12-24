#!/usr/bin/env python3
"""Face rig identity/sculpt stage cache (AnatomyController::evaluate): the cached path must give the exact mesh of a
fresh evaluation.
  * per-frame channels (blink, jaw, expression) on a sculpted head reuse the cache; restoring them returns the
    identical mesh
  * a sculpt change invalidates the cache (the mesh follows), and reverting it returns the identical mesh
  * the same sequence with FB_NO_SCULPT_CACHE=1 (every evaluation recomputed) gives identical positions
-> artifacts/tests/rig_cache/report.json
"""
import json, os, shutil, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/rig_cache")
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:400]), flush=True)


def run(tag, env_off):
    out = os.path.join(OUT, tag)
    os.makedirs(out, exist_ok=True)
    if env_off:
        os.environ["FB_NO_SCULPT_CACHE"] = "1"
    else:
        os.environ.pop("FB_NO_SCULPT_CACHE", None)
    p, b = launch(out)
    b.s.settimeout(600)
    snaps = {}
    try:
        b.call("session.open", client="rig-cache-" + tag, lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        ap = lambda op, **a: b.call("cmd.apply", op=op, args=a, timeout_ms=120000)
        n = ap("face.mesh.info")["vertices"]
        ids = list(range(0, n, 3))   # every third vertex: all regions, 1/3 of the payload

        def snap(name):
            time.sleep(0.5)
            snaps[name] = [e["position_mm"] for e in ap("face.mesh.vertex", vertices=ids)["points"]]

        # startup settle: the first cache run after a rebuild once saw the head still changing after wait_for_idle
        # (both cache modes affected). Wait for two identical consecutive snapshots and record how long it took.
        t0, prev = time.time(), None
        while time.time() - t0 < 30:
            snap("_settle")
            if prev is not None and prev == snaps["_settle"]:
                break
            prev = snaps["_settle"]
        snaps["_settle_s"] = round(time.time() - t0, 2)
        snaps.pop("_settle", None)
        ap("face.morph", values={"jawWidthMm": 3.0, "mouthWidthMm": 2.0, "earSizePct": 10.0, "teeth.sizePct": 8.0,
                                 "nose.bridgeHeightMm": 1.5})
        ap("face.expression", name="Neutral", intensity=1.0)
        b.call("cmd.set_channel", values=[{"id": "face.blink", "value": 0.0}, {"id": "face.jaw", "value": 0.0}])
        snap("sculpted")
        b.call("cmd.set_channel", values=[{"id": "face.blink", "value": 1.0}, {"id": "face.jaw", "value": 12.0}])
        snap("blink_jaw")
        ap("face.expression", name="Warm Smile", intensity=0.8)
        snap("smile")
        ap("face.expression", name="Neutral", intensity=1.0)
        b.call("cmd.set_channel", values=[{"id": "face.blink", "value": 0.0}, {"id": "face.jaw", "value": 0.0}])
        snap("restored")
        ap("face.morph", values={"jawWidthMm": -4.0})
        snap("jaw_narrow")
        ap("face.morph", values={"jawWidthMm": 3.0})
        snap("jaw_reverted")
        b.call("session.close")
    finally:
        try:
            p.terminate(); p.wait(30)
        except Exception:
            pass
    json.dump({"ids": ids, "snaps": snaps}, open(os.path.join(out, "snaps.json"), "w"))
    return snaps


def maxdiff(a, b):
    return max(max(abs(x - y) for x, y in zip(u, v)) for u, v in zip(a, b))


def main():
    safe_paths.reset_output_dir(OUT, "test_rig_cache", default=True)
    os.makedirs(OUT, exist_ok=True)
    res = {}
    try:
        on = run("cache_on", False)
        check("blink + jaw move the evaluated mesh on a cached sculpt", maxdiff(on["sculpted"], on["blink_jaw"]) > 0.5,
              maxdiff(on["sculpted"], on["blink_jaw"]))
        check("restoring blink / jaw / expression returns the identical mesh", maxdiff(on["sculpted"], on["restored"]) == 0.0,
              maxdiff(on["sculpted"], on["restored"]))
        check("a sculpt change invalidates the cache (jaw width moves the mesh)", maxdiff(on["restored"], on["jaw_narrow"]) > 0.5,
              maxdiff(on["restored"], on["jaw_narrow"]))
        check("reverting the sculpt returns the identical mesh", maxdiff(on["sculpted"], on["jaw_reverted"]) == 0.0,
              maxdiff(on["sculpted"], on["jaw_reverted"]))
        off = run("cache_off", True)
        res["settle_s"] = {"on": on.pop("_settle_s"), "off": off.pop("_settle_s")}
        diffs = {k: maxdiff(on[k], off[k]) for k in on}
        res["cache_on_vs_off_max_mm"] = diffs
        check("cached and uncached evaluation give identical positions at every step", all(v == 0.0 for v in diffs.values()), diffs)
    except Exception as ex:
        check("test ran to completion", False, repr(ex))
        raise
    finally:
        res["checks"] = checks
        res["pass"] = all(c["pass"] for c in checks) and len(checks) > 0
        json.dump(res, open(os.path.join(OUT, "report.json"), "w"), indent=1, default=str)
        print("PASS" if res["pass"] else "FAIL", f"{sum(c['pass'] for c in checks)}/{len(checks)}")


if __name__ == "__main__":
    main()
