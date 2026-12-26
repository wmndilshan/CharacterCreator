#!/usr/bin/env python3
"""The refined still view (StillView.hpp, render.still_view) on the real editor: it comes in once nothing moves, looks
better than the live tier, leaves at once on any change, never shows an old picture, and the live tier comes back as it was. Also the eyes
that stay on the viewer (GazeTarget.hpp, face.look_at).

usage: test_still_view.py [character_meta.json]   (default: the face5 head of the other editor tests)"""
import json
import os
import sys
import time

import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cc_testenv
from bridge_client import Bridge, BridgeError, wait_for_socket

ROOT = cc_testenv.ROOT
OUT = os.path.join(ROOT, "artifacts", "tests", "still_view")
fails = []


def check(name, ok, detail=""):
    print(f"[{'PASS' if ok else 'FAIL'}] {name}" + (f": {detail}" if detail != "" else ""), flush=True)
    if not ok:
        fails.append(name)


def main():
    os.makedirs(OUT, exist_ok=True)
    env = dict(os.environ, FB_STILL_VIEW="1", FB_UI_LAYOUT=os.path.join(OUT, "layout.json"))
    src = ["--from-photo-meta", sys.argv[1], "--allow-research-assets"] if len(sys.argv) > 1 else ["--obj", cc_testenv.asset("heads/face5_ohp_head.obj"), "--fbh-style", "long_curly"]
    log = open(os.path.join(OUT, "app.log"), "w")
    p = cc_testenv.popen_editor([cc_testenv.editor_bin(), *src, "--bridge", "--bridge-out", OUT], env=env, stdout=log, stderr=log)
    try:
        wait_for_socket(120, pid=p.pid)
        b = Bridge()
        b.s.settimeout(120)
        b.call("session.open", client="still_view", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=120000)
        still = lambda **a: b.call("cmd.apply", op="render.still_view", args=a)

        def shot(name):
            im = Image.open(b.call("studio.capture_viewport", name=name)["file"]).convert("RGB")
            w, h = im.size
            return np.asarray(im, np.float32)[int(h * .12):int(h * .9), int(w * .15):int(w * .85)]   # without the tool bars

        def refined(limit=25.0):   # polling is a command too: ask rarely, or the view is never left alone
            t0 = time.time()
            while time.time() - t0 < limit:
                time.sleep(1.5)
                if still_state()["refined"]:
                    return True
            return False

        def still_state():
            return b.call("studio.get_state")["state"]["still_view"]
        diff = lambda x, y: float(np.abs(x - y).mean())

        still(on=False)
        time.sleep(1.5)
        off = still_state()
        live = shot("live")
        check("off: never refined", not off["refined"] and off["refines"] == 0, off)
        still(on=True)
        ok = refined()
        s1 = still_state()
        check("comes in when nothing moves", ok, s1)
        fine = shot("refined")
        check("it is another, finer picture", diff(live, fine) > 0.3, round(diff(live, fine), 3))
        time.sleep(3.0)
        s2 = still_state()
        check("drawn once, then kept", s2["refined"] and s2["refines"] == s1["refines"], s2)
        check("the kept picture does not drift", diff(fine, shot("kept")) < 0.01)

        # a change the scene hash sees (camera), one that comes only as a command (hair colour), one of the face
        cam = b.call("studio.get_state")["state"]["camera"]
        for name, change in (
                ("camera", lambda: b.call("cmd.camera", yaw=cam["yaw"] + 25)),
                ("lighting", lambda: b.call("cmd.apply", op="render.lighting", args={"name": "Studio Key"})),
                ("expression", lambda: b.call("cmd.set_channel", values=[{"id": "face.jaw", "value": 14.0}]))):
            before = shot("before_" + name)
            try:
                change()
            except BridgeError as e:
                check(name + ": the command works", False, str(e)); continue
            time.sleep(0.1)
            now = shot("during_" + name)
            check(name + ": shown at once", diff(before, now) > 0.2, round(diff(before, now), 3))
            check(name + ": refined again", refined())
            check(name + ": not the old picture", diff(before, shot("after_" + name)) > 0.2)
        still(on=False)
        b.call("cmd.camera", yaw=cam["yaw"])
        time.sleep(1.0)
        q = b.call("studio.get_state")["state"]["hair"]["quality"]
        check("the live tier is as before", q == 0 and not still_state()["refined"], q)
        # eyes on the viewer (face.look_at): they follow the camera, look ahead when it is behind the head, and let go
        def gaze(yaw):
            b.call("cmd.camera", yaw=yaw, pitch=0.0)
            time.sleep(1.2)
            return b.call("studio.get_state")["state"]["expr"]["eyeYaw"]
        b.call("cmd.set_channel", values=[{"id": "gaze.yaw", "value": 5.0}])
        b.call("cmd.apply", op="face.look_at", args={"target": "viewer"})
        g = [gaze(y) for y in (-18, 18, 180)]
        check("the eyes follow the viewer", g[0] < -12 and g[1] > 12, g)
        check("nobody looks behind the own back", abs(g[2]) < 1.0, g[2])
        b.call("cmd.apply", op="face.look_at", args={"target": "off"})
        g = gaze(18)
        check("the gaze from before comes back", abs(g - 5.0) < 0.1, g)
        try:
            still(on="yes")
            check("bad argument refused", False)
        except BridgeError:
            check("bad argument refused", True)
        b.call("session.close")
    finally:
        p.terminate()
        p.wait(60)
    print(json.dumps({"failed": fails}))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
