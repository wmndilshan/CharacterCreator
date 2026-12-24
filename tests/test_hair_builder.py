#!/usr/bin/env python3
"""Phase 20 Hair Builder: build a groom from scratch through real GUI input (no presets).
  * New groom -> short even crop, no gathers
  * drag silhouette handles (back length, side length, fringe) -> spec changes, strands regenerate
  * picture buttons: side part, curly texture
  * gathers: add ponytail, drag its anchor on the head map; add a braid -> left / right split, spec stays valid
-> artifacts/tests/hair_builder/report.json + captures
"""
import json, os, shutil, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch
from bridge_client import BridgeError

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/hair_builder")
checks, res = [], {}


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:400]), flush=True)


def main():
    safe_paths.reset_output_dir(OUT, "test_hair_builder", default=True)
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    b.s.settimeout(600)
    hair = lambda: b.call("studio.get_state")["state"]["hair"]

    def idle():
        for _ in range(240):
            h = hair()
            if not h["busy"]:
                return h
            time.sleep(0.5)
        return hair()

    def show(label):
        """wheel-scroll the inspector until the control is fully inside its scroll area"""
        H = b.call("studio.hello")["framebuffer"][1]
        # wheel over the inspector's scroll area (a fixed x missed it once the dock moved)
        sa = [t for t in b.call("studio.get_ui_tree", panel="FBModifyDock", limit=400)["controls"] if "##FBInspScroll" in t["label"]]
        sx = (sa[0]["rect"][0] + sa[0]["rect"][2]) / 2 if sa else 1110
        for k in range(30):
            try:
                c = b.call("studio.find_control", selector={"label": label, "panel": "FBModifyDock"})["control"]
            except BridgeError:
                b.call("studio.scroll", x=sx, y=H / 2, notches=(4 if k < 8 else -4))
                continue
            x0, y0, x1, y1 = c["rect"]
            sc = [t for t in b.call("studio.get_ui_tree", panel="FBModifyDock", limit=400)["controls"] if "##FBInspScroll" in t["label"]]
            top, bottom = (sc[0]["rect"][1] + 4, sc[0]["rect"][3] - 12) if sc else (60, H - 40)
            if not c.get("clipped") and y0 > top and y1 < bottom:
                return True
            b.call("studio.scroll", x=sx, y=H / 2, notches=(-2 if y1 >= bottom else 2))
            time.sleep(0.15)
        return False

    def click(label):
        show(label)
        b.call("studio.click_control", selector={"label": label, "panel": "FBModifyDock"})

    def ctl(label):
        tree = b.call("studio.get_ui_tree", panel="FBModifyDock", limit=4000)["controls"]
        c = next((c for c in tree if c["label"] == label), None)
        return None if c is None else ((c["rect"][0] + c["rect"][2]) / 2, (c["rect"][1] + c["rect"][3]) / 2)

    def drag(label, dx, dy):
        show(label)
        h = ctl(label)
        if h:
            b.call("studio.drag_at", x=h[0], y=h[1], dx=dx, dy=dy, steps=14)
            time.sleep(0.4)
        return h is not None

    try:
        b.call("session.open", client="p20-hair-builder", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        b.call("studio.click_control", selector={"label": "Character", "panel": "FBWorkspaces"})
        b.call("studio.click_control", selector={"label": "Hair", "panel": "FBModifyDock", "role": "tab"})
        b.call("cmd.camera", view="face", yaw=-35.0)
        time.sleep(0.5)
        b.call("studio.capture_screenshot", name="builder_initial")

        click("Start a new groom from scratch")
        h = idle()
        s = h["spec"]
        res["new"] = {k: s[k] for k in ("lengthTopCm", "lengthSideCm", "lengthBackCm")} | {"ties": len(s["ties"]), "strands": h["strands"]}
        check("New groom starts from a short even crop with no gathers", s["lengthBackCm"] < 8 and not s["ties"] and h["strands"] > 0, res["new"])
        b.call("studio.capture_screenshot", name="builder_new_groom")
        click("Advanced shaping")   # the handle editor and the free gathers live in the collapsed advanced section

        back0 = s["lengthBackCm"]
        ok = drag("hairhandle:Back length", 0, 70)
        h = idle()
        res["back_drag"] = [back0, h["spec"]["lengthBackCm"]]
        check("dragging the back-length handle down grows the back length and regenerates", ok and h["spec"]["lengthBackCm"] > back0 + 8, res["back_drag"])
        side0 = h["spec"]["lengthSideCm"]
        ok = drag("hairhandle:Side length", 0, 50)
        h = idle()
        res["side_drag"] = [side0, h["spec"]["lengthSideCm"]]
        check("dragging the side-length handle changes side length", ok and h["spec"]["lengthSideCm"] > side0 + 5, res["side_drag"])
        ok = drag("hairhandle:Fringe length", 0, 25)
        h = idle()
        res["fringe"] = h["spec"]["bangsLengthCm"]
        check("dragging the fringe handle creates a fringe", ok and h["spec"]["bangsLengthCm"] > 2.0, res["fringe"])
        b.call("studio.capture_viewport", name="groom_after_drags")

        click("Side part")
        click("Curly (type 3)")
        h = idle()
        check("picture buttons set side part and curly texture", h["spec"]["part"] == "side" and abs(h["spec"]["curlPattern"] - 3.0) < 1e-3,
              {"part": h["spec"]["part"], "curl": h["spec"]["curlPattern"]})
        b.call("studio.capture_viewport", name="groom_curly_side_part")

        click("Add ponytail")
        h = idle()
        ties = h["spec"]["ties"]
        check("Add ponytail creates one whole-head gather", len(ties) == 1 and ties[0]["kind"] == "ponytail" and ties[0]["region"] == "all", ties)
        az0, el0 = (ties[0]["azimuthDeg"], ties[0]["elevationDeg"]) if ties else (0, 0)
        ok = drag("tie:0", 0, -30)      # toward the crown = higher anchor
        h = idle()
        t = h["spec"]["ties"][0]
        res["anchor"] = {"before": [az0, el0], "after": [t["azimuthDeg"], t["elevationDeg"]]}
        check("dragging the gather on the head map raises the anchor", ok and t["elevationDeg"] > el0 + 8, res["anchor"])
        b.call("studio.capture_viewport", name="groom_ponytail")

        click("Add braid")
        h = idle()
        ties = h["spec"]["ties"]
        regions = sorted(x["region"] for x in ties)
        check("a second gather splits into left / right (valid spec) and regenerates", regions == ["left", "right"] and h["strands"] > 0,
              {"regions": regions, "kinds": [x["kind"] for x in ties]})
        b.call("studio.capture_viewport", name="groom_twin")
        b.call("studio.capture_screenshot", name="builder_twin")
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
    json.dump({"checks": checks, "results": res, "passed": n, "total": len(checks)}, open(os.path.join(OUT, "report.json"), "w"), indent=1)
    print(f"{'PASS' if n == len(checks) else 'FAIL'} {n}/{len(checks)}")
    return 0 if n == len(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
