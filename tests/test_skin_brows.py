#!/usr/bin/env python3
"""The generated skin and the strand brows on the real editor: skin.look, the marks and the photograph switch, brow
sliders with and without the photo's brow map, and a project save and load.

usage: test_skin_brows.py [character_meta.json]   (a build made or upgraded by pipeline/skin_generate.py; without it the
face5 head is used and only the parts that need no photograph are checked)"""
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
OUT = os.path.join(ROOT, "artifacts", "tests", "skin_brows")
fails = []


def check(name, ok, detail=""):
    print(f"[{'PASS' if ok else 'FAIL'}] {name}" + (f": {detail}" if detail != "" else ""), flush=True)
    if not ok:
        fails.append(name)


def main():
    os.makedirs(OUT, exist_ok=True)
    photo = len(sys.argv) > 1
    src = ["--from-photo-meta", sys.argv[1], "--allow-research-assets"] if photo else ["--obj", cc_testenv.asset("heads/face5_ohp_head.obj"), "--fbh-style", "long_curly"]
    env = dict(os.environ, FB_STILL_VIEW="0", FB_UI_LAYOUT=os.path.join(OUT, "layout.json"))
    log = open(os.path.join(OUT, "app.log"), "w")
    p = cc_testenv.popen_editor([cc_testenv.editor_bin(), *src, "--bridge", "--bridge-out", OUT], env=env, stdout=log, stderr=log)
    try:
        wait_for_socket(120, pid=p.pid)
        b = Bridge()
        b.s.settimeout(120)
        b.call("session.open", client="skin_brows", lock_input=True)
        do = lambda op, **a: b.call("cmd.apply", op=op, args=a)
        idle = lambda: b.call("studio.wait_for_idle", timeout_ms=120000)
        fields = lambda: {f["name"]: f for f in b.call("cmd.catalog")["skin_fields"]}
        idle()
        b.call("cmd.camera", view="face")
        t = b.call("studio.get_state")["state"]["camera"]["target"]
        b.call("cmd.camera", yaw=0, pitch=0, dist=0.45, fov=26, target=[t[0], t[1] + 0.01, t[2]])

        def shot(name):
            idle()
            time.sleep(0.4)
            im = Image.open(b.call("studio.capture_viewport", name=name)["file"]).convert("RGB")
            w, h = im.size
            return np.asarray(im, np.float32)[int(h * .12):int(h * .9), int(w * .15):int(w * .85)]

        diff = lambda x, y: float(np.abs(x - y).mean())

        def refused(code, op, **a):
            try:
                do(op, **a)
            except BridgeError as e:
                return code in str(e)
            return False

        base = shot("base")
        noise = diff(base, shot("base2"))
        do("skin.look", values={"melanin": 0.3, "oiliness": 0.8})
        check("skin.look changes the skin", diff(base, shot("darker")) > noise + 0.5, round(diff(base, shot("darker")), 2))
        check("skin.look reads back", abs(fields()["melanin"]["value"] - 0.3) < 1e-4)
        check("a wrong name is refused", refused("UNKNOWN_FIELD", "skin.look", values={"nope": 1}))
        warm = fields()["warmth"]["value"]
        check("a value out of range is refused, nothing half applied",
              refused("OUT_OF_RANGE", "skin.look", values={"warmth": 0.2, "melanin": 9}) and fields()["warmth"]["value"] == warm)
        b.call("studio.undo")
        idle()
        check("undo", abs(fields()["melanin"]["value"]) < 1e-4, fields()["melanin"]["value"])

        # both brows are drawn: hiding them changes the two halves of the picture alike
        start = shot("brows")
        do("face.brow", values={"brow.density": 0.3})
        thin = shot("brows_thin")
        half = start.shape[1] // 2
        l, r = diff(start[:, :half], thin[:, :half]), diff(start[:, half:], thin[:, half:])
        check("density thins both brows", min(l, r) > max(0.05, 3 * noise) and 0.3 < l / max(r, 1e-6) < 3.3, [round(l, 3), round(r, 3)])
        do("face.brow", values={"brow.density": 1.0})
        for k, v in (("strays", 1.0), ("photoShape", 0.0), ("curve", 1.0), ("lift", 1.0), ("eumelanin", 1.0)):
            before = shot("b0")
            do("face.brow", values={"brow." + k: v})
            d = diff(before, shot("brow_" + k))
            check(f"brow.{k}", d > 2 * noise + 0.003 or (k in ("photoShape", "strays") and not photo), round(d, 4))

        if not photo:
            check("photo fields are refused without photographs", refused("UNAVAILABLE", "skin.look", values={"photo_marks": 1.0}))
        else:
            do("face.brow", values={"brow.photoShape": 1.0, "brow.eumelanin": 8.0})
            shot("settle")
            clean = shot("marks1")
            do("skin.look", values={"photo_marks": 0.0})
            none = shot("marks0")
            check("marks can be removed, and nothing else changes", noise + 0.0005 < diff(clean, none) < 0.6, round(diff(clean, none), 4))
            do("skin.look", values={"photo_marks": 1.0, "photo_skin": 1.0})
            ph = shot("photo")
            check("the photograph as skin", diff(clean, ph) > 1.0, round(diff(clean, ph), 2))
            do("skin.look", values={"photo_skin": 0.0})
            do("face.brow", values={"brow.photoShape": 1.0})
            back = shot("clean_again")
            check("and the generated skin again", diff(clean, back) < 0.1, round(diff(clean, back), 3))
            do("skin.look", values={"photo_marks": 0.5})
            want = shot("saved")
            proj = os.path.join(OUT, "project")
            b.call("studio.save_project", dir=proj, timeout_ms=120000)
            do("skin.look", values={"photo_marks": 2.0, "melanin": -0.4})
            b.call("studio.load_project", dir=proj, timeout_ms=120000)
            idle()
            f = fields()
            check("save and load keep the skin", abs(f["photo_marks"]["value"] - 0.5) < 1e-3 and abs(f["melanin"]["value"]) < 1e-3)
            b.call("cmd.camera", yaw=0, pitch=0, dist=0.45, fov=26, target=[t[0], t[1] + 0.01, t[2]])
            got = shot("loaded")
            check("the loaded head looks the same", diff(want, got) < 1.5, round(diff(want, got), 3))
        b.call("session.close")
    finally:
        p.terminate()
        p.wait(60)
    print(json.dumps({"failed": fails}))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
