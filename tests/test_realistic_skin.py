#!/usr/bin/env python3
"""Realistic skin rendering verification against the real CharacterCreator native editor:

1. Texture unit 5 wrinkle fix: shadows stay intact (darken shadow side) while wrinkles are active,
   and Happy / Angry expression wrinkles visibly render.
2. Real-time facial mesh elasticity / strain coupling: strain_wrinkles=1.5 vs 0.0 changes skin under
   expression while rest-pose neutral stays unchanged.
3. Facial vellus ("peach fuzz") grazing sheen: vellus_sheen=1.2 vs 0.0 lifts rim-lit grazing skin
   luminance while render.debug_view stage=albedo stays pixel-identical.
4. Thin-tissue translucency (nose/ear/eyelid/lip) & micro-roughness breakup visibly modulate shading.
5. 1-click skin.finish presets: all 5 apply cleanly, invalid name rejected with INVALID_ARGUMENTS,
   and project save/reload preserves the new SkinGradingParams fields.

    python tests/test_realistic_skin.py [OUT]
"""
import json, os, sys, time
import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(__file__))
import cc_testenv  # noqa: E402
from bridge_client import BridgeError, wait_for_socket  # noqa: E402
from render_matrix import hide_feature_handles  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
results = []


def check(name, ok, detail=None):
    results.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + (f"  ({detail})" if detail is not None else ""), flush=True)


def img_rgb(path):
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.float32)


def luma(rgb):
    return rgb @ np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)


def shoot(b, T, yaw, pitch, dist, off, light, name, rig_yaw=0.0):
    b.call("cmd.apply", op="render.lighting", args={"name": light})
    b.call("cmd.apply", op="render.light_rig", args={"yaw_deg": rig_yaw})
    b.call("cmd.camera", yaw=yaw, pitch=pitch, dist=dist,
           target=[T[0] + off[0], T[1] + off[1], T[2] + off[2]], fov=34.0)
    b.call("studio.wait_for_idle", timeout_ms=120000)
    time.sleep(0.35)
    return img_rgb(b.call("studio.capture_viewport", name=name)["file"])


def launch(out):
    exe = cc_testenv.editor_bin()
    args = [exe, "--obj", cc_testenv.asset("heads/face5_ohp_head.obj"),
            "--fbh-style", "side_part", "--bridge", "--bridge-out", out,
            "--shaders", os.path.join(ROOT, "app", "shaders")]
    env = dict(os.environ, FB_UI_LAYOUT=os.path.join(out, "ui_layout.json"), FB_STILL_VIEW="0")
    env.setdefault("DISPLAY", ":0")
    p = cc_testenv.popen_editor(args, cwd=ROOT, env=env,
                                stdout=open(os.path.join(out, "app.log"), "w"), stderr=os.sys.stderr)
    b = wait_for_socket(pid=p.pid, timeout=240)
    p.endpoint = b.path
    return p, b


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "artifacts", "tests", "realistic_skin")
    os.makedirs(out, exist_ok=True)
    p, b = launch(out)
    try:
        b.call("session.open", client="test_realistic_skin", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=300000)
        hide_feature_handles(b)
        b.call("cmd.apply", op="render.quality", args={"name": "High preview"})
        b.call("cmd.apply", op="render.skin_model", args={"model": "preintegrated"})
        b.call("cmd.apply", op="render.colour", args={"output": "srgb", "tone_map": "calibrated"})
        T = b.call("cmd.camera", view="face")["camera"]["target"]

        # 1. skin.finish validation & application
        for preset in ("natural_studio", "cinematic_sss", "dewy_hydrated", "matte_editorial", "expressive_mature"):
            r = b.call("cmd.apply", op="skin.finish", args={"name": preset})
            check(f"skin.finish applies {preset}", r.get("preset") == preset, r.get("values"))
        try:
            b.call("cmd.apply", op="skin.finish", args={"name": "nonexistent_finish"})
            check("skin.finish rejects unknown preset", False, "accepted")
        except BridgeError as e:
            check("skin.finish rejects unknown preset", "INVALID_ARGUMENTS" in str(e), str(e)[:80])
        b.call("cmd.apply", op="skin.finish", args={"name": "natural_studio"})

        # 2. Wrinkle unit-5 shadow independence (shadows still darken shadow side with wrinkles enabled)
        b.call("cmd.apply", op="face.expression", args={"name": "Deep Frown", "intensity": 1.0})
        b.call("cmd.apply", op="render.shadows", args={"enabled": False})
        sh_off = shoot(b, T, 32.0, 2.0, 0.54, (0, 0, 0), "Studio Key", "shadow_off_angry")
        b.call("cmd.apply", op="render.shadows", args={"enabled": True})
        sh_on = shoot(b, T, 32.0, 2.0, 0.54, (0, 0, 0), "Studio Key", "shadow_on_angry")
        diff_sh = luma(sh_off) - luma(sh_on)
        darker = float((diff_sh > 6.0).mean())
        brighter = float((diff_sh < -6.0).mean())
        check("unit-5 wrinkle fix keeps key shadows intact under expression",
              darker > 0.002 and brighter < 0.003,
              f"darker={100*darker:.2f}% brighter={100*brighter:.3f}%")

        # 3. Mesh elasticity strain coupling: active under expression, silent at neutral rest
        b.call("cmd.apply", op="face.expression", args={"name": "Neutral"})
        b.call("cmd.apply", op="skin.look", args={"values": {"strain_wrinkles": 0.0}})
        neu_0 = shoot(b, T, -18.0, -2.0, 0.34, (0.015, -0.025, 0.065), "Studio Key", "strain_neu_0")
        b.call("cmd.apply", op="skin.look", args={"values": {"strain_wrinkles": 1.8}})
        neu_1 = shoot(b, T, -18.0, -2.0, 0.34, (0.015, -0.025, 0.065), "Studio Key", "strain_neu_1")
        neu_d = float(np.abs(neu_1 - neu_0).mean())
        check("strain coupling quiet at neutral rest pose", neu_d < 0.25, f"mean |d|={neu_d:.4f}")

        b.call("cmd.apply", op="face.expression", args={"name": "Open Laugh", "intensity": 1.0})
        b.call("cmd.apply", op="skin.look", args={"values": {"strain_wrinkles": 0.0}})
        hap_0 = shoot(b, T, -18.0, -2.0, 0.34, (0.015, -0.025, 0.065), "Studio Key", "strain_hap_0")
        b.call("cmd.apply", op="skin.look", args={"values": {"strain_wrinkles": 1.8}})
        hap_1 = shoot(b, T, -18.0, -2.0, 0.34, (0.015, -0.025, 0.065), "Studio Key", "strain_hap_1")
        hap_d = float(np.abs(hap_1 - hap_0).max(axis=2).mean())
        hap_pct = float((np.abs(hap_1 - hap_0).max(axis=2) > 2.0).mean())
        check("strain coupling responds to Open Laugh expression", hap_pct > 0.01 and hap_d > 0.2,
              f"changed>2={100*hap_pct:.2f}% meanMax={hap_d:.3f}")

        # 4. Vellus peach-fuzz grazing sheen + graded_albedo debug invariance
        b.call("cmd.apply", op="face.expression", args={"name": "Neutral"})
        b.call("cmd.apply", op="skin.finish", args={"name": "natural_studio"})
        b.call("cmd.apply", op="skin.look", args={"values": {"vellus_sheen": 0.0, "micro_breakup": 0.0}})
        vel_0 = shoot(b, T, 62.0, 4.0, 0.48, (0, 0, 0), "Dramatic Rim", "vellus_0")
        b.call("cmd.apply", op="skin.look", args={"values": {"vellus_sheen": 1.2, "micro_breakup": 0.0}})
        vel_1 = shoot(b, T, 62.0, 4.0, 0.48, (0, 0, 0), "Dramatic Rim", "vellus_1")
        l_gain = float((luma(vel_1) - luma(vel_0)).mean())
        l_pct = float((luma(vel_1) - luma(vel_0) > 2.0).mean())
        check("vellus peach-fuzz lifts rim-lit grazing luminance", l_gain > 0.05 and l_pct > 0.01,
              f"mean_dluma={l_gain:.3f} lifted>2={100*l_pct:.2f}%")

        b.call("cmd.apply", op="render.debug_view", args={"stage": "graded_albedo"})
        b.call("cmd.apply", op="skin.look", args={"values": {"vellus_sheen": 0.0, "micro_breakup": 0.0, "strain_wrinkles": 0.0}})
        alb_0 = shoot(b, T, 0.0, 0.0, 0.56, (0, 0, 0), "Studio Key", "albedo_0")
        b.call("cmd.apply", op="skin.look", args={"values": {"vellus_sheen": 1.4, "micro_breakup": 1.4, "strain_wrinkles": 1.8}})
        alb_1 = shoot(b, T, 0.0, 0.0, 0.56, (0, 0, 0), "Studio Key", "albedo_1")
        alb_diff = float(np.abs(alb_1 - alb_0).max())
        check("debug graded_albedo stage invariant under vellus/breakup/strain", alb_diff < 1.0,
              f"max_diff={alb_diff:.3f}")
        b.call("cmd.apply", op="render.debug_view", args={"stage": "final"})

        # 5. Thin-tissue translucency & micro-roughness breakup
        b.call("cmd.apply", op="skin.look", args={"values": {"thin_translucency": 0.0, "micro_breakup": 0.0, "vellus_sheen": 0.45}})
        tr_0 = shoot(b, T, 78.0, 3.0, 0.30, (0.055, -0.008, 0.025), "Dramatic Rim", "trans_0", rig_yaw=140.0)
        b.call("cmd.apply", op="skin.look", args={"values": {"thin_translucency": 1.9, "micro_breakup": 0.0, "vellus_sheen": 0.45}})
        tr_1 = shoot(b, T, 78.0, 3.0, 0.30, (0.055, -0.008, 0.025), "Dramatic Rim", "trans_1", rig_yaw=140.0)
        red_lift = float((tr_1[:, :, 0] - tr_0[:, :, 0]).mean())
        tr_pct = float(((tr_1[:, :, 0] - tr_0[:, :, 0]) > 2.0).mean())
        check("thin-tissue translucency warms backlit ear/ala/lip edges", tr_pct > 0.005 and red_lift > 0.02,
              f"mean_dR={red_lift:.3f} pct>2={100*tr_pct:.2f}%")

        b.call("cmd.apply", op="skin.look", args={"values": {"micro_breakup": 0.0, "thin_translucency": 1.0}})
        br_0 = shoot(b, T, -18.0, 0.0, 0.25, (0.015, -0.004, 0.088), "Studio Key", "breakup_0")
        b.call("cmd.apply", op="skin.look", args={"values": {"micro_breakup": 1.4, "thin_translucency": 1.0}})
        br_1 = shoot(b, T, -18.0, 0.0, 0.25, (0.015, -0.004, 0.088), "Studio Key", "breakup_1")
        br_pct = float((np.abs(br_1 - br_0).max(axis=2) > 2.0).mean())
        check("micro-roughness breakup adds visible skin variation", br_pct > 0.02,
              f"changed>2={100*br_pct:.2f}%")

        # 6. Project save/reload persistence for the 4 new SkinGradingParams fields
        proj_dir = os.path.join(out, "saved_proj")
        os.makedirs(proj_dir, exist_ok=True)
        b.call("cmd.apply", op="skin.finish", args={"name": "expressive_mature"})
        try:
            b.call("studio.save_project", dir=proj_dir)
            b.call("cmd.apply", op="skin.finish", args={"name": "matte_editorial"})
            b.call("studio.load_project", dir=proj_dir)
            cat = {x["name"]: x["value"] for x in b.call("cmd.catalog")["skin_fields"]}
            ok_p = (abs(cat["vellus_sheen"] - 0.55) < 0.01 and abs(cat["strain_wrinkles"] - 1.35) < 0.01 and
                    abs(cat["micro_breakup"] - 0.78) < 0.01 and abs(cat["thin_translucency"] - 0.95) < 0.01)
            check("project save/reload preserves new skin realism fields", ok_p,
                  {k: round(cat[k], 3) for k in ("vellus_sheen", "strain_wrinkles", "micro_breakup", "thin_translucency")})
        except BridgeError as e:
            check("project save/reload preserves new skin realism fields", False, str(e)[:120])

        b.call("session.close")
    finally:
        if p.poll() is None:
            p.terminate()
            try:
                p.wait(60)
            except subprocess.TimeoutExpired:
                p.kill()

    fails = [r for r in results if not r["pass"]]
    with open(os.path.join(out, "results.json"), "w") as f:
        json.dump(results, f, indent=2)
    print(f"\n{len(results) - len(fails)}/{len(results)} passed")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
