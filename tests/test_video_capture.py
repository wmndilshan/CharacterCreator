#!/usr/bin/env python3
"""Video capture in the running editor (the Animation library's Video tab, after RGB MoCap's flow):
  * a video path, a take name and a trim are entered in the tab; Track Video makes a take and puts it on the timeline
  * the take is a library motion ("Video: <name>", category Captured) and the strip moves the body
  * the reference panel shows the tracked video at the playhead; the take card can be dragged onto the lanes
  * body.motion.track_video does the same for the agent and refuses a missing file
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
        strips = []
        while time.time() - t0 < 300 and not strips:
            time.sleep(2)
            strips = [s for s in nla()["strips"] if s["name"] == "Video: test_walk"]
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
        r = b.call("cmd.apply", op="body.motion.track_video", args={"video_path": VIDEO, "name": "test_walk_b", "start": 0.5, "end": 1.5}, timeout_ms=300000)
        check("body.motion.track_video registers a take", r.get("motion") == "Video: test_walk_b" and r.get("tracked_ratio", 0) > 0.8 and 0.8 < r.get("duration", 0) < 1.2, r)
        r2 = tlc("add_motion", name="Video: test_walk_b", t=6.0)
        check("the agent's take goes on the timeline by name", r2.get("name") == "Video: test_walk_b", r2)
    finally:
        json.dump({"pass": all(c["pass"] for c in checks), "checks": checks, "video": os.path.basename(VIDEO)},
                  open(os.path.join(OUT, "report.json"), "w"), indent=1, default=str)
        p.terminate()
    ok = sum(c["pass"] for c in checks)
    print("PASS" if ok == len(checks) else "FAIL", f"{ok}/{len(checks)}")
    return 0 if ok == len(checks) else 1

if __name__ == "__main__":
    sys.exit(main())
