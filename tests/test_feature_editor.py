#!/usr/bin/env python3
"""Phase 20 Feature Editor: manual editing of every facial feature through real GUI input.
  * every feature (Head, Brows, Eyes, Nose, Cheeks, Mouth, Teeth, Jaw, Ears, Hair) opens with its manual parameters
  * viewport handles on surface landmarks: real mouse drags change the parameter AND the evaluated mesh
      nose tip (profile view, drag forward)  -> tip projection, landmark 30 moves forward
      mouth corner (front view, drag outward) -> mouth width, corners 48 / 54 move apart
      brow (front view, drag up)             -> brow height
  * teeth geometry: teeth.upperProtrusionMm moves teeth vertices only
  * GUI slider = typed command (same field), undo
  * professional colour / pigment pickers open (screenshots)
-> artifacts/tests/features/report.json + captures
"""
import json, math, os, shutil, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/features")
checks, res = [], {}
FEATURES = ["Head", "Brows", "Eyes", "Nose", "Cheeks", "Mouth", "Teeth", "Jaw", "Ears", "Hair"]


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:400]), flush=True)


def dist(a, b):
    return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b)))


def main():
    safe_paths.reset_output_dir(OUT, "test_feature_editor", default=True)
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    b.s.settimeout(600)
    ap = lambda op, **a: b.call("cmd.apply", op=op, args=a, timeout_ms=120000)
    feat = lambda: b.call("studio.get_state")["state"]["features"]
    lm = lambda ids: [e["position_mm"] for e in ap("face.mesh.project", landmarks=ids)["points"]]

    def handle(label):
        tree = b.call("studio.get_ui_tree", limit=4000)["controls"]
        c = next((c for c in tree if c["label"] == label), None)
        return None if c is None else ((c["rect"][0] + c["rect"][2]) / 2, (c["rect"][1] + c["rect"][3]) / 2)

    try:
        b.call("session.open", client="p20-features", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        b.call("studio.click_control", selector={"label": "Character", "panel": "FBWorkspaces"})
        b.call("studio.click_control", selector={"label": "Sculpt", "panel": "FBModifyDock", "role": "tab"})
        b.call("cmd.camera", view="face"); time.sleep(0.5)
        opened = {}
        for f in FEATURES:
            b.call("studio.click_control", selector={"label": "Feature " + f, "panel": "FBModifyDock"})
            time.sleep(0.4)
            tree = b.call("studio.get_ui_tree", panel="FBModifyDock", limit=3000)["controls"]
            sliders = [c["label"] for c in tree if c["role"] == "slider" and c.get("visible", True)]
            pickers = [c["label"] for c in tree if c["label"] in ("Hair colour", "Brow colour", "Iris tint", "Lip tint")]
            opened[f] = {"sliders": len(sliders), "examples": sliders[:6], "pickers": pickers}
            b.call("studio.capture_screenshot", name="feature_" + f.lower())
        res["features"] = opened
        check("every feature opens a manual editor (>= 3 parameters each; teeth / brows / hair included)",
              all(v["sliders"] >= 3 for v in opened.values()), {k: v["sliders"] for k, v in opened.items()})

        # nose tip handle in profile: drag toward the face's front (+Z = screen left in a right-profile view)
        b.call("studio.click_control", selector={"label": "Feature Nose", "panel": "FBModifyDock"})
        b.call("cmd.camera", view="face", yaw=-90.0); time.sleep(0.6)
        f0 = feat()["nose.tipProjectionMm"]
        tip0 = lm([30])[0]
        h = handle("fhandle:nose:Tip")
        side = ap("face.mesh.project", landmarks=[30, 27])["points"]
        dx = 1 if side[0]["window_xy"][0] > side[1]["window_xy"][0] else -1   # the tip is on the face's front side of the bridge root
        if h:
            b.call("studio.drag_at", x=h[0], y=h[1], dx=dx * 25, dy=0, steps=14)
            time.sleep(0.6)
        f1 = feat()["nose.tipProjectionMm"]
        tip1 = lm([30])[0]
        check("dragging the nose-tip handle forward raises tip projection and moves the evaluated tip forward",
              h is not None and f1 > f0 + 0.5 and tip1[2] > tip0[2] + 0.3, {"param": [f0, f1], "tip_z": [tip0[2], tip1[2]]})
        res["capture_nose_handle"] = b.call("studio.capture_viewport", name="nose_handles_profile")["file"]
        b.call("studio.undo"); time.sleep(0.5)
        check("undo restores the nose", abs(feat()["nose.tipProjectionMm"] - f0) < 1e-4, feat()["nose.tipProjectionMm"])

        # mouth corner outward (front view)
        b.call("studio.click_control", selector={"label": "Feature Mouth", "panel": "FBModifyDock"})
        b.call("cmd.camera", view="face"); time.sleep(0.6)
        w0 = feat()["mouthWidthMm"]
        c0 = dist(*lm([48, 54]))
        hL = handle("fhandle:mouth:Corner:L")
        pl = ap("face.mesh.project", landmarks=[54, 48])["points"]
        out = 1 if pl[0]["window_xy"][0] > pl[1]["window_xy"][0] else -1
        if hL:
            b.call("studio.drag_at", x=hL[0], y=hL[1], dx=out * 18, dy=0, steps=12)
            time.sleep(0.6)
        w1 = feat()["mouthWidthMm"]
        c1 = dist(*lm([48, 54]))
        check("dragging a mouth corner outward widens the mouth (parameter and corner distance)", hL is not None and w1 > w0 + 0.5 and c1 > c0 + 0.5,
              {"param": [w0, w1], "corner_dist_mm": [c0, c1]})
        res["capture_mouth_handle"] = b.call("studio.capture_viewport", name="mouth_handles")["file"]

        # brow handle up
        b.call("studio.click_control", selector={"label": "Feature Brows", "panel": "FBModifyDock"})
        time.sleep(0.4)
        bh0 = feat()["brow.verticalOffsetMm"]
        hb = handle("fhandle:brows:Brow:L")
        if hb:
            b.call("studio.drag_at", x=hb[0], y=hb[1], dx=0, dy=-14, steps=10)
            time.sleep(0.6)
        bh1 = feat()["brow.verticalOffsetMm"]
        check("dragging the brow handle up raises the brow", hb is not None and bh1 > bh0 + 0.5, [bh0, bh1])
        res["capture_brow_handle"] = b.call("studio.capture_viewport", name="brow_handles")["file"]

        # teeth geometry: only dental vertices move
        teeth = ap("face.mesh.select", region="Mouth interior")["sample"][:24]
        skin = ap("face.mesh.select", region="Cheek")["sample"][:8]
        ap("face.mesh.select", vertices=[])
        t0 = {e["id"]: e["position_mm"] for e in ap("face.mesh.vertex", vertices=teeth + skin)["points"]}
        r = ap("face.morph", values={"teeth.upperProtrusionMm": 3.0, "teeth.sizePct": 10.0})
        time.sleep(0.6)
        t1 = {e["id"]: e["position_mm"] for e in ap("face.mesh.vertex", vertices=teeth + skin)["points"]}
        moved_t = sum(1 for k in ["v%d" % i for i in teeth] if dist(t0[k], t1[k]) > 0.2)
        moved_s = max(dist(t0[k], t1[k]) for k in ["v%d" % i for i in skin])
        check("teeth geometry: protrusion / size move the dental mesh, never the skin", moved_t >= 6 and moved_s < 1e-3,
              {"teeth_moved": moved_t, "of": len(teeth), "skin_max_mm": moved_s, "r": r.get("applied")})
        b.call("cmd.set_channel", values=[{"id": "face.jaw", "value": 14.0}])
        b.call("cmd.camera", view="face", yaw=-25.0); time.sleep(0.6)
        res["capture_teeth"] = b.call("studio.capture_viewport", name="teeth_edit_jaw_open")["file"]
        b.call("cmd.set_channel", values=[{"id": "face.jaw", "value": 0.0}])

        # GUI slider and typed command edit the same field
        b.call("studio.click_control", selector={"label": "Feature Nose", "panel": "FBModifyDock"})
        b.call("studio.set_value", selector={"label": "Bridge height", "panel": "FBModifyDock"}, value=2.5)
        time.sleep(0.4)
        g = feat()["nose.bridgeHeightMm"]
        ap("face.morph", values={"nose.bridgeHeightMm": -1.0})
        c = feat()["nose.bridgeHeightMm"]
        check("Feature Editor slider and face.morph write the same parameter", abs(g - 2.5) < 1e-3 and abs(c + 1.0) < 1e-3, {"gui": g, "cmd": c})
        ap("face.brow", values={"brow.archHeight": 1.4})
        check("face.brow edits the brow groom (shared field table)", abs(feat()["brow.archHeight"] - 1.4) < 1e-4, feat()["brow.archHeight"])

        # pickers (screenshots for review). Feature panels are taller now (reference renders, Hair Builder): wheel-scroll
        # the inspector until each control is inside its scroll area, as a user would.
        def scroll_point():
            # wheel over the inspector's own scroll area (its rect from the UI tree); a fixed point fell on the viewport
            # when the dock layout changed, which zoomed the camera instead of scrolling the inspector
            sc = [t for t in b.call("studio.get_ui_tree", panel="FBModifyDock", limit=400)["controls"] if "##FBInspScroll" in t["label"]]
            if sc:
                r = sc[0]["rect"]
                return (r[0] + r[2]) / 2, (r[1] + r[3]) / 2
            return 1110, 500

        def reveal(label):
            sx, sy = scroll_point()
            for k in range(30):
                c = None
                try:
                    c = b.call("studio.find_control", selector={"label": label, "panel": "FBModifyDock"})["control"]
                except Exception:
                    pass
                if c is not None and not c.get("clipped"):
                    sc = [t for t in b.call("studio.get_ui_tree", panel="FBModifyDock", limit=400)["controls"] if "##FBInspScroll" in t["label"]]
                    top, bottom = (sc[0]["rect"][1] + 4, sc[0]["rect"][3] - 12) if sc else (60, 860)
                    if top < c["rect"][1] and c["rect"][3] < bottom:
                        break
                    down = c["rect"][3] >= bottom
                else:
                    down = k >= 8
                b.call("studio.scroll", x=sx, y=sy, notches=(-2 if down else 4))
                time.sleep(0.12)
            b.call("studio.click_control", selector={"label": label, "panel": "FBModifyDock"})
        reveal("Feature Hair")
        reveal("Hair colour")
        time.sleep(0.4)
        res["capture_hair_picker"] = b.call("studio.capture_screenshot", name="hair_colour_picker")["file"]
        b.call("studio.press_key", key="ESC")
        reveal("Feature Eyes")
        reveal("Iris tint")
        time.sleep(0.4)
        res["capture_iris_picker"] = b.call("studio.capture_screenshot", name="iris_colour_picker")["file"]
        b.call("studio.press_key", key="ESC")

        # state.features is the canonical, complete feature table (sculpt + nose + brow groom). Edit -> State -> Save
        # -> new process -> Load -> State must round-trip every field, and the render must follow the reloaded state.
        ap("face.morph", values={"nose.bridgeHeightMm": 1.75, "mouthWidthMm": 3.0})
        time.sleep(0.4)
        saved = feat()
        res["features_saved_count"] = len(saved)
        check("state.features is a complete table (>= 30 numeric fields: sculpt, nose and brow)",
              len(saved) >= 30 and all(isinstance(v, (int, float)) for v in saved.values()),
              {"count": len(saved), "sample": dict(list(saved.items())[:6])})
        nose_saved = lm([30, 48, 54])
        proj = os.path.join(OUT, "project")
        b.call("studio.save_project", dir=proj, timeout_ms=120000)
        b.call("session.close")
        p.terminate(); p.wait(30)
        os.makedirs(OUT + "_reload", exist_ok=True)
        p, b = launch(OUT + "_reload")
        b.s.settimeout(600)
        b.call("session.open", client="p20-features-reload", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        fresh = b.call("studio.get_state")["state"]["features"]
        b.call("studio.load_project", dir=proj, timeout_ms=120000)
        time.sleep(1.5)
        ap = lambda op, **a: b.call("cmd.apply", op=op, args=a, timeout_ms=120000)
        loaded = b.call("studio.get_state")["state"]["features"]
        diff = {k: [saved[k], loaded.get(k)] for k in saved if loaded.get(k) is None or abs(saved[k] - loaded[k]) > 1e-4}
        changed = [k for k in saved if abs(saved[k] - fresh.get(k, saved[k])) > 1e-4]
        check("every state.features field survives save -> reload in a new process", not diff and set(loaded) == set(saved),
              {"mismatch": diff, "missing": sorted(set(saved) - set(loaded)), "extra": sorted(set(loaded) - set(saved))})
        check("the round trip is meaningful (edited fields differ from a fresh session)", len(changed) >= 3, changed)
        drift = max(dist(a, c) for a, c in zip(nose_saved, lm([30, 48, 54])))
        check("reloaded features drive the evaluated mesh (landmarks 30 / 48 / 54 within 0.01 mm)", drift <= 0.01, drift)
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
