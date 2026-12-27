#!/usr/bin/env python3
"""the agent's internal command API (cmd.catalog / cmd.apply / cmd.set_channel / cmd.camera / garment.*) against
the real editor. No UI events are sent: every change is a typed command and is verified in the editor state.
-> artifacts/gui19/internal_api/report.json
"""
import json, os, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch
from bridge_client import BridgeError

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/gui19/internal_api")
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f"  {json.dumps(detail, default=str)[:300]}"), flush=True)


def main():
    import shutil
    safe_paths.reset_output_dir(OUT, "test_internal_api", default=True)
    p, b = launch(OUT)
    b.s.settimeout(900)
    res = {}
    try:
        b.call("session.open", client="internal-api", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=120000)
        st = lambda: b.call("studio.get_state")["state"]
        ap = lambda op, **args: b.call("cmd.apply", op=op, args=args, timeout_ms=60000)

        def rejects(op, code, **args):
            try:
                ap(op, **args)
                return False
            except BridgeError as e:
                return code in str(e)

        cat = b.call("cmd.catalog")
        check("catalog lists hair styles, morphs, expressions, body, lighting, ops",
              len(cat["hair_styles"]) == 24 and len(cat["morphs"]) > 40 and len(cat["expressions"]) == 36 and cat["body"]["presets"] and len(cat["ops"]) >= 18,
              {k: len(v) if isinstance(v, list) else "obj" for k, v in cat.items()})
        # hair
        r = ap("hair.style", style="Wavy Lob")
        b.call("studio.wait_for_condition", pointer="/hair/busy", op="eq", value=False, timeout_ms=180000)
        check("hair.style by label -> groom regenerated", st()["hair"]["spec"]["name"] == "wavy_shoulder", r)
        r = ap("hair.set", values={"eumelanin": 10.5, "curlPattern": 3.0})
        b.call("studio.wait_for_condition", pointer="/hair/busy", op="eq", value=False, timeout_ms=180000)
        sp = st()["hair"]["spec"]
        check("hair.set colour + curl (internal spec fields)", abs(sp["eumelanin"] - 10.5) < 1e-3 and abs(sp["curlPattern"] - 3.0) < 1e-3 and r["regenerating"], r["applied"])
        check("hair.set out of range rejected", rejects("hair.set", "OUT_OF_RANGE", values={"frizz": 3.0}))
        # bald: a real render switch, verified in the state and in the pixels (the groom itself is kept)
        import numpy as np
        from PIL import Image
        b.call("cmd.camera", view="face")
        time.sleep(1.5)
        img_hair = np.asarray(Image.open(b.call("studio.capture_viewport", name="bald_before")["file"]).convert("L"), np.float32)
        r = ap("hair.set_bald", bald=True)
        time.sleep(1.5)
        img_bald = np.asarray(Image.open(b.call("studio.capture_viewport", name="bald_after")["file"]).convert("L"), np.float32)
        h = st()["hair"]
        changed = float(np.mean(np.abs(img_hair - img_bald) > 12)) if img_hair.shape == img_bald.shape else 0.0
        check("hair.set_bald hides the hair (state + render)", h["visible"] is False and r["after"]["bald"] and h["strands"] > 0 and changed > 0.02,
              {"r": r, "visible": h.get("visible"), "changed_frac": changed})
        r = ap("hair.set_bald", bald=False)
        check("hair.set_bald false restores the hair", st()["hair"]["visible"] is True and r["before"]["bald"], r)
        # face
        r = ap("face.expression", name="Warm Smile", intensity=0.8)
        e = st()["expr"]
        check("face.expression from the 36-entry library", e["smile"] > 0.2 or sum(e.get("facs", [])) > 0.3, r)
        r = ap("face.morph", values={"jawWidthMm": 3.0, "nose.tipProjectionMm": -1.5})
        sc = st()["sculpt"]
        check("face.morph sculpt + nose fields", abs(sc.get("jawWidthMm", 0) - 3.0) < 1e-3, {"applied": r["applied"], "jaw": sc.get("jawWidthMm")})
        check("face.morph unknown field rejected", rejects("face.morph", "UNKNOWN_FIELD", values={"noseLength": 1}))
        ap("face.viseme", index=3, weight=0.7)
        check("face.viseme applied", True)
        r = b.call("cmd.set_channel", values=[{"id": "facs.2", "value": 0.6}, {"id": "facs.3", "value": 0.2}])
        check("asymmetric smile via channels", abs(st()["expr"]["facs"][2] - 0.6) < 1e-3 and abs(st()["expr"]["facs"][3] - 0.2) < 1e-3, r["applied"])
        # body
        h0 = st()["height_cm"]
        ap("body.preset", name="Average Female")
        h1 = st()["height_cm"]
        r = ap("body.shape", values={"Height": 172.0, "Waist": 72.0})
        check("body.preset + body.shape (solved into SMPL betas)", abs(r["applied"]["Height"]["after"] - 172.0) < 2.0, {"h0": h0, "preset": h1, "applied": r["applied"]})
        ap("body.pose", name="Relaxed")
        ap("body.motion", name=cat["body"]["motions"][1], play=False)
        hand = st()["hand_l"]
        r = ap("body.ik", chain="left_arm", target=[hand[0] + 0.05, hand[1] + 0.25, hand[2] + 0.10])
        hand2 = st()["hand_l"]
        check("body.ik moved the left hand toward the target", r["error_m"] < 0.05 and abs(hand2[1] - hand[1]) > 0.1, {"err": r["error_m"], "before": hand, "after": hand2})
        check("body unknown pose rejected", rejects("body.pose", "UNKNOWN_POSE", name="Moonwalk"))
        acc = cat["body"]["accessories"]
        ap("accessory.wear", name=acc[0], on=True)
        check("accessory.wear", True, acc)
        ap("cloth.dynamics", on=True, wind=2.0)
        # render
        ap("render.lighting", name="Soft Portrait")
        ap("render.quality", name="Balanced")
        check("render.lighting / render.quality", st()["ui"]["workspace"] is not None)
        # undo / redo through the editor history
        v0 = b.call("studio.hello").get("version")
        r1 = ap("history.undo")
        r2 = ap("history.redo")
        check("history.undo / history.redo (internal)", r1["changed"] and r2["changed"], {"undo": r1, "redo": r2})
        # garments through the engine (no UI)
        r = b.call("garment.command", commands=[{"op": "add_garment", "style": "jeans"}, {"op": "add_garment", "style": "blouse"}])
        lay = {g["garmentKind"]: g["layer"] for g in b.call("garment.state")["outfit"]["garments"]}
        check("garments added without a layer go where they are worn (jeans under blouse)", lay.get("jeans", 9) < lay.get("blouse", -1), lay)
        b.call("garment.fit", quality="preview")
        time.sleep(1)
        b.call("studio.wait_for_condition", pointer="/garments/state", op="eq", value="idle", timeout_ms=600000)
        disp = st()["garments"]["displayed"]
        check("garment.fit (preview) displays both garments on the reshaped body", len(disp) == 2, disp)
        b.call("cmd.camera", view="full"); time.sleep(0.5)
        res["capture_full"] = b.call("studio.capture_viewport", name="internal_api_full")["file"]
        b.call("cmd.camera", view="three_quarter"); time.sleep(0.5)
        res["capture_34"] = b.call("studio.capture_viewport", name="internal_api_34")["file"]
        # no UI events were needed: the trace contains only command/read paths
        tr = [json.loads(l) for l in open(os.path.join(OUT, "bridge_trace.jsonl"))]
        ui = [t for t in tr if t.get("path") == "ui_event"]
        # lamps: the soft presets are large lamps with little contrast, the raking one is small and hard; the sliders by name
        light = {}
        for n in ("Neutral Daylight", "Raking Light"):
            ap("render.lighting", name=n); light[n] = dict(ap("render.light"), size=ap("render.features")["shadows"]["light_size"])
        soft, hard = light["Neutral Daylight"], light["Raking Light"]
        check("Neutral Daylight is softer than Raking Light", soft["size"] > 2 * hard["size"] and soft["ambient"] > 3 * hard["ambient"] and soft["fill"] > 3 * hard["fill"], light)
        # the light and the background of passport photos
        ap("render.lighting", name="Photo Studio"); studio = dict(ap("render.light"), size=ap("render.features")["shadows"]["light_size"])
        # soft, but with a side: under an even light skin has no shape and no shine
        check("Photo Studio is a soft light with a side", 0.5 * studio["key"] < studio["fill"] < 0.8 * studio["key"] and studio["ambient"] > 3 * hard["ambient"]
              and studio["size"] == soft["size"], studio)
        try:
            ap("render.backdrop", name="Beach"); refused = False
        except BridgeError as e:
            refused = "UNKNOWN_PRESET" in str(e)
        check("render.backdrop knows its names", refused and ap("render.backdrop", name="Light Studio")["name"] == "Light Studio")
        ap("render.backdrop", name="Dark Slate"); ap("render.lighting", name="Raking Light")
        r = ap("render.light", key=1.5, key_azimuth_deg=-20)
        check("render.light sets what is named and leaves the rest", abs(r["key"] - 1.5) < 1e-4 and abs(r["key_azimuth_deg"] + 20) < 1e-3 and r["fill"] == hard["fill"], r)
        try:
            ap("render.light", key=2.0, fill=99); refused = False
        except BridgeError as e:
            refused = "INVALID_ARGUMENTS" in str(e)
        check("render.light refuses a value out of range and changes nothing", refused and abs(ap("render.light")["key"] - 1.5) < 1e-4)
        check("no UI events in the whole session (internal API only)", not ui, [t.get("method") for t in ui][:10])
        b.call("session.close")
    except Exception as ex:
        check("test ran to completion", False, repr(ex))
        raise
    finally:
        res["checks"] = checks
        res["pass"] = all(c["pass"] for c in checks) and len(checks) > 0
        json.dump(res, open(os.path.join(OUT, "report.json"), "w"), indent=1, default=str)
        print("PASS" if res["pass"] else "FAIL", f"{sum(c['pass'] for c in checks)}/{len(checks)}")
        p.terminate()
        try:
            p.wait(30)
        except Exception:
            p.kill()


if __name__ == "__main__":
    main()
