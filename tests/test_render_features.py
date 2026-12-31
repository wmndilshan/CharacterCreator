#!/usr/bin/env python3
"""Scene lighting features on the real editor and GPU (render.shadows / render.skin_model / render.features):

1. legacy parity: shadows off + legacy skin reproduces the frozen baseline binary (d52e2b1) on matched cameras;
2. the key-light shadow darkens the shadowed side of the face and nothing else goes black;
3. the physical skin model changes skin shading only where the face is lit;
4. light spreading under the skin (render.skin_model scatter) carries red into the shadows;
5. argument validation, GPU timing and capability reporting.

    python tests/test_render_features.py [OUT]
Needs the baseline binary build/windows-mingw-release/bin/character-creator-baseline-d52e2b1.exe and its shaders in
build/baseline_d52e2b1/shaders (both git-ignored; recreate them from main d52e2b1). Without them check 1 is SKIPPED.
Renders show a restricted head and stay in OUT (artifacts/, git-ignored).
"""
import json, os, sys, time
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(__file__))
import cc_testenv
from bridge_client import BridgeError
from render_matrix import launch, VIEWS, hide_feature_handles

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE_EXE = os.path.join(ROOT, "build", "windows-mingw-release", "bin", "character-creator-baseline-d52e2b1.exe")
BASE_SHADERS = os.path.join(ROOT, "build", "baseline_d52e2b1", "shaders")
SPREAD = False   # set from the editor: on by default for NVIDIA / AMD, off for Intel (an HD 2000 froze on it, docs/rendering/skin_sss.md)
results = []


def check(name, status, detail=None):
    results.append({"name": name, "status": status, "detail": detail})
    print(f"[{status}] {name}" + (f": {detail}" if detail is not None else ""))


def img(path):
    return np.asarray(Image.open(path).convert("RGB")).astype(np.float32)


def shoot(b, T, view, name, light="Studio Key"):
    yaw, pitch, dist, fov, off = VIEWS[view]
    b.call("cmd.apply", op="render.lighting", args={"name": light})
    b.call("cmd.camera", yaw=yaw, pitch=pitch, dist=dist, target=[T[0] + off[0], T[1] + off[1], T[2] + off[2]], fov=fov)
    b.call("studio.wait_for_idle", timeout_ms=120000)
    time.sleep(0.4)
    return b.call("studio.capture_viewport", name=name)["file"]


def run_baselines(caps, views, T, out):
    for run in ("baseline", "baseline2"):
        pb, bb = launch(BASE_EXE, BASE_SHADERS, "face5", os.path.join(out, run))
        try:
            bb.call("session.open", client="render_features", lock_input=True)
            bb.call("studio.wait_for_idle", timeout_ms=300000)
            hide_feature_handles(bb)
            bb.call("cmd.apply", op="render.quality", args={"name": "Still capture"})
            bb.call("cmd.camera", view="face")
            for v in views:
                caps[(run, v)] = shoot(bb, T, v, f"{run}__{v}")
            bb.call("session.close")
        finally:
            pb.terminate(); pb.wait(60)


def main():
    global SPREAD
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "artifacts", "tests", "render_features")
    os.makedirs(out, exist_ok=True)
    views = ["front", "eyes", "profile_left"]
    caps = {}

    p, b = launch(cc_testenv.editor_bin(), None, "face5", os.path.join(out, "candidate"))
    try:
        b.call("session.open", client="render_features", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=300000)
        gpu = b.call("studio.gpu")["gpu"]
        hide_feature_handles(b)
        check("GPU context", "PASS" if "NVIDIA" in str(gpu.get("vendor", "")) + str(gpu.get("renderer", "")) else "FAIL",
              f"{gpu.get('renderer')} / {gpu.get('version')}")
        try:   # compiled in or not (CC_SKIN_SPREAD=1/0 overrides the GPU default)
            b.call("cmd.apply", op="render.skin_model", args={"scatter": True})
            SPREAD = True
        except BridgeError as e:
            if "UNAVAILABLE" not in str(e):
                raise
        b.call("cmd.apply", op="render.quality", args={"name": "Still capture"})
        f = b.call("cmd.apply", op="render.features", args={})
        check("features available", "PASS" if f.get("available") else "FAIL", f.get("error"))
        check("still tier uses a 4096 shadow map", "PASS" if f["shadows"]["resolution"] == 4096 else "FAIL", f["shadows"]["resolution"])
        check("penumbra cap is in world space", "PASS" if abs(f["shadows"].get("max_penumbra_mm", 0) - 3.0) < 1e-3 else "FAIL",
              f"max_penumbra_mm {f['shadows'].get('max_penumbra_mm')}, kernel ceiling {f['shadows'].get('max_penumbra_texels')} texels")
        T = b.call("cmd.camera", view="face")["camera"]["target"]

        # argument validation: rejected, state unchanged
        for args, op in [({"resolution": 3000}, "render.shadows"), ({"light_size": 2.0}, "render.shadows"),
                         ({"strength": -1}, "render.shadows"), ({"max_penumbra_mm": 50}, "render.shadows"),
                         ({"model": "glowing"}, "render.skin_model"),
                         ({"penumbra_scatter": 9}, "render.skin_model")] + SPREAD * [({"scatter_width": 9}, "render.skin_model")]:
            try:
                b.call("cmd.apply", op=op, args=args)
                check(f"rejects {op} {args}", "FAIL", "accepted")
            except BridgeError as e:
                check(f"rejects {op} {args}", "PASS" if "INVALID_ARGUMENTS" in str(e) else "FAIL", str(e)[:80])

        for mode, sh, skin, col in [("legacy", False, "legacy", "legacy"), ("shadow", True, "legacy", "legacy"),
                                    ("lut", True, "preintegrated", "srgb"), ("full", True, "preintegrated", "srgb")]:
            b.call("cmd.apply", op="render.shadows", args={"enabled": sh})
            b.call("cmd.apply", op="render.skin_model", args={"model": skin, **({"scatter": mode != "lut"} if SPREAD else {})})
            # tone_map is pinned to legacy in every mode: check 1 compares against the frozen d52e2b1 binary, which predates
            # the calibrated (hue-preserving) mapping that is now the default; checks 2-3 isolate shadows / skin model.
            # The calibrated mapping has its own tests (tests/test_appearance.py, tests/test_appearance_editor.py).
            b.call("cmd.apply", op="render.colour", args={"output": col, "tone_map": "legacy"})
            for v in views:
                caps[(mode, v)] = shoot(b, T, v, f"{mode}__{v}")
        f = b.call("cmd.apply", op="render.features", args={})
        gms = f["shadows"]["last_gpu_ms"]
        check("shadow pass GPU time measured", "PASS" if 0.0 < gms < 20.0 else "FAIL", f"{gms:.3f} ms at {f['shadows']['resolution']}, "
              f"{f['shadows']['last_texel_mm']:.3f} mm/texel, {f['shadows']['caster_draws']} caster batches")
        b.call("session.close")
    finally:
        p.terminate(); p.wait(60)

    # 1. legacy parity against the frozen baseline binary
    if os.path.exists(BASE_EXE) and os.path.isdir(BASE_SHADERS):
        # the frozen binary predates the v2 preview index (cache/previews/index.json, per-slot objects) and aborts on it
        # at startup; it never needs the previews, so the index is moved aside while it runs and always restored
        pidx = os.path.join(ROOT, "cache", "previews", "index.json")
        aside = pidx + ".baseline-aside"
        if os.path.exists(pidx):
            os.replace(pidx, aside)
        try:
            run_baselines(caps, views, T, out)
        finally:
            if os.path.exists(aside):
                os.replace(aside, pidx)
        for v in views:
            # run-to-run noise of the baseline itself (strand hair and cloth are not bit-stable between launches)
            n = np.abs(img(caps[("baseline", v)]) - img(caps[("baseline2", v)])).max(axis=2)
            d = np.abs(img(caps[("baseline", v)]) - img(caps[("legacy", v)])).max(axis=2)
            ok = d.mean() <= n.mean() * 1.5 + 0.02 and (d > 8).mean() <= (n > 8).mean() * 1.5 + 0.0002
            check(f"legacy mode matches baseline ({v})", "PASS" if ok else "FAIL",
                  f"candidate-legacy vs baseline: mean |d| {d.mean():.4f}, >8 {100 * (d > 8).mean():.3f} %; "
                  f"baseline vs baseline: mean |d| {n.mean():.4f}, >8 {100 * (n > 8).mean():.3f} %")
    else:
        check("legacy mode matches baseline", "SKIPPED", "baseline binary not present")

    # 2. shadows: the image darkens somewhere (cast shadows), never brightens by more than noise, no new black holes
    for v in views:
        a, c = img(caps[("legacy", v)]), img(caps[("shadow", v)])
        la, lc = a @ [0.2126, 0.7152, 0.0722], c @ [0.2126, 0.7152, 0.0722]
        darker = (la - lc > 6).mean()
        brighter = (lc - la > 6).mean()
        black_new = ((lc < 3) & (la >= 3)).mean()
        ok = darker > 0.002 and brighter < 0.002 and black_new < 0.001
        check(f"key shadow darkens only ({v})", "PASS" if ok else "FAIL",
              f"darker {100 * darker:.2f} %, brighter {100 * brighter:.3f} %, new black {100 * black_new:.3f} %")
    # 3. physical skin: differs from legacy skin under the same shadows
    for v in views:
        a, c = img(caps[("shadow", v)]), img(caps[("full", v)])
        d = np.abs(a - c).max(axis=2)
        check(f"physical skin changes skin shading ({v})", "PASS" if (d > 2).mean() > 0.01 else "FAIL",
              f"changed >2: {100 * (d > 2).mean():.2f} %, mean |d| {d.mean():.3f}")
    # 4. light spreading under the skin: red reaches into the shadows, and the lit face keeps its brightness
    if not SPREAD:
        check("light spreads redder into the shadow", "SKIPPED", "not compiled in on this GPU (CC_SKIN_SPREAD=1 forces it)")
    for v in views if SPREAD else []:
        d = img(caps[("full", v)]) - img(caps[("lut", v)])
        up = d[..., 0] > 6
        red, blue = (d[up][:, 0].mean(), d[up][:, 2].mean()) if up.any() else (0.0, 0.0)
        ok = up.mean() > 0.0005 and red > 1.5 * max(blue, 0.0) and abs(d.mean()) < 2.0
        check(f"light spreads redder into the shadow ({v})", "PASS" if ok else "FAIL",
              f"brighter {100 * up.mean():.2f} %, there red {red:+.1f} blue {blue:+.1f}, whole picture {d.mean():+.2f}")
    for (mode, v), path in caps.items():
        Image.open(path).save(os.path.join(out, f"{mode}__{v}.png"))
    json.dump(results, open(os.path.join(out, "results.json"), "w"), indent=1)
    fails = [r for r in results if r["status"] == "FAIL"]
    print(f"{len(results) - len(fails)}/{len(results)} non-failing")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
