#!/usr/bin/env python3
"""Every face and body control does what its name says, by hand and by command:
  * each face control moves this head's surface, near where the control belongs, on its own side, in the right direction
  * one side alone leaves the other side at rest; both sides stay equal
  * face.rig refuses unknown names and values out of range and then changes nothing
  * the zones on the character in the viewport and the rails of the control board move the same controls with the mouse
  * the panel shows the general face, which stays at rest; every area on it has its place on the character, and pointing at
    one lights the other
  * the handles of the body picker move hands, hips, chest and head; pinned feet keep their place
  * undo, keys and save / load keep all of it
-> artifacts/tests/face_rig/report.json + captures
"""
import glob, json, os, sys
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch
from bridge_client import BridgeError

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/face_rig")
checks = []

# control: (direction it moves at its high end, as signs of x outwards / y / z, None = not checked)
WHERE = {
    "brow.inner": ("brow", None, 1, None), "brow.outer": ("brow", None, 1, None), "brow.lower": ("brow", None, -1, None), "brow.height": ("brow", None, 1, None),
    "eye.close": ("eye", None, -1, None), "eye.wide": ("eye", None, 1, None), "eye.squint": ("eye", None, None, None), "eye.lowerlid": ("eye", None, 1, None),
    "nose.wrinkle": ("nose", None, 1, None), "nose.sneer": ("nose", None, 1, None), "nose.flare": ("nose", 1, None, None),
    "cheek.raise": ("cheek", None, 1, None), "cheek.puff": ("cheek", 1, None, None), "cheek.suck": ("cheek", -1, None, None), "cheek.fold": ("cheek", None, None, None),
    "mouth.smile": ("mouth", 1, 1, None), "mouth.pull": ("mouth", 1, 1, None), "mouth.frown": ("mouth", None, -1, None), "mouth.stretch": ("mouth", 1, None, None),
    "mouth.dimple": ("mouth", None, None, -1), "mouth.upper": ("mouth", None, 1, None), "mouth.lower": ("mouth", None, -1, None),
    "mouth.side": ("mouth", 1, None, None), "mouth.updown": ("mouth", None, 1, None), "mouth.wide": ("mouth", None, None, None),
    "lips.pucker": ("mouth", None, None, 1), "lips.purse": ("mouth", None, None, None), "lips.funnel": ("mouth", None, None, 1), "lips.toward": ("mouth", None, None, 1),
    "lips.press": ("mouth", None, None, None), "lips.bite": ("mouth", None, None, None), "lips.roll.upper": ("mouth", None, None, -1), "lips.roll.lower": ("mouth", None, None, -1),
    "lips.thick.upper": ("mouth", None, 1, 1), "lips.thick.lower": ("mouth", None, -1, 1),
    "jaw.open": ("jaw", None, -1, None), "jaw.side": ("jaw", 1, None, None), "jaw.forward": ("jaw", None, None, 1), "jaw.chin": ("jaw", None, 1, None),
    "tongue.out": ("jaw", None, None, None), "tongue.up": ("jaw", None, 1, None), "tongue.side": ("jaw", 1, None, None),
    "neck.tighten": ("neck", None, None, 1), "neck.swallow": ("neck", None, None, None), "ear.up": ("ear", None, 1, None),
    "eye.look.side": ("eye", None, None, None), "eye.look.up": ("eye", None, None, None), "eye.turn": ("eye", None, None, None), "eye.lift": ("eye", None, None, None),
}
# boxes in mm on the head: y range, |x| range (generous: heads differ)
BOX = {"brow": ((15, 75), (0, 50)), "eye": ((5, 45), (15, 50)), "nose": ((-40, 30), (0, 26)), "cheek": ((-70, 25), (12, 65)), "mouth": ((-85, -20), (0, 40)),
       "jaw": ((-115, -25), (0, 45)), "neck": ((-150, -80), (0, 45)), "ear": ((-40, 60), (50, 105))}


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:700]), flush=True)


def rects(b, prefix):
    names = ["Inner brow", "Outer brow L", "Outer brow R", "Upper lid L", "Upper lid R", "Cheek raiser L", "Cheek raiser R", "Nose", "Upper lip", "Mouth corner L", "Mouth corner R",
             "Lower lip", "Jaw", "Brow squeeze", "Lower lid L", "Lower lid R", "Cheek puff L", "Cheek puff R", "Chin", "Nostril L", "Nostril R", "Eye L", "Eye R", "Neck"]
    out = {}
    for n in names:
        try:
            x0, y0, x1, y1 = b.call("studio.find_control", selector={"label": prefix + n})["control"]["rect"]
            out[n] = ((x0 + x1) / 2, (y0 + y1) / 2)
        except BridgeError:
            pass
    return out


def in_face(r):
    """Positions with the middle between the eyes as origin and the eye distance as unit: the same for any face size."""
    (lx, ly), (rx, ry) = r["Eye L"], r["Eye R"]
    u = abs(lx - rx)
    return {k: ((x - (lx + rx) / 2) / u, (y - (ly + ry) / 2) / u) for k, (x, y) in r.items()}


def changed(a, b, c, half):
    """Share of the pixels in a box around c that differ between two captures."""
    from PIL import Image, ImageChops
    box = tuple(int(v) for v in (c[0] - half, c[1] - half, c[0] + half, c[1] + half))
    d = ImageChops.difference(Image.open(a).convert("RGB").crop(box), Image.open(b).convert("RGB").crop(box)).convert("L")
    h = d.histogram()
    return sum(h[12:]) / max(1, sum(h))


def main():
    safe_paths.reset_output_dir(OUT, "test_face_rig", default=True)
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    b.s.settimeout(120)
    rig = lambda **a: b.call("cmd.apply", op="face.rig", args=a)
    fc = lambda: b.call("studio.get_state")["state"]["face_controls"]
    try:
        b.call("session.open", client="face-rig-test", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=60000)
        cat = b.call("cmd.catalog")["face_controls"]
        ctl = {c["id"]: c for c in cat["controls"]}
        check("the catalogue lists the controls and the 13 wrinkle regions", len(ctl) > 70 and len(cat["wrinkles"]) == 13, len(ctl))
        bases = {i[:-2] if ctl[i]["side"] != "C" else i for i in ctl}
        check("every control is covered by this test", bases - {"mouth.together", "head.turn", "head.nod", "head.tilt"} <= set(WHERE), sorted(bases - set(WHERE)))
        # ---- where every control moves the face
        want = {i: c["hi"] for i, c in ctl.items() if i in WHERE or i[:-2] in WHERE}
        got = b.call("cmd.apply", op="face.rig.measure", args={"values": want})["measured"]
        bad, dirs, sides, res = {}, {}, {}, {}
        for i, m in got.items():
            base = i[:-2] if ctl[i]["side"] != "C" else i
            area, dx, dy, dz = WHERE[base]
            x, y, z = m["centre_mm"]
            (y0, y1), (x0, x1) = BOX[area]
            res[i] = m
            if not (0.4 < m["max_mm"] < 75) or not (y0 <= y <= y1) or (ctl[i]["side"] != "C" and not (x0 <= abs(x) <= x1)):
                bad[i] = m
            out = 1 if ctl[i]["side"] != "R" else -1
            for want_s, v in ((dx, m["direction"][0] * out), (dy, m["direction"][1]), (dz, m["direction"][2])):
                if want_s and v * want_s <= 0:
                    dirs[i] = m
            own = m["left_share"] if ctl[i]["side"] == "L" else 1 - m["left_share"]
            if ctl[i]["side"] != "C" and own < 0.85:   # the middle of a lip belongs to both sides
                sides[i] = m["left_share"]
        check("every control moves the face where it belongs", not bad, bad)
        check("... in the direction of its name", not dirs, dirs)
        check("... and a side control moves its own side only", not sides, sides)
        open(os.path.join(OUT, "controls.json"), "w").write(json.dumps(res, indent=1))
        # ---- commands
        rig(reset=True)
        rig(values={"mouth.smile.L": 0.8})
        v = fc()
        check("one side alone", abs(v["mouth.smile.L"] - 0.8) < 1e-4 and v["mouth.smile.R"] == 0, v)
        rig(values={"brow.lower": 0.6, "brow.lower.R": 0.2})
        v = fc()
        check("a name without a side sets both, then one side differs", abs(v["brow.lower.L"] - 0.6) < 1e-4 and abs(v["brow.lower.R"] - 0.2) < 1e-4, v)
        for args, code in (({"values": {"mouth.smile.L": 0.1, "no.such": 1}}, "UNKNOWN_CONTROL"), ({"values": {"mouth.smile.L": 0.1, "jaw.open": 90}}, "OUT_OF_RANGE"), ({"wrinkles": {"knee": 1}}, "UNKNOWN_REGION")):
            try:
                rig(**args); check("refuses " + code, False)
            except BridgeError as e:
                check("refuses " + code + " and changes nothing", code in str(e) and abs(fc()["mouth.smile.L"] - 0.8) < 1e-4, str(e))
        r = rig(reset=True, values={"brow.inner": 1.0, "brow.outer": 1.0})
        check("a new face wrinkles gently", 0.2 < r["wrinkles_shown"].get("forehead", 0) < 0.6, r)
        r = rig(reset=True, values={"brow.inner": 1.0, "brow.outer": 1.0}, wrinkle_auto=1.0)
        check("raised brows wrinkle the forehead", r["wrinkles_shown"].get("forehead", 0) > 0.6 and "chin" not in r["wrinkles_shown"], r)
        b.call("studio.undo"); b.call("studio.undo")
        check("undo brings the face back", abs(fc()["mouth.smile.L"] - 0.8) < 1e-3, fc()["mouth.smile.L"])
        # ---- on the face in the viewport
        rig(reset=True)
        click = lambda label, panel="FBModifyDock", **k: b.call("studio.click_control", selector={"label": label, "panel": panel, **k})
        click("Face", "FBWorkspaces"); click("Facial", role="tab"); click("Muscle", role="tab")
        b.call("cmd.camera", yaw=0, pitch=0, dist=0.45, target=[0, -0.02, 0.0], fov=34)
        b.call("studio.wait_for_idle", timeout_ms=30000)

        def pull(label, dx, dy):
            c = b.call("studio.find_control", selector={"label": label})["control"]
            x0, y0, x1, y1 = c["rect"]
            b.call("studio.drag_at", x=(x0 + x1) / 2, y=(y0 + y1) / 2, dx=dx, dy=dy, steps=8)
            b.call("studio.wait_for_idle", timeout_ms=30000)

        cam = b.call("studio.get_state")["state"].get("camera")
        pull("facezone:Mouth corner L", 0, -70)
        v = fc()
        check("pulling the mouth corner on the character smiles on both sides", v["mouth.smile.L"] > 0.3 and abs(v["mouth.smile.L"] - v["mouth.smile.R"]) < 1e-4, v)
        check("... and does not turn the view", b.call("studio.get_state")["state"].get("camera") == cam)
        b.call("studio.capture_screenshot", name="on_face")
        rig(reset=True)
        pull("facezone:Jaw", 0, 60)
        check("pulling the jaw on the character opens it", fc()["jaw.open"] > 6, fc()["jaw.open"])
        rig(reset=True)
        # ---- the general face in the panel and the character carry the same areas
        shot = lambda n: (b.call("studio.capture_screenshot", name=n), b.call("studio.wait_for_idle", timeout_ms=30000), sorted(glob.glob(os.path.join(OUT, "**", "*_" + n + ".png"), recursive=True))[-1])[2]
        gen, own = rects(b, "muscle:"), rects(b, "facezone:")
        check("all 24 areas are on the general face and on the character", len(gen) == 24 and len(own) == 24, [sorted(set(gen) ^ set(own)), len(gen)])
        g, o = in_face(gen), in_face(own)
        off = {k: round(((g[k][0] - o[k][0]) ** 2 + (g[k][1] - o[k][1]) ** 2) ** 0.5, 3) for k in g if k in o}
        check("... at the same place of the face", max(v for k, v in off.items() if k != "Neck") < 0.40, off)
        b.call("studio.hover", selector={"label": "Face", "panel": "FBWorkspaces"}); b.call("studio.wait_for_idle", timeout_ms=30000)
        rest = shot("map_rest")
        hit = {}
        for n in ("Cheek puff L", "Chin"):
            b.call("studio.hover", selector={"label": "muscle:" + n}); b.call("studio.wait_for_idle", timeout_ms=30000)
            s1 = shot("map_hover")
            hit[n] = [changed(rest, s1, own[n], 9), changed(rest, s1, own["Outer brow R"], 9)]
        check("pointing at the general face lights that area on the character, and no other", all(a > 0.25 and z < 0.02 for a, z in hit.values()), hit)
        b.call("studio.hover", selector={"label": "Face", "panel": "FBWorkspaces"}); b.call("studio.wait_for_idle", timeout_ms=30000)
        rig(values={"brow.outer": 1.0}); b.call("studio.wait_for_idle", timeout_ms=30000)
        g2 = in_face(rects(b, "muscle:"))
        o2 = in_face(rects(b, "facezone:"))
        check("an expression moves the character's areas; the general face stays at rest",
              max(abs(g2[k][1] - g[k][1]) for k in g) < 1e-3 and o["Outer brow L"][1] - o2["Outer brow L"][1] > 0.02, [o["Outer brow L"], o2["Outer brow L"]])
        rig(reset=True)
        pull("muscle:Mouth corner L", 0, -60)
        check("pulling the general face moves the character", fc()["mouth.smile.L"] > 0.3, fc()["mouth.smile.L"])
        b.call("studio.capture_screenshot", name="general_to_character")
        rig(reset=True)
        pull("muscle:Eye L", 45, 0)
        check("pulling an eye in the panel turns the gaze to that side", fc()["eye.look.side"] > 4, fc()["eye.look.side"])
        # ---- body
        rig(reset=True)
        grab = lambda h, d, pins=("left_foot", "right_foot"): b.call("cmd.apply", op="body.grab", args={"handle": h, "delta_cm": d, "pinned": list(pins)})
        b.call("cmd.apply", op="body.pose", args={"name": "Relaxed"})
        h0 = grab("hips", [0, 0, 0])["handles"]
        r = grab("left_hand", [10, 15, 10])
        check("the left hand reaches where it is pulled", all(abs(a - q) < 2.0 for a, q in zip(r["moved_cm"], (10, 15, 10))), r["moved_cm"])
        r = grab("hips", [0, -12, 0])
        f = max(abs(r["handles"][k][i] - h0[k][i]) for k in ("left_foot", "right_foot") for i in range(3))
        check("hips down with planted feet is a crouch", r["moved_cm"][1] < -8 and f < 0.03, {"moved": r["moved_cm"], "feet_m": f})
        r = grab("chest", [0, 0, 10]); check("the chest leans forward", r["moved_cm"][2] > 4, r["moved_cm"])
        r = grab("head", [8, 0, 0]); st = b.call("studio.get_state")["state"]
        click("Body", "FBWorkspaces"); click("Pose", role="tab"); b.call("studio.wait_for_idle", timeout_ms=30000)
        before = grab("hips", [0, 0, 0])["handles"]["right_hand"]
        pull("handle:right_hand", -20, -25)
        after = grab("hips", [0, 0, 0])["handles"]["right_hand"]
        check("pulling a hand in the body picker moves the hand", max(abs(x - y) for x, y in zip(before, after)) > 0.04, {"before": before, "after": after})
        b.call("studio.capture_screenshot", name="body_picker")
        # ---- control board
        rig(reset=True)
        click("Face", "FBWorkspaces"); click("Facial", role="tab"); click("All controls", role="tab"); b.call("studio.wait_for_idle", timeout_ms=30000); click("Open the control board")
        b.call("studio.wait_for_idle", timeout_ms=30000)
        for label, dx, dy, ok in (("rig:brow.inner.L", 0, -14, lambda v: v["brow.inner.L"] > 0.3 and v["brow.inner.R"] > 0.3), ("rig:pad.head", 18, 0, lambda v: v["head.turn"] > 15),
                                  ("rig:mouth.smile.R", 0, -14, lambda v: v["mouth.smile.R"] > 0.3), ("rig:pad.lips", -18, 0, lambda v: v["lips.pucker"] > 0.3)):
            pull(label, dx, dy)
            v = fc()
            check("board knob " + label[4:], ok(v), {k: x for k, x in v.items() if x})
        b.call("studio.capture_screenshot", name="board")
        # ---- keys, save and load (a project of its own: the default one is the user's)
        rig(reset=True, values={"mouth.side": 0.7, "mouth.smile.L": 0.6, "nose.flare.R": 0.5}, wrinkles={"forehead": 0.4})
        for t, v in ((0.0, 0.7), (1.0, 0.0)):
            b.call("cmd.timeline", op="insert_key", channel="rig.mouthX", value=v, t=t)
        b.call("cmd.timeline", op="set_time", t=0.5); b.call("studio.wait_for_idle", timeout_ms=30000)
        check("a keyed control plays on the timeline", 0.05 < fc()["mouth.side"] < 0.65, fc()["mouth.side"])
        b.call("cmd.timeline", op="set_time", t=0.0)
        rig(values={"mouth.side": 0.7, "mouth.smile.L": 0.6, "nose.flare.R": 0.5}, wrinkles={"forehead": 0.4})
        proj = os.path.join(OUT, "project")
        b.call("studio.save_project", dir=proj, timeout_ms=120000)
        rig(reset=True)
        b.call("studio.load_project", dir=proj, timeout_ms=120000); b.call("studio.wait_for_idle", timeout_ms=60000)
        v = fc()
        check("save and load keep the controls", abs(v["mouth.side"] - 0.7) < 1e-3 and abs(v["nose.flare.R"] - 0.5) < 1e-3 and abs(v["mouth.smile.L"] - 0.6) < 1e-3, {k: x for k, x in v.items() if x})
        check("no control broke the editor", not [e for e in b.call("studio.get_errors")["errors"] if e["code"] not in ("UNKNOWN_CONTROL", "OUT_OF_RANGE", "UNKNOWN_REGION")], b.call("studio.get_errors")["errors"])
    finally:
        json.dump({"checks": checks, "passed": sum(c["pass"] for c in checks), "total": len(checks)}, open(os.path.join(OUT, "report.json"), "w"), indent=1, default=str)
        try:
            b.call("session.close")
        except Exception:
            pass
        p.terminate()
    ok = checks and all(c["pass"] for c in checks)
    print("PASS" if ok else "FAIL", sum(c["pass"] for c in checks), "/", len(checks))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
