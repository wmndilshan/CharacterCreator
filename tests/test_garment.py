#!/usr/bin/env python3
"""Phase 19 garment engine E2E in the real editor (clo3d integrated in-process), through the Garment Studio UI where a
human would click, and through the typed garment.* bridge commands where the AI agent works:

  A  Wardrobe workspace shows the Garment Studio (no predefined checkbox list)
  B  UI: choose "Blouse" in the Garment type combo, click Add garment -> auto preview refit -> garment displayed
  C  UI: drag a style-parameter slider -> design command -> refit; the displayed blouse changes
  D  bridge: fabric library + jeans; render-only colour edit applies without a refit
  E  UI: add a free-form pattern skirt (template), drag a hem vertex on the 2D pattern canvas -> pattern changed
  F  UI: Fit (final) -> clo3d accurate settings; fit report
  G  undo / redo of garment edits
  H  frame pacing while a fit runs on the worker
  I  project save -> load in the same editor: garment document round trip + refit
-> artifacts/gui19/garment/report.json
"""
import json, os, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch
from bridge_client import BridgeError
import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/gui19/garment")
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f"  {json.dumps(detail, default=str)[:400]}"), flush=True)


def img(f):
    return np.asarray(Image.open(f).convert("RGB"), dtype=np.float32)


def main():
    import shutil
    safe_paths.reset_output_dir(OUT, "test_garment", default=True)
    os.environ["FB_ALLOW_PTRACE"] = "1"   # lets gdb inspect the editor if a call stalls
    p, b = launch(OUT)
    b.s.settimeout(1500)   # final fits of a 3-garment outfit take minutes (the bridge wait itself is bounded by timeout_ms)
    res = {}
    try:
        b.call("session.open", client="garment-test", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=120000)

        def gstate():
            return b.call("studio.get_state")["state"]["garments"]

        def wait_fit(timeout_ms=900000):
            t0 = time.time()
            time.sleep(0.8)   # auto refit debounce
            b.call("studio.wait_for_condition", pointer="/garments/state", op="eq", value="idle", timeout_ms=timeout_ms)
            # a debounced auto fit may start right after: wait until nothing is pending
            for _ in range(20):
                s = gstate()
                if s["state"] == "idle" and not s["pending_auto_fit"]:
                    break
                time.sleep(0.5)
                b.call("studio.wait_for_condition", pointer="/garments/state", op="eq", value="idle", timeout_ms=timeout_ms)
            return time.time() - t0

        def shot(name, view="full"):
            b.call("cmd.camera", view=view); time.sleep(0.4)
            return b.call("studio.capture_viewport", name=name)["file"]

        H = b.call("studio.hello")["framebuffer"][1]

        def visible(label, role=None):
            """wheel-scroll the inspector (as a user would) until the control is fully on screen"""
            sel = {"label": label, "panel": "FBModifyDock"}
            if role: sel["role"] = role
            c = None
            for k in range(40):
                try:
                    c = b.call("studio.find_control", selector=sel)["control"]
                except BridgeError as e:
                    if "CONTROL_NOT_FOUND" not in str(e) and "NOT_VISIBLE" not in str(e):
                        raise
                    # laid out outside the inspector viewport (the layout moved): sweep up first, then down
                    b.call("studio.scroll", x=1150, y=H / 2, notches=(4 if k < 10 else -4))
                    continue
                x0, y0, x1, y1 = c["rect"]
                # the inspector's scroll area ends above its footer (Save / Reset) and any bottom dock, so test
                # against the scroll child's own rectangle, not the window height
                bottom = H - 40
                try:
                    sc = [t for t in b.call("studio.get_ui_tree", panel="FBModifyDock", limit=400)["controls"] if "##FBInspScroll" in t["label"]]
                    if sc:
                        bottom = sc[0]["rect"][3] - 12
                except BridgeError:
                    pass
                if not c["clipped"] and y1 < bottom and y0 > 60:
                    # the wheel scroll eases over several frames: only hand back a rectangle that has stopped moving,
                    # or the click lands on whatever slides under the old position
                    time.sleep(0.25)
                    try:
                        c2 = b.call("studio.find_control", selector=sel)["control"]
                    except BridgeError:
                        continue
                    if c2["rect"] == c["rect"]:
                        return c2
                    continue
                b.call("studio.scroll", x=(x0 + x1) / 2, y=H / 2, notches=(-3 if y1 >= H - 40 or c["clipped"] and y0 > H / 2 else 3))
            return c

        def pick_combo(label, item):
            c = visible(label, "combo")
            b.call("studio.click_control", selector={"id": c["id"]})
            b.call("studio.click_control", selector={"label": item, "panel": "Combo"})

        # ---- A
        b.call("studio.click_control", selector={"label": "Wardrobe", "panel": "FBWorkspaces"})
        b.call("studio.wait_for_idle", timeout_ms=60000)
        tree = b.call("studio.get_ui_tree", panel="FBModifyDock", limit=3000)["controls"]
        labels = [c.get("label", "") for c in tree]
        # the Wardrobe gallery sits above the studio: scroll to each studio control as a user would
        for need in ("Add garment", "Fit (final)", "Simulate (preview)"):
            if need not in labels and visible(need):
                labels.append(need)
        check("A Wardrobe shows the Garment Studio (Add garment, Fit (final), Simulate) and no predefined garment checkboxes",
              "Add garment" in labels and "Fit (final)" in labels and "Simulate (preview)" in labels and "Jeans" not in labels and "Blouse" not in labels,
              [l for l in labels if l][:60])
        b.call("studio.capture_screenshot", name="A_garment_studio_empty")

        # ---- B: add a blouse through the UI
        pick_combo("Garment type", "Blouse")
        visible("Add garment"); b.call("studio.click_control", selector={"label": "Add garment", "panel": "FBModifyDock"})
        st = b.call("garment.state")
        inst = [g for g in st["outfit"]["garments"]]
        check("B UI Add garment created a clo3d blouse instance", len(inst) == 1 and inst[0]["garmentKind"] == "blouse", inst)
        tB = wait_fit()
        gs = gstate()
        disp = gs["displayed"]
        check("B auto preview refit displayed the blouse on the body", len(disp) == 1 and disp[0]["verts"] > 500 and not gs["stale"], {"t": tB, "gs": gs})
        res["B_auto_fit_s"] = round(tB, 1)
        fB = shot("B_blouse_front")
        b.call("studio.capture_screenshot", name="B_garment_studio_blouse")

        # ---- C: drag a style parameter slider in the UI
        gid = inst[0]["instanceId"]
        view = b.call("garment.view", instance=gid)["garment"]
        par = next(p for p in view["parameters"] if p["name"] == "chestEase")
        label = par["label"] + (f" ({par['unit']})" if par["unit"] else "")
        target = par["value"] + 0.6 * (par["max"] - par["value"])
        visible(label, "slider")
        b.call("studio.set_value", selector={"label": label, "panel": "FBModifyDock", "role": "slider"}, value=target)
        view2 = b.call("garment.view", instance=gid)["garment"]
        v2 = next(p for p in view2["parameters"] if p["name"] == "chestEase")["value"]
        check("C UI slider drag committed a clo3d set_garment_parameter (chestEase)", abs(v2 - par["value"]) > 0.3 * abs(target - par["value"]),
              {"before": par["value"], "after": v2, "target": target, "label": label})
        tC = wait_fit()
        fC = shot("C_blouse_looser_front")
        d = float(np.abs(img(fB) - img(fC)).mean())
        check("C refit after the parameter edit changed the displayed blouse", d > 0.3 and not gstate()["stale"], {"mean_abs_diff": d, "t": tC})
        res["C_refit_s"] = round(tC, 1)

        # ---- D: bridge (agent path): fabric library, jeans, render-only colour edit
        r = b.call("garment.command", commands=[
            {"op": "create_fabric", "name": "Blue poplin", "physicalPreset": "woven_blouse", "color": [0.16, 0.35, 0.75]},
            {"op": "create_fabric", "name": "Dark denim", "physicalPreset": "denim", "color": [0.08, 0.11, 0.20]}])
        fabs = {f["name"]: f["id"] for f in b.call("garment.state")["outfit"]["fabrics"]}
        r = b.call("garment.command", commands=[{"op": "assign_garment_fabric", "instance": gid, "fabric": fabs["Blue poplin"]},
                                                {"op": "add_garment", "style": "jeans", "fabric": fabs["Dark denim"], "layer": 0},
                                                {"op": "set_garment_layer", "instance": gid, "layer": 1}])
        check("D bridge batch: fabrics + jeans + layering (one undo step)", r["applied"] == 3 and r["refit"], r.get("summary"))
        tD = wait_fit()
        gs = gstate()
        check("D outfit of two garments fitted together (jeans under the blouse)", len(gs["displayed"]) == 2, gs["displayed"])
        res["D_two_garment_fit_s"] = round(tD, 1)
        fD = shot("D_blouse_jeans_front")
        r = b.call("garment.command", command={"op": "update_fabric_visual", "fabric": fabs["Blue poplin"], "color": [0.75, 0.12, 0.15]})
        time.sleep(0.3)
        gs = gstate()
        col = next(x["color"] for x in gs["displayed"] if x["instance"] == gid)
        check("D colour edit is render-only: applied at once, no refit", not r["refit"] and gs["state"] == "idle" and abs(col[0] - 0.75) < 1e-3, {"r": r.get("refit"), "col": col})
        shot("D_red_blouse_front")

        # ---- E: pattern skirt through the UI + vertex drag on the 2D canvas
        b.call("garment.command", command={"op": "set_garment_visibility", "instance": gid, "visible": False})
        b.call("studio.capture_screenshot", name="E_before_combo")   # Phase 20 diagnosis
        pick_combo("Garment type", "Custom pattern")
        pick_combo("Template", "A-line skirt (sized from the body)")
        visible("Add garment"); b.call("studio.click_control", selector={"label": "Add garment", "panel": "FBModifyDock"})
        st = b.call("garment.state")
        sk = [g for g in st["outfit"]["garments"] if g["garmentKind"] == "pattern"]
        check("E UI added an editable pattern skirt (template)", len(sk) == 1 and sk[0]["control"] == "editable_pattern", sk)
        sid = sk[0]["instanceId"]
        sv = b.call("garment.view", instance=sid, geometry=True)["garment"]
        # replicate the canvas layout (garment19_ui.inl drawPattern) to find a hem vertex on screen
        canvas = visible("Pattern canvas")
        x0, y0, x1, y1 = canvas["rect"]
        cw, chh = x1 - x0, y1 - y0
        boxes, cursor, gmin, gmax = [], 0.0, 1e9, -1e9
        for pc in sv["pattern"]["pieces"]:
            xs = [q[0] for q in pc["outline"]]; ys = [q[1] for q in pc["outline"]]
            boxes.append((pc, cursor - min(xs)))
            cursor += max(xs) - min(xs) + 0.08
            gmin, gmax = min(gmin, min(ys)), max(gmax, max(ys))
        scale = min((cw - 30) / max(cursor - 0.08, 0.1), (chh - 30) / max(gmax - gmin, 0.1))
        pc, ox = boxes[0]
        hem = min(pc["vertices"], key=lambda v: v["p"][1])
        sx, sy = x0 + 15 + (hem["p"][0] + ox) * scale, y0 + 15 + (gmax - hem["p"][1]) * scale
        dy_px = 0.06 * scale   # 6 cm lower
        b.call("studio.drag_at", x=sx, y=sy, dx=0, dy=dy_px, steps=12)
        sv2 = b.call("garment.view", instance=sid)["garment"]
        moved = next(v for p2 in sv2["pattern"]["pieces"] if p2["id"] == pc["id"] for v in p2["vertices"] if v["id"] == hem["id"])
        check("E dragging a hem vertex on the 2D pattern canvas moved it ~6 cm (clo3d move_vertex)",
              abs((hem["p"][1] - moved["p"][1]) - 0.06) < 0.015, {"before": hem["p"], "after": moved["p"], "scale_px_per_m": scale})
        b.call("studio.capture_screenshot", name="E_pattern_canvas")

        # ---- F: final fit from the UI button
        b.call("garment.command", command={"op": "set_garment_visibility", "instance": gid, "visible": True})
        t0 = time.time()
        visible("Fit (final)"); b.call("studio.click_control", selector={"label": "Fit (final)", "panel": "FBModifyDock"})
        # frame pacing while the fit runs on the worker (H)
        time.sleep(2.0)
        b.call("studio.get_performance", reset=True)
        time.sleep(8.0)
        pf_fit = b.call("studio.get_performance")
        tF = wait_fit()
        rep = b.call("garment.state")["report"]
        check("F Fit (final) ran clo3d's accurate tier and reported per-garment metrics", rep.get("quality") == "final" and len(rep.get("garments", [])) == 3,
              {k: rep.get(k) for k in ("quality", "fit", "settled", "ms")})
        res["F_final_fit_s"] = round(time.time() - t0, 1)
        res["F_report"] = rep
        shot("F_outfit_final_front"); shot("F_outfit_final_34", "three_quarter")
        b.call("studio.capture_screenshot", name="F_garment_studio_report")

        # ---- G: undo / redo
        # the last edit was showing garment gid again: Undo hides it, Redo shows it. the check verifies that
        # visibility (a count-only check let a lost Redo through, and the project saved with the garment hidden), and Redo
        # is clicked only once the engine reports it available (the Redo button is drawn disabled until then).
        vis = lambda: next(g.get("visible") for g in b.call("garment.state")["outfit"]["garments"] if g["instanceId"] == gid)
        v0 = vis()
        visible("Undo garment edit"); b.call("studio.click_control", selector={"label": "Undo garment edit", "panel": "FBModifyDock"})
        for _ in range(40):
            if b.call("garment.state")["status"].get("can_redo"):
                break
            time.sleep(0.1)
        time.sleep(0.2)
        v1 = vis()
        visible("Redo garment edit"); b.call("studio.click_control", selector={"label": "Redo garment edit", "panel": "FBModifyDock"})
        for _ in range(40):
            if vis() == v0:
                break
            time.sleep(0.1)
        v2 = vis()
        b.call("garment.cancel")
        check("G undo/redo garment edits from the UI", v0 is True and v1 is False and v2 is True, {"visible": [v0, v1, v2]})
        vis_after_undo = None

        # ---- H: frame pacing during the fit vs idle
        b.call("studio.get_performance", reset=True); time.sleep(8.0)
        pf_idle = b.call("studio.get_performance")
        res["H"] = {"fit": {k: pf_fit.get(k) for k in ("fps_mean", "fps_1pct_low_mean", "frame_ms_p99")},
                    "idle": {k: pf_idle.get(k) for k in ("fps_mean", "fps_1pct_low_mean", "frame_ms_p99")}}
        # diagnostics only (the check below is unchanged): the full frame report of both windows, with each CPU
        # stage's max, so a stall shows which stage it was in
        res["H_detail"] = {"fit": pf_fit, "idle": pf_idle, "fit_window_s": [2.0, 10.0], "final_fit_s": res.get("F_final_fit_s")}
        check("H editor keeps drawing while the cloth fits (>= 60 % of idle mean FPS)", pf_fit["fps_mean"] >= 0.6 * pf_idle["fps_mean"], res["H"])

        # ---- I: save -> load
        wait_fit()
        doc_before = b.call("garment.state")["outfit"]
        bundle = os.path.join(OUT, "bundle")
        b.call("studio.save_project", dir=bundle)
        b.call("garment.command", command={"op": "remove_garment", "instance": sid})
        b.call("studio.load_project", dir=bundle)
        doc_after = b.call("garment.state")["outfit"]
        same = [(g["instanceId"], g["garmentKind"], g["layer"]) for g in doc_before["garments"]] == [(g["instanceId"], g["garmentKind"], g["layer"]) for g in doc_after["garments"]]
        check("I project save/load round-trips the garment document", same, {"before": len(doc_before["garments"]), "after": len(doc_after["garments"])})
        tI = wait_fit()
        disp = gstate()["displayed"]
        for _ in range(20):   # the fitted garments are adopted on the main thread after the job reports idle
            if len(disp) == 3:
                break
            time.sleep(0.5)
            disp = gstate()["displayed"]
        gs_after = b.call("garment.state")
        check("I loaded project refits its garments", len(disp) == 3, {"t": tI, "displayed": [d.get("instance") for d in disp], "state": gstate().get("state"),
              "doc": [(g["instanceId"], g["garmentKind"], g.get("layer"), g.get("visible")) for g in gs_after["outfit"]["garments"]],
              "report": [(g.get("instance"), g.get("kind"), g.get("layer")) for g in gs_after.get("report", {}).get("garments", [])],
              "cache": gs_after.get("report", {}).get("cache"), "reason": gs_after.get("report", {}).get("reason")})
        b.call("session.close")
    except Exception as ex:
        check("test ran to completion", False, repr(ex))
        if p.poll() is None:   # stalled editor: every thread's stack, for the report
            import subprocess
            g = subprocess.run(["gdb", "-p", str(p.pid), "-batch", "-ex", "thread apply all bt 25"], capture_output=True, text=True, timeout=120)
            open(os.path.join(OUT, "stall_stacks.txt"), "w").write(g.stdout + g.stderr)
        raise
    finally:
        res["checks"] = checks
        res["pass"] = all(c["pass"] for c in checks) and len(checks) > 0
        json.dump(res, open(os.path.join(OUT, "report.json"), "w"), indent=1, default=str)
        print("PASS" if res["pass"] else "FAIL", f"{sum(c['pass'] for c in checks)}/{len(checks)}")
        p.terminate()
        try:
            p.wait(30)
        except Exception:
            p.kill()


if __name__ == "__main__":
    main()
