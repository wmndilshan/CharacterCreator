#!/usr/bin/env python3
"""Demonstration (not a test): the motion-capture workflow in the running editor, captured step by step and stitched into
artifacts/demos/mocap_workflow/workflow.mp4. Uses an existing take (default test_walk: track one first, e.g. with
tests/test_video_capture.py or the Video tab). Steps: Video tab -> take on the timeline beside the reference video ->
the quality strip and edits under CORRECT -> Solve Again -> where the take's up came from -> the strip in the Dope Sheet, Graph Editor and NLA.
"""
import os, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch
from bridge_client import BridgeError

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/demos/mocap_workflow")
TAKE = os.environ.get("FB_DEMO_TAKE", "test_walk")


def main():
    import cv2
    if not os.path.isfile(os.path.join(ROOT, "artifacts/motion/takes", TAKE, "take.json")):
        print(f"skip: no take {TAKE}")
        return 0
    safe_paths.reset_output_dir(OUT, "demo_mocap_workflow", default=True)
    os.makedirs(OUT, exist_ok=True)
    import shutil
    take_dir = os.path.join(ROOT, "artifacts/motion/takes", TAKE)
    keep = os.path.join(OUT, "take_backup")   # the demo adds an edit and solves again: the take is restored afterwards
    shutil.copytree(take_dir, keep, ignore=shutil.ignore_patterns("frames"))
    p, b = launch(OUT)
    b.s.settimeout(400)
    shots = []

    def shot(name, caption):
        b.call("studio.wait_for_idle", timeout_ms=60000)
        b.call("studio.capture_screenshot", name=name)
        shots.append((name, caption))

    def scroll_to(label):
        for _ in range(30):
            try:
                c = b.call("studio.find_control", selector={"label": label})["control"]
                if not c["clipped"]:
                    return c
            except BridgeError:
                pass
            b.call("studio.scroll", x=180, y=800, notches=-2)
            b.call("studio.wait_for_idle", timeout_ms=30000)
        return None

    try:
        b.call("session.open", client="mocap-demo", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=120000)
        click = lambda label, panel="FBAnimDock": b.call("studio.click_control", selector={"label": label, "panel": panel})
        tlc = lambda op, **a: b.call("cmd.timeline", op=op, **a)
        click("Animation", "FBWorkspaces")
        click("Timeline")
        click("Video capture")
        shot("video_tab", "1  Video tab: track a video in the background (the editor stays usable)")
        r = tlc("add_motion", name=f"Video: {TAKE}")
        tlc("pause")
        tlc("set_time", t=r["start"] + 0.8)
        shot("on_timeline", "2  The take is a strip; the tracked video plays beside the character")
        scroll_to("Take quality strip")
        shot("quality_strip", "3  CORRECT: per-frame fit to the video (green good, red poor), foot contacts (blue), edits")
        scroll_to("Add Edit")
        b.call("studio.set_value", selector={"label": "Edit from"}, value=0.5)
        b.call("studio.set_value", selector={"label": "Edit to"}, value=0.9)
        click("Add Edit")
        shot("edit_added", "4  An edit over a time range (here: ignore the head 0.5-0.9 s); remove it to undo")
        scroll_to("Solve Again")
        click("Solve Again")
        t0 = time.time()
        while time.time() - t0 < 300:
            time.sleep(1)
            if not b.call("cmd.apply", op="body.motion.track_status", args={}).get("running"):
                break
        shot("solved", "5  Solve Again: the saved tracking is fitted again with the edits; placed strips update")
        b.call("studio.scroll", x=180, y=800, notches=20)   # it sits above the strip: back up, then down to it
        scroll_to("Take up source")
        shot("up_source", "6  Where the take's up came from (the lifter's gravity, or a range marked Stands upright)")
        for tab, cap in (("Dope Sheet", "7  The take's keys in the Dope Sheet"), ("Graph Editor", "8  ... and its curves in the Graph Editor"),
                         ("NLA", "9  ... a strip in the NLA: trim, loop, cross-fade, blend")):
            try:
                click(tab)
                shot(tab.lower().replace(" ", "_"), cap)
            except BridgeError as e:
                print("skip", tab, e)
    finally:
        p.terminate()
        p.wait(30)
        for f in os.listdir(keep):
            shutil.copy2(os.path.join(keep, f), os.path.join(take_dir, f))
    # stitch: each step 2.5 s with its caption
    import glob
    files = {os.path.basename(f)[5:-4]: f for f in glob.glob(os.path.join(OUT, "captures", "*.png"))}   # NNNN_<name>.png
    frames = [(cv2.imread(files[n]), c) for n, c in shots if n in files]
    if not frames:
        print("no screenshots")
        return 1
    h, w = frames[0][0].shape[:2]
    vo = cv2.VideoWriter(os.path.join(OUT, "workflow.mp4"), cv2.VideoWriter_fourcc(*"mp4v"), 10, (w, h))
    for im, cap in frames:
        im = cv2.resize(im, (w, h))
        cv2.rectangle(im, (0, h - 44), (w, h), (20, 20, 24), -1)
        cv2.putText(im, cap, (14, h - 15), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (235, 235, 235), 2, cv2.LINE_AA)
        for _ in range(25):
            vo.write(im)
    vo.release()
    print(os.path.join(OUT, "workflow.mp4"), len(frames), "steps")
    return 0


if __name__ == "__main__":
    sys.exit(main())
