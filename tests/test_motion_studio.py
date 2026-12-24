#!/usr/bin/env python3
"""Motion library, strips and facial muscles in the running editor, through the real panels and the typed commands:
  * a library tile puts a motion on the timeline and the body moves; a second one follows it with a cross-fade
  * dragging a strip's edge trims or loops it; split, duplicate, edit keys and undo work
  * an expression strip moves the face and lets go of it at its end
  * clearing the timeline returns the character to the pose it had before
  * pulling a muscle on the clay map moves its channels, mirrored; face.muscle does the same
-> artifacts/tests/motion_studio/report.json + captures
"""
import json, os, sys
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch
from bridge_client import BridgeError

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/motion_studio")
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:400]), flush=True)


def main():
    safe_paths.reset_output_dir(OUT, "test_motion_studio", default=True)
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    b.s.settimeout(300)
    try:
        b.call("session.open", client="motion-studio-test", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=120000)
        tlc = lambda op, **a: b.call("cmd.timeline", op=op, **a)
        nla = lambda: b.call("studio.get_timeline_state")["timeline"].get("nla", {"strips": [], "clips": []})
        chan = lambda *ids: {c["id"]: c["value"] for c in b.call("cmd.list_channels")["channels"] if c["id"] in ids}
        ev = lambda t, ids: tlc("evaluate", t=t, channels=ids)["values"]
        click = lambda label, panel="FBAnimDock", **k: b.call("studio.click_control", selector={"label": label, "panel": panel, **k})

        def tile(label):   # scroll the library until the tile is in view, then click it
            for _ in range(30):
                c = b.call("studio.find_control", selector={"label": label, "panel": "FBAnimDock"})["control"]
                if not c["clipped"]:
                    return click(label)
                x0, y0, x1, y1 = c["rect"]
                b.call("studio.scroll", x=160, y=800, notches=-1 if y1 > 850 else 1)
                b.call("studio.wait_for_idle", timeout_ms=30000)
            raise RuntimeError(label + " never came into view")

        ids = ["body.j1.x", "body.j2.x", "body.j16.z", "body.j17.z", "body.j18.x"]
        rest = chan(*ids)
        lib = tlc("list_motions")
        check("the library lists motions and expressions", len(lib["motions"]) >= 18 and len(lib["expressions"]) >= 30, {k: len(v) for k, v in lib.items() if isinstance(v, list)})
        click("Animation", "FBWorkspaces")
        click("Timeline")
        tile("motion:Walk (procedural)")
        st = nla()
        check("a library tile places a strip that lasts at least 3 s", len(st["strips"]) == 1 and st["strips"][0]["repeats"] >= 3, st["strips"])
        tlc("pause")
        a, c = ev(0.2, ids), ev(0.6, ids)
        check("the strip moves the legs", abs(a["body.j1.x"] - c["body.j1.x"]) > 10, {"a": a, "c": c})
        tlc("set_time", t=0.5)
        tile("motion:Wave")
        st = nla()["strips"]
        check("a second motion follows in the same lane and cross-fades", len(st) == 2 and st[1]["layer"] == st[0]["layer"] and 2.4 < st[1]["start"] < 3.6, st)
        b.call("studio.capture_screenshot", name="timeline_strips")
        h = b.call("studio.find_control", selector={"label": "trim:1"})["control"]
        n0 = tlc("set_strip", strip=1)["end"]
        b.call("studio.drag_control", selector={"id": h["id"]}, dx=-60, dy=0, steps=8)
        s1 = nla()["strips"][1]
        e1 = tlc("set_strip", strip=1)["end"]
        check("dragging the right edge trims the strip", e1 < n0 - 0.1 and s1["clip_out"] > 0, {"before": n0, "after": e1, "strip": s1})
        b.call("studio.undo")
        check("undo restores the trim", abs(tlc("set_strip", strip=1)["end"] - n0) < 0.05, nla()["strips"][1])
        s0 = nla()["strips"][0]
        t = round(s0["start"] + 1.0, 2)
        want = ev(t + 0.4, ids)
        r = tlc("split_strip", strip=0, t=t)
        got = ev(t + 0.4, ids)
        check("split leaves the motion as it was", r["strips"] >= 3 and all(abs(want[i] - got[i]) < 0.1 for i in ids), {"want": want, "got": got})
        try:
            tlc("add_motion", name="No such motion")
            check("an unknown motion is refused", False)
        except BridgeError as e:
            check("an unknown motion is refused", "UNKNOWN_MOTION" in str(e), str(e))
        name = lib["expressions"][0]["name"]
        r = tlc("add_expression", name=name, t=1.0)
        face = [c["id"] for c in b.call("cmd.list_channels")["channels"] if c["group"] in ("Face", "Eyes", "FACS")]
        mid = {k: v for k, v in ev(2.0, face).items() if v}
        end = {k: v for k, v in ev(r["end"] + 0.5, face).items() if v}
        check("an expression strip moves the face and lets go afterwards", bool(mid) and not any(abs(v) > 1e-3 for v in end.values()), {"mid": mid, "end": end})
        tlc("unpack_strip", strip=0)
        check("edit keys turns a strip into keys", len(b.call("studio.get_timeline_state")["timeline"]["tracks"]) > 20)
        click("Dope Sheet")
        b.call("studio.capture_screenshot", name="dope_sheet")
        tlc("clear")
        back = chan(*ids)
        check("clearing returns the pose from before", all(abs(back[i] - rest[i]) < 1e-3 for i in ids), {"rest": rest, "back": back})
        click("Motion Graph")
        b.call("studio.wait_for_idle", timeout_ms=30000)
        b.call("studio.capture_screenshot", name="motion_graph")
        click("To timeline")
        st = nla()["strips"]
        check("the motion graph can be recorded to the timeline", len(st) == 1 and abs(tlc("set_strip", strip=0)["end"] - 8.0) < 0.1, st)
        tlc("clear")
        # ---- facial muscles
        click("Face", "FBWorkspaces")
        click("Facial", "FBModifyDock", role="tab")
        click("Muscle", "FBModifyDock", role="tab")
        c = b.call("studio.find_control", selector={"label": "muscle:Mouth corner L"})["control"]
        b.call("studio.drag_control", selector={"id": c["id"]}, dx=0, dy=-60, steps=8)
        v = chan("facs.2", "facs.3", "face.smile")
        check("pulling a mouth corner up smiles on both sides", v["facs.2"] > 0.3 and abs(v["facs.2"] - v["facs.3"]) < 1e-4, v)
        b.call("studio.capture_screenshot", name="muscle_map")
        b.call("cmd.apply", op="face.muscle", args={"muscle": "Mouth corner L", "reset": True})
        r = b.call("cmd.apply", op="face.muscle", args={"muscle": "Jaw", "up": -0.5})
        v = chan("facs.2", "face.jaw")
        check("face.muscle resets one muscle and pulls another", v["facs.2"] == 0 and abs(v["face.jaw"] - 12.0) < 1e-3, {"v": v, "r": r})
        b.call("cmd.apply", op="face.muscle", args={"muscle": "Upper lid R", "up": -1.0, "symmetric": False})
        v = chan("face.blinkL", "face.blinkR")
        check("one side alone: only the right eye closes", v["face.blinkR"] > 0.9 and v["face.blinkL"] == 0, v)
        errs = [e for e in b.call("studio.get_errors")["errors"]
                if not (e["code"] == "UNKNOWN_MOTION" and "No such motion" in e["message"])]   # the refusal provoked above
        check("no editor errors", not errs, errs)
    finally:
        json.dump({"pass": all(c["pass"] for c in checks), "checks": checks}, open(os.path.join(OUT, "report.json"), "w"), indent=1, default=str)
        p.terminate()
    ok = sum(c["pass"] for c in checks)
    print("PASS" if ok == len(checks) else "FAIL", f"{ok}/{len(checks)}")
    return 0 if ok == len(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
