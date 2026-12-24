#!/usr/bin/env python3
"""PhotoMatchFLAME transitions and save/reload in fresh native-editor processes.

usage: test_photo_persistence.py <character_meta.json> [photo_rig.json] [out_dir]

The metadata fixture is copied into the ignored output directory before launching. An optional rig replaces its rig.json,
which permits a public fitted head with observed asymmetric blink/gaze to be reused without changing the source assets.
"""
import json
import math
import os
from pathlib import Path
import shutil
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import safe_paths
from bridge_inventory import launch

ROOT = Path(__file__).resolve().parents[1]
PHOTO_PRESET = 22
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:500]), flush=True)


def drift(a, b):
    return max((math.dist(a[k], b[k]) for k in a), default=0.0)


def diff_detail(a, b):
    rows = sorted(((math.dist(a[k], b[k]), k, a[k], b[k]) for k in a), reverse=True)
    return {"max_mm": rows[0][0] if rows else 0.0,
            "rms_mm": math.sqrt(sum(r[0] ** 2 for r in rows) / max(1, len(rows))),
            "worst": [{"vertex": k, "distance_mm": d, "before_mm": u, "after_mm": v}
                      for d, k, u, v in rows[:12] if d > 0.0]}


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    source_meta = Path(sys.argv[1]).resolve()
    rig_override = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else None
    if len(sys.argv) > 3:            # a given directory must be new or this driver's own (tests/safe_paths.py)
        out = safe_paths.reset_output_dir(sys.argv[3], "test_photo_persistence")
    else:
        out = safe_paths.reset_output_dir(ROOT / "artifacts/tests/photo_persistence", "test_photo_persistence", default=True)
    fixture = out / "input"
    fixture.mkdir(parents=True)
    for src in source_meta.parent.iterdir():
        if src.is_file() and src.suffix.lower() in (".obj", ".mtl", ".json", ".png", ".jpg"):
            shutil.copy2(src, fixture / src.name)
    if rig_override:
        shutil.copy2(rig_override, fixture / "rig.json")
    meta_path = fixture / "character_meta.json"
    meta = json.loads(meta_path.read_text())
    for key in ("head_obj", "rig_json", "skin_png", "eye_png"):
        if meta.get(key):
            meta[key] = str(fixture / Path(meta[key]).name)
    if isinstance(meta.get("facial_hair"), dict):
        for key in ("beard_coverage_png", "skin_provenance_png"):
            if meta["facial_hair"].get(key):
                meta["facial_hair"][key] = str(fixture / Path(meta["facial_hair"][key]).name)
    meta_path.write_text(json.dumps(meta, indent=1))
    observed = json.loads((fixture / "rig.json").read_text())["photo_flame_expression"]
    expected_eyes = {
        "blinkL": float(observed.get("blink_left", 0.0)),
        "blinkR": float(observed.get("blink_right", 0.0)),
        "eyeYaw": float(observed.get("gaze_yaw_deg", 0.0)),
        "eyePitch": float(observed.get("gaze_pitch_deg", 0.0)),
    }

    p = b = None
    report = {"meta": str(source_meta), "rig_override": str(rig_override) if rig_override else None}
    try:
        (out / "first").mkdir(parents=True)
        p, b = launch(str(out / "first"), ("--from-photo-meta", str(meta_path), "--allow-research-assets"))
        b.s.settimeout(600)
        b.call("session.open", client="photo-persistence-first", lock_input=True)

        def ap(op, **args):
            return b.call("cmd.apply", op=op, args=args, timeout_ms=120000)

        def idle():
            b.call("studio.wait_for_idle", timeout_ms=180000)

        def state():
            idle()
            return b.call("studio.get_character_state")["state"]

        def points(ids):
            idle()
            return {e["id"]: e["position_mm"] for e in ap("face.mesh.vertex", vertices=ids)["points"]}

        def capture(name):
            idle()
            b.call("cmd.camera", view="face")
            idle()
            return b.call("studio.capture_viewport", name=name)["file"]

        def stop():
            nonlocal p, b
            if b:
                try:
                    b.call("session.close")
                except Exception:
                    pass
                b.close()
            if p:
                p.terminate()
                p.wait(30)
            p = b = None

        ap("body.enable", on=False)
        idle()
        info = ap("face.mesh.info")
        ids = list(range(0, int(info["vertices"]), max(1, int(info["vertices"]) // 600)))
        closure = observed.get("lip_closure", [])
        lip_ids = [row[0] for row in closure]
        if lip_ids:
            ids = sorted(set(ids + lip_ids))
        neutral = points(ids)
        initial = state()
        check("reconstructed public head starts in Neutral", initial["expr"]["preset"] == 0
              and initial["expr"]["photoFlameWeight"] == 0.0, initial["expr"])

        if lip_ids:
            ap("face.expression", name="photo_flame", intensity=1.0)
            full_lips = points(lip_ids)
            expected_lips = {
                f"v{i}": [base + 1000 * (raw + offset) for base, raw, offset in
                          zip(neutral[f"v{i}"], observed["vertex_delta"][i], correction)]
                for i, *correction in closure
            }
            check("full PhotoMatch applies lip closure exactly once",
                  drift(expected_lips, full_lips) <= 0.001, drift(expected_lips, full_lips))
            ap("face.expression", name="Neutral")

        ap("face.expression", name="photo_flame", intensity=0.73)
        photo = points(ids)
        photo_state = state()["expr"]
        eye_ok = all(abs(photo_state[k] - v) < 1e-6 for k, v in expected_eyes.items())
        check("PhotoMatch applies its delta and observed asymmetric eyes",
              photo_state["preset"] == PHOTO_PRESET and abs(photo_state["photoFlameWeight"] - 0.73) < 1e-6
              and eye_ok and drift(neutral, photo) > 0.1,
              {"expr": photo_state, "move_mm": drift(neutral, photo)})
        report["capture_photo"] = capture("photo_match")

        b.call("cmd.set_channel", id="face.blink", value=1.0)
        blink_state = state()["expr"]
        check("full blink composes with the fitted photo delta", blink_state["preset"] == PHOTO_PRESET
              and blink_state["blink"] == 1.0 and abs(blink_state["photoFlameWeight"] - 0.73) < 1e-6, blink_state)
        report["capture_full_blink"] = capture("photo_full_blink")
        b.call("cmd.set_channel", id="face.blink", value=0.0)

        ap("face.expression", name="Warm Smile", intensity=0.8)
        smile = points(ids)
        smile_state = state()["expr"]
        check("FACS smile replaces rather than doubles the photo delta", smile_state["photoFlameWeight"] == 0.0
              and drift(photo, smile) > 0.1, {"expr": smile_state, "move_mm": drift(photo, smile)})
        report["capture_smile"] = capture("warm_smile")
        ap("face.viseme", index=1, weight=1.0)
        viseme = points(ids)
        check("viseme changes evaluated geometry", drift(smile, viseme) > 0.1, drift(smile, viseme))
        report["capture_viseme"] = capture("viseme")
        ap("face.expression", name="Neutral")
        restored = points(ids)
        restored_state = state()["expr"]
        check("Neutral restores the original geometry and clears observed eyes",
              drift(neutral, restored) <= 0.001 and restored_state["preset"] == 0
              and restored_state["photoFlameWeight"] == 0.0
              and all(abs(restored_state[k]) < 1e-6 for k in expected_eyes),
              {"drift_mm": drift(neutral, restored), "photo_drift_mm": drift(photo, restored), "expr": restored_state})

        ap("face.expression", name="photo_flame", intensity=0.73)
        b.call("cmd.set_channel", id="face.smile", value=0.35)
        combined = points(ids)
        check("smile and PhotoMatch can be evaluated as a controlled combined pose",
              drift(photo, combined) > 0.1 and abs(state()["expr"]["photoFlameWeight"] - 0.73) < 1e-6,
              drift(photo, combined))
        report["capture_combined"] = capture("photo_plus_smile")
        ap("face.expression", name="Neutral")
        ap("face.expression", name="photo_flame", intensity=0.73)
        saved_points = points(ids)
        saved_state = state()
        report["capture_saved"] = capture("photo_saved")
        project = out / "photo_project"
        b.call("studio.save_project", dir=str(project), timeout_ms=120000)
        saved_json = json.loads((project / "character.json").read_text())["app"]
        serialized = saved_json["expr"], saved_json["expr_state"]
        check("both expression records contain the complete PhotoMatch state",
              all(int(e["preset"]) == PHOTO_PRESET and abs(float(e["photoFlameWeight"]) - 0.73) < 1e-6 for e in serialized)
              and abs(float(saved_json["expr"]["eyelidBlinkL"]) - expected_eyes["blinkL"]) < 1e-6
              and abs(float(saved_json["expr"]["eyelidBlinkR"]) - expected_eyes["blinkR"]) < 1e-6,
              serialized)
        stop()

        (out / "reload_photo").mkdir(parents=True)
        p, b = launch(str(out / "reload_photo"))
        b.s.settimeout(600)
        b.call("session.open", client="photo-persistence-reload", lock_input=True)
        b.call("studio.load_project", dir=str(project), timeout_ms=120000)
        time.sleep(1.5)
        loaded_points = points(ids)
        loaded_state = state()
        report["saved_state"] = saved_state
        report["loaded_state"] = loaded_state
        report["photo_reload_diff"] = diff_detail(saved_points, loaded_points)
        loaded_expr = loaded_state["expr"]
        expected_expr = {"preset": PHOTO_PRESET, "photoFlameWeight": 0.73, **expected_eyes}
        check("fresh-process PhotoMatch reload restores live expression state",
              all(abs(float(loaded_expr[k]) - v) < 1e-6 for k, v in expected_expr.items()), loaded_expr)
        check("fresh-process PhotoMatch reload restores evaluated geometry",
              drift(saved_points, loaded_points) <= 0.001, drift(saved_points, loaded_points))
        atlas = loaded_state["skin"].get("atlasOverride", "")
        check("fresh-process reload uses the copied photo head and skin atlas",
              ap("face.mesh.info")["vertices"] == info["vertices"]
              and loaded_state["skin"].get("atlasPreset") == 4 and Path(atlas).is_file()
              and Path(atlas).parent == project / "photo_head", loaded_state["skin"])
        report["capture_reloaded_photo"] = capture("photo_reloaded")

        ap("face.expression", name="Neutral")
        if lip_ids:
            ap("face.expression", name="photo_flame", intensity=1.0)
            reloaded_lips = points(lip_ids)
            check("copied rig retains full lip closure after reload",
                  drift(full_lips, reloaded_lips) <= 0.001, drift(full_lips, reloaded_lips))
            ap("face.expression", name="Neutral")
        neutral_saved = points(ids)
        neutral_project = out / "neutral_project"
        b.call("studio.save_project", dir=str(neutral_project), timeout_ms=120000)
        stop()

        (out / "reload_neutral").mkdir(parents=True)
        p, b = launch(str(out / "reload_neutral"))
        b.s.settimeout(600)
        b.call("session.open", client="photo-persistence-neutral", lock_input=True)
        b.call("studio.load_project", dir=str(neutral_project), timeout_ms=120000)
        time.sleep(1.5)
        neutral_loaded = points(ids)
        report["neutral_saved_diff"] = diff_detail(neutral_saved, neutral_loaded)
        neutral_expr = state()["expr"]
        check("Neutral save/reload does not leak PhotoMatch or observed eye state",
              neutral_expr["preset"] == 0 and neutral_expr["photoFlameWeight"] == 0.0
              and all(abs(neutral_expr[k]) < 1e-6 for k in expected_eyes), neutral_expr)
        check("fresh-process Neutral reload matches the original neutral geometry",
              drift(neutral, neutral_loaded) <= 0.001 and drift(neutral_saved, neutral_loaded) <= 0.001,
              {"original_mm": drift(neutral, neutral_loaded), "saved_mm": drift(neutral_saved, neutral_loaded)})
        report["capture_reloaded_neutral"] = capture("neutral_reloaded")
        stop()
    except Exception as ex:
        check("test ran to completion", False, repr(ex))
    finally:
        if b:
            try:
                b.call("session.close")
                b.close()
            except Exception:
                pass
        if p:
            try:
                p.terminate()
                p.wait(30)
            except Exception:
                pass
        report["checks"] = checks
        report["pass"] = bool(checks) and all(c["pass"] for c in checks)
        (out / "report.json").write_text(json.dumps(report, indent=1, default=str))
    print(("PASS" if report["pass"] else "FAIL") + f" {sum(c['pass'] for c in checks)}/{len(checks)}")
    return 0 if report["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
