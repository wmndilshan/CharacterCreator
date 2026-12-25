#!/usr/bin/env python3
"""character-specific visual presets (morph / expression / body / hairstyle previews) and the preview cache.

Checks
  * previews are rendered by the native renderer for THIS character and are not interchangeable: every morph preview differs
    from its own "before" render, presets of a category differ from each other, hairstyles differ, expressions differ
  * cache: a camera move does not invalidate; an identity edit re-renders face previews but not hair; a restart reloads
    every preview from disk with zero renders
  * applying a card in the GUI changes the real geometry, enters undo, and matches the typed command face.morph_preset
  * the hairstyle batch restores the user's groom
-> artifacts/tests/previews/report.json (+ contact sheets)
"""
import json, os, shutil, sys, time
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/previews")
CACHE = os.path.join(ROOT, "cache/previews")
checks, res = [], {}
FEAT = {"Nose": "Nose", "Eye": "Eyes", "Cheek": "Cheeks", "Jaw": "Jaw", "Mouth": "Mouth", "Ear": "Ears", "Head": "Head"}   # morph category -> Feature Editor feature


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:500]), flush=True)


def index():
    try:
        # v2 index: slot -> {"key", "owner"} (owner = the character the image shows); v1: slot -> key
        slots = json.load(open(os.path.join(CACHE, "index.json")))["slots"]
        return {s: (v["key"] if isinstance(v, dict) else v) for s, v in slots.items()}
    except Exception:
        return {}


def img(slot):
    k = index().get(slot)
    return None if k is None else np.asarray(Image.open(os.path.join(CACHE, k + ".png")).convert("RGB"), dtype=np.float32)


def mad(a, b):
    return float(np.abs(a - b).mean()) if a is not None and b is not None else -1.0


def sheet(slots, name, cols=6):
    ims = [Image.open(os.path.join(CACHE, index()[s] + ".png")).convert("RGB") for s in slots if s in index()]
    if not ims:
        return
    w, h = ims[0].size
    S = Image.new("RGB", (cols * w, ((len(ims) + cols - 1) // cols) * h), (20, 22, 26))
    for i, im in enumerate(ims):
        S.paste(im, ((i % cols) * w, (i // cols) * h))
    S.save(os.path.join(OUT, name))


def wait_idle(b, key="pending", timeout=900):
    t0 = time.time()
    while time.time() - t0 < timeout:
        p = b.call("studio.get_state")["state"]["previews"]
        if p["pending"] == 0 and p["hair_pending"] == 0 and not p["hair_batch"]:
            return time.time() - t0, p
        time.sleep(1.0)
    return None, p


def main():
    safe_paths.reset_output_dir(OUT, "test_previews", default=True)
    os.makedirs(OUT, exist_ok=True)
    safe_paths.reset_output_dir(CACHE, "test_previews", default=True)   # cold cache: every image below is rendered in this run
    p, b = launch(OUT)
    b.s.settimeout(900)
    ap = lambda op, **a: b.call("cmd.apply", op=op, args=a, timeout_ms=120000)
    try:
        b.call("session.open", client="p20-previews", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        cat = b.call("cmd.catalog")
        presets = cat["morph_presets"]
        exprs = cat["expressions"]
        bodies = cat["body"]["presets"]
        # open the morph browser on every category (cards request their previews)
        b.call("studio.click_control", selector={"label": "Character", "panel": "FBWorkspaces"})
        b.call("studio.click_control", selector={"label": "Sculpt", "panel": "FBModifyDock", "role": "tab"})
        for c in ["Nose", "Eye", "Cheek", "Jaw", "Mouth", "Ear", "Head"]:
            b.call("studio.click_control", selector={"label": "Feature " + FEAT[c], "panel": "FBModifyDock"})
            time.sleep(0.4)
            # the focused before/after pair is requested for the selected card too: hover each card queues morph_base via tooltips;
            # request explicitly through the cards' click (select) would apply the preset, so the base renders are checked lazily
        t, st = wait_idle(b)
        res["morph_render_s"] = t
        res["status_after_morphs"] = st
        # before images: select + deselect each card (click twice = apply then remove) so the focused inspector requests morph_base
        for pr in presets:
            cn = {"Nose": "Nose", "Eyes": "Eye", "Cheek": "Cheek", "Jaw": "Jaw", "Mouth": "Mouth", "Ear": "Ear", "Head": "Head"}[pr["category"]]
            b.call("studio.click_control", selector={"label": "Feature " + FEAT[cn], "panel": "FBModifyDock"})
            b.call("studio.click_control", selector={"label": pr["name"], "panel": "FBModifyDock"})
            time.sleep(0.3)
            b.call("studio.click_control", selector={"label": pr["name"], "panel": "FBModifyDock"})
        wait_idle(b)
        diffs, same_pairs = {}, []
        for pr in presets:
            a, z = img("morph/" + pr["name"]), img("morph_base/" + pr["name"])
            diffs[pr["name"]] = round(mad(a, z), 2)
        res["morph_vs_before_mad"] = diffs
        check("every shape preset has a rendered preview and a rendered before image",
              all(v >= 0 for v in diffs.values()) and len(diffs) == len(presets), diffs)
        check("each preview shows a visible change vs. its own before render (mean abs diff >= 0.6 / 255)",
              all(v >= 0.6 for v in diffs.values()), diffs)
        bycat = {}
        for pr in presets:
            bycat.setdefault(pr["category"], []).append(pr["name"])
        for c, names in bycat.items():
            for i in range(len(names)):
                for j in range(i + 1, len(names)):
                    d = mad(img("morph/" + names[i]), img("morph/" + names[j]))
                    if d < 0.6:
                        same_pairs.append((names[i], names[j], d))
        check("presets of the same category render differently (no identical thumbnails)", not same_pairs, same_pairs)
        sheet(["morph/" + p_["name"] for p_ in presets], "morph_previews.png", 7)
        sheet(["morph_base/" + p_["name"] for p_ in presets], "morph_before.png", 7)

        # expressions (Facial tab) and body presets (Body tab)
        b.call("studio.click_control", selector={"label": "Facial", "panel": "FBModifyDock", "role": "tab"})
        time.sleep(0.5)
        b.call("studio.click_control", selector={"label": "Expression", "panel": "FBModifyDock"})
        CATS = ["01-Happy", "02-Sad", "03-Angry", "04-Surprised", "05-Fear & Disgust", "06-Brows & Eyes"]
        for ci in range(6):
            # every expression category (the cards show one category at a time): open the combo, pick the item
            b.call("studio.click_control", selector={"label": "ExprCat", "panel": "FBModifyDock"})
            try:
                b.call("studio.click_control", selector={"label": CATS[ci]})
            except Exception as e:
                res.setdefault("expr_cat_errors", []).append(str(e))
            time.sleep(0.4)
            wait_idle(b)
        b.call("studio.click_control", selector={"label": "Body", "panel": "FBModifyDock", "role": "tab"})
        time.sleep(0.5)
        wait_idle(b)
        ex_slots = [s for s in index() if s.startswith("expr/")]
        body_slots = [s for s in index() if s.startswith("body/")]
        ex_d = [mad(img(ex_slots[i]), img(ex_slots[j])) for i in range(len(ex_slots)) for j in range(i + 1, len(ex_slots))]
        body_d = [mad(img(body_slots[i]), img(body_slots[j])) for i in range(len(body_slots)) for j in range(i + 1, len(body_slots))]
        res["expr_rendered"], res["body_rendered"] = len(ex_slots), len(body_slots)
        check("expression previews rendered on this character and pairwise distinct", len(ex_slots) >= 4 and min(ex_d) > 0.3,
              {"n": len(ex_slots), "min_pair_mad": min(ex_d) if ex_d else None})
        check("body preset silhouettes rendered and pairwise distinct", len(body_slots) >= 3 and min(body_d) > 0.3,
              {"n": len(body_slots), "min_pair_mad": min(body_d) if body_d else None})
        sheet(ex_slots, "expr_previews.png", 6)
        sheet(body_slots, "body_previews.png", 6)

        # hairstyles: explicit batch, groom restored
        style0 = b.call("studio.get_state")["state"]["hair"]["spec"]["name"]
        b.call("studio.click_control", selector={"label": "Character", "panel": "FBWorkspaces"})
        b.call("studio.click_control", selector={"label": "Hair", "panel": "FBContentDock"})
        b.call("studio.click_control", selector={"label": "Render style previews", "panel": "FBContentDock"})
        t, st = wait_idle(b, timeout=1800)
        res["hair_batch_s"] = t
        b.call("studio.wait_for_condition", pointer="/hair/busy", op="eq", value=False, timeout_ms=180000)
        style1 = b.call("studio.get_state")["state"]["hair"]["spec"]["name"]
        hair_p = sorted(s for s in index() if s.startswith("hair/") and s.endswith("/primary"))
        hd = [mad(img(hair_p[i]), img(hair_p[j])) for i in range(len(hair_p)) for j in range(i + 1, len(hair_p))]
        check("24 hairstyles rendered (primary + front/side/rear) on this character, pairwise distinct",
              len(hair_p) >= 24 and min(hd) > 0.5 and sum(1 for s in index() if s.startswith("hair/")) >= 96, {"n": len(hair_p), "min_pair_mad": min(hd) if hd else None, "batch_s": t})
        check("hair preview batch restores the user's hairstyle", style0 == style1, [style0, style1])
        sheet(hair_p, "hair_previews.png", 7)
        sheet([s for s in sorted(index()) if s.startswith("hair/ponytail_low/") or s.startswith("hair/") and "bun" in s][:8], "hair_views.png", 4)

        # cache semantics
        n0 = b.call("studio.get_state")["state"]["previews"]["rendered"]
        b.call("cmd.camera", view="three_quarter"); time.sleep(0.5)
        b.call("studio.click_control", selector={"label": "Sculpt", "panel": "FBModifyDock", "role": "tab"})
        b.call("studio.click_control", selector={"label": "Feature Nose", "panel": "FBModifyDock"})
        time.sleep(2.0)
        n1 = b.call("studio.get_state")["state"]["previews"]["rendered"]
        check("moving the main camera does not invalidate previews", n1 == n0, {"before": n0, "after": n1})
        hair_keys0 = {s: k for s, k in index().items() if s.startswith("hair/")}
        ap("face.morph", values={"jawWidthMm": 4.0})
        time.sleep(1.0)
        wait_idle(b)
        n2 = b.call("studio.get_state")["state"]["previews"]["rendered"]
        hair_keys1 = {s: k for s, k in index().items() if s.startswith("hair/")}
        check("an identity edit re-renders the visible face previews but leaves hair previews valid", n2 > n1 and hair_keys0 == hair_keys1,
              {"rendered_delta": n2 - n1})
        ap("face.morph", values={"jawWidthMm": 0.0})
        wait_idle(b)

        # GUI card = typed command (same state change), undo
        b.call("studio.click_control", selector={"label": "Feature Nose", "panel": "FBModifyDock"})
        tip = ap("face.mesh.project", landmarks=[30])["points"][0]["position_mm"]
        b.call("studio.click_control", selector={"label": "Upturned Nose", "panel": "FBModifyDock"})
        time.sleep(0.5)
        tip_gui = ap("face.mesh.project", landmarks=[30])["points"][0]["position_mm"]
        w_gui = ap("face.morph_preset", name="Upturned Nose", weight=1.0)["before"]
        ap("history.undo")   # the command just above (no-op change) - then the GUI click
        ap("history.undo")
        time.sleep(0.5)
        tip_undo = ap("face.mesh.project", landmarks=[30])["points"][0]["position_mm"]
        r = ap("face.morph_preset", name="Upturned Nose", weight=1.0)
        time.sleep(0.5)
        tip_cmd = ap("face.mesh.project", landmarks=[30])["points"][0]["position_mm"]
        moved = max(abs(a - c) for a, c in zip(tip, tip_gui))
        check("clicking a preset card changes the real geometry (nose tip moves) and records weight 1.0", moved > 0.3 and abs(w_gui - 1.0) < 1e-4,
              {"tip_shift_mm": moved, "weight": w_gui})
        check("undo restores the face; the typed command gives the identical geometry as the card",
              max(abs(a - c) for a, c in zip(tip, tip_undo)) < 0.01 and max(abs(a - c) for a, c in zip(tip_gui, tip_cmd)) < 0.01,
              {"undo_err": [a - c for a, c in zip(tip, tip_undo)], "gui_vs_cmd": [a - c for a, c in zip(tip_gui, tip_cmd)], "r": r})
        res["capture_browser"] = b.call("studio.capture_screenshot", name="morph_browser")["file"]
        ap("face.morph_preset", name="Upturned Nose", weight=0.0)
        b.call("session.close")
        p.terminate(); p.wait(30)

        # restart: everything from disk
        os.makedirs(OUT + "_restart", exist_ok=True)
        p, b = launch(OUT + "_restart")
        b.s.settimeout(900)
        b.call("session.open", client="p20-previews-2", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        b.call("studio.click_control", selector={"label": "Sculpt", "panel": "FBModifyDock", "role": "tab"})
        for c in ["Nose", "Eye", "Cheek", "Jaw", "Mouth", "Ear", "Head"]:
            b.call("studio.click_control", selector={"label": "Feature " + FEAT[c], "panel": "FBModifyDock"})
            time.sleep(0.3)
        b.call("studio.click_control", selector={"label": "Hair", "panel": "FBContentDock"})
        time.sleep(1.0)
        st = b.call("studio.get_state")["state"]["previews"]
        res["restart_status"] = st
        check("after a restart the previews load from disk (0 renders, >= 20 disk hits)", st["rendered"] == 0 and st["disk_hits"] >= 20, st)
        res["capture_hair_tab"] = b.call("studio.capture_screenshot", name="hair_tab")["file"]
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
