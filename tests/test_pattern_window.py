#!/usr/bin/env python3
"""Phase 20 2D Pattern Window (CLO-style) through real GUI input on the in-app clo3d engine.
  * opens from Garment Studio; pieces of a converted tee sit over the avatar silhouette (front / back)
  * Select tool: dragging a piece translates it          * Segment Sewing: click edge A, edge B -> new seam
  * Notch: click an edge -> notch                        * Curve: drag an edge -> curved edge
  * Rectangle: drag on the canvas -> new piece           * Fabric: Add + Assign -> piece fabric changes
  * Cutting table (default) fills the canvas with the pieces; On Avatar arranges them (piece drag)
  * Seams tab: the sewing check lists every seam; an unsewn side seam is suggested and "Sew all suggested" sews it
-> artifacts/tests/pattern_window/report.json + captures
"""
import json, os, shutil, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/pattern_window/gui")
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:400]), flush=True)


def main():
    safe_paths.reset_output_dir(OUT, "test_pattern_window", default=True)
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    b.s.settimeout(900)

    def tree():
        return b.call("studio.get_ui_tree", limit=8000)["controls"]

    def ctl(label, t=None):
        c = next((c for c in (t or tree()) if c["label"] == label), None)
        return None if c is None else ((c["rect"][0] + c["rect"][2]) / 2, (c["rect"][1] + c["rect"][3]) / 2)

    def status():
        return next((c["label"] for c in tree() if c["label"].startswith("pattern status: ")), "")

    def view(inst):
        return b.call("garment.view", instance=inst, geometry=False)["garment"]["pattern"]

    try:
        b.call("session.open", client="p20-pattern", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        r = b.call("garment.command", command={"op": "add_garment", "style": "fitted_tee"})
        g0 = r["created"]["instance"]
        r = b.call("garment.command", command={"op": "convert_garment_to_pattern", "instance": g0, "keepOriginal": False})
        inst = b.call("garment.state")["outfit"]["garments"][0]["instanceId"]
        b.call("studio.click_control", selector={"label": "Wardrobe", "panel": "FBWorkspaces"})
        time.sleep(0.8)
        b.call("studio.click_control", selector={"label": "Open 2D Pattern Window"})
        time.sleep(1.2)
        b.call("studio.capture_screenshot", name="pattern_window")
        t = tree()
        pieces = [c["label"] for c in t if c["label"].startswith("patpiece:")]
        check("2D Pattern Window opens with the tee's pieces on the canvas", len(pieces) >= 2 and ctl("Pattern canvas", t) is not None, pieces)
        # cutting table: the pieces are drawn large (front and back hem edges far apart on screen, not thumbnails)
        hems = [c for c in t if c["label"].startswith("patedge:Front:") or c["label"].startswith("patedge:Back:")]
        xs = [(c["rect"][0] + c["rect"][2]) / 2 for c in hems]
        check("Cutting table layout spreads the pieces over the canvas", xs and max(xs) - min(xs) > 250, {"edge_x_span_px": (max(xs) - min(xs)) if xs else None})
        b.call("studio.click_control", selector={"label": "On-avatar layout"})
        time.sleep(0.6)

        # Select / move: drag the Front piece
        pat0 = view(inst)
        front = next(pc for pc in pat0["pieces"] if pc["name"] == "Front")
        x0 = min(q[0] for q in front["outline"])
        h = ctl("patpiece:Front")
        b.call("studio.click_control", selector={"label": "Select / Move Pattern"})
        if h:
            b.call("studio.drag_at", x=h[0], y=h[1], dx=-40, dy=0, steps=10)
            time.sleep(0.6)
        x1 = min(q[0] for q in next(pc for pc in view(inst)["pieces"] if pc["name"] == "Front")["outline"])
        check("Select tool: dragging the Front piece moves it (translate_piece)", h and x1 < x0 - 0.01, {"min_x": [x0, x1]})

        # Segment sewing: unsew one seam by command, then sew it back with two clicks
        sm = pat0["seams"][0]
        b.call("garment.command", command={"op": "garment_command", "instance": inst, "command": {"op": "remove_seam", "seam": sm["id"]}})
        time.sleep(0.6)
        n0 = len(view(inst)["seams"])
        names = {pc["id"]: pc["name"] for pc in pat0["pieces"]}
        ea = f"patedge:{names[sm['a']['piece']]}:{sm['a']['edge']}"
        eb = f"patedge:{names[sm['b']['piece']]}:{sm['b']['edge']}"
        b.call("studio.click_control", selector={"label": "Segment Sewing"})
        time.sleep(0.3)
        t = tree()
        ha, hb = ctl(ea, t), ctl(eb, t)
        if ha and hb:
            b.call("studio.drag_at", x=ha[0], y=ha[1], dx=0, dy=0, steps=1)
            time.sleep(0.3)
            b.call("studio.drag_at", x=hb[0], y=hb[1], dx=0, dy=0, steps=1)
            time.sleep(0.6)
        n1 = len(view(inst)["seams"])
        check("Segment Sewing: clicking edge A then edge B adds the seam", ha and hb and n1 == n0 + 1, {"seams": [n0, n1], "edges": [ea, eb], "status": status()})
        b.call("studio.capture_screenshot", name="pattern_sewing")

        # Seams tab: unsew the same seam, the sewing check suggests it again, "Sew all suggested" sews it
        b.call("studio.click_control", selector={"label": "Cutting table layout"})
        cur = view(inst)
        sm2 = next(x for x in cur["seams"] if {x["a"]["edge"], x["b"]["edge"]} == {sm["a"]["edge"], sm["b"]["edge"]})
        b.call("garment.command", command={"op": "garment_command", "instance": inst, "command": {"op": "remove_seam", "seam": sm2["id"]}})
        rep = b.call("garment.command", command={"op": "sewing_check", "instance": inst})
        sug = [(x["a"]["edge_name"], x["b"]["edge_name"]) for x in rep.get("suggestions", [])]
        check("sewing check suggests the unsewn seam", len(sug) >= 1 and rep.get("problems", -1) == 0, {"suggestions": sug, "summary": rep.get("summary")})
        b.call("studio.click_control", selector={"label": "Seam list"})
        time.sleep(0.5)
        n2 = len(view(inst)["seams"])
        b.call("studio.click_control", selector={"label": "Sew all suggested seams"})
        time.sleep(0.6)
        n3 = len(view(inst)["seams"])
        check("Seams tab: Sew all suggested sews the suggested seams", n3 == n2 + len(sug), {"seams": [n2, n3], "status": status()})
        b.call("studio.capture_screenshot", name="pattern_seams_tab")
        b.call("studio.click_control", selector={"label": "On-avatar layout"})

        # Notch on an edge of Back
        back = next(pc for pc in view(inst)["pieces"] if pc["name"] == "Back")
        e0 = back["edges"][0]
        b.call("studio.click_control", selector={"label": "Notch"})
        hn = ctl(f"patedge:Back:{e0['id']}")
        if hn:
            b.call("studio.drag_at", x=hn[0], y=hn[1], dx=0, dy=0, steps=1)
            time.sleep(0.6)
        nn = len(next(e for e in next(pc for pc in view(inst)["pieces"] if pc["name"] == "Back")["edges"] if e["id"] == e0["id"])["notches"])
        check("Notch tool: clicking an edge adds a notch", hn and nn == len(e0["notches"]) + 1, {"notches": nn, "status": status()})

        # Curve: drag the hem of Back
        hem = next((e for e in back["edges"] if e["name"].lower().startswith("hem")), back["edges"][0])
        b.call("studio.click_control", selector={"label": "Edit Curvature"})
        hc = ctl(f"patedge:Back:{hem['id']}")
        if hc:
            b.call("studio.drag_at", x=hc[0], y=hc[1], dx=0, dy=25, steps=10)
            time.sleep(0.6)
        curved = next(e for e in next(pc for pc in view(inst)["pieces"] if pc["name"] == "Back")["edges"] if e["id"] == hem["id"])["curved"]
        check("Curve tool: dragging an edge curves it", hc and curved, {"edge": hem["name"], "curved": curved, "status": status()})
        b.call("studio.capture_screenshot", name="pattern_curve_notch")

        # Rectangle: drag in an empty canvas area (upper left of the canvas)
        npc0 = len(view(inst)["pieces"])
        b.call("studio.click_control", selector={"label": "Rectangle"})
        fp = ctl("patpiece:Front")     # beside the avatar's legs, below the tee (an empty area within the 3 m pattern range)
        b.call("studio.drag_at", x=fp[0] - 30, y=fp[1] + 70, dx=40, dy=40, steps=10)
        time.sleep(0.6)
        npc1 = len(view(inst)["pieces"])
        check("Rectangle tool: dragging on the canvas creates a piece", npc1 == npc0 + 1, {"pieces": [npc0, npc1], "status": status()})

        # Fabric: add, select it, select the Front piece in the browser, assign
        b.call("studio.click_control", selector={"label": "Select / Move Pattern"})
        hf = ctl("patpiece:Front")
        if hf:
            b.call("studio.drag_at", x=hf[0], y=hf[1], dx=0, dy=0, steps=1)
        b.call("studio.click_control", selector={"label": "Fabric list"})
        time.sleep(0.3)
        b.call("studio.click_control", selector={"label": "Add fabric"})
        time.sleep(0.5)
        fabs = b.call("garment.state")["outfit"]["fabrics"]
        newf = fabs[-1]
        b.call("studio.click_control", selector={"label": "Fabric " + newf["name"]})
        b.call("studio.click_control", selector={"label": "Assign fabric to piece"})
        time.sleep(0.6)
        fid = next(pc for pc in view(inst)["pieces"] if pc["name"] == "Front").get("fabricId")
        check("Object Browser: Add fabric + Assign sets the Front piece's fabric", fid == newf["id"], {"fabric": fid, "new": newf["id"]})
        b.call("studio.capture_screenshot", name="pattern_fabric")
    finally:
        try:
            b.call("session.close")
        except Exception:
            pass
        p.terminate()
        try:
            p.wait(20)
        except Exception:
            p.kill()
    n = sum(c["pass"] for c in checks)
    json.dump({"checks": checks, "passed": n, "total": len(checks)}, open(os.path.join(OUT, "report.json"), "w"), indent=1)
    print(f"{n}/{len(checks)}")


if __name__ == "__main__":
    main()
