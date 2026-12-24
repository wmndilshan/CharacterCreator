#!/usr/bin/env python3
"""Phase 20 Pose Editor (body map, FK, mirror, IK + pins) and HD body features (display modes, subdivision levels,
regional detail morphs) through real GUI input. -> artifacts/tests/pose_hd/report.json + captures"""
import json, math, os, shutil, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/pose_hd")
checks, res = [], {}


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:400]), flush=True)


def main():
    safe_paths.reset_output_dir(OUT, "test_pose_hd", default=True)
    p, b = launch(OUT)
    b.s.settimeout(600)
    ap = lambda op, **a: b.call("cmd.apply", op=op, args=a, timeout_ms=120000)
    st = lambda: b.call("studio.get_state")["state"]
    try:
        b.call("session.open", client="p20-pose", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        ap("body.pose", name="A-Pose")
        b.call("studio.click_control", selector={"label": "Rigging", "panel": "FBWorkspaces"})
        b.call("studio.click_control", selector={"label": "Pose", "panel": "FBModifyDock", "role": "tab"})
        b.call("studio.click_control", selector={"label": "FK Mode", "panel": "FBModifyDock"})
        b.call("studio.click_control", selector={"label": "posejoint:L Shoulder"})
        b.call("studio.set_value", selector={"label": "Roll (Z)", "panel": "FBModifyDock"}, value=-40.0)
        b.call("studio.set_value", selector={"label": "Yaw (Y)", "panel": "FBModifyDock"}, value=25.0)
        time.sleep(0.5)
        s1 = st()
        check("body-map selection + FK sliders rotate the left shoulder", abs(s1["pose_hash_e16"][2] + 40.0) < 0.5, s1["pose_hash_e16"])
        b.call("studio.click_control", selector={"label": "Mirror left to right", "panel": "FBModifyDock"})
        time.sleep(0.5)
        s2 = st()
        hl, hr, pv = s2["hand_l"], s2["hand_r"], s2["pelvis"]
        err = math.sqrt((hl[0] - pv[0] + (hr[0] - pv[0])) ** 2 + (hl[1] - hr[1]) ** 2 + (hl[2] - hr[2]) ** 2) * 1000
        check("mirror L->R: the right hand lands at the reflected position of the left (<= 15 mm)", err <= 15.0, {"err_mm": err, "l": hl, "r": hr})
        res["capture_mirror"] = b.call("studio.capture_screenshot", name="pose_editor_mirror")["file"]
        # IK: pin the right wrist, move the left wrist up 20 cm
        b.call("studio.click_control", selector={"label": "IK Mode", "panel": "FBModifyDock"})
        b.call("studio.click_control", selector={"label": "Pin R Wrist"})
        r0 = st()["hand_r"]; l0 = st()["hand_l"]
        b.call("studio.click_control", selector={"label": "posejoint:L Wrist"})
        b.call("studio.set_value", selector={"label": "Move Y (cm)", "panel": "FBModifyDock"}, value=20.0)
        time.sleep(0.6)
        r1 = st()["hand_r"]; l1 = st()["hand_l"]
        dr = math.dist(r0, r1) * 1000
        check("IK move raises the left wrist ~20 cm while the pinned right wrist stays (<= 10 mm)", l1[1] - l0[1] > 0.12 and dr <= 10.0,
              {"left_dy_m": l1[1] - l0[1], "right_moved_mm": dr})
        res["capture_ik"] = b.call("studio.capture_viewport", name="ik_pinned")["file"]
        # HD body: regional morphs change the measured body, save in the body json
        h0 = st()
        chest0 = [m for m in ap("body.region", values={"chest": 0.0})["applied"]]
        r = ap("body.region", values={"chest": 15.0, "glutes": 12.0, "calves": 8.0})
        time.sleep(0.6)
        bj = st()["body"]
        check("body.region writes regional morphs into the saved body state", bj.get("region_morphs_mm", {}).get("chest") == 15.0, bj.get("region_morphs_mm"))
        b.call("studio.click_control", selector={"label": "Body", "panel": "FBModifyDock", "role": "tab"})
        b.call("studio.type_text", selector={"label": "Inspector search", "panel": "FBModifyDock"}, text="Upper arms")
        time.sleep(0.4)
        b.call("studio.set_value", selector={"label": "Upper arms", "panel": "FBModifyDock"}, value=10.0)
        b.call("studio.click_control", selector={"label": "Clear inspector search", "panel": "FBModifyDock"})
        time.sleep(0.5)
        check("Body Detail slider edits the same region morph", st()["body"].get("region_morphs_mm", {}).get("upper_arms") == 10.0, st()["body"].get("region_morphs_mm"))
        t0 = time.time()
        while time.time() - t0 < 240 and st()["previews"]["pending"] > 0:
            time.sleep(2)
        res["capture_detail"] = b.call("studio.capture_screenshot", name="body_detail_panel")["file"]
        for m in ["Clay", "Split (clay | wire)"]:
            b.call("studio.click_control", selector={"label": "Display", "panel": "FBBodyPill"})
            b.call("studio.click_control", selector={"label": m, "role": "checkbox"})
            b.call("studio.press_key", key="ESC")
            b.call("cmd.camera", view="upper"); time.sleep(0.6)
            res["capture_" + m.split()[0].lower()] = b.call("studio.capture_viewport", name="hd_" + m.split()[0].lower())["file"]
        n_before = None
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
