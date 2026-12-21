#!/usr/bin/env python3
"""Manual (XGen-style) guide groom, end to end against the real editor through the bridge's typed commands:
  * Hair tab -> "Guide groom" mode switch clicked in the real UI (empty groom)
  * head hair: auto scalp guides, clump + noise + cut modifiers, generate -> strands on the head, visible change
  * eyebrows and eyelashes descriptions from the face landmarks
  * guide sculpt with the live GPU preview (no regenerate) vs full regenerate: latency
  * density mask / region parting, width ramp, save / load round trip, hair.* guarded while grooming
  * GL renderer (hardware GPU), FPS with the manual groom on screen
-> artifacts/tests/manual_groom/report.json + captures
"""
import json, os, shutil, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch
from bridge_client import BridgeError
import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/manual_groom")
checks, res = [], {}


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:500]), flush=True)


def img(path):
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.float32)


def diff(a, b, head=False):
    """mean |dRGB|; head=True measures the centre of the frame where the framed head is (the background is static)"""
    A, B = img(a), img(b)
    if A.shape != B.shape:
        return 1e9
    if head:
        h, w = A.shape[:2]
        A, B = A[int(h * .15):int(h * .85), int(w * .3):int(w * .7)], B[int(h * .15):int(h * .85), int(w * .3):int(w * .7)]
    return float(np.abs(A - B).mean())


def main():
    safe_paths.reset_output_dir(OUT, "test_manual_groom", default=True)
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    b.s.settimeout(600)
    st = lambda: b.call("studio.get_state")["state"]["hair"]

    def idle(timeout=240):
        t0 = time.time()
        while time.time() - t0 < timeout:
            h = st()
            if not h["busy"]:
                return h
            time.sleep(0.25)
        return st()

    def g(op, **args):
        r = b.call("cmd.apply", op=op, args=args)
        return r

    try:
        b.call("session.open", client="manual-groom", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        hello = b.call("studio.hello")
        gpu = hello.get("gpu", {})
        res["gpu"] = gpu
        rend = json.dumps(gpu).lower()
        check("rendering on a hardware GPU (GL_RENDERER is not a software rasteriser)",
              any(k in rend for k in ("nvidia", "geforce", "radeon", "amd", "intel")) and not any(k in rend for k in ("llvmpipe", "gdi generic", "swiftshader", "microsoft basic")), gpu)
        cat = b.call("cmd.catalog")
        check("catalog lists the groom ops", "groom" in cat and "groom.guide.sculpt" in cat["groom"]["ops"], list(cat.get("groom", {}).keys()))

        b.call("studio.click_control", selector={"label": "Character", "panel": "FBWorkspaces"})
        b.call("studio.click_control", selector={"label": "Hair", "panel": "FBModifyDock", "role": "tab"})
        b.call("cmd.camera", view="face", yaw=-35.0)
        idle()
        time.sleep(0.6)
        before = b.call("studio.capture_viewport", name="00_procedural_style")
        h0 = st()

        # ---- real UI: untick "start from this style", click the Guide groom segment
        try:
            b.call("studio.click_control", selector={"label": "start from this style", "panel": "FBModifyDock"})
            b.call("studio.click_control", selector={"label": "Guide groom", "panel": "FBModifyDock"})
            time.sleep(0.4)
            h = idle()
            check("UI: Guide groom segment enters manual mode", h.get("groom", {}).get("manual") is True, h.get("groom", {}).get("descriptions"))
        except BridgeError as e:
            check("UI: Guide groom segment enters manual mode", False, str(e))
            g("groom.begin", **{"from": "empty", "reset": True})
            idle()
        b.call("studio.capture_screenshot", name="01_groom_panel_empty")
        h = idle()
        check("empty groom: no strands", h.get("strands", -1) == 0, {"strands": h.get("strands")})
        try:
            g("hair.set", values={"length": 0.3})
            check("hair.set refused while grooming", False, "accepted")
        except BridgeError as e:
            check("hair.set refused while grooming (MANUAL_GROOM_ACTIVE)", "MANUAL_GROOM_ACTIVE" in str(e.code) + str(e), str(e))

        # ---- head hair description
        # entering groom mode created the head-hair description (HeadHair_desc)
        g("groom.description.select", name="HeadHair_desc")
        t0 = time.time()
        r = g("groom.guide.auto", pattern="scalp_grid", spacing_cm=2.2, length_cm=22, flow="back")
        idle()
        res["scalp_guides"] = r.get("added")
        g("groom.description.set", values={"density": 160, "width_mm": 0.07})
        g("groom.modifier.add", type="clump", values={"clump": 0.65})
        g("groom.modifier.add", type="noise", values={"magnitude_cm": 0.6, "frequency": 3.0})
        g("groom.modifier.add", type="cut", values={"amount": 0.2})
        h = idle()
        res["scalp_build_s"] = round(time.time() - t0, 2)
        stg = g("groom.state")
        res["after_scalp"] = stg.get("build")
        check("head hair generated from guides: strands on the head, nothing left inside",
              h["strands"] > 3000 and (stg.get("build", {}).get("penetrating_points", 1e9) <= 0.002 * stg.get("build", {}).get("points", 1)),
              {"strands": h["strands"], "build": stg.get("build")})
        bd = stg.get("build", {})
        check("realism layers built: scalp coverage layer and hairline vellus",
              bd.get("scalp_verts", 0) > 100 and bd.get("vellus", 0) > 0, bd)
        time.sleep(0.5)
        hair_cap = b.call("studio.capture_viewport", name="02_head_hair_guides")
        d1 = diff(before["file"], hair_cap["file"])
        res["diff_style_vs_groom"] = d1
        check("render changed visibly from the procedural style (mean abs diff > 1.5)", d1 > 1.5, d1)

        # hide the guide overlay so the captures show the GPU-rendered strands only (real UI toggle)
        b.call("studio.click_control", selector={"label": "Show guides", "panel": "FBModifyDock"})
        time.sleep(0.3)
        b.call("studio.capture_viewport", name="02b_head_hair_strands")
        # ---- brows + lashes from landmarks
        b.call("cmd.camera", view="face")
        g("groom.description.add", kind="brows", regenerate=False)
        rb = g("groom.guide.auto", pattern="brows")
        g("groom.description.add", kind="lashes", regenerate=False)
        rl = g("groom.guide.auto", pattern="lashes")
        h = idle()
        stg = g("groom.state")
        per = {d["name"]: d for d in stg.get("descriptions", [])}
        res["descriptions"] = {k: {"guides": v.get("guides"), "strands": (v.get("built") or {}).get("strands")} for k, v in per.items()}
        check("brows + lashes placed from face landmarks and generated",
              rb.get("added", 0) >= 10 and rl.get("added", 0) >= 10 and all(((per.get(n, {}).get("built") or {}).get("strands") or 0) > 50 for n in ("Brows_desc", "Lashes_desc")), res["descriptions"])
        time.sleep(0.5)
        b.call("studio.capture_viewport", name="03_face_brows_lashes")

        # ---- live GPU preview vs regenerate (head hair, comb the back)
        b.call("cmd.camera", view="face", yaw=160.0)
        g("groom.description.select", name="HeadHair_desc")
        idle()
        time.sleep(0.4)
        pre = b.call("studio.capture_viewport", name="04_before_comb")
        lat = []
        for i in range(5):
            t0 = time.time()
            r = g("groom.guide.sculpt", brush="comb", center={"az_deg": 180, "el_deg": 15}, radius_cm=6, strength=1.0, direction="left", distance_cm=6.0, regenerate=False)
            lat.append((time.time() - t0) * 1000.0)
        pv = g("groom.preview")
        time.sleep(0.4)
        prev_cap = b.call("studio.capture_viewport", name="05_comb_gpu_preview")
        res["preview_ms"] = {"median": float(np.median(lat)), "all": lat}
        t0 = time.time()
        g("groom.generate")
        idle()
        res["regenerate_ms"] = (time.time() - t0) * 1000.0
        time.sleep(0.4)
        regen_cap = b.call("studio.capture_viewport", name="06_comb_regenerated")
        d_pre, d_prev = diff(pre["file"], regen_cap["file"], head=True), diff(prev_cap["file"], regen_cap["file"], head=True)
        res["comb_diffs"] = {"before_vs_regen": d_pre, "preview_vs_regen": d_prev, "before_vs_preview": diff(pre["file"], prev_cap["file"], head=True),
                             "full_frame_before_vs_regen": diff(pre["file"], regen_cap["file"])}
        check("guide sculpt shows on the GPU preview before any regenerate (preview is closer to the rebuilt result than the pre-comb image)",
              pv.get("preview_valid") is True and d_pre > 1.0 and d_prev < 0.8 * d_pre, {"preview": pv, **res["comb_diffs"]})

        # ---- parting by regions, density mask, width ramp
        g("groom.region.split", offset_cm=0.0, regenerate=False)
        g("groom.mask.paint", center={"az_deg": 0, "el_deg": 40}, radius_cm=3.0, mode="erase")
        g("groom.width_ramp", keys=[[0, 1.0], [0.7, 0.8], [1, 0.1]])
        h = idle()
        stg = g("groom.state")
        hd = next(d for d in stg["descriptions"] if d["name"] == "HeadHair_desc")
        check("region split + mask erase + width ramp applied", hd.get("regions") and hd.get("mask_painted") and hd.get("mask_mean", 1) < 1.0, hd)

        # ---- save / load round trip
        g("groom.save", name="e2e_groom")
        n_before = st()["strands"]
        g("groom.description.remove", name="Lashes_desc")
        idle()
        g("groom.load", name="e2e_groom")
        h = idle()
        check("save / load round trip restores the groom", h["strands"] == n_before, {"before": n_before, "after": h["strands"]})

        # ---- FPS with the groom on screen
        b.call("cmd.camera", view="three_quarter")
        idle()
        b.call("studio.get_performance", reset=True)
        time.sleep(10)
        pf = b.call("studio.get_performance")
        res["fps"] = {k: pf.get(k) for k in ("fps_mean", "fps_1pct_low_mean", "frame_ms_p99")}
        res["fps"]["strands"] = st()["strands"]
        check("viewport interactive with the manual groom (mean FPS >= 20)", (pf.get("fps_mean") or 0) >= 20, res["fps"])
        b.call("studio.capture_screenshot", name="07_final_ui")

        # ---- back to the style builder
        g("groom.exit")
        h = idle()
        check("groom.exit returns to the procedural style", h.get("groom", {}).get("manual") is False and h["strands"] > 0, {"strands": h["strands"], "spec": h.get("spec", {}).get("name")})
    except Exception as e:
        check("no exception", False, repr(e))
    finally:
        try:
            b.call("session.close")
        except Exception:
            pass
        p.terminate()
    rep = {"checks": checks, "results": res, "passed": sum(c["pass"] for c in checks), "total": len(checks)}
    with open(os.path.join(OUT, "report.json"), "w") as f:
        json.dump(rep, f, indent=2, default=str)
    print(f"{'PASS' if rep['passed'] == rep['total'] else 'FAIL'} {rep['passed']}/{rep['total']}")
    return 0 if rep["passed"] == rep["total"] else 1


if __name__ == "__main__":
    sys.exit(main())
