#!/usr/bin/env python3
"""Photographed hair in the native editor: adopted with a photo build, still editable, undoable, saved with the project, and
replaced by a chosen style. usage: test_photo_hair_editor.py <character_meta.json of a build with a hair map>"""
import json
import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bridge_inventory import launch  # noqa: E402

bad = []


def check(name, ok, detail=""):
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f"  {detail}"), flush=True)
    if not ok:
        bad.append(name)


def session(out, args):
    p, b = launch(out, args)
    b.s.settimeout(120)
    b.call("session.open", client="photo-hair", lock_input=True)

    def hair():
        b.call("studio.wait_for_idle", timeout_ms=60000)
        return b.call("studio.get_character_state")["state"]["hair"]
    return p, b, hair


def stop(p, b):
    try:
        b.call("studio.quit")
    except Exception:  # the connection closes with the editor
        pass
    try:
        p.wait(20)
    except Exception:
        p.terminate()


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    meta = Path(sys.argv[1]).resolve()
    want = json.loads(meta.read_text())["hair_photo"]["init"]["fields"]
    if not want.get("photoHair"):
        print("this build has no hair map")
        return 2
    with tempfile.TemporaryDirectory() as t:
        project = os.path.join(t, "project")
        p, b, hair = session(t, ("--from-photo-meta", str(meta), "--allow-research-assets"))
        try:
            def edit(**f):
                b.call("cmd.apply", op="hair.set", args={"values": f}, timeout_ms=60000)
                return hair()
            a = hair()
            check("photo build brings the measured hair", a["spec"]["photoHair"] == "measured" and a["visible"], a["spec"].get("photoHair"))
            check("ties found in the photos are adopted", len(a["spec"]["ties"]) == len(want.get("ties", a["spec"]["ties"])))
            c = edit(photoHairStrength=0.4)
            check("match slider value applies", abs(c["spec"]["photoHairStrength"] - 0.4) < 1e-5, c["spec"]["photoHairStrength"])
            b.call("studio.undo")
            check("undo restores the full match", abs(hair()["spec"]["photoHairStrength"] - 1.0) < 1e-5)
            c = edit(frizz=0.5)
            check("ordinary hair edits keep the measured hair", c["spec"]["photoHair"] == "measured" and abs(c["spec"]["frizz"] - 0.5) < 1e-5)
            if c["spec"]["ties"]:
                n = c["strands"]
                b.call("cmd.apply", op="hair.set_region", args={"part": {"type": "side", "offset": -0.5}}, timeout_ms=60000)
                c = hair()
                check("tied hair takes a side parting", c["spec"]["part"] == "side" and abs(c["spec"]["partOffset"] + 0.5) < 1e-5 and c["strands"] > 0.6 * n, (n, c["strands"]))
                c = edit(faceStrands=0.45, faceStrandsCm=17.0)
                check("loose strands by the face are set", abs(c["spec"]["faceStrands"] - 0.45) < 1e-5 and c["strands"] > 0.6 * n, c["strands"])
                c = edit(faceStrandsThick=0.2)
                check("their thickness is set", abs(c["spec"]["faceStrandsThick"] - 0.2) < 1e-5, c["spec"].get("faceStrandsThick"))
                was = c["spec"]["ties"][0]
                if was["kind"] == "bun":
                    b.call("cmd.apply", op="hair.ties", args={"action": "edit", "bun_shape": "fan"}, timeout_ms=60000)
                    c = hair()
                    now = c["spec"]["ties"][0]
                    check("the bun takes the fan shape and keeps the rest", now["bunFan"] and {**now, "bunFan": was["bunFan"]} == was, now)
            b.call("studio.save_project", dir=project, timeout_ms=60000)
            saved = any(want["photoHair"] in f.read_text(errors="ignore") for f in Path(project).rglob("*.json"))
            check("the project file holds the whole hair map", saved)
            before = hair()
        finally:
            stop(p, b)
        p, b, hair = session(t, ())
        try:
            b.call("studio.load_project", dir=project, timeout_ms=60000)
            c = hair()
            check("reload brings the same hair back", c["spec"] == before["spec"] and c["strands"] == before["strands"], (c["strands"], before["strands"]))
            b.call("cmd.apply", op="hair.style", args={"style": "bob_bangs"}, timeout_ms=60000)
            check("choosing a style replaces it", hair()["spec"]["photoHair"] == "")
        finally:
            stop(p, b)
    print("PASS" if not bad else f"FAILED {len(bad)}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
