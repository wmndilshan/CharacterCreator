#!/usr/bin/env python3
"""Video capture in the running editor (the Animation library's Video tab, after RGB MoCap's flow):
  * a video path, a take name and a trim are entered in the tab; Track Video makes a take and puts it on the timeline
  * the take is a library motion ("Video: <name>", category Captured) and the strip moves the body
  * the reference panel shows the tracked video at the playhead; the take card can be dragged onto the lanes
  * tracking runs in the background: the editor answers while it runs and shows its progress
  * body.motion.track_video does the same for the agent (it returns at once; body.motion.track_status reports progress and
    the result) and refuses a missing file
  * corrections (lean, in place) update the take's strips at once; Solve Again / resolve_take re-fits the saved tracking;
    Delete Take removes the take folder
Needs a video with one person: FB_TEST_VIDEO, else RGB MoCap's sample at D:/toyxyz_RGBMocap (never committed here).
Skips (exit 0) when there is none.   -> artifacts/tests/video_capture/report.json + captures
"""
import json, os, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch
from bridge_client import BridgeError

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/video_capture")
VIDEO = os.environ.get("FB_TEST_VIDEO", "D:/toyxyz_RGBMocap/docs/samples/walking-pad-locomotion.mp4")
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:400]), flush=True)


def wait_job(b, limit=300):
    t0 = time.time()
    while time.time() - t0 < limit:
        st = b.call("cmd.apply", op="body.motion.track_status", args={})
        if not st.get("running"):
            return st
        time.sleep(1)
    return {"timeout": True}


def main():
    if not os.path.isfile(VIDEO):
        print(f"skip: no test video at {VIDEO} (set FB_TEST_VIDEO)")
        return 0
    safe_paths.reset_output_dir(OUT, "test_video_capture", default=True)
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    b.s.settimeout(400)
    try:
        b.call("session.open", client="video-capture-test", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=120000)
        tlc = lambda op, **a: b.call("cmd.timeline", op=op, **a)
        nla = lambda: b.call("studio.get_timeline_state")["timeline"].get("nla", {"strips": [], "clips": []})
        click = lambda label, panel="FBAnimDock": b.call("studio.click_control", selector={"label": label, "panel": panel})
        ids = ["body.j1.x", "body.j2.x", "body.j16.z", "body.j17.z"]

        click("Animation", "FBWorkspaces")
        click("Timeline")
        click("Video capture")
        b.call("studio.type_text", selector={"label": "Video path"}, text=VIDEO, submit=False)
        b.call("studio.type_text", selector={"label": "Take name"}, text="test_walk", submit=False)
        b.call("studio.set_value", selector={"label": "Trim end"}, value=2.0)
        t0 = time.time()
        click("Track Video")
        strips, answers, progress = [], [], []
        while time.time() - t0 < 300 and not strips:
            time.sleep(2)
            q = time.time()
            strips = [s for s in nla()["strips"] if s["name"] == "Video: test_walk"]
            answers.append(round(time.time() - q, 2))
            if not strips:
                try:
                    progress.append(b.call("studio.find_control", selector={"label": "Video job"})["control"]["visible"])
                except BridgeError:
                    pass
        check("the editor answers while a video is tracked, with a progress bar", max(answers) < 3.0 and any(progress), {"answers_s": answers, "progress_seen": progress})
        check("Track Video makes a take and puts it on the timeline", len(strips) == 1, {"strips": nla()["strips"], "seconds": round(time.time() - t0)})
        if not strips:
            return 1
        lib = {m["name"]: m for m in tlc("list_motions")["motions"]}
        take = lib.get("Video: test_walk", {})
        check("the take is a Captured library motion as long as the trim", take.get("category") == "Captured" and 1.8 < take.get("duration", 0) < 2.2, take)
        tlc("pause")
        s = strips[0]
        a, c = tlc("evaluate", t=s["start"] + 0.2, channels=ids)["values"], tlc("evaluate", t=s["start"] + 1.0, channels=ids)["values"]
        check("the take's strip moves the legs", max(abs(a[i] - c[i]) for i in ids) > 3.0, {"a": a, "c": c})
        tlc("set_time", t=s["start"] + 1.0)
        b.call("studio.wait_for_idle", timeout_ms=30000)
        ref = b.call("studio.find_control", selector={"label": "Video reference"})["control"]
        check("the reference panel shows the tracked video", ref["rect"][2] - ref["rect"][0] > 100, ref)
        b.call("studio.capture_screenshot", name="video_tab")
        for _ in range(30):   # the take list sits below the track controls: scroll it into view
            card = b.call("studio.find_control", selector={"label": "take:test_walk"})["control"]
            if not card["clipped"]:
                break
            b.call("studio.scroll", x=180, y=800, notches=-1)
            b.call("studio.wait_for_idle", timeout_ms=30000)
        area = b.call("studio.find_control", selector={"label": "Animation editor"})["control"]
        cx, cy = (card["rect"][0] + card["rect"][2]) / 2, (card["rect"][1] + card["rect"][3]) / 2
        tx, ty = area["rect"][0] + (area["rect"][2] - area["rect"][0]) * 0.7, (area["rect"][1] + area["rect"][3]) / 2   # on the strip's lane
        b.call("studio.drag_at", x=cx, y=cy, dx=tx - cx, dy=ty - cy, steps=12)
        n = [x for x in nla()["strips"] if x["name"] == "Video: test_walk"]
        check("dragging the take card onto the lanes adds a second strip", len(n) == 2, nla()["strips"])
        b.call("studio.capture_screenshot", name="dragged_take")
        try:
            b.call("cmd.apply", op="body.motion.track_video", args={"video_path": "D:/no/such/video.mp4"})
            check("a missing video is refused", False)
        except BridgeError as e:
            check("a missing video is refused", "NOT_FOUND" in str(e), str(e))
        q = time.time()
        r = b.call("cmd.apply", op="body.motion.track_video", args={"video_path": VIDEO, "name": "test_walk_b", "start": 0.5, "end": 1.5})
        check("body.motion.track_video returns at once", r.get("started") and time.time() - q < 5.0, r)
        st = wait_job(b)
        check("body.motion.track_status reports the take", st.get("ok") and st.get("motion") == "Video: test_walk_b" and st.get("tracked_ratio", 0) > 0.8
              and 0.8 < st.get("duration", 0) < 1.2 and 0 <= st.get("fit_px", -1) < 30, st)
        r2 = tlc("add_motion", name="Video: test_walk_b", t=6.0)
        check("the agent's take goes on the timeline by name", r2.get("name") == "Video: test_walk_b", r2)

        # corrections: lean tilts the root, in place zeroes travel; the strip already placed follows
        ev = lambda ch: tlc("evaluate", t=r2["start"] + 0.5, channels=ch)["values"]
        before = ev(["body.j0.x"])["body.j0.x"]
        c = b.call("cmd.apply", op="body.motion.correct_take", args={"name": "test_walk_b", "lean_deg": 12.0, "in_place": True})
        after = ev(["body.j0.x", "body.root.x", "body.root.z"])
        check("a lean correction updates the placed strip", c.get("strips_updated", 0) >= 1 and abs(after["body.j0.x"] - before) > 6.0, {"before": before, "after": after, "r": c})
        check("in place removes the travel", abs(after["body.root.x"]) < 1e-3 and abs(after["body.root.z"]) < 1e-3, after)
        r3 = b.call("cmd.apply", op="body.motion.resolve_take", args={"name": "test_walk_b", "smooth": 0.5, "foot_lock": 0.0})
        st = wait_job(b)
        check("resolve_take solves the saved tracking again", r3.get("started") and st.get("ok") and st.get("fit_px", -1) >= 0, st)
        tj = os.path.join(ROOT, "artifacts/motion/takes/test_walk_b/take.json")
        settings = json.load(open(tj)).get("settings", {})
        check("the re-solve used the new settings", settings.get("smooth") == 0.5 and settings.get("lock") == 0.0, settings)

        # cancel: a running re-solve stops, the take stays as it was
        before_json = open(tj, encoding="utf-8").read()
        b.call("cmd.apply", op="body.motion.resolve_take", args={"name": "test_walk_b"})
        time.sleep(1.0)
        cc = b.call("cmd.apply", op="body.motion.cancel_job", args={})
        st = wait_job(b, 30)
        check("Cancel stops a running solve and keeps the take", cc.get("cancelled") and st.get("stage") == "cancelled" and not st.get("ok")
              and open(tj, encoding="utf-8").read() == before_json, {"cancel": cc, "status": st})

        # edits: time-range corrections the next solve applies; a malformed one is refused
        try:
            b.call("cmd.apply", op="body.motion.correct_take", args={"name": "test_walk_b", "edits": [{"type": "plant", "side": "middle", "start": 0, "end": 1}]})
            check("a malformed edit is refused", False)
        except BridgeError as e:
            check("a malformed edit is refused", "INVALID_PARAMS" in str(e), str(e))
        edits = [{"type": "plant", "side": "left", "start": 0.2, "end": 0.6}, {"type": "hold", "start": 0.6, "end": 0.9},
                 {"type": "ignore", "region": "arms", "start": 0.0, "end": 0.5}, {"type": "upright", "start": 0.0, "end": 0.3}]
        c = b.call("cmd.apply", op="body.motion.correct_take", args={"name": "test_walk_b", "in_place": False, "edits": edits})
        b.call("cmd.apply", op="body.motion.resolve_take", args={"name": "test_walk_b", "foot_lock": 1.0})
        st = wait_job(b)
        tk = json.load(open(tj, encoding="utf-8"))
        left = tk.get("contacts", {}).get("left", [])
        check("edits are saved with the take and solved", c.get("edits") == 4 and st.get("ok") and len(tk.get("edits", [])) == 4, {"r": c, "edits": tk.get("edits")})
        check("an upright range sets the take's up", tk.get("quality", {}).get("gravity_from") == "marked upright", tk.get("quality", {}).get("gravity_from"))
        check("a planted range becomes a foot contact", any(a <= 0.25 and z >= 0.55 for a, z in left), left)
        import numpy as np
        root = np.fromfile(os.path.join(os.path.dirname(tj), tk["root_bin"]), "<f4").reshape(-1, 3)
        a, z = round(0.6 * tk["fps"]), round(0.9 * tk["fps"])
        check("a hold range has no travel", float(np.ptp(root[a:z + 1][:, [0, 2]], 0).max()) < 1e-4, root[a:z + 1].tolist())
        check("the take records its per-frame fit", os.path.isfile(os.path.join(os.path.dirname(tj), tk.get("frame_fit", "-"))), tk.get("frame_fit"))
        c = b.call("cmd.apply", op="body.motion.correct_take", args={"name": "test_walk_b", "edits": []})
        check("edits can be removed (undo by solving again)", c.get("edits") == 0 and json.load(open(tj, encoding="utf-8")).get("edits") == [], c)

        # Delete Take (the re-solved take is the one shown under CORRECT)
        b.call("studio.wait_for_idle", timeout_ms=30000)
        ctl = None
        for _ in range(30):   # below the take list: scroll the tab until the button is in view
            try:
                ctl = b.call("studio.find_control", selector={"label": "Delete Take"})["control"]
                if not ctl["clipped"]:
                    break
            except BridgeError:
                pass
            b.call("studio.scroll", x=180, y=800, notches=-2)
            b.call("studio.wait_for_idle", timeout_ms=30000)
        b.call("studio.capture_screenshot", name="correct_panel")
        click("Delete Take")
        b.call("studio.wait_for_idle", timeout_ms=30000)
        b.call("studio.click_control", selector={"label": "Delete"})
        b.call("studio.wait_for_idle", timeout_ms=30000)
        check("Delete Take removes the take folder", not os.path.exists(tj), tj)
    finally:
        json.dump({"pass": all(c["pass"] for c in checks), "checks": checks, "video": os.path.basename(VIDEO)},
                  open(os.path.join(OUT, "report.json"), "w"), indent=1, default=str)
        p.terminate()
    ok = sum(c["pass"] for c in checks)
    print("PASS" if ok == len(checks) else "FAIL", f"{ok}/{len(checks)}")
    return 0 if ok == len(checks) else 1

if __name__ == "__main__":
    sys.exit(main())
