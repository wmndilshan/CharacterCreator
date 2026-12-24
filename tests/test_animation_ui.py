#!/usr/bin/env python3
"""Phase 18 GUI test of the animation editors (Dope Sheet, Graph Editor, NLA, range markers, auto-key) through the
automation bridge's UI-event path (real mouse drags/clicks/keys on the editor's widgets). Keys are created with explicit
timeline commands for setup only; every edit under test is a UI interaction, and every check reads what playback
evaluates (cmd.timeline evaluate) or the saved timeline JSON.

    python3 tests/test_animation_ui.py   -> artifacts/gui18/anim/{report.json, captures}
"""
import json, os, sys, time
sys.path.insert(0, os.path.dirname(__file__))
from bridge_inventory import launch
from bridge_client import BridgeError

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/gui18/anim")
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f"  {json.dumps(detail)[:300]}"))


def main():
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    try:
        b.call("session.open", client="gui18_anim", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=120000)
        b.call("studio.click_control", selector={"label": "Animation", "panel": "FBWorkspaces"})
        tlc = lambda **kw: b.call("cmd.timeline", **kw)
        ev = lambda t, chs: tlc(op="evaluate", t=t, channels=chs)["values"]
        tlc(op="set_range", duration=4.0, fps=30)
        for t, v in [(0.0, 0.0), (1.0, 0.8), (2.0, 0.2), (3.0, 0.9)]:
            tlc(op="insert_key", channel="face.smile", t=t, value=v, interp="smooth")
        for t, v in [(0.0, 0.0), (2.0, 20.0)]:
            tlc(op="insert_key", channel="gaze.yaw", t=t, value=v, interp="linear")
        # ---------------- Dope Sheet: drag one key in time
        b.call("studio.click_control", selector={"label": "Dope Sheet", "panel": "FBAnimDock"})
        k1 = b.call("studio.find_control", selector={"label": "key:face.smile:1"})["control"]
        k2 = b.call("studio.find_control", selector={"label": "key:face.smile:2"})["control"]
        px_per_s = (k2["rect"][0] - k1["rect"][0]) / 1.0
        b.call("studio.drag_control", selector={"label": "key:face.smile:1"}, dx=0.5 * px_per_s, dy=0, steps=10)
        tj = b.call("studio.get_timeline_state")["timeline"]
        smile = next(t for t in tj["tracks"] if t["id"] == "face.smile")
        check("dope sheet drag moved key 1 from 1.0 s to ~1.5 s (snapped to frames)", abs(smile["keys"][1][0] - 1.5) < 0.05, smile["keys"])
        check("playback follows the moved key (smile 0.8 at 1.5 s)", abs(ev(1.5, ["face.smile"])["face.smile"] - 0.8) < 1e-3, ev(1.5, ["face.smile"]))
        b.call("studio.capture_screenshot", name="dope_sheet")
        # box select both gaze keys (drag a rectangle from empty space on the gaze row) + delete via the toolbar, then undo
        g0 = b.call("studio.find_control", selector={"label": "key:gaze.yaw:0"})["control"]
        g1 = b.call("studio.find_control", selector={"label": "key:gaze.yaw:1"})["control"]
        area = b.call("studio.find_control", selector={"label": "Animation editor"})["control"]
        # start 8.5 px above the first gaze key (inside its row, outside the 7 px key hit radius), end past the second key
        cx0, cy0 = (g0["rect"][0] + g0["rect"][2]) / 2, (g0["rect"][1] + g0["rect"][3]) / 2
        cx1, cy1 = (g1["rect"][0] + g1["rect"][2]) / 2, (g1["rect"][1] + g1["rect"][3]) / 2
        sx, sy = cx0 - 4, cy0 - 8.5
        b.call("studio.drag_at", x=sx, y=sy, dx=(cx1 + 12) - sx, dy=(cy1 + 8) - sy, steps=10)
        n_before = len(next(t for t in b.call("studio.get_timeline_state")["timeline"]["tracks"] if t["id"] == "gaze.yaw")["keys"])
        b.call("studio.click_control", selector={"label": "Delete", "panel": "FBAnimDock"})
        tj2 = b.call("studio.get_timeline_state")["timeline"]
        gaze_after = next((t for t in tj2["tracks"] if t["id"] == "gaze.yaw"), {"keys": []})
        smile_after = next(t for t in tj2["tracks"] if t["id"] == "face.smile")
        check("box selection + Delete removed exactly the two gaze keys", len(gaze_after["keys"]) == 0 and n_before == 2 and len(smile_after["keys"]) == 4,
              {"gaze": gaze_after["keys"], "smile": len(smile_after["keys"])})
        b.call("studio.undo")
        tj3 = b.call("studio.get_timeline_state")["timeline"]
        check("Undo restores the deleted keys", len(next((t for t in tj3["tracks"] if t["id"] == "gaze.yaw"), {"keys": []})["keys"]) == n_before, tj3["tracks"])
        # copy / paste with the keyboard (Ctrl+C at a key, playhead moved with the frame field, Ctrl+V)
        b.call("studio.click_control", selector={"label": "key:face.smile:3"})
        b.call("studio.hover", selector={"id": area["id"]})
        b.call("studio.press_key", key="C", mods=["ctrl"])
        b.call("studio.set_value", selector={"label": "Current frame"}, value=105)
        b.call("studio.hover", selector={"id": area["id"]})
        b.call("studio.press_key", key="V", mods=["ctrl"])
        smile = next(t for t in b.call("studio.get_timeline_state")["timeline"]["tracks"] if t["id"] == "face.smile")
        check("Ctrl+C / Ctrl+V pasted the key at frame 105 (3.5 s)", any(abs(k[0] - 3.5) < 0.02 and abs(k[1] - 0.9) < 1e-3 for k in smile["keys"]), smile["keys"])
        # ---------------- Graph Editor: Bezier + handle drag changes the curve between keys
        b.call("studio.click_control", selector={"label": "Graph Editor", "panel": "FBAnimDock"})
        b.call("studio.click_control", selector={"label": "gkey:face.smile:2"})
        b.call("studio.click_control", selector={"label": "Bezier", "panel": "FBAnimDock"})
        mid_before = ev(2.5, ["face.smile"])["face.smile"]
        h = b.call("studio.find_control", selector={"label": "handle:face.smile:2:R"})["control"]
        b.call("studio.drag_control", selector={"id": h["id"]}, dx=0, dy=-60, steps=10)
        mid_after = ev(2.5, ["face.smile"])["face.smile"]
        smile = next(t for t in b.call("studio.get_timeline_state")["timeline"]["tracks"] if t["id"] == "face.smile")
        k2 = smile["keys"][2]
        check("key 2 is Bezier with an edited (aligned) handle", k2[2] == 3 and len(k2) == 8 and k2[7] == 2, k2)
        check("handle drag raised the curve between keys 2 and 3 (evaluated at 2.5 s)", mid_after > mid_before + 0.05, {"before": mid_before, "after": mid_after})
        check("key values unchanged by the handle drag", abs(k2[1] - 0.2) < 1e-4, k2)
        b.call("studio.capture_screenshot", name="graph_editor")
        # ---------------- NLA: push down, move strip, speed, repeats -> playback timing changes
        b.call("studio.click_control", selector={"label": "NLA", "panel": "FBAnimDock"})
        b.call("studio.click_control", selector={"label": "Clips", "panel": "FBAnimDock"})
        b.call("studio.click_control", selector={"label": "Push Down", "panel": "FBAnimDock"})
        st = b.call("studio.get_timeline_state")["timeline"]
        check("Push Down created clip + strip and cleared the action", len(st.get("nla", {}).get("strips", [])) == 1 and not st["tracks"], st.get("nla", {}).get("strips"))
        v_strip0 = ev(1.5, ["face.smile"])["face.smile"]
        s0 = b.call("studio.find_control", selector={"label": "strip:0"})["control"]
        k_px = (s0["rect"][2] - s0["rect"][0]) / (b.call("cmd.timeline", op="set_strip", strip=0)["end"] - st["nla"]["strips"][0]["start"])   # the lanes have their own scale
        b.call("studio.drag_control", selector={"id": s0["id"]}, dx=1.0 * k_px, dy=0, steps=12)
        st = b.call("studio.get_timeline_state")["timeline"]["nla"]["strips"][0]
        check("strip dragged to start ~1.0 s", abs(st["start"] - 1.0) < 0.05, st)
        check("strip offset shifts playback (smile at 2.5 s == old value at 1.5 s)", abs(ev(st["start"] + 1.5, ["face.smile"])["face.smile"] - v_strip0) < 1e-3, ev(2.5, ["face.smile"]))
        b.call("studio.set_value", selector={"label": "Speed", "panel": "FBAnimDock"}, value=2.0)
        b.call("studio.set_value", selector={"label": "Repeats", "panel": "FBAnimDock"}, value=2)
        st = b.call("studio.get_timeline_state")["timeline"]["nla"]["strips"][0]
        L = b.call("studio.get_timeline_state")["timeline"]["nla"]["clips"][0]["length"]
        check("speed 2 and 2 repeats set via the strip properties", abs(st["speed"] - 2.0) < 1e-3 and st["repeats"] == 2, st)
        t_rep = st["start"] + (L / 2.0) + 0.75 / 2.0   # 0.75 s into the second repeat (clip time), at double speed
        check("second repeat replays the clip at double speed", abs(ev(t_rep, ["face.smile"])["face.smile"] - ev(st["start"] + 0.75 / 2.0, ["face.smile"])["face.smile"]) < 1e-3,
              {"t_rep": t_rep})
        b.call("studio.capture_screenshot", name="nla")
        # playback through the NLA moves the face (real playback, sampled from the state)
        b.call("studio.click_control", selector={"label": "Play", "panel": "FBAnimDock"})
        samples = []
        for _ in range(6):
            time.sleep(0.35)
            s = b.call("studio.get_state")["state"]
            samples.append(round(s["expr"]["smile"], 3))
        b.call("studio.click_control", selector={"label": "Pause", "panel": "FBAnimDock"})
        check("NLA playback animates the smile channel", len(set(samples)) >= 3, samples)
        # ---------------- range markers + auto-key
        b.call("studio.click_control", selector={"label": "Timeline", "panel": "FBAnimDock"})
        re = b.call("studio.find_control", selector={"label": "range:end"})["control"]
        b.call("studio.drag_control", selector={"id": re["id"]}, dx=-1.0 * k_px, dy=0, steps=8)
        tl = b.call("studio.get_timeline_state")
        check("range end marker dragged (~1 s earlier)", tl["range"][1] < tl["duration"] - 0.8, tl["range"])
        b.call("studio.click_control", selector={"label": "Auto-key", "panel": "FBAnimDock"})
        b.call("studio.set_value", selector={"label": "Current frame"}, value=30)
        nk = len(b.call("studio.get_timeline_state")["timeline"]["tracks"])
        b.call("studio.click_control", selector={"label": "Face", "panel": "FBWorkspaces"})
        b.call("studio.click_control", selector={"label": "Facial", "panel": "FBModifyDock", "role": "tab"})
        b.call("studio.click_control", selector={"label": "Modify", "panel": "FBModifyDock", "role": "tab"})
        b.call("studio.set_value", selector={"label": "Brow Raise (AU1+2)"}, value=0.7)
        tracks = b.call("studio.get_timeline_state")["timeline"]["tracks"]
        br = next((t for t in tracks if t["id"] == "face.browRaise"), None)
        check("auto-key keyed the committed brow edit at frame 30", br is not None and any(abs(k[0] - 1.0) < 0.02 and abs(k[1] - 0.7) < 1e-3 for k in br["keys"]), br)
        b.call("studio.click_control", selector={"label": "Animation", "panel": "FBWorkspaces"})
        b.call("studio.click_control", selector={"label": "Dope Sheet", "panel": "FBAnimDock"})
        b.call("studio.capture_screenshot", name="dope_sheet_final")
        errs = b.call("studio.get_errors")["errors"]
        json.dump({"checks": checks, "pass": all(c["pass"] for c in checks), "bridge_errors": errs}, open(os.path.join(OUT, "report.json"), "w"), indent=1)
        print("PASS" if all(c["pass"] for c in checks) else "FAIL", f"{sum(c['pass'] for c in checks)}/{len(checks)}")
    finally:
        try: b.call("session.close")
        except Exception: pass
        p.terminate(); p.wait(30)


if __name__ == "__main__":
    main()
