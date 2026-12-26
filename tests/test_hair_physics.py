#!/usr/bin/env python3
"""Hair physics on the real editor (HairPhysics.hpp, FBHairStudio.cpp, the Hair physics panel): the typed command, wrong input,
wind and push, going to sleep, the head staying on a running body, long hair staying on the clothes, save and load, the panel
with the mouse. The motion itself is measured by tests/native/hair_motion_test.cpp.

usage: test_hair_physics.py [character_meta.json]   (default: the face5 head)"""
import json
import os
import sys
import time

import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cc_testenv
from bridge_client import Bridge, BridgeError, wait_for_socket

OUT = os.path.join(cc_testenv.ROOT, "artifacts", "tests", "hair_physics")
metas = [a for a in sys.argv[1:] if a.endswith(".json")]
fails = []


def check(name, ok, detail=""):
    print(f"[{'PASS' if ok else 'FAIL'}] {name}" + (f": {detail}" if detail != "" else ""), flush=True)
    if not ok:
        fails.append(name)


def main():
    os.makedirs(OUT, exist_ok=True)
    src = ["--from-photo-meta", metas[0], "--allow-research-assets"] if metas else ["--obj", cc_testenv.asset("heads/face5_ohp_head.obj"), "--fbh-style", "long_straight_layered"]
    env = dict(os.environ, FB_STILL_VIEW="0", FB_UI_LAYOUT=os.path.join(OUT, "layout.json"))
    env.pop("FB_HAIR_PHYSICS", None)
    log = open(os.path.join(OUT, "app.log"), "w")
    p = cc_testenv.popen_editor([cc_testenv.editor_bin(), *src, "--body", "--body-cam", "0", "--bridge", "--bridge-out", OUT], env=env, stdout=log, stderr=log)
    try:
        wait_for_socket(120, pid=p.pid)
        b = Bridge()
        b.s.settimeout(120)
        b.call("session.open", client="hair_physics", lock_input=True)
        run(b)
        b.call("session.close")
    finally:
        p.terminate()
        p.wait(30)
    text = open(os.path.join(OUT, "app.log")).read()
    check("no shader or GL errors", not any(w in text for w in ("ERROR::", "GL_INVALID", "): error:", "link failed")), [l for l in text.splitlines() if "rror" in l][:3])
    print("FAILED: " + ", ".join(fails) if fails else "all passed")
    return bool(fails)


def run(b):
    do = lambda op, **a: b.call("cmd.apply", op=op, args=a)
    hp = lambda **a: do("hair.physics", **a)["after"]
    idle = lambda: b.call("studio.wait_for_idle", timeout_ms=120000)

    def shot(name):
        return np.asarray(Image.open(b.call("studio.capture_viewport", name=name)["file"]).convert("RGB"), np.float32)
    diff = lambda x, y: float(np.abs(x - y).mean())

    def sleeps(seconds=12):
        t0 = time.time()
        while time.time() - t0 < seconds:
            if hp_read()["asleep"]:
                return round(time.time() - t0, 1)
            time.sleep(0.2)
        return None
    # reading must not wake the hair
    hp_read = lambda: b.call("studio.get_state")["state"]["hair"]["dynamics"]

    idle()
    do("hair.style", style="long_straight_layered")
    idle()
    s = hp()
    check("on by default, natural", s["on"] and s["preset"] == "natural", s["preset"])
    do("body.enable", on=False)
    idle()
    b.call("cmd.camera", view="face")
    b.call("cmd.camera", yaw=150, pitch=3, dist=1.1, fov=34)
    idle()
    check("asleep when nothing moves", sleeps() is not None)

    # ---- wrong input changes nothing
    keep = lambda: json.dumps({k: v for k, v in hp().items() if k not in ("asleep", "step_ms")}, sort_keys=True)
    before = keep()
    for name, a in (("unknown preset", {"preset": "steel"}), ("too much hold", {"hold": 9}), ("text for a number", {"swing": "big"}), ("wind not an object", {"wind": 3}),
                    ("wind too strong", {"wind": {"speed": 90}}), ("push of two numbers", {"push": [1, 2]}), ("one good and one bad value", {"weight": 2.0, "air": -4})):
        try:
            hp(**a)
            check("refused: " + name, False, "accepted")
        except BridgeError as e:
            check("refused: " + name, keep() == before, str(e)[:90])

    # ---- wind, push, sleep
    sleeps()
    rest = shot("rest")
    s = hp(wind={"speed": 5, "direction_deg": 90, "gusts": 0.2})
    time.sleep(2.0)
    windy = shot("wind")
    check("wind moves the hair", diff(rest, windy) > 0.5 and s["wind"]["speed"] == 5, round(diff(rest, windy), 2))
    check("awake in the wind", not hp_read()["asleep"])
    do("hair.wind", on=False)
    s = hp()
    check("wind off leaves physics on", s["on"] and s["wind"]["speed"] == 0)
    t = sleeps()
    back = shot("after_wind")
    check("comes back and sleeps", t is not None and diff(rest, back) < 0.35 * diff(rest, windy), [t, round(diff(rest, back), 2)])
    hp(push=[1.6, 0.2, 0])
    time.sleep(0.35)
    pushed = shot("pushed")
    check("a push moves it", diff(back, pushed) > 0.2, round(diff(back, pushed), 2))
    check("and it settles again", sleeps() is not None)
    s = hp(preset="gel", together=0.2)
    check("preset plus one own value", s["preset"] == "custom" and abs(s["hold"] - 2.8) < 1e-3 and abs(s["together"] - 0.2) < 1e-3, s["preset"])

    # ---- save and load
    d = os.path.join(OUT, "project")
    b.call("studio.save_project", dir=d)
    hp(preset="natural")
    b.call("studio.load_project", dir=d)
    idle()
    s = hp()
    check("saved with the project", abs(s["hold"] - 2.8) < 1e-3 and abs(s["together"] - 0.2) < 1e-3, [s["hold"], s["together"]])
    hp(preset="natural")

    # ---- a running body: the head stays on the neck, the hair on the shirt
    do("body.enable", on=True)
    do("hair.style", style="long_straight_layered")
    idle()
    b.call("cmd.camera", view="face")
    c = b.call("studio.get_state")["state"]["camera"]["target"]
    b.call("cmd.camera", yaw=0, pitch=0, dist=1.6, fov=34, target=[c[0], c[1] - 0.15, c[2]])
    do("body.motion", name="Run", play=True)
    time.sleep(1.2)
    gaps = []
    for i in range(8):   # straight down from the chin: skin, then cloth, and never the backdrop in between
        time.sleep(0.23)
        im = shot(f"run{i}")
        h, w, _ = im.shape
        mid = im[int(h * .1):int(h * .85), int(w * .52) - 60:int(w * .52) + 60]
        skin = (mid[..., 0] > 110) & (mid[..., 0] > mid[..., 2] * 1.35)
        cols = np.where(skin.sum(0) > 25)[0]
        if not len(cols):
            continue
        x = int(np.median(cols))
        line = mid[:, x]
        last = int(np.where(skin[:, x])[0].max())
        below = line[last + 3:last + 60].max(1)
        gaps.append(int((below < 40).sum()))
    check("the head stays on the running body", len(gaps) >= 5 and max(gaps) < 12, gaps)
    do("body.motion", name="Idle (breathing)", play=False)
    b.call("cmd.camera", view="face")

    # ---- the panel
    def click(**sel):
        for k in range(16):
            try:
                return b.call("studio.click_control", selector=sel)
            except BridgeError as e:
                if ("NOT_FOUND" not in str(e) and "CLIPPED" not in str(e)) or k == 15:
                    raise
                b.call("studio.scroll", x=1100, y=600, notches=40 if k == 8 else -4)

    def press(name, label, ok):
        try:
            click(label=label)
            time.sleep(0.3)
            r = ok()
            check(name, bool(r), r)
        except BridgeError as e:
            check(name, False, str(e)[:160])
    click(label="Hair", panel="FBModifyDock", role="tab")
    idle()
    press("panel: Wet", "Wet", lambda: hp()["preset"] == "wet")
    press("panel: Natural", "Natural", lambda: hp()["preset"] == "natural")
    press("panel: off", "Hair moves with the head and body", lambda: not hp()["on"])
    press("panel: on", "Hair moves with the head and body", lambda: hp()["on"])
    sleeps()
    press("panel: push button", "Left", lambda: not hp_read()["asleep"])
    b.call("studio.capture_screenshot", name="panel")
    hp(preset="natural")


if __name__ == "__main__":
    sys.exit(main())
