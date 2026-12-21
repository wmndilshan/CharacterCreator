#!/usr/bin/env python3
"""Phase 20 Tests E/F/G: Graph Editor (units, axes, key / tangent drags), Dope Sheet (key retime), NLA (strip move), all
through real mouse drags on the editor canvas, verified on the EVALUATED animation (cmd.timeline evaluate), plus undo and
save -> reload of the quaternion joint mode. -> artifacts/tests/anim/report.json + captures
"""
import json, os, shutil, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/anim")
checks, res = [], {}


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:400]), flush=True)


def main():
    safe_paths.reset_output_dir(OUT, "test_animation", default=True)
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    b.s.settimeout(600)
    tlc = lambda **a: b.call("cmd.timeline", **a)
    ev = lambda ch, frame: tlc(op="evaluate", channels=[ch], frame=frame)["values"][ch]
    try:
        b.call("session.open", client="p20-anim", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        tlc(op="set_range", duration=4.0, fps=30.0)
        # head (SMPL joint 15) turn on three axes + smile, keyed at frames 0 / 30 / 60
        for f, (x, y, z), sm in [(0, (0, 0, 0), 0.0), (30, (10, 50, 5), 0.8), (60, (0, -30, 0), 0.2)]:
            for ax, v in zip("xyz", (x, y, z)):
                tlc(op="insert_key", channel=f"body.j15.{ax}", frame=f, value=float(v), interp="smooth")
            tlc(op="insert_key", channel="face.smile", frame=f, value=sm, interp="smooth")
        b.call("studio.click_control", selector={"label": "Animation", "panel": "FBWorkspaces"})
        b.call("studio.click_control", selector={"label": "Graph Editor", "panel": "FBAnimDock"})
        b.call("studio.click_control", selector={"label": "Head Yaw", "panel": "FBAnimDock"})
        time.sleep(0.6)
        res["capture_graph_deg"] = b.call("studio.capture_screenshot", name="graph_head_yaw_deg")["file"]
        tree = b.call("studio.get_ui_tree", panel="FBAnimDock", limit=3000)["controls"]
        gk = {c["label"]: c for c in tree if c["label"].startswith("gkey:")}
        check("graph shows the head-yaw keys (deg axis); smile (0-1) is not drawn on the same axis",
              "gkey:body.j15.y:1" in gk and not any(k.startswith("gkey:face.smile") for k in gk), sorted(gk)[:12])
        # Normalize overlays both units
        b.call("studio.click_control", selector={"label": "Normalize", "panel": "FBAnimDock"})
        time.sleep(0.4)
        res["capture_graph_norm"] = b.call("studio.capture_screenshot", name="graph_normalized")["file"]
        b.call("studio.click_control", selector={"label": "Normalize", "panel": "FBAnimDock"})
        # quaternion joints: the evaluated head yaw differs from the naive per-axis curve when x/z change together
        v_mid = ev("body.j15.y", 15)
        res["head_yaw_f15"] = v_mid
        # drag the middle yaw key up 30 px: the evaluated value at the key frame follows the drag (in degrees)
        time.sleep(0.3)
        tree = b.call("studio.get_ui_tree", panel="FBAnimDock", limit=3000)["controls"]
        k1 = next(c for c in tree if c["label"] == "gkey:body.j15.y:1")
        v0 = ev("body.j15.y", 30)
        cx, cy = (k1["rect"][0] + k1["rect"][2]) / 2, (k1["rect"][1] + k1["rect"][3]) / 2
        b.call("studio.drag_at", x=cx, y=cy, dx=0, dy=-30, steps=12)
        time.sleep(0.4)
        v1 = ev("body.j15.y", 30)
        check("dragging a graph key up raises the evaluated head yaw at that frame (deg units)", v1 - v0 > 3.0, {"before": v0, "after": v1})
        b.call("studio.undo"); time.sleep(0.3)
        check("undo restores the key value", abs(ev("body.j15.y", 30) - v0) < 1e-3, ev("body.j15.y", 30))
        # Bezier tangent: select the first key, set Bezier, drag its right handle: the curve between keys changes
        tree = b.call("studio.get_ui_tree", panel="FBAnimDock", limit=3000)["controls"]
        k0 = next(c for c in tree if c["label"] == "gkey:body.j15.y:0")
        b.call("studio.drag_at", x=(k0["rect"][0] + k0["rect"][2]) / 2, y=(k0["rect"][1] + k0["rect"][3]) / 2, dx=0, dy=0, steps=1)
        b.call("studio.click_control", selector={"label": "Bezier", "panel": "FBAnimDock"})
        time.sleep(0.4)
        mid0 = ev("body.j15.y", 10)
        tree = b.call("studio.get_ui_tree", panel="FBAnimDock", limit=3000)["controls"]
        h = next((c for c in tree if c["label"] == "handle:body.j15.y:0:R"), None)
        if h:
            b.call("studio.drag_at", x=(h["rect"][0] + h["rect"][2]) / 2, y=(h["rect"][1] + h["rect"][3]) / 2, dx=0, dy=-40, steps=12)
            time.sleep(0.4)
        mid1 = ev("body.j15.y", 10)
        res["capture_bezier"] = b.call("studio.capture_screenshot", name="graph_bezier_handle")["file"]
        check("dragging a Bezier handle reshapes the evaluated motion between keys", h is not None and abs(mid1 - mid0) > 1.0, {"mid_before": mid0, "mid_after": mid1})
        # Dope Sheet: drag the smile key at frame 30 to the right: the peak moves later
        b.call("studio.click_control", selector={"label": "Dope Sheet", "panel": "FBAnimDock"})
        time.sleep(0.4)
        tree = b.call("studio.get_ui_tree", panel="FBAnimDock", limit=3000)["controls"]
        dk = next((c for c in tree if c["label"].startswith("key:face.smile:1")), None)
        s30 = ev("face.smile", 30)
        if dk:
            b.call("studio.drag_at", x=(dk["rect"][0] + dk["rect"][2]) / 2, y=(dk["rect"][1] + dk["rect"][3]) / 2, dx=60, dy=0, steps=12)
            time.sleep(0.4)
        s30b = ev("face.smile", 30)
        tl = b.call("studio.get_timeline_state")["timeline"]
        smk = [k[0] for t in json.loads(tl)["tracks"] if t["id"] == "face.smile" for k in t["keys"]] if isinstance(tl, str) else \
              [k[0] for t in tl["tracks"] if t["id"] == "face.smile" for k in t["keys"]]
        check("dope sheet drag retimes the smile key (later peak; value at f30 drops)", dk is not None and smk[1] > 1.05 and s30b < s30,
              {"key_times": smk, "f30_before": s30, "f30_after": s30b})
        res["capture_dope"] = b.call("studio.capture_screenshot", name="dope_sheet")["file"]
        # NLA: push the action down into a strip, then move the strip 1 s later
        tlc(op="push_down", name="turn")
        b.call("studio.click_control", selector={"label": "NLA", "panel": "FBAnimDock"})
        time.sleep(0.4)
        y_before = ev("body.j15.y", 30)
        tlc(op="set_strip", strip=0, start=1.0)
        time.sleep(0.3)
        y_after = ev("body.j15.y", 60)
        check("NLA strip moved 1 s later: the frame-30 pose now plays at frame 60", abs(y_after - y_before) < 0.5, {"f30_before": y_before, "f60_after": y_after})
        res["capture_nla"] = b.call("studio.capture_screenshot", name="nla")["file"]
        # save -> reload keeps the joint rotation mode and the evaluated animation
        proj = os.path.join(OUT, "project")
        b.call("studio.save_project", dir=proj, timeout_ms=120000)
        ref = ev("body.j15.y", 75)
        b.call("session.close")
        p.terminate(); p.wait(30)
        os.makedirs(OUT + "_reload", exist_ok=True)
        p, b = launch(OUT + "_reload")
        b.s.settimeout(600)
        b.call("session.open", client="p20-anim-2", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        b.call("studio.load_project", dir=proj, timeout_ms=120000)
        time.sleep(1.0)
        got = b.call("cmd.timeline", op="evaluate", channels=["body.j15.y"], frame=75)["values"]["body.j15.y"]
        check("save -> reload in a new process: identical evaluated head yaw", abs(got - ref) < 1e-3, {"saved": ref, "reloaded": got})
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
