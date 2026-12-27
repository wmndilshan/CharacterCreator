#!/usr/bin/env python3
"""The detail tools (DetailOps.cpp, detail_ui.inl) on the real editor: live eyes, eyelashes, teeth and smile, face markers,
hands, feet, nails, fabric by region, height ruler, the guide-groom brushes, pins and tint. Each one: the typed command works, the picture changes where it should,
wrong input changes nothing, undo brings the old state back; then the panels themselves are used with real input.

usage: test_detail_tools.py [commands] [makeup] [panels] [groom] [character_meta.json]   (default: all parts, on the face5 head)"""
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
OUT = os.path.join(ROOT, "artifacts", "tests", "detail_tools")
parts = [a for a in sys.argv[1:] if a in ("commands", "makeup", "panels", "groom")] or ["commands", "makeup", "panels", "groom"]
metas = [a for a in sys.argv[1:] if a.endswith(".json")]
fails = []


def check(name, ok, detail=""):
    print(f"[{'PASS' if ok else 'FAIL'}] {name}" + (f": {detail}" if detail != "" else ""), flush=True)
    if not ok:
        fails.append(name)


def main():
    os.makedirs(OUT, exist_ok=True)
    src = ["--from-photo-meta", metas[0], "--allow-research-assets"] if metas else ["--obj", cc_testenv.asset("heads/face5_ohp_head.obj"), "--fbh-style", "ponytail_low"]
    env = dict(os.environ, FB_STILL_VIEW="0", FB_UI_LAYOUT=os.path.join(OUT, "layout.json"))
    log = open(os.path.join(OUT, "app.log"), "w")
    p = cc_testenv.popen_editor([cc_testenv.editor_bin(), *src, "--body", "--body-cam", "0", "--bridge", "--bridge-out", OUT], env=env, stdout=log, stderr=log)
    try:
        wait_for_socket(120, pid=p.pid)
        b = Bridge()
        b.s.settimeout(120)
        b.call("session.open", client="detail_tools", lock_input=True)
        idle = lambda: b.call("studio.wait_for_idle", timeout_ms=120000)
        idle()
        do = lambda op, **a: b.call("cmd.apply", op=op, args=a)
        state = lambda: do("detail.state")

        def shot(name, box=(.15, .12, .85, .9)):
            idle()
            im = Image.open(b.call("studio.capture_viewport", name=name)["file"]).convert("RGB")
            w, h = im.size
            return np.asarray(im, np.float32)[int(h * box[1]):int(h * box[3]), int(w * box[0]):int(w * box[2])]
        diff = lambda x, y: float(np.abs(x - y).mean())

        def refused(name, op, **a):
            before = json.dumps(state(), sort_keys=True)
            try:
                do(op, **a)
                check(name, False, "accepted")
            except BridgeError as e:
                check(name, json.dumps(state(), sort_keys=True) == before, str(e)[:110])
        do("render.quality", name="High preview")
        do("motion.stop") if "motion.stop" in b.call("cmd.catalog")["ops"] else None
        if "commands" in parts:
            commands(b, do, state, shot, diff, refused, idle)
        if "makeup" in parts:
            makeup(b, do, state, shot, diff, refused, idle)
        if "panels" in parts:
            panels(b, do, state, idle)
        if "groom" in parts:
            groom(b, do, shot, diff)
        b.call("session.close")
    finally:
        p.terminate()
        p.wait(30)
    text = open(os.path.join(OUT, "app.log")).read()
    check("no shader or GL errors", not any(w in text for w in ("ERROR::", "GL_INVALID", "): error:", "link failed")), [l for l in text.splitlines() if "rror" in l][:3])
    print("FAILED: " + ", ".join(fails) if fails else "all passed")
    return bool(fails)


def commands(b, do, state, shot, diff, refused, idle):
    cat = b.call("cmd.catalog")["detail"]
    ops = b.call("cmd.catalog")["ops"]
    check("the catalog lists every detail command", set(cat["ops"]) <= set(ops) and len(cat["lash_styles"]) >= 8)
    face = lambda: b.call("cmd.camera", view="face")

    # eyelashes: hairs at the lids, nothing else changes
    face()
    head = b.call("studio.get_state")["state"]["camera"]
    eyes = head["target"]
    b.call("cmd.camera", yaw=20, pitch=0, dist=0.6, fov=20, target=eyes)
    do("face.lashes", style="none")
    bare = shot("lashes_none")
    r = do("face.lashes", style="doll")
    check("lashes grow on this head", r["available"], r["style"])
    doll = shot("lashes_doll")
    check("lashes show", diff(bare, doll) > 0.05, round(diff(bare, doll), 3))
    do("face.lashes", dye_color=[0.1, 0.2, 0.9], values={"upper_length_mm": 14})
    check("dye and length show", diff(doll, shot("lashes_blue")) > 0.03)
    do("history.undo")
    check("undo takes the dye off", state()["lashes"]["values"]["upper_length_mm"] < 13.9)
    refused("a lash value out of range changes nothing", "face.lashes", values={"curl": 0.2, "upper_length_mm": 99})
    refused("an unknown lash style is refused", "face.lashes", style="laser")

    # live eyes: seen on screen, not in the pose
    pose0 = b.call("studio.get_state")["state"]["expr"]
    do("face.eye_motion", mode="off")
    check("still eyes stand still", diff(shot("eyes_a"), shot("eyes_b")) < 0.02)
    do("face.eye_motion", mode="idle", blinks=True)
    frames = []
    for i in range(6):
        time.sleep(0.7)
        frames.append(np.asarray(Image.open(b.call("studio.capture_viewport", name=f"idle{i}")["file"]).convert("RGB"), np.float32))
    check("idle eyes move", max(diff(frames[0], f) for f in frames[1:]) > 0.02)
    check("the saved pose does not move", b.call("studio.get_state")["state"]["expr"] == pose0)
    do("face.eye_motion", mode="off")

    # teeth and smile
    mouth = [eyes[0], eyes[1] - 0.045, eyes[2]]
    b.call("cmd.camera", yaw=0, pitch=0, dist=0.6, fov=16, target=mouth)
    rest = shot("mouth_rest")
    do("face.smile", preview="inspect", inspect_jaw_deg=16)
    shot("mouth_opening")
    insp = shot("mouth_inspect")
    check("inspect opens the mouth", diff(rest, insp) > 0.2, round(diff(rest, insp), 3))
    for k, v in (("teeth.gapMm", 2.5), ("teeth.worn", 1.0), ("teeth.canineMm", 2.0), ("teeth.crowding", 1.0), ("teeth.lowerShiftMm", 3.0), ("teeth.gumLineMm", 2.0)):
        do("face.morph", values={k: v})
        d = diff(insp, shot("teeth_" + k.split(".")[1]))
        check(f"{k} shows", d > 0.004, round(d, 4))
        do("face.morph", values={k: 0.0})
    check("teeth go back", diff(insp, shot("teeth_back")) < 0.02)
    # the whole set in one command: every shape value, the ready-made sets, colours, plaque
    tf = cat["tooth_fields"]
    for k in ("spacingMm", "frontPairMm", "roundness", "overbiteMm", "upperShiftMm", "upperDropMm"):
        do("face.teeth", values={k: tf[k]["max"]})
        d = diff(insp, shot("tooth_" + k))
        check(f"tooth value {k} shows", d > 0.004, round(d, 4))
        do("face.teeth", reset=True)
    for preset in cat["tooth_presets"][1:]:
        do("face.teeth", preset=preset)
        d = diff(insp, shot("tooth_set_" + preset))
        check(f"tooth set {preset} shows", d > 0.004, round(d, 4))
    do("face.teeth", reset=True)
    for name, a in (("teeth colour", {"teeth_color": [1.0, 0.7, 0.4]}), ("gum colour", {"gum_color": [0.5, 0.3, 0.6]}), ("plaque", {"plaque": 1.0})):
        do("face.teeth", **a)
        d = diff(insp, shot(name.replace(" ", "_")))
        check(f"{name} shows", d > 0.004, round(d, 4))
        do("face.teeth", reset=True)
    check("reset brings the teeth back", diff(insp, shot("teeth_reset")) < 0.02)
    refused("a tooth value out of range changes nothing", "face.teeth", values={"gapMm": 1.0, "roundness": 9})
    refused("an unknown tooth set is refused", "face.teeth", preset="vampire")
    do("face.smile", preview="smile")
    smile = shot("smile")
    field = {f["id"]: f["range"] for f in cat["smile_fields"]}
    for k, (lo, hi) in field.items():
        do("face.smile", values={k: hi})
        d = diff(smile, shot("smile_" + k))
        check(f"smile style {k} shows", d > 0.004, round(d, 4))
        do("face.smile", reset=True)
    check("previews leave the pose alone", b.call("studio.get_state")["state"]["expr"] == pose0)
    do("face.smile", apply="smile")
    check("use as expression changes the pose", b.call("studio.get_state")["state"]["expr"] != pose0 and state()["smile"]["preview"] == "none")
    do("history.undo")
    check("undo takes the smile off", diff(rest, shot("after_undo")) < 0.05)

    # face markers
    ms = do("face.markers", action="list")["markers"]
    ids = [m["id"] for m in ms]
    check("named markers", len(ids) >= 20 and {"nose_tip", "forehead", "left_cheekbone"} <= set(ids), len(ids))
    at = lambda i: next(m for m in do("face.markers", action="list")["markers"] if m["id"] == i)["offset_mm"]
    r = do("face.markers", action="move", marker="nose_tip", offset_mm=[0, 2, 4])
    check("a marker lands on the exact millimetre", np.allclose(at("nose_tip"), [0, 2, 4], atol=0.05), at("nose_tip"))
    check("the nose shows it", diff(rest, shot("marker_nose")) > 0.02)
    do("face.markers", action="move", marker="left_cheekbone", offset_mm=[3, 0, 2], symmetric=True)
    l, rr = at("left_cheekbone"), at("right_cheekbone")
    check("symmetry", abs(l[0] + rr[0]) < 0.3 and abs(l[2] - rr[2]) < 0.3 and l[0] > 2.5, [l, rr])
    do("face.markers", action="pin", marker="nose_tip")
    refused("a pinned marker does not move", "face.markers", action="move", marker="nose_tip", by_mm=[0, 0, 3])
    keep = at("nose_tip")
    do("face.markers", action="move", marker="nose_base", by_mm=[0, -3, 0], stabilise=False, reach_mm=40)
    check("a pinned neighbour stays", np.allclose(at("nose_tip"), keep, atol=0.1), at("nose_tip"))
    do("face.markers", action="unpin", marker="nose_tip")
    do("face.markers", action="restore_all")
    check("restore all", max(max(map(abs, m["offset_mm"])) for m in do("face.markers", action="list")["markers"]) < 0.02)

    # hands and feet
    do("face.smile", preview="none")
    do("body.limb_focus", part="left_hand")
    flat = do("body.hand", side="both", pose="flat") and shot("hand_flat")
    fist = do("body.hand", side="left", pose="fist") and shot("hand_fist")
    check("a fist shows", diff(flat, fist) > 0.5, round(diff(flat, fist), 2))
    h = state()["hands"]
    check("only the left hand", h["left"]["pose"] != h["right"]["pose"])
    do("history.undo")
    check("undo opens the hand", state()["hands"]["left"]["pose"] == state()["hands"]["right"]["pose"])
    do("body.hand", side="left", fingers={"index": {"curl": 0.8}})
    check("one finger", state()["hands"]["left"]["pose"][1][0] > 0.79 and state()["hands"]["left"]["pose"][2][0] < 0.01)
    do("body.hand", side="left", pose="flat")
    len0 = state()["hands"]["left"]["measures"]["finger_length_cm"]["middle"]
    do("body.hand", side="both", shape={"finger_length_pct": 20})
    idle()
    len1 = state()["hands"]["left"]["measures"]["finger_length_cm"]["middle"]
    check("finger length is measured longer", 1.1 < len1 / len0 < 1.3, [round(len0, 2), round(len1, 2)])
    do("body.hand", side="both", reset="shape")
    for k in ("knuckle_mm", "tendons", "veins", "knuckle_crease"):
        hi = next(f["range"][1] for f in cat["hand_fields"] if f["id"] == k)
        lo = do("body.hand", side="left", shape={k: 0}) and shot("hand_" + k + "0")
        do("body.hand", side="left", shape={k: hi})
        d = diff(lo, shot("hand_" + k))
        check(f"hand {k} shows", d > 0.01, round(d, 4))
        do("body.hand", side="left", reset="shape")
    n0 = shot("nails0")
    do("body.nails", which="fingers", shape="almond", values={"length_mm": 10}, color=[0.8, 0.05, 0.1])
    check("nails show", diff(n0, shot("nails1")) > 0.05)
    refused("an unknown finger is refused", "body.hand", side="left", fingers={"sixth": {"curl": 1}})
    name = "test pose detail tools"
    do("body.hand", side="left", pose="peace", save_pose=name)
    do("body.hand", side="right", pose=name)
    hs = state()["hands"]
    check("a saved pose comes back", np.allclose(hs["left"]["pose"], hs["right"]["pose"]))
    do("body.hand", side="left", delete_pose=name)
    check("and can be deleted", name not in b.call("cmd.catalog")["detail"]["hand_poses"])
    do("body.limb_focus", part="left_foot")
    do("body.foot", side="both", pose="flat")
    s0 = shot("shoe_flat")
    r = do("body.foot", side="both", pose="curled")
    check("shoes hold the toes flat", r.get("hidden_by_shoes") and diff(s0, shot("shoe_curled")) < 0.05)
    do("body.foot", side="both", pose="flat")
    do("accessory.wear", name="shoes", on=False)
    f0 = shot("foot_flat")
    do("body.foot", side="left", pose="curled")
    check("toes curl", diff(f0, shot("foot_curled")) > 0.1)
    do("body.foot", side="both", pose="flat", shape={"arch_mm": 8, "toe_length_pct": 30})
    check("foot shape shows", diff(f0, shot("foot_shape")) > 0.05)
    do("body.foot", side="both", reset="all")

    # height ruler
    b.call("cmd.camera", view="full")
    r0 = shot("ruler_off", (.0, .0, 1, 1))
    r = do("view.ruler", on=True)
    check("the ruler reads the body height", 120 < r["height_cm"] < 220, round(r["height_cm"], 1))
    b.call("studio.capture_screenshot", name="ruler_on")
    do("view.ruler", on=False)
    del r0

    # fabric, whole garment and one region
    fs = do("fabric.state")["garments"]
    check("worn garments are listed", len(fs) > 0, [g["name"] for g in fs])
    if fs:
        g = max(fs, key=lambda x: len(x["regions"]))
        a = shot("fabric0")
        do("fabric.set", garment=g["name"], preset="corduroy", color=[0.75, 0.2, 0.1])
        c = shot("fabric_corduroy")
        check("fabric and dye show", diff(a, c) > 0.1, round(diff(a, c), 3))
        now = next(x for x in do("fabric.state")["garments"] if x["name"] == g["name"])
        check("the look is stored", now["whole"]["weave"] == "rib" and now["whole"]["roughness"] > 0.9, now["whole"]["weave"])
        if len(g["regions"]) > 1:
            do("fabric.set", garment=g["name"], region=g["regions"][1], color=[0.05, 0.2, 0.9])
            check(f"one region ({g['regions'][1]}) takes its own dye", diff(c, shot("fabric_region")) > 0.01)
        refused("an unknown region is refused", "fabric.set", garment=g["name"], region="moon", color=[1, 0, 0])
        do("fabric.set", garment=g["name"], reset=True, reset_all=True)
        check("reset brings the first look back", diff(a, shot("fabric_back")) < 0.3)


def makeup(b, do, state, shot, diff, refused, idle):
    """paint on the skin: every style shows where it belongs and nowhere else, both face shaders, undo, save and load, the page"""
    cat = b.call("cmd.catalog")["detail"]
    do("face.makeup", reset=True)
    do("face.lashes", style="none")
    b.call("cmd.camera", view="face")
    eyes = b.call("studio.get_state")["state"]["camera"]["target"]
    b.call("cmd.camera", yaw=0, pitch=0, dist=0.6, fov=22, target=[eyes[0], eyes[1] - 0.02, eyes[2]])
    bare = shot("makeup_bare")
    h, w = bare.shape[:2]
    first = {}
    want = {"eyes": "darker", "blush": "redder", "lips": "redder"}
    for part in ("eyes", "blush", "lips"):
        pics = {}
        for st in cat["makeup_styles"][part][1:]:
            r = do("face.makeup", look="none", **{part: st}, values={"lip_opacity": 1.0, "blush_intensity": 0.8})
            pics[st] = shot(f"makeup_{part}_{st}")
            d = np.abs(pics[st] - bare).max(2)
            ys, xs = np.nonzero(d > 12)
            c = pics[st][d > 12].mean(0) - bare[d > 12].mean(0) if len(ys) else np.zeros(3)
            ok = len(ys) > 60 and r[part] == st and (c.sum() < -20 if part == "eyes" else c[0] - c[1] > 8)
            check(f"{part} {st} shows, {want[part]}", ok, [len(ys), [round(float(x)) for x in c]])
            if len(ys):      # the same amount on both halves of the face
                mid = np.median(xs) if part == "lips" else w / 2
                share = float((xs < mid).mean())
                check(f"{part} {st} is on both sides", 0.25 < share < 0.75, round(share, 2))
                first.setdefault(part, []).append(float(ys.mean()) / h)
        gap = min(float(np.abs(x - y).max(2).mean()) for i, x in enumerate(pics.values()) for y in list(pics.values())[:i])
        check(f"the {part} styles differ", gap > 0.02, round(gap, 3))
    m = {k: float(np.mean(v)) for k, v in first.items()}
    check("eyes above cheeks above lips", m["eyes"] < m["blush"] < m["lips"], {k: round(v, 2) for k, v in m.items()})
    do("face.makeup", look="none", foundation="natural", values={"foundation_intensity": 1.0}, colors={"foundation_color": cat["foundation_palette"][6]})
    deep = shot("makeup_foundation_deep")
    check("a deep foundation darkens the face", (deep - bare).mean() < -2, round(float((deep - bare).mean()), 1))
    do("face.makeup", foundation_match=True)
    match = shot("makeup_foundation_match")      # on plain skin: the dark eye sockets are meant to get lighter
    spots = [np.s_[int(h * y) - 8:int(h * y) + 8, int(w * x) - 8:int(w * x) + 8] for x, y in ((.19, .55), (.86, .55), (.5, .10), (.5, .92))]
    off = [round(float((match[q] - bare[q]).mean()), 1) for q in spots]
    check("matched foundation keeps the tone", max(map(abs, off)) < 4, off)
    do("face.makeup", look="none")
    check("remove all brings the bare face back", diff(bare, shot("makeup_removed")) < 0.05)
    # every value does something with everything on
    do("face.makeup", look="default", eyes="dramatic_smudge", values={"lip_opacity": 0.8})
    base = shot("makeup_all")
    for f in cat["makeup_fields"]:
        now = state()["makeup"][f["id"]]
        lo, hi = f["range"]
        do("face.makeup", values={f["id"]: lo if now - lo > hi - now else hi})
        d = np.abs(base - shot("makeup_" + f["id"])).max(2)
        check(f"value {f['id']} shows", (d > 2).sum() > 40, [int((d > 2).sum()), round(float(d.max()))])
        do("face.makeup", values={f["id"]: now})
    do("face.makeup", colors={"eye_primary": [0.1, 0.4, 0.8]})
    check("eye colour shows", diff(base, shot("makeup_blue")) > 0.02)
    do("history.undo")
    check("undo", diff(base, shot("makeup_undo")) < 0.05)
    refused("an unknown style is refused", "face.makeup", eyes="laser", lips="cupid")
    refused("a value out of range changes nothing", "face.makeup", values={"concealer": 0.1, "eye_edge": 3})
    refused("an unknown colour is refused", "face.makeup", colors={"hat": [1, 0, 0]})
    do("render.quality", name="Interactive")      # the fast face shader reads the same picture
    a = shot("makeup_fast")
    do("face.makeup", look="none")
    check("makeup shows in the fast view", diff(a, shot("makeup_fast_bare")) > 0.3)
    do("face.makeup", look="default", eyes="cat_eye", lips="cupid", colors={"lip_color": [0.4, 0.05, 0.3]})
    do("render.quality", name="High preview")
    keep = state()["makeup"]
    d = os.path.join(OUT, "project")
    b.call("studio.save_project", dir=d, timeout_ms=120000)
    do("face.makeup", reset=True)
    b.call("studio.load_project", dir=d, timeout_ms=120000)
    idle()
    now = state()["makeup"]
    check("save and load", all(np.allclose(now[k], keep[k], atol=1e-3) if not isinstance(keep[k], (str, bool)) else now[k] == keep[k] for k in keep), [now["eyes"], now["lips"]])
    # the page
    b.call("cmd.camera", view="face")
    b.call("studio.click_control", selector={"label": "Makeup", "panel": "FBModifyDock", "role": "tab"})
    for _ in range(80):
        time.sleep(0.5)
        if b.call("studio.get_state")["state"]["previews"]["pending"] == 0:
            break
    b.call("studio.capture_screenshot", name="panel_makeup")
    b.call("studio.click_control", selector={"label": "Remove all", "panel": "FBModifyDock"})
    idle()
    check("page: remove all", state()["makeup"]["eyes"] == "none" and state()["makeup"]["lips"] == "none")
    b.call("studio.click_control", selector={"label": "Default makeup", "panel": "FBModifyDock"})
    idle()
    check("page: default makeup", state()["makeup"]["eyes"] == "thin_liner" and state()["makeup"]["foundation"] == "natural")
    b.call("studio.click_control", selector={"label": "Soft Smokey", "panel": "FBModifyDock"})
    idle()
    check("page: a card puts the style on", state()["makeup"]["eyes"] == "soft_smokey", state()["makeup"]["eyes"])
    do("face.makeup", reset=True)


def panels(b, do, state, idle):
    """the same things with the mouse"""
    def click(**s):   # like a hand: scrolls the panel down, then from the top, until the control is in view
        for k in range(16):
            try:
                return b.call("studio.click_control", selector=s)
            except BridgeError as e:
                if ("NOT_FOUND" not in str(e) and "CLIPPED" not in str(e)) or k == 15:
                    raise
                b.call("studio.scroll", x=1100, y=600, notches=40 if k == 8 else -4)

    tree = lambda: {c["label"] for c in b.call("studio.get_ui_tree", panel="FBModifyDock", limit=3000)["controls"]}

    def tab(name):
        click(label=name, panel="FBModifyDock", role="tab")
        idle()

    def press(name, ok, **s):
        try:
            click(**s)
            idle()
            r = ok()
            check(name, r is True or r, r)
        except BridgeError as e:
            check(name, False, str(e)[:160])
    # the cards of the content browser are pictures of the open character, one for each choice
    for name, slot, count in (("Skin", "skin", 6), ("Lights", "light", 6)):
        click(label=name, panel="FBContentDock", role="tab")
        time.sleep(1.5)
        for _ in range(60):
            if b.call("studio.get_state")["state"]["previews"]["pending"] == 0:
                break
            time.sleep(0.5)
        d = os.path.join(ROOT, "cache", "previews")
        slots = json.load(open(os.path.join(d, "index.json")))["slots"]
        ims = [np.asarray(Image.open(os.path.join(d, (v["key"] if isinstance(v, dict) else v) + ".png")).convert("RGB"), np.float32)
               for v in (slots.get(f"{slot}/{i}") for i in range(count)) if v]
        gap = min((float(np.abs(x - y).mean()) for i, x in enumerate(ims) for y in ims[:i]), default=0.0)
        check(f"{name} cards are rendered and differ", len(ims) == count and gap > 0.15, [len(ims), round(gap, 2)])
    tab("Teeth & smile")
    press("Teeth tab: opens the mouth", lambda: state()["smile"]["preview"] == "inspect", label="Front pair")
    press("Teeth tab: starting point", lambda: b.call("studio.get_state")["state"]["features"]["teeth.frontPairMm"] > 0.1, label="Front pair")
    press("Teeth tab: reset", lambda: abs(b.call("studio.get_state")["state"]["features"]["teeth.frontPairMm"]) < 1e-4, label="Reset teeth")
    tab("Eyes")
    press("Eyes: idle button", lambda: state()["eye_motion"]["mode"] == "idle", label="Idle eyes")
    press("Eyes: off button", lambda: state()["eye_motion"]["mode"] == "off", label="Eyes still")
    press("Eyes: lash card", lambda: state()["lashes"]["style"] == "cat_eye", label="Lashes Cat eye")
    t = tree()
    check("Eyes: gaze pad and lid sliders", {"Gaze pad", "Blink", "Squint", "Raise cheeks", "Upper length"} <= t, sorted({"Gaze pad", "Blink", "Squint", "Raise cheeks", "Upper length"} - t))
    tab("Pose")
    press("Pose: feet", lambda: "Toe picture" in tree() or "Limb pose" in tree(), label="Feet")
    press("Pose: hands", lambda: True, label="Hands")
    press("Pose: pose tab", lambda: "Finger picture" in tree(), label="Limb pose")
    press("Pose: both sides", lambda: True, label="Both sides")
    press("Pose: fist button", lambda: state()["hands"]["right"]["pose"][1][0] > 0.99, label="Fist")
    press("Pose: rest pose button", lambda: state()["hands"]["right"]["pose"][1][0] < 0.01, label="Rest pose")
    press("Pose: nails", lambda: True, label="Nails")
    press("Pose: nail shape", lambda: state()["fingernails"]["shape"] == "coffin", label="coffin")
    b.call("studio.capture_screenshot", name="panel_pose")
    tab("Sculpt")
    b.call("cmd.camera", view="face")
    b.call("cmd.camera", yaw=0, pitch=0, dist=0.6, fov=20)
    feat = lambda k: b.call("studio.get_state")["state"]["features"][k]
    press("Teeth: section", lambda: "Teeth chart" in tree(), label="Feature Teeth")
    press("Teeth: inspect button", lambda: state()["smile"]["preview"] == "inspect", label="Inspect the teeth")
    b.call("studio.capture_screenshot", name="panel_teeth")

    def drag(name, label, dx, dy, value):
        v0 = value()
        try:
            b.call("studio.drag_control", selector={"label": label}, dx=dx, dy=dy, steps=10)
            idle()
            check(name, abs(value() - v0) > 0.05, [round(v0, 2), round(value(), 2)])
        except BridgeError as e:
            check(name, False, str(e)[:160])
    drag("Teeth: gap handle", "tooth:Gap", 8, 0, lambda: feat("teeth.gapMm"))
    drag("Teeth: worn handle", "tooth:Worn down", 0, -6, lambda: feat("teeth.worn"))
    press("Teeth: pose button", lambda: state()["smile"]["preview"] == "none", label="Show the pose")
    press("Nose: section", lambda: True, label="Feature Nose")
    press("Markers: shown", lambda: any(c["label"] == "marker:nose_tip" for c in b.call("studio.get_ui_tree", limit=4000)["controls"]), label="Show markers")
    tip = lambda: next(m for m in do("face.markers", action="list")["markers"] if m["id"] == "nose_tip")["offset_mm"][1]
    drag("Markers: dragged on the face", "marker:nose_tip", 0, -14, tip)
    b.call("studio.capture_screenshot", name="panel_markers")
    do("history.undo")
    check("Markers: undo", abs(tip()) < 0.02, tip())


def groom(b, do, shot, diff):
    def regrow(op, **a):
        r = do(op, **a)
        t0 = time.time()
        while b.call("studio.get_state")["state"]["hair"]["busy"] and time.time() - t0 < 200:
            time.sleep(0.2)
        return r
    regrow("groom.begin", **{"from": "style"})
    b.call("cmd.camera", view="face")
    b.call("cmd.camera", yaw=60, pitch=20, dist=0.62, fov=30)
    guides = lambda: {g["id"]: g for g in do("groom.guide.list", verbose=True)["guides"]}
    g0 = guides()
    check("the hairstyle has guides", len(g0) > 20, len(g0))
    base = shot("groom0")
    side = {"az_deg": 60, "el_deg": 35}
    r = regrow("groom.guide.pin", center=side, radius_cm=4, on=True)
    check("guides can be pinned", r["changed"] > 0, r["changed"])
    regrow("groom.guide.pin", all=True, on=True)
    r = regrow("groom.guide.sculpt", brush="grab", center=side, radius_cm=6, strength=1.0, direction="out", distance_cm=4)
    check("pinned guides do not move", r["changed"] == 0, r["changed"])
    regrow("groom.guide.pin", all=True, on=False)
    for brush in ("grab", "part", "pinch", "scissors"):
        r = regrow("groom.guide.sculpt", brush=brush, center=side, radius_cm=6, strength=1.0, direction="out", distance_cm=4)
        now = shot("groom_" + brush)
        check(f"{brush} brush moves guides and hair", r["changed"] > 0 and diff(base, now) > 0.02, [r["changed"], round(diff(base, now), 3)])
        base = now
    r = regrow("groom.tint.paint", center={"az_deg": 40, "el_deg": 50}, radius_cm=5, color=[0.85, 0.05, 0.1])
    red = shot("groom_tint")
    d = red - base
    check("the tint is red on the hair", r["vertices"] > 0 and float(d[..., 0].mean() - d[..., 2].mean()) > 0.05, [r["vertices"], round(float(d[..., 0].mean() - d[..., 2].mean()), 3)])
    regrow("groom.tint.clear")
    check("and can be taken off", diff(base, shot("groom_tint_off")) < 0.5 * diff(base, red))


if __name__ == "__main__":
    sys.exit(main())
